#include "src/core/agent.hpp"
#include "src/core/agent_xml.hpp"
#include "src/core/agent_run_helpers.hpp"
#include "src/core/agent_harness.hpp"
#include "src/core/turn_emitter.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/core/dispatch.hpp"

#include "../feeds/feed_engine.hpp"
#include "../protocol/noise.hpp"
#include "../tools/dispatch.hpp"
#include "../utils/ansi.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_set>

namespace leviathan {

Json::Value Agent::handleActionExecute(
    AgentContext &ctx, dispatch::ActionDispatcher &d,
    std::string &iterationRuntimeOutput, bool finalizationTurn,
    const protocol::ParsedAction &action) {
    std::lock_guard<std::recursive_mutex> actionGuard(actionExecMu_);
    // Async action threads must inherit this Agent's RunControl so tools see
    // Ctrl-X / per-agent stop instead of only the global kill flag.
    TlsRunGuard actionTlsGuard(&runControl_);
    // Finalization turn: refuse all side-effecting actions so the
    // model must close with <response final="true">.
    if (finalizationTurn) {
        Json::Value denied;
        denied["success"] = false;
        denied["error"] =
            "finalization turn: actions disabled — emit "
            "<response final=\"true\"> only"; // OR whatever we will treat it as such regardless
        denied["output"] = denied["error"];
        return denied;
    }

    protocol::ParsedAction expandedAction = action;
    expandedAction.params =
        expandValueRefs(action.params, actionResults_);
    if (!action.content.empty()) {
        Json::Value contentVal(action.content);
        Json::Value expandedContent =
            expandValueRefs(contentVal, actionResults_);
        if (expandedContent.isString())
            expandedAction.content = expandedContent.asString();
    }

    // Dedup only explicit read-only local tools, within the current model
    // generation (executedActions_ cleared at each iteration start). Any other
    // action is side-effect capable and invalidates the cache; stale exec/write
    // results must never be replayed.
    static const std::unordered_set<std::string> kReadOnlyDedup = {
        "fs_read", "list", "grep", "tree", "json", "squeezer"};
    const bool readOnlyDedup =
        expandedAction.type == protocol::ActionType::TOOL &&
        kReadOnlyDedup.count(expandedAction.name) != 0;
    std::string key = dispatch::dedupKey(expandedAction);
    if (readOnlyDedup) {
        auto it = executedActions_.find(key);
        if (it != executedActions_.end()) {
            Json::Value cached;
            Json::CharReaderBuilder r;
            std::string errs;
            std::istringstream ss(it->second);
            if (Json::parseFromStream(r, ss, &cached, &errs)) {
                actionResults_[expandedAction.id] =
                    expansionResultView(cached);
                return cached;
            }
        }
    }

    Json::Value result;
    auto t0 = std::chrono::steady_clock::now();
    // Route TOOL actions through agent (supports script tools +
    // sandbox) Other action types (agent/relic/feed) go through the
    // dispatcher
    if (expandedAction.type == protocol::ActionType::TOOL) {
        result = withSecrets(expandedAction, [&](const protocol::ParsedAction& ready) {
            return this->dispatchTool(ready, ctx.streaming, [&ctx]() {
                if (ctx.onToken) ctx.onToken("", false);
            });
        });
    } else if (expandedAction.type == protocol::ActionType::FEED) {
        // The model uses the import's name for a feed; the engine may know it by another.
        const size_t dot = expandedAction.name.find('.');
        const std::string label = expandedAction.name.substr(0, dot);
        protocol::ParsedAction feedAction = expandedAction;
        feedAction.name = feedKey(label) + (dot == std::string::npos ? "" : expandedAction.name.substr(dot));
        result = dispatch::dispatchFeed(feedAction, contextStatus());
    } else {
        result = withSecrets(expandedAction, [&](const protocol::ParsedAction& ready) { return d.dispatch(ready); });
    }
    auto t1 = std::chrono::steady_clock::now();
    double elapsedMs =
        std::chrono::duration_cast<std::chrono::microseconds>(t1 -
                                                              t0)
            .count() /
        1000.0;
    result["_elapsed_ms"] = elapsedMs; // metadata for renderer
    actionResults_[expandedAction.id] = expansionResultView(result);
    if (readOnlyDedup) {
        executedActions_[key] =
            Json::writeString(Json::StreamWriterBuilder(), result);
    } else {
        // Mutating / unknown side-effect tool: drop all cached reads.
        executedActions_.clear();
    }

    // Inject runtime result into cumulative trace and this
    // iteration's trace.
    {
        std::string resultTag = buildResultTag(action.id, result);
        rawLlOutput_ += "\n" + resultTag + "\n";
        iterationRuntimeOutput += resultTag + "\n";
    }

    // Store protocol result for TUI timeline. Debug mode must still
    // show action/result cards; only raw mode suppresses structured
    // UI.
    if (!ctx.raw) {
        bool ok = result.get("success", false).asBool();
        std::string summary;
        // A tool that has something better to show the operator than the text
        // the model reads (answers with secrets masked, a diff) sends `_card`.
        const std::string card =
            result["_card"].isString() ? result["_card"].asString() : std::string();
        if (ok && !card.empty()) {
            summary = card;
        } else if (ok) {
            std::string out = result.get("stdout", "").asString();
            if (!out.empty())
                summary = out;
            // Check multiple common result field names
            else if (result.isMember("result") &&
                     result["result"].isString())
                summary = result["result"].asString();
            else if (result.isMember("results") &&
                     result["results"].isString())
                summary = result["results"].asString();
            else if (result.isMember("output") &&
                     result["output"].isString())
                summary = result["output"].asString();
            else if (result.isMember("content") &&
                     result["content"].isString())
                summary = result["content"].asString();
            else if (result.isMember("data") &&
                     result["data"].isString())
                summary = result["data"].asString();
            // tree tool (manifests/tools/tree) puts the ascii map in
            // "tree", not "output". Without this, UI shows "tree" 4B.
            else if (result.isMember("tree") &&
                     result["tree"].isString())
                summary = result["tree"].asString();
            else if (result.isMember("tree") &&
                     result["tree"].isObject()) {
                Json::StreamWriterBuilder wb;
                wb["indentation"] = "";
                summary = Json::writeString(wb, result["tree"]);
            }
            // context_peek / pin / unpin return structured JSON
            // without an "output" string — synthesize a scannable
            // summary so RESULT cards are not empty tool-name
            // stubs.
            if (summary.empty() &&
                (expandedAction.name == "context_peek" ||
                 expandedAction.name == "context_pin" ||
                 expandedAction.name == "context_unpin" ||
                 expandedAction.name == "context_manage")) {
                std::ostringstream ss;
                if (result.isMember("path"))
                    ss << result["path"].asString();
                if (result.isMember("mode"))
                    ss << (ss.str().empty() ? "" : " · ")
                       << result["mode"].asString();
                if (result.isMember("bytes"))
                    ss << (ss.str().empty() ? "" : " · ")
                       << result["bytes"].asUInt64() << "B";
                if (result.isMember("cycles_remaining"))
                    ss << (ss.str().empty() ? "" : " · ")
                       << "cycles="
                       << result["cycles_remaining"].asInt();
                if (result.isMember("note") &&
                    result["note"].isString())
                    ss << (ss.str().empty() ? "" : "\n")
                       << result["note"].asString();
                if (result.isMember("error") &&
                    result["error"].isString())
                    ss << (ss.str().empty() ? "" : "\n")
                       << "error: " << result["error"].asString();
                summary = ss.str();
            }
            if (summary.empty())
                summary = action.name;
        } else {
            summary = action.name + " — " +
                      result.get("error", "?").asString();
            // A failed command's diagnosis is in stderr (or merged output);
            // the bare "exit code N" error left the card with nothing to read.
            std::string diag;
            for (const char* key : {"stderr", "output", "stdout"}) {
                if (result.isMember(key) && result[key].isString() &&
                    !result[key].asString().empty()) {
                    diag = result[key].asString();
                    break;
                }
            }
            while (!diag.empty() && (diag.back() == '\n' || diag.back() == ' '))
                diag.pop_back();
            // Header already carries "✗ … exit N"; lead with the diagnosis.
            if (!diag.empty()) summary = diag;
            if (!card.empty()) summary = card;
        }
        ProtocolResult protocolResult{
            action.id,
            ok,
            summary,
            action.name,
            result.get("exit_code", 0).asInt(),
            result.get("_elapsed_ms", 0.0).asDouble(),
            (size_t)summary.size()};
        protocolResults_.push_back(protocolResult);
        // If live output created a partial RESULT slot for this action, replace
        // it in place (stable protocol index / row) instead of duplicating.
        bool replacedPartial = false;
        protocol_.mutate([&](std::vector<ProtocolEvent>& evs) {
            for (auto it = evs.rbegin(); it != evs.rend(); ++it) {
                if (it->kind == ProtocolEventKind::RESULT && it->result.partial &&
                    it->result.id == protocolResult.id) {
                    it->result = protocolResult;
                    replacedPartial = true;
                    return;
                }
            }
        });
        if (!replacedPartial)
            protocol_.push({ProtocolEventKind::RESULT, "", {}, protocolResult});
        // Notify callback so TUI can stream tool results
        // immediately
        if (ctx.onToken && ctx.streaming)
            ctx.onToken("", false);
    }

    return result;
}


}  // namespace leviathan
