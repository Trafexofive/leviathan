// src/tools/builtins/list.hpp — list builtin entry points
#pragma once

#include <json/json.h>
#include <functional>
#include <string>

namespace leviathan::tools::builtins {

std::string list(const Json::Value& params);
std::string listStreaming(const Json::Value& params,
                          const std::function<void(const std::string&, bool)>& stream);

}  // namespace leviathan::tools::builtins
