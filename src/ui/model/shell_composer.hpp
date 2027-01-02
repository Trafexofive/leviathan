#pragma once
// Composer submit + prompt history (F7). Out-of-line ShellModel methods.

#include <string>
#include <thread>
#include <sstream>
#include <vector>

namespace leviathan::ui {

inline void ShellModel::appendNotice(const std::string& title, const std::vector<std::string>& lines) {
    TimelineRow row;
    row.kind = TimelineKind::Log;
    row.title = title;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) row.body += "\n";
        row.body += lines[i];
    }
    pushRow(std::move(row));
}

inline bool ShellModel::historyPrevious() {
    if (promptHistory.empty()) return false;
    if (promptHistoryIndex >= static_cast<int>(promptHistory.size())) {
        promptHistoryDraft = composer.value;
        promptHistoryIndex = static_cast<int>(promptHistory.size());
    }
    if (promptHistoryIndex <= 0) return false;
    --promptHistoryIndex;
    composer.value = promptHistory[static_cast<size_t>(promptHistoryIndex)];
    composer.cursor = static_cast<int>(composer.value.size());
    return true;
}

inline bool ShellModel::historyNext() {
    if (promptHistory.empty()) return false;
    if (promptHistoryIndex >= static_cast<int>(promptHistory.size())) return false;
    ++promptHistoryIndex;
    composer.value = promptHistoryIndex == static_cast<int>(promptHistory.size())
                         ? promptHistoryDraft
                         : promptHistory[static_cast<size_t>(promptHistoryIndex)];
    composer.cursor = static_cast<int>(composer.value.size());
    return true;
}

inline bool ShellModel::submitComposer() {
    std::string text = composer.value;
    while (!text.empty() && (text.back() == '\n' || text.back() == ' ' || text.back() == '\t' ||
                             text.back() == '\r'))
        text.pop_back();
    if (text.empty()) return false;

    // Chat powers: /ask expands staged context (reader/multi-select) in.
    if (text.rfind("/ask", 0) == 0 &&
        (text.size() == 4 || text[4] == ' ')) {
        std::string q = text.size() > 4 ? text.substr(5) : std::string();
        while (!q.empty() && q.front() == ' ') q.erase(q.begin());
        std::string ctx = pendingAskContext;
        pendingAskContext.clear();
        if (ctx.empty()) ctx = selectedBlocksText();
        selectedBlocks.clear();
        text = ctx.empty() ? q : ("Context:\n" + ctx + "\n\nQuestion: " + q);

        if (text.empty()) return false;
    }

    // Nested drill: same composer, isolated turn — steer the *current* agent.
    // Do not mint a parent session or arm pendingSubmit from a child view.
    if (!atRoot()) {
        Agent* cur = currentAgent();
        if (cur) cur->queueSteer(text);
        else if (rootAgent) rootAgent->queueSteer(text);
        pushPromptHistory(text);  // steers are recallable like any prompt
        {
            TimelineRow row;
            row.kind = TimelineKind::User;
            row.title = "you";
            row.body = text;
            row.ok = true;
            nestedRows.push_back(std::move(row));
            TimelineRow st;
            st.kind = TimelineKind::Status;
            st.title = "steer";
            st.body = "⟹ queued follow-up · injects next step";
            st.ok = true;
            nestedRows.push_back(std::move(st));
        }
        composer.value.clear();
        composer.cursor = 0;
        composer.scroll_row = 0;
        rebuildViews();
        chat::Notification n;
        n.id = "steer";
        n.source = "steer";
        n.severity = "info";
        n.title = cur ? ("steered · " + cur->name()) : "steered · child";
        n.lifetimeMs = 2200;
        notificationStack.push(std::move(n));
        return true;
    }

    // Live turn → steer buffer (no warn). Injected at next iteration boundary.
    if (running) {
        if (rootAgent) rootAgent->queueSteer(text);
        else {
            // No agent ptr — hold for next pendingSubmit when turn ends.
            if (!pendingSteerBuffer.empty()) pendingSteerBuffer += "\n\n";
            pendingSteerBuffer += text;
        }
        // Mid-run follow-ups must land in history too, or Up/Down during a
        // live turn can never recall what was just typed.
        pushPromptHistory(text);
        // Render the follow-up as a visible YOU block (with queued marker row)
        // instead of a status-only steer row that looked swallowed.
        pushRow({TimelineKind::User, "you", text, true});
        pushRow({TimelineKind::Status, "steer", "⟹ queued follow-up · injects next step", true});
        composer.value.clear();
        composer.cursor = 0;
        composer.scroll_row = 0;
        rebuildViews();
        chat::Notification n;
        n.id = "steer";
        n.source = "steer";
        n.severity = "info";
        n.title = "queued follow-up · injects next step";
        n.lifetimeMs = 2200;
        notificationStack.push(std::move(n));
        return true;
    }
    // Vet-fix: arm an ephemeral session id at first turn-in-chat so
    // the work the operator just typed lands on disk. Phase 1 removed
    // auto-mint on bare TUI launches, which kept phantom file pairs
    // out of the Sessions page — but it also meant a prompt typed
    // into the chat produced NO file, because activeSessionId stayed
    // empty even after work had been done. Arm lazily here: the
    // first non-empty submit of a session-bare chat allocates a new
    // id; subsequent turns reuse it. Sessions page learns of the
    // file when the worker saves at TurnDone or atexit flushes.
    if (activeSessionId.empty()) {
        // Unified mint (F6): same scheme as CLI / hub create / hub fork.
        activeSessionId = session::mintSessionId();
        session::activeSession().set(activeSessionId, session::activeSession().isEphemeral());
        dashboard.notice = std::string("armed ") + activeSessionId;
    }
    // Always seed history_ on submit — not only first arm. Cancel before
    // prompt() used to leave agent history without the User: line when the
    // session id already existed (second+ turns, or re-entry).
    // While a stopped turn winds down the worker still owns history_; the turn
    // that this starts will seed it then.
    if (rootAgent && !session::activeSession().isEphemeral() && !(bridge && bridge->turnActive())) {
        rootAgent->seedUserPrompt(text);
        rootAgent->saveSession(activeSessionId);
    }
    pendingSubmit = text;
    pushPromptHistory(text);
    pushRow({TimelineKind::User, "you", text, true});
    composer.value.clear();
    composer.cursor = 0;
    composer.scroll_row = 0;
    rebuildViews();
    return true;
}

}  // namespace leviathan::ui
