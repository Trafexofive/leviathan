#pragma once
// Contracts: what a workflow takes, what a step owes, what a run gives back.
//
// Written short in a manifest (`env: staging | production = staging`), kept as
// JSON Schema here, so the older `input_schema:` blocks are the same thing.
#include <json/json.h>

#include <string>
#include <vector>

#include "../manifest/mini_yaml.hpp"

namespace leviathan::workflows {

// Reads `name: type` pairs. Problems come back as "line: text".
Json::Value contractFromYaml(const ManifestYaml::Node& node, std::vector<std::string>& problems);
// One type: "string[]", "a | b = a", "integer?".
Json::Value typeFromText(const std::string& text, std::string& error);

struct Mismatch {
    std::string path;
    std::string why;
};

// Fills in defaults and turns "5" into 5 where an integer is wanted.
Json::Value fit(const Json::Value& v, const Json::Value& schema);
std::vector<Mismatch> check(const Json::Value& v, const Json::Value& schema, const std::string& at = "",
                            bool files = true);  // false: a `path` need not exist
std::string describe(const std::vector<Mismatch>& all);

// "staging | production = staging"
std::string typeText(const Json::Value& schema);
// The shape as a model reads it: {"verdict": "ship" | "hold", "lines": [integer]}
std::string shapeText(const Json::Value& schema, int indent = 0);

// Property names in the order they were written.
std::vector<std::string> propertyOrder(const Json::Value& schema);
bool isRequired(const Json::Value& schema, const std::string& name);

// An answer that should hold the contract's fields, read out of free text.
// `text` may be JSON in a fence, prose with JSON at the end, or, for a contract
// with one field, just its value.
bool readAnswer(const std::string& text, const Json::Value& schema, Json::Value& out, std::string& why);

}  // namespace leviathan::workflows
