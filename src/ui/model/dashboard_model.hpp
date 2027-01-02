#pragma once
// Dashboard model — tight IA, operable facets, dock focus.
// Sections (pill): Home · Sessions · Manifests · Settings
// Harness/Runtime live on Home (not peer tabs).

#include <algorithm>
#include <functional>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <ctime>
#include <string>
#include <unistd.h>
#include <vector>

#include "src/ui/model/session_host.hpp"
#include "src/ui/theme/motion.hpp"
#include "src/manifest/agent_catalog.hpp"
#include "src/session/controller.hpp"
#include "src/session/manager.hpp"

namespace leviathan::ui::model {

// Enum values are identity, not dock slots.
// Visual pill (Home is the capsule center):
//   Manifests · Tools · Relics · Feeds · Home · Sessions · Workflows · Evals · Settings
enum class DashboardSection {
    Home = 0,
    Sessions = 1,
    Manifests = 2,
    Tools = 3,      // tool registry list → ↵ tool page
    Relics = 4,     // relic registry list → ↵ relic page
    Workflows = 5,  // canvas + run (not jammed into cards)
    Settings = 6,
    Evals = 7,      // eval artifacts / cases / results browser
    Feeds = 8       // feed registry list → ↵ feed page
};

inline constexpr DashboardSection kPillOrder[9] = {
    DashboardSection::Manifests, DashboardSection::Tools, DashboardSection::Relics,
    DashboardSection::Feeds,     DashboardSection::Home,  DashboardSection::Sessions,
    DashboardSection::Workflows, DashboardSection::Evals, DashboardSection::Settings,
};
inline int pillSlotOf(DashboardSection s) {
    for (int i = 0; i < 9; ++i)
        if (kPillOrder[i] == s) return i;
    return 4;
}
inline DashboardSection sectionAtPill(int slot) {
    if (slot < 0) slot = 8;
    if (slot > 8) slot = 0;
    return kPillOrder[slot];
}

struct EvalEntry {
    std::string kind;     // case | scenario | result | script | doc
    std::string id;
    std::string title;
    std::string path;     // absolute file path
    std::string relPath;
    std::string summary;
    std::string status;
    std::string preview;  // optional rendered detail (cases etc.)
    size_t bytes = 0;
};

inline const char* dashboardSectionName(DashboardSection section);

// ISO-8601 UTC (`%Y-%m-%dT%H:%M:%SZ`) → relative. Garbage in → original.
inline std::string relativeTimeAgo(const std::string& iso) {
    if (iso.size() < 19) return iso.empty() ? std::string("—") : iso;
    std::tm tm{};
    tm.tm_year = std::atoi(iso.substr(0, 4).c_str()) - 1900;
    tm.tm_mon = std::atoi(iso.substr(5, 2).c_str()) - 1;
    tm.tm_mday = std::atoi(iso.substr(8, 2).c_str());
    tm.tm_hour = std::atoi(iso.substr(11, 2).c_str());
    tm.tm_min = std::atoi(iso.substr(14, 2).c_str());
    tm.tm_sec = std::atoi(iso.substr(17, 2).c_str());
#if defined(_WIN32)
    std::time_t then = _mkgmtime(&tm);
#else
    std::time_t then = timegm(&tm);
#endif
    if (then <= 0) return iso;
    long long sec = static_cast<long long>(std::time(nullptr) - then);
    if (sec < 0) sec = 0;
    if (sec < 60) return std::to_string(sec) + "s ago";
    if (sec < 3600) return std::to_string(sec / 60) + "m ago";
    if (sec < 86400) return std::to_string(sec / 3600) + "h ago";
    if (sec < 86400 * 14) return std::to_string(sec / 86400) + "d ago";
    return iso.substr(0, 10);
}
// Alias — older call sites / muscle memory
constexpr DashboardSection Help = DashboardSection::Settings;

// Back-compat names used by older call sites / tests.
constexpr DashboardSection Overview = DashboardSection::Home;
constexpr DashboardSection Agents = DashboardSection::Manifests;
constexpr DashboardSection Harness = DashboardSection::Home;
constexpr DashboardSection Runtime = DashboardSection::Home;

enum class DashboardFocus { Dock, Content };

struct DashboardState {
    // The sessions that are open right now, oldest first. Set before each draw.
    std::vector<LiveRow> open;
    const LiveRow* openRow(const std::string& id) const {
        for (const auto& r : open)
            if (r.id == id) return &r;
        return nullptr;
    }
    // Its number for Alt-1..9. 0: not open, or alone.
    int openNumber(const std::string& id) const {
        for (size_t i = 0; open.size() > 1 && i < open.size() && i < 9; ++i)
            if (open[i].id == id) return static_cast<int>(i) + 1;
        return 0;
    }

    DashboardSection section = DashboardSection::Home;
    DashboardFocus focus = DashboardFocus::Content;
    int navigationIndex = 4;  // Home is pill center (kPillOrder[4])
    int sessionIndex = 0;
    int manifestIndex = 0;
    // Home launchpad: 0 OPEN · 1 NEW · 2 SESS · 3 REG, then 4+ = recent rows.
    int homeCursor = 0;
    static constexpr int kHomeActionN = 4;
    static constexpr int kHomeRecentN = 24;  // recent rows the Home cursor reaches
    int homeStyle = 0;                       // homeui::HomeStyle, persisted (home_style)
    bool homePrompt = false;                 // typing into the Home prompt line

    // Facets — kind is primary; tag secondary; search tertiary.
    std::string manifestFilter;  // empty = all kinds
    bool manifestTree = true;    // structured nested view (owner -> owned), toggle v
    std::string tagFilter;
    // Statefulness: Manifests page keeps its own filter/tag/selection while
    // other sections reuse the shared filter fields (Tools/Relics/Workflows).
    std::string manifestsFilterMemo;
    std::string manifestsTagMemo;
    std::string manifestsPathMemo;
    int manifestsIndexMemo = 0;
    bool manifestsMemoInit = false;
    std::string pendingManifestPath;  // restore selection by path after refresh
    std::string searchQuery;
    bool searchMode = false;

    // Last actionable yank (launch cmd) — `y` re-emits to notice.
    std::string yankBuffer;
    // Restored from ui.json; consumed once by refreshSessions() so the Sessions
    // page reopens on the row the operator left. Id, not index: the list is
    // re-sorted live-first every launch.
    std::string pendingSessionCursorId;
    // Sessions page: hide sub-agent sessions by default; toggle with u.
    // Persisted in ui.json (show_sub_sessions).
    bool showSubSessions = true;
    std::set<std::string> favoriteSessionIds;  // starred: pinned above recency
    // Selection-move animation clock (bg highlight ease, 120ms).
    int64_t selAnimStartMs = 0;
    int selAnimKey = -1;
    std::map<std::string, std::string> lastCompaction;  // D2.1 per-session one-liner
    // Relics live-health cache (2s TTL; 'p' on Relics page forces re-probe).
    std::map<std::string, bool> relicHealth;
    int64_t relicHealthAtMs = 0;
    // Async health refresh (isHealthy may shell out to curl — never in draw).
    std::atomic<bool> relicHealthBusy{false};
    std::atomic<bool> relicHealthReady{false};
    std::map<std::string, bool> pendingRelicHealth;

    std::vector<session::SessionManager::SessionInfo> sessions;
    std::vector<EvalEntry> evals;
    int evalIndex = 0;
    std::string evalRoot;
    std::string evalPreview;
    std::string evalFilter;       // "" = all kinds; case|scenario|result|script|doc
    int evalPreviewScroll = 0;
    std::string pendingEvalId;
    std::vector<catalog::ManifestEntry> manifests;
    std::vector<catalog::AgentEntry> agents;
    std::string notice;
    // 0 = sticky context (counts/filters). >0 = flash deadline (steady ms).
    int64_t noticeExpireAtMs = 0;
    static constexpr int64_t noticeFlashMs = 2800;
    std::string manifestDir;

    // Ephemeral operator flash — auto-clears. Context lines use bumpNotice().
    void flashNotice(std::string msg, int64_t ttlMs = noticeFlashMs) {
        notice = std::move(msg);
        noticeExpireAtMs = nowMs() + std::max<int64_t>(400, ttlMs);
    }

    // Call once per frame from hub draw/update.
    void tickNotice() {
        if (noticeExpireAtMs <= 0) {  // set without a time: long enough to read, then the page's own facts
            if (!notice.empty()) noticeExpireAtMs = nowMs() + 8000;
            return;
        }
        if (nowMs() >= noticeExpireAtMs) {
            notice.clear();
            noticeExpireAtMs = 0;
        }
    }

    // Section pill anim (thumb slide between sections)
    int navPrevIndex = 0;
    int navAnimDir = 1;
    int64_t navAnimStartMs = 0;
    static constexpr int navAnimDurationMs = 280;
    static constexpr int sectionCount = 9;

    // Floating pill visibility (zen auto-hide + master enable live on ShellModel).
    // lastNavActivityMs bumped on section change / dock focus / nav binds.
    int64_t lastNavActivityMs = 0;
    // Slide progress 0=hidden below, 1=fully up. Animated each draw.
    float pillReveal = 1.f;
    int64_t pillRevealAnimStartMs = 0;
    float pillRevealFrom = 1.f;
    float pillRevealTo = 1.f;
    static constexpr int pillRevealAnimMs = 220;

    // Hub cold-start entry: stage/chrome slide up from below (once per enter).
    int64_t hubEntryStartMs = 0;
    static constexpr int hubEntryMs = 480;

    void startHubEntry() {
        // Snapshot / non-TTY (tests, pipes): settle immediately so layout asserts.
        const char* snap = std::getenv("LEVIATHAN_TUI_SNAPSHOT");
        if ((snap && snap[0]) || !isatty(STDOUT_FILENO)) {
            hubEntryStartMs = 0;
            return;
        }
        hubEntryStartMs = nowMs();
    }

    float hubEntryT() const {
        if (hubEntryStartMs <= 0) return 1.f;
        float t = static_cast<float>(nowMs() - hubEntryStartMs) /
                  static_cast<float>(std::max(1, motion::ms(hubEntryMs)));
        if (t < 0.f) return 0.f;
        if (t > 1.f) return 1.f;
        // ease-out cubic — settles soft
        float u = 1.f - t;
        return 1.f - u * u * u;
    }

    bool hubEntering() const { return hubEntryT() < 1.f; }

    // Settings focus = row index into kSettingsRows (headers not focusable).
    // See settings_table.hpp. Scroll offset for the cabinet list.
    // Newly created but not yet persisted session. Sessions are lazy: the file
    // appears only once a turn has content. Without this the operator presses n,
    // lands on an empty chat, and the Sessions page shows nothing at all.
    std::string armedSessionId;
    std::string renameSessionId;  // non-empty = rename edit active
    std::string renameBuffer;
    std::string describeSessionId;  // non-empty = description edit active
    bool manifestImportMode = false;     // inline path input for manifest import
    std::string manifestImportBuffer;
    std::string describeBuffer;
    std::string pendingDeleteSessionId;  // two-step delete confirmation (d, d)
    std::string pendingArchiveSessionId;  // two-step archive confirmation (V, V) on Sessions
    bool showArchivedSessions = false;   // Sessions archived filter/view (v toggles)
    std::string pendingManifestArchivePath;  // two-step archive confirmation (d, d) on manifest pages
    std::string armedAgent;
    std::string armedModel;

    int settingsFocus = 1;  // first item under LOOK
    int settingsScroll = 0;
    // Legacy name kept for a few call sites — equals kSettingsRowN.
    // Legacy alias — keep ≥ SettingsOpt::Count; real layout is kSettingsRowN.
    static constexpr int settingsOptionCount = 64;

    // Inline edit buffer for CWD setting. Entered via `e` on the CWD row.
    // Captures next chars; Backspace deletes; Enter commits (~ expanded);
    // Esc cancels. Mirrors the manifest search-mode pattern.
    bool cwdEditMode = false;
    std::string cwdEditBuffer;

    // Tool-run state — populated when the operator presses Enter on a tool
    // manifest. Displayed in the manifest detail panel.
    struct ToolRunResult {
        std::string toolName;     // empty = no run yet
        std::string output;        // stdout / result text
        std::string error;         // error message if any
        bool success = false;
        int64_t elapsedMs = 0;
    };
    ToolRunResult toolRun;

    // Relic-run state — populated when Enter is pressed on a relic manifest.
    // Lists endpoints parsed from relic.yml + the last-called endpoint.
    struct RelicRunResult {
        std::string relicName;
        std::vector<std::string> endpoints;
        std::string endpoint;      // last invoked endpoint
        std::string output;        // last endpoint response (best-effort)
        bool healthy = false;
    };
    RelicRunResult relicRun;

    // Manifest card swipe (j/k) — curved dual-card transition
    int cardPrevIndex = -1;
    int cardAnimDir = 1;  // +1 next (j down list), -1 prev
    int64_t cardAnimStartMs = 0;
    static constexpr int cardAnimDurationMs = 480;  // longer = less rigid at 30fps

    // Workflow infinite canvas (Manifests detail when kind=workflow)
    float wfCamX = 0.f;
    float wfCamY = 0.f;
    float wfCamZoom = 1.f;
    int wfFocusNode = 0;
    bool wfCanvasFocus = false;  // true: keys pan/select on canvas; false: list
    bool wfCanvasExpanded = false;  // list collapses; canvas owns the stage
    std::string wfCanvasPath;  // path graph was built for (invalidate on change)
    // Camera intent pending (consumed in draw): zoom step, animated reframes.
    float wfZoomStep = 0.f;         // +1/-1 pending zoom hop; 0 = none
    bool wfAnimFramePending = false;  // '.' → animated frame graph
    bool wfAnimNodePending = false;   // '['/']' → animated focus-node center
    bool wfAnimActive = false;        // a camera animation is mid-flight
    float wfAnimFromX = 0.f, wfAnimFromY = 0.f, wfAnimFromZ = 1.f;
    float wfAnimToX = 0.f, wfAnimToY = 0.f, wfAnimToZ = 1.f;
    float wfAnimT0 = 0.f;
    float wfAnimDur = 0.f;

    // Kind facet order for 1-9 binding (0/all is unnumbered / `f` or `0`)
    static const std::vector<std::string>& kindFacets() {
        static const std::vector<std::string> k = {
            "", "agent", "tool", "feed", "workflow", "harness", "prompt", "skill", "relic",
            "command",
        };
        return k;
    }

    static int64_t nowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    float navAnimT() const {
        if (navAnimStartMs <= 0) return 1.f;
        float t = static_cast<float>(nowMs() - navAnimStartMs) /
                  static_cast<float>(std::max(1, motion::ms(navAnimDurationMs)));
        if (t < 0.f) return 0.f;
        if (t > 1.f) return 1.f;
        return t;
    }

    bool navAnimating() const { return navAnimT() < 1.f; }

    void beginNavAnim(int fromIdx, int dir) {
        navPrevIndex = fromIdx;
        navAnimDir = dir >= 0 ? 1 : -1;
        navAnimStartMs = nowMs();
        motion::arrive();
    }

    // Always slide-up magnitude (caller may abs).
    int pageSlideRows(int maxRows) const {
        float t = navAnimT();
        if (t >= 1.f || maxRows <= 0) return 0;
        float u = 1.f - t;
        float e = u * u * u;
        return static_cast<int>(e * static_cast<float>(maxRows));
    }

    void syncSection() { section = sectionAtPill(navigationIndex); }

    // Kind-scoped hub pages keep the manifest list filtered to that kind so
    // j/k + ↵ share the same index space as Manifests.
    void applySectionFacet() {
        switch (section) {
            case DashboardSection::Tools:
                manifestFilter = "tool";
                break;
            case DashboardSection::Relics:
                manifestFilter = "relic";
                break;
            case DashboardSection::Feeds:
                manifestFilter = "feed";
                break;
            case DashboardSection::Workflows:
                manifestFilter = "workflow";
                break;
            case DashboardSection::Manifests:
                // Leave filter alone — operator may have set 1-9 / f.
                break;
            default:
                break;
        }
        if (section == DashboardSection::Tools || section == DashboardSection::Relics ||
            section == DashboardSection::Feeds || section == DashboardSection::Workflows)
            refreshManifests();
    }

    void moveNavigation(int delta) {
        int from = navigationIndex;
        int next = navigationIndex + delta;
        if (next < 0) next = sectionCount - 1;
        if (next >= sectionCount) next = 0;
        if (next == navigationIndex) return;
        beginNavAnim(from, delta >= 0 ? 1 : -1);
        navigationIndex = next;
        syncSection();
        applySectionFacet();
        bumpNavActivity();
    }

    // Set when zen is switched on: hide the chrome immediately instead of
    // waiting out the nav-hide window. Any real nav activity clears it, which
    // is what makes the bar and pill come back when the operator moves.
    bool chromeHiddenNow = false;
    void bumpNavActivity() {
        chromeHiddenNow = false;
        lastNavActivityMs = nowMs();
    }

    void requestPillReveal(float target) {
        target = target < 0.f ? 0.f : (target > 1.f ? 1.f : target);
        // Snap current anim position as new from.
        float cur = pillRevealT();
        if (std::fabs(cur - target) < 0.01f) {
            pillReveal = target;
            pillRevealFrom = target;
            pillRevealTo = target;
            pillRevealAnimStartMs = 0;
            return;
        }
        pillRevealFrom = cur;
        pillRevealTo = target;
        pillRevealAnimStartMs = nowMs();
        pillReveal = target;  // logical target; draw uses pillRevealT()
    }

    float pillRevealT() const {
        if (pillRevealAnimStartMs <= 0) return pillRevealTo;
        float t = static_cast<float>(nowMs() - pillRevealAnimStartMs) /
                  static_cast<float>(pillRevealAnimMs);
        if (t < 0.f) t = 0.f;
        if (t > 1.f) t = 1.f;
        // ease in-out cubic
        float e = t < 0.5f ? 4.f * t * t * t : 1.f - std::pow(-2.f * t + 2.f, 3.f) / 2.f;
        return pillRevealFrom + (pillRevealTo - pillRevealFrom) * e;
    }

    void select(DashboardSection next) {
        int from = navigationIndex;
        int idx = pillSlotOf(next);
        if (idx < 0 || idx >= sectionCount) return;
        const DashboardSection prev = section;
        if (next != prev && prev == DashboardSection::Manifests) {
            // Remember the operator's Manifests filter/selection before
            // dedicated kind pages borrow the shared filter fields.
            manifestsFilterMemo = manifestFilter;
            manifestsTagMemo = tagFilter;
            manifestsPathMemo = selectedManifest() ? selectedManifest()->path : std::string();
            manifestsIndexMemo = manifestIndex;
            manifestsMemoInit = true;
        }
        if (idx != navigationIndex) beginNavAnim(from, idx > from ? 1 : -1);
        section = next;
        navigationIndex = idx;
        focus = DashboardFocus::Content;
        if (next == DashboardSection::Manifests && manifestsMemoInit) {
            manifestFilter = manifestsFilterMemo;
            tagFilter = manifestsTagMemo;
            if (!manifestsPathMemo.empty()) pendingManifestPath = manifestsPathMemo;
            manifestIndex = manifestsIndexMemo;
        }
        applySectionFacet();
        if (next == DashboardSection::Manifests) refreshManifests();
        if (next == DashboardSection::Evals) refreshEvals();
        bumpNavActivity();
    }

    // Host clears sticky launchError when operator moves on (section change).

    void toggleFocus() {
        focus = (focus == DashboardFocus::Dock) ? DashboardFocus::Content
                                                : DashboardFocus::Dock;
        bumpNavActivity();
    }

    void moveHome(int delta) {
        // Sub-agent files are not listed on Home (see homeui::recentIdx).
        int recentN = 0;
        for (const auto& s : sessions)
            if (!s.isSubagent() && recentN < kHomeRecentN) ++recentN;
        int maxI = kHomeActionN + recentN - 1;
        if (maxI < 0) maxI = 0;
        homeCursor = std::max(0, std::min(maxI, homeCursor + delta));
    }

    void moveSession(int delta) {
        pendingDeleteSessionId.clear();
        if (sessions.empty()) {
            sessionIndex = 0;
            return;
        }
        sessionIndex =
            std::max(0, std::min(static_cast<int>(sessions.size()) - 1, sessionIndex + delta));
    }

    float cardAnimT() const {
        if (cardAnimStartMs <= 0) return 1.f;
        float t = static_cast<float>(nowMs() - cardAnimStartMs) /
                  static_cast<float>(std::max(1, motion::ms(cardAnimDurationMs)));
        if (t < 0.f) return 0.f;
        if (t > 1.f) return 1.f;
        return t;
    }

    bool cardAnimating() const { return cardAnimT() < 1.f && cardPrevIndex >= 0; }
    // Row/card animations are time-driven: tick must mark live or idle-skip
    // parks them at frame 0 (same class as zen/help freeze bugs).
    bool rowAnimActive() const {
        if (cardAnimating()) return true;
        return selAnimStartMs > 0 && nowMs() - selAnimStartMs < 150;
    }

    void beginCardAnim(int fromIdx, int dir) {
        cardPrevIndex = fromIdx;
        cardAnimDir = dir >= 0 ? 1 : -1;
        cardAnimStartMs = nowMs();
    }

    void moveManifest(int delta) {
        if (manifests.empty()) {
            manifestIndex = 0;
            return;
        }
        int from = manifestIndex;
        int next =
            std::max(0, std::min(static_cast<int>(manifests.size()) - 1, manifestIndex + delta));
        if (next != from) beginCardAnim(from, delta >= 0 ? 1 : -1);
        manifestIndex = next;
    }

    void moveAgent(int delta) { moveManifest(delta); }

    void refreshSessions(const session::SessionManager& manager = session::SessionManager(),
                         bool globalScope = false) {
        // Preserve cursor BY ID across rebuilds: list order is live-first /
        // recency, so keeping the numeric index alone made selection jump
        // to a different session whenever files changed under us.
        std::string keepId = pendingSessionCursorId;
        if (keepId.empty() && sessionIndex >= 0 &&
            sessionIndex < static_cast<int>(sessions.size()))
            keepId = sessions[static_cast<size_t>(sessionIndex)].id;
        // Global view is store-only (identical from any CWD); per-project
        // keeps the CWD-local fallback then filters by current-CWD slug.
        // Archived view reads the archive store instead of active sessions.
        sessions = showArchivedSessions ? manager.listArchived()
                                         : manager.list(!globalScope);
        if (!globalScope && !showArchivedSessions) {
            std::vector<session::SessionManager::SessionInfo> scoped;
            scoped.reserve(sessions.size());
            for (auto& s : sessions)
                if (session::sessionInCurrentProject(s.id))
                    scoped.push_back(std::move(s));
            sessions = std::move(scoped);
        }
        // Surface the armed session ahead of the disk list. It has no file yet,
        // so a plain refresh would hide it and the operator would conclude that
        // "n" did nothing.
        if (!showArchivedSessions && !armedSessionId.empty()) {
            bool present = false;
            for (const auto& s : sessions)
                if (s.id == armedSessionId) { present = true; break; }
            if (!present) {
                session::SessionManager::SessionInfo armed;
                armed.id = armedSessionId;
                armed.agentName = armedAgent;
                armed.model = armedModel;
                armed.title = "(new session)";
                armed.turnCount = 0;
                sessions.insert(sessions.begin(), std::move(armed));
            }
        }

        if (!showSubSessions) {
            std::vector<session::SessionManager::SessionInfo> roots;
            roots.reserve(sessions.size());
            for (auto& s : sessions)
                if (!s.isSubagent()) roots.push_back(std::move(s));
            sessions = std::move(roots);
        }

        if (!searchQuery.empty()) {
            std::vector<session::SessionManager::SessionInfo> hit;
            for (auto& s : sessions) {
                if (containsFold(s.id, searchQuery) || containsFold(s.title, searchQuery) ||
                    containsFold(s.agentName, searchQuery) || containsFold(s.model, searchQuery))
                    hit.push_back(std::move(s));
            }
            sessions = std::move(hit);
        }
        // Group: roots (recency), sub-agent sessions nested directly under
        // their parent, orphans trail. The VECTOR order becomes display
        // order so sessionIndex (flat) and the painted order agree —
        // previously j/k traversed flat order while draw painted grouped
        // order, making selection jump/loop across sub-agent groups.
        {
            std::vector<session::SessionManager::SessionInfo> grouped;
            grouped.reserve(sessions.size());
            std::vector<char> placed(sessions.size(), 0);
            std::vector<size_t> roots;
            for (size_t i = 0; i < sessions.size(); ++i)
                if (!sessions[i].isSubagent() && !sessions[i].isFork()) roots.push_back(i);
            auto byUpdated = [&](size_t a, size_t b) {
                const bool fa = favoriteSessionIds.count(sessions[a].id);
                const bool fb = favoriteSessionIds.count(sessions[b].id);
                if (fa != fb) return fa;
                return sessions[a].updated > sessions[b].updated;
            };
            std::stable_sort(roots.begin(), roots.end(), byUpdated);
            for (size_t ri : roots) {
                const std::string pid = sessions[ri].id;  // before move!
                grouped.push_back(std::move(sessions[ri]));
                placed[ri] = 1;
                std::vector<size_t> kids;
                for (size_t i = 0; i < sessions.size(); ++i) {
                    if (sessions[i].isSubagent() && sessions[i].parentId == pid)
                        kids.push_back(i);
                    else if (sessions[i].isFork() && sessions[i].forkedFrom == pid)
                        kids.push_back(i);
                }
                std::stable_sort(kids.begin(), kids.end(), byUpdated);
                for (size_t ki : kids) {
                    grouped.push_back(std::move(sessions[ki]));
                    placed[ki] = 1;
                }
            }
            std::vector<size_t> orphans;
            for (size_t i = 0; i < sessions.size(); ++i)
                if (!placed[i]) orphans.push_back(i);
            std::stable_sort(orphans.begin(), orphans.end(), byUpdated);
            for (size_t oi : orphans) grouped.push_back(std::move(sessions[oi]));
            sessions = std::move(grouped);
        }

        // Restore: land on the preserved session (pending pref wins, else
        // the pre-rebuild selection by id), then forget the one-shot pref.
        if (!keepId.empty()) {
            pendingSessionCursorId.clear();
            bool found = false;
            for (int i = 0; i < static_cast<int>(sessions.size()); ++i) {
                if (sessions[static_cast<size_t>(i)].id == keepId) {
                    sessionIndex = i;
                    found = true;
                    break;
                }
            }
            if (!found)
                sessionIndex = sessions.empty()
                    ? 0
                    : std::max(0, std::min(sessionIndex,
                                           static_cast<int>(sessions.size()) - 1));
        }
        if (!pendingSessionCursorId.empty()) {
            for (int i = 0; i < static_cast<int>(sessions.size()); ++i) {
                if (sessions[static_cast<size_t>(i)].id == pendingSessionCursorId) {
                    sessionIndex = i;
                    break;
                }
            }
            pendingSessionCursorId.clear();
        }
        if (sessions.empty())
            sessionIndex = 0;
        else
            sessionIndex =
                std::max(0, std::min(static_cast<int>(sessions.size()) - 1, sessionIndex));
        // D2.1: last-compaction one-liner per session (records/index tail).
        lastCompaction.clear();
        for (const auto& s : sessions) {
            if (s.isSubagent()) continue;
            const std::filesystem::path dir =
                session::leviathanDataRoot() / "compact" / s.id;
            std::string last;
            for (const char* fname : {"records.jsonl", "index.jsonl"}) {
                std::ifstream in(dir / fname);
                if (!in) continue;
                std::string line, tail;
                while (std::getline(in, line))
                    if (!line.empty()) tail = line;
                if (!tail.empty()) { last = tail; break; }
            }
            if (last.empty()) continue;
            auto numAfter = [&](const char* key, int& out) -> bool {
                const size_t p = last.find(key);
                if (p == std::string::npos) return false;
                try { out = std::stoi(last.substr(p + std::string(key).size())); }
                catch (...) { return false; }
                return true;
            };
            int turn = -1, droppedN = 0, tb = 0, ta = 0;
            const bool okT = numAfter("\"turn\":", turn);
            numAfter("\"dropped\":", droppedN);
            numAfter("\"tokens_before\":", tb);
            numAfter("\"tokens_after\":", ta);
            if (!okT) continue;
            std::string summary = "t" + std::to_string(turn);
            if (droppedN > 0) summary += " \u00b7 " + std::to_string(droppedN) + " dropped";
            if (tb > 0) {
                long long pct = (long long)(tb - ta) * 100 / tb;
                summary += " \u00b7 " + std::string(pct >= 0 ? "-" : "+") +
                           std::to_string(pct >= 0 ? pct : -pct) + "% tok";
            }
            lastCompaction[s.id] = summary;
        }
    }

    static bool containsFold(const std::string& hay, const std::string& needle) {
        if (needle.empty()) return true;
        auto lower = [](std::string s) {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        return lower(hay).find(lower(needle)) != std::string::npos;
    }

    // Unfiltered counts cache for chip strip (draw stays discovery-free).
    std::map<std::string, int> kindCountsCache;
    int allManifestsTotal = 0;

    void applyManifestFilters(std::vector<catalog::ManifestEntry> all,
                              std::vector<catalog::AgentEntry> agentsIn = {}) {
        if (agentsIn.empty()) agentsIn = catalog::discoverAgents(manifestDir);
        // Import ownership: agent manifests explicitly import tools/agents/
        // workflows/feeds/relics (including paths outside the active manifest
        // roots, e.g. manifests-lab opt-in). Surface those under the importing
        // agent as owned children, synthesizing catalog entries when the file
        // is not part of any discovered root.
        std::map<std::string, std::pair<std::string, std::string>> importOwners;
        std::map<std::string, size_t> byPath;
        auto normPath = [](const std::string& s) {
            std::error_code ec;
            auto p = std::filesystem::weakly_canonical(s, ec);
            return ec ? s : p.string();
        };
        for (size_t i = 0; i < all.size(); ++i) byPath[normPath(all[i].path)] = i;
        auto importKind = [](const std::string& k) {
            return k == "tool" || k == "agent" || k == "workflow" || k == "feed" || k == "relic";
        };
        for (const auto& ag : agentsIn) {
            for (const auto& o : ag.owned) {
                if (!importKind(o.kind) || !o.exists || o.resolved.empty()) continue;
                std::string rp = normPath(o.resolved);
                std::error_code ec;
                if (!std::filesystem::is_regular_file(rp, ec)) continue;
                auto it = byPath.find(rp);
                if (it == byPath.end()) {
                    auto e = catalog::readYamlManifestMeta(rp, o.kind, "import",
                                                           ag.manifestsRoot.empty()
                                                               ? std::filesystem::path(manifestDir)
                                                               : std::filesystem::path(ag.manifestsRoot));
                    e.category = e.category.empty() ? o.kind : e.category;
                    e.source = "import";
                    if (std::find(e.tags.begin(), e.tags.end(), std::string("imported")) == e.tags.end())
                        e.tags.push_back("imported");
                    byPath[rp] = all.size();
                    all.push_back(std::move(e));
                    it = byPath.find(rp);
                }
                // First importer wins for shared imports; directory nesting
                // still takes precedence for files under the owner's own dir.
                if (it != byPath.end()) {
                    std::string key = normPath(all[it->second].path);
                    if (!importOwners.count(key))
                        importOwners[key] = {ag.name, ag.manifestPath};
                }
            }
        }
        kindCountsCache.clear();
        allManifestsTotal = static_cast<int>(all.size());
        for (const auto& m : all) kindCountsCache[m.kind]++;
        manifests.clear();
        for (const auto& m0 : all) {
            auto m = m0;
            if (!manifestFilter.empty() && m.kind != manifestFilter) continue;
            if (!tagFilter.empty()) {
                bool hit = (m.category == tagFilter);
                for (const auto& t : m.tags)
                    if (t == tagFilter) {
                        hit = true;
                        break;
                    }
                if (!hit) continue;
            }
            if (!searchQuery.empty()) {
                bool hit = containsFold(m.name, searchQuery) || containsFold(m.summary, searchQuery) ||
                           containsFold(m.relPath, searchQuery) || containsFold(m.category, searchQuery);
                if (!hit) {
                    for (const auto& t : m.tags)
                        if (containsFold(t, searchQuery)) {
                            hit = true;
                            break;
                        }
                }
                if (!hit) continue;
            }
            manifests.push_back(std::move(m));
        }
        // Ownership tree: a manifest nested under another manifest's directory
        // belongs to that owner (nearest ancestor wins). Standalone = root.
        {
            auto dirOf = [](const catalog::ManifestEntry& e) {
                auto p = e.relPath.find_last_of('/');
                return p == std::string::npos ? std::string() : e.relPath.substr(0, p);
            };
            struct OwnerLink { std::string name, path; };
            std::map<std::string, OwnerLink> links;  // manifest path -> owner
            for (const auto& m : all) {
                std::string rd = dirOf(m);
                std::string bestPath, bestName, bestDir;
                for (const auto& o : all) {
                    if (o.path == m.path) continue;
                    if (o.manifestsRoot != m.manifestsRoot) continue;
                    std::string od = dirOf(o);
                    if (od.empty() || od == rd) continue;
                    if (rd.size() > od.size() && rd.compare(0, od.size(), od) == 0 &&
                        rd[od.size()] == '/') {
                        if (od.size() > bestDir.size()) {
                            bestDir = od;
                            bestPath = o.path;
                            bestName = o.name;
                        }
                    }
                }
                links[m.path] = {bestName, bestPath};
            }
            for (auto& m : all) {
                auto it = links.find(m.path);
                std::string key = normPath(m.path);
                if ((it == links.end() || it->second.name.empty()) && importOwners.count(key)) {
                    links[m.path] = {importOwners[key].first, importOwners[key].second};
                    it = links.find(m.path);
                }
                if (it != links.end() && !it->second.name.empty()) {
                    m.ownerName = it->second.name;
                    m.ownerPath = it->second.path;
                }
            }
            for (auto& m : manifests) {
                auto it = links.find(m.path);
                if (it != links.end() && !it->second.name.empty()) {
                    m.ownerName = it->second.name;
                    m.ownerPath = it->second.path;
                }
            }
            std::map<std::string, int> idxByPath;
            for (int i = 0; i < static_cast<int>(manifests.size()); ++i)
                idxByPath[manifests[i].path] = i;
            auto parentIdx = [&](int i) -> int {
                auto it = idxByPath.find(manifests[static_cast<size_t>(i)].ownerPath);
                return it == idxByPath.end() ? -1 : it->second;
            };
            if (manifestTree) {
                std::vector<std::vector<int>> kids(manifests.size());
                std::vector<int> roots;
                for (int i = 0; i < static_cast<int>(manifests.size()); ++i) {
                    int p = parentIdx(i);
                    if (p < 0 || p == i) roots.push_back(i);
                    else kids[static_cast<size_t>(p)].push_back(i);
                }
                auto lowerCopy = [](std::string s) {
                    for (char& c : s)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    return s;
                };
                auto byCatName = [&](int a, int b) {
                    const auto& ea = manifests[static_cast<size_t>(a)];
                    const auto& eb = manifests[static_cast<size_t>(b)];
                    int c = lowerCopy(ea.category).compare(lowerCopy(eb.category));
                    if (c != 0) return c < 0;
                    return lowerCopy(ea.name) < lowerCopy(eb.name);
                };
                auto byName = [&](int a, int b) {
                    return lowerCopy(manifests[static_cast<size_t>(a)].name) <
                           lowerCopy(manifests[static_cast<size_t>(b)].name);
                };
                std::sort(roots.begin(), roots.end(), byCatName);
                for (auto& list : kids) std::sort(list.begin(), list.end(), byName);
                std::vector<catalog::ManifestEntry> ordered;
                ordered.reserve(manifests.size());
                std::vector<char> seen(manifests.size(), 0);
                std::function<void(int, int)> visit = [&](int i, int d) {
                    if (i < 0 || i >= static_cast<int>(manifests.size()) || seen[(size_t)i]) return;
                    seen[(size_t)i] = 1;
                    auto e = manifests[(size_t)i];
                    e.depth = d;
                    ordered.push_back(std::move(e));
                    for (int c : kids[(size_t)i]) visit(c, d + 1);
                };
                for (int r : roots) visit(r, 0);
                for (int i = 0; i < static_cast<int>(manifests.size()); ++i)
                    if (!seen[(size_t)i]) visit(i, 0);
                manifests = std::move(ordered);
            } else {
                for (auto& m : manifests) m.depth = 0;
            }
        }
        if (!pendingManifestPath.empty()) {
            for (int i = 0; i < static_cast<int>(manifests.size()); ++i) {
                if (manifests[static_cast<size_t>(i)].path == pendingManifestPath) {
                    manifestIndex = i;
                    break;
                }
            }
            pendingManifestPath.clear();
        }
        if (manifests.empty())
            manifestIndex = 0;
        else
            manifestIndex =
                std::max(0, std::min(static_cast<int>(manifests.size()) - 1, manifestIndex));
    }

    void refreshManifests() {
        auto all = catalog::discoverManifests(manifestDir);
        catalog::seedManifestCache(manifestDir, all);
        auto agentsList = catalog::discoverAgents(manifestDir);
        applyManifestFilters(std::move(all), agentsList);
        agents = std::move(agentsList);
    }

    void refreshAgents() { refreshManifests(); }

    void refreshAll(bool globalScope = false) {
        refreshSessions(session::SessionManager(), globalScope);
        refreshManifests();
        refreshEvals();
    }

    // ── Evals page (evals/ tree) ─────────────────────────────────────────
    const EvalEntry* selectedEval() const {
        if (evalIndex < 0 || evalIndex >= static_cast<int>(evals.size())) return nullptr;
        return &evals[static_cast<size_t>(evalIndex)];
    }
    bool evalMatchesFilter(const EvalEntry& e) const {
        return evalFilter.empty() || e.kind == evalFilter;
    }
    int visibleEvalCount() const {
        int n = 0;
        for (const auto& e : evals)
            if (evalMatchesFilter(e)) ++n;
        return n;
    }
    void moveEval(int delta) {
        if (evals.empty()) { evalIndex = 0; return; }
        int n = static_cast<int>(evals.size());
        int i = evalIndex + (delta < 0 ? -1 : 1);
        while (i >= 0 && i < n && !evalMatchesFilter(evals[static_cast<size_t>(i)]))
            i += (delta < 0 ? -1 : 1);
        if (i < 0 || i >= n) return;
        evalIndex = i;
        evalPreviewScroll = 0;
        loadEvalPreview();
    }
    void setEvalFilter(const std::string& f) {
        evalFilter = f;
        evalPreviewScroll = 0;
        if (evals.empty()) { evalIndex = 0; evalPreview.clear(); return; }
        if (!evalMatchesFilter(evals[static_cast<size_t>(evalIndex)])) {
            for (int i = 0; i < static_cast<int>(evals.size()); ++i) {
                if (evalMatchesFilter(evals[static_cast<size_t>(i)])) {
                    evalIndex = i;
                    break;
                }
            }
        }
        loadEvalPreview();
    }
    void cycleEvalFilter() {
        static const std::vector<std::string> kFilters = {"", "case", "scenario",
                                                          "result", "script", "doc"};
        int idx = 0;
        for (int i = 0; i < static_cast<int>(kFilters.size()); ++i)
            if (kFilters[static_cast<size_t>(i)] == evalFilter) { idx = i; break; }
        setEvalFilter(kFilters[static_cast<size_t>((idx + 1) % kFilters.size())]);
    }
    void scrollEvalPreview(int delta) {
        evalPreviewScroll = std::max(0, std::min(100000, evalPreviewScroll + delta));
    }
    void loadEvalPreview() {
        evalPreview.clear();
        evalPreviewScroll = 0;
        const auto* e = selectedEval();
        if (!e) return;
        if (!e->preview.empty()) {
            evalPreview = e->preview;
            return;
        }
        if (e->path.empty()) return;
        std::ifstream f(e->path);
        if (!f) return;
        std::string out;
        out.reserve(4096);
        std::string line;
        int n = 0;
        while (std::getline(f, line) && n < 120 && out.size() < 5000) {
            out += line;
            out += '\n';
            ++n;
        }
        evalPreview = std::move(out);
    }
    void refreshEvals() {
        std::string keepId = pendingEvalId;
        if (keepId.empty()) {
            if (const auto* s = selectedEval()) keepId = s->id + "\x1f" + s->path;
        }
        pendingEvalId.clear();
        std::vector<EvalEntry> out;
        namespace fsx = std::filesystem;
        std::error_code ec;
        fsx::path root;
        auto tryRoot = [&](const fsx::path& p) {
            if (!root.empty()) return;
            std::error_code e2;
            if (fsx::is_directory(p / "evals", e2)) root = fsx::weakly_canonical(p / "evals", e2);
            else if (p.filename() == "evals" && fsx::is_directory(p, e2))
                root = fsx::weakly_canonical(p, e2);
        };
        tryRoot(fsx::current_path(ec));
        {
            fsx::path cur = fsx::current_path(ec);
            for (int i = 0; i < 6 && !cur.empty() && cur != cur.root_path(); ++i) {
                tryRoot(cur);
                if (fsx::exists(cur / ".git", ec)) { tryRoot(cur); break; }
                cur = cur.parent_path();
            }
        }
        if (!manifestDir.empty()) {
            fsx::path cur(manifestDir);
            if (fsx::is_regular_file(cur, ec)) cur = cur.parent_path();
            for (int i = 0; i < 10 && !cur.empty() && cur != cur.root_path(); ++i) {
                tryRoot(cur);
                cur = cur.parent_path();
            }
        }
        evalRoot = root.empty() ? std::string() : root.string();
        if (!root.empty()) {
            auto readFirstSummary = [](const fsx::path& p) {
                std::ifstream f(p);
                std::string line;
                while (std::getline(f, line)) {
                    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                    if (line.empty() || line[0] == '#' || line[0] == '-' || line[0] == '=') continue;
                    size_t a = line.find_first_not_of(" \t>#*\"'");
                    if (a == std::string::npos) continue;
                    line = line.substr(a);
                    if (line.rfind("//", 0) == 0 || line.rfind("#", 0) == 0) continue;
                    if (line.size() > 120) line = line.substr(0, 117) + "…";
                    return line;
                }
                return std::string();
            };
            // cases.json — live headless eval cases
            fsx::path casesPath = root / "cases.json";
            if (fsx::is_regular_file(casesPath, ec)) {
                std::ifstream cf(casesPath);
                Json::Value rootJson;
                Json::CharReaderBuilder rb;
                std::string errs;
                if (Json::parseFromStream(rb, cf, &rootJson, &errs) &&
                    rootJson.isObject() && rootJson["cases"].isArray()) {
                    for (const auto& c : rootJson["cases"]) {
                        EvalEntry e;
                        e.kind = rootJson.get("$comment", "").isString() ? "case" : "case";
                        e.kind = "case";
                        e.id = c.get("id", "case").asString();
                        e.title = e.id;
                        e.path = casesPath.string();
                        e.relPath = "cases.json";
                        e.summary = c.get("why", "").asString();
                        e.status = "live case";
                        {
                            std::ostringstream pv;
                            pv << "id: " << e.id << "\n";
                            if (c.isMember("why"))
                                pv << "why: " << c["why"].asString() << "\n";
                            if (c.isMember("prompt"))
                                pv << "prompt: " << c["prompt"].asString() << "\n";
                            auto emitList = [&](const char* key) {
                                if (!c.isMember(key) || !c[key].isArray()) return;
                                pv << key << ":";
                                for (const auto& v : c[key])
                                    pv << (v.isString() ? ("\n  - " + v.asString())
                                                        : ("\n  - " + v.toStyledString()));
                                pv << "\n";
                            };
                            emitList("expect");
                            emitList("forbid");
                            e.preview = pv.str();
                        }
                        std::error_code be;
                        e.bytes = fsx::file_size(casesPath, be);
                        out.push_back(std::move(e));
                    }
                }
            }
            // scenarios/*/scenario.yml (optional)
            fsx::path scenRoot = root / "scenarios";
            if (fsx::is_directory(scenRoot, ec)) {
                for (auto& ent : fsx::directory_iterator(scenRoot, ec)) {
                    if (!ent.is_directory()) continue;
                    fsx::path sy = ent.path() / "scenario.yml";
                    if (!fsx::is_regular_file(sy, ec)) continue;
                    EvalEntry e;
                    e.kind = "scenario";
                    e.id = ent.path().filename().string();
                    e.title = e.id;
                    e.path = sy.string();
                    e.relPath = "scenarios/" + e.id + "/scenario.yml";
                    e.summary = readFirstSummary(sy);
                    e.status = "scenario";
                    e.bytes = fsx::file_size(sy, ec);
                    out.push_back(std::move(e));
                }
            }
            // results/*
            fsx::path resRoot = root / "results";
            if (fsx::is_directory(resRoot, ec)) {
                for (auto& ent : fsx::directory_iterator(resRoot, ec)) {
                    if (!ent.is_regular_file()) continue;
                    EvalEntry e;
                    e.kind = "result";
                    e.id = ent.path().filename().string();
                    e.title = ent.path().stem().string();
                    e.path = ent.path().string();
                    e.relPath = "results/" + e.id;
                    e.summary = readFirstSummary(ent.path());
                    e.status = "result";
                    e.bytes = fsx::file_size(ent.path(), ec);
                    out.push_back(std::move(e));
                }
            }
            // top-level scripts/docs
            for (auto& ent : fsx::directory_iterator(root, ec)) {
                if (!ent.is_regular_file()) continue;
                const std::string fn = ent.path().filename().string();
                if (fn == "cases.json" || fn.rfind("runs", 0) == 0) continue;
                const bool py = fn.size() > 3 && fn.substr(fn.size() - 3) == ".py";
                const bool sh = fn.size() > 3 && fn.substr(fn.size() - 3) == ".sh";
                const bool md = fn.size() > 3 && fn.substr(fn.size() - 3) == ".md";
                if (!py && !sh && !md) continue;
                EvalEntry e;
                e.kind = md ? "doc" : "script";
                e.id = fn;
                e.title = fn;
                e.path = ent.path().string();
                e.relPath = fn;
                e.summary = readFirstSummary(ent.path());
                e.status = md ? "doc" : "script";
                e.bytes = fsx::file_size(ent.path(), ec);
                out.push_back(std::move(e));
            }
        }
        auto rank = [](const std::string& k) {
            if (k == "scenario") return 0;
            if (k == "case") return 1;
            if (k == "result") return 2;
            if (k == "script") return 3;
            return 4;
        };
        std::stable_sort(out.begin(), out.end(), [&](const EvalEntry& a, const EvalEntry& b) {
            int ra = rank(a.kind), rb = rank(b.kind);
            if (ra != rb) return ra < rb;
            return a.title < b.title;
        });
        evals = std::move(out);
        evalIndex = 0;
        if (!keepId.empty()) {
            for (int i = 0; i < static_cast<int>(evals.size()); ++i) {
                const std::string key = evals[static_cast<size_t>(i)].id + "\x1f" +
                                        evals[static_cast<size_t>(i)].path;
                if (key == keepId || evals[static_cast<size_t>(i)].id == keepId) {
                    evalIndex = i;
                    break;
                }
            }
        }
        if (!evals.empty() && !evalMatchesFilter(evals[static_cast<size_t>(evalIndex)])) {
            for (int i = 0; i < static_cast<int>(evals.size()); ++i) {
                if (evalMatchesFilter(evals[static_cast<size_t>(i)])) {
                    evalIndex = i;
                    break;
                }
            }
        }
        loadEvalPreview();
    }

    void setKindFilter(const std::string& kind) {
        manifestFilter = kind;
        refreshManifests();
    }

    // Cycle kind facet forward.
    void cycleManifestFilter() {
        const auto& facets = kindFacets();
        int idx = 0;
        for (int i = 0; i < static_cast<int>(facets.size()); ++i)
            if (facets[static_cast<size_t>(i)] == manifestFilter) {
                idx = i;
                break;
            }
        setKindFilter(facets[static_cast<size_t>((idx + 1) % facets.size())]);
    }

    // Digit 1..9 → kind facet (1=agent). 0 clears.
    bool applyKindDigit(int digit) {
        if (digit == 0) {
            setKindFilter("");
            return true;
        }
        const auto& facets = kindFacets();
        // facets[0] is "", so digit 1 → facets[1]
        if (digit < 1 || digit >= static_cast<int>(facets.size())) return false;
        setKindFilter(facets[static_cast<size_t>(digit)]);
        return true;
    }

    void cycleTagFilter() {
        auto all = catalog::discoverManifests(manifestDir);
        std::vector<std::string> tags;
        auto add = [&](const std::string& t) {
            if (t.empty()) return;
            if (std::find(tags.begin(), tags.end(), t) == tags.end()) tags.push_back(t);
        };
        add("");
        for (const auto& m : all) {
            add(m.category);
            for (const auto& t : m.tags) {
                if (t == m.kind || t == "launchable" || t == "prod") continue;
                add(t);
            }
        }
        if (tags.size() > 20) tags.resize(20);
        int idx = 0;
        for (int i = 0; i < static_cast<int>(tags.size()); ++i)
            if (tags[static_cast<size_t>(i)] == tagFilter) {
                idx = i;
                break;
            }
        tagFilter = tags[static_cast<size_t>((idx + 1) % tags.size())];
        refreshManifests();
    }

    bool isManifestsSection() const { return section == DashboardSection::Manifests; }
    const session::SessionManager::SessionInfo* selectedSession() const {
        if (sessionIndex < 0 || sessionIndex >= static_cast<int>(sessions.size())) return nullptr;
        return &sessions[static_cast<size_t>(sessionIndex)];
    }

    bool isSessionActive(const std::string& id, const std::string& activeSessionId) const {
        return !id.empty() && id == activeSessionId;
    }

    const catalog::ManifestEntry* selectedManifest() const {
        if (manifestIndex < 0 || manifestIndex >= static_cast<int>(manifests.size()))
            return nullptr;
        return &manifests[static_cast<size_t>(manifestIndex)];
    }

    const catalog::AgentEntry* selectedAgent() const {
        if (const auto* m = selectedManifest()) {
            if (m->kind == "agent") {
                for (const auto& a : agents)
                    if (a.manifestPath == m->path) return &a;
            }
        }
        return nullptr;
    }
};

inline const char* dashboardSectionName(DashboardSection section) {
    switch (section) {
        case DashboardSection::Home: return "Home";
        case DashboardSection::Sessions: return "Sessions";
        case DashboardSection::Manifests: return "Manifests";
        case DashboardSection::Tools: return "Tools";
        case DashboardSection::Relics: return "Relics";
        case DashboardSection::Feeds: return "Feeds";
        case DashboardSection::Workflows: return "Workflows";
        case DashboardSection::Evals: return "Evals";
        case DashboardSection::Settings: return "Settings";
    }
    return "Home";
}

}  // namespace leviathan::ui::model
