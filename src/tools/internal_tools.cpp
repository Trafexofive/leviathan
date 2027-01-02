// src/tools/internal_tools.cpp — native builtin registration and aliases
#include <atomic>
#include <map>
#include <string>

#include "builtins/builtins.hpp"
#include "builtins/exec_bg.hpp"
#include "builtins/common.hpp"
#include "registry.hpp"

namespace leviathan::tools {

static const std::map<std::string, std::string> ALIASES = {
    {"execute", "exec"},    {"cmd", "exec"},          {"run", "exec"},
    {"search", "grep"},     {"find", "grep"},         {"read", "fs_read"},
    {"cat", "fs_read"},     {"write", "fs_write"},    {"save", "fs_write"},
    {"fetch", "web_fetch"}, {"curl", "web_fetch"},    {"http", "web_fetch"},
    {"pin", "context_pin"}, {"peek", "context_peek"}, {"unpin", "context_unpin"},
    {"squeeze", "squeezer"}, {"signatures", "squeezer"}, {"fmap", "squeezer"},
    {"dirtree", "tree"},    {"exec_output", "exec_output"}, {"exec_kill", "exec_kill"},
    {"exec_sessions", "exec_sessions"}, {"bg_output", "exec_output"},
    {"bg_kill", "exec_kill"}, {"bg_list", "exec_sessions"},
};

std::string dispatch(const std::string& toolName, const Json::Value& params) {
    auto& reg = ToolRegistry::instance();
    auto fn = reg.get(toolName);
    if (fn)
        return fn(params);
    auto it = ALIASES.find(toolName);
    if (it != ALIASES.end()) {
        fn = reg.get(it->second);
        if (fn)
            return fn(params);
    }
    return builtins::jsonErr("unknown tool: " + toolName);
}

void registerDefaults() {
    static std::atomic<bool> done{false};
    if (done.exchange(true))
        return;
    auto& reg = ToolRegistry::instance();
    reg.registerStreamingFn("exec", builtins::execStreaming);
    reg.registerStreamingFn("list", builtins::listStreaming);
    reg.registerStreamingFn("grep", builtins::grepStreaming);
    reg.registerStreamingFn("fs_read", builtins::fsReadStreaming);
    reg.registerFunction("exec_output", builtins::execOutput);
    reg.registerFunction("exec_kill", builtins::execKill);
    reg.registerFunction("exec_sessions", builtins::execSessions);
    reg.registerStreamingFn("fs_write", builtins::fsWriteStreaming);
    reg.registerStreamingFn("simple_fs_write", builtins::fsWriteStreaming);
    reg.registerStreamingFn("json", builtins::jsonStreaming);
    reg.registerStreamingFn("web_fetch", builtins::webFetchStreaming);
    reg.registerStreamingFn("sleep", builtins::sleepStreaming);
    reg.registerStreamingFn("artifact", builtins::artifactStreaming);
    reg.registerStreamingFn("squeezer", builtins::squeezerStreaming);
    reg.registerStreamingFn("tree", builtins::treeStreaming);
    // context_pin / peek / unpin are handled directly in Agent::dispatchTool because
    // they mutate Agent state (pinned_/peeking_ maps). Registering a stateless fallback
    // here would shadow that path.
    reg.registerStreamingFn("ask_tool", builtins::askToolStreaming);
}

}  // namespace leviathan::tools
