#include "src/auth/auth_store.hpp"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>


namespace fs = std::filesystem;

namespace leviathan::auth {

int64_t now() { return static_cast<int64_t>(std::time(nullptr)); }

std::string storePath() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0]) return std::string(xdg) + "/leviathan/auth.json";
    const char* home = std::getenv("HOME");
    return home && home[0] ? std::string(home) + "/.config/leviathan/auth.json" : std::string();
}

namespace {

constexpr int64_t kRenewEarly = 300;  // seconds before it runs out

bool wait(int ms, const Cancel& cancel) {
    if (cancel && cancel()) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    return true;
}

// One writer at a time, in this leviathan and in the others.
class Lock {
   public:
    Lock(const std::string& store, int mostMs, const Cancel& cancel) {
        fd_ = ::open((store + ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd_ < 0) return;
        for (int waited = 0; ::flock(fd_, LOCK_EX | LOCK_NB) != 0; waited += 25)
            if (errno != EWOULDBLOCK || waited >= mostMs || !wait(25, cancel)) {
                ::close(fd_);
                fd_ = -1;
                return;
            }
    }
    ~Lock() {
        if (fd_ >= 0) ::close(fd_);  // lets go of the lock too
    }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    bool held() const { return fd_ >= 0; }

   private:
    int fd_ = -1;
};

// The file as it is now. No file is an empty one. Parsed again only when it
// changed: it is asked for with every request and every frame of the page.
bool readStore(Json::Value& root, std::string* err) {
    struct Cached {
        std::mutex mu;
        std::string path;
        struct stat st {};
        Json::Value root;
    };
    static Cached c;
    const std::string path = storePath();
    root = Json::Value(Json::objectValue);
    if (path.empty()) {
        if (err) *err = "no HOME, so nowhere to keep a sign-in";
        return false;
    }
    std::lock_guard<std::mutex> l(c.mu);
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (errno == ENOENT || errno == ENOTDIR) return true;
        if (err) *err = "can't read " + path + ": " + std::strerror(errno);
        return false;
    }
    struct stat st {};
    ::fstat(fd, &st);
    if (c.path == path && st.st_ino == c.st.st_ino && st.st_size == c.st.st_size &&
        st.st_mtim.tv_sec == c.st.st_mtim.tv_sec && st.st_mtim.tv_nsec == c.st.st_mtim.tv_nsec) {
        ::close(fd);
        root = c.root;
        return true;
    }
    // Made by hand or copied: nobody else has to read it.
    if ((st.st_mode & 077) && st.st_uid == ::geteuid()) (void)!::fchmod(fd, 0600);
    std::string text;
    char buf[8192];
    for (ssize_t n; (n = ::read(fd, buf, sizeof buf)) > 0;) text.append(buf, static_cast<size_t>(n));
    ::close(fd);
    Json::Value v;
    Json::CharReaderBuilder rb;
    std::string why;
    std::istringstream in(text);
    if (!text.empty() && (!Json::parseFromStream(rb, in, &v, &why) || !v.isObject() ||
                          (v.isMember("accounts") && !v["accounts"].isObject() && !v["accounts"].isNull()))) {
        if (err) *err = path + " isn't what leviathan wrote there. Mend it or move it away, nothing is written over it";
        return false;
    }
    c.path = path, c.st = st, c.root = v.isObject() ? v : Json::Value(Json::objectValue);
    root = c.root;
    return true;
}

// Whole and at once: a new file beside it, then a rename. A link stays a link.
bool writeStore(const Json::Value& root, std::string& err) {
    std::error_code ec;
    const fs::path path = fs::weakly_canonical(storePath(), ec);
    if (ec) {
        err = "can't write " + storePath() + ": " + ec.message();
        return false;
    }
    Json::StreamWriterBuilder w;
    w["indentation"] = "  ";
    const std::string text = Json::writeString(w, root) + "\n";
    std::string tmp = path.string() + ".XXXXXX";
    const int fd = ::mkstemp(&tmp[0]);  // 0600 from the start
    if (fd < 0) {
        err = "can't write beside " + path.string() + ": " + std::strerror(errno);
        return false;
    }
    size_t at = 0;
    while (at < text.size()) {
        const ssize_t n = ::write(fd, text.data() + at, text.size() - at);
        if (n <= 0) break;
        at += static_cast<size_t>(n);
    }
    const bool full = at == text.size() && ::fchmod(fd, 0600) == 0 && ::fsync(fd) == 0;
    const int bad = errno;
    ::close(fd);
    if (full && ::rename(tmp.c_str(), path.c_str()) == 0) return true;
    err = "can't write " + path.string() + ": " + std::strerror(full ? errno : bad);
    ::unlink(tmp.c_str());
    return false;
}

bool ensureFolder(std::string& err) {
    const fs::path dir = fs::path(storePath()).parent_path();
    std::error_code ec;
    if (dir.empty()) {
        err = "no HOME, so nowhere to keep a sign-in";
        return false;
    }
    if (fs::is_directory(dir, ec)) return true;
    fs::create_directories(dir, ec);
    if (ec) {
        err = "can't make " + dir.string() + ": " + ec.message();
        return false;
    }
    fs::permissions(dir, fs::perms::owner_all, ec);
    return true;
}

bool change(const std::function<void(Json::Value&)>& how, std::string& err) {
    if (!ensureFolder(err)) return false;
    // A renewal holds the lock while it talks to the provider.
    Lock lock(storePath(), 45000, {});
    if (!lock.held()) {
        err = "another leviathan is holding " + storePath() + ".lock";
        return false;
    }
    Json::Value root;
    if (!readStore(root, &err)) return false;
    how(root);
    root["version"] = 1;
    return writeStore(root, err);
}

Json::Value toJson(const Account& a) {
    Json::Value v(Json::objectValue);
    v["type"] = a.oauth ? "oauth" : "key";
    v[a.oauth ? "access" : "key"] = a.access;
    if (!a.refresh.empty()) v["refresh"] = a.refresh;
    if (!a.client.empty()) v["client"] = a.client;
    if (!a.who.empty()) v["who"] = a.who;
    if (a.expires) v["expires"] = Json::Int64(a.expires);
    if (a.lifetime) v["lifetime"] = Json::Int64(a.lifetime);
    if (!a.ended.empty()) v["ended"] = a.ended;
    return v;
}

int64_t whole(const Json::Value& v) { return v.isNumeric() ? static_cast<int64_t>(v.asDouble()) : 0; }

Account fromJson(const std::string& id, const Json::Value& v) {
    Account a;
    a.provider = id;
    a.oauth = str(v, "type") == "oauth";
    a.access = str(v, a.oauth ? "access" : "key");
    a.refresh = str(v, "refresh");
    a.client = str(v, "client");
    a.who = str(v, "who");
    a.ended = str(v, "ended");
    a.expires = whole(v["expires"]);
    a.lifetime = whole(v["lifetime"]);
    return a;
}

bool runsOut(const Account& a) {
    if (!a.oauth || !a.expires) return false;
    // A token that lives ten minutes isn't renewed five minutes early.
    const int64_t early = a.lifetime > 0 ? std::min(kRenewEarly, a.lifetime / 4) : kRenewEarly;
    return a.expires - early <= now();
}

// ── renewing ──

struct Renewal {
    bool ok = false;
    bool ended = false;  // it never will be again
    std::string why;
    Account account;
};

Renewal renew(const std::string& id, const std::string& refused, const Cancel& cancel) {
    Renewal r;
    // Several sessions ran into the same dead network: one of them asked.
    struct Failed {
        std::chrono::steady_clock::time_point at;
        std::string refresh, why;
    };
    static std::mutex mu;
    static std::map<std::string, Failed> failed;

    Lock lock(storePath(), 45000, cancel);
    Json::Value root;
    if (!lock.held() || !readStore(root, &r.why)) {
        if (r.why.empty()) r.why = cancel && cancel() ? "stopped" : "another leviathan is still renewing it";
        return r;
    }
    if (!root["accounts"].isObject() || !root["accounts"].isMember(id)) {
        r.ended = true;
        r.why = "you signed out";
        return r;
    }
    Account a = r.account = fromJson(id, root["accounts"][id]);
    // Somebody was faster, or signed in again meanwhile.
    if (!runsOut(a) && a.ended.empty() && a.access != refused) {
        r.ok = true;
        return r;
    }
    auto end = [&](const std::string& why) {
        r.ended = true;
        r.why = why;
        a.ended = why;
        root["accounts"][id] = toJson(a);
        std::string err;
        writeStore(root, err);
        r.account = a;
        return r;
    };
    if (!a.ended.empty()) {
        r.ended = true;
        r.why = a.ended;
        return r;
    }
    if (a.refresh.empty()) return end("it ran out, and it came without a way to renew it");
    {
        std::lock_guard<std::mutex> l(mu);
        const auto it = failed.find(id);
        if (it != failed.end() && it->second.refresh == a.refresh &&
            std::chrono::steady_clock::now() - it->second.at < std::chrono::seconds(5)) {
            r.why = it->second.why;
            return r;
        }
    }
    const Provider* p = provider(id);
    if (!p) return end("this leviathan doesn't know how to renew it");
    const Form form = {{"grant_type", "refresh_token"}, {"refresh_token", a.refresh}, {"client_id", a.client}};
    Reply got;
    for (int tries = 0; tries < 3; ++tries) {
        if (tries && !wait(300 * tries, cancel)) break;
        got = httpForm(endpoint(p->server + p->token), form, cancel, 20);
        // Asked again only if it can't have been spent: it works once.
        if (got.cancelled || (got.status == 0 && got.sent) || (got.status > 0 && got.status < 500)) break;
    }
    const Json::Value j = got.json();
    const std::string access = str(j, "access_token");
    if (got.ok() && !access.empty()) {
        const int64_t t = now(), life = whole(j["expires_in"]);
        a.access = access;
        if (!str(j, "refresh_token").empty()) a.refresh = str(j, "refresh_token");
        a.expires = life > 0 ? t + life : whole(claims(access)["exp"]);
        a.lifetime = life > 0 ? life : std::max<int64_t>(0, a.expires - t);
        root["accounts"][id] = toJson(a);
        r.ok = true;
        r.account = a;
        // Not saved is not lost for this request, but the next one has to know.
        if (!writeStore(root, r.why)) r.why = "renewed, but not saved: " + r.why;
        return r;
    }
    static const char* const over[] = {"invalid_grant", "invalid_refresh_token", "token_expired", "refresh_token_expired",
                                       "refresh_token_invalidated", "refresh_token_reused", "invalid_client", "unauthorized_client"};
    const std::string e = got.error();
    for (const char* o : over)
        if (e == o) return end("the provider doesn't renew it any more (" + e + ")");
    r.why = got.status ? "the sign-in server says: " + got.said() : got.trouble;
    if (!got.cancelled) {
        std::lock_guard<std::mutex> l(mu);
        failed[id] = {std::chrono::steady_clock::now(), a.refresh, r.why};
    }
    return r;
}

Credential fromAccount(const Account& a) {
    Credential c;
    c.key = a.access;
    c.source = "leviathan";
    c.who = a.who;
    c.expires = a.expires;
    c.own = true;
    c.oauth = a.oauth;
    c.problem = a.ended;
    c.expired = a.expires > 0 && a.expires <= now();
    return c;
}

// ── the places that were read before ──

// Seconds, milliseconds, or "2027-01-02T13:37:29.5Z" as the Grok CLI writes it.
int64_t when(const Json::Value& v) {
    if (v.isNumeric() || (v.isString() && v.asString().find('T') == std::string::npos)) {
        const double t = v.isNumeric() ? v.asDouble() : std::strtod(v.asCString(), nullptr);
        return static_cast<int64_t>(t > 1e12 ? t / 1000 : t);
    }
    if (!v.isString()) return 0;
    std::tm tm{};
    const char* rest = ::strptime(v.asCString(), "%Y-%m-%dT%H:%M:%S", &tm);
    if (!rest) return 0;
    int64_t t = static_cast<int64_t>(::timegm(&tm));
    while (*rest == '.' || (*rest >= '0' && *rest <= '9')) ++rest;
    int h = 0, m = 0;
    if ((*rest == '+' || *rest == '-') && std::sscanf(rest + 1, "%2d:%2d", &h, &m) == 2)
        t -= (*rest == '+' ? 1 : -1) * (h * 3600 + m * 60);
    return t;
}

Json::Value readJsonFile(const std::string& path) {
    std::ifstream in(path);
    if (!in) return Json::Value(Json::objectValue);
    std::ostringstream text;
    text << in.rdbuf();
    return parseJson(text.str());
}

std::string shellSecret(const std::string& home, const std::string& var) {
    std::ifstream f(home + "/.config/zsh/secrets.zsh");
    const std::string key = var + "=";
    for (std::string line; std::getline(f, line);) {
        const size_t p = line.find(key);
        if (p == std::string::npos) continue;
        std::string pre = line.substr(0, p);
        while (!pre.empty() && (pre.back() == ' ' || pre.back() == '\t')) pre.pop_back();
        if (p && pre != "export" && pre != "typeset -x" && pre != "declare -x") continue;
        std::string v = line.substr(p + key.size());
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r')) v.pop_back();
        if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'') && v.back() == v.front()) v = v.substr(1, v.size() - 2);
        return v;
    }
    return "";
}

}  // namespace

// ── auth.json ──

bool loadAccount(const std::string& id, Account& out, std::string* err) {
    Json::Value root;
    if (!readStore(root, err) || !root["accounts"].isObject() || !root["accounts"][id].isObject()) return false;
    out = fromJson(id, root["accounts"][id]);
    return !out.access.empty();
}

bool saveAccount(const Account& a, std::string& err) {
    return change([&](Json::Value& root) { root["accounts"][a.provider] = toJson(a); }, err);
}

bool forgetAccount(const std::string& id, std::string& err) {
    return change([&](Json::Value& root) {
        if (root["accounts"].isObject()) root["accounts"].removeMember(id);
    }, err);
}

// ── what signs a request ──

std::vector<Credential> borrowed(const std::string& name, const std::string& envVar) {
    std::vector<Credential> out;
    const char* h = std::getenv("HOME");
    const std::string home = h ? h : "";
    const auto add = [&](const std::string& key, const std::string& source, int64_t expires = 0) {
        if (key.empty()) return;
        Credential c;
        c.key = key;
        c.source = source;
        c.expires = expires;
        // A minute of room: not one that dies in the middle of an answer.
        c.expired = expires > 0 && expires < now() + 60;
        out.push_back(c);
    };
    const auto env = [&](const char* var) {
        const char* v = std::getenv(var);
        if (v && v[0]) add(v, var);
    };
    const auto firstOf = [](const Json::Value& o, std::initializer_list<const char*> keys) {
        for (const char* k : keys)
            if (std::string v = str(o, k); !v.empty()) return v;
        return std::string();
    };
    Json::Value pi;
    const auto fromPi = [&](std::initializer_list<const char*> ids, std::initializer_list<const char*> keys) {
        if (home.empty()) return;
        if (pi.isNull()) pi = readJsonFile(home + "/.pi/agent/auth.json");
        for (const char* id : ids)
            if (pi[id].isObject()) add(firstOf(pi[id], keys), "~/.pi/agent/auth.json", when(pi[id]["expires"]));
    };
    const auto fromShell = [&](const char* var) {
        if (!home.empty()) add(shellSecret(home, var), "secrets.zsh");
    };

    if (name == "anthropic" || envVar == "ANTHROPIC_API_KEY") {
        env("ANTHROPIC_API_KEY");
        env("ANTHROPIC_AUTH_TOKEN");
        fromPi({"anthropic", "claude"}, {"access", "key", "access_token"});
        fromShell("ANTHROPIC_API_KEY");
        return out;
    }
    if (name == "gemini" || name == "google" || name == "google-gemini" || envVar == "GEMINI_API_KEY") {
        env("GEMINI_API_KEY");
        env("GOOGLE_API_KEY");
        fromPi({"gemini", "google"}, {"access", "key", "access_token"});
        // A Google sign-in token isn't an AI Studio key: then pi isn't asked.
        const auto pis = std::find_if(out.begin(), out.end(), [](const Credential& c) { return c.source[0] == '~'; });
        if (pis != out.end() && pis->key.find("ya29.") != std::string::npos) out.erase(pis, out.end());
        fromShell("GEMINI_API_KEY");
        fromShell("GOOGLE_API_KEY");
        return out;
    }
    // OpenCode has two keys: OPENCODE_API_KEY (Zen) and OPENCODE_GO_API_KEY
    // (Go). Go takes its own first, or a stale Zen key would hide a good one.
    if (envVar == "OPENCODE_GO_API_KEY") {
        env("OPENCODE_GO_API_KEY");
        env("OPENCODE_API_KEY");
        return out;
    }
    if (!envVar.empty()) env(envVar.c_str());
    if (envVar == "OPENAI_API_KEY") {
        // pi keeps its own fresh, so it goes before an older ~/.codex.
        fromPi({"openai-codex"}, {"access", "key", "access_token"});
        if (home.empty()) return out;
        const Json::Value codex = readJsonFile(home + "/.codex/auth.json");
        add(str(codex, "OPENAI_API_KEY"), "~/.codex/auth.json");
        add(str(codex["tokens"], "access_token"), "~/.codex/auth.json", whole(claims(str(codex["tokens"], "access_token"))["exp"]));
    }
    if (envVar == "XAI_API_KEY") {
        env("XAI_AUTH_TOKEN");
        const std::initializer_list<const char*> keys = {"key", "access", "access_token", "token"};
        fromPi({"xai", "x-ai", "xai-auth", "grok"}, keys);
        if (home.empty()) return out;
        const Json::Value grok = readJsonFile(home + "/.grok/auth.json");
        for (const char* scope : {"https://auth.x.ai::b1a00492-073a-47ea-816f-4c329264a828", "https://accounts.x.ai/sign-in"})
            if (grok[scope].isObject())
                add(firstOf(grok[scope], keys), "~/.grok/auth.json",
                    when(grok[scope].isMember("expires_at") ? grok[scope]["expires_at"] : grok[scope]["expires"]));
        add(firstOf(grok, {"access_token", "token"}), "~/.grok/auth.json");
    }
    return out;
}

namespace {
// Only Grok's are left out when they ran out, as before: the others have no
// second place to look, and the provider's own refusal says more.
bool usable(const std::string& envVar, const Credential& c) { return !c.expired || envVar != "XAI_API_KEY"; }

Credential firstBorrowed(const std::string& name, const std::string& envVar) {
    for (const auto& c : borrowed(name, envVar))
        if (usable(envVar, c)) return c;
    return {};
}
Credential last(const std::string& fallback) {
    Credential c;
    c.key = fallback;
    c.source = fallback.empty() ? "" : "no key needed";
    return c;
}
}  // namespace

Credential lookup(const std::string& name, const std::string& envVar, const std::string& fallback) {
    Account a;
    if (loadAccount(name, a)) return fromAccount(a);
    const Credential c = firstBorrowed(name, envVar);
    return c.key.empty() ? last(fallback) : c;
}

Credential forRequest(const std::string& name, const std::string& envVar, const std::string& fallback,
                      const std::string& refused, const Cancel& cancel) {
    Credential c = lookup(name, envVar, fallback);
    if (!c.own || !c.oauth || !c.problem.empty()) return c;
    Account a;
    if (!loadAccount(name, a)) return c;
    if (!runsOut(a) && (refused.empty() || a.access != refused)) return fromAccount(a);
    const Renewal r = renew(name, refused, cancel);
    c = fromAccount(r.account.access.empty() ? a : r.account);
    if (r.ok) return c;
    // It still works for a while: this request goes, the next one tries again.
    if (!r.ended && !c.expired && a.access != refused) return c;
    c.problem = r.why;
    c.passing = !r.ended;
    return c;
}

bool ownAddress(const Provider& p, const std::string& url) {
    if (!safeUrl(url)) return false;
    if (!testServer().empty() && url.rfind(testServer() + "/", 0) == 0) return true;
    const std::string host = hostOf(url), below = "." + p.domain;
    return url.rfind("https://", 0) == 0 &&
           (host == p.domain || (host.size() > below.size() && host.compare(host.size() - below.size(), below.size(), below) == 0));
}

bool refusesToken(const std::string& name, long status, const std::string& body) {
    if (status == 401) return true;
    if (name != "xai" || (status != 403 && status != 400)) return false;
    for (const char* said : {"unauthenticated", "could not be validated", "expired"})
        if (body.find(said) != std::string::npos) return true;
    return false;
}

}  // namespace leviathan::auth
