#include "src/auth/auth_http.hpp"

#include <curl/curl.h>

#include "src/providers/error_text.hpp"

namespace leviathan::auth {

std::string hostOf(const std::string& url) {
    const size_t at = url.find("://");
    if (at == std::string::npos) return "";
    return url.substr(at + 3, url.find_first_of(":/?#", at + 3) - at - 3);
}

bool safeUrl(const std::string& url) {
    for (unsigned char c : url)
        if (c <= 32 || c == 127 || c == '"' || c == '\'' || c == '\\' || c == '<' || c == '>' || c == '`') return false;
    const size_t at = url.find("://");
    const std::string host = hostOf(url);
    if (at == std::string::npos || host.empty()) return false;
    const std::string authority = url.substr(at + 3, url.find_first_of("/?#", at + 3) - at - 3);
    if (authority.find('@') != std::string::npos) return false;
    const std::string scheme = url.substr(0, at);
    return scheme == "https" || (scheme == "http" && (host == "127.0.0.1" || host == "localhost"));
}

std::string Reply::error() const {
    const Json::Value j = json();
    const Json::Value& e = j["error"];
    if (e.isString()) return e.asString();
    return str(e, "code");
}

std::string Reply::said() const {
    if (!status) return trouble;
    const Json::Value j = json();
    std::string s = str(j, "error_description");
    if (s.empty()) s = str(j["error"], "message");
    if (s.empty()) s = str(j, "message");
    if (s.empty()) s = error();
    if (s.empty()) return "HTTP " + std::to_string(status);
    return oneLine(providers::scrubErrorText(s));
}

namespace {

size_t take(char* data, size_t size, size_t count, void* to) {
    auto& body = *static_cast<std::string*>(to);
    if (body.size() + size * count > (1u << 20)) return 0;
    body.append(data, size * count);
    return size * count;
}

int stop(void* with, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto& cancel = *static_cast<const Cancel*>(with);
    return cancel && cancel() ? 1 : 0;
}

Reply send(const std::string& url, const std::string* body, const std::string& bearer,
           const Cancel& cancel, int seconds) {
    Reply r;
    if (!safeUrl(url)) {
        r.trouble = "not a safe address";
        return r;
    }
    CURL* c = curl_easy_init();
    if (!c) {
        r.trouble = "libcurl didn't start";
        return r;
    }
    curl_slist* h = curl_slist_append(nullptr, "Accept: application/json");
    h = curl_slist_append(h, "User-Agent: leviathan/3.1");
    if (body) h = curl_slist_append(h, "Content-Type: application/x-www-form-urlencoded");
    if (!bearer.empty()) h = curl_slist_append(h, ("Authorization: Bearer " + bearer).c_str());
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    if (body) {
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body->c_str());
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, static_cast<long>(body->size()));
    }
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, static_cast<long>(seconds));
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, take);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &r.body);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, stop);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &cancel);
    if (url.rfind("http://", 0) == 0) curl_easy_setopt(c, CURLOPT_NOPROXY, "*");  // this machine, see safeUrl
    const CURLcode rc = curl_easy_perform(c);
    curl_off_t up = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &r.status);
    curl_easy_getinfo(c, CURLINFO_SIZE_UPLOAD_T, &up);
    r.sent = up > 0 || r.status > 0;
    if (rc != CURLE_OK) {
        r.status = 0;
        r.body.clear();
        r.cancelled = rc == CURLE_ABORTED_BY_CALLBACK;
        const std::string host = hostOf(url);
        switch (rc) {
            case CURLE_ABORTED_BY_CALLBACK: r.trouble = "stopped"; break;
            case CURLE_COULDNT_RESOLVE_HOST:
            case CURLE_COULDNT_RESOLVE_PROXY: r.trouble = "can't find " + host + ", is the network up?"; break;
            case CURLE_COULDNT_CONNECT: r.trouble = "can't reach " + host; break;
            case CURLE_OPERATION_TIMEDOUT: r.trouble = host + " didn't answer"; break;
            case CURLE_PEER_FAILED_VERIFICATION: r.trouble = host + " has a certificate that doesn't check out"; break;
            default: r.trouble = std::string(curl_easy_strerror(rc)) + " at " + host;
        }
    }
    curl_slist_free_all(h);
    curl_easy_cleanup(c);
    return r;
}

}  // namespace

Reply httpGet(const std::string& url, const std::string& bearer, const Cancel& cancel, int seconds) {
    return send(url, nullptr, bearer, cancel, seconds);
}

Reply httpForm(const std::string& url, const Form& form, const Cancel& cancel, int seconds) {
    std::string body;
    for (const auto& [k, v] : form) body += (body.empty() ? "" : "&") + urlQuote(k) + "=" + urlQuote(v);
    return send(url, &body, "", cancel, seconds);
}

}  // namespace leviathan::auth
