// src/tools/builtins/net_policy.cpp — see net_policy.hpp for the contract.
#include "net_policy.hpp"

#include <arpa/inet.h>
#include <curl/curl.h>
#include <json/json.h>
#include <netinet/in.h>

#include <cstdlib>
#include <cstring>
#include <fstream>

#include "../ask_protocol.hpp"

namespace leviathan::tools::builtins::net {

namespace {

// "x.evil.com" matches "evil.com"; "evil.com.attacker.com" and "notevil.com" don't.
bool under(const std::string& host, std::string domain) {
    while (!domain.empty() && domain[0] == '.') domain.erase(0, 1);
    if (domain.empty()) return false;
    if (host == domain) return true;
    return host.size() > domain.size() &&
           host.compare(host.size() - domain.size(), domain.size(), domain) == 0 &&
           host[host.size() - domain.size() - 1] == '.';
}

std::string hostOf(const std::string& url) {
    CURLU* h = curl_url();
    char* host = nullptr;
    std::string out;
    if (h && curl_url_set(h, CURLUPART_URL, url.c_str(), 0) == CURLUE_OK &&
        curl_url_get(h, CURLUPART_HOST, &host, 0) == CURLUE_OK && host)
        out = askLower(host);
    curl_free(host);
    curl_url_cleanup(h);
    while (!out.empty() && out.back() == '.') out.pop_back();
    return out;
}

enum class Range { Public, Private, LinkLocal };

Range rangeV4(uint32_t ip) {
    const unsigned a = ip >> 24, b = ip >> 16 & 255;
    if (a == 169 && b == 254) return Range::LinkLocal;
    if (a == 0 || a == 10 || a == 127 || (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168) ||
        (a == 100 && b >= 64 && b < 128))
        return Range::Private;
    return Range::Public;
}

Range rangeV6(const in6_addr& a) {
    if (IN6_IS_ADDR_V4MAPPED(&a)) {
        uint32_t v4;
        std::memcpy(&v4, a.s6_addr + 12, 4);
        return rangeV4(ntohl(v4));
    }
    if (a.s6_addr[0] == 0xfe && (a.s6_addr[1] & 0xc0) == 0x80) return Range::LinkLocal;
    if (IN6_IS_ADDR_LOOPBACK(&a) || IN6_IS_ADDR_UNSPECIFIED(&a) || (a.s6_addr[0] & 0xfe) == 0xfc)
        return Range::Private;
    return Range::Public;
}

std::vector<std::string> names(const Json::Value& v) {
    std::vector<std::string> out;
    for (const auto& d : v) out.push_back(askLower(askText(d)));
    return out;
}

}  // namespace

Policy Policy::fromFile(const std::string& path) {
    Policy p;
    std::ifstream f(path);
    Json::Value v;
    Json::CharReaderBuilder rb;
    std::string errs;
    if (!f || !Json::parseFromStream(rb, f, &v, &errs) || !v.isObject()) {
        // A typo in the path must not open everything up.
        p.broken = "the network policy file " + path + (f ? " is no JSON object" : " can't be read");
        return p;
    }
    p.allow_domains = names(v["allow_domains"]);
    p.deny_domains = names(v["deny_domains"]);
    p.block_private_ranges = askFlag(v["block_private_ranges"], p.block_private_ranges);
    double n = 0;
    if (askNumber(v["max_redirects"], n) && n >= 0 && n <= 20) p.max_redirects = static_cast<int>(n);
    return p;
}

const Policy& Policy::global() {
    static const Policy p = [] {
        const char* path = std::getenv("LEVIATHAN_NET_POLICY_FILE");
        return path && *path ? fromFile(path) : Policy{};
    }();
    return p;
}

bool hostIn(const std::string& url, const std::vector<std::string>& hosts) {
    const std::string host = hostOf(url);
    if (host.empty()) return false;
    for (const auto& h : hosts) {
        if (h == "*") return true;
        // An entry may be written as a URL or with a port.
        const std::string name = hostOf(h.find("://") == std::string::npos ? "http://" + h : h);
        if (!name.empty() && under(host, name)) return true;
    }
    return false;
}

std::string refuseUrl(const std::string& url, const Policy& policy) {
    if (!policy.broken.empty()) return policy.broken;
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0)
        return "only http:// and https:// URLs work, got " + url;
    const std::string host = hostOf(url);
    if (host.empty()) return "that is no valid URL: " + url;
    for (const auto& d : policy.deny_domains)
        if (under(host, d)) return host + " is on the network policy's deny list";
    if (policy.allow_domains.empty()) return {};
    for (const auto& d : policy.allow_domains)
        if (under(host, d)) return {};
    return host + " isn't on the network policy's allow list";
}

std::string refuseAddress(const sockaddr* addr, const Policy& policy) {
    Range range = Range::Public;
    char text[INET6_ADDRSTRLEN] = {0};
    if (addr->sa_family == AF_INET) {
        const auto* in = reinterpret_cast<const sockaddr_in*>(addr);
        range = rangeV4(ntohl(in->sin_addr.s_addr));
        inet_ntop(AF_INET, &in->sin_addr, text, sizeof(text));
    } else if (addr->sa_family == AF_INET6) {
        const auto* in = reinterpret_cast<const sockaddr_in6*>(addr);
        range = rangeV6(in->sin6_addr);
        inet_ntop(AF_INET6, &in->sin6_addr, text, sizeof(text));
    }
    if (range == Range::LinkLocal)
        return std::string(text) + " is a link-local address, which is never fetched";
    if (range == Range::Private && policy.block_private_ranges)
        return std::string(text) + " is a private address, and the network policy blocks those";
    return {};
}

}  // namespace leviathan::tools::builtins::net
