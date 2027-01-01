// src/core/builtins/context_peek.cpp — Agent-owned context_peek builtin
#include "../agent.hpp"
#include "context_common.hpp"
#include "src/economy/compaction.hpp"
#include "src/economy/rewrite.hpp"

#include <fstream>
#include <filesystem>

namespace leviathan {

Json::Value Agent::contextPeek(const std::string& path, int cycles, bool force) {
    if (path.empty())
        return agent_builtins::contextErr("path is required");
    if (cycles < 0)
        cycles = 1;
    if (cycles == 0)
        cycles = 1;
    // C2: ctx:// archive addresses resolve to compaction archive bodies.
    if (path.rfind("ctx://", 0) == 0) {
        // ctx://step/<action id>: a step the rewrite view shortened.
        auto body = rewrite::readStep(history_, path);
        if (!body) body = compaction::readCtxAddress(path, (session::leviathanDataRoot() / "compact").string());
        if (!body)
            return agent_builtins::contextErr("archive address not found: " + path);
        if (!force && body->size() > kContextSizeLimit) {
            return agent_builtins::contextErr(
                "size " + std::to_string(body->size()) + " exceeds limit " +
                std::to_string(kContextSizeLimit) + " (override with force: true)");
        }
        PeekEntry e;
        e.displayPath = path;
        e.bytes = body->size();
        e.content = std::move(*body);
        e.cyclesRemaining = cycles;
        e.bornIteration = liveIteration_.load(std::memory_order_relaxed);
        peeking_[path] = std::move(e);
        Json::Value r;
        r["success"] = true;
        r["path"] = path;
        r["bytes"] = (Json::UInt64)peeking_[path].bytes;
        r["mode"] = "peek";
        r["archive"] = true;
        r["cycles_remaining"] = cycles;
        r["pinned_count"] = (int)pinned_.size();
        r["peek_count"] = (int)peeking_.size();
        return r;
    }

    {
        std::error_code ec;
        if (std::filesystem::is_directory(path, ec))
            return agent_builtins::contextErr("not a regular file (directory): " + path);
    }

    std::string key = agent_builtins::canonicaliseContextKey(path);

    std::ifstream f(key);
    if (!f) {
        f.open(path);
        if (!f)
            return agent_builtins::contextErr("file not found: " + path);
        key = agent_builtins::canonicaliseContextKey(path);
    }
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (!force && content.size() > kContextSizeLimit) {
        return agent_builtins::contextErr("size " + std::to_string(content.size()) + " exceeds limit " +
                                          std::to_string(kContextSizeLimit) + " (override with force: true)");
    }

    if (pinned_.count(key)) {
        Json::Value r;
        r["success"] = true;
        r["path"] = path;
        r["mode"] = "pinned";
        r["note"] = "already pinned; peek ignored";
        return r;
    }

    PeekEntry e;
    e.displayPath = path;
    e.content = std::move(content);
    e.bytes = e.content.size();
    e.cyclesRemaining = cycles;
    e.bornIteration = liveIteration_.load(std::memory_order_relaxed);
    peeking_[key] = std::move(e);

    Json::Value r;
    r["success"] = true;
    r["path"] = path;
    r["bytes"] = (Json::UInt64)peeking_[key].bytes;
    r["mode"] = "peek";
    r["cycles_remaining"] = cycles;
    r["pinned_count"] = (int)pinned_.size();
    r["peek_count"] = (int)peeking_.size();
    return r;
}

}  // namespace leviathan
