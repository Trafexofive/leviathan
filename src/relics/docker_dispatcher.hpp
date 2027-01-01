// ─────────────────────────────────────────────────────────────────────────────
// Docker Relic Dispatcher — manages Docker relic lifecycle and HTTP routing
// Managed relics: auto-start via docker-compose, health-check, keep running
// Remote relics: direct HTTP call, no lifecycle management
// ─────────────────────────────────────────────────────────────────────────────
#pragma once
#include <curl/curl.h>
#include <json/json.h>

#include "../manifest/mini_yaml.hpp"
#include "../manifest/yaml_json.hpp"
#include "../utils/process.hpp"
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace leviathan {
namespace relics {

namespace fs = std::filesystem;

// ── One callable operation of a relic ──
struct RelicEndpoint {
    std::string name;
    std::string method;  // empty: POST with params, GET without
    std::string path;    // may hold {param} and a fixed query; empty: /name
    std::string description;
    long timeoutSec = 30;
    std::string from;               // where in the answer the useful part is: data.items
    std::vector<std::string> pick;  // fields to keep of it, or of each entry: user.login
};

// ── Relic definition (loaded from relic.yml) ──
struct DockerRelicDef {
    std::string name;
    std::string mode;  // managed | remote
    std::string summary;
    int port = 0;
    std::string baseUrl;  // remote: where its endpoints are, ${VAR} and ${VAR:-default} filled in
    std::map<std::string, std::string> headers;  // the same; left out while a ${VAR} is unset
    std::string composeDir;   // path to directory with docker-compose.yml
    std::string composeFile;  // optional explicit compose file
    std::string envFile;      // optional --env-file for compose
    std::string projectName;  // optional docker compose project name
    std::string healthPath = "/health";
    std::vector<RelicEndpoint> endpoints;
    int startTimeoutSec = 60;  // container start to first healthy answer
    std::string inputSchema;
    std::string outputSchema;
    std::string inputType = "json";
    std::string textParam;
};

// ── Dispatch result ──
struct DockerRelicResult {
    bool success = false;
    std::string data;  // JSON response body
    std::string error;
    int httpStatus = 0;
};

// ── Docker Relic Dispatcher ──
class DockerRelicDispatcher {
   public:
    static DockerRelicDispatcher& instance() {
        static DockerRelicDispatcher d;
        return d;
    }

    // Static: parse a relic directory and produce a DockerRelicDef. Used
    // by both the legacy loadRelic() path and the unified
    // DockerManagedRelic (Reliquary) path. The def is fully self-contained
    // — callers can copy or move it freely.
    static bool loadDefFromDir(const std::string& relicDir, DockerRelicDef& def) {
        fs::path manifestPath = fs::path(relicDir) / "relic.yml";
        std::ifstream f(manifestPath);
        if (!f)
            return false;

        std::string yaml((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        auto root = ManifestYaml::parse(yaml);

        def = DockerRelicDef{};
        def.composeDir = relicDir;
        def.name = ManifestYaml::get(root, "name");
        def.mode = ManifestYaml::get(root, "mode");
        def.summary = ManifestYaml::get(root, "summary");
        def.composeFile = ManifestYaml::get(root, "compose_file");
        def.envFile = ManifestYaml::get(root, "env_file");
        def.projectName = ManifestYaml::get(root, "project_name");
        def.healthPath = ManifestYaml::get(root, "health_path", "/health");
        def.baseUrl = ManifestYaml::get(root, "base_url");
        if (auto* h = ManifestYaml::find(root, "headers"))
            for (const auto& c : h->children)
                def.headers[c.key] = c.value;
        def.inputSchema = yamlSchemaToString(ManifestYaml::find(root, "input_schema"));
        def.outputSchema = yamlSchemaToString(ManifestYaml::find(root, "output_schema"));
        def.inputType = ManifestYaml::get(root, "input_type", "json");
        def.textParam = ManifestYaml::get(root, "text_param", "");
        // endpoints: {store: {method, path, timeout, description}}, or a list of
        // names, or a list of {name, path, ...}.
        if (auto* eps = ManifestYaml::find(root, "endpoints")) {
            for (const auto& c : eps->children) {
                RelicEndpoint e;
                e.name = !c.isList ? c.key : ManifestYaml::field(c, "name");
                if (e.name.empty())
                    e.name = c.value;
                e.method = ManifestYaml::field(c, "method");
                std::transform(e.method.begin(), e.method.end(), e.method.begin(), ::toupper);
                e.path = ManifestYaml::field(c, "path");
                if (e.path.empty() && !c.isList && !c.value.empty() && c.value[0] == '/')
                    e.path = c.value;  // store: /store
                e.description = ManifestYaml::field(c, "description");
                e.timeoutSec = std::max(1, toInt(ManifestYaml::field(c, "timeout"), 30));
                e.from = ManifestYaml::field(c, "from");
                e.pick = ManifestYaml::getList(c, "pick");
                if (!e.name.empty())
                    def.endpoints.push_back(std::move(e));
            }
        }
        def.startTimeoutSec = std::max(1, toInt(ManifestYaml::get(root, "start_timeout"), 60));
        std::string portStr = ManifestYaml::get(root, "port", "0");
        if (!portStr.empty()) {
            try {
                def.port = std::stoi(portStr);
            } catch (...) {
                def.port = 0;
            }
        }

        if (def.name.empty() || def.mode.empty())
            return false;

        // Auto-detect endpoints from comments or app directory
        if (def.port == 0) {
            // Try to read port from docker-compose.yml
            fs::path composePath = fs::path(relicDir) / "docker-compose.yml";
            std::ifstream cf(composePath);
            if (cf) {
                std::string cline;
                while (std::getline(cf, cline)) {
                    size_t p = cline.find("\"");
                    size_t pp = cline.rfind(":");
                    if (pp != std::string::npos && p != std::string::npos) {
                        std::string portStr = cline.substr(pp + 1, p - pp - 1);
                        try {
                            def.port = std::stoi(portStr);
                            break;
                        } catch (...) {
                        }
                    }
                }
            }
        }
        return true;
    }

    // Load relic definition from manifest directory
    bool loadRelic(const std::string& relicDir) {
        DockerRelicDef def;
        if (!loadDefFromDir(relicDir, def))
            return false;
        relics_[def.name] = std::move(def);
        return true;
    }

    // Load all relics from a manifests/relics/ directory
    void loadAllFrom(const std::string& relicsDir) {
        if (!fs::exists(relicsDir))
            return;
        for (auto& entry : fs::directory_iterator(relicsDir)) {
            if (entry.is_directory()) {
                loadRelic(entry.path().string());
            }
        }
    }

    // Dispatch a relic action
    DockerRelicResult dispatch(const std::string& relicName, const std::string& endpoint,
                               const Json::Value& params) {
        DockerRelicResult result;
        auto it = relics_.find(relicName);
        if (it == relics_.end()) {
            result.error = "Unknown relic: " + relicName;
            return result;
        }

        return call(it->second, endpoint, params);
    }

    // Check health for all managed relics
    std::map<std::string, bool> healthCheckAll() {
        std::map<std::string, bool> status;
        for (auto& [name, def] : relics_) {
            if (def.mode != "managed")
                continue;
            status[name] = healthy(def);
        }
        return status;
    }

    // List loaded relics
    std::vector<std::string> listRelics() const {
        std::vector<std::string> names;
        for (auto& [name, _] : relics_)
            names.push_back(name);
        return names;
    }

    const DockerRelicDef* getRelic(const std::string& name) const {
        auto it = relics_.find(name);
        return (it != relics_.end()) ? &it->second : nullptr;
    }

    // ── Shared by every caller that holds a definition ──

    static bool healthy(const DockerRelicDef& def) {
        return http("GET", base(def) + def.healthPath, Json::Value(), 3, true, {}).success;
    }

    // Start the relic if it is managed and down, then make the request the
    // endpoint describes.
    static DockerRelicResult call(const DockerRelicDef& def, const std::string& endpoint,
                                  Json::Value params) {
        if (def.mode != "managed" && def.mode != "remote")
            return failed("Unknown relic mode: " + def.mode);
        RelicEndpoint ep;
        ep.name = endpoint;
        bool declared = false;
        for (const auto& e : def.endpoints) {
            if (e.name == endpoint) {
                ep = e;
                declared = true;
            }
        }
        const bool remote = def.mode == "remote";
        if (!declared && !def.endpoints.empty() && (!remote || !def.baseUrl.empty())) {
            std::string known;
            for (const auto& e : def.endpoints)
                known += (known.empty() ? "" : ", ") + e.name;
            return failed(def.name + " has no endpoint " + endpoint + "; it has " + known);
        }
        if (!params.isObject())
            params = Json::Value(Json::objectValue);

        std::string path = ep.path.empty() ? ep.name : ep.path;
        for (size_t open; (open = path.find('{')) != std::string::npos;) {
            const size_t close = path.find('}', open);
            if (close == std::string::npos)
                break;
            const std::string key = path.substr(open + 1, close - open - 1);
            if (!params.isMember(key))
                return failed(def.name + "." + endpoint + " needs " + key);
            path.replace(open, close - open + 1, urlEncode(text(params[key])));
            params.removeMember(key);
        }
        std::string url = path;
        if (!remote) {
            std::string why;
            if (!ensureUp(def, why))
                return failed(why);
            url = base(def) + (path[0] == '/' ? "" : "/") + path;
        } else if (!def.baseUrl.empty()) {
            std::string missing;
            url = filled(def.baseUrl, missing) + (path[0] == '/' ? "" : "/") + path;
            if (!missing.empty())
                return failed(def.name + " needs " + missing + " in the environment");
        }
        std::string method = ep.method;
        if (method.empty())
            method = params.empty() ? "GET" : "POST";
        if (method == "GET" || method == "DELETE" || method == "HEAD") {
            for (const auto& k : params.getMemberNames())
                url += (url.find('?') == std::string::npos ? "?" : "&") + urlEncode(k) + "=" +
                       urlEncode(text(params[k]));
            params = Json::Value();
        }
        std::vector<std::string> headers;
        for (const auto& [name, value] : def.headers) {
            if (remote && def.baseUrl.empty())
                break;  // the address came from the model: no secret goes there
            std::string missing;
            const std::string v = filled(value, missing);
            if (missing.empty())
                headers.push_back(name + ": " + v);
        }
        DockerRelicResult r = http(method, url, params, ep.timeoutSec, !remote, headers);
        if (r.success && (!ep.pick.empty() || !ep.from.empty()))
            r.data = picked(r.data, ep);
        return r;
    }

    // ${VAR} and ${VAR:-default} from the environment; `missing` names what is not there.
    static std::string filled(std::string s, std::string& missing) {
        for (size_t at = 0; (at = s.find("${", at)) != std::string::npos;) {
            const size_t end = s.find('}', at);
            if (end == std::string::npos)
                break;
            std::string name = s.substr(at + 2, end - at - 2), otherwise;
            const size_t alt = name.find(":-");
            if (alt != std::string::npos) {
                otherwise = name.substr(alt + 2);
                name = name.substr(0, alt);
            }
            const char* env = std::getenv(name.c_str());
            const std::string value = env && *env ? env : otherwise;
            if (value.empty() && alt == std::string::npos)
                missing = name;
            s.replace(at, end - at + 1, value);
            at += value.size();
        }
        return s;
    }

    // A REST answer carries a hundred fields an agent has no use for: keep the
    // ones the endpoint names. An answer of another shape stays as it is.
    static std::string picked(const std::string& data, const RelicEndpoint& ep) {
        Json::Value v;
        Json::CharReaderBuilder rb;
        std::string errs;
        std::istringstream in(data);
        if (!Json::parseFromStream(rb, in, &v, &errs))
            return data;
        if (!ep.from.empty())
            v = reach(v, ep.from);
        const auto keep = [&](const Json::Value& one) {
            if (!one.isObject() || ep.pick.empty())
                return one;
            Json::Value out(Json::objectValue);
            for (const auto& path : ep.pick)
                if (const Json::Value found = reach(one, path); !found.isNull())
                    out[path] = found;
            return out;
        };
        if (!v.isArray())
            return text(keep(v));
        Json::Value out(Json::arrayValue);
        for (const auto& one : v)
            out.append(keep(one));
        return text(out);
    }

    static Json::Value reach(Json::Value v, const std::string& path) {
        std::istringstream in(path);
        for (std::string key; std::getline(in, key, '.');) {
            if (!v.isObject() || !v.isMember(key))
                return {};
            const Json::Value next = v[key];
            v = next;
        }
        return v;
    }

   private:
    std::map<std::string, DockerRelicDef> relics_;

    static int toInt(const std::string& s, int def) {
        try {
            return s.empty() ? def : std::stoi(s);
        } catch (...) {
            return def;
        }
    }

    static DockerRelicResult failed(const std::string& why) {
        DockerRelicResult r;
        r.error = why;
        return r;
    }

    static std::string base(const DockerRelicDef& def) {
        return "http://localhost:" + std::to_string(def.port);
    }

    static std::string text(const Json::Value& v) {
        if (v.isString())
            return v.asString();
        Json::StreamWriterBuilder w;
        w["indentation"] = "";
        w["emitUTF8"] = true;
        return Json::writeString(w, v);
    }

    static std::string urlEncode(const std::string& s) {
        static const char* hex = "0123456789ABCDEF";
        std::string out;
        for (unsigned char c : s) {
            if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
                out += (char)c;
            else
                out += {'%', hex[c >> 4], hex[c & 15]};
        }
        return out;
    }

    static std::string shellQuote(const std::string& s) {
        std::string out = "'";
        for (char c : s) {
            if (c == '\'')
                out += "'\"'\"'";
            else
                out.push_back(c);
        }
        out.push_back('\'');
        return out;
    }

    // Bring the container up and wait for its health path. Goes through
    // process::run for the timeout and bounded output.
    static bool ensureUp(const DockerRelicDef& def, std::string& why) {
        if (healthy(def))
            return true;
        auto opt = [](const char* flag, const std::string& v) {
            return v.empty() ? std::string() : std::string(" ") + flag + " " + shellQuote(v);
        };
        const std::string compose =
            "cd " + shellQuote(def.composeDir) + " && docker compose" +
            opt("--project-name", def.projectName) + opt("--env-file", def.envFile) +
            opt("-f", def.composeFile);
        auto sh = [](const std::string& command, int timeoutMs) {
            process::Spec spec;
            spec.shell = true;
            spec.command = command;
            spec.timeoutMs = timeoutMs;
            spec.maxStdout = 256 * 1024;
            spec.maxStderr = 64 * 1024;
            return process::run(spec);
        };
        auto tail = [](std::string out) {
            while (!out.empty() && std::isspace((unsigned char)out.back()))
                out.pop_back();
            return out.size() > 600 ? "..." + out.substr(out.size() - 600) : out;
        };
        const process::Result up = sh(compose + " up -d 2>&1", 120000);  // may build or pull
        if (!up.success()) {
            const std::string out = tail(up.stdoutText);
            why = "could not start " + def.name + ": " + (out.empty() ? "docker compose failed" : out);
            return false;
        }
        for (int i = 0; i < def.startTimeoutSec * 4; i++) {
            if (healthy(def))
                return true;
            usleep(250000);
            if (i % 8 != 7)
                continue;
            // A container that died will not get healthy: say why now.
            std::istringstream ps(
                sh(compose + " ps -a --status exited --format '{{.Service}} {{.ExitCode}}' 2>/dev/null", 10000)
                    .stdoutText);
            std::string service;
            for (int code = 0; ps >> service >> code;) {
                if (code == 0)
                    continue;  // a one-shot service that did its job
                why = def.name + " stopped with exit code " + std::to_string(code) + ": " +
                      tail(sh(compose + " logs --no-color --no-log-prefix --tail 20 " +
                                  shellQuote(service) + " 2>&1", 10000).stdoutText);
                return false;
            }
        }
        why = def.name + " started but " + base(def) + def.healthPath + " did not answer within " +
              std::to_string(def.startTimeoutSec) + " s";
        return false;
    }

    static DockerRelicResult http(const std::string& method, const std::string& url,
                                  const Json::Value& body, long timeoutSec, bool local,
                                  const std::vector<std::string>& extra) {
        CURL* curl = curl_easy_init();
        if (!curl)
            return failed("curl_init failed");
        DockerRelicResult result;
        std::string payload;
        curl_slist* headers = nullptr;
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &result.data);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeoutSec);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        if (local)
            curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
        if (method == "HEAD") {
            curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
        } else if (method != "GET") {
            payload = body.isNull() ? "{}" : text(body);
            headers = curl_slist_append(headers, "Content-Type: application/json");
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.c_str());
            curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method.c_str());
        }
        for (const auto& h : extra)
            headers = curl_slist_append(headers, h.c_str());
        if (headers)
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "leviathan");
        const CURLcode res = curl_easy_perform(curl);
        if (res == CURLE_OK) {
            long code = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
            result.httpStatus = (int)code;
            result.success = code >= 200 && code < 300;
            if (!result.success)
                result.error = "HTTP " + std::to_string(code) +
                               (result.data.empty() ? "" : ": " + result.data.substr(0, 2000));
        } else {
            result.error = std::string("HTTP error: ") + curl_easy_strerror(res);
        }
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        return result;
    }

    static size_t writeCallback(void* contents, size_t size, size_t nmemb, void* userp) {
        static_cast<std::string*>(userp)->append(static_cast<char*>(contents), size * nmemb);
        return size * nmemb;
    }
};

}  // namespace relics
}  // namespace leviathan
