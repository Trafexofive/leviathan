#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — Tools Dispatch
// Public API for tool execution.
// =============================================================================

#include <json/json.h>

#include <string>

#include "registry.hpp"

namespace leviathan::tools {

// Register all built-in tools (idempotent)
void registerDefaults();

// Dispatch a tool call by name — resolves aliases automatically
std::string dispatch(const std::string& toolName, const Json::Value& params);

}  // namespace leviathan::tools
