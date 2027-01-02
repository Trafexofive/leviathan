#include "src/core/agent.hpp"
#include "src/core/loop/run_loop_state.hpp"
#include "src/core/agent_xml.hpp"
#include "src/core/agent_run_helpers.hpp"
#include "src/core/agent_harness.hpp"
#include "src/core/turn_emitter.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/core/dispatch.hpp"

#include "../feeds/feed_engine.hpp"
#include "../providers/generic_openai.hpp"
#include "../protocol/noise.hpp"
#include "../tools/dispatch.hpp"
#include "../utils/ansi.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_set>

namespace leviathan {

namespace {

bool finalActionResultOk(const Json::Value& r) {
    if (!r.isObject()) return false;
    if (r.isMember("success") && !r["success"].asBool()) return false;
    if (r.isMember("ok") && r["ok"].isBool() && !r["ok"].asBool()) return false;
    if (r.isMember("protocol_error") && r["protocol_error"].isString() &&
        !r["protocol_error"].asString().empty())
        return false;
    if (r.isMember("error")) {
        std::string e;
        if (r["error"].isString()) e = r["error"].asString();
        if (!e.empty() && (!r.isMember("success") || !r["success"].asBool()))
            return false;
    }
    return true;
}

std::string finalActionOutput(const Json::Value& r) {
    if (!r.isObject()) return {};
    static const char* kKeys[] = {"final", "final_response", "response", "output",
                                  "content", "result", "results", "stdout", "text",
                                  "message", "tree", "data"};
    for (const char* k : kKeys) {
        if (!r.isMember(k)) continue;
        const Json::Value& v = r[k];
        std::string s;
        if (v.isString()) s = v.asString();
        else if (v.isArray() || v.isObject()) {
            if ((v.isArray() && v.empty()) || (v.isObject() && v.getMemberNames().empty()))
                continue;
            Json::StreamWriterBuilder w;
            w["indentation"] = "";
            s = Json::writeString(w, v);
        } else if (v.isBool() || v.isNumeric()) {
            s = v.toStyledString();
        }
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
            s.pop_back();
        size_t a = s.find_first_not_of(" \t\n\r");
        if (a != std::string::npos) return s.substr(a);
    }
    // Structured tool result without a text key: serialize non-metadata fields.
    static const std::set<std::string> meta = {"success", "exit", "exit_code", "signal",
                                               "ms", "_elapsed_ms", "_card", "timed_out",
                                               "stdout_truncated", "stderr_truncated",
                                               "truncated"};
    Json::Value slim(Json::objectValue);
    for (auto it = r.begin(); it != r.end(); ++it) {
        std::string k = it.key().asString();
        if (!meta.count(k)) slim[k] = *it;
    }
    if (!slim.getMemberNames().empty()) {
        Json::StreamWriterBuilder w;
        w["indentation"] = "";
        return Json::writeString(w, slim);
    }
    return {};
}

}  // namespace

namespace {
// LEVIATHAN_PROMPT_DUMP_DIR: per-iteration request (<agent>-iter-N.txt) and
// raw model output (<agent>-iter-N.response.txt). Headless runs have no
// /debug dump-prompt; diffing consecutive requests traces a cache miss to the
// message that changed, and the raw output shows what the parser was given.
// Opt-in only: both can hold file contents.
void dumpIterationText(const std::string &agent, int iteration, const char *ext,
                       const std::string &text) {
    const char *dumpDir = std::getenv("LEVIATHAN_PROMPT_DUMP_DIR");
    if (!dumpDir || !*dumpDir) return;
    std::error_code ec;
    std::filesystem::create_directories(dumpDir, ec);
    char name[128];
    std::snprintf(name, sizeof name, "/%s-iter-%04d.%s", agent.c_str(), iteration, ext);
    std::ofstream(std::string(dumpDir) + name, std::ios::trunc) << text;
}
}  // namespace

std::string Agent::runLoop(AgentContext &ctx) {
    // TlsRunGuard in prompt() already armed this agent's RunControl.
    // g_hardKill (SIGINT/SIGTERM) is left alone.
    // ==================================================================
    // 1. Turn setup - clear per-turn outputs, establish protocol epoch.
    //    continuation decides whether prior transcript survives.
    // ==================================================================
    std::string fullResponse;
    std::string rawOutput;
    // Continuation = this Agent already has transcript from a prior prompt().
    // Sub-agents are reused in-process; wiping protocolEvents_ here made every
    // drilldown show only the latest call, and broke the illusion (and the
    // contract) of a continuous non-ephemeral child conversation.
    const bool continuation = !history_.empty();
    rawLlOutput_.clear();
    responseOutput_.clear();
    thoughtOutput_.clear();
    iterationPrompts_.clear();
    iterationOutputs_.clear();
    subAgentTraces_.clear();
    // Vet-fix: bound the "tap back if same kind" merge window. Previously
    // on a continuation, protocolEvents_ was preserved across turns and
    // the next prompt's stream-merge logic did
    // `protocolEvents_.back().text += ev.content` against an event from
    // the *previous* turn — making thoughts appear to "stream into" an
    // already-finalized THOUGHT block. Track an epoch so onEvent only
    // merges with events from THIS runLoop.
    size_t runEpochStart = continuation ? protocol_.size() : size_t(0);
    if (!continuation) {
        protocolActions_.clear();
        protocolResults_.clear();
        protocol_.clear();
        runEpochStart = 0; // re-derive after clear
    }

    // -- 2. Initiator input -------------------------------------------
    //    Exactly one history entry per turn, tagged by source. The
    //    trailing-equal check guards against a pre-seeded User: line.
    // ------------------------------------------------------------------
    // Push initiator input once at start (NOT per-iteration). Parent-agent
    // delegates are labeled so the child can distinguish them from the human.
    // Vet-fix: skip when the submitter pre-seeded history_ with the same
    // text — submitComposer can write a saveSession immediately on first
    // non-empty turn (so a TUI that crashes before prompt() runs still has
    // something on disk), but that gives the prompt path a duplicate User:
    // entry. Detect the trailing-equal-or-prefix and skip the second push.
    // Cache routing key: stable for this agent across every call of the
    // session (session id when persisted, else a per-instance id), and
    // distinct per agent because sub-agents have different prefixes.
    if (provider_) {
        if (cacheKeyFallback_.empty())
            cacheKeyFallback_ = "lev-" + std::to_string(
                std::chrono::steady_clock::now().time_since_epoch().count());
        lastCacheKey_ =
            (ctx.sessionId.empty() ? cacheKeyFallback_ : ctx.sessionId) + ":" + config_.name;
        provider_->setPromptCacheKey(lastCacheKey_);
    }
    if (ctx.source == PromptSource::ParentAgent) {
        std::string from = ctx.sourceName.empty() ? "parent" : ctx.sourceName;
        history_.push_back("Parent(" + from + "): " + ctx.userInput);
    } else if (ctx.source == PromptSource::Internal) {
        history_.push_back("System: " + ctx.userInput);
    } else if (ctx.userInput.empty() && continuation) {
        // Silent /continue — resume the loop from existing history without
        // injecting a User: line (no "continue", no ".").
    } else {
        // Vet-fix: submitComposer pre-seeds history_ with the same user
        // text so a TUI exit before this method runs still lands the
        // typed prompt on disk. Skip a trailing-equal User: line to
        // avoid duplicating records on the next prompt.
        const std::string needle = "User: " + ctx.userInput;
        bool alreadyLast = !history_.empty() && history_.back() == needle;
        if (!alreadyLast) {
            history_.push_back(needle);
        }
    }

    // Parser lives across iterations — usedActionIds_ and finalResponseSeen_
    // persist so duplicate-ID and post-final enforcement works cross-turn.
    // -- 3. Turn policy and limits ------------------------------------
    //    Policy and limits live in run_loop_state.hpp; the loop only
    //    reads them. Parser state persists across iterations by design.
    // ------------------------------------------------------------------
    protocol::Parser parser;

    // Completion policy is resolved in run_loop_state.hpp so the rule is
    // readable without reading the loop body.
    const runloop::CompletionPolicy compPolicy = runloop::resolveCompletionPolicy(config_);
    const bool autonomous = (config_.runtimeMode == "autonomous");
    std::string missionPrompt = ctx.userInput;
    if (missionPrompt.empty()) {
        for (const auto& h : history_) {
            if (h.rfind("User: ", 0) == 0) {
                std::string m = h.substr(6);
                if (!m.empty() && m[0] != '[') { missionPrompt = m; break; }
            }
        }
    }

    runloop::State state;  // recovery / finalization bookkeeping (see header)


    const runloop::Limits limits = runloop::Limits::from(config_);
    const int workCap = limits.workCap;
    int cycleEnd = workCap;  // autonomous mode treats max_iterations as a checkpoint




    TurnEmitter emit{history_, protocol_, ctx.onToken, ctx.iteration,
                     workCap, config_.thinkingLevel, runEpochStart};

    // Autonomous continuation: never stop on a stall/checkpoint; refire the
    // original mission with an explicit protocol reminder and keep working.
    // Repeated stalls escalate (strategy shift, bounded backoff, alt/fallback
    // tier switch) instead of hammering the identical prompt forever — while
    // still never stopping the mission.
    int autoContinueStreak = 0;
    auto switchTierForStall = [&](int nextTier, const std::string& why) -> bool {
        const EngineTierConfig* t = nextTier == 1 ? &config_.altTier
                                                  : &config_.fallbackTier;
        if (t->provider.empty() || t->model.empty()) return false;
        try {
            auto np = makeFailoverProvider(t->provider, t->model);
            if (!np) return false;
            if (!fallbackSwappedThisTurn_) {
                fallbackSavedProvider_ = provider_;
                fallbackSavedProviderName_ = config_.provider;
                fallbackSavedModel_ = config_.model;
                fallbackSwappedThisTurn_ = true;
            }
            np->setQuietLogs(silenceTerminal_);
            setProvider(np, t->provider, t->model);
            engineTier_ = nextTier;
            if (nextTier == 1) altTriedThisTurn_ = true;
            else fallbackTriedThisTurn_ = true;
            applyProviderRetryPolicy(t->retry);
            if (t->hasTemperature && provider_) provider_->setTemperature(t->temperature);
            if (t->hasMaxTokens && provider_) provider_->setMaxTokens(t->maxTokens);
            const std::string label = nextTier == 1 ? "ALT" : "FALLBACK";
            emit.status("[" + label + "] stalled — strategy switch to " + t->provider +
                        "/" + t->model + " · " + why);
            emit.harness(label,
                         "Repeated stalls (" + std::to_string(autoContinueStreak) +
                             "): switched engine to " + t->provider + "/" + t->model +
                             " for the rest of this turn. reason: " + why,
                         "runtime");
            return true;
        } catch (const std::exception& e) {
            emit.status(std::string("[STALL SWITCH] ") + (e.what() ? e.what() : "failed"));
            return false;
        }
    };
    auto injectAutonomousContinue = [&](const std::string& code,
                                        const std::string& reason,
                                        int iteration,
                                        bool stall = false) {
        if (stall) ++autoContinueStreak;
        const int streak = stall ? autoContinueStreak : 0;
        std::ostringstream tag;
        tag << "<harness kind=\"autonomous_continue\" code=\"" << code
            << "\" iteration=\"" << iteration << "\"";
        if (stall) tag << " stall_streak=\"" << streak << "\"";
        tag << ">\n"
            << "The mission is NOT finished. Autonomous mode never stops on a "
               "bare-text/thought-only stall or an iteration checkpoint.\n"
            << "Refire the original mission and continue immediately:\n"
            << "<mission>\n" << missionPrompt << "\n</mission>\n"
            << "Protocol requirement: emit real <action type=\"tool\" name=\"...\" "
               "id=\"unique\">...</action> calls (JSON body OR "
               "<parameter name=\"key\">value</parameter> tags), never narrate "
               "tool calls as plain text. Emit <response final=\"true\"> only "
               "when the entire mission is complete.\n";
        if (stall && streak >= 2)
            tag << "STRATEGY SHIFT (stall " << streak
                << "): do NOT repeat the previous thought/plan. Emit exactly ONE "
                   "concrete action with an imported tool that changes the state "
                   "or gathers missing ground truth. If the previous approach is "
                   "blocked, choose a different tool or split the problem.\n";
        if (stall && streak >= 4)
            tag << "ESCALATION (stall " << streak
                << "): you are burning repeats. Re-read the latest <result> and "
                   "operator steer; write a 1-line resume note of what is proven "
                   "so far, then execute the smallest next action that unlocks "
                   "progress. No restating the mission.\n";
        tag << "</harness>";
        history_.push_back("System: " + tag.str());
        emit.harness("AUTO_CONTINUE", reason + " · " + code +
                                          (stall ? (" · streak=" + std::to_string(streak)) : ""),
                     "runtime");
        if (stall && streak == 3 && engineTier_ == 0) {
            switchTierForStall(1, "3 consecutive autonomous stalls");
        } else if (stall && streak == 6 && engineTier_ <= 1) {
            switchTierForStall(2, "6 consecutive autonomous stalls");
        }
        if (stall && streak >= 2) {
            int waitMs = std::min(300 * (streak - 1), 1500);
            auto deadline = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(waitMs);
            while (g_running && std::chrono::steady_clock::now() < deadline) {
                auto step = std::min(
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        deadline - std::chrono::steady_clock::now()),
                    std::chrono::milliseconds(100));
                if (step.count() > 0) std::this_thread::sleep_for(step);
            }
        }
        if (ctx.onToken) ctx.onToken("", false);
    };

    // Work turns 1..workCap, then at most one FINALIZATION turn (tools
    // disabled) so the model always gets an honest last chance to emit
    // final=true.
    // -- 4. Turn loop --------------------------------------------------
    //    Each pass: guard/stop checks, prompt build, stream, parse,
    //    dispatch, completion decision. Finalization is a single extra
    //    pass with tools disabled.
    // ------------------------------------------------------------------
    std::chrono::steady_clock::time_point stepsSavedAt{};
    bool turnCompleted = false;  // loop left through the st.taskComplete exit
    for (ctx.iteration = 1;; ctx.iteration++) {
        emit.lastOrigin.clear();  // a failure that the loop recovered from is not the outcome
        emit.lastText.clear();
        // Dedup cache is generation-scoped: never carry stale read results
        // across iterations/turns.
        executedActions_.clear();
        liveIteration_.store(ctx.iteration, std::memory_order_relaxed);
        lastLiveIteration_.store(ctx.iteration, std::memory_order_relaxed);
        if (!g_running) {
            const auto sk = currentRunStopKind();
            if (sk == RunStopKind::ExternalSignal) {
                fullResponse = "[timed out]";
                emit.harness("TIMEOUT",
                            "External signal (SIGTERM / wall timeout / kill) stopped "
                            "the process. This is NOT an operator Ctrl-C cancel. "
                            "Pending tools/children were interrupted.",
                            "limit");
                emit.finish("timeout", "[timed out · external signal]");
            } else {
                fullResponse = "[cancelled]";
                emit.harness("CANCEL",
                            "Operator stopped the turn (Ctrl-C/X). Pending "
                            "tools/children should halt; do not continue the "
                            "cancelled plan.",
                            "limit");
                emit.finish("cancel", "[cancelled by operator]");
            }
            break;
        }

        // A manifest edited since the last step goes live here, where no step
        // is under way. The model is told, whoever did the editing.
        if (const auto seq = manifestNews().seq; pollManifest(/*settle=*/true) != ManifestPoll::Same) {
            const auto news = manifestNews();
            if (news.seq != seq && news.state == ManifestPoll::Applied)
                emit.harness("MANIFEST", "a manifest of yours changed on disk and is live from this step on: " + news.line());
            else if (news.seq != seq)
                emit.harness("MANIFEST", "a manifest of yours changed on disk and does not load, so you still run the "
                                         "last good version. " + news.line());
        }

        // Money cap: refuse further generations once spend reached the cap.
        if (config_.maxCostUsd > 0.0 && sessionCostUsd_ >= config_.maxCostUsd) {
            budgetExceeded_ = true;
            char capBuf[160];
            std::snprintf(capBuf, sizeof(capBuf),
                          "spent %s >= cap %s — money cap reached; turn stopped.",
                          formatUsd(sessionCostUsd_).c_str(),
                          formatUsd(config_.maxCostUsd).c_str());
            emit.harness("BUDGET_CAP", capBuf, "limit");
            fullResponse = std::string("[BUDGET CAP] ") + capBuf;
            responseOutput_ = fullResponse;
            emit.finish("budget_cap", fullResponse);
            break;
        }

        if (autonomous && ctx.iteration > cycleEnd) {
            // max_iterations is a per-cycle checkpoint in autonomous mode, not
            // a terminal stop: inject a continuation/replan and keep tools on.
            while (ctx.iteration > cycleEnd) cycleEnd += workCap;
            state.incompleteNoted = false;
            emit.harness("AUTO_CONTINUE",
                         "iteration checkpoint (" + std::to_string(workCap) +
                             ") reached — continuing autonomous mission with tools enabled",
                         "runtime");
            injectAutonomousContinue("iteration_checkpoint",
                                     "max_iterations checkpoint reached — mission continues",
                                     ctx.iteration);
        } else if (!autonomous && !state.finalizationTurn && ctx.iteration > workCap) {
            // Exhausted work budget without a final response → dedicated
            // finalization turn (does not consume another "work" slot).
            state.finalizationTurn = true;
            ctx.iteration = workCap + 1;
            state.limitReason = "max_iterations=" + std::to_string(workCap);
            emit.harness(state.limitReason,
                          "iteration budget exhausted without "
                          "<response final=\"true\">. Entering FINALIZATION "
                          "turn — tools disabled; emit the best honest final "
                          "answer now.",
                          "limit");
        }

        if (state.finalizationTurn && state.finalizationDone)
            break;

        const bool finAtIterStart = state.finalizationTurn;
        ChatMessages msgs = buildChatPrompt(ctx);
        // Full request dump for /prompts, -V and dev_mode iterations.md:
        // one tagged block per message, in the order the provider sees them.
        {
            std::ostringstream pd;
            for (size_t i = 0; i < msgs.size(); i++) {
                const char *role = ChatMessage::roleName(msgs[i].role);
                pd << "<message index=\"" << i << "\" role=\"" << role << "\"";
                if (i + 1 == msgs.size())
                    pd << " current=\"true\" iteration=\"" << ctx.iteration << "\"";
                pd << ">\n" << msgs[i].content;
                if (!msgs[i].content.empty() && msgs[i].content.back() != '\n')
                    pd << '\n';
                pd << "</message>\n";
            }
            lastPrompt_ = pd.str();
            iterationPrompts_.push_back(pd.str());
            dumpIterationText(config_.name, ctx.iteration, "txt", lastPrompt_);
        }

        // Soft warning on last WORK turn (tools still allowed).
        if (!state.finalizationTurn && ctx.iteration == (autonomous ? cycleEnd : workCap)) {
            if (autonomous) {
                msgs.push_back(ChatMessage::user(
                    "<harness note=\"autonomous_checkpoint\" iteration=\"" +
                    std::to_string(ctx.iteration) + "\" cap=\"" +
                    std::to_string(workCap) + "\">\n"
                    "Iteration checkpoint reached. Autonomous mode continues with tools "
                    "enabled; re-evaluate progress and keep executing the mission. "
                    "Do not stop until the mission is complete or <response final=\"true\"> "
                    "is genuinely ready.\n</harness>"));
            } else {
                msgs.push_back(ChatMessage::user(
                    "<harness note=\"limit_warning\" limit=\"max_iterations=" +
                    std::to_string(workCap) + "\">\n"
                    "This is work iteration " + std::to_string(workCap) + "/" +
                    std::to_string(workCap) +
                    ". After this turn the runtime will force a FINALIZATION "
                    "turn with tools disabled. Prefer <response final=\"true\"> "
                    "now if you have enough evidence; otherwise finish critical "
                    "tools quickly.\n</harness>"));
            }
        }
        // Hard finalization prompt — no tools, must close.
        if (state.finalizationTurn) {
            // Injected as a runtime <harness> tag so the model sees the limit
            // as harness-side state (harness.md), not a generic user message.
            std::ostringstream fin;
            fin << "<harness limit=\"" << state.limitReason
                << "\" status=\"finalization\">\n"
                << state.limitReason
                << " exhausted. Tools are DISABLED this turn.\n"
                << "Emit exactly:\n"
                << "<response final=\"true\">\n"
                << "…concise answer from evidence already gathered…\n"
                << "</response>\n";
            if (!state.lastSalvage.empty()) {
                fin << "\nIf useful, you may reuse this salvaged draft:\n"
                    << "----- BEGIN SALVAGE -----\n";
                const size_t kMax = runloop::Limits::kMaxSalvageBytes;
                if (state.lastSalvage.size() > kMax)
                    fin << state.lastSalvage.substr(0, kMax) << "\n…[truncated]";
                else
                    fin << state.lastSalvage;
                fin << "\n----- END SALVAGE -----\n";
            }
            fin << "\n</harness>";
            msgs.push_back(ChatMessage::user(fin.str()));
        }

        // Terminal logs only when operator asked (-V) AND TUI has not silenced us.
        // Full prompt always lands in .leviathan/dev/*/iterations.md under dev_mode.
        if (!silenceTerminal_ && (ctx.debug || ctx.verbose)) {
            std::cerr << "[LEVIATHAN:DEBUG] iter " << ctx.iteration << " — "
                      << msgs.size() << " msgs";
        }

        if (!silenceTerminal_ && ctx.verbose) {
            std::cerr << "\n─── PROMPT iter " << ctx.iteration << " ───\n";
            for (size_t i = 0; i < msgs.size(); i++) {
                const char *role = ChatMessage::roleName(msgs[i].role);
                std::string content = msgs[i].content;
                std::cerr << "[" << role << "] " << content << "\n";
            }
            std::cerr << "─── END PROMPT ───\n";
        }

        dispatch::ActionDispatcher d;
        // Wire agent delegation to sub-agent prompt
        d.agentDelegate =
            [this, &ctx](const protocol::ParsedAction &action,
                         const std::string &instruction) -> Json::Value {
                return handleAgentDelegate(ctx, action, instruction);
            };


        // Wire workflow execution — creates a WorkflowRuntime with tool + agent
        // callbacks
        d.workflowDelegate =
            [this, &ctx](const std::string &workflowName,
                         const Json::Value &params) -> workflows::WorkflowResult {
                return handleWorkflowDelegate(ctx, workflowName, params);
            };


        std::string iterationRawOutput;
        std::string iterationRuntimeOutput;

        // 4a. Action executor. Every parsed action routes through here;
        //     finalization turns are flagged into the dispatcher.

        parser.setExecutor(
            [this, &d, &ctx, &iterationRuntimeOutput, &state](
                const protocol::ParsedAction &action) -> Json::Value {
                return handleActionExecute(ctx, d, iterationRuntimeOutput,
                                           state.finalizationTurn, action);
            });


        // Tracking state for this iteration's protocol stream.
        // Reset per-iteration response/thought accumulators so a stale
        // non-final <response> from an earlier iteration can never win the
        // final answer over newer content (or a thought-only final). Only the
        // current iteration's response output is considered for the result.
        responseOutput_.clear();
        thoughtOutput_.clear();
        ProtocolStreamState st;
        st.runEpochStart = runEpochStart;
        // Action final="true" requests: (id -> execution mode).
        std::map<std::string, protocol::ExecutionMode> genFinalRequested;
        bool actionFinalized = false;

        parser.onEvent([this, &ctx, &st, &genFinalRequested](const protocol::TokenEvent &ev) {
            if (ev.action && ev.action->final) {
                genFinalRequested[ev.action->id] = ev.action->mode;
            }
            handleProtocolEvent(ctx, st, ev);
        });


        // Call LLM with exponential-backoff retry on transient empty/filtered
        // responses. Network exceptions are surfaced immediately (existing
        // behavior); only successful-but-empty streams are retried.
        //
        // RETRY ISOLATION (vet-fix): every retry rebuilds the visible stream
        // from scratch. Two independent observers must agree the iteration is
        // fresh: the protocol/parser state on this side AND the UI's previous
        // event baseline on the other. Without an out-of-band signal, the UI
        // would replay the failed attempt's partial protocol rows on top of
        // the retry attempt's real ones, causing visual flicker and stale
        // "running" badges. We emit a ProtocolEventKind::RETRY marker so the
        // bridge can reset its previousEvent baseline coherently.
        StreamAttempt sa;
        sa.st = &st;
        sa.parser = &parser;
        sa.msgs = &msgs;
        sa.emit = &emit;
        sa.iterationRawOutput = &iterationRawOutput;
        sa.iterationRuntimeOutput = &iterationRuntimeOutput;
        sa.rawOutput = &rawOutput;
        sa.fullResponse = &fullResponse;
        sa.runEpochStart = runEpochStart;
        streamUntilSettled(ctx, sa);
        dumpIterationText(config_.name, ctx.iteration, "response.txt", iterationRawOutput);
        ILlmProvider::StreamStats streamStats = sa.stats;
        recordUsage(streamStats);
        // A money cap on a model without a cited price can never trip: say so
        // once instead of reading a silent $0.
        if (config_.maxCostUsd > 0.0 &&
            (streamStats.promptTokens > 0 || streamStats.completionTokens > 0) &&
            pricingKindFor(config_.provider, config_.model) == PriceKind::Unknown &&
            markUnpricedWarned(config_.provider, config_.model)) {
            emit.harness("COST_UNPRICED",
                         "No price known for " + config_.provider + "/" + config_.model +
                             ": spend shows $0 and the money cap cannot trip. "
                             "Tokens are still counted.",
                         "limit");
        }
        // Per-call usage incl. provider-reported cache reads: the only way to
        // see whether the request prefix is actually stable across iterations.
        if (!silenceTerminal_ && (ctx.debug || ctx.verbose)) {
            std::cerr << "[LEVIATHAN:DEBUG] usage iter " << ctx.iteration
                      << " prompt=" << streamStats.promptTokens
                      << " cached=" << streamStats.cachedTokens
                      << " completion=" << streamStats.completionTokens << "\n";
        }
        if (config_.maxCostUsd > 0.0 && sessionCostUsd_ >= config_.maxCostUsd) {
            budgetExceeded_ = true;
            char capBuf[160];
            std::snprintf(capBuf, sizeof(capBuf),
                          "spent %s >= cap %s — money cap reached; turn stopped.",
                          formatUsd(sessionCostUsd_).c_str(),
                          formatUsd(config_.maxCostUsd).c_str());
            emit.harness("BUDGET_CAP", capBuf, "limit");
            fullResponse = std::string("[BUDGET CAP] ") + capBuf;
            responseOutput_ = fullResponse;
            emit.finish("budget_cap", fullResponse);
            break;
        }
        // Cancelled mid-stream / provider hard-fail: leave the outer iteration
        // loop cleanly. Without this we fall into empty-response / salvage
        // recovery and paint a fake "empty response" error after Ctrl-X.
        if (!g_running || fullResponse == "[cancelled]" ||
            fullResponse == "[timed out]" || fullResponse == "[aborted]" ||
            fullResponse.rfind("[timed out", 0) == 0 ||
            fullResponse.rfind("[cancelled", 0) == 0 ||
            fullResponse.rfind("[aborted", 0) == 0) {
            if (fullResponse.empty() || fullResponse == "[cancelled]") {
                if (currentRunStopKind() == RunStopKind::ExternalSignal)
                    fullResponse = "[timed out]";
                else if (fullResponse.empty())
                    fullResponse = "[cancelled]";
            }
            break;
        }
        if (fullResponse.rfind("Error: ", 0) == 0) {
            // finishTurn already ran in the catch path.
            break;
        }

        // Join async tool futures. Floor 120s — 30s was killing parent turns
        // while a child/agent or slow tool still ran (operator saw TIMEOUT +
        // child still burning). Ctrl-C still aborts via g_running slices.
        {
            int joinSec = config_.actionTimeoutSec;
            if (joinSec > 0 && joinSec < limits.joinFloorSec) joinSec = limits.joinFloorSec;
            if (joinSec <= 0) joinSec = limits.joinDefaultSec;
            if (!parser.waitForActions(std::chrono::seconds(joinSec))) {
                const std::string detail =
                    "Actions did not complete within " +
                    std::to_string(joinSec) +
                    "s. Pending async work was abandoned for this turn. "
                    "Prefer mode=sync agents (joined) or tool wait{ids}. "
                    "Do not sleep-poll children.";
                emit.harness("TIMEOUT", detail, "limit");
                const std::string to = "[TIMEOUT] " + detail;
                emit.finish("action_timeout", to);
                fullResponse = to;
                break;
            }
        }
        parser.flush();

        // Collect context feeds
        auto feeds = parser.contextFeeds();
        for (auto &feed : feeds)
            contextFeeds_.push_back(feed);

        // Determine completion
        auto results = parser.allResults();

        // Action final="true": a terminal action must be sync, succeed, and
        // produce non-empty output. Only then does its output become the final
        // response; failures/empty/multiple/async final actions are rejected
        // loudly and the turn continues so the model can recover/close.
        if (!genFinalRequested.empty()) {
            std::string reject;
            std::string finalizedId;
            std::string output;
            if (genFinalRequested.size() > 1) {
                reject = "multiple actions requested final=true (" +
                         std::to_string(genFinalRequested.size()) +
                         "); emit at most one terminal action";
            } else {
                const auto& kv = *genFinalRequested.begin();
                finalizedId = kv.first;
                auto rit = results.find(finalizedId);
                if (kv.second != protocol::ExecutionMode::SYNC) {
                    reject = "final=true requires mode=\"sync\" (action #" + finalizedId +
                             " was async/fire_and_forget)";
                    finalizedId.clear();
                } else if (rit == results.end()) {
                    reject = "final=true action #" + finalizedId + " produced no result";
                    finalizedId.clear();
                } else if (!finalActionResultOk(rit->second)) {
                    reject = "final=true action #" + finalizedId +
                             " failed; turn not finalized (fix or emit a final response)";
                    finalizedId.clear();
                } else {
                    output = finalActionOutput(rit->second);
                    if (output.empty()) {
                        reject = "final=true action #" + finalizedId +
                                 " produced empty output; terminal actions must output text/result";
                        finalizedId.clear();
                    }
                }
            }
            if (!reject.empty()) {
                emit.harness("FINAL_ACTION_REJECTED", reject, "runtime");
                history_.push_back(
                    "System: <harness kind=\"final_action_rejected\">\n" + reject +
                    "\nThe turn is still live. Emit a normal follow-up action or "
                    "<response final=\"true\"> with the answer.\n</harness>");
            } else {
                // Replace any premature model response with the action's output.
                responseOutput_ = output;
                st.taskComplete = true;
                actionFinalized = true;
                bool replaced = false;
                protocol_.mutate([&](std::vector<ProtocolEvent>& evs) {
                    for (size_t i = evs.size(); i > runEpochStart;) {
                        --i;
                        if (evs[i].kind == ProtocolEventKind::RESPONSE) {
                            evs[i].text = output;
                            replaced = true;
                            break;
                        }
                    }
                    if (!replaced)
                        evs.push_back({ProtocolEventKind::RESPONSE, output, {}, {}});
                });
                const std::string needle = "Agent: " + output;
                if (history_.empty() || history_.back() != needle)
                    history_.push_back(needle);
                emit.heartbeat(true);
                emit.harness("ACTION_FINALIZED",
                             "terminal action #" + finalizedId +
                                 " → final response (" + std::to_string(output.size()) + "B)",
                             "runtime");
            }
        }

        if (!results.empty() || st.taskComplete) autoContinueStreak = 0;
        if (!silenceTerminal_ && (ctx.debug || ctx.verbose)) {
            std::cerr << " | actions=" << results.size()
                      << " complete=" << st.taskComplete
                      << " resp=" << responseOutput_.size() << "b"
                      << " text=" << st.llmOutput.size() << "b";
            if (ctx.verbose && !st.llmOutput.empty()) {
                std::cerr << " \"" << st.llmOutput << "\"";
            }
            std::cerr << "\n";
        }

        // Track the last substantive thought — used by the bounded
        // thought-to-final recovery at turn end (a reasoning model may put
        // its real answer in <thought> and forget final="true").
        if (!thoughtOutput_.empty() &&
            trimCopy(thoughtOutput_).size() > 80) {
            state.lastThoughtContent = trimCopy(thoughtOutput_);
        } else {
            // Protocol <thought> tag in the raw output — extract its body.
            std::string raw = iterationRawOutput;
            size_t open = raw.rfind("<thought>");
            if (open != std::string::npos) {
                size_t close = raw.find("</thought>", open);
                if (close != std::string::npos) {
                    std::string body =
                        trimCopy(raw.substr(open + 9, close - open - 9));
                    if (body.size() > 80) state.lastThoughtContent = body;
                }
            }
        }
        if (results.empty() && !st.taskComplete) {
            // No parsed actions and no final response. This is NOT completion.
            // Either the upstream returned no content, or the model emitted
            // bare/non-protocol text (or a non-final <response>). Recover
            // per runtime.mode / completion_policy — never silently finish.
            if (!streamStats.anyContent && autonomous) {
                emit.status("[AUTO-RETRY] empty response — continuing autonomous mission");
                injectAutonomousContinue("empty_response",
                                         "empty upstream response", ctx.iteration, true);
                if (!g_running) break;
                continue;
            }
            if (!streamStats.anyContent) {
                std::string detail;
                if (!streamStats.finishReason.empty())
                    detail +=
                        " (finish_reason=" + streamStats.finishReason + ")";
                if (!streamStats.lastError.empty())
                    detail += " — " + streamStats.lastError.substr(0, 200);
                if (streamStats.httpStatus > 0)
                    detail += " [http " +
                              std::to_string(streamStats.httpStatus) + "]";
                detail += " after " + std::to_string(sa.attempt + 1) + "/" +
                          std::to_string(sa.maxAttempts) + " attempt(s)";
                std::string visibleError =
                    "⚠ Model returned an empty response" + detail +
                    ". The agent loop is aborting this turn rather than "
                    "silently finishing. "
                    "Retry with a different model if this persists.";
                emit.status("[EMPTY RESPONSE]" + detail);
                emit.finish("empty_response", visibleError);
                responseOutput_ = visibleError;
                fullResponse = visibleError;
                st.taskComplete = true; // runtime failure, not model final
            } else if (sa.toolPlanCut) {
                std::string names;
                for (const auto& kv : tools_) {
                    if (!names.empty()) names += ", ";
                    names += kv.first;
                }
                if (names.empty()) names = "(none imported)";
                emit.harness(
                    "TOOL_PLAN",
                    "This generation dictated tools as native thinking "
                    "(list path / grep path / fs_read path …) with no <action> "
                    "tags. Those words are not executed. imported: [" + names +
                    "]",
                    "runtime");
                // Count as the one incomplete note so a second thought-only
                // gen still stalls. Do NOT stall THIS gen — next must emit
                // <action> with imported names.
                state.incompleteNoted = true;
            } else if (autonomous) {
                // Autonomous mode never turns a thought-only/bare-text close
                // into a stop or early promoted "final". Refire mission and
                // keep looping until explicit <response final="true">.
                if (!state.incompleteNoted)
                    steerIncompleteGeneration(ctx, iterationRawOutput, workCap,
                                              state.incompleteNoted,
                                              state.lastSalvage);
                state.incompleteNoted = true;
                injectAutonomousContinue("stalled_without_final",
                                         "generation had no action and no final response",
                                         ctx.iteration, true);
            } else if (state.incompleteNoted && !state.finalizationTurn &&
                       ctx.iteration < workCap) {
                // Promote policy: a model that has already done the work but
                // closes with a thought instead of final=true is not stalled —
                // it is done and needs a closer. Accept the accumulated text as
                // the final answer instead of spending the iteration cap on it.
                // This is what makes a free-tier scout usable at all: it plans,
                // calls tools and answers correctly, then forgets to close.
                if (compPolicy == runloop::CompletionPolicy::Promote) {
                    // Salvage chain: substantive thought, then last non-final
                    // response body, then visible text from this iteration.
                    // Free-tier models leave traces across different gens.
                    std::string promoted = state.lastThoughtContent;
                    if (promoted.empty()) promoted = state.lastSalvage;
                    if (promoted.empty()) {
                        std::string vis = trimCopy(st.llmOutput);
                        if (vis.size() > 80) promoted = vis;
                    }
                    if (!promoted.empty()) {
                        emit.harness(
                            "PROMOTED",
                            "Thought-only close under promote policy; accepted "
                            "the completed turn as final.",
                            "runtime");
                        emit.finish("promoted", promoted);
                        fullResponse = promoted;
                        st.taskComplete = true;
                        break;
                    }
                }
                if (compPolicy == runloop::CompletionPolicy::Promote &&
                    !state.finalizationDone) {
                    // Promote with empty salvage: the model did the work
                    // (tool results are in history) but emitted no visible
                    // text to salvage. One bounded finalization generation
                    // with tools disabled forces an honest closing answer.
                    state.finalizationTurn = true;
                    ctx.iteration = workCap + 1;
                    state.limitReason = "thought_stall_promote";
                    emit.harness(
                        "FINALIZE_ON_STALL",
                        "Thought-only close under promote policy with no "
                        "salvageable text. Entering FINALIZATION turn \u2014 "
                        "tools disabled; write the final answer from the "
                        "tool results already in history.",
                        "limit");
                } else {
                emit.harness(
                    "THOUGHT_STALL",
                    "Second thought-only generation after BARE_TEXT/NONFINAL. "
                    "No <action> and no <response final=\"true\">. "
                    "Stopping instead of burning the iteration cap.",
                    "limit");
                emit.finish("thought_stall",
                           "[THOUGHT_STALL] two thought-only gens — stopped");
                fullResponse = "[THOUGHT_STALL]";
                st.taskComplete = true;
                break;
                }
            } else {
                steerIncompleteGeneration(ctx, iterationRawOutput, workCap,
                                          state.incompleteNoted, state.lastSalvage);
            }
        }

        // Capture exact model output plus runtime-injected results for
        // debugging. Do not add nested markdown headings here; iterations.md
        // already marks sections.
        {
            std::ostringstream os;
            // Provider reasoning first (SOH-routed thoughts) — visible here
            // so iterations.md shows what the model actually thought.
            if (!thoughtOutput_.empty()) {
                os << "<thought>" << thoughtOutput_ << "</thought>\n";
            }
            os << iterationRawOutput;
            if (!iterationRawOutput.empty() &&
                iterationRawOutput.back() != '\n')
                os << "\n";
            os << iterationRuntimeOutput;
            iterationOutputs_.push_back(os.str());
        }
        // DEV_MODE / verbose: rewrite dumps after every iteration so a crash
        // mid-turn still leaves the last LLM-facing prompt on disk.
        if (devMode_ || verbose_ || raw_ || ctx.debug)
            dumpSessionArtifacts();

        // Never force a follow-up after finalization — that turn is one-shot.
        bool forceResultFollowup =
            !state.finalizationTurn && !actionFinalized && st.taskComplete && !results.empty() &&
            iterationRawOutput.find("<action") != std::string::npos;

        // If the model emits action(s) and a final response in the same
        // generation, it cannot have seen the real runtime results yet. Keep
        // only the action transcript for the follow-up prompt; discard
        // premature response text and any model-owned result/prose.
        std::string historyOutput =
            forceResultFollowup ? st.actionTranscriptOutput : st.llmOutput;
        // Provider reasoning tokens (thinking/reasoning blocks) are routed
        // to the UI via SOH prefix but NOT to history. Wrap them as <thought>
        // so the next turn sees its own thinking inline.
        if (!thoughtOutput_.empty())
            historyOutput = "<thought>" + thoughtOutput_ + "</thought>\n" +
                            historyOutput;
        if (forceResultFollowup) {
            // The model cannot consume a sync action result in the same
            // generation that emitted the action. Force one follow-up turn with
            // the real <result> in context instead of accepting a premature
            // final. Also drop the premature response from history so the next
            // turn sees only the action it actually took plus the runtime
            // result.
            st.taskComplete = false;
            responseOutput_.clear();
        }

        if (st.taskComplete) {
            Json::Value expandedResponse =
                expandValueRefs(Json::Value(responseOutput_), actionResults_);
            fullResponse = expandedResponse.isString()
                               ? expandedResponse.asString()
                               : responseOutput_;
            // Vet-fix: final-turn used to `break` without appending the
            // Agent line. history_ then stayed User-only (plus any mid-turn
            // tool System lines), saveSession wrote records:[user], and
            // resume showed only the prompt. Always persist the final
            // answer (or the last action transcript if response is empty).
            {
                std::string finalHist =
                    !fullResponse.empty() ? fullResponse : historyOutput;
                if (!finalHist.empty()) {
                    const std::string needle = "Agent: " + finalHist;
                    if (history_.empty() || history_.back() != needle)
                        history_.push_back(needle);
                }
            }
            turnCompleted = true;
            break;
        }

        // Prepare next iteration — push agent output, then system results.
        // Bare/non-final protocol retries already pushed the raw model output
        // plus a strict system correction above; don't add an empty duplicate.
        if (!st.nonFinalProtocolRetry)
            history_.push_back(
                "Agent: " + collapseDuplicateActionTags(historyOutput));
        if (!results.empty()) {
            for (auto &[id, result] : results) {
                std::ostringstream sysMsg;
                // FULL result into history — never Preview/compact. Starving
                // the next generation of tool/subagent truth is forbidden.
                sysMsg << buildResultTag(id, result, /*compact=*/false);
                history_.push_back("System: " + sysMsg.str());
            }
        }
        parser.clearResults(); // prevent result leakage to next iteration
        tickContextCycles();   // decrement peek cycles; auto-evict at 0
        compactMidTurnIfNeeded(ctx);

        // A crash or a kill keeps the steps so far, not only the prompt. Every
        // few seconds: a save rewrites the whole file.
        if (!ctx.ephemeral && !ctx.sessionId.empty() &&
            std::chrono::steady_clock::now() - stepsSavedAt > std::chrono::seconds(2)) {
            saveSession(ctx.sessionId);
            stepsSavedAt = std::chrono::steady_clock::now();
        }

        // Operator steering — inject between iterations (soonest safe boundary).
        // Policy is embedded so the model keeps the plot unless told to drop it.
        {
            std::string steer = takeSteer();
            if (!steer.empty()) {
                history_.push_back("User: [STEER] " + steer);
                history_.push_back(
                    "System: [STEER POLICY] Operator guidance just arrived mid-turn.\n"
                    "- Incorporate it at the next natural step.\n"
                    "- Do NOT abandon current work unless the steer explicitly says "
                    "to stop/drop/leave it immediately (e.g. 'stop', 'drop that', "
                    "'forget the previous task', 'do this instead now').\n"
                    "- If you must switch immediately, park a one-line resume note "
                    "of what you were doing and return to it after the steer is done.\n"
                    "- Never treat the steer as a completed answer; keep using tools "
                    "and finish with <response final=\"true\"> when the whole job is done.");
                emit.status("[STEER] operator guidance injected");
                if (ctx.onToken)
                    ctx.onToken("", false);
            }
        }

        // Finalization is exactly one shot — never loop forever after cap.
        // finAtIterStart guards the mid-iteration entry (stall-promote): the
        // flag set during THIS iteration must not break before its generation runs.
        if (state.finalizationTurn && finAtIterStart) {
            state.finalizationDone = true;
            break;
        }
    }

    // Drain any leftover steer into history so it is not lost if the turn ended
    // before the next iteration (cancel / final / error).
    {
        std::string steer = takeSteer();
        if (!steer.empty()) {
            history_.push_back("User: [STEER · deferred] " + steer);
            history_.push_back(
                "System: [STEER] Guidance arrived as the previous turn ended. "
                "Address it on the next turn; resume prior unfinished work unless "
                "the steer explicitly cancels it.");
        }
    }

    if (fullResponse.empty()) {
        // Iteration budget exhausted (or cancelled path cleared response).
        // Per policy: promote salvage when allowed so small-model turns still
        // leave a usable answer + an honest recovery note in history.
        // Bounded thought-to-final: if the model put its real answer in a
        // substantive <thought> but forgot final="true", surface that content
        // as the result rather than a generic 'stopped without final' error.
        // This is turn-ended recovery, not mid-loop auto-promotion.
        if (compPolicy != runloop::CompletionPolicy::Strict && !state.lastSalvage.empty() &&
            !isThoughtEcho(state.lastSalvage, state.lastThoughtContent)) {
            emit.status(
                "[AUTO-PROMOTED @ CAP] No <response final=\"true\"> "
                "before iteration cap. Promoted salvaged content under "
                "runtime.mode=" +
                config_.runtimeMode + " / policy=" +
                (config_.completionPolicy.empty() ? std::string("(derived)")
                                                  : config_.completionPolicy) +
                ".");
            fullResponse = state.lastSalvage;
            responseOutput_ = state.lastSalvage;
            emit.finish("auto_promote_cap", state.lastSalvage);
        } else {
            fullResponse =
                "⚠ Agent stopped without emitting <response final=\"true\">. "
                "The runtime refused to treat non-final/bare output as "
                "completion" +
                (state.lastSalvage.empty() ? std::string(".")
                                     : " (salvage was available but "
                                       "completion_policy=strict).");
            emit.status("[STOP] no final response before cap/timeout");
            emit.finish("stop_no_final", fullResponse);
        }
    }

    // Outcome for headless exit codes: an answer exists only if the turn left
    // through a completed final/promoted exit and no failure finish() ran after.
    {
        static const char* const kFailures[] = {"timeout",        "cancel",        "budget_cap",
                                                "action_timeout", "empty_response", "provider_error",
                                                "thought_stall",  "stop_no_final", "auto_promote_cap"};
        bool failed = !turnCompleted && emit.lastOrigin != "promoted";
        for (const char* f : kFailures)
            if (emit.lastOrigin == f) failed = true;
        if (!failed) {
            lastTurnFailure_.clear();
        } else {
            std::string detail = emit.lastText;
            const size_t nl = detail.find('\n');
            if (nl != std::string::npos) detail.resize(nl);
            if (detail.size() > 300) detail.resize(300);
            lastTurnFailure_ = (emit.lastOrigin.empty() ? std::string("no_final") : emit.lastOrigin) +
                               ": " + (detail.empty() ? fullResponse.substr(0, 300) : detail);
        }
    }

    // Vet-fix: skip auto-saves when the run produced no captured content
    // AND no live state worth persisting. Empty-then-create + empty-then-
    // checkpoint was creating pairs of zero-row files the Sessions page had
    // to filter out by hand.
    if (!ctx.ephemeral && !ctx.sessionId.empty()) {
        const bool hasContent =
            std::any_of(history_.begin(), history_.end(),
                        [](const std::string &h) { return !h.empty(); });
        if (hasContent || !contextFeeds_.empty()) {
            saveSession(ctx.sessionId);
            saveStateCheckpoint(ctx.sessionId);
        } else if (sessionMgr_.exists(ctx.sessionId)) {
            // Session previously persisted — refresh its checkpoint so
            // operator-controlled resume still works even after our newer
            // content-gating engagement above.
            saveStateCheckpoint(ctx.sessionId);
        }
    }

    liveIteration_.store(0, std::memory_order_relaxed);
    // After cancel/timeout the next prompt() may be minutes away — shrink now.
    applyCtxEconomyInPlace(ctx.iteration, /*force=*/false, ctx.sessionId);
    if (ctx.raw && !rawOutput.empty()) {
        return rawOutput;
    }
    return sanitize(fullResponse);
}




}  // namespace leviathan
