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

Json::Value Agent::handleAgentDelegate(AgentContext &ctx,
                                       const protocol::ParsedAction &action,
                                       const std::string &instruction) {
    const std::string &agentName = action.name;
    auto it = subAgents_.find(agentName);
    if (it == subAgents_.end()) {
        // Manifest may have gained the sub-agent since load (operator edited
        // import.agents live). Try reload once before reporting unknown.
        if (!config_.manifestPath.empty()) {
            ManifestLoader::loadSubAgents(config_.manifestPath, *this,
                                          config_.provider);
            it = subAgents_.find(agentName);
        }
    }
    if (it == subAgents_.end()) {
        Json::Value err;
        err["success"] = false;
        err["error"] = "Unknown sub-agent: " + agentName;
        return err;
    }

    // op: prompt (default) | inspect/status/context/history | list | steer | cancel/stop/kill
    // XML attrs land in params (parser extra-attr path), e.g.
    //   <action type="agent" name="reader" op="inspect" last_n="10"/>
    //   <action type="agent" name="reader" inspect="true"/>
    std::string op = "prompt";
    if (action.params.isMember("op") &&
        action.params["op"].isString() &&
        !action.params["op"].asString().empty())
        op = action.params["op"].asString();
    else if (action.params.isMember("inspect")) {
        const auto &iv = action.params["inspect"];
        if ((iv.isBool() && iv.asBool()) ||
            (iv.isString() &&
             (iv.asString() == "true" || iv.asString() == "1")) ||
            (iv.isInt() && iv.asInt() != 0))
            op = "inspect";
    }

    auto childBusy = [&]() {
        bool busy = false;
        {
            std::lock_guard<std::mutex> g(subAgentMuMapMu_);
            auto mit = subAgentRunMus_.find(agentName);
            if (mit != subAgentRunMus_.end() && mit->second) {
                if (!mit->second->try_lock())
                    busy = true;
                else
                    mit->second->unlock();
            }
        }
        return busy;
    };

    // op=list: fleet status for every registered child. Handled before
    // the unknown-agent check — the name is irrelevant, the table is global.
    if (op == "list") {
        Json::Value out = fleetStatus();
        out["agent"] = agentName;
        out["op"] = "list";
        return out;
    }

    // Control ops must NOT take the per-child run mutex: they are designed to
    // reach a running child (visibility/steer/cancel without deadlock).
    if (op == "steer" || op == "cancel" || op == "stop" || op == "kill") {
        Json::Value out;
        out["op"] = op;
        out["agent"] = agentName;
        out["busy"] = childBusy();
        if (op == "steer") {
            std::string text = action.params.get("text", "").asString();
            if (text.empty()) text = action.params.get("message", "").asString();
            if (text.empty()) text = action.params.get("instruction", "").asString();
            if (text.empty()) text = action.params.get("content", "").asString();
            if (text.empty()) text = instruction;
            if (text.empty()) {
                Json::Value err;
                err["success"] = false;
                err["op"] = op;
                err["agent"] = agentName;
                err["error"] = "steer requires text/message content";
                return err;
            }
            it->second->queueSteer(text);
            out["success"] = true;
            out["steered"] = true;
            out["pending_steer"] = it->second->hasPendingSteer();
            out["output"] = "steer queued for " + agentName +
                            " (injected at next safe boundary)";
            return out;
        }
        it->second->requestStop(RunStopKind::Operator);
        out["success"] = true;
        out["cancel_requested"] = true;
        out["output"] = "cancel requested for " + agentName +
                        " (cooperative; current generation aborts, state kept)";
        if (op == "kill") {
            // Best-effort dispose of queued steer; history kept for forensics
            // unless the operator explicitly clears it later.
            out["killed"] = true;
            out["note"] = "kill = cancel + drop pending steer; history retained";
            it->second->takeSteer();
        }
        return out;
    }

    if (op == "inspect" || op == "status" || op == "context" || op == "history") {
        int lastN = action.params.get("last_n", 20).asInt();
        if (lastN <= 0)
            lastN = 20;
        Json::Value snap = it->second->inspectContext(lastN);
        snap["op"] = op;
        snap["agent"] = agentName;
        // Compact summary for the RESULT card — last tools/errors, not only a
        // teaser thought. Operators were polling inspect and seeing the same
        // first sentence forever while the child was stuck.
        std::ostringstream sum;
        sum << agentName << " context: history="
            << snap.get("history_total", 0).asInt()
            << " events=" << snap.get("protocol_events", 0).asInt()
            << " raw=" << snap.get("raw_bytes", 0).asUInt64() << "B";
        // Last few protocol events from the child.
        const auto &evs = it->second->protocolEvents();
        int shown = 0;
        for (auto rit = evs.rbegin(); rit != evs.rend() && shown < 6; ++rit) {
            if (rit->kind == ProtocolEventKind::ACTION) {
                sum << "\n  ▸ " << rit->action.type << ":" << rit->action.name
                    << " #" << rit->action.id;
                ++shown;
            } else if (rit->kind == ProtocolEventKind::RESULT) {
                sum << "\n  " << (rit->result.ok ? "✓" : "✗") << " #"
                    << rit->result.id << " " << rit->result.toolName;
                ++shown;
            } else if (rit->kind == ProtocolEventKind::STATUS) {
                std::string t = rit->text;
                if (t.size() > 120) t = t.substr(0, 118) + "…";
                sum << "\n  status: " << t;
                ++shown;
            }
        }
        if (!snap.get("response_output", "").asString().empty()) {
            std::string ro = snap["response_output"].asString();
            if (ro.size() > 240) ro = ro.substr(0, 238) + "…";
            sum << "\nlast_response: " << ro;
        } else if (!evs.empty() && evs.back().kind == ProtocolEventKind::THOUGHT) {
            std::string t = evs.back().text;
            if (t.size() > 160) t = t.substr(0, 158) + "…";
            sum << "\nlast_thought: " << t;
        }
        snap["output"] = sum.str();
        snap["success"] = true;
        snap["busy"] = childBusy();
        snap["state"] = childBusy() ? "running" : "idle";
        snap["provider"] = it->second->config().provider;
        snap["model"] = it->second->config().model;
        snap["pending_steer"] = it->second->hasPendingSteer();
        return snap;
    }

    std::mutex* childMu = nullptr;
    {
        std::lock_guard<std::mutex> g(subAgentMuMapMu_);
        auto& slot = subAgentRunMus_[agentName];
        if (!slot) slot = std::make_unique<std::mutex>();
        childMu = slot.get();
    }
    // Shared children serialize per-name; per-spawn clones are private to
    // this call and take no lock (sibling clones and shared runs overlap).
    // The override flags live in params, so decide before locking.
    const bool wantsClone =
        !action.params.get("model", "").asString().empty() ||
        !action.params.get("provider", "").asString().empty();
    std::unique_lock<std::mutex> childRunGuard;
    if (!wantsClone)
        childRunGuard = std::unique_lock<std::mutex>(*childMu);

    bool forceEphemeral = jsonBool(action.params, "ephemeral", false);
    bool dumpContext = jsonBool(action.params, "dump_context", false);
    // Per-spawn engine override: model= / provider= params run this spawn
    // on a different engine via a fresh ephemeral clone. Never mutates the
    // shared registered child (which concurrent siblings may be using).
    std::string overrideModel = action.params.get("model", "").asString();
    std::string overrideProvider = action.params.get("provider", "").asString();
    const bool useClone = !overrideModel.empty() || !overrideProvider.empty();
    std::shared_ptr<Agent> clone;
    if (useClone) {
        std::string err;
        clone = buildEphemeralChild(agentName, overrideModel,
                                    overrideProvider, err);
        if (!clone) {
            Json::Value fail;
            fail["success"] = false;
            fail["error"] = err;
            return fail;
        }
    }
    Agent* target = useClone ? clone.get() : it->second.get();
    // Lock state: shared path already holds childRunGuard from above;
    // clones took no lock.
    std::string childSessionId =
        (forceEphemeral || useClone)
            ? ""
            : deriveSubAgentSessionId(ctx, config_, agentName);
    // Ephemeral child calls must not leak prior in-memory history into
    // this mission (non-ephemeral reuses the same Agent object; clones
    // and forced-ephemeral runs start clean).
    if (forceEphemeral && !useClone) {
        it->second->clearHistory();
    }
    // Hard seatbelt: parent-delegated children must not inherit 400–1800
    // iteration budgets (live dump: coder burned minutes until cancel).
    // Cap delegated runs; leave standalone launches alone via setMaxIterations
    // only for this call's agent object (sub-agent is reused — clamp stays,
    // which is correct for nested thrash prevention).
    {
        constexpr int kDelegatedChildIterCap = 32;
        int cur = target->config().iterationCap;
        if (cur <= 0 || cur > kDelegatedChildIterCap)
            target->setIterationCap(kDelegatedChildIterCap);
        // Wall: action timeout attr or parent actionTimeoutSec, floor 60s ceiling 600s.
        int wall = action.timeout > 0 ? action.timeout : config_.actionTimeoutSec;
        if (wall <= 0) wall = 180;
        if (wall < 60) wall = 60;
        if (wall > 600) wall = 600;
        target->setActionTimeoutSec(wall);
    }
    // Stream the child's progress to the parent's UI so it stays alive
    // (byte counter + spinner) during the synchronous sub-agent call.
    // Without this, the child runs for seconds with zero UI updates —
    // the 'freeze after the first thought block ends' symptom. The
    // child's generateStream calls ctx.onToken("") as a heartbeat but
    // the actual bytes land in the CHILD's rawLlOutput_, so we forward
    // the child's raw delta through the parent's onToken. The parent's
    // onToken publishes non-empty tokens directly (see runAgentTurn).
    // Fan-out note: sibling children share the parent's onToken, so the
    // forward is serialized under delegateTokenMu_ (bridge is not thread-safe).
    Agent *childPtr = target;
    std::shared_ptr<size_t> childSeen = std::make_shared<size_t>(0);
    StreamCallback childProgress = [this, childPtr, childSeen,
                                    &ctx](const std::string &, bool) {
        if (!ctx.onToken)
            return;
        std::lock_guard<std::mutex> g(delegateTokenMu_);
        const std::string &r = childPtr->rawLlOutput();
        if (r.size() > *childSeen) {
            ctx.onToken(r.substr(*childSeen), false);
            *childSeen = r.size();
        }
    };
    // Further prompts reuse the child session id → continuous history.
    // Label source as ParentAgent so the child sees who asked.
    std::string result =
        childSessionId.empty()
            ? target->prompt(
                  instruction, childProgress, "", forceEphemeral || useClone,
                  PromptSource::ParentAgent, config_.name)
            : target->prompt(
                  instruction, childProgress, childSessionId, false,
                  PromptSource::ParentAgent, config_.name);
    // Fold-up economy: shrink child history before parent reuses it next time.
    // Clones are discarded, so only the shared child needs the fold.
    if (!useClone && config_.compaction.childBeforeReturn)
        it->second->compactHistoryInPlaceIfConfigured();
    std::string trace;
    if (dumpContext) {
        trace = formatDelegatedTrace(agentName, instruction,
                                     it->second->iterationPrompts(),
                                     it->second->iterationOutputs());
        // Sibling delegates overlap; the trace log is shared parent state.
        std::lock_guard<std::mutex> g(delegateTokenMu_);
        subAgentTraces_.push_back(trace);
    }
    return makeSubAgentResult(result, trace, dumpContext);
}

Json::Value Agent::fleetStatus() {
    Json::Value out;
    out["success"] = true;
    Json::Value kids(Json::arrayValue);
    std::lock_guard<std::mutex> g(subAgentMuMapMu_);
    for (const auto& [name, child] : subAgents_) {
        Json::Value k;
        k["name"] = name;
        bool busy = false;
        auto mit = subAgentRunMus_.find(name);
        if (mit != subAgentRunMus_.end() && mit->second) {
            if (!mit->second->try_lock())
                busy = true;
            else
                mit->second->unlock();
        }
        k["busy"] = busy;
        k["state"] = busy ? "running" : "idle";
        k["provider"] = child->config().provider;
        k["model"] = child->config().model;
        k["history"] = (Json::UInt64)child->history().size();
        k["pending_steer"] = child->hasPendingSteer();
        auto evs = child->protocolEvents();
        if (!evs.empty()) {
            const auto& ev = evs.back();
            if (ev.kind == ProtocolEventKind::ACTION)
                k["last"] = "action " + ev.action.type + ":" + ev.action.name;
            else if (ev.kind == ProtocolEventKind::RESULT)
                k["last"] = std::string("result ") + (ev.result.ok ? "ok" : "error") +
                            " #" + ev.result.id;
            else if (ev.kind == ProtocolEventKind::STATUS)
                k["last"] = "status " + ev.text.substr(0, 80);
            else if (ev.kind == ProtocolEventKind::THOUGHT)
                k["last"] = "thought";
            else
                k["last"] = "event";
        }
        kids.append(k);
    }
    out["children"] = kids;
    out["output"] =
        "fleet: " + std::to_string(kids.size()) + " children";
    return out;
}

std::shared_ptr<Agent> Agent::buildEphemeralChild(const std::string& agentName,
                                                  const std::string& model,
                                                  const std::string& provider,
                                                  std::string& err) {
    if (config_.manifestPath.empty()) {
        err = "per-spawn model/provider override needs a manifest parent "
              "(builtin agent has no sub-agent manifests to clone)";
        return nullptr;
    }
    fs::path agentManifest = ManifestLoader::resolveSubAgentManifest(
        fs::path(config_.manifestPath), agentName);
    if (agentManifest.empty()) {
        err = "Unknown sub-agent: " + agentName;
        return nullptr;
    }
    auto subCfg = ManifestLoader::loadAgentConfig(agentManifest.string());
    // Compaction inherit, mirroring loadSubAgents.
    {
        const auto& pc = config_.compaction;
        if (pc.subagentsInherit && pc.enabled && !subCfg.compaction.configured) {
            subCfg.compaction = pc;
            subCfg.compaction.configured = true;
        }
    }
    if (!provider.empty())
        subCfg.provider = provider;
    if (!model.empty())
        subCfg.model = model;
    auto engine = providers::createProvider(subCfg.provider, subCfg.model);
    if (!engine) {
        err = "per-spawn override rejected: no provider for " +
              subCfg.provider + "/" + subCfg.model;
        return nullptr;
    }
    auto child = std::make_shared<Agent>(subCfg, engine);
    auto schemas = ManifestLoader::loadTools(agentManifest.string(), *child);
    ManifestLoader::loadFeeds(agentManifest.string(), *child);
    ManifestLoader::loadRelics(agentManifest.string(), *child);
    const auto& rc = subCfg.promptBuilding.runtimeCapabilities;
    std::string schemaXml = ManifestLoader::toolSchemasToXml(
        schemas, 8, rc.inputSchemas, rc.returnSchemas, rc.usageExamples);
    if (!schemaXml.empty())
        child->setEnv("__TOOL_SCHEMAS__", schemaXml);
    std::string skillsXml =
        ManifestLoader::loadSkillsXml(agentManifest.string());
    if (!skillsXml.empty())
        child->setEnv("__SKILLS_XML__", skillsXml);
    std::string modsXml =
        ManifestLoader::loadPromptModulesXml(agentManifest.string());
    if (!modsXml.empty())
        child->setEnv("__PROMPT_MODULES_XML__", modsXml);
    return child;
}



}  // namespace leviathan
