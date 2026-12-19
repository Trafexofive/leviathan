#pragma once
// Provider error text: extract the human message and scrub anything that looks
// like an identifier or credential before it reaches logs, the TUI or lastError.
#include <json/json.h>

#include <regex>
#include <sstream>
#include <string>

namespace leviathan::providers {

inline std::string scrubErrorText(std::string t) {
    // key/value pairs whose key names a secret or an account identifier,
    // JSON ("user_id":"x") or form (user_id=x) style.
    static const std::regex kv(
        "(\"?(?:user_id|userid|account_id|org_id|organization|api[_-]?key|access_token|"
        "refresh_token|id_token|token|secret|password|authorization)\"?\\s*[:=]\\s*)"
        "(\"[^\"]*\"|[^\\s,}&]+)",
        std::regex::icase);
    t = std::regex_replace(t, kv, "$1\"[redacted]\"");
    static const std::regex bearer("Bearer\\s+[A-Za-z0-9._~+/=-]+", std::regex::icase);
    t = std::regex_replace(t, bearer, "Bearer [redacted]");
    // well-known key prefixes, then any long opaque run
    static const std::regex prefixed("\\b(?:sk|pk|ya29|gh[pousr]|xox[bpas]|AIza)[-_.]?[A-Za-z0-9_.-]{12,}");
    t = std::regex_replace(t, prefixed, "[redacted]");
    static const std::regex longRun("[A-Za-z0-9_-]{40,}");
    t = std::regex_replace(t, longRun, "[redacted]");
    return t;
}

// Message out of an error payload: OpenAI/Gemini {"error":{"message"}},
// OpenRouter (+ metadata.raw), Anthropic, Codex response.failed, or a Gemini
// array wrapper [{"error":...}]. Falls back to the raw body. Scrubbed and
// truncated to 500 bytes.
inline std::string extractProviderError(const std::string& body) {
    Json::Value root;
    Json::CharReaderBuilder rb;
    std::string errs;
    std::istringstream is(body);
    std::string msg;
    if (Json::parseFromStream(rb, is, &root, &errs)) {
        if (root.isArray() && !root.empty()) root = root[0u];
        auto str = [](const Json::Value& v, const char* k) -> std::string {
            return v.isObject() && v.isMember(k) && v[k].isString() ? v[k].asString()
                                                                    : std::string();
        };
        if (root.isObject()) {
            if (root.isMember("error")) {
                const Json::Value& e = root["error"];
                msg = e.isString() ? e.asString() : str(e, "message");
                // OpenRouter wraps the upstream text in metadata.raw
                if (e.isObject() && e.isMember("metadata")) {
                    std::string raw = str(e["metadata"], "raw");
                    if (!raw.empty()) msg += (msg.empty() ? "" : ": ") + raw;
                }
            }
            if (msg.empty() && root.isMember("response") && root["response"].isObject())
                msg = str(root["response"]["error"], "message");
            if (msg.empty()) msg = str(root, "message");
        }
    }
    if (msg.empty()) msg = body;
    msg = scrubErrorText(msg);
    if (msg.size() > 500) msg.resize(500);
    return msg;
}

}  // namespace leviathan::providers
