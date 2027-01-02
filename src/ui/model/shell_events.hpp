#pragma once
// UiEvent apply/drain product side-effects (F7). Out-of-line ShellModel methods.

#include <set>
#include <utility>
#include <chrono>
#include <string>

namespace leviathan::ui {

inline bool ShellModel::isProgressPlaceholder(const ProtocolResult& result) {
    return leviathan::ui::isProgressPlaceholder(result);
}

inline void ShellModel::upsertProtocolRow(size_t index, TimelineRow row) {
    upsertProtocol(index, std::move(row));
}

// F3: pure reduction in reduceUiEvent; this method handles product side-effects.
inline void ShellModel::apply(const UiEvent& e) {
    TurnState turn;
    turn.running = running;
    turn.done = done;
    turn.failed = failed;
    turn.showRaw = showRaw;
    turn.status = status;
    turn.raw = raw;
    turn.finalText = finalText;
    turn.turnStartMs = turnStartMs;
    turn.lastTurnElapsedMs = lastTurnElapsedMs;
    turn.classicStream = (streamingMode == 0);

    ReduceEffects fx = reduceUiEvent(*this, turn, e, rootAgent, atRoot(), running, selectedBlock);

    const bool wasRunning = running;
    running = turn.running;
    done = turn.done;
    failed = turn.failed;
    status = turn.status;
    raw = turn.raw;
    finalText = turn.finalText;
    turnStartMs = turn.turnStartMs;
    lastTurnElapsedMs = turn.lastTurnElapsedMs;

    // Turn just ended — flush any UI-side steer buffer into the next submit
    // (agent.queueSteer already handled live injection when rootAgent was set).
    if (wasRunning && !running && !pendingSteerBuffer.empty()) {
        if (pendingSubmit.empty())
            pendingSubmit = pendingSteerBuffer;
        else
            pendingSubmit = pendingSteerBuffer + "\n\n" + pendingSubmit;
        pendingSteerBuffer.clear();
    }

    // Product side-effects the pure reducer cannot own.
    if (fx.hasNotification) {
        chat::Notification n;
        n.id = fx.notification.id;
        n.source = fx.notification.source;
        n.severity = fx.notification.severity.empty() ? "info" : fx.notification.severity;
        n.title = fx.notification.text;
        n.attempt = fx.notification.attempt;
        n.maxAttempts = fx.notification.maxAttempts;
        // Transient pops auto-dismiss; retries still collapse by id while live.
        n.lifetimeMs = chat::kDefaultToastLifetimeMs;
        notificationStack.push(std::move(n));
    }
    if (fx.hasAskDialog) {
        askDialog = chat::parseDialogState(fx.askDialog.json);
        chat::completeNonInteractiveCards(askDialog);
        askActive = !askDialog.done();
        status = askActive ? "waiting human input" : status;
        if (askActive) openModalFocus("ask");
        else closeModalFocus("ask");
    }
    if (fx.hasAskDialogResult) {
        askActive = false;
        if (e.json.isObject() && e.json.get("timed_out", false).asBool()) {
            askDialog.timed_out = true;
            askDialog.cancelled = true;
            askDialog.error = e.json.get("error", "ask timed out").asString();
        }
        closeModalFocus("ask");
    }

    // Inspector event log (best-effort; not part of pure store).
    if (e.kind == UiEventKind::Protocol) {
        const auto& pe = e.protocol;
        if (pe.kind == ProtocolEventKind::ACTION)
            eventLog.push_back("action " + pe.action.type + ":" + pe.action.name + " #" + pe.action.id);
        else if (pe.kind == ProtocolEventKind::RESULT && !pe.result.partial &&
                 !isProgressPlaceholder(pe.result))
            eventLog.push_back(std::string("result ") + (pe.result.ok ? "ok " : "err ") + pe.result.id);
        else if (pe.kind == ProtocolEventKind::THOUGHT) {
            // Skip noise/symbol-dump thoughts — they are not operator-facing.
            if (!protocol::isThoughtNoise(pe.text) && !protocol::looksLikeSymbolDump(pe.text))
                eventLog.push_back("thought");
        }
        else if (pe.kind == ProtocolEventKind::RESPONSE)
            eventLog.push_back("response");
    }

    // Live-lock: only pin to last block when already following the edge.
    if (e.kind == UiEventKind::Protocol || e.kind == UiEventKind::Token ||
        e.kind == UiEventKind::Status || e.kind == UiEventKind::TurnDone) {
        followLiveEdgeIfLocked();
    }

    if (fx.needPersist) persistUiTimeline();
    if (fx.needRebuild) rebuildViews();
    if (fx.needRefreshNested) refreshNested();
}

// If ask_tool opened a dialog that is already finished (all notes/info, or
// scene finished cards without the scene holding the bridge), unblock the
// worker waiting on requestAsk(). Safe no-op when no ask is pending.
inline void ShellModel::settleAsk(AgentBridge& bridge) {
    if (!bridge.askPending()) return;
    if (askDialog.cancelled) {
        askActive = false;
        bridge.cancelAsk(askDialog.ask, askDialog.results);
        return;
    }
    if (askDialog.done()) {
        askActive = false;
        bridge.completeAsk(askDialog.results, askDialog.ask);
        if (!running && status == "waiting human input") status = "ready";
    }
}

inline void ShellModel::drain(AgentBridge& bridge) {
    // Between turns the next answer comes from the configured engine; during one
    // only a failover changes who is answering (TimelineStore::noteEngine).
    if (!running || engine.empty())
        engine = agentProvider + (agentProvider.empty() || agentModel.empty() ? "" : "/") + agentModel;
    // Shell escape landing (!!): Log row always; !! inserts output into
    // the composer for editing+submit (existing bang semantics).
    if (shellResultReady.exchange(false, std::memory_order_acquire)) {
        TimelineRow row;
        row.kind = TimelineKind::Log;
        row.title = shellInsertMode ? "!!" : "!";
        row.body = "$ " + shellResultCmd + "\n" + shellResultText;
        row.ok = shellResultOk;
        if (atRoot())
            pushRow(std::move(row));
        else
            nestedRows.push_back(std::move(row));
        if (shellInsertMode) {
            composer.value = shellResultText;
            composer.cursor = static_cast<int>(composer.value.size());
        }
        // Single ! input was already cleared at submit; leave any newer typing.
        // Shell output lands at the bottom — drop the insert-mode viewport to
        // it without touching selectedBlock (nav mode snaps back on focus).
        const bool insertedIntoComposer = shellInsertMode;
        shellBusyCmd.clear();
        shellInsertMode = false;
        if (dashboard.notice.rfind("shell · running", 0) == 0) {
            dashboard.notice.clear();
            dashboard.noticeExpireAtMs = 0;
        }
        rebuildViews();
        if (!insertedIntoComposer) {
            transcriptView.stick_bottom = true;
            transcriptView.scroll_to_end();
        }
    }
    auto batch = bridge.drain();
    if (!batch.empty()) {
        ++wakeCount;
        batchingEvents = true;
        // A streamed answer arrives as its whole text so far, once per token.
        // Only the newest copy in a batch matters; applying each one made a
        // burst cost the square of its length.
        std::vector<char> stale(batch.size(), 0);
        std::set<std::pair<int, size_t>> newer;
        for (size_t i = batch.size(); i-- > 0;) {
            const auto& e = batch[i];
            if (e.kind == UiEventKind::Protocol && (e.protocol.kind == ProtocolEventKind::RESPONSE ||
                                                    e.protocol.kind == ProtocolEventKind::THOUGHT))
                stale[i] = !newer.insert({static_cast<int>(e.protocol.kind), e.protocolIndex}).second;
            else if (e.kind != UiEventKind::Token)
                newer.clear();
        }
        for (size_t i = 0; i < batch.size(); ++i)
            if (!stale[i]) apply(batch[i]);
        batchingEvents = false;
        if (viewRebuildPending) rebuildViews();
        // Vet-fix: cap transcript after the batch settles so the cap
        // becomes part of the same tick budget as the rebuild rather
        // than a second O(N) pass mid-tick.
        enforceRowCap();
    }
    settleAsk(bridge);

    // Live session durability while operator is on Settings/Manifests/etc.
    // Worker keeps running; without periodic flush the Sessions page and
    // crash-recovery look dead. Throttle ~2.5s.
    if (running && !activeSessionId.empty()) {
        using clock = std::chrono::steady_clock;
        static clock::time_point lastPersist{};
        const auto now = clock::now();
        if (lastPersist.time_since_epoch().count() == 0 ||
            now - lastPersist >= std::chrono::milliseconds(2500)) {
            lastPersist = now;
            persistUiTimeline();
        }
    }
}


}  // namespace leviathan::ui
