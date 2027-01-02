// src/tools/builtins/web_fetch.cpp — web_fetch native builtin
#include "web_fetch.hpp"

#include <curl/curl.h>
#include <unistd.h>

#include <map>
#include <memory>

#include "common.hpp"
#include "html_text.hpp"
#include "net_policy.hpp"

namespace leviathan::tools::builtins {

namespace {

struct Transfer {
    std::string body;
    size_t cap = 0;
    bool cut = false;
    bool viaProxy = false;
    std::string refused;
};

size_t onBody(char* ptr, size_t size, size_t count, void* user) {
    auto* t = static_cast<Transfer*>(user);
    const size_t n = size * count, take = std::min(n, t->cap - t->body.size());
    t->body.append(ptr, take);
    if (take == n) return n;
    t->cut = true;
    return 0;  // enough: stop the download instead of throwing the rest away
}

int onProgress(void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t) { return runIsActive() ? 0 : 1; }

curl_socket_t onSocket(void* user, curlsocktype, curl_sockaddr* a) {
    auto* t = static_cast<Transfer*>(user);
    // Through a proxy this is the proxy's address, and the proxy resolves names.
    if (!t->viaProxy) {
        t->refused = net::refuseAddress(&a->addr, net::Policy::global());
        if (!t->refused.empty()) return CURL_SOCKET_BAD;
    }
    return ::socket(a->family, a->socktype | SOCK_CLOEXEC, a->protocol);
}

bool proxySet(const std::string& url) {
    const bool tls = url.rfind("https://", 0) == 0;
    for (const char* k : {tls ? "https_proxy" : "http_proxy", tls ? "HTTPS_PROXY" : "", "all_proxy", "ALL_PROXY"})
        if (const char* v = *k ? std::getenv(k) : nullptr; v && *v) return true;
    return false;
}

std::string hostPart(const std::string& url) {
    const size_t a = url.find("://") + 3;
    return askLower(url.substr(a, url.find_first_of("/?#", a) - a));
}

bool validUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const size_t n = c < 0x80 ? 1 : c >> 5 == 6 ? 2 : c >> 4 == 14 ? 3 : c >> 3 == 30 ? 4 : 0;
        if (!n) return false;
        if (i + n > s.size()) return s.size() - i < 4;  // cut mid-character at the cap
        for (size_t k = 1; k < n; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        i += n;
    }
    return true;
}

std::string latin1ToUtf8(const std::string& s) {
    std::string out;
    for (char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x80) out += ch;
        else {
            out += static_cast<char>(0xC0 | c >> 6);
            out += static_cast<char>(0x80 | (c & 63));
        }
    }
    return out;
}

}  // namespace

std::string web_fetch(const Json::Value& p) {
    std::string url = askTrim(argStr(p, {"url"}));
    if (url.empty()) return jsonErr("url is required");
    if (url.find("://") == std::string::npos) url = "https://" + url;
    std::string method = argStr(p, {"method"}, arg(p, {"data", "body"}).isNull() ? "GET" : "POST");
    for (char& c : method) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    static const char* kMethods[] = {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD"};
    if (std::none_of(std::begin(kMethods), std::end(kMethods), [&](const char* m) { return method == m; }))
        return jsonErr("method " + method + " isn't supported (GET, POST, PUT, PATCH, DELETE, HEAD)");
    std::string data = argStr(p, {"data", "body"});
    std::map<std::string, std::string> headers;
    bool typed = false;
    const Json::Value& given = arg(p, {"headers"});
    if (given.isObject())
        for (const auto& k : given.getMemberNames()) {
            const std::string v = askText(given[k]);
            if ((k + v).find_first_of("\r\n") != std::string::npos)
                return jsonErr("header " + k.substr(0, k.find_first_of("\r\n")) + " holds a line break");
            headers[k] = v;
            typed = typed || askLower(k) == "content-type";
        }
    if (!data.empty() && !typed) headers["Content-Type"] = "application/json";

    const int timeout = std::clamp(argInt(p, {"timeout"}, 30), 1, 120);
    const int connect = std::clamp(argInt(p, {"connect_timeout"}, 10), 1, timeout);
    const bool follow = argBool(p, {"follow_redirects"}, true);
    const bool raw = argBool(p, {"raw"}, false);
    const auto& policy = net::Policy::global();

    static const bool ready = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(ready ? curl_easy_init() : nullptr, curl_easy_cleanup);
    if (!curl) return jsonErr("curl can't start");
    CURL* c = curl.get();

    Transfer t;
    t.cap = static_cast<size_t>(std::clamp(argInt(p, {"max_bytes"}, 1024 * 1024), 1, 10 * 1024 * 1024));
    const std::string asked = url;
    long status = 0;
    CURLcode res = CURLE_OK;
    double total = 0;
    std::string contentType;
    // Redirects are followed here and not by curl, so each hop is checked.
    for (int hop = 0;; ++hop) {
        const std::string no = net::refuseUrl(url, policy);
        if (!no.empty()) return jsonErr(hop ? asked + " redirects, and " + no : no);
        // Set by the dispatcher for a sandboxed agent, never by the model.
        if (p.isMember("_allowed_hosts") && !net::hostIn(url, argList(p, {"_allowed_hosts"})))
            return jsonErr((hop ? asked + " redirects to " : "") + url + ", and that host isn't in this agent's allowed_hosts");
        t.body.clear();
        t.cut = false;
        t.viaProxy = proxySet(url);
        curl_slist* list = nullptr;
        for (const auto& [k, v] : headers) list = curl_slist_append(list, (k + (v.empty() ? ";" : ": " + v)).c_str());
        curl_easy_reset(c);
        curl_easy_setopt(c, CURLOPT_URL, url.c_str());
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(c, CURLOPT_TIMEOUT, static_cast<long>(timeout));
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, static_cast<long>(connect));
        curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
        curl_easy_setopt(c, CURLOPT_USERAGENT, argStr(p, {"user_agent"}, "leviathan/1.0").c_str());
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onBody);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &t);
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, onProgress);
        curl_easy_setopt(c, CURLOPT_OPENSOCKETFUNCTION, onSocket);
        curl_easy_setopt(c, CURLOPT_OPENSOCKETDATA, &t);
        if (list) curl_easy_setopt(c, CURLOPT_HTTPHEADER, list);
        if (method == "HEAD") curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
        else if (method != "GET" || !data.empty()) {
            curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, static_cast<long>(data.size()));
            curl_easy_setopt(c, CURLOPT_POSTFIELDS, data.c_str());
            curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method.c_str());
        }
        res = curl_easy_perform(c);
        char* text = nullptr;
        double took = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_getinfo(c, CURLINFO_CONTENT_TYPE, &text);
        contentType = text ? text : "";
        curl_easy_getinfo(c, CURLINFO_TOTAL_TIME, &took);
        total += took;
        char* next = nullptr;
        curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &next);
        const std::string to = next ? next : "";
        curl_slist_free_all(list);
        if (res != CURLE_OK || !follow || to.empty()) break;
        if (hop >= policy.max_redirects)
            return jsonErr(asked + " redirects more than " + std::to_string(policy.max_redirects) + " times, last to " + to);
        if (status == 303 || ((status == 301 || status == 302) && method == "POST")) {
            method = "GET";
            data.clear();
            headers.erase("Content-Type");
        }
        // A token meant for one host stays there.
        if (hostPart(to) != hostPart(url)) {
            if (!data.empty() && p["_has_secret"].asBool())
                return jsonErr(asked + " redirects to " + to + ". The request holds a secret, so its body was not sent on to another host");
            headers.clear();
        }
        url = to;
    }

    const bool ok = res == CURLE_OK || (t.cut && status > 0);
    Json::Value r;
    r["success"] = ok && status >= 200 && status < 400;
    r["status"] = static_cast<int>(status);
    r["url"] = url;
    r["bytes"] = static_cast<Json::UInt64>(t.body.size());
    r["truncated"] = t.cut;
    r["elapsed_ms"] = static_cast<Json::Int64>(total * 1000);
    if (!contentType.empty()) r["content_type"] = contentType;
    if (!ok) {
        r["error"] = res == CURLE_ABORTED_BY_CALLBACK ? "stopped by the operator"
                     : !t.refused.empty()             ? t.refused
                     : res == CURLE_OPERATION_TIMEDOUT
                         ? "no complete answer from " + hostPart(url) + " in " +
                               std::to_string(total < connect + 1 ? connect : timeout) + " s (timeout, connect_timeout)"
                         : std::string(curl_easy_strerror(res)) + ": " + url;
        return jsonStr(r);
    }
    if (status >= 400 || status < 200) r["error"] = "HTTP " + std::to_string(status) + " from " + url;

    std::string body = std::move(t.body), notes;
    const std::string type = askLower(contentType);
    const bool html = type.find("html") != std::string::npos ||
                      (type.empty() && askLower(body.substr(0, 512)).find("<html") != std::string::npos);
    if (looksBinary(body)) {
        notes = note((contentType.empty() ? "binary" : contentType) + ", " + humanBytes(body.size()) +
                     (t.cut ? " or more" : "") + ", not shown. exec with curl -o saves it");
        body.clear();
    } else {
        if (!validUtf8(body)) body = latin1ToUtf8(body);
        if (html && !raw) {
            body = htmlToText(body, url);
            notes += note("text of the page. raw: true gives the HTML");
        }
        if (t.cut) notes += note("only the first " + humanBytes(t.cap) + ". max_bytes takes up to 10485760");
    }
    if (url != asked) notes += note("redirected to " + url);
    if (body.empty() && notes.empty()) notes = note("HTTP " + std::to_string(status) + ", empty body");
    r["content"] = body + (body.empty() || body.back() == '\n' || notes.empty() ? "" : "\n") + notes;
    r["_card"] = "HTTP " + std::to_string(status) + "  ·  " + humanBytes(r["bytes"].asUInt64()) +
                 (contentType.empty() ? "" : "  ·  " + contentType) + "\n" + r["content"].asString();
    return jsonStr(r);
}

// The card shows the finished text. Half a page of HTML source helps nobody.
std::string webFetchStreaming(const Json::Value& p, const std::function<void(const std::string&, bool)>&) {
    return web_fetch(p);
}

}  // namespace leviathan::tools::builtins
