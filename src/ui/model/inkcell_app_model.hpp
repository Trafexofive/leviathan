#pragma once
// Domain model for the inkcell AgentShell. Drawing stays out of this file.
// Includes timeline block focus + nested sub-agent history drill-down.

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <deque>
#include <functional>
#include <set>
#include <sstream>
#include <optional>
#include <string>
#include <atomic>
#include <unistd.h>
#include <vector>

namespace inkcell { class Engine; }

#include "inkcell/widgets/composite/settings_page.hpp"
#include "src/ui/settings/page.hpp"
#include "inkcell/widgets/containers/scroll_view.hpp"
#include "inkcell/widgets/textinput/textarea.hpp"
#include "src/core/agent.hpp"
#include "src/protocol/noise.hpp"
#include "src/session/controller.hpp"
#include "src/ui/chat/notification.hpp"
#include "src/ui/chat/ask_dialog_model.hpp"
#include "src/ui/chat/block_reader.hpp"
#include "src/ui/chat/artifact_browser.hpp"
#include "src/ui/chat/card_menu.hpp"
#include "src/ui/chat/context_canvas.hpp"
#include "src/ui/chat/chat_footer.hpp"
#include "src/ui/chat/transcript_cache.hpp"
#include "src/ui/components/cmd_palette.hpp"
#include "src/ui/model/dashboard_model.hpp"
#include "src/ui/model/timeline_codec.hpp"  // TimelineKind/Row + codec (F2)
#include "src/ui/model/tool_cards.hpp"
#include "src/ui/model/pending_route.hpp"   // PendingRoute (F6)
#include "inkcell/focus.hpp"
#include "src/ui/model/timeline_store.hpp"  // TimelineStore (F3)
#include "src/ui/model/event_reducer.hpp"   // reduceUiEvent (F3)
#include "src/ui/model/workflow_run_model.hpp"
#include "src/ui/text/sanitize.hpp"         // sanitizeForDisplay (F2)
#include "src/ui/bridge/agent_bridge.hpp"

namespace leviathan::ui {

struct InkcellAppConfig {
    std::string agentName;
    std::string provider;
    std::string model;
    std::string manifestPath;   // active agent.yml (if any)
    std::string manifestDir;    // discovery root override (--manifest-dir or derived)
    std::string harnessPath;
    std::string systemPromptPath;
    std::string personaPath;
    std::string sessionId;
    int toolCount = 0;
    int feedCount = 0;
    int relicCount = 0;
    int subAgentCount = 0;
    // Lifecycle flags (orthogonal):
    //   noSession  → don't load/save session records
    //   ephemeral  → exit the TUI when the agent turn finishes
    bool noSession = false;
    bool ephemeral = false;
    // Optional seed prompt for interactive REPL (-p without --ephemeral).
    std::string initialPrompt;
    // Bare `-m` (no name): open the app directly on the manifests browser.
    bool startAtManifests = false;
    // Bare launch (no -m, no prompt): boot on dashboard even when a
    // --name-minted session id exists (naming must not hijack boot).
    bool bareLaunch = false;
    // Chat render modifiers (orthogonal to -p / session / lifecycle).
    // Unset: what Settings says.
    std::optional<bool> showThoughts;
    std::optional<bool> truncateBodies;
};

inline bool snapshotMode() {
    const char* s = std::getenv("LEVIATHAN_TUI_SNAPSHOT");
    return (s && s[0]) || !isatty(STDOUT_FILENO);
}

inline std::string nonempty(const std::string& value, const std::string& fallback) {
    return value.empty() ? fallback : value;
}

// F3: ShellModel is TimelineStore + chrome/turn/session orchestration.
// Row storage, protocol map, caps, sanitize append live in TimelineStore.
// apply() delegates pure event reduction to reduceUiEvent().
struct ShellModel : TimelineStore {
    chat::NotificationStack notificationStack;
    std::vector<std::string> eventLog;
    std::string raw;
    std::string finalText;
    std::string status = "idle";
    // timelineState lives in TimelineStore
    bool running = false;
    int64_t turnStartMs = 0;  // steady_clock ms when the current turn started; 0 when idle. Drives live metrics.
    int64_t lastTurnElapsedMs = 0;  // duration of the most recently completed turn; persists after the turn ends for the "last" summary.
    int64_t lastNestedRefreshMs = 0;  // vet-fix: rate-limit refreshNested() so live sub-agent nesting doesn't rebuild O(protocolEvents) per token.
    bool done = false;
    bool failed = false;
    bool showThoughts = true;
    bool showRaw = false;
    // Vet-fix: chat-body field underlay opt-in. Off by default — the chat
    // surface stays crisp unless the operator opts in. Hub field on/off is
    // shared via gfx:: and this is the chat-side gate.
    bool chatFieldEnabled = true;
    int fieldResolution = 0;      // 0 full · 1 half · 2 quarter
    int fieldMotion = 0;          // 0 animated · 1 static
    int fieldIntervalMs = 100;
    int fieldIntensityPct = 100;
    int fieldSpeedPermille = 1000;
    // When true, streaming keeps selection/scroll on the live edge.
    bool autoFollowLive = true;
    // Hub chrome prefs (Settings · CHROME).
    // zenMode: pill auto-hides after navPillHideMs of idle nav; reappears on g/s/a/?/dock.
    bool zenMode = false;
    // Idle screen: the hub shows a clock after this many minutes without a key.
    int idleMinutes = 0;  // 0 = never
    int64_t lastKeyMs = 0;
    bool idleShown = false;
    bool headerVisible = true;  // app-bar master toggle (settings CHROME.header)
    int startSectionPref = -1;
    std::string defaultAgentName = "default";
    std::string engineProvider, engineModel, engineManifestDir, engineSystemPrompt;
    std::string engineManifestDirs;  // colon-separated extra manifest roots
    std::string devFrameLogPath, devKeyLogPath;  // DEV env toggles (live setenv)
    // settings session.default_agent
    // DashboardSection boot page; -1 = Home (settings CHROME.start_page)
    // Master pill switch — false removes the dock (stage uses full bottom padding).
    bool navPillEnabled = true;
    int dockStyle = 0;  // 0 line · 1 boxed pill
    // Auto-hide delay in zen mode (ms). 0 = never auto-hide.
    int navPillHideMs = 3000;
    // Session CWD applied on create/resume (Settings · CWD). Empty = process CWD.
    std::string sessionCwd;
    // CWD the binary was launched from — included in the cycle so the
    // operator can return to their project after cycling through HOME.
    std::string launchCwd;
    // When ON, persisted sessionCwd is honored at app launch (process chdir).
    // When OFF (default), launch dir is used; CWD is per-session only.
    bool rememberLastCwd = false;
    // When ON, CWD change leaves the live worker and session intact —
    // just chdir the process. When OFF (default), live session is killed
    // and its file deleted (the historical "exit and reopen" semantics).
    bool keepLiveOnCwdChange = false;
    // OFF = Sessions page/resume scoped to current CWD; ON = all projects.
    bool globalSessions = false;
    // Settings · DEV MODE — gates debug slash cmds (/export-dump, /dump-prompt…).
    bool uiDevMode = false;
    // Settings page (ported from inkcell examples/calendar). The widget owns
    // layout/search/edit/modals; initSettingsPage() declares the bindings.
    mutable settings::Page settingsPage;
    mutable settings::ViewState settingsView;
    mutable inkcell::widgets::SettingsPage settingsClassicPage;  // Settings, This page, Page: Classic
    mutable bool settingsPageReady = false, settingsClassicReady = false;
    // Frame profiler snapshot (engine on_frame_end). Shown in the app bar only
    // under DEV MODE so the loop's cost is measurable instead of felt.
    float devFps = 0.0f;
    int devFrameMs = 0;
    // When true, long block bodies are capped (pi-like truncation) with a
    // "… N more lines" note. Toggle via /truncate or CLI --[no-]truncate.
    bool truncateBodies = false;
    // Action (input) / result (output) body presentation: json | yaml | raw.
    // Settings · CHAT · INPUT FMT / OUTPUT FMT carousels.
    BodyRenderMode actionBodyMode = BodyRenderMode::PrettyJson;
    BodyRenderMode resultBodyMode = BodyRenderMode::PrettyJson;
    // Cyclable footer under the prompt (Ctrl-F). See chat_footer.hpp.
    chat::ChatFooterPane chatFooterPane = chat::ChatFooterPane::Live;
    int footerStyle = 0;          // 0 one line · 1 the three-row panel
    bool footerDetails = false;   // the facts under the line (Ctrl-F)
    int footerDensity = 0;  // 0 auto · 1 compact · 2 expanded (Settings · CHAT)
    int markdownBackend = 0;  // 0 legacy · 1 md4c · 2 plain (Settings · CHAT)
    int streamingMode = 1;    // 0 classic event snapshots · 1 progressive (args+output live)
    // 0 stream · 1 compact — Ctrl-O cycles
    int chatBodyMode = 0;
    int agentDebugScroll = 0;
    int agentDebugMaxScroll = 0;
    // Shared manifest debug overlay (hub manifest pages; key I). Read-only
    // snapshot built on open; scrollable; no side effects in draw.
    bool manifestDebugOpen = false;
    int manifestDebugScroll = 0;
    int manifestDebugMaxScroll = 0;
    std::string manifestDebugTitle;
    std::string manifestDebugPath;
    std::string manifestDebugFlash;
    std::vector<std::string> manifestDebugLines;
    // Git graph overlay (hub Ctrl-G / palette): read-only repo snapshot.
    bool gitGraphOpen = false;
    int gitGraphScroll = 0;
    int gitGraphMaxScroll = 0;
    std::string gitGraphFlash;
    std::vector<std::string> gitGraphLines;
    // Sessions hub tree overlay (fork/subagent lineage, selectable).
    bool sessionTreeOpen = false;
    int sessionTreeSel = 0;
    int sessionTreeScroll = 0;
    std::string sessionTreeFlash;
    std::vector<std::string> sessionTreeLines;
    std::vector<std::string> sessionTreeIds;
    int altInspectorScroll = 0;
    int altInspectorMaxScroll = 0;
    int altBlockFilter = 0;  // 0 all · 1 you · 2 thought · 3 action · 4 result · 5 reply · 6 status
    static constexpr int kMaxBodyLines = 50;
    // tokenBytes/actionCount/resultCount/pendingOps live in TimelineStore
    int wakeCount = 0;
    int routeTicks = 0;
    std::string activePage = "Agent";
    std::string pendingSubmit;
    // /continue — kick another turn with empty user input (no YOU row).
    bool pendingContinue = false;
    // Steer text held when running but rootAgent not yet wired (rare).
    std::string pendingSteerBuffer;

    // Fullscreen child TUI (art / $EDITOR). Wired from repl → Engine.
    std::function<void()> suspendTui;
    std::function<void()> resumeTui;
    PendingRoute pendingRoute = PendingRoute::None;
    // Hub Enter on a launchable agent sets this path; REPL tick hot-swaps the
    // live Agent then routes to the chat scene. Cleared after attempt.
    std::string pendingLaunchManifest;
    bool pendingLaunchKeepsSession = false;  // /new AGENT has armed its id already
    // After hub resume requests a manifest hot-swap, load this session onto the
    // newly built agent (repl tick clears both).
    std::string pendingResumeSessionId;
    std::string launchError;  // last hot-swap failure (surfaced on Home/app bar)
    // Hub Enter on kind=workflow — REPL tick runs WorkflowEngine on a worker.
    std::string pendingRunWorkflow;
    std::string pendingRunInputsJson;  // workflow inputs panel -> runner (JSON object)
    bool pendingStopWorkflow = false;
    // Shared live run hub (worker writes, UI snapshots).
    model::WorkflowRunHub workflowRun;
    // ── Tool scene state ───────────────────────────────────────────────
    // Hub Enter on kind=tool routes to scenes::ToolScene (full UX: input
    // form auto-gen from input_schema + streaming output + run history).
    // Last run = the currently-rendering result. toolHistory = persistent
    // per-tool log the operator can scroll + copy from. toolRunsBusy guards
    // the worker thread against re-entrant ↵ presses while a run is live.
    struct ToolRunRecord {
        std::string toolName;
        std::string paramsJson;   // frozen at run-time for reproducibility
        std::string output;       // streaming output buffer
        bool success = false;
        std::string error;
        int64_t elapsedMs = 0;
        int64_t timestampMs = 0;  // steady_clock ms at run start
        bool running = false;     // true while the worker thread is alive
    };
    ToolRunRecord lastToolRun;
    std::vector<ToolRunRecord> toolHistory;  // capped to 32 entries (FIFO)
    bool toolRunsBusy = false;
    // The path of the tool manifest currently being inspected (set by
    // ToolScene::on_enter, used in the topbar + status). Empty when the
    // tool scene isn't active.
    std::string activeToolManifestPath;
    std::string activeToolName;
    std::string activeRelicManifestPath;
    std::string activeRelicName;
    std::string activeWorkflowManifestPath;
    std::string activeWorkflowName;
    // Live tool worker cancel signal — flipped by the scene on Esc/x,
    // checked by the worker between output chunks.
    bool toolCancelRequested = false;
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
    model::DashboardState dashboard;
    inkcell::widgets::TextAreaState composer;
    std::vector<std::string> promptHistory;
    int promptHistoryIndex = 0;
    std::string promptHistoryDraft;

    bool helpVisible = false;
    int64_t helpOpenedAtMs = 0;  // help sheet open animation clock
    bool fullFrameRequested = false;  // set on section change (tick-heal path)
    inkcell::Engine* engineRef = nullptr;  // set post-App-move in repl.hpp; immediate full-frame access for scenes
    int lastDrawnSection = -1;
    int lastDrawnSessionIdx = -1;
    int lastDrawnManifestIdx = -1;
    // Enter-on-block full-text reader (Esc/Backspace closes).
    chat::BlockReaderState blockReader;
    chat::ArtifactBrowserState artifactBrowser;
    chat::CardMenuState cardMenu;
    cards::Choices cardChoices;  // Settings > CARDS: what Enter does, by type
    int cardClick = 0;           // 0 same as Enter, 1 only selects, 2 nothing
    chat::ContextCanvasState contextCanvas;
    components::CmdPalette cmdPalette;
    std::string pendingPaletteAction;  // set on palette Enter; scenes execute
    bool askActive = false;
    chat::DialogState askDialog;

    // Readline-style slash completion (LCP then cycle).
    std::vector<std::string> tabMatches;
    std::vector<std::string> tabDescriptions;  // parallel: row description
    std::vector<std::string> tabKinds;         // parallel: cmd|skill|prompt|history|arg
    int tabMatchIndex = -1;
    std::string tabStem;  // prefix used to build tabMatches

    void clearTabCompletion() {
        tabMatches.clear();
        tabDescriptions.clear();
        tabKinds.clear();
        tabMatchIndex = -1;
        tabStem.clear();
    }
    mutable inkcell::widgets::ScrollViewState transcriptView;
    mutable inkcell::widgets::ScrollViewState inspectorView;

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

    ShellModel() {
        composer.focused = true;
        composer.value.clear();
        focus.add("composer");
        focus.add("timeline");
        focus.focus("composer");
        rebuildViews();
    }

    void setRootAgent(Agent* agent) {
        rootAgent = agent;
        // Align shell identity with the live Agent config (manifest wins).
        // Prevents header/footer showing stale session/cli provider·model.
        if (rootAgent) {
            const auto& c = rootAgent->config();
            if (!c.name.empty()) agentName = c.name;
            if (!c.model.empty()) agentModel = c.model;
            if (!c.provider.empty()) agentProvider = c.provider;
        }
        reannotateDrillable();
        rebuildViews();
    }

    void routeTo(std::string page) {
        activePage = std::move(page);
        routeAnimStartMs = model::DashboardState::nowMs();
        routeTicks = snapshotMode() ? 0 : 10;
    }

    // ── Manifest page ring (Ctrl-J/K from chat + dedicated pages) ──
    struct ManifestPageRef {
        std::string kind;  // chat | workflow | tool | relic | feed
        std::string path;  // manifest path (agent.yml for chat)
        std::string name;
    };
    std::vector<ManifestPageRef> manifestPages;
    std::map<std::string, std::vector<ManifestPageRef>> manifestKindItems;
    std::string manifestPagesForPath;
    bool pageKindList = false;        // kind page shows its owned-instance list
    int pageKindIndex = 0;            // selected instance in the kind list
    bool detailFromKindList = false;  // instance opened from kind list (back returns)
    bool pageKindCycleRoute = false;  // pending route came from ctrl-j/k ring
    const std::vector<ManifestPageRef>& kindPageItems(const std::string& kind);
    void openKindItem(const std::string& kind, int idx);
    std::string activeFeedManifestPath;
    int64_t routeAnimStartMs = 0;
    int routeAnimDir = 1;
    int routeAnimMs = 160;  // Settings · LOOK route animation (0 = off)
    void buildManifestPages();
    bool cycleManifestPage(int dir);
    int routeEntryLift() const {
        if (snapshotMode() || motion::ms(routeAnimMs) <= 0 || routeAnimStartMs <= 0) return 0;
        const double t = std::min(
            1.0, std::max(0.0, static_cast<double>(model::DashboardState::nowMs() - routeAnimStartMs) /
                                  static_cast<double>(motion::ms(routeAnimMs))));
        const double ease = 1.0 - std::pow(1.0 - t, 3.0);
        return static_cast<int>(std::lround((1.0 - ease) * 3.0)) * routeAnimDir;
    }

    void tickRoute() {
        if (routeTicks > 0) --routeTicks;
    }

    int transitionInset() const {
        if (snapshotMode() || routeTicks <= 0) return 0;
        return std::max(0, routeTicks / 3);
    }

    bool atRoot() const { return agentPath.empty(); }

    // Returns the body of the most recent Response timeline row (the
    // streaming/final LLM response text), or empty when there is none yet.
    // The dashboard preview line truncates this for display while a turn is
    // running. Scans backward so the latest response wins.
    std::string lastResponseBody() const {
        for (auto it = rootRows.rbegin(); it != rootRows.rend(); ++it) {
            if (it->kind == TimelineKind::Response) return it->body;
        }
        return {};
    }

    Agent* currentAgent() const {
        if (!rootAgent) return nullptr;
        Agent* cur = rootAgent;
        for (const auto& name : agentPath) {
            cur = cur->getSubAgent(name);
            if (!cur) return nullptr;
        }
        return cur;
    }

    const std::deque<TimelineRow>& activeRows() const {
        return atRoot() ? rootRows : nestedRows;
    }

    std::string breadcrumb() const {
        std::string path = nonempty(rootAgent ? rootAgent->name() : "", "root");
        for (const auto& name : agentPath) path += " / " + name;
        return path;
    }

    void pushRow(TimelineRow row) {
        applyRowBans(std::move(row));
    }

    // Cap is TimelineStore::kRootRowCap; rebuild when rows drop.
    void enforceRowCap() {
        if (TimelineStore::enforceRowCap(selectedBlock) > 0) rebuildViews();
    }

    // True when selection is on the live edge (last focusable block).
    bool selectionOnLiveEdge() const {
        int n = countFocusable(rootRows, showThoughts);
        if (n <= 0) return true;
        return selectedBlock >= n - 1;
    }

    // Live-stream follow: stick_bottom is the lock. Selecting the last block
    // sets it; free-scroll (Ctrl-J/K) clears it even if selection stays on last.
    // Do NOT re-lock from selectionOnLiveEdge alone — that fought scroll unlock.
    void followLiveEdgeIfLocked() {
        if (!autoFollowLive) return;
        if (!running) return;
        if (!transcriptView.stick_bottom) return;
        int last = std::max(0, countFocusable(activeRows(), showThoughts) - 1);
        // When a new focusable block appears, selection jumps to the new last.
        // Incremental project only rewrites the dirty tail — the previous last
        // keeps its › chrome → double highlight until j/k forces full rebuild.
        if (selectedBlock != last) {
            selectedBlock = last;
            markProjFull();
        } else {
            selectedBlock = last;
        }
    }

    void applyRowBans(TimelineRow row) {
        // Nested drill is a historical view; live updates always land on root.
        appendRoot(std::move(row));
        if (!atRoot()) return;
        followLiveEdgeIfLocked();
        rebuildViews();
    }

    // Prefer TimelineStore::countFocusable; keep method for call-site compatibility.
    template <typename RowRange>
    static int countFocusable(const RowRange& rows, bool showThoughtsFlag = true) {
        return TimelineStore::countFocusable(rows, showThoughtsFlag);
    }

    void setStreamProgress(int bytes) {
        if (!atRoot()) {
            tokenBytes = bytes;
            return;
        }
        TimelineStore::setStreamProgress(bytes);
        rebuildViews();
    }

    // markProjDirty / markProjFull inherited from TimelineStore

    // Projection — definitions in timeline_projection.hpp (F4).
    bool projectOneRow(const TimelineRow& row, int ri, int& focusIdx, const std::string& scopeName,
                       bool recordRootLineStart);
    void rebuildInspector();
    void finishRebuildScroll();
    void rebuildViewsFull();
    bool tryRebuildViewsIncremental();
    void rebuildViews();
    void ensureSelectionVisible();

    void selectDelta(int delta) {
        int n = static_cast<int>(blockRowIndex.size());
        if (n <= 0) return;
        // Selection paint keys off historyFocused — stay in timeline mode.
        timelineFocus = true;
        composer.focused = false;
        selectedBlock = std::max(0, std::min(n - 1, selectedBlock + delta));
        applyBlockVisualAfterMove();
        // Lock live-follow only when selection sits on the last block.
        transcriptView.stick_bottom = (selectedBlock >= n - 1);
        selectionNavPending = true;
        // Full reproject: › chrome moves on two rows; incremental dirty left
        // stale markers and fought wrap-cache. Select is rare vs stream.
        markProjFull();
        rebuildViews();
    }

    // Jump selection to first/last focusable block (gg / G).
    void selectEdge(bool toEnd) {
        int n = static_cast<int>(blockRowIndex.size());
        if (n <= 0) return;
        timelineFocus = true;
        composer.focused = false;
        selectedBlock = toEnd ? n - 1 : 0;
        applyBlockVisualAfterMove();
        transcriptView.stick_bottom = toEnd;
        selectionNavPending = true;
        markProjFull();
        rebuildViews();
    }

    void toggleSelectedCollapsed() {
        if (selectedBlock < 0 || selectedBlock >= static_cast<int>(blockRowIndex.size())) return;
        int ri = blockRowIndex[static_cast<size_t>(selectedBlock)];
        auto& rows = atRoot() ? rootRows : nestedRows;
        if (ri < 0 || ri >= static_cast<int>(rows.size())) return;
        rows[static_cast<size_t>(ri)].collapsed = !rows[static_cast<size_t>(ri)].collapsed;
        markProjFull();
        transcriptWrapCache.invalidate();
        ++transcriptVersion;
        forceFullProject_ = true;
        rebuildViews();
    }

    // Toggle body truncation and force full wrap-cache rebuild (Ctrl-O / /truncate).
    void toggleTruncateBodies() {
        truncateBodies = !truncateBodies;
        // Truncation changes every projected body — incremental tail rewrite
        // leaves the stable prefix at the old density (Ctrl-O mid-stream bug).
        markProjFull();
        transcriptWrapCache.invalidate();
        ++transcriptVersion;
        // If drain is batching, rebuildViews defers — keep force-full flag so
        // the post-batch rebuild cannot take the incremental path.
        forceFullProject_ = true;
        rebuildViews();
    }

    // Cycle json → yaml → raw for action bodies (Settings · INPUT FMT).
    void cycleActionBodyMode(int dir = 1) {
        int m = static_cast<int>(actionBodyMode);
        m = (m + (dir >= 0 ? 1 : 2)) % 3;
        actionBodyMode = static_cast<BodyRenderMode>(m);
        markProjFull();
        forceFullProject_ = true;
        transcriptWrapCache.invalidate();
        ++transcriptVersion;
        rebuildViews();
    }

    // Cycle json → yaml → raw for result bodies (Settings · OUTPUT FMT).
    void cycleResultBodyMode(int dir = 1) {
        int m = static_cast<int>(resultBodyMode);
        m = (m + (dir >= 0 ? 1 : 2)) % 3;
        resultBodyMode = static_cast<BodyRenderMode>(m);
        markProjFull();
        forceFullProject_ = true;
        transcriptWrapCache.invalidate();
        ++transcriptVersion;
        rebuildViews();
    }

    // Prompt-history push: no consecutive duplicate of the exact same entry.
    void pushPromptHistory(const std::string& text) {
        if (text.empty()) return;
        if (!promptHistory.empty() && promptHistory.back() == text) return;
        promptHistory.push_back(text);
        // Keep the in-memory history bounded the same way persistence is
        // (500 entries; oldest evicted first, index stays at live edge).
        if (promptHistory.size() > 500)
            promptHistory.erase(promptHistory.begin(),
                                promptHistory.begin() + (promptHistory.size() - 500));
        promptHistoryIndex = static_cast<int>(promptHistory.size());
        promptHistoryDraft.clear();
    }

    // Yank selected block body (easy kinds). Returns empty if nothing to copy.
    std::string yankSelectedBody() const {
        const TimelineRow* row = selectedRow();
        if (!row) return {};
        // Prefer body; fall back to title for thin rows.
        if (!row->body.empty()) return row->body;
        return row->title;
    }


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
    void applyBlockVisualAfterMove() {
        if (blockVisualMode == BlockVisualMode::Pick) {
            toggleBlockSelection();
        } else if (blockVisualMode == BlockVisualMode::Range) {
            selectedBlocks.clear();
            const int a = std::min(blockVisualAnchor, selectedBlock);
            const int b = std::max(blockVisualAnchor, selectedBlock);
            for (int i = a; i <= b; ++i) selectedBlocks.insert(i);
        }
    }

    void toggleBlockSelection() {
        if (selectedBlocks.count(selectedBlock))
            selectedBlocks.erase(selectedBlock);
        else
            selectedBlocks.insert(selectedBlock);
    }

    // Bodies of multi-selected blocks in order (fallback: current block).
    std::string selectedBlocksText() const {
        const auto& rows = activeRows();
        auto bodyOf = [&](int blockIdx) -> std::string {
            if (blockIdx < 0 || blockIdx >= (int)blockRowIndex.size()) return {};
            const int ri = blockRowIndex[static_cast<size_t>(blockIdx)];
            if (ri < 0 || ri >= (int)rows.size()) return {};
            const auto& r = rows[static_cast<size_t>(ri)];
            return r.body.empty() ? r.title : r.body;
        };
        if (selectedBlocks.empty()) return bodyOf(selectedBlock);
        std::string out;
        for (int b : selectedBlocks) {
            const std::string body = bodyOf(b);
            if (body.empty()) continue;
            if (!out.empty()) out += "\n\n";
            out += body;
        }
        return out;
    }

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

    static std::string blockOpSnippet(const std::string& s, size_t n = 64) {
        std::string o;
        for (char c : s) {
            if (o.size() >= n) break;
            if (c == '\n' || c == '\r' || c == '\t') {
                if (o.empty() || o.back() != ' ') o += ' ';
            } else {
                o += c;
            }
        }
        while (!o.empty() && o.back() == ' ') o.pop_back();
        return o;
    }
    static std::string blockOpKindName(const TimelineRow& r) {
        switch (r.kind) {
            case TimelineKind::User: return "user";
            case TimelineKind::Thought: return "thought";
            case TimelineKind::Action: return "action";
            case TimelineKind::Result: return "result";
            case TimelineKind::Response: return "response";
            case TimelineKind::Final: return "final";
            case TimelineKind::Error: return "error";
            case TimelineKind::Status: return "status";
            case TimelineKind::Stream: return "stream";
            case TimelineKind::Log: return "log";
            case TimelineKind::Ledger: return "ledger";
        }
        return "block";
    }
    // Best-effort row -> Agent history line mapping (used for delete/move).
    // Returns history line indices aligned with row vector; -1 = unmapped.
    static std::vector<int> mapRowsToHistory(const std::vector<TimelineRow>& rows,
                                             const std::vector<std::string>& hist) {
        std::vector<int> map(rows.size(), -1);
        std::set<int> used;
        for (size_t i = 0; i < rows.size(); ++i) {
            const auto& r = rows[i];
            if (r.kind == TimelineKind::User) {
                const std::string needle = blockOpSnippet(r.body, 48);
                if (needle.empty()) continue;
                for (size_t h = 0; h < hist.size(); ++h) {
                    if (used.count(static_cast<int>(h))) continue;
                    if ((hist[h].rfind("User: ", 0) == 0 ||
                         hist[h].rfind("Parent(", 0) == 0) &&
                        hist[h].find(needle) != std::string::npos) {
                        map[i] = static_cast<int>(h);
                        used.insert(static_cast<int>(h));
                        break;
                    }
                }
            } else if (r.kind == TimelineKind::Result) {
                if (r.actionId.empty()) continue;
                for (size_t h = 0; h < hist.size(); ++h) {
                    if (used.count(static_cast<int>(h))) continue;
                    if (hist[h].rfind("System: ", 0) == 0 &&
                        hist[h].find("\"" + r.actionId + "\"") != std::string::npos) {
                        map[i] = static_cast<int>(h);
                        used.insert(static_cast<int>(h));
                        break;
                    }
                }
            } else if (r.kind == TimelineKind::Response || r.kind == TimelineKind::Final) {
                const std::string needle = blockOpSnippet(r.body, 48);
                if (needle.empty()) continue;
                for (size_t h = 0; h < hist.size(); ++h) {
                    if (used.count(static_cast<int>(h))) continue;
                    if (hist[h].rfind("Agent: ", 0) == 0 &&
                        hist[h].find(needle) != std::string::npos) {
                        map[i] = static_cast<int>(h);
                        used.insert(static_cast<int>(h));
                        break;
                    }
                }
            }
        }
        return map;
    }
    std::vector<int> blockOpTargetRowIndices() const {
        const auto& rows = activeRows();
        std::vector<int> out;
        auto addBlock = [&](int b) {
            if (b < 0 || b >= static_cast<int>(blockRowIndex.size())) return;
            int ri = blockRowIndex[static_cast<size_t>(b)];
            if (ri >= 0 && ri < static_cast<int>(rows.size()) &&
                std::find(out.begin(), out.end(), ri) == out.end())
                out.push_back(ri);
        };
        if (!selectedBlocks.empty()) {
            for (int b : selectedBlocks) addBlock(b);
        } else {
            addBlock(selectedBlock);
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    BlockOpSnapshot makeBlockOpSnapshot() const {
        BlockOpSnapshot s;
        s.rootRows = rootRows;
        s.nestedRows = nestedRows;
        s.selectedBlocks = selectedBlocks;
        s.selectedBlock = selectedBlock;
        if (rootAgent) {
            s.history = *rootAgent->historySnapshot();
            s.historyValid = true;
        }
        return s;
    }
    int blockRowToBlockIndex(int rowIdx) const {
        for (int b = 0; b < static_cast<int>(blockRowIndex.size()); ++b)
            if (blockRowIndex[static_cast<size_t>(b)] == rowIdx) return b;
        return -1;
    }
    void recordBlockOpSnapshot() {
        blockUndoStack.push_back(makeBlockOpSnapshot());
        if (blockUndoStack.size() > 64) blockUndoStack.erase(blockUndoStack.begin());
        blockRedoStack.clear();
    }
    void persistBlockOpIfPossible() {
        markProjFull();
        rebuildViews();
        if (!activeSessionId.empty()) persistUiTimeline();
    }
    bool deleteSelectedBlocksOp() {
        if (running) return false;
        auto& rows = atRoot() ? rootRows : nestedRows;
        auto targets = blockOpTargetRowIndices();
        if (targets.empty()) return false;
        recordBlockOpSnapshot();
        std::vector<TimelineRow> rowCopy(rows.begin(), rows.end());
        std::vector<int> hmap = rootAgent ? mapRowsToHistory(rowCopy, *rootAgent->historySnapshot())
                                          : std::vector<int>();
        std::set<int> histDrop;
        for (int ri : targets)
            if (ri >= 0 && ri < static_cast<int>(hmap.size()) && hmap[ri] >= 0)
                histDrop.insert(hmap[ri]);
        if (rootAgent && !histDrop.empty()) {
            std::vector<std::string> hist = *rootAgent->historySnapshot();
            for (auto it = histDrop.rbegin(); it != histDrop.rend(); ++it)
                if (*it >= 0 && *it < static_cast<int>(hist.size()))
                    hist.erase(hist.begin() + *it);
            rootAgent->replaceHistory(std::move(hist));
        }
        for (auto it = targets.rbegin(); it != targets.rend(); ++it)
            if (*it >= 0 && *it < static_cast<int>(rows.size()))
                rows.erase(rows.begin() + *it);
        selectedBlocks.clear();
        // Keep cursor at the nearest block from the deletion point (prefer the
        // next block down, else the last remaining block) instead of jumping to
        // the top of the transcript.
        const int anchorRow = targets.empty() ? 0 : targets.front();
        persistBlockOpIfPossible();
        if (blockRowIndex.empty()) {
            selectedBlock = 0;
        } else {
            int best = -1;
            for (int b = 0; b < static_cast<int>(blockRowIndex.size()); ++b) {
                if (blockRowIndex[static_cast<size_t>(b)] >= anchorRow) {
                    best = b;
                    break;
                }
            }
            if (best < 0) best = static_cast<int>(blockRowIndex.size()) - 1;
            selectedBlock = best;
            markProjFull();
            rebuildViews();
        }
        return true;
    }
    bool toggleCollapseAllOfSelectedKind() {
        const TimelineRow* sel = selectedRow();
        if (!sel) return false;
        const TimelineKind kind = sel->kind;
        auto& rows = atRoot() ? rootRows : nestedRows;
        bool any = false, anyExpanded = false;
        for (const auto& r : rows) {
            if (r.kind != kind) continue;
            any = true;
            if (!r.collapsed) anyExpanded = true;
        }
        if (!any) return false;
        recordBlockOpSnapshot();  // Z is undoable with u like other block ops
        const bool collapse = anyExpanded;
        for (auto& r : rows)
            if (r.kind == kind) r.collapsed = collapse;
        markProjFull();
        rebuildViews();
        if (!activeSessionId.empty()) persistUiTimeline();
        return collapse;
    }
    bool moveSelectedBlocksOp(int delta) {
        if (running || delta == 0) return false;
        auto& rows = atRoot() ? rootRows : nestedRows;
        auto targets = blockOpTargetRowIndices();
        if (targets.empty()) return false;
        if (delta > 0) std::reverse(targets.begin(), targets.end());
        // Validate that at least one target can move in direction.
        bool any = false;
        for (int ri : targets) {
            int dst = ri + delta;
            if (dst >= 0 && dst < static_cast<int>(rows.size()) &&
                std::find(targets.begin(), targets.end(), dst) == targets.end())
                any = true;
        }
        if (!any) return false;
        recordBlockOpSnapshot();
        std::vector<TimelineRow> rowCopy(rows.begin(), rows.end());
        std::vector<int> hmap = rootAgent ? mapRowsToHistory(rowCopy, *rootAgent->historySnapshot())
                                          : std::vector<int>();
        std::vector<std::string> hist = rootAgent ? *rootAgent->historySnapshot()
                                                  : std::vector<std::string>();
        std::set<int> moved;
        for (int ri : targets) {
            if (ri < 0 || ri >= static_cast<int>(rows.size())) continue;
            int dst = ri + delta;
            if (dst < 0 || dst >= static_cast<int>(rows.size())) continue;
            if (std::find(targets.begin(), targets.end(), dst) != targets.end()) continue;
            if (ri >= 0 && ri < static_cast<int>(hmap.size()) &&
                dst >= 0 && dst < static_cast<int>(hmap.size()) &&
                hmap[ri] >= 0 && hmap[dst] >= 0 && hmap[ri] < (int)hist.size() &&
                hmap[dst] < (int)hist.size())
                std::swap(hist[static_cast<size_t>(hmap[ri])],
                          hist[static_cast<size_t>(hmap[dst])]);
            std::swap(rows[static_cast<size_t>(ri)], rows[static_cast<size_t>(dst)]);
            moved.insert(dst);
        }
        if (rootAgent && !hist.empty()) rootAgent->replaceHistory(std::move(hist));
        selectedBlocks.clear();
        persistBlockOpIfPossible();
        // Reselect moved rows after projection rebuild.
        for (int ri : moved) {
            int b = blockRowToBlockIndex(ri);
            if (b >= 0) {
                selectedBlocks.insert(b);
                selectedBlock = b;
            }
        }
        if (selectedBlock < 0) selectedBlock = 0;
        markProjFull();
        rebuildViews();
        return true;
    }
    bool undoBlockOp() {
        if (blockUndoStack.empty()) return false;
        blockRedoStack.push_back(makeBlockOpSnapshot());
        auto snap = std::move(blockUndoStack.back());
        blockUndoStack.pop_back();
        rootRows = std::move(snap.rootRows);
        nestedRows = std::move(snap.nestedRows);
        selectedBlocks = std::move(snap.selectedBlocks);
        selectedBlock = snap.selectedBlock;
        if (snap.historyValid && rootAgent) rootAgent->replaceHistory(std::move(snap.history));
        persistBlockOpIfPossible();
        return true;
    }
    bool redoBlockOp() {
        if (blockRedoStack.empty()) return false;
        blockUndoStack.push_back(makeBlockOpSnapshot());
        auto snap = std::move(blockRedoStack.back());
        blockRedoStack.pop_back();
        rootRows = std::move(snap.rootRows);
        nestedRows = std::move(snap.nestedRows);
        selectedBlocks = std::move(snap.selectedBlocks);
        selectedBlock = snap.selectedBlock;
        if (snap.historyValid && rootAgent) rootAgent->replaceHistory(std::move(snap.history));
        persistBlockOpIfPossible();
        return true;
    }
    // Reference-oriented view of selected blocks: stable textual refs
    // (ctx:// addresses when present + block kind/index/action refs + snippet).
    std::string selectedBlocksRefs(bool includeSnippets = true) const {
        const auto& rows = activeRows();
        std::vector<int> targets = blockOpTargetRowIndices();
        std::string out;
        for (int ri : targets) {
            if (ri < 0 || ri >= static_cast<int>(rows.size())) continue;
            const auto& r = rows[static_cast<size_t>(ri)];
            int b = blockRowToBlockIndex(ri);
            std::string line = "[block b" + std::to_string(b < 0 ? ri : b) + " " +
                               blockOpKindName(r);
            if (!r.actionName.empty()) line += " " + r.actionName;
            if (!r.actionId.empty()) line += " #" + r.actionId;
            line += "]";
            if (includeSnippets) {
                std::string sn = blockOpSnippet(r.body.empty() ? r.title : r.body, 72);
                if (!sn.empty()) line += " " + sn;
            }
            if (!out.empty()) out += "\n";
            out += line;
            // Preserve any explicit ctx:// addresses embedded in the block.
            std::string hay = r.title + "\n" + r.body;
            size_t at = 0;
            while ((at = hay.find("ctx://", at)) != std::string::npos) {
                size_t e = hay.find_first_of(" \t\r\n\"'`,;)]}", at);
                out += "\n  ref " + hay.substr(at, e == std::string::npos ? std::string::npos : e - at);
                at += 6;
            }
        }
        return out;
    }

    // Pipe text into the composer (append) and focus it.
    void pipeTextToComposer(const std::string& text) {
        if (text.empty()) return;
        if (!composer.value.empty()) composer.value += "\n\n";
        composer.value += text;
        composer.cursor = (int)composer.value.size();
        selectedBlocks.clear();
        focusComposer();
    }

    // The block painted at a screen cell, or -1.
    int blockAt(int x, int y) const {
        const auto& c = transcriptWrapCache;
        if (x < c.paintX || x >= c.paintX + c.paintW || y < c.paintY || y >= c.paintY + c.paintH) return -1;
        const int row = y - c.paintY;
        if (!c.paintRows.empty()) {
            if (row >= static_cast<int>(c.paintRows.size())) return -1;
            const auto it = std::find(blockRowIndex.begin(), blockRowIndex.end(), c.paintRows[static_cast<size_t>(row)]);
            return it == blockRowIndex.end() ? -1 : static_cast<int>(it - blockRowIndex.begin());
        }
        int line = 0, at = c.paintOffset + row;
        for (; line < static_cast<int>(c.sourceLineSpans.size()); ++line) {
            at -= c.sourceLineSpans[static_cast<size_t>(line)];
            if (at < 0) break;
        }
        if (at >= 0) return -1;
        const auto it = std::upper_bound(blockLineStart.begin(), blockLineStart.end(), line);
        return static_cast<int>(it - blockLineStart.begin()) - 1;
    }

    const TimelineRow* selectedRow() const {
        if (selectedBlock < 0 || selectedBlock >= static_cast<int>(blockRowIndex.size())) return nullptr;
        int ri = blockRowIndex[static_cast<size_t>(selectedBlock)];
        const auto& rows = activeRows();
        if (ri < 0 || ri >= static_cast<int>(rows.size())) return nullptr;
        return &rows[static_cast<size_t>(ri)];
    }
    // Nested drill — definitions in shell_nav_session.hpp (F4b).
    bool enterSubAgent(const std::string& name);
    bool goBack();
    void refreshNested();

    void focusTimeline() {
        // Preserve scroll + stick across focus switches. Do not force unlock
        // stick_bottom — that killed live-follow and broke mid-run nav restore.
        const int savedOff = transcriptView.offset;
        const bool savedStick = transcriptView.stick_bottom;
        timelineFocus = true;
        composer.focused = false;
        focus.focus("timeline");
        if (selectedBlock < 0) selectedBlock = 0;
        // Returning from insert mode snaps the viewport back to the preserved
        // highlighted block (shell output may have scrolled to the bottom).
        selectionNavPending = true;
        markProjFull();
        rebuildViews();
        transcriptView.stick_bottom = savedStick;
        if (!savedStick) {
            transcriptView.offset = savedOff;
            transcriptView.clamp();
        } else {
            transcriptView.scroll_to_end();
        }
    }

    void focusComposer() {
        const int savedOff = transcriptView.offset;
        const bool savedStick = transcriptView.stick_bottom;
        timelineFocus = false;
        composer.focused = true;
        focus.focus("composer");
        selectionNavPending = false;
        markProjFull();
        rebuildViews();
        transcriptView.stick_bottom = savedStick;
        if (!savedStick) {
            transcriptView.offset = savedOff;
            transcriptView.clamp();
        } else {
            transcriptView.scroll_to_end();
        }
    }

    void requestRoute(PendingRoute r) { pendingRoute = r; }
    void clearRoute() { pendingRoute = PendingRoute::None; }

    // Modal focus layers (inkcell FocusManager stack). Esc / dismiss pops.
    void openModalFocus(const std::string& name) {
        if (focus.in_modal() && focus.layer_name() == name) return;
        // Nested modal: push on top (ask over palette is fine).
        focus.push_layer(name, {name}, name);
    }
    void closeModalFocus(const std::string& name) {
        if (focus.layer_name() == name) {
            focus.pop_layer();
            return;
        }
        // Drop through to named layer if buried.
        if (focus.in_modal()) focus.pop_to(name);
    }
    bool modalFocusIs(const std::string& name) const {
        return focus.in_modal() && focus.layer_name() == name;
    }

    // Events — definitions in shell_events.hpp (F7).
    static bool isProgressPlaceholder(const ProtocolResult& result);
    void upsertProtocolRow(size_t index, TimelineRow row);
    void apply(const UiEvent& e);
    void settleAsk(AgentBridge& bridge);
    void drain(AgentBridge& bridge);

    // Session load/persist — definitions in shell_nav_session.hpp (F4b).
    void loadSessionRecords(const std::vector<SessionRecord>& records);
    void loadSessionUi(const Session& session);
    void reannotateDrillable();  // re-bind ↳ enter after restore / setRootAgent
    void persistUiTimeline();
    void persistUiTimelineFlush();
    void clearTranscript();

    // Composer — definitions in shell_composer.hpp (F7).
    void appendNotice(const std::string& title, const std::vector<std::string>& lines);
    bool historyPrevious();
    bool historyNext();
    // Shell escape (!cmd): worker runs exec off-thread; drain() lands the
    // result row + history seed. shellResultReady is the handoff flag.
    std::atomic<bool> shellResultReady{false};
    std::atomic<bool> contextAnalyzeReady{false};
    std::string contextAnalyzeText;
    bool contextAnalyzeOk = false;
    std::function<void()> wakeHook;  // runtime wires to bridge.wakeNow()
    std::string shellBusyCmd;
    std::string shellResultCmd;
    std::string shellResultText;
    bool shellResultOk = false;
    Agent* shellAgent = nullptr;
    bool shellInsertMode = false;  // !! bangs insert output into composer
    bool submitComposer();
};

}  // namespace leviathan::ui

// Out-of-line projection methods (ShellModel must be complete).
#include "src/ui/model/timeline_projection.hpp"
#include "src/ui/model/shell_nav_session.hpp"
#include "src/ui/model/shell_events.hpp"
#include "src/ui/model/shell_composer.hpp"
