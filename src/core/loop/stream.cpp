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

void Agent::streamUntilSettled(AgentContext &ctx, StreamAttempt &a) {
    ProtocolStreamState &st = *a.st;
    protocol::Parser &parser = *a.parser;
    ChatMessages &msgs = *a.msgs;
    TurnEmitter &emit = *a.emit;
    std::string &iterationRawOutput = *a.iterationRawOutput;
    std::string &iterationRuntimeOutput = *a.iterationRuntimeOutput;
    std::string &rawOutput = *a.rawOutput;
    std::string &fullResponse = *a.fullResponse;
    const size_t runEpochStart = a.runEpochStart;

        auto tierOverride = [&]() -> const RetryOverride& {
            if (engineTier_ == 1) return config_.altTier.retry;
            if (engineTier_ == 2) return config_.fallbackTier.retry;
            return config_.primaryRetry;
        };
        auto hasAltTier = [&]() {
            return !config_.altTier.provider.empty() && !config_.altTier.model.empty();
        };
        auto hasFallbackTier = [&]() {
            return !config_.fallbackTier.provider.empty() &&
                   !config_.fallbackTier.model.empty();
        };
        int maxAttempts = 1;
        int attempt = 0;
        int backoffMs = 0;
        for (;;) {
            const EffectiveRetry er = effectiveRetry(config_, tierOverride());
            maxAttempts = std::max(1, 1 + er.maxRetries);
            if (attempt == 0) backoffMs = er.initialBackoffMs;
            const size_t attemptProtocolMark = protocol_.size();
            const size_t actionsAtAttemptStart = parser.executedActionCount();
            if (attempt > 0) {
                // Reset per-attempt streaming state without wiping prior
                // protocol history or actions already executed this attempt.
                st.llmOutput.clear();
                st.actionTranscriptOutput.clear();
                iterationRawOutput.clear();
                iterationRuntimeOutput.clear();
                responseOutput_.clear();
                thoughtOutput_.clear();
                parser.resetAttempt();

                // Out-of-band retry marker — bridge consumes this and
                // resets its known-protocol baseline so the retry stream
                // starts without double-rendering attempt-N streams.
                {
                    ProtocolEvent retryMarker;
                    retryMarker.kind = ProtocolEventKind::RETRY;
                    retryMarker.text = std::string("retry ") +
                                       std::to_string(attempt) + " / " +
                                       std::to_string(maxAttempts - 1);
                    protocol_.push(std::move(retryMarker));
                }

                int delay = std::min(backoffMs, er.maxBackoffMs);
                // Vet-fix: also fire the structured retry signal so a TUI hook
                // can publish a Notification card. The bridge collapses by
                // source+id; the same callback path makes network/HTTP and
                // empty-response retries visually equivalent.
                if (retryHandler_) {
                    RetrySignal rs;
                    rs.kind = RetrySignal::Kind::Network; // empty-response =
                                                          // upstream silence
                    rs.attempt = attempt;
                    rs.maxAttempts = std::max(0, maxAttempts - 1);
                    rs.curlError = "empty-response";
                    rs.backoffMs = delay;
                    retryHandler_(rs);
                }
                if (!silenceTerminal_ && ctx.debug) {
                    std::cerr
                        << "[LEVIATHAN:RETRY] empty-response attempt=" << attempt
                        << " delay_ms=" << delay << " finish_reason=\""
                        << a.stats.finishReason << "\" any_content="
                        << (a.stats.anyContent ? "true" : "false") << "\n";
                }
                auto deadline = std::chrono::steady_clock::now() +
                                std::chrono::milliseconds(delay);
                while (g_running &&
                       std::chrono::steady_clock::now() < deadline) {
                    auto step = std::min(
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                            deadline - std::chrono::steady_clock::now()),
                        std::chrono::milliseconds(100));
                    if (step.count() > 0)
                        std::this_thread::sleep_for(step);
                }
                if (!g_running)
                    break;
                backoffMs = std::min(
                    static_cast<int>(backoffMs * er.multiplier),
                    er.maxBackoffMs);
            }

            try {
                size_t leftoverAfterSettle = 0;
                size_t preActionThink = 0;
                std::string preActionThinkBuf;
                bool batchSettled = false;
                auto cutLeftover = [&]() {
                    if (leftoverAfterSettle < 4096 || !provider_)
                        return;
                    const std::string dropped = parser.dropHollowProvisional();
                    if (!dropped.empty()) {
                        protocol_.mutate([&](std::vector<ProtocolEvent>& evs) {
                            for (auto it = evs.begin(); it != evs.end();) {
                                if (it->kind == ProtocolEventKind::ACTION &&
                                    it->action.id == dropped &&
                                    it->action.body.empty())
                                    it = evs.erase(it);
                                else
                                    ++it;
                            }
                        });
                    }
                    provider_->abortGeneration();
                };
                // Wait long only when there is nowhere else to go.
                const int patience = retryPatienceSec();
                provider_->setRetryBudgetMs(
                    1000 * (canRotateEngineTier(engineTier_, hasAltTier(), hasFallbackTier(),
                                                primaryRevisitUsed_, altStickyPhase_)
                                ? std::min(patience, kFailoverPatienceSec)
                                : patience));
                provider_->generateStream(
                    msgs, [&](const std::string &token, bool isFinal) {
                        if (st.taskComplete)
                            return;
                        if (provider_ && provider_->generationAborted())
                            return;
                        // Route thinking tokens (\x01 prefix) to thought stream
                        // — live dimmed
                        if (!token.empty() && token[0] == '\x01') {
                            std::string thoughtChunk = token.substr(1);
                            if (!thoughtChunk.empty())
                                publishCleanThought(st, thoughtChunk);
                            if (batchSettled) {
                                leftoverAfterSettle += thoughtChunk.size();
                                cutLeftover();
                            } else {
                                preActionThink += thoughtChunk.size();
                                if (preActionThinkBuf.size() < 16 * 1024)
                                    preActionThinkBuf += thoughtChunk;
                                const bool isPlan =
                                    protocol::looksLikeToolPlanDump(thoughtChunk) ||
                                    protocol::looksLikeToolPlanDump(preActionThinkBuf);
                                if (preActionThink >= 4096 && provider_ && isPlan) {
                                    a.toolPlanCut = true;
                                    provider_->abortGeneration();
                                }
                            }
                            if (ctx.onToken)
                                ctx.onToken("", false); // trigger render
                            return;
                        }
                        rawLlOutput_ += token; // cumulative model/runtime trace
                        iterationRawOutput +=
                            token; // exact model bytes this iteration
                        if (ctx.raw)
                            rawOutput += token;
                        parser.feed(token, isFinal);
                        if (parser.generationSettled()) {
                            if (!batchSettled) leftoverAfterSettle = 0;
                            batchSettled = true;
                            leftoverAfterSettle += token.size();
                            cutLeftover();
                        } else {
                            batchSettled = false;
                            leftoverAfterSettle = 0;
                        }
                        if (ctx.onToken)
                            ctx.onToken("", isFinal);
                    });
            } catch (const std::exception &e) {
                const std::string msg = e.what() ? e.what() : "";
                const auto sk = currentRunStopKind();
                const TransportClass tc = classifyTransportError(msg, sk);
                const bool hasFb = hasFallbackTier();
                const bool hasAlt = hasAltTier();
                const bool hasNextTier = canRotateEngineTier(
                    engineTier_, hasAlt, hasFb, primaryRevisitUsed_, altStickyPhase_);
                CatchDecision dec = decideTransportCatch(
                    tc, sk, static_cast<bool>(g_running), attempt, maxAttempts,
                    false, hasNextTier);
                // The provider already spent its whole retry budget (time and
                // count) on this failure. Re-trying the same route here would
                // multiply the wait; go to the next tier now, or give up with
                // the provider's message.
                if (const auto* pe = dynamic_cast<const ProviderError*>(&e)) {
                    if (pe->exhausted && dec.action == CatchAction::RetryPrimary)
                        dec.action = hasNextTier ? CatchAction::Fallback
                                                 : CatchAction::TerminalFail;
                }
                const bool actionsThisAttempt =
                    parser.executedActionCount() > actionsAtAttemptStart;
                const bool retrySuppressedForActions =
                    actionsThisAttempt &&
                    (dec.action == CatchAction::RetryPrimary ||
                     dec.action == CatchAction::Fallback);
                if (retrySuppressedForActions)
                    dec.action = CatchAction::TerminalFail;
                if (dec.clearSoft && !g_hardKill.load(std::memory_order_acquire))
                    runControl_.clearSoft();

                auto streamReason = [&]() {
                    if (msg.find("Failed writing received data") != std::string::npos)
                        return std::string("stream aborted mid-read (stall/callback) — not disk; ") +
                               msg;
                    return msg;
                };

                if (dec.action == CatchAction::HardTimeout) {
                    fullResponse = "[timed out]";
                    emit.harness("TIMEOUT",
                                "External signal (SIGTERM / wall timeout) stopped "
                                "the process — not a flaky stream to FALLBACK.",
                                "limit");
                    emit.finish("timeout", "[timed out · external signal]");
                    iterationOutputs_.push_back("[timed out]");
                    break;
                }
                if (dec.action == CatchAction::HardCancel) {
                    fullResponse = "[cancelled]";
                    emit.harness("CANCEL",
                                "Operator stopped the turn (Ctrl-C/X). Halt the plan.",
                                "limit");
                    emit.finish("cancel", "[cancelled by operator]");
                    iterationOutputs_.push_back("[cancelled]");
                    break;
                }
                if (dec.action == CatchAction::RetryPrimary) {
                    const std::string tierName =
                        engineTier_ == 1 ? "alt" : (engineTier_ == 2 ? "fallback" : "primary");
                    const std::string reason = streamReason();
                    emit.status("[RETRY] " + tierName + " " + config_.provider + "/" +
                               config_.model + " · attempt " +
                               std::to_string(attempt + 1) + "/" +
                               std::to_string(maxAttempts) + " · " + reason);
                    emit.harness("RETRY",
                                 std::string(tierName == "primary" ? "Primary" : tierName) +
                                 " stream failed (transient). Retrying same provider "
                                 "before failover. reason: " + reason);
                    protocol_.truncateTo(attemptProtocolMark);
                    parser.resetAttempt();
                    ++attempt;
                    continue;
                }
                if (dec.action == CatchAction::Fallback) {
                    const int fromIdx = engineTier_;
                    const std::string fromTier =
                        fromIdx == 1 ? "alt" : (fromIdx == 2 ? "fallback" : "primary");
                    const std::string from = config_.provider + "/" + config_.model;
                    bool altBroken = false, fbBroken = false, primaryBroken = false;
                    int chosenIdx = -1;
                    std::string chosenProvider, chosenModel, chosenLabel;
                    const EngineTierConfig* chosenTier = nullptr;
                    bool chosenSticky = false;
                    // Skip unconstructable tiers instead of wedging on one bad
                    // config entry: mark it broken locally and ask the ring for
                    // the next transition (EVAL-FAILOVER-001).
                    for (int guard = 0; guard < 5; ++guard) {
                        const bool altOk = hasAlt && !altBroken;
                        const bool fbOk = hasFb && !fbBroken;
                        const int cand = chooseNextEngineTier(
                            engineTier_, altOk, fbOk, primaryRevisitUsed_, altStickyPhase_);
                        if (cand < 0) break;
                        std::string pName, mName, label;
                        const EngineTierConfig* tier = nullptr;
                        if (cand == 0) {
                            if (primaryBroken) continue;
                            // config_.provider/model were hot-swapped to the
                            // current tier; primary revisit must target the
                            // original saved primary identity.
                            pName = (fallbackSwappedThisTurn_ &&
                                     !fallbackSavedProviderName_.empty())
                                        ? fallbackSavedProviderName_
                                        : config_.provider;
                            mName = (fallbackSwappedThisTurn_ &&
                                     !fallbackSavedModel_.empty())
                                        ? fallbackSavedModel_
                                        : config_.model;
                            label = "PRIMARY";
                        } else if (cand == 1) {
                            if (altBroken) continue;
                            tier = &config_.altTier;
                            pName = tier->provider;
                            mName = tier->model;
                            label = "ALT";
                        } else {
                            if (fbBroken) continue;
                            tier = &config_.fallbackTier;
                            pName = tier->provider;
                            mName = tier->model;
                            label = "FALLBACK";
                        }
                        if (pName.empty() || mName.empty()) {
                            if (cand == 0) primaryBroken = true;
                            else if (cand == 1) altBroken = true;
                            else fbBroken = true;
                            continue;
                        }
                        auto fb = makeFailoverProvider(pName, mName);
                        if (!fb) {
                            emit.harness("FAILOVER_ERROR",
                                         "could not construct failover provider " + pName +
                                             "/" + mName + " — skipping tier",
                                         "runtime");
                            if (cand == 0) primaryBroken = true;
                            else if (cand == 1) altBroken = true;
                            else fbBroken = true;
                            continue;
                        }
                        const double tierDefaultTemp = fb->getTemperature();
                        const int tierDefaultMax = fb->getMaxTokens();
                        const std::string to = pName + "/" + mName;
                        if (!fallbackSwappedThisTurn_) {
                            fallbackSavedProvider_ = provider_;
                            fallbackSavedProviderName_ = config_.provider;
                            fallbackSavedModel_ = config_.model;
                            fallbackSwappedThisTurn_ = true;
                        }
                        protocol_.truncateTo(attemptProtocolMark);
                        parser.resetAttempt();
                        engineTier_ = cand;
                        if (cand == 1) altTriedThisTurn_ = true;
                        else if (cand == 2) fallbackTriedThisTurn_ = true;
                        fb->setQuietLogs(silenceTerminal_);
                        setProvider(fb, pName, mName);
                        // Tier-owned sampling/retry: never leak primary
                        // temperature/max_tokens into alt/fallback that omit
                        // overrides (EVAL-FAILOVER-002).
                        if (cand == 0) {
                            applyProviderRetryPolicy(config_.primaryRetry);
                            provider_->setTemperature(config_.temperature);
                            if (config_.maxTokens > 0)
                                provider_->setMaxTokens(config_.maxTokens);
                        } else {
                            applyProviderRetryPolicy(tier->retry);
                            provider_->setTemperature(tier->hasTemperature
                                                          ? tier->temperature
                                                          : tierDefaultTemp);
                            provider_->setMaxTokens(tier->hasMaxTokens
                                                        ? tier->maxTokens
                                                        : tierDefaultMax);
                        }
                        chosenIdx = cand;
                        chosenProvider = pName;
                        chosenModel = mName;
                        chosenLabel = label;
                        chosenTier = tier;
                        chosenSticky = (cand == 1 && altStickyPhase_);
                        break;
                    }
                    if (chosenIdx >= 0) {
                        const std::string to = chosenProvider + "/" + chosenModel;
                        const std::string phase = chosenSticky ? " (sticky alt)" : "";
                        const std::string reason = streamReason();
                        emit.status("[" + chosenLabel + "] " + from + " → " + to + phase +
                                    " · after " + std::to_string(maxAttempts) +
                                    " " + fromTier + " attempt(s) · reason: " + reason);
                        emit.harness(chosenLabel,
                                     fromTier + " " + from + " exhausted retries. "
                                     "rotated to " + to + phase +
                                     " within the failover ring (primary → alt → primary "
                                     "revisit → sticky alt → fallback). reason: " + reason);
                        attempt = 0;
                        continue;
                    }
                    dec.action = CatchAction::TerminalFail;
                }

                // Autonomous mode: provider/stream failure (including stall
                // after actions executed) must not end the mission. Do NOT push
                // a fake final response; inject continuation and let run_loop
                // process any results and continue the next generation.
                if (config_.runtimeMode == "autonomous" && runIsActive() &&
                    dec.action == CatchAction::TerminalFail) {
                    if (engineTier_ != 0 || fallbackSwappedThisTurn_) {
                        // Dead-end / fallback exhausted too: restart the ring
                        // on the next continuation instead of wedging on a
                        // dead tier (EVAL-FAILOVER-005).
                        engineTier_ = 0;
                        primaryRevisitUsed_ = false;
                        altStickyPhase_ = false;
                        altTriedThisTurn_ = false;
                        fallbackTriedThisTurn_ = false;
                        if (fallbackSavedProvider_) {
                            setProvider(fallbackSavedProvider_,
                                        fallbackSavedProviderName_,
                                        fallbackSavedModel_);
                            fallbackSavedProvider_.reset();
                        }
                        fallbackSwappedThisTurn_ = false;
                        applyProviderRetryPolicy(config_.primaryRetry);
                        emit.harness("FAILOVER_RING_RESET",
                                     "no next tier available; ring reset to primary for "
                                     "the next autonomous continuation",
                                     "runtime");
                    }
                    std::string shortMsg = msg.substr(0, 220);
                    emit.status("[AUTO-RETRY] provider error — continuing mission · " +
                                shortMsg);
                    emit.harness("AUTO_CONTINUE",
                                 std::string("provider failure (") +
                                     (retrySuppressedForActions ? "after action executed"
                                                                : "transport") +
                                     ") — mission continues: " + shortMsg,
                                 "runtime");
                    history_.push_back(
                        "System: <harness kind=\"autonomous_retry\" "
                        "code=\"provider_error\" iteration=\"" +
                        std::to_string(ctx.iteration) + "\">\n" +
                        "Previous generation failed: " + shortMsg +
                        ". Progress/actions already executed are preserved. Do not "
                        "treat partial output as final. Retry/continue the mission with "
                        "a valid <action> or <response final=\"true\">.\n</harness>");
                    int waitMs = std::min(2000 * (1 + std::min(attempt, 4)), 10000);
                    auto deadline = std::chrono::steady_clock::now() +
                                    std::chrono::milliseconds(waitMs);
                    while (runIsActive() &&
                           std::chrono::steady_clock::now() < deadline) {
                        auto step = std::min(
                            std::chrono::duration_cast<std::chrono::milliseconds>(
                                deadline - std::chrono::steady_clock::now()),
                            std::chrono::milliseconds(100));
                        if (step.count() > 0) std::this_thread::sleep_for(step);
                    }
                    fullResponse.clear();
                    responseOutput_.clear();
                    break;
                }
                std::ostringstream notice;
                const bool transient = transportIsRetryable(tc);
                if (dec.isTimeout) {
                    notice << "⚠ Upstream stream TIMED OUT after retries.\n"
                           << "Detail: " << msg << "\n"
                           << "This is a transport failure — not a completed answer.";
                } else if (transient) {
                    notice << "⚠ Upstream network/HTTP failure after "
                           << maxAttempts << " " <<
                           (engineTier_ == 1 ? "alt" : (engineTier_ == 2 ? "fallback" : "primary")) <<
                           " attempt(s)"
                           << (engineTier_ > 0 ? " (+ failover)" : "")
                           << ".\nDetail: " << msg << "\n"
                           << "Turn aborted without a final response.";
                } else {
                    notice << "⚠ Provider error: " << msg << "\n"
                           << "Turn aborted without a final response.";
                }
                if (retrySuppressedForActions)
                    notice << "\nRetry suppressed: an action already executed this "
                              "attempt (prevents duplicate side effects).";
                const std::string err = notice.str();
                rawLlOutput_ += err;
                iterationRawOutput += err;
                iterationOutputs_.push_back(err);
                emit.status(std::string(dec.isTimeout ? "[TIMEOUT] " : "[ERROR] ") +
                            msg);
                emit.harness(dec.isTimeout ? "TIMEOUT" : "ERROR",
                             msg + " — previous turn did not complete. Do not treat "
                             "any partial output as final.");
                emit.finish("provider_error", err);
                fullResponse = err;
                responseOutput_ = err;
                break;
            }

            a.stats = provider_ ? provider_->lastStreamStats()
                                    : ILlmProvider::StreamStats{};
            if (!shouldRetryEmptyStream(er, attempt, maxAttempts,
                                        a.stats.anyContent,
                                        a.stats.finishReason))
                break;
            if (parser.executedActionCount() > actionsAtAttemptStart)
                break;  // never replay an attempt that already ran an action
            // This attempt is discarded but was billed: count it before the
            // retry overwrites lastStreamStats().
            recordUsage(a.stats);
            protocol_.truncateTo(attemptProtocolMark);
            parser.resetAttempt();
            ++attempt;
        }
        a.attempt = attempt;
        a.maxAttempts = maxAttempts;

}


}  // namespace leviathan
