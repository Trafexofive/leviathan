// src/tools/builtins/artifact.hpp — artifact builtin entry points
#pragma once

#include <json/json.h>
#include <functional>
#include <string>

namespace leviathan::tools::builtins {

std::string artifact(const Json::Value& params);
std::string artifactStreaming(const Json::Value& params,
                              const std::function<void(const std::string&, bool)>& stream);

}  // namespace leviathan::tools::builtins
