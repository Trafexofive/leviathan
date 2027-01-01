#pragma once
// ManifestYaml::Node → Json::Value, for schemas, params, examples and payloads.
#include <json/json.h>

#include <regex>
#include <string>

#include "mini_yaml.hpp"

namespace leviathan {

// A plain scalar with the type YAML gives it. The whole text has to be a number
// to become one: 1.5 stays 1.5, 10s and 2026-01-01 stay text.
inline Json::Value yamlScalarToJson(const std::string& v, bool quoted = false) {
    if (quoted) return v;
    if (v == "true") return true;
    if (v == "false") return false;
    if (v.empty() || v == "null" || v == "~") return Json::Value();
    static const std::regex integer(R"(-?(0|[1-9][0-9]{0,17}))");
    static const std::regex real(R"(-?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][-+]?[0-9]+)?)");
    try {
        if (std::regex_match(v, integer)) return (Json::Int64)std::stoll(v);
        if (std::regex_match(v, real)) return std::stod(v);
    } catch (const std::out_of_range&) {
    }
    return v;
}

inline Json::Value yamlNodeToJsonValue(const ManifestYaml::Node& node) {
    if (node.shape == ManifestYaml::Shape::List) {
        Json::Value arr(Json::arrayValue);
        for (const auto& c : node.children) arr.append(yamlNodeToJsonValue(c));
        return arr;
    }
    if (node.shape == ManifestYaml::Shape::Map) {
        Json::Value obj(Json::objectValue);
        if (node.isList && !node.key.empty())
            obj[node.key] = yamlScalarToJson(node.value, node.quoted);
        for (const auto& c : node.children)
            if (!c.key.empty()) obj[c.key] = yamlNodeToJsonValue(c);
        return obj;
    }
    return yamlScalarToJson(node.value, node.quoted);
}

inline std::string yamlSchemaToString(const ManifestYaml::Node* node) {
    if (!node) return {};
    Json::Value v = yamlNodeToJsonValue(*node);
    if (v.isNull()) return {};
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    return Json::writeString(w, v);
}

}  // namespace leviathan
