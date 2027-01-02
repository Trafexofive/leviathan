#pragma once
// Agent turn streaming: bridge an Agent::prompt() stream into UI events.
// Token coalescing / protocol diff / retry badges / TurnDone-error-cancel.
// Nothing here touches the inkcell app shell — pure bridge<->agent conduit.

#include <atomic>
#include <chrono>
#include <exception>
#include <string>
#include <vector>

#include "src/core/agent.hpp"
#include "src/core/provider.hpp"
#include "src/ui/bridge/agent_bridge.hpp"
#include "src/ui/bridge/ui_event.hpp"
#include "src/ui/model/protocol_event_diff.hpp"

namespace leviathan::ui {

// What the chat says when a turn ends without an answer; empty when the turn
// stopped for a reason the transcript already shows.
inline std::string turnFailureText(const std::string &failure) {
    const size_t colon = failure.find(": ");
    if (colon == std::string::npos) return "";
    const std::string origin = failure.substr(0, colon), detail = failure.substr(colon + 2);
    static const std::pair<const char *, const char *> kSaid[] = {
        {"provider_error", "The provider did not answer."},
        {"timeout", "The turn ran out of time."},
        {"budget_cap", "The turn reached its spending limit."},
        {"empty_response", "The model sent back nothing."},
        {"thought_stall", "The model kept thinking and never acted."},
    };
    for (const auto &[key, said] : kSaid)
        if (origin == key) return std::string(said) + "\n" + detail;
    return "";
}

inline void runAgentTurn(AgentBridge &bridge, Agent &agent,
                         const std::string &prompt,
                         const std::string &sessionId, bool ephemeral,
                         std::atomic<bool> &done) {
    try {
        if (!g_hardKill.load(std::memory_order_acquire))
            agent.runControl().clearSoft();
        bridge.publish(UiEvent::status("agent running"));
        // TUI owns the alternate screen. Any agent/provider stderr mid-frame
        // corrupts cells (prompt leakage, "eaten spaces", overlapping blocks).
        // Dev dumps still write files under .leviathan/dev/ — just never the tty.
        agent.setSilenceTerminal(true);
        {
            auto provider = agent.provider();
            if (provider)
                provider->setQuietLogs(true);
        }
        agent.setRetryHandler(
            [&bridge, &agent, sessionId](const RetrySignal &rs) {
                std::string source =
                    rs.kind == RetrySignal::Kind::Http ? "http" : "network";
                std::string detail =
                    rs.kind == RetrySignal::Kind::Http
                        ? std::string("HTTP ") + std::to_string(rs.httpStatus)
                        : rs.curlError;
                AgentBridge::RetryWait wait;
                wait.attempt = rs.attempt;
                wait.max = rs.maxAttempts;
                wait.shared = rs.shared;
                wait.reason = detail;
                wait.until = std::chrono::steady_clock::now() + std::chrono::milliseconds(rs.backoffMs);
                bridge.setRetryWait(std::move(wait));
                if (rs.shared) return;  // the footer says it; no card for a refusal it never got
                std::string title = source + " retry · " + detail;
                std::string fmt = std::string("attempt ") +
                                  std::to_string(rs.attempt) + "/" +
                                  std::to_string(rs.maxAttempts) + " · " +
                                  std::to_string(rs.backoffMs / 1000) + "s";
                // Stable id per (provider, turn) so retries collapse to one
                // badge.
                std::string id =
                    std::string("retry:") + agent.name() + ":" + sessionId;
                bridge.publish(
                    UiEvent::notification(source, "warn", title + " — " + fmt,
                                          rs.attempt, rs.maxAttempts, id));
            });
        size_t rawSeen = 0;
        std::mutex uiTokenMu;
        // The agent keeps the events of its earlier turns. They are on screen
        // already: starting from nothing replayed them under the new prompt.
        std::vector<ProtocolEvent> previousEvents;
        if (!agent.history().empty()) previousEvents = agent.protocolEvents();
        // Match engine input_poll_ms (33) — publishing faster than the UI can
        // drain is pure wake-storm + full-row reproject cost.
        constexpr auto kUiCoalesce = std::chrono::milliseconds(33);
        auto lastUiFlush =
            std::chrono::steady_clock::now() - kUiCoalesce;
        auto onToken = [&](const std::string &token, bool finalChunk) {
            std::lock_guard<std::mutex> uiTokenLock(uiTokenMu);
            const auto &cur = agent.protocolEvents();
            // O(1) dirty: size change or tail mutation only (stream grows tail).
            bool protocolDirty = cur.size() != previousEvents.size();
            bool hardEvent = protocolDirty;  // new/removed slot (action/result/retry)
            if (!protocolDirty && !cur.empty()) {
                const size_t i = cur.size() - 1;
                if (i < previousEvents.size() &&
                    !sameProtocolEvent(cur[i], previousEvents[i])) {
                    protocolDirty = true;
                    // Tail text growth (thought/response) is soft — throttle.
                    // Kind changes on the tail are hard (shouldn't happen often).
                    hardEvent = cur[i].kind != previousEvents[i].kind ||
                                cur[i].kind == ProtocolEventKind::RETRY;
                }
            }
            auto now = std::chrono::steady_clock::now();
            if (!finalChunk && !hardEvent &&
                now - lastUiFlush < kUiCoalesce)
                return;
            lastUiFlush = now;
            std::vector<UiEvent> batch;
            // Forwarded child tokens (non-empty) publish directly so the UI
            // stays alive during a synchronous sub-agent call — the child's
            // bytes don't appear in the parent's rawLlOutput, so the delta
            // read below wouldn't see them. For the parent's own stream,
            // 'token' is empty (content lands in rawLlOutput) and the delta
            // read handles it.
            if (!token.empty()) {
                batch.push_back(UiEvent::token(token));
            }
            const std::string &raw = agent.rawLlOutput();
            if (raw.size() > rawSeen) {
                batch.push_back(UiEvent::token(raw.substr(rawSeen)));
                rawSeen = raw.size();
            }
            if (protocolDirty || finalChunk)
                collectProtocolChanges(batch, cur, previousEvents);
            if (!batch.empty())
                bridge.publishMany(std::move(batch));
        };
        std::string result =
            agent.prompt(prompt, onToken, sessionId, ephemeral);
        onToken("", true);
        // Surface compaction if it fired during this turn's prompt builds.
        {
            std::string cnote = agent.takeCompactUiPending();
            if (!cnote.empty()) {
                bridge.publish(UiEvent::notification(
                    "compact", "info", cnote, 0, 0, "compact:last"));
            }
        }
        UiEvent end;
        end.kind = UiEventKind::TurnDone;
        // Normalize abort leftovers if prompt returned a curl-ish cancel
        // string.
        if (!g_running ||
            result.find("Operation was aborted") != std::string::npos ||
            result.find("ABORTED_BY_CALLBACK") != std::string::npos ||
            result.find("cancelled") != std::string::npos)
            end.text = "[cancelled]";
        else
            end.text = result;
        // A turn that died in the provider used to end as a plain "ready".
        if (const std::string why = turnFailureText(agent.lastTurnFailure());
            !why.empty() && end.text != "[cancelled]")
            bridge.publish(UiEvent::error(why));
        bridge.publish(std::move(end));
    } catch (const std::exception &e) {
        const std::string msg = e.what() ? e.what() : "";
        const bool isCancel =
            !g_running || msg == "cancelled" ||
            msg.find("cancelled") != std::string::npos ||
            msg.find("Operation was aborted") != std::string::npos ||
            msg.find("ABORTED_BY_CALLBACK") != std::string::npos;
        if (isCancel) {
            UiEvent end;
            end.kind = UiEventKind::TurnDone;
            end.text = "[cancelled]";
            bridge.publish(std::move(end));
        } else {
            bridge.publish(UiEvent::error(msg));
            UiEvent end;
            end.kind = UiEventKind::TurnDone;
            end.text = std::string("error: ") + msg;
            bridge.publish(std::move(end));
        }
    }
    done.store(true, std::memory_order_release);
}
} // namespace leviathan::ui
