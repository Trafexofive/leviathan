#pragma once
// XML parameter body parser shared by protocol parser and chat renderer.
// Accepts both explicit <parameter name="k">v</parameter>/<param ...> and
// model-natural generic tags <command>v</command>, <cmd>v</cmd>, <cwd>v</cwd>.
// Tolerant of a still-streaming final value when allowPartial=true.

#include <json/json.h>

#include <cctype>
#include <sstream>
#include <string>

namespace leviathan::protocol {

inline std::string xmlParamTrim(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\n' ||
                          s.front() == '\r' || s.front() == '\t'))
        s.erase(0, 1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\n' ||
                          s.back() == '\r' || s.back() == '\t'))
        s.pop_back();
    return s;
}

inline std::string xmlParamDecode(std::string s) {
    struct Ent { const char* from; const char* to; };
    static const Ent kEnts[] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"},
                                {"&quot;", "\""}, {"&apos;", "'"}};
    for (const auto& e : kEnts) {
        std::string from = e.from, to = e.to;
        size_t pos = 0;
        while ((pos = s.find(from, pos)) != std::string::npos) {
            s.replace(pos, from.size(), to);
            pos += to.size();
        }
    }
    return s;
}

inline Json::Value xmlParamScalar(const std::string& value) {
    std::string v = xmlParamDecode(xmlParamTrim(value));
    if (v == "true") return Json::Value(true);
    if (v == "false") return Json::Value(false);
    if (!v.empty() && (v.front() == '{' || v.front() == '[')) {
        Json::Value parsed;
        Json::CharReaderBuilder rb;
        std::string errs;
        std::istringstream ss(v);
        if (Json::parseFromStream(rb, ss, &parsed, &errs)) return parsed;
    }
    try {
        size_t used = 0;
        long long iv = std::stoll(v, &used);
        if (used == v.size()) return Json::Value(static_cast<Json::Int64>(iv));
    } catch (...) {}
    try {
        size_t used = 0;
        double dv = std::stod(v, &used);
        if (used == v.size() && v.find_first_of("0123456789") != std::string::npos)
            return Json::Value(dv);
    } catch (...) {}
    return Json::Value(v);
}

inline void xmlParamPut(Json::Value& out, const std::string& key, const Json::Value& val) {
    if (!out.isObject()) out = Json::Value(Json::objectValue);
    if (!out.isMember(key)) {
        out[key] = val;
        return;
    }
    if (out[key].isArray()) {
        out[key].append(val);
    } else {
        Json::Value arr(Json::arrayValue);
        arr.append(out[key]);
        arr.append(val);
        out[key] = arr;
    }
}

// Parse either <parameter name="...">...</parameter> or generic <key>...</key>.
// Returns true if at least one parameter was extracted.
inline bool parseXmlParams(const std::string& body, Json::Value& out,
                           bool allowPartial = false) {
    out = Json::Value(Json::objectValue);
    size_t pos = 0;
    bool found = false;
    while (pos < body.size()) {
        size_t lt = body.find('<', pos);
        if (lt == std::string::npos) break;
        // Comment/close/processing instruction: skip.
        if (lt + 1 >= body.size() || body[lt + 1] == '/' || body[lt + 1] == '!' ||
            body[lt + 1] == '?') {
            auto gt = body.find('>', lt + 1);
            if (gt == std::string::npos) break;
            pos = gt + 1;
            continue;
        }
        // Read tag name.
        size_t ts = lt + 1;
        while (ts < body.size() && std::isspace(static_cast<unsigned char>(body[ts]))) ++ts;
        size_t te = ts;
        while (te < body.size() &&
               (std::isalnum(static_cast<unsigned char>(body[te])) ||
                body[te] == '_' || body[te] == '-'))
            ++te;
        if (te == ts) { pos = lt + 1; continue; }
        std::string tag = body.substr(ts, te - ts);
        auto gt = body.find('>', te);
        if (gt == std::string::npos) break;
        std::string attrs = body.substr(te, gt - te);
        bool selfClosing = gt > lt && body[gt - 1] == '/';

        std::string key;
        const bool namedParam = (tag == "parameter" || tag == "param");
        if (namedParam) {
            // Extract name="..." / name='...' from attrs (allows spaces around =).
            size_t np = 0;
            while ((np = attrs.find("name", np)) != std::string::npos) {
                bool boundary = (np == 0) ||
                                !(std::isalnum(static_cast<unsigned char>(attrs[np - 1])) ||
                                  attrs[np - 1] == '_');
                if (boundary) {
                    size_t eq = attrs.find('=', np + 4);
                    if (eq != std::string::npos) {
                        size_t qs = attrs.find_first_of("\"'", eq + 1);
                        if (qs != std::string::npos) {
                            char q = attrs[qs];
                            size_t qe = attrs.find(q, qs + 1);
                            if (qe != std::string::npos) {
                                key = attrs.substr(qs + 1, qe - qs - 1);
                                break;
                            }
                        }
                    }
                }
                np += 4;
            }
            if (key.empty()) { pos = gt + 1; continue; }
        } else {
            key = tag;
        }
        key = xmlParamTrim(key);
        if (key.empty()) { pos = gt + 1; continue; }

        std::string val;
        bool complete = true;
        if (selfClosing) {
            val.clear();
            pos = gt + 1;
        } else {
            std::string close = "</" + tag + ">";
            auto ve = body.find(close, gt + 1);
            complete = ve != std::string::npos;
            if (!complete && !allowPartial) { pos = gt + 1; continue; }
            if (complete) {
                val = body.substr(gt + 1, ve - gt - 1);
                pos = ve + close.size();
            } else {
                val = body.substr(gt + 1);
                // Tolerate a partial closing tag in streaming display.
                auto partial = val.rfind("</");
                if (partial != std::string::npos &&
                    val.find('>', partial) == std::string::npos &&
                    partial + 2 >= val.size() - 24)
                    val = val.substr(0, partial);
                pos = body.size();
            }
        }
        val = xmlParamTrim(val);
        if (val.empty() && !complete && !selfClosing) {
            // partial empty value cannot execute yet; skip
            if (allowPartial) xmlParamPut(out, key, Json::Value(""));
            continue;
        }
        xmlParamPut(out, key, xmlParamScalar(val));
        found = true;
        if (!complete) break;
    }
    return found && out.isObject() && !out.getMemberNames().empty();
}

}  // namespace leviathan::protocol
