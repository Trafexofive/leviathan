#pragma once
// Convert ManifestYaml::Node → Json::Value for schema blocks (input_schema /
// output_schema) shared by tools, feeds, and relics.
#include <json/json.h>

#include <string>

#include "mini_yaml.hpp"

namespace leviathan {

inline Json::Value yamlNodeToJsonValue(const ManifestYaml::Node& node) {
    if (node.children.empty()) {
        std::string v = node.value.empty() ? node.key : node.value;
        if (v == "true") return true;
        if (v == "false") return false;
        if (v == "null" || v.empty()) return Json::Value();
        try { return std::stoi(v); } catch (...) {}
        try { return std::stod(v); } catch (...) {}
        return v;
    }
    bool isObj = false;
    for (const auto& c : node.children) {
        if (!c.key.empty()) { isObj = true; break; }
    }
    if (isObj) {
        Json::Value obj(Json::objectValue);
        for (const auto& c : node.children)
            if (!c.key.empty()) obj[c.key] = yamlNodeToJsonValue(c);
        return obj;
    }
    Json::Value arr(Json::arrayValue);
    for (const auto& c : node.children) arr.append(yamlNodeToJsonValue(c));
    return arr;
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
