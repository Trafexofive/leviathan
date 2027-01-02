#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — Tool Registry
// Holds sovereign Tool objects. Backward-compatible with raw callback API.
// =============================================================================

#include <json/json.h>

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

#include "tool.hpp"

namespace leviathan::tools {

std::string dispatch(const std::string& toolName, const Json::Value& params);
void registerDefaults();

// ── Convenience macro for static auto-registration ───────────────────────
#define REGISTER_TOOL(identifier, func_ptr)               \
    static bool ANONYMOUS_VAR(auto_register_##func_ptr) = \
        leviathan::tools::ToolRegistry::instance().registerFunction(identifier, func_ptr)

#define ANONYMOUS_VAR(str) ANONYMOUS_CONCAT(str, __LINE__)
#define ANONYMOUS_CONCAT(str, line) ANONYMOUS_CONCAT_(str, line)
#define ANONYMOUS_CONCAT_(str, line) str##line

// ═══════════════════════════════════════════════════════════════════════════
// ToolRegistry — singleton registry of sovereign Tool objects
// Sessions build agents while others run tools, so lookups and registrations
// lock. A Tool that was handed out stays valid: a replaced one is retired, not
// freed.
// ═══════════════════════════════════════════════════════════════════════════
class ToolRegistry {
   public:
    // ── Singleton ──
    static ToolRegistry& instance() {
        static ToolRegistry reg;
        return reg;
    }

    // ── Registration (new API) ──

    /// Register a sovereign Tool object.
    /// Returns true on success, false if a tool with this name already exists.
    bool registerTool(const Tool& tool) {
        if (tool.name().empty())
            return false;
        return registerTool(Tool(tool));
    }

    /// Register a Tool by moving it in.
    bool registerTool(Tool&& tool) {
        if (tool.name().empty())
            return false;
        std::unique_lock<std::shared_mutex> lock(mu_);
        if (find_(tool.name()))
            return false;  // already registered
        put_(tool.name(), std::move(tool));
        return true;
    }

    /// Register or replace — overwrites if exists
    bool registerOrReplace(const Tool& tool) {
        if (tool.name().empty())
            return false;
        std::unique_lock<std::shared_mutex> lock(mu_);
        put_(tool.name(), Tool(tool));
        return true;
    }

    // ── Registration (backward-compat API) ──

    /// Register a C++ function as a tool (creates a Tool internally).
    /// For full control (params, description), use registerTool() instead.
    bool registerFunction(const std::string& name, ToolCallback cb,
                          const std::string& description = "",
                          const std::vector<ToolParam>& params = {}) {
        std::unique_lock<std::shared_mutex> lock(mu_);
        // Check if already registered — if so, just update the callback
        if (const Tool* old = find_(name)) {
            // Create a new Tool with updated callback but keep existing definition
            // (We can't easily swap the callback on an existing Tool, so re-register)
            ToolDef def = old->definition();
            if (!description.empty())
                def.description = description;
            if (!params.empty())
                def.params = params;
            put_(name, Tool(def, std::move(cb)));
            return true;
        }

        ToolDef def;
        def.name = name;
        def.description = description;
        def.params = params;
        def.isNative = true;
        put_(name, Tool(def, std::move(cb)));
        return true;
    }

    /// Register a stream-aware native function. Legacy callers can still execute
    /// it without a stream callback; Agent dispatch passes one when the TUI is live.
    bool registerStreamingFunction(const std::string& name, StreamingToolCallback cb,
                                   const std::string& description = "",
                                   const std::vector<ToolParam>& params = {}) {
        std::unique_lock<std::shared_mutex> lock(mu_);
        ToolDef def;
        if (const Tool* old = find_(name))
            def = old->definition();
        def.name = name;
        if (!description.empty())
            def.description = description;
        if (!params.empty())
            def.params = params;
        def.isNative = true;
        put_(name, Tool(def, std::move(cb)));
        return true;
    }

    /// Legacy alias
    bool registerFn(const std::string& name, ToolCallback cb, const std::string& description = "",
                    const std::vector<ToolParam>& params = {}) {
        return registerFunction(name, std::move(cb), description, params);
    }

    bool registerStreamingFn(const std::string& name, StreamingToolCallback cb,
                             const std::string& description = "",
                             const std::vector<ToolParam>& params = {}) {
        return registerStreamingFunction(name, std::move(cb), description, params);
    }

    // ── Lookup ──

    /// Find a tool by name. Returns nullptr if not found.
    const Tool* findTool(const std::string& name) const {
        std::shared_lock<std::shared_mutex> lock(mu_);
        return find_(name);
    }

    /// Get the execution callback for a tool (backward compat).
    /// Returns nullptr if not found or if the tool has no native callback.
    ToolCallback get(const std::string& name) const {
        const Tool* found = findTool(name);
        if (!found)
            return nullptr;
        // For backward compat, wrap execute() into a callback
        const Tool& tool = *found;
        if (tool.isNative()) {
            // We can't extract the original callback, but we can delegate
            return [&tool](const Json::Value& args) -> std::string { return tool.execute(args); };
        }
        // Script tools: wrap via execute
        return [tool](const Json::Value& args) -> std::string { return tool.execute(args); };
    }

    // ── Checks ──

    /// Check if a tool is registered.
    bool has(const std::string& name) const {
        return findTool(name) != nullptr;
    }

    // ── Listing ──

    /// List all registered tool names.
    std::vector<std::string> listRegistered() const {
        std::shared_lock<std::shared_mutex> lock(mu_);
        std::vector<std::string> names;
        for (const auto& [name, _] : tools_)
            names.push_back(name);
        return names;
    }

    /// Get all registered tools
    std::vector<const Tool*> listTools() const {
        std::shared_lock<std::shared_mutex> lock(mu_);
        std::vector<const Tool*> tools;
        for (const auto& [_, tool] : tools_)
            tools.push_back(tool.get());
        return tools;
    }

    /// Legacy alias
    std::vector<std::string> list() const {
        return listRegistered();
    }

    /// Get count of registered tools
    size_t count() const {
        std::shared_lock<std::shared_mutex> lock(mu_);
        return tools_.size();
    }

    // ── Delete copy/move ──
    ToolRegistry(const ToolRegistry&) = delete;
    ToolRegistry& operator=(const ToolRegistry&) = delete;
    ToolRegistry(ToolRegistry&&) = delete;
    ToolRegistry& operator=(ToolRegistry&&) = delete;

   private:
    ToolRegistry() = default;
    ~ToolRegistry() = default;
    const Tool* find_(const std::string& name) const {
        auto it = tools_.find(name);
        return it == tools_.end() ? nullptr : it->second.get();
    }
    void put_(const std::string& name, Tool&& tool) {
        auto& slot = tools_[name];
        if (slot) retired_.push_back(std::move(slot));
        slot = std::make_unique<const Tool>(std::move(tool));
    }

    mutable std::shared_mutex mu_;
    std::map<std::string, std::unique_ptr<const Tool>> tools_;
    std::vector<std::unique_ptr<const Tool>> retired_;
};

}  // namespace leviathan::tools
