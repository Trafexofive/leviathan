// src/tools/builtins/exec.hpp — exec builtin entry points
#pragma once

#include <json/json.h>
#include <functional>
#include <string>

namespace leviathan::tools::builtins {

std::string exec(const Json::Value& params);
std::string execStreaming(const Json::Value& params,
                          const std::function<void(const std::string&, bool)>& stream);

}  // namespace leviathan::tools::builtins
