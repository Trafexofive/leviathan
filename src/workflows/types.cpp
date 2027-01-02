#include "types.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <regex>
#include <set>

#include "../manifest/yaml_json.hpp"
#include "value.hpp"

namespace leviathan::workflows {

static const std::set<std::string> kTypes = {"string", "integer", "number", "boolean", "object", "any", "path"};
static const std::set<std::string> kLongKeys = {"type", "enum", "default", "description", "min", "max",
                                                "pattern", "items", "secret", "value", "required"};

Json::Value typeFromText(const std::string& raw, std::string& error) {
    std::string t = trimmed(raw);
    Json::Value s(Json::objectValue);
    if (const size_t eq = t.find('='); eq != std::string::npos) {
        s["default"] = yamlScalarToJson(trimmed(t.substr(eq + 1)));
        t = trimmed(t.substr(0, eq));
    }
    if (!t.empty() && t.back() == '?') {
        s["optional"] = true;
        t = trimmed(t.substr(0, t.size() - 1));
    }
    if (t.size() > 2 && t.compare(t.size() - 2, 2, "[]") == 0) {
        s["type"] = "array";
        s["items"] = typeFromText(t.substr(0, t.size() - 2), error);
        if (s.isMember("default") && s["default"].isString()) {
            Json::Value list;
            if (readJson(s["default"].asString(), list)) s["default"] = list;
        }
        return s;
    }
    if (kTypes.count(t)) {
        if (t == "path") {
            s["type"] = "string";
            s["format"] = "path";
        } else if (t != "any") {
            s["type"] = t;
        }
        if (t == "string" && s.isMember("default")) s["default"] = trimmed(raw.substr(raw.find('=') + 1));
        return s;
    }
    if (t.find('|') != std::string::npos) {
        std::vector<std::string> names;
        bool allTypes = true;
        for (size_t from = 0;;) {
            const size_t bar = t.find('|', from);
            const std::string one = trimmed(t.substr(from, bar == std::string::npos ? bar : bar - from));
            if (one == "null") s["optional"] = true;
            else if (one.empty()) error = "an empty choice in `" + raw + "`";
            else names.push_back(one);
            allTypes = allTypes && (kTypes.count(one) || one == "null");
            if (bar == std::string::npos) break;
            from = bar + 1;
        }
        if (allTypes && names.size() == 1) {
            s["type"] = names[0];
            return s;
        }
        s["type"] = "string";
        for (const auto& n : names) s["enum"].append(n);
        return s;
    }
    const std::string near = nearest(t, {kTypes.begin(), kTypes.end()});
    error = "`" + t + "` is no type" + (near.empty() ? "" : ", did you mean `" + near + "`") +
            "; choices are written `a | b`";
    return s;
}

static std::string where(const ManifestYaml::Node& n) { return std::to_string(n.line) + ": "; }

static Json::Value typeFromNode(const ManifestYaml::Node& n, std::vector<std::string>& problems) {
    using Shape = ManifestYaml::Shape;
    if (n.shape == Shape::Scalar) {
        std::string error;
        Json::Value s = typeFromText(n.value, error);
        if (!error.empty()) problems.push_back(where(n) + (n.key.empty() ? "" : n.key + ": ") + error);
        return s;
    }
    if (n.shape == Shape::List) {  // [T] or [{...}]
        Json::Value s(Json::objectValue);
        s["type"] = "array";
        if (n.children.size() != 1) {
            problems.push_back(where(n) + n.key + ": a list type holds one type, `[string]` or `[{ a: string }]`");
            return s;
        }
        ManifestYaml::Node item = n.children[0];
        if (item.shape == Shape::Map && !item.key.empty()) {  // `- a: string` keeps its first pair on itself
            ManifestYaml::Node first;
            first.key = item.key;
            first.value = item.value;
            first.line = item.line;
            first.quoted = item.quoted;
            item.key.clear();
            item.value.clear();
            item.children.insert(item.children.begin(), first);
        }
        s["items"] = typeFromNode(item, problems);
        return s;
    }
    const auto* type = ManifestYaml::find(n, "type");
    const bool longForm = type && type->shape == Shape::Scalar &&
                          std::all_of(n.children.begin(), n.children.end(),
                                      [](const auto& c) { return kLongKeys.count(c.key) || c.key == "properties"; });
    if (!longForm) return contractFromYaml(n, problems);

    Json::Value s = typeFromNode(*type, problems);
    for (const auto& c : n.children) {
        if (c.key == "type" || c.key == "value") continue;
        if (c.key == "items") s["items"] = typeFromNode(c, problems);
        else if (c.key == "min") s["minimum"] = yamlNodeToJsonValue(c);
        else if (c.key == "max") s["maximum"] = yamlNodeToJsonValue(c);
        else if (c.key == "required") { if (c.value == "false") s["optional"] = true; }
        else s[c.key] = yamlNodeToJsonValue(c);
    }
    if (s["type"] == "string" && s["default"].isNumeric()) s["default"] = ManifestYaml::get(n, "default");
    return s;
}

Json::Value contractFromYaml(const ManifestYaml::Node& node, std::vector<std::string>& problems) {
    Json::Value s(Json::objectValue);
    s["type"] = "object";
    s["properties"] = Json::Value(Json::objectValue);
    s["required"] = Json::Value(Json::arrayValue);
    s["order"] = Json::Value(Json::arrayValue);
    if (node.shape != ManifestYaml::Shape::Map) {
        problems.push_back(where(node) + node.key + ": expected `name: type` pairs");
        return s;
    }
    for (const auto& c : node.children) {
        if (c.key.empty()) continue;
        Json::Value t = typeFromNode(c, problems);
        if (!t.isMember("default") && !t.get("optional", false).asBool()) s["required"].append(c.key);
        t.removeMember("optional");
        s["properties"][c.key] = t;
        s["order"].append(c.key);
    }
    return s;
}

std::vector<std::string> propertyOrder(const Json::Value& schema) {
    std::vector<std::string> out;
    for (const auto& n : schema["order"]) out.push_back(n.asString());
    if (out.empty() && schema["properties"].isObject()) {
        // Older schemas: the required ones first, then the rest.
        for (const auto& n : schema["required"]) out.push_back(n.asString());
        for (const auto& n : schema["properties"].getMemberNames())
            if (std::find(out.begin(), out.end(), n) == out.end()) out.push_back(n);
    }
    return out;
}

bool isRequired(const Json::Value& schema, const std::string& name) {
    for (const auto& n : schema["required"])
        if (n.asString() == name) return true;
    return false;
}

Json::Value fit(const Json::Value& given, const Json::Value& s) {
    Json::Value v = plain(given);
    if (!s.isObject()) return v;
    if (v.isNull() && s.isMember("default")) return s["default"];
    const std::string type = s.get("type", "").asString();
    double d = 0;
    if (type == "object" && s["properties"].isObject()) {
        if (v.isString()) {
            Json::Value parsed;
            if (readJson(v.asString(), parsed) && parsed.isObject()) v = parsed;
        }
        if (v.isNull() && s["required"].empty()) v = Json::Value(Json::objectValue);
        if (!v.isObject()) return v;
        for (const auto& k : s["properties"].getMemberNames()) {
            const Json::Value& p = s["properties"][k];
            if (v.isMember(k) && v[k].isNull() && !isRequired(s, k) && !p.isMember("default")) continue;
            if (v.isMember(k) || p.isMember("default")) v[k] = fit(v.get(k, Json::Value()), p);
        }
        return v;
    }
    if (type == "array") {
        if (v.isString()) {
            Json::Value parsed;
            if (readJson(v.asString(), parsed) && parsed.isArray()) v = parsed;
            else if (trimmed(v.asString()).empty()) v = Json::Value(Json::arrayValue);
        }
        if (!v.isArray() && !v.isNull()) {  // one thing where a list of them goes
            Json::Value one(Json::arrayValue);
            one.append(v);
            v = one;
        }
        for (auto& e : v) e = fit(e, s["items"]);
        return v;
    }
    if ((type == "integer" || type == "number") && v.isString() && asNumber(v, d)) {
        if (type == "integer" && std::floor(d) == d) return (Json::Int64)d;
        if (type == "number") return d;
    }
    if (type == "integer" && v.isDouble() && std::floor(v.asDouble()) == v.asDouble()) return (Json::Int64)v.asDouble();
    if (type == "boolean" && v.isString()) {
        if (looseEqual(v, true)) return true;
        if (looseEqual(v, false)) return false;
    }
    if (type == "string" && (v.isNumeric() || v.isBool())) v = toText(v);
    if (s["enum"].isArray() && v.isString()) {
        auto lower = [](std::string t) {
            for (char& c : t) c = (char)std::tolower((unsigned char)c);
            return trimmed(t);
        };
        for (const auto& e : s["enum"])
            if (e.isString() && lower(e.asString()) == lower(v.asString())) return e;
    }
    return v;
}

static bool typeHolds(const Json::Value& v, const std::string& t) {
    if (t == "object") return v.isObject();
    if (t == "array") return v.isArray();
    if (t == "string") return v.isString();
    if (t == "number") return v.isNumeric() && !v.isBool();
    if (t == "integer") return v.isIntegral() && !v.isBool();
    if (t == "boolean") return v.isBool();
    if (t == "null") return v.isNull();
    return true;
}

static std::string brief(const Json::Value& v) {
    std::string t = toText(v);
    if (t.size() > 60) t = t.substr(0, 57) + "...";
    return v.isString() ? "\"" + t + "\"" : t.empty() ? "nothing" : t;
}

std::vector<Mismatch> check(const Json::Value& v, const Json::Value& s, const std::string& at, bool files) {
    std::vector<Mismatch> out;
    if (!s.isObject()) return out;
    const std::string type = s.get("type", "").isString() ? s.get("type", "").asString() : "";
    if (!type.empty() && !typeHolds(v, type)) {
        out.push_back({at, "expected type " + type + ", got " + brief(v)});
        return out;
    }
    if (s["enum"].isArray()) {
        bool found = false;
        std::string all;
        for (const auto& e : s["enum"]) {
            found = found || e == v;
            all += (all.empty() ? "" : ", ") + toText(e);
        }
        if (!found) out.push_back({at, "must be one of [" + all + "], got " + brief(v)});
    }
    if (v.isNumeric() && !v.isBool()) {
        if (s["minimum"].isNumeric() && v.asDouble() < s["minimum"].asDouble())
            out.push_back({at, "must be at least " + toText(s["minimum"])});
        if (s["maximum"].isNumeric() && v.asDouble() > s["maximum"].asDouble())
            out.push_back({at, "must be at most " + toText(s["maximum"])});
    }
    if (v.isString()) {
        if (s["pattern"].isString()) {
            try {
                if (!std::regex_search(v.asString(), std::regex(s["pattern"].asString())))
                    out.push_back({at, "must match " + s["pattern"].asString()});
            } catch (const std::regex_error&) {
                out.push_back({at, "its pattern is no regular expression"});
            }
        }
        std::error_code ec;
        if (files && s.get("format", "") == "path" && !std::filesystem::exists(v.asString(), ec))
            out.push_back({at, "there is no " + brief(v)});
    }
    if (v.isObject()) {
        for (const auto& k : s["required"])
            if (!v.isMember(k.asString()) || v[k.asString()].isNull())
                out.push_back({at.empty() ? k.asString() : at + "." + k.asString(), "is required"});
        if (s["properties"].isObject())
            for (const auto& k : v.getMemberNames())
                if (s["properties"].isMember(k) && !(v[k].isNull()))
                    for (auto& m : check(v[k], s["properties"][k], at.empty() ? k : at + "." + k, files))
                        out.push_back(std::move(m));
    }
    if (v.isArray() && s["items"].isObject())
        for (Json::ArrayIndex i = 0; i < v.size(); ++i)
            for (auto& m : check(v[i], s["items"], at + "[" + std::to_string(i) + "]", files)) out.push_back(std::move(m));
    return out;
}

std::string describe(const std::vector<Mismatch>& all) {
    std::string out;
    for (const auto& m : all) out += (out.empty() ? "" : "; ") + (m.path.empty() ? "" : m.path + " ") + m.why;
    return out;
}

std::string typeText(const Json::Value& s) {
    std::string t;
    if (s["enum"].isArray())
        for (const auto& e : s["enum"]) t += (t.empty() ? "" : " | ") + toText(e);
    else if (s["type"] == "array")
        t = typeText(s["items"]) + "[]";
    else if (s["type"] == "object" && s["properties"].isObject() && !s["properties"].empty()) {
        for (const auto& k : propertyOrder(s))
            t += (t.empty() ? "" : ", ") + k + ": " + typeText(s["properties"][k]) + (isRequired(s, k) ? "" : "?");
        t = "{ " + t + " }";
    } else
        t = s.get("format", "") == "path" ? "path" : s.get("type", "any").asString();
    if (s.isMember("default") && !s["default"].isNull()) t += " = " + toText(s["default"]);
    return t;
}

std::string shapeText(const Json::Value& s, int indent) {
    if (s["enum"].isArray()) {
        std::string t;
        for (const auto& e : s["enum"]) t += (t.empty() ? "" : " | ") + toJson(e);
        return t;
    }
    const std::string type = s.get("type", "any").asString();
    if (type == "array") return "[" + shapeText(s["items"], indent) + ", ...]";
    if (type == "object" && s["properties"].isObject() && !s["properties"].empty()) {
        const std::string pad((size_t)indent + 2, ' ');
        std::string t = "{\n";
        const auto names = propertyOrder(s);
        for (size_t i = 0; i < names.size(); ++i) {
            const Json::Value& p = s["properties"][names[i]];
            t += pad + "\"" + names[i] + "\": " + shapeText(p, indent + 2) + (i + 1 < names.size() ? "," : "");
            const std::string note = p.get("description", "").asString();
            if (!isRequired(s, names[i])) t += "  // may be null" + (note.empty() ? "" : ". " + note);
            else if (!note.empty()) t += "  // " + note;
            t += "\n";
        }
        return t + std::string((size_t)indent, ' ') + "}";
    }
    return "<" + type + ">";
}

bool readAnswer(const std::string& text, const Json::Value& schema, Json::Value& out, std::string& why) {
    // The one field that has to be there can be the whole answer.
    std::vector<std::string> names;
    for (const auto& n : propertyOrder(schema))
        if (isRequired(schema, n)) names.push_back(n);
    if (names.empty()) names = propertyOrder(schema);
    auto accept = [&](const Json::Value& v) {
        const Json::Value fitted = fit(v, schema);
        const auto bad = check(fitted, schema);
        if (!bad.empty()) {
            why = describe(bad);
            return false;
        }
        out = fitted;
        return true;
    };
    Json::Value found;
    if (extractJson(text, found)) {
        if (found.isObject() && accept(found)) return true;
        // One field, and the answer is its value.
        if (names.size() == 1) {
            Json::Value wrapped(Json::objectValue);
            wrapped[names[0]] = found;
            if (accept(wrapped)) return true;
        }
        if (why.empty()) why = "expected an object with " + typeText(schema);
        if (found.isObject()) return accept(found);
        return false;
    }
    if (names.size() == 1) {
        const Json::Value& p = schema["properties"][names[0]];
        const std::string t = trimmed(text);
        Json::Value wrapped(Json::objectValue);
        wrapped[names[0]] = t;
        if (p["enum"].isArray() && !accept(wrapped)) {
            // "The verdict is hold." names exactly one choice.
            std::string only;
            int hits = 0;
            for (const auto& e : p["enum"]) {
                const std::string word = toText(e);
                if (std::regex_search(t, std::regex("(^|[^A-Za-z0-9_-])" + std::regex_replace(word, std::regex(R"([.^$|()\[\]{}*+?\\])"), R"(\$&)") + "($|[^A-Za-z0-9_-])", std::regex::icase))) {
                    only = word;
                    ++hits;
                }
            }
            wrapped[names[0]] = only;
            if (hits == 1) return accept(wrapped);
        } else if (p["type"] != "object" && p["type"] != "array" && accept(wrapped)) {
            return true;
        }
    }
    why = "there is no JSON in the answer";
    return false;
}

}  // namespace leviathan::workflows
