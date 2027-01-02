#pragma once
// The text a sign-in is made of: form fields, JSON, and what a token says about
// itself.

#include <json/json.h>

#include <cstdint>
#include <sstream>
#include <string>

namespace leviathan::auth {

inline std::string unbase64url(const std::string& in) {
    std::string out;
    uint32_t v = 0;
    int bits = 0;
    for (char c : in) {
        int d = -1;
        if (c >= 'A' && c <= 'Z') d = c - 'A';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
        else if (c >= '0' && c <= '9') d = c - '0' + 52;
        else if (c == '-' || c == '+') d = 62;
        else if (c == '_' || c == '/') d = 63;
        if (d < 0) break;
        v = (v << 6) | static_cast<uint32_t>(d);
        if ((bits += 6) >= 8) out += static_cast<char>(v >> (bits -= 8));
    }
    return out;
}

inline std::string urlQuote(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
            c == '_' || c == '~')
            out += static_cast<char>(c);
        else out += {'%', hex[c >> 4], hex[c & 15]};
    }
    return out;
}

inline Json::Value parseJson(const std::string& text) {
    Json::Value v;
    Json::CharReaderBuilder rb;
    std::string errs;
    std::istringstream in(text);
    return Json::parseFromStream(rb, in, &v, &errs) && v.isObject() ? v : Json::Value(Json::objectValue);
}

// What a token says about itself: {} when it isn't a JWT. Nothing here checks
// the signature: it is for a name to show and a time to renew.
inline Json::Value claims(const std::string& token) {
    const size_t a = token.find('.'), b = a == std::string::npos ? a : token.find('.', a + 1);
    return b == std::string::npos ? Json::Value(Json::objectValue) : parseJson(unbase64url(token.substr(a + 1, b - a - 1)));
}

inline std::string str(const Json::Value& v, const char* key) {
    return v.isObject() && v[key].isString() ? v[key].asString() : std::string();
}

// A provider's words, safe to put on a terminal: one line, no control characters.
inline std::string oneLine(std::string s, size_t most = 200) {
    for (char& c : s)
        if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    if (s.size() > most) {
        s.resize(most);
        while (!s.empty() && (s.back() & 0xC0) == 0x80) s.pop_back();
        if (!s.empty() && (s.back() & 0x80)) s.pop_back();
        s += "…";
    }
    return s;
}

}  // namespace leviathan::auth
