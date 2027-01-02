#pragma once
// The part of the shell that changes when you open another session.

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "inkcell/focus.hpp"
#include "inkcell/widgets/containers/scroll_view.hpp"
#include "inkcell/widgets/textinput/textarea.hpp"
#include "src/core/agent.hpp"
#include "src/ui/bridge/agent_bridge.hpp"
#include "src/ui/chat/artifact_browser.hpp"
#include "src/ui/chat/ask_dialog_model.hpp"
#include "src/ui/chat/block_reader.hpp"
#include "src/ui/chat/card_menu.hpp"
#include "src/ui/chat/context_canvas.hpp"
#include "src/ui/chat/notification.hpp"
#include "src/ui/chat/transcript_cache.hpp"
#include "src/ui/model/timeline_store.hpp"
#include "src/ui/theme/motion.hpp"

namespace leviathan::ui {

struct SideJob {  // a command run off the UI thread for one session
    std::atomic<bool> ready{false};
    std::string cmd, text;
    bool ok = false;
};

// Everything that belongs to one open session: its transcript, its turn, its
// composer draft, where its chat is scrolled. ShellModel is the session in
// front plus what the whole app shares, so scenes keep reading model_->running.
// Opening another session swaps this part out (LiveSessions), which is why it
// has to stay movable: no atomics, no pointers into itself.
struct SessionState : TimelineStore {
    chat::NotificationStack notificationStack;
    std::vector<std::string> eventLog;
    std::string raw;
    std::string finalText;
    std::string status = "idle";
    bool running = false;
    int64_t turnStartMs = 0;  // steady_clock ms when the current turn started; 0 when idle. Drives live metrics.
    int64_t lastTurnElapsedMs = 0;  // duration of the most recently completed turn; persists after the turn ends for the "last" summary.
    int64_t lastNestedRefreshMs = 0;  // vet-fix: rate-limit refreshNested() so live sub-agent nesting doesn't rebuild O(protocolEvents) per token.
    bool done = false;
    bool failed = false;
    std::string pendingSubmit;
    // /continue — kick another turn with empty user input (no YOU row).
    bool pendingContinue = false;
    // Steer text held when running but rootAgent not yet wired (rare).
    std::string pendingSteerBuffer;
    std::string activeSessionId;
    // Agent display identity for the chat transcript labels. The assistant's own
    // turns (Response/Final) are labeled with agentName + agentModel/agentProvider
    // instead of the generic "LEVIATHAN" sentinel, and subagent Action turns show
    // the subagent name + metadata. Set once by initializeChatModel from the
    // InkcellAppConfig (manifest-resolved).
    std::string agentName;
    std::string agentModel;
    std::string agentProvider;
    std::string activeManifestPath;  // live agent.yml — updated on hub launch
    inkcell::widgets::TextAreaState composer;
    int promptHistoryIndex = 0;
    std::string promptHistoryDraft;
    // Enter-on-block full-text reader (Esc/Backspace closes).
    chat::BlockReaderState blockReader;
    chat::ArtifactBrowserState artifactBrowser;
    chat::CardMenuState cardMenu;
    chat::ContextCanvasState contextCanvas;
    bool askActive = false;
    chat::DialogState askDialog;

    // Readline-style slash completion (LCP then cycle).
    std::vector<std::string> tabMatches;
    std::vector<std::string> tabDescriptions;  // parallel: row description
    std::vector<std::string> tabKinds;         // parallel: cmd|skill|prompt|history|arg
    int tabMatchIndex = -1;
    std::string tabStem;  // prefix used to build tabMatches
    mutable inkcell::widgets::ScrollViewState transcriptView;
    mutable inkcell::widgets::ScrollViewState inspectorView;
    motion::Glide scrollGlide;

    // Focus + history navigation
    Agent* rootAgent = nullptr;
    std::vector<std::string> agentPath;  // nested sub-agent names from root
    int selectedBlock = 0;               // index into visible focusable blocks
    bool timelineFocus = false;          // false = composer owns keys
    // Set by selectDelta/selectEdge/focusTimeline; consumed once in finishRebuildScroll
    // so ensureSelectionVisible does not fight free scroll (Ctrl-J/K) every frame.
    bool selectionNavPending = false;
    // inkcell FocusManager dogfood (composer/timeline/palette/ask layers).
    // timelineFocus remains the product boolean for projection; keep in sync via focus*().
    inkcell::FocusManager focus;
    // Maps visible block index -> rootRows/nested row index
    std::vector<int> blockRowIndex;
    std::vector<int> blockLineStart;  // parallel: first transcript line
    // nestedRows, activeProtocolRows, pendingActionIds, completedResultIds,
    // projDirtyFrom, rootRowLineStart live in TimelineStore
    bool batchingEvents = false;
    bool viewRebuildPending = false;
    // One-shot: next rebuildViews must take full path (trunc/fmt/selection chrome).
    // Public so scenes can force full after filter toggles (thoughts/raw).
    bool forceFullProject_ = false;
    uint64_t viewRebuildCount = 0;
    uint64_t transcriptVersion = 0;
    mutable chat::TranscriptWrapCache transcriptWrapCache;
    // ── Chat context powers (multi-select blocks) ────────────────────
    // selectedBlocks holds selectedBlock-domain indices (blockRowIndex
    // space, same currency as navigation). Cleared on rebuild churn via
    // clearBlockSelection() at key-action sites.
    std::set<int> selectedBlocks;
    std::string pendingAskContext;  // staged by /ask + reader ask
    // Visual block modes (timeline focus): v = pick each block as cursor
    // enters it; V = contiguous range from anchor. Esc exits mode, keeps
    // selection. Space still toggles single blocks in any mode.
    enum class BlockVisualMode : uint8_t { None = 0, Pick = 1, Range = 2 };
    BlockVisualMode blockVisualMode = BlockVisualMode::None;
    int blockVisualAnchor = 0;
    // ── Block operators (elite context editing) ─────────────────────
    // Delete / move selected blocks with undo/redo. UI timeline rows are
    // edited directly (persisted via ui_timeline); matching semantic rows
    // (User / Agent response / System result) also edit Agent history_ so
    // future prompts see the removed/reordered context.
    struct BlockOpSnapshot {
        std::deque<TimelineRow> rootRows;
        std::deque<TimelineRow> nestedRows;
        std::set<int> selectedBlocks;
        int selectedBlock = 0;
        std::vector<std::string> history;
        bool historyValid = false;
    };
    std::vector<BlockOpSnapshot> blockUndoStack;
    std::vector<BlockOpSnapshot> blockRedoStack;

    // Who answers in this session. The pointers are for workers that outlive a
    // switch or a close: they hold one, so neither goes away under them.
    std::shared_ptr<Agent> agentRef;       // owns or refers to *rootAgent
    std::shared_ptr<AgentBridge> bridge;   // events and ask cards of this session
    std::string cwd;                       // where its tools run; set when it is parked
    int64_t lastPersistMs = 0;             // autosave while a turn runs

    // Shell escape (!cmd): the worker fills the job, drain() lands the row.
    std::shared_ptr<SideJob> shellJob, analyzeJob;
    std::string shellBusyCmd;
    bool shellInsertMode = false;  // !! bangs insert output into composer
};

}  // namespace leviathan::ui
