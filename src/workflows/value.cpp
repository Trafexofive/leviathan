#include "value.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <sstream>

namespace leviathan::workflows {

const Json::Value& mainValue(const Json::Value& v) {
    return isRecord(v) && v.isMember("value") ? v["value"] : v;
}

Json::Value plain(const Json::Value& v) {
    if (isRecord(v)) {
        if (v.isMember("value"))
            return plain(v["value"]);
        Json::Value out = v;
        out.removeMember(kRecord);
        return plain(out);
    }
    if (v.isObject()) {
        Json::Value out(Json::objectValue);
        for (const auto& k : v.getMemberNames()) out[k] = plain(v[k]);
        return out;
    }
    if (v.isArray()) {
        Json::Value out(Json::arrayValue);
        for (const auto& e : v) out.append(plain(e));
        return out;
    }
    return v;
}

std::string toJson(const Json::Value& v, bool pretty) {
    Json::StreamWriterBuilder w;
    w["indentation"] = pretty ? "  " : "";
    w["emitUTF8"] = true;
    w["precision"] = 15;
    return Json::writeString(w, v);
}

std::string toText(const Json::Value& v) {
    if (v.isString()) return v.asString();
    if (v.isNull()) return "";
    if (v.isDouble() && std::floor(v.asDouble()) == v.asDouble() && std::fabs(v.asDouble()) < 1e15)
        return std::to_string((long long)v.asDouble());
    return toJson(v);
}

std::string trimmed(const std::string& s) {
    const char* ws = " \t\r\n";
    const size_t a = s.find_first_not_of(ws);
    return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(ws) - a + 1);
}

// A word that stands for yes (1) or no (0), else -1.
static int yesNo(const std::string& s) {
    std::string t;
    for (char c : trimmed(s)) t += (char)std::tolower((unsigned char)c);
    if (t == "yes" || t == "y" || t == "true" || t == "on") return 1;
    if (t == "no" || t == "n" || t == "false" || t == "off") return 0;
    return -1;
}

bool truthy(const Json::Value& raw) {
    const Json::Value& v = mainValue(raw);
    if (v.isString()) {
        const int w = yesNo(v.asString());
        return w >= 0 ? w == 1 : !v.asString().empty() && v.asString() != "0";
    }
    if (v.isBool()) return v.asBool();
    if (v.isNumeric()) return v.asDouble() != 0;
    return !v.empty();
}

bool asNumber(const Json::Value& raw, double& out) {
    const Json::Value& v = mainValue(raw);
    if (v.isBool()) return false;
    if (v.isNumeric()) {
        out = v.asDouble();
        return true;
    }
    if (!v.isString()) return false;
    const std::string s = trimmed(v.asString());
    if (s.empty() || !(std::isdigit((unsigned char)s[0]) || s[0] == '-' || s[0] == '+' || s[0] == '.'))
        return false;
    if (s.find_first_of("xXnN") != std::string::npos) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && *end == 0;
}

bool looseEqual(const Json::Value& a0, const Json::Value& b0) {
    const Json::Value a = plain(a0), b = plain(b0);
    if (a.isBool() || b.isBool()) {
        const Json::Value& other = a.isBool() ? b : a;
        const bool want = a.isBool() ? a.asBool() : b.asBool();
        if (other.isBool()) return other.asBool() == want;
        if (other.isString()) return yesNo(other.asString()) == (want ? 1 : 0);
        return other.isNumeric() && (other.asDouble() != 0) == want;
    }
    double x = 0, y = 0;
    if (asNumber(a, x) && asNumber(b, y)) return x == y;
    if (a.isObject() || a.isArray() || b.isObject() || b.isArray()) return a == b;
    return toText(a) == toText(b);
}

int compare(const Json::Value& a, const Json::Value& b) {
    double x = 0, y = 0;
    if (asNumber(a, x) && asNumber(b, y)) return x < y ? -1 : x > y;
    const int c = toText(plain(a)).compare(toText(plain(b)));
    return c < 0 ? -1 : c > 0;
}

static bool isIndex(const std::string& s) {
    return !s.empty() && s.size() < 9 && s.find_first_not_of("0123456789") == std::string::npos;
}

Json::Value child(const Json::Value& v, const std::string& key) {
    if (isRecord(v)) {
        if ((key == "*" || isIndex(key)) && v.isMember("items")) return child(v["items"], key);
        if (v.isMember(key)) return v[key];
        // A field of the main value: a parsed answer, a feed's data.
        return v.isMember("value") ? child(v["value"], key) : Json::Value();
    }
    if (key == "*") {
        Json::Value out(Json::arrayValue);
        if (v.isArray())
            for (const auto& e : v) out.append(e);
        else if (v.isObject())
            for (const auto& k : v.getMemberNames()) out.append(v[k]);
        return out;
    }
    if (v.isObject()) return v.isMember(key) ? v[key] : Json::Value();
    if (v.isArray() && isIndex(key)) {
        const auto i = (Json::ArrayIndex)std::stoul(key);
        return i < v.size() ? v[i] : Json::Value();
    }
    return Json::Value();
}

Json::Value descend(const Json::Value& v, const std::string& path) {
    Json::Value at = v;
    size_t from = 0;
    while (from <= path.size()) {
        const size_t dot = path.find('.', from);
        const std::string part = path.substr(from, dot == std::string::npos ? dot : dot - from);
        at = child(at, part);
        if (dot == std::string::npos) break;
        from = dot + 1;
        if (part == "*") {  // the rest applies to every item
            Json::Value out(Json::arrayValue);
            for (const auto& e : at) {
                Json::Value got = descend(e, path.substr(from));
                if (!got.isNull()) out.append(got);
            }
            return out;
        }
    }
    return at;
}

bool readJson(const std::string& text, Json::Value& out) {
    Json::CharReaderBuilder b;
    b["allowTrailingCommas"] = true;
    b["allowSingleQuotes"] = true;
    b["allowComments"] = true;
    b["failIfExtra"] = true;
    std::unique_ptr<Json::CharReader> r(b.newCharReader());
    std::string errs;
    const std::string t = trimmed(text);
    if (t.empty()) return false;
    try {
        return r->parse(t.data(), t.data() + t.size(), &out, &errs);
    } catch (const std::exception&) {
        return false;
    }
}

bool extractJson(const std::string& whole, Json::Value& out) {
    std::string text = whole;
    for (size_t open; (open = text.find("<think>")) != std::string::npos;) {
        const size_t close = text.find("</think>", open);
        text.erase(open, close == std::string::npos ? std::string::npos : close + 8 - open);
    }
    if (const size_t end = text.rfind("</think>"); end != std::string::npos)
        text = text.substr(end + 8);
    if (readJson(text, out) && (out.isObject() || out.isArray())) return true;
    // The last balanced object or list that parses: models explain first and
    // answer last.
    for (size_t close = text.size(); close-- > 0;) {
        if (text[close] != '}' && text[close] != ']') continue;
        const char end = text[close], begin = end == '}' ? '{' : '[';
        for (size_t open = text.find(begin); open != std::string::npos && open < close;
             open = text.find(begin, open + 1)) {
            if (readJson(text.substr(open, close - open + 1), out) && !out.empty()) return true;
        }
    }
    return false;
}

std::string hashText(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)h);
    return buf;
}

long long parseDuration(const std::string& raw) {
    const std::string s = trimmed(raw);
    char* end = nullptr;
    const double n = std::strtod(s.c_str(), &end);
    if (s.empty() || end == s.c_str() || n < 0) return -1;
    const std::string unit = trimmed(end);
    if (unit == "ms") return (long long)n;
    if (unit.empty() || unit == "s" || unit == "sec") return (long long)(n * 1000);
    if (unit == "m" || unit == "min") return (long long)(n * 60000);
    if (unit == "h") return (long long)(n * 3600000);
    if (unit == "d") return (long long)(n * 86400000);
    return -1;
}

std::string formatDuration(double ms) {
    char b[32];
    if (ms < 1000)
        std::snprintf(b, sizeof(b), "%.0fms", ms);
    else if (ms < 60000)
        std::snprintf(b, sizeof(b), "%.1fs", ms / 1000);
    else if (ms < 3600000)
        std::snprintf(b, sizeof(b), "%dm%02ds", (int)(ms / 60000), (int)(ms / 1000) % 60);
    else
        std::snprintf(b, sizeof(b), "%dh%02dm", (int)(ms / 3600000), (int)(ms / 60000) % 60);
    return b;
}

std::string exactDuration(long long ms) {
    for (const auto& [unit, size] : {std::pair<const char*, long long>{"d", 86400000}, {"h", 3600000}, {"m", 60000}, {"s", 1000}})
        if (ms && ms % size == 0) return std::to_string(ms / size) + unit;
    return std::to_string(ms) + "ms";
}

long long parseCount(const std::string& raw) {
    const std::string s = trimmed(raw);
    char* end = nullptr;
    const double n = std::strtod(s.c_str(), &end);
    if (s.empty() || end == s.c_str() || n < 0) return -1;
    const std::string unit = trimmed(end);
    if (unit.empty()) return (long long)n;
    if (unit == "k" || unit == "K") return (long long)(n * 1000);
    if (unit == "m" || unit == "M") return (long long)(n * 1000000);
    return -1;
}

std::string nearest(const std::string& name, const std::vector<std::string>& candidates) {
    std::string best;
    size_t bestCost = std::max<size_t>(1, name.size() / 3) + 1;
    for (const auto& c : candidates) {
        std::vector<size_t> row(c.size() + 1);
        for (size_t j = 0; j <= c.size(); ++j) row[j] = j;
        for (size_t i = 1; i <= name.size(); ++i) {
            size_t diag = row[0];
            row[0] = i;
            for (size_t j = 1; j <= c.size(); ++j) {
                const size_t up = row[j];
                row[j] = std::min({row[j] + 1, row[j - 1] + 1, diag + (name[i - 1] != c[j - 1])});
                diag = up;
            }
        }
        if (row[c.size()] < bestCost) {
            bestCost = row[c.size()];
            best = c;
        }
    }
    return best;
}

}  // namespace leviathan::workflows
