#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — Sandbox Policy
// Runtime tool filtering driven by agent.yml `sandbox:` (and CLI --sandbox).
// Gates exec / fs / network tools, enforces multi-root allowed paths, per-bind
// read-only, and guest→host path rewrite for process-mode binds.
// =============================================================================

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <json/json.h>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "../core/types.hpp"

namespace leviathan::sandbox {

namespace fs = std::filesystem;

// ── Policy configuration ─────────────────────────────────────────────

struct SandboxPolicy {
    bool enabled = false;
    bool readOnly = false;  // global: no fs_write at all
    bool allowBwrap = false;  // process mode: wrap exec in bubblewrap when usable
    std::string workspace;  // primary allowed root (CWD / container workdir)
    std::string network = "out";  // none | out | full (informational for process)

    std::vector<std::string> allowedCommands;  // empty + enabled → exec blocked; "*" → all
    std::vector<std::string> allowedPaths;     // extra roots beyond workspace + binds
    std::vector<std::string> allowedHosts;  // empty + enabled → web_fetch blocked; "*" → all
    std::vector<SandboxBind> binds;         // live mounts; guest rewritten → host

    // Legacy single-host field kept for callers of makeHarnessSandbox.
    std::string allowedApiHost;

    // ── Validate a tool call before execution ────────────────────────
    // Returns "" if allowed, or an error message string if blocked.
    std::string validate(const std::string& rawToolName, const std::string& paramsJson) const {
        if (!enabled)
            return "";
        Json::Value parsedProbe;
        if (!parseJsonObject(paramsJson, parsedProbe))
            return "sandbox: invalid params JSON (fail closed)";
        const std::string toolName = canonicalToolName(rawToolName);

        if (toolName == "exec") {
            if (allowedCommands.empty()) {
                return "sandbox: exec blocked (no commands whitelisted)";
            }
            if (!commandAllowedAll()) {
                std::string cmd = extractCommand(paramsJson);
                std::string argv0 = extractArgvProgram(paramsJson);
                if (cmd.empty() && argv0.empty()) {
                    return "sandbox: exec requires command or argv under whitelist";
                }
                if (!argv0.empty()) {
                    std::string prog = programName(argv0);
                    if (!isCommandAllowed(prog, argv0)) {
                        return "sandbox: exec argv '" + prog + "' not in whitelist";
                    }
                }
                if (!cmd.empty()) {
                    // Reject shell chaining/substitution when a whitelist is active:
                    // otherwise `ls; rm -rf x` passes because ls is whitelisted.
                    if (containsShellMeta(cmd)) {
                        return "sandbox: exec shell metacharacters not allowed under whitelist";
                    }
                    std::string prog = programName(cmd);
                    if (!isCommandAllowed(prog, cmd)) {
                        return "sandbox: exec '" + prog + "' not in whitelist";
                    }
                }
            }
        }

        // Read-only mode is fail-closed for every known filesystem mutator,
        // not only fs_write (EVAL2-SANDBOX-002 / bench audit).
        if (readOnly) {
            static const std::vector<std::string> kMutators = {
                "apply_patch", "patch", "fs_append", "fs_delete", "fs_remove",
                "fs_mkdir", "fs_rmdir", "fs_move", "fs_copy", "fs_edit",
                "write_file", "edit_file", "multi_edit", "create_file",
                "delete_file", "rename_file", "move_file", "copy_file"};
            for (const auto& m : kMutators) {
                if (toolName == m)
                    return "sandbox: " + toolName + " blocked (read-only mode)";
            }
            if (toolName == "manifest_self" || toolName == "manifest_reload" ||
                toolName == "manifest_vcs") {
                Json::Value mp;
                if (!parseJsonObject(paramsJson, mp))
                    return "sandbox: " + toolName + " blocked (read-only mode)";
                std::string act = mp.get("action", mp.get("op", "read")).asString();
                std::string a;
                for (char c : act) a.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                bool readonlyAct = (a.empty() || a == "list" || a == "read" ||
                                    a == "validate" || a == "show" || a == "log" ||
                                    a == "status" || a == "diff");
                if (!readonlyAct)
                    return "sandbox: " + toolName + " action '" + act +
                           "' blocked (read-only mode)";
            }
        }
        if (toolName == "fs_write") {
            auto path = extractPath(paramsJson);
            if (readOnly) {
                return "sandbox: fs_write blocked (read-only mode)";
            }
            if (!path.empty()) {
                if (isUnderReadOnlyBind(path)) {
                    return "sandbox: fs_write path '" + path + "' is on a read-only bind";
                }
                if (!isAllowedPath(path)) {
                    return "sandbox: fs_write path '" + path + "' outside workspace";
                }
            }
        }

        if (toolName == "fs_read" || toolName == "list" || toolName == "grep" ||
            toolName == "tree" || toolName == "squeezer") {
            auto path = extractPath(paramsJson);
            // grep/list default path is "."; empty extract is fine.
            if (!path.empty() && !isAllowedPath(path)) {
                return "sandbox: " + toolName + " path '" + path + "' outside workspace";
            }
        }

        // SB07 — context_pin/peek read arbitrary files, must be sandboxed.
        if (toolName == "context_pin" || toolName == "context_peek") {
            auto path = extractPath(paramsJson);
            if (!path.empty() && !isAllowedPath(path)) {
                return "sandbox: " + toolName + " path '" + path + "' outside workspace";
            }
        }

        if (toolName == "artifact") {
            const std::string root = jsonStringField(paramsJson, "root");
            if (!root.empty() && !isAllowedPath(root))
                return "sandbox: artifact root '" + root + "' outside workspace";
        }

        if (toolName == "web_fetch") {
            std::string url = jsonStringField(paramsJson, "url");
            if (url.empty())
                url = jsonStringField(paramsJson, "endpoint");
            if (!url.empty() && !isHostAllowed(url)) {
                return "sandbox: web_fetch to '" + url + "' blocked (host not in allowed_hosts)";
            }
        }

        // DeepSearchStack tools stay local-stack by default.
        if (toolName.rfind("dss_", 0) == 0) {
            std::string baseUrl = jsonStringField(paramsJson, "base_url");
            if (!baseUrl.empty() && !isLocalhostUrl(baseUrl) && !isHostAllowed(baseUrl)) {
                return "sandbox: dss tool base_url '" + baseUrl +
                       "' blocked; use localhost or allow the host";
            }
            if (toolName == "dss_ingest" && !jsonBoolField(paramsJson, "allow_mutation")) {
                return "sandbox: dss_ingest is mutating; pass allow_mutation=true or disable "
                       "sandbox";
            }
        }

        // Generic gate for unknown/script/manifest tools that carry path or URL
        // params (EVAL2-SANDBOX-006): known meta tools that self-gate are skipped.
        static const std::vector<std::string> kMetaSelfGated = {
            "ask_tool", "plan_todo", "plan", "context_status", "context_remaining",
            "context_compact", "context_unpin", "context_yank", "yank", "apply_patch", "patch",
            "manifest_self", "self_manifest", "manifest_vcs", "manifest_version",
            "manifest_reload", "hot_reload", "disable_builtin", "enable_builtin",
            "reload_manifests", "artifact", "diagram_render", "context_analyze",
            "context_discover", "session_bundle", "sleep"};
        bool metaSkip = false;
        for (const auto& m : kMetaSelfGated)
            if (toolName == m) { metaSkip = true; break; }
        if (!metaSkip) {
            Json::Value root;
            if (parseJsonObject(paramsJson, root)) {
                static const char* kPathKeys[] = {"path", "file", "source", "src", "dest",
                                                  "destination", "target", "root", "cwd",
                                                  "workdir", "file_path",
                                                  "dir", "output"};
                for (const char* key : kPathKeys) {
                    if (root.isMember(key) && root[key].isString()) {
                        const std::string p = root[key].asString();
                        if (!p.empty() && !isAllowedPath(p))
                            return "sandbox: " + toolName + " " + key + " '" + p +
                                   "' outside workspace";
                    } else if (root.isMember(key) && !root[key].isNull() &&
                               !root[key].isString()) {
                        return "sandbox: " + toolName + " " + key + " must be a string path";
                    }
                }
                static const char* kUrlKeys[] = {"url", "endpoint", "base_url", "uri"};
                for (const char* key : kUrlKeys) {
                    if (root.isMember(key) && root[key].isString()) {
                        const std::string u = root[key].asString();
                        if (!u.empty() && !isHostAllowed(u))
                            return "sandbox: " + toolName + " " + key + " '" + u +
                                   "' blocked (host not in allowed_hosts)";
                    }
                }
            }
        }
        return "";
    }

    // Rewrite guest bind paths → host paths in tool params JSON (process mode).
    // Docker/chroot already present the guest path natively via mounts.
    std::string rewritePath(const std::string& rawToolName, const std::string& paramsJson) const {
        if (!enabled || binds.empty())
            return paramsJson;
        const std::string toolName = canonicalToolName(rawToolName);

        if (toolName != "fs_read" && toolName != "fs_write" && toolName != "list" &&
            toolName != "grep" && toolName != "tree" && toolName != "squeezer" &&
            toolName != "context_pin" && toolName != "context_peek" &&
            toolName != "context_unpin") {
            return paramsJson;
        }

        auto path = extractPath(paramsJson);
        if (path.empty())
            return paramsJson;

        std::string rewritten = resolveToHost(path);
        if (rewritten == path)
            return paramsJson;

        return replaceJsonStringField(paramsJson, pathFieldKey(paramsJson), rewritten);
    }

    // Map a guest (or relative) path to the host path it should touch.
    std::string resolveToHost(const std::string& path) const {
        if (path.empty())
            return path;

        fs::path cand = fs::path(path).lexically_normal();
        std::string bestGuest;
        std::string bestHost;
        for (const auto& b : binds) {
            if (b.guest.empty() || b.host.empty())
                continue;
            fs::path g = fs::path(b.guest).lexically_normal();
            if (!pathEqualsOrUnder(cand, g))
                continue;
            // Longest guest prefix wins.
            if (g.string().size() >= bestGuest.size()) {
                bestGuest = g.string();
                bestHost = b.host;
            }
        }
        if (bestGuest.empty())
            return path;

        fs::path g(bestGuest);
        fs::path h(bestHost);
        auto gIt = g.begin(), gEnd = g.end();
        auto cIt = cand.begin(), cEnd = cand.end();
        for (; gIt != gEnd && cIt != cEnd; ++gIt, ++cIt) {
            if (*gIt != *cIt)
                return path;
        }
        fs::path rest;
        for (; cIt != cEnd; ++cIt)
            rest /= *cIt;
        return (h / rest).lexically_normal().string();
    }

   private:
    bool commandAllowedAll() const {
        for (const auto& a : allowedCommands) {
            if (a == "*")
                return true;
        }
        return false;
    }

    bool hostAllowedAll() const {
        for (const auto& h : allowedHosts) {
            if (h == "*")
                return true;
        }
        if (!allowedApiHost.empty() && allowedApiHost == "*")
            return true;
        return false;
    }

    bool isCommandAllowed(const std::string& prog, const std::string& fullCmd) const {
        for (const auto& a : allowedCommands) {
            if (a == "*")
                return true;
            if (a.empty()) continue;
            if (prog == a) return true;
            // Multi-word whitelist entries (e.g. "git status") match only at a
            // command/token boundary — never a raw prefix ("make" must not
            // allow "makeevil").
            if (fullCmd == a) return true;
            if (fullCmd.size() > a.size() && fullCmd.rfind(a, 0) == 0 &&
                std::isspace(static_cast<unsigned char>(fullCmd[a.size()])))
                return true;
            // basename match for absolute whitelist entries
            fs::path ap(a);
            if (!ap.filename().empty() && ap.filename().string() == prog)
                return true;
        }
        return false;
    }

    bool isHostAllowed(const std::string& url) const {
        if (hostAllowedAll())
            return true;

        // Legacy single host
        if (!allowedApiHost.empty() && url.find(allowedApiHost) != std::string::npos)
            return true;

        if (allowedHosts.empty())
            return false;

        std::string host = extractUrlHost(url);
        if (host.empty())
            return false;
        // lowercase
        std::string hostLower = host;
        std::transform(hostLower.begin(), hostLower.end(), hostLower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

        for (auto h : allowedHosts) {
            std::transform(h.begin(), h.end(), h.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (h == "*" || hostLower == h)
                return true;
            // suffix match: allowed "example.com" matches "api.example.com"
            if (hostLower.size() > h.size() && hostLower[hostLower.size() - h.size() - 1] == '.' &&
                hostLower.compare(hostLower.size() - h.size(), h.size(), h) == 0)
                return true;
        }
        return false;
    }

    bool isUnderReadOnlyBind(const std::string& path) const {
        auto forms = pathForms(path);
        // Also check resolved host form
        forms.push_back(canonicalOrLexical(fs::path(resolveToHost(path))));

        for (const auto& b : binds) {
            if (!b.readOnly)
                continue;
            fs::path g = canonicalOrLexical(fs::path(b.guest));
            fs::path h = canonicalOrLexical(fs::path(b.host));
            for (const auto& cand : forms) {
                if (!b.guest.empty() && pathEqualsOrUnder(cand, g)) return true;
                if (!b.host.empty() && pathEqualsOrUnder(cand, h)) return true;
            }
        }
        return false;
    }

    bool isAllowedPath(const std::string& path) const {
        if (path.empty())
            return true;

        // Resolve relative paths and symlinks before checking roots: lexical
        // '..' or a workspace symlink to /etc must not escape the capability.
        std::vector<fs::path> candidates = pathForms(path);
        candidates.push_back(canonicalOrLexical(fs::path(resolveToHost(path))));

        auto roots = collectRoots();
        for (const auto& rootStr : roots) {
            if (rootStr.empty())
                continue;
            fs::path root = canonicalOrLexical(fs::path(rootStr));
            for (const auto& cand : candidates) {
                if (pathEqualsOrUnder(cand, root))
                    return true;
            }
        }
        return false;
    }

    static fs::path canonicalOrLexical(const fs::path& p) {
        if (p.empty()) return p;
        std::error_code ec;
        fs::path c = fs::weakly_canonical(p, ec);
        if (!ec && !c.empty()) return c;
        return p.lexically_normal();
    }

    // Candidate forms for a path: lexical, canonical, relative resolved against
    // cwd and workspace. All must be considered so relative escapes and
    // symlinks cannot pass by matching only one representation.
    std::vector<fs::path> pathForms(const std::string& path) const {
        std::vector<fs::path> out;
        auto add = [&](const fs::path& p) {
            if (p.empty()) return;
            // Canonical only: a lexical workspace/link must not pass when the
            // symlink resolves outside the workspace.
            out.push_back(canonicalOrLexical(fs::absolute(p)));
        };
        fs::path p(path);
        if (p.is_relative()) {
            std::error_code ec;
            add(fs::current_path(ec) / p);
            if (!workspace.empty()) add(fs::path(workspace) / p);
        } else {
            add(p);
        }
        return out;
    }

    std::vector<std::string> collectRoots() const {
        std::vector<std::string> roots;
        auto push = [&](const std::string& p) {
            if (p.empty())
                return;
            std::error_code ec;
            fs::path r = fs::path(p);
            if (r.is_relative())
                r = fs::current_path(ec) / r;
            roots.push_back(r.lexically_normal().string());
        };

        push(workspace);
        for (const auto& p : allowedPaths)
            push(p);
        for (const auto& b : binds) {
            push(b.host);
            // Absolute guest roots (container paths) count when tools use them pre-rewrite.
            if (!b.guest.empty() && b.guest[0] == '/')
                push(b.guest);
        }
        return roots;
    }

    static bool pathEqualsOrUnder(const fs::path& cand, const fs::path& root) {
        if (root.empty())
            return false;
        auto rIt = root.begin(), rEnd = root.end();
        auto cIt = cand.begin(), cEnd = cand.end();
        // Skip empty/"." components that lexically_normal can leave on some roots.
        auto skipNoise = [](fs::path::iterator& it, fs::path::iterator end) {
            while (it != end && (it->empty() || *it == "."))
                ++it;
        };
        skipNoise(rIt, rEnd);
        skipNoise(cIt, cEnd);
        for (; rIt != rEnd; ++rIt, ++cIt) {
            skipNoise(rIt, rEnd);
            skipNoise(cIt, cEnd);
            if (rIt == rEnd)
                break;
            if (cIt == cEnd)
                return false;
            if (*cIt != *rIt)
                return false;
        }
        return true;
    }

    static std::string canonicalToolName(const std::string& name) {
        static const std::map<std::string, std::string> kAliases = {
            {"execute", "exec"}, {"cmd", "exec"}, {"run", "exec"},
            {"search", "grep"}, {"find", "grep"}, {"read", "fs_read"},
            {"cat", "fs_read"}, {"write", "fs_write"}, {"save", "fs_write"},
            {"simple_fs_write", "fs_write"}, {"simple_fs_read", "fs_read"},
            {"fetch", "web_fetch"}, {"curl", "web_fetch"}, {"http", "web_fetch"},
            {"pin", "context_pin"}, {"peek", "context_peek"},
            {"unpin", "context_unpin"}, {"squeeze", "squeezer"},
            {"signatures", "squeezer"}, {"fmap", "squeezer"}, {"dirtree", "tree"},
        };
        auto it = kAliases.find(name);
        return it == kAliases.end() ? name : it->second;
    }

    static bool containsShellMeta(const std::string& cmd) {
        // Conservative: block command chaining/substitution/redirection under a
        // whitelist. Single quoted/dequoted args with spaces are fine.
        return cmd.find(';') != std::string::npos || cmd.find('|') != std::string::npos ||
               cmd.find('&') != std::string::npos || cmd.find('`') != std::string::npos ||
               cmd.find("$(") != std::string::npos || cmd.find('\n') != std::string::npos ||
               cmd.find('>') != std::string::npos || cmd.find('<') != std::string::npos;
    }

    static bool parseJsonObject(const std::string& json, Json::Value& out) {
        Json::CharReaderBuilder rb;
        std::string errs;
        std::unique_ptr<Json::CharReader> reader(rb.newCharReader());
        return reader && reader->parse(json.data(), json.data() + json.size(), &out, &errs) &&
               out.isObject();
    }

    static std::string jsonStringField(const std::string& json, const std::string& field) {
        Json::Value root;
        if (!parseJsonObject(json, root)) return "";
        if (!root.isMember(field)) return "";
        const auto& v = root[field];
        return v.isString() ? v.asString() : std::string();
    }

    static bool jsonBoolField(const std::string& json, const std::string& field) {
        Json::Value root;
        if (!parseJsonObject(json, root)) return false;
        if (!root.isMember(field)) return false;
        return root[field].isBool() ? root[field].asBool() : false;
    }

    static bool isLocalhostUrl(const std::string& url) {
        return url.find("http://localhost") == 0 || url.find("http://127.0.0.1") == 0 ||
               url.find("https://localhost") == 0 || url.find("https://127.0.0.1") == 0 ||
               url.find("http://[::1]") == 0 || url.find("https://[::1]") == 0;
    }

    static std::string extractUrlHost(const std::string& url) {
        // scheme://host[:port]/path]
        auto scheme = url.find("://");
        if (scheme == std::string::npos)
            return "";
        size_t start = scheme + 3;
        // "http://good.com:x@evil.com/" goes to evil.com.
        const size_t at = url.substr(0, std::min(url.find_first_of("/?#\\", start), url.size())).rfind('@');
        if (at != std::string::npos && at >= start) start = at + 1;
        if (start >= url.size())
            return "";
        if (url[start] == '[') {
            auto end = url.find(']', start);
            if (end == std::string::npos)
                return "";
            return url.substr(start + 1, end - start - 1);
        }
        size_t end = start;
        while (end < url.size() && url[end] != '/' && url[end] != ':' && url[end] != '?' &&
               url[end] != '#')
            ++end;
        return url.substr(start, end - start);
    }

    static std::string extractPath(const std::string& json) {
        return jsonStringField(json, pathFieldKey(json));
    }

    static std::string pathFieldKey(const std::string& json) {
        // Every name fs_read and fs_write take for it. One missing here is a way out.
        for (const char* key : {"path", "file", "file_path"})
            if (!jsonStringField(json, key).empty()) return key;
        return "path";
    }

    static std::string extractCommand(const std::string& json) {
        for (const char* key : {"command", "cmd", "input"})
            if (auto cmd = jsonStringField(json, key); !cmd.empty()) return cmd;
        return "";
    }

    static std::string extractArgvProgram(const std::string& json) {
        Json::Value root;
        if (!parseJsonObject(json, root)) return "";
        if (!root.isMember("argv") || !root["argv"].isArray() || root["argv"].empty())
            return "";
        const auto& first = root["argv"][0];
        return first.isString() ? first.asString() : std::string();
    }

    static std::string programName(const std::string& cmd) {
        // Skip env assignments: FOO=bar cmd
        std::string s = cmd;
        while (!s.empty()) {
            auto sp = s.find(' ');
            std::string tok = sp == std::string::npos ? s : s.substr(0, sp);
            if (tok.find('=') != std::string::npos && tok[0] != '/') {
                if (sp == std::string::npos)
                    return tok;
                s = s.substr(sp + 1);
                while (!s.empty() && s[0] == ' ')
                    s.erase(s.begin());
                continue;
            }
            // basename if path
            auto slash = tok.find_last_of('/');
            if (slash != std::string::npos)
                tok = tok.substr(slash + 1);
            return tok;
        }
        return cmd;
    }

    static std::string replaceJsonStringField(const std::string& json, const std::string& field,
                                              const std::string& newVal) {
        Json::Value root;
        if (!parseJsonObject(json, root)) return json;
        if (!root.isMember(field)) return json;
        root[field] = newVal;
        Json::StreamWriterBuilder w;
        w["indentation"] = "";
        return Json::writeString(w, root);
    }
};

// ── Build policy from AgentConfig (manifest-driven) ──────────────────

inline SandboxPolicy makePolicyFromConfig(const AgentConfig& cfg, const std::string& workspacePath) {
    SandboxPolicy p;
    if (!cfg.sandboxConfigured && cfg.sandboxMode == "process" && cfg.sandboxBinds.empty() &&
        cfg.sandboxFiles.empty()) {
        return p;  // disabled
    }

    p.enabled = true;
    p.readOnly = cfg.sandboxReadonly;
    p.allowBwrap = (cfg.sandboxMode.empty() || cfg.sandboxMode == "process");
    p.workspace = workspacePath;
    p.network = cfg.sandboxNetwork.empty() ? "out" : cfg.sandboxNetwork;
    p.binds = cfg.sandboxBinds;

    if (cfg.sandboxCommandsSet) {
        p.allowedCommands = cfg.sandboxAllowedCommands;
    } else if (cfg.sandboxMode == "docker" || cfg.sandboxMode == "chroot") {
        // Isolated runtimes still need a usable default shell surface unless
        // the manifest opted into an empty whitelist.
        p.allowedCommands = {"ls",   "cat",  "head", "tail", "grep", "find", "wc",
                             "echo", "date", "pwd",  "env",  "mkdir", "cp",  "mv",
                             "rm",   "make", "g++",  "gcc",  "python3", "node", "bash"};
    } else {
        // process + sandbox: present without allowed_commands → block exec
        // (most restrictive design default).
        p.allowedCommands.clear();
    }

    if (cfg.sandboxPathsSet) {
        p.allowedPaths = cfg.sandboxAllowedPaths;
    }
    // Always allow bind hosts as path roots (already in policy via binds).

    if (cfg.sandboxHostsSet) {
        p.allowedHosts = cfg.sandboxAllowedHosts;
    } else {
        p.allowedHosts.clear();  // block web_fetch by default when sandbox configured
    }

    return p;
}

// ── Preset sandbox configs (CLI --sandbox / --sandbox-ro) ────────────

inline SandboxPolicy makeHarnessSandbox(const std::string& workspacePath) {
    SandboxPolicy p;
    p.enabled = true;
    p.readOnly = false;
    p.workspace = workspacePath;
    p.allowedHosts = {"*"};  // CLI harness preset is permissive on network
    p.allowedCommands = {
        "ls",   "cat",   "head", "tail",    "grep",  "find", "wc", "echo", "date", "whoami",
        "pwd",  "uname", "env",  "mkdir",   "touch", "cp",   "mv", "rm",
        "make", "g++",   "gcc",  "python3", "node",
    };
    return p;
}

inline SandboxPolicy makeReadOnlySandbox(const std::string& workspacePath) {
    SandboxPolicy p = makeHarnessSandbox(workspacePath);
    p.readOnly = true;
    p.allowedCommands = {
        "ls",   "cat",  "head",   "tail", "grep",  "find", "wc",
        "echo", "date", "whoami", "pwd",  "uname", "env",
    };
    return p;
}

// Merge CLI preset over manifest policy: CLI forces enable + optional RO.
inline SandboxPolicy mergeCliSandbox(SandboxPolicy base, bool cliSandbox, bool cliReadOnly,
                                     const std::string& workspacePath) {
    if (!cliSandbox)
        return base;
    if (!base.enabled) {
        base = cliReadOnly ? makeReadOnlySandbox(workspacePath) : makeHarnessSandbox(workspacePath);
        return base;
    }
    base.enabled = true;
    if (cliReadOnly)
        base.readOnly = true;
    if (base.workspace.empty())
        base.workspace = workspacePath;
    return base;
}

}  // namespace leviathan::sandbox
