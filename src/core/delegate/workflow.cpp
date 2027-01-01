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
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_set>

namespace leviathan {

// What a later step can refer to is what the tool said, not how we ran it.
static Json::Value withoutRuntimeKeys(Json::Value v) {
    if (v.isObject())
        for (const char *k : {"_structured", "_elapsed_ms", "_card"})
            v.removeMember(k);
    return v;
}

static workflows::WorkflowResult unknownWorkflow(const std::string &name) {
    workflows::WorkflowResult r;
    r.workflowName = name;
    r.error = "unknown workflow: " + name + " (not in this agent's import.workflows, or its file did not load)";
    return r;
}

workflows::WorkflowResult Agent::handleWorkflowDelegate(
    AgentContext &ctx, const std::string &workflowName, const Json::Value &params) {
    auto wf =
        workflows::WorkflowEngine::instance().getCached(workflowName);
    if (wf.name.empty())
        return unknownWorkflow(workflowName);
    workflows::WorkflowRuntime rt;

    // Tool callback: dispatch a tool by name with params
    rt.executeTool = [this](const std::string &name,
                            const Json::Value &p) -> Json::Value {
        protocol::ParsedAction a;
        a.name = name;
        a.type = protocol::ActionType::TOOL;
        a.params = p;
        return withoutRuntimeKeys(dispatchTool(a));
    };

    // Agent callback: delegate to a sub-agent. Honors the
    // ephemeral / dump_context modifiers from the workflow step so
    // workflow agent actions match the behavior of direct
    // <action type="agent" ...> actions.
    rt.executeAgent =
        [this, &ctx](const workflows::WorkflowAgentInvocation &inv)
        -> Json::Value {
        std::shared_ptr<Agent> child;
        std::mutex* childMu = nullptr;
        {
            std::lock_guard<std::mutex> lk(subAgentMuMapMu_);
            auto it = subAgents_.find(inv.name);
            if (it == subAgents_.end() && !config_.manifestPath.empty()) {
                ManifestLoader::loadSubAgents(config_.manifestPath, *this,
                                              config_.provider);
                it = subAgents_.find(inv.name);
            }
            if (it != subAgents_.end()) {
                child = it->second;
                auto& slot = subAgentRunMus_[inv.name];
                if (!slot) slot = std::make_unique<std::mutex>();
                childMu = slot.get();
            }
        }
        if (!child || !childMu) {
            Json::Value err;
            err["success"] = false;
            err["error"] = "Unknown sub-agent: " + inv.name;
            return err;
        }
        // Same per-child serialization + delegation seatbelt as
        // handleAgentDelegate: parallel_race branches must not race history or
        // burn an inherited huge iteration budget.
        std::unique_lock<std::mutex> childGuard(*childMu);
        constexpr int kDelegatedChildIterCap = 32;
        if (child->config().iterationCap <= 0 ||
            child->config().iterationCap > kDelegatedChildIterCap)
            child->setIterationCap(kDelegatedChildIterCap);
        if (child->config().actionTimeoutSec <= 0 ||
            child->config().actionTimeoutSec > 600)
            child->setActionTimeoutSec(600);

        std::string childSessionId =
            inv.ephemeral
                ? std::string()
                : deriveSubAgentSessionId(ctx, config_, inv.name);
        std::string result;
        try {
            result = childSessionId.empty()
                         ? child->prompt(inv.instruction, "", inv.ephemeral)
                         : child->prompt(inv.instruction, childSessionId, false);
        } catch (const std::exception& e) {
            Json::Value err;
            err["success"] = false;
            err["error"] = std::string("workflow agent failed: ") + e.what();
            return err;
        }
        if (inv.dumpContext) {
            std::string trace =
                formatDelegatedTrace(inv.name, inv.instruction,
                                     child->iterationPrompts(),
                                     child->iterationOutputs());
            {
                std::lock_guard<std::mutex> lk(delegateTokenMu_);
                subAgentTraces_.push_back(trace);
            }
            Json::Value r;
            r["success"] = true;
            r["output"] = result;
            r["trace"] = trace;
            return r;
        }
        Json::Value r;
        r["success"] = true;
        r["output"] = result;
        return r;
    };

    // Slice 2: human callback — defaults to the step's default value.
    rt.executeHuman = [](const std::string &id,
                         const Json::Value &prompt) -> Json::Value {
        (void)id;
        return prompt.isMember("default")
                   ? Json::Value(prompt["default"])
                   : Json::Value("");
    };

    // Slice 2: relic callback — uses Reliquary singleton.
    rt.executeRelic = [](const std::string &name,
                         const std::string &action,
                         const Json::Value &params) -> Json::Value {
        auto &rel = relics::Reliquary::instance();
        if (!rel.has(name)) {
            Json::Value err;
            err["success"] = false;
            err["error"] = "unknown relic: " + name;
            return err;
        }
        auto result = rel.dispatch(name, action, params);
        Json::Value out;
        out["success"] = result.success;
        if (!result.error.empty())
            out["error"] = result.error;
        if (!result.data.isNull())
            out["data"] = result.data;
        return out;
    };

    // Slice 2: feed callback — uses FeedEngine singleton.
    // If step.action is set, calls it as a feed tool.
    // Otherwise refreshes the feed and returns the latest value.
    rt.executeFeed = [this](const std::string &name,
                        const Json::Value &query) -> Json::Value {
        auto &eng = feeds::FeedEngine::instance();
        std::string action =
            query.isMember("action") ? query["action"].asString() : "";
        if (!action.empty())
            return eng.callFeedTool(feedKey(name), action, query);
        feeds::Feed *feed = eng.getFeed(feedKey(name));
        if (!feed) {
            Json::Value err;
            err["success"] = false;
            err["error"] = "unknown feed: " + name;
            return err;
        }
        // A step is written by whoever wrote the workflow: it may set what an import may.
        if (const std::string why = feed->refuse(query, false); !why.empty()) {
            Json::Value err;
            err["success"] = false;
            err["error"] = why;
            return err;
        }
        auto result = feed->poll(query, contextStatus());
        Json::Value out;
        out["success"] = result.ok;
        out["name"] = result.name;
        out["summary"] = result.summary;
        out["json"] = result.json;
        Json::Value data;
        Json::CharReaderBuilder reader;
        std::string errs;
        std::istringstream ss(result.json);
        if (Json::parseFromStream(reader, ss, &data, &errs))
            out["data"] = data;  // ${step.data.field}
        if (!result.ok)
            out["error"] = result.summary;
        return out;
    };

    // Slice 2: emit — no-op by default
    rt.executeEmit = [](const std::string &event,
                        const Json::Value &payload) {
        (void)event;
        (void)payload;
    };

    // Slice 4: checkpoint — uses the agent's CheckpointHandler if set.
    rt.executeCheckpoint = [this](const std::string &id,
                                  const Json::Value &state) {
        if (checkpointHandler_)
            checkpointHandler_(id, state);
    };

    // Slice 6: parallel_race — fire all branches in parallel, first success
    // wins. Workers are owned and joined before returning (never detached);
    // this keeps the local WorkflowRuntime/ctx/this alive for all branches.
    rt.executeParallelRace =
        [this, &rt](const std::vector<workflows::WorkflowStep> &steps,
                    const std::map<std::string, Json::Value> & /*symbols*/)
        -> Json::Value {
        std::mutex mtx;
        std::condition_variable cv;
        Json::Value winner(Json::objectValue);
        std::atomic<bool> hasWinner{false};
        std::atomic<bool> cancel{false};
        std::vector<std::thread> workers;
        workers.reserve(steps.size());
        for (const auto &s : steps) {
            workers.emplace_back([&, s]() {
                if (cancel.load(std::memory_order_acquire)) return;
                Json::Value p;
                for (const auto &k : s.params.getMemberNames())
                    p[k] = s.params[k];
                Json::Value r;
                try {
                    if (s.type == "tool" && rt.executeTool) {
                        r = rt.executeTool(s.tool, p);
                    } else if (s.type == "agent" && rt.executeAgent) {
                        workflows::WorkflowAgentInvocation inv;
                        inv.name = s.agent;
                        inv.instruction = p.toStyledString();
                        r = rt.executeAgent(inv);
                    } else {
                        r["success"] = true;
                        r["note"] = "no runtime for type=" + s.type;
                    }
                } catch (const std::exception& e) {
                    r = Json::Value(Json::objectValue);
                    r["success"] = false;
                    r["error"] = std::string("parallel_race branch failed: ") + e.what();
                }
                if (cancel.load(std::memory_order_acquire)) return;
                if (!hasWinner.load(std::memory_order_acquire) && r.isObject() &&
                    r.get("success", false).asBool()) {
                    std::lock_guard<std::mutex> lock(mtx);
                    if (!hasWinner.load(std::memory_order_acquire)) {
                        winner = r;
                        winner["_winner_id"] = s.id;
                        hasWinner.store(true, std::memory_order_release);
                        cv.notify_all();
                    }
                }
            });
        }
        {
            std::unique_lock<std::mutex> lock(mtx);
            cv.wait_for(lock, std::chrono::milliseconds(1000),
                        [&] { return hasWinner.load(std::memory_order_acquire); });
        }
        // Signal branches that have not begun their side effect, then join all
        // workers before allowing rt/ctx/this to go out of scope.
        if (hasWinner.load(std::memory_order_acquire))
            cancel.store(true, std::memory_order_release);
        for (auto &w : workers)
            if (w.joinable()) w.join();
        Json::Value out(Json::objectValue);
        if (hasWinner.load(std::memory_order_acquire)) {
            out["winner"] = winner;
            out["race_strategy"] = "first-success";
        } else {
            out["winner"] = Json::Value(Json::objectValue);
            out["race_strategy"] = "timeout-no-winner";
        }
        return out;
    };

    // Recursive workflow call — builds its own runtime, not a copy of
    // rt
    rt.executeWorkflow =
        [this,
         &ctx](const std::string &name,
               const Json::Value &p) -> workflows::WorkflowResult {
        auto subWf =
            workflows::WorkflowEngine::instance().getCached(name);
        if (subWf.name.empty())
            return unknownWorkflow(name);
        workflows::WorkflowRuntime subRt;
        subRt.executeTool =
            [this](const std::string &tn,
                   const Json::Value &tp) -> Json::Value {
            protocol::ParsedAction a;
            a.name = tn;
            a.type = protocol::ActionType::TOOL;
            a.params = tp;
            return withoutRuntimeKeys(dispatchTool(a));
        };
        subRt.executeAgent =
            [this, &ctx](const workflows::WorkflowAgentInvocation &inv)
            -> Json::Value {
            auto it = subAgents_.find(inv.name);
            if (it == subAgents_.end() && !config_.manifestPath.empty()) {
                ManifestLoader::loadSubAgents(config_.manifestPath, *this,
                                              config_.provider);
                it = subAgents_.find(inv.name);
            }
            if (it == subAgents_.end()) {
                Json::Value err;
                err["success"] = false;
                err["error"] = "Unknown sub-agent: " + inv.name;
                return err;
            }
            std::string childSessionId =
                inv.ephemeral
                    ? std::string()
                    : deriveSubAgentSessionId(ctx, config_, inv.name);
            std::string result =
                childSessionId.empty()
                    ? it->second->prompt(inv.instruction, "",
                                         inv.ephemeral)
                    : it->second->prompt(inv.instruction,
                                         childSessionId, false);
            if (inv.dumpContext) {
                std::string trace = formatDelegatedTrace(
                    inv.name, inv.instruction,
                    it->second->iterationPrompts(),
                    it->second->iterationOutputs());
                subAgentTraces_.push_back(trace);
                Json::Value r;
                r["success"] = true;
                r["output"] = result;
                r["trace"] = trace;
                return r;
            }
            Json::Value r;
            r["success"] = true;
            r["output"] = result;
            return r;
        };
        return workflows::WorkflowEngine::instance().execute(subWf,
                                                             subRt, p);
    };

    return workflows::WorkflowEngine::instance().execute(wf, rt,
                                                         params);
}

}  // namespace leviathan
