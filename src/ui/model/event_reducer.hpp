#pragma once
// =============================================================================
// EventReducer — UiEvent → TimelineStore + turn state (foundation F3).
// Pure w.r.t. Surface/projection. Optional Agent* only for drillable labels.
// Ask/Notification side-effects returned as flags for the host to handle.
// =============================================================================

#include <chrono>
#include <string>

#include "src/core/agent.hpp"  // Agent* for drillable only; prefer events.hpp later via port
#include "src/protocol/events.hpp"
#include "src/ui/bridge/ui_event.hpp"
#include "src/ui/model/timeline_codec.hpp"
#include "src/ui/model/timeline_store.hpp"
#include "src/ui/text/sanitize.hpp"

namespace leviathan::ui {

struct TurnState {
    bool running = false;
    bool done = false;
    bool failed = false;
    bool showRaw = false;
    std::string status = "idle";
    std::string raw{};
    std::string finalText{};
    int64_t turnStartMs = 0;
    int64_t lastTurnElapsedMs = 0;
    bool classicStream = false;  // streamingMode == 0: snapshot-only partial rows
};

struct ReduceEffects {
    bool needRebuild = false;
    bool needRefreshNested = false;
    bool needPersist = false;
    // Host must handle these (not pure store).
    bool hasNotification = false;
    UiEvent notification{};  // copy of Notification event
    bool hasAskDialog = false;
    UiEvent askDialog{};
    bool hasAskDialogResult = false;
};

inline bool isProgressPlaceholder(const ProtocolResult& result) {
    return result.elapsedMs == 0.0 && result.summary.find(" is running…") != std::string::npos;
}

inline int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// Apply one UiEvent. atRoot controls nested refresh vs root rebuild.
// selectedBlock adjusted when streaming sticks to bottom.
inline ReduceEffects reduceUiEvent(TimelineStore& store, TurnState& turn, const UiEvent& e,
                                   Agent* rootAgent, bool atRoot, bool runningStickSelect,
                                   int& selectedBlock) {
    ReduceEffects fx;
    switch (e.kind) {
        case UiEventKind::Status: {
            bool isRunningStatus = e.text.find("running") != std::string::npos;
            if (isRunningStatus) {
                store.clearProtocolEpoch();
                store.actionCount = 0;
                store.resultCount = 0;
                store.tokenBytes = 0;
                store.lastTokenMs = nowMs();  // fresh turn — no silence yet
                turn.raw.clear();
                turn.done = false;
                turn.failed = false;
                // Always (re)arm the live timer if missing — fixes sticky 0ms
                // when running was already true without a start stamp.
                if (!turn.running || turn.turnStartMs <= 0) turn.turnStartMs = nowMs();
                // Keep Populated when YOU/prior rows already exist — Loading
                // made cancel-before-token looks like an empty chat.
                store.timelineState = store.rootRows.empty() ? PageState::Loading
                                                            : PageState::Populated;
            }
            turn.status = e.text;
            if (isRunningStatus) turn.running = true;
            // Status events (RETRY/AUTO_CONTINUE/etc.) are progress, not terminal:
            // never demote a live turn to idle here — only TurnDone/Error ends it.
            if (turn.running) {
                store.lastTokenMs = nowMs();
                if (turn.turnStartMs <= 0) turn.turnStartMs = nowMs();
            }
            break;
        }
        case UiEventKind::Log:
            store.appendRoot({TimelineKind::Log, "log", e.text, true});
            if (atRoot) fx.needRebuild = true;
            break;
        case UiEventKind::Error: {
            // Operator cancel surfaces as cancelled, not a hard error row.
            const bool isCancel =
                e.text == "cancelled" || e.text == "[cancelled]" ||
                e.text.find("cancelled") != std::string::npos ||
                e.text.find("ABORTED_BY_CALLBACK") != std::string::npos ||
                e.text.find("Operation was aborted") != std::string::npos;
            turn.running = false;
            if (turn.turnStartMs > 0) {
                turn.lastTurnElapsedMs = nowMs() - turn.turnStartMs;
                turn.turnStartMs = 0;
            }
            store.pendingActionIds.clear();
            store.pendingOps = 0;
            store.actionCount = 0;
            if (store.tokenBytes > 0) store.lastStreamBytes = store.tokenBytes;
            store.tokenBytes = 0;
            if (isCancel) {
                turn.failed = false;
                turn.status = "cancelled";
                store.tokenBytes = 0;
                store.timelineState = PageState::Populated;
                // No Error row — cancel is an operator action, not a fault.
            } else {
                turn.failed = true;
                turn.status = "error";
                store.timelineState = PageState::Error;
                store.appendRoot({TimelineKind::Error, "error", e.text, false});
            }
            if (atRoot) fx.needRebuild = true;
            break;
        }
        case UiEventKind::Notification:
            fx.hasNotification = true;
            fx.notification = e;
            break;
        case UiEventKind::Token:
            if (!turn.running) {
                turn.running = true;
                if (turn.turnStartMs <= 0) turn.turnStartMs = nowMs();
                if (turn.status.empty() || turn.status == "ready" || turn.status == "idle")
                    turn.status = "agent running";
            }
            turn.raw += e.text;
            store.tokenBytes += static_cast<int>(e.text.size());
            store.lastTokenMs = nowMs();
            if (turn.showRaw) {
                std::string sanitized = sanitizeForDisplay(e.text);
                for (auto& line : splitDisplayLines(sanitized))
                    store.appendRoot({TimelineKind::Stream, "raw", line, true});
                if (atRoot) fx.needRebuild = true;
            }
            if (!atRoot) fx.needRefreshNested = true;
            break;
        case UiEventKind::Protocol: {
            if (!turn.running) {
                turn.running = true;
                if (turn.turnStartMs <= 0) turn.turnStartMs = nowMs();
                if (turn.status.empty() || turn.status == "ready" || turn.status == "idle")
                    turn.status = "agent running";
            }
            const auto& pe = e.protocol;
            store.lastTokenMs = nowMs();  // protocol activity counts as live output
            if (pe.kind == ProtocolEventKind::RETRY) {
                store.clearProtocolEpoch();
                break;
            }
            // Classic streaming mode = snapshot/event rows: suppress live
            // partial ACTION/RESULT updates so cards appear only when closed.
            const bool classicStream = turn.classicStream;
            if (classicStream && pe.kind == ProtocolEventKind::ACTION && pe.action.partial)
                break;
            if (classicStream && pe.kind == ProtocolEventKind::RESULT && pe.result.partial)
                break;
            TimelineRow row = rowFromProtocol(pe);
            if (row.kind == TimelineKind::Log && row.title == "noise") break;

            // Partial streaming tool output: update the card live without
            // counting it as a completed result (pendingOps stays intact).
            if (pe.kind == ProtocolEventKind::RESULT && pe.result.partial) {
                store.upsertProtocol(e.protocolIndex, std::move(row));
                if (atRoot) fx.needRebuild = true;
                else fx.needRefreshNested = true;
                break;
            }

            if (pe.kind == ProtocolEventKind::ACTION) {
                if (store.pendingActionIds.insert(pe.action.id).second) {
                    ++store.actionCount;
                    store.pendingOps = static_cast<int>(store.pendingActionIds.size());
                }
                if (row.actionType == "agent" && rootAgent && rootAgent->hasSubAgent(row.actionName)) {
                    row.drillable = true;
                    if (row.title.find("↳") == std::string::npos) row.title += "  ↳ enter";
                } else if (row.actionType != "agent") {
                    row.drillable = false;
                }
                store.upsertProtocol(e.protocolIndex, std::move(row));
            } else if (pe.kind == ProtocolEventKind::RESULT) {
                if (isProgressPlaceholder(pe.result)) break;
                if (store.completedResultIds.insert(pe.result.id).second) {
                    ++store.resultCount;
                    store.pendingActionIds.erase(pe.result.id);
                    store.pendingOps = static_cast<int>(store.pendingActionIds.size());
                }
                if (rootAgent && rootAgent->hasSubAgent(row.actionName)) {
                    row.drillable = true;
                    row.actionType = "agent";
                    if (row.title.find("↳") == std::string::npos) row.title += "  ↳ enter";
                    if (Agent* sub = rootAgent->getSubAgent(row.actionName)) {
                        const std::string& finalOut = sub->responseOutput();
                        std::string summaryOnly = pe.result.summary;
                        bool placeholder = summaryOnly.empty() || summaryOnly == row.actionName ||
                                           summaryOnly == pe.result.toolName;
                        if (!finalOut.empty() && (row.body.empty() || placeholder)) {
                            if (protocol::looksLikeSymbolDump(finalOut)) {
                                row.body = "[symbol dump · " +
                                           std::to_string(finalOut.size()) +
                                           " bytes · collapsed]";
                            } else {
                                row.body = finalOut;
                            }
                            if (pe.result.elapsedMs > 0)
                                row.body +=
                                    "\n" + std::to_string(static_cast<int>(pe.result.elapsedMs)) + "ms";
                        }
                    }
                } else {
                    row.drillable = false;
                }
                store.upsertProtocol(e.protocolIndex, std::move(row));
            } else {
                store.upsertProtocol(e.protocolIndex, std::move(row));
            }
            if (atRoot) {
                // Selection pin / stick_bottom live-lock is owned by ShellModel
                // (followLiveEdgeIfLocked). Do not force selectedBlock here.
                (void)runningStickSelect;
                fx.needRebuild = true;
            } else {
                fx.needRefreshNested = true;
            }
            break;
        }
        case UiEventKind::TurnDone: {
            turn.done = true;
            turn.running = false;
            if (turn.turnStartMs > 0) {
                turn.lastTurnElapsedMs = nowMs() - turn.turnStartMs;
                turn.turnStartMs = 0;
            }
            const bool cancelled =
                e.text == "[cancelled]" || e.text == "cancelled" ||
                e.text.find("cancelled") != std::string::npos ||
                e.text.find("Operation was aborted") != std::string::npos ||
                e.text.find("ABORTED_BY_CALLBACK") != std::string::npos;
            if (cancelled) turn.failed = false;
            turn.status = cancelled ? "cancelled" : turn.failed ? "failed" : "done";
            turn.finalText = e.text;
            store.timelineState = e.text.empty() ? PageState::Empty : PageState::Populated;
            bool hasResponse = false;
            for (const auto& row : store.rootRows)
                if (row.kind == TimelineKind::Response || row.kind == TimelineKind::Final)
                    hasResponse = true;
            // Cancel with no YOU row (steer-misroute / lost submit): recover the
            // operator prompt from agent history so interrupt never erases it.
            if (cancelled && rootAgent) {
                bool hasUser = false;
                for (const auto& row : store.rootRows)
                    if (row.kind == TimelineKind::User) {
                        hasUser = true;
                        break;
                    }
                if (!hasUser) {
                    std::string prompt;
                    const auto held = rootAgent->historySnapshot();
                    const auto& hist = *held;
                    for (auto it = hist.rbegin(); it != hist.rend(); ++it) {
                        if (it->rfind("User: ", 0) == 0) {
                            prompt = it->substr(6);
                            break;
                        }
                    }
                    if (!prompt.empty()) {
                        // Sit before trailing cancel chrome (status/final/response).
                        size_t at = store.rootRows.size();
                        while (at > 0) {
                            auto k = store.rootRows[at - 1].kind;
                            if (k == TimelineKind::Status || k == TimelineKind::Final ||
                                k == TimelineKind::Response || k == TimelineKind::Thought ||
                                k == TimelineKind::Stream)
                                --at;
                            else
                                break;
                        }
                        TimelineRow u;
                        u.kind = TimelineKind::User;
                        u.title = "you";
                        u.body = std::move(prompt);
                        u.ok = true;
                        store.rootRows.insert(store.rootRows.begin() +
                                                  static_cast<std::ptrdiff_t>(at),
                                              std::move(u));
                        store.timelineState = PageState::Populated;
                        store.markProjFull();
                    }
                }
            }
            // Always close the chat with a visible terminal block — including
            // cancel — so a stop never looks like a silent hang. Prefer the
            // protocol RESPONSE when present; otherwise paint Final from TurnDone.
            // A failed turn already closed with its error row.
            if (!hasResponse && !e.text.empty() && !turn.failed) {
                std::string body = e.text;
                if (cancelled && body != "[cancelled]" &&
                    body.find("cancelled") != std::string::npos)
                    body = "[cancelled by operator]";
                store.appendRoot(
                    {TimelineKind::Final, cancelled ? "cancelled" : "final", body,
                     !turn.failed || cancelled});
            }
            store.pendingActionIds.clear();
            store.pendingOps = 0;
            store.actionCount = 0;  // actN is per-turn, not sticky across done
            if (store.tokenBytes > 0) store.lastStreamBytes = store.tokenBytes;
            store.tokenBytes = 0;
            if (rootAgent) {
                for (auto& row : store.rootRows) {
                    if ((row.kind == TimelineKind::Action && row.actionType == "agent") ||
                        row.kind == TimelineKind::Result) {
                        if (rootAgent->hasSubAgent(row.actionName)) {
                            row.drillable = true;
                            if (row.title.find("↳") == std::string::npos) row.title += "  ↳ enter";
                        }
                    }
                }
            }
            fx.needPersist = true;
            if (atRoot)
                fx.needRebuild = true;
            else
                fx.needRefreshNested = true;
            break;
        }
        case UiEventKind::AskDialog:
            fx.hasAskDialog = true;
            fx.askDialog = e;
            break;
        case UiEventKind::AskDialogResult:
            fx.hasAskDialogResult = true;
            break;
    }
    return fx;
}

}  // namespace leviathan::ui
