// src/tools/builtins/tree.hpp — gitignore-aware directory map
#pragma once

#include <json/json.h>
#include <functional>
#include <string>

namespace leviathan::tools::builtins {

std::string tree(const Json::Value& params);
std::string treeStreaming(const Json::Value& params,
                          const std::function<void(const std::string&, bool)>& stream);

}  // namespace leviathan::tools::builtins
