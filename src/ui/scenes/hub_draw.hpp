#pragma once
#include <chrono>
#include <cstdio>
#include <cstdlib>
// Hub dashboard draw panels — out-of-line MainScene methods (hub peel).
// Included at the bottom of main_scene.hpp after MainScene is complete.

#include "src/ui/model/settings_table.hpp"
#include "src/ui/model/settings_page_model.hpp"
#include "src/ui/chat/chat_footer.hpp"
#include <algorithm>
#include <string>
#include <unistd.h>
#include <thread>
#include <vector>

#include "src/ui/components/workflow_stage.hpp"
#include "src/ui/scenes/chat_metrics.hpp"
#include "src/core/cost.hpp"
#include "src/relics/reliquary.hpp"

namespace leviathan::ui::scenes {

// Selection animation: returns 0..1 ease since the selection key changed.
// Key encodes section+index so any list move restarts the highlight ease.
inline float selAnimTFor(const model::DashboardState& dashIn, int key) {
    // Anim clock is render state; updated through the const ref on purpose.
    auto& dash = const_cast<model::DashboardState&>(dashIn);
    const int64_t now = model::DashboardState::nowMs();
    if (key != dash.selAnimKey) {
        dash.selAnimKey = key;
        dash.selAnimStartMs = now;
    }
    float t = static_cast<float>(now - dash.selAnimStartMs) / 120.f;
    return std::max(0.f, std::min(1.f, t));
}

// Scoped draw probe. LEVIATHAN_FRAME_LOG makes every block >= 2ms append its
// own cost line, so a slow page can be attributed to a specific sub-draw
// instead of guessed at. No-op with the variable unset.
namespace detail {
inline const char* probeLogPath() { return std::getenv("LEVIATHAN_FRAME_LOG"); }
struct ScopedProbe {
    const char* name;
    std::chrono::steady_clock::time_point t0;
    explicit ScopedProbe(const char* n)
        : name(n), t0(std::chrono::steady_clock::now()) {}
    ~ScopedProbe() {
        const char* path = probeLogPath();
        if (!path) return;
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
        static const long long minUs = [] { const char* e = std::getenv("LEVIATHAN_PROBE_US"); return e ? std::atoll(e) : 2000LL; }();
        if (us < minUs) return;
        if (FILE* f = std::fopen(path, "a")) {
            std::fprintf(f, "    probe %-22s %lld us%c", name,
                         static_cast<long long>(us), 10);
            std::fclose(f);
        }
    }
};
}  // namespace detail

// One row, no box: where you are and what it is doing on the left, who answers
// on the right. Edit prompts, errors and the search box take over the left.
inline void MainScene::drawAppBar(inkcell::Surface& surface, const layout::HubFrame& frame) const {
    const inkcell::Rect bar = frame.bar;
    detail::ScopedProbe probe("appbar");
    const auto& dash = model_->dashboard;
    const bool home = dash.section == model::DashboardSection::Home;

    std::string right = nonempty(model_->agentModel, nonempty(cfg_.model, "no model"));
    if (model_->uiDevMode) right += "   " + std::to_string(model_->devFrameMs) + "ms";
    int lim = bar.right();
    if (bar.w >= 44) {
        lim = theme::inkRight(surface, bar.right(), bar.y, right, theme::dim(), bar.x + 24) - 2;
        lim = theme::inkRight(surface, lim, bar.y, activeName(), theme::muted(), bar.x + 24) - 2;
        if (model_->running)
            lim = theme::inkRight(surface, lim, bar.y, homeui::spin(model::DashboardState::nowMs()),
                                  theme::green(), bar.x + 24) - 2;
    }

    const bool mark = home && dash.homeStyle == static_cast<int>(homeui::HomeStyle::Bridge) &&
                      homeui::bridgeShowsMark(frame.content.w, frame.content.h, gfx::pixelTextWidth(homeui::kMark));
    int x = bar.x;
    if (!mark)
        x = theme::inkFit(surface, x, bar.y, lim - x,
                          home ? homeui::kMark : model::sectionDisplayName(dash.section), theme::bright()) + 2;
    std::string sub;
    auto st = theme::muted();
    if (dash.manifestImportMode) {
        sub = "import from " + dash.manifestImportBuffer + "█   ↵ import   esc cancel";
        st = theme::text();
    } else if (!model_->launchError.empty()) {
        sub = model_->launchError;
        st = theme::red();
    } else if (dash.searchMode || !dash.searchQuery.empty()) {
        sub = "/" + dash.searchQuery + (dash.searchMode ? "█" : "") + "   esc clears";
        st = theme::text();
    } else if (!dash.notice.empty()) {
        sub = dash.notice;
    } else if (home) {
        static const std::string cwd = [] {
            std::error_code ec;
            std::string p = std::filesystem::current_path(ec).string();
            const char* h = std::getenv("HOME");
            if (h && h[0] && p.rfind(h, 0) == 0) p = "~" + p.substr(std::string(h).size());
            return p;
        }();
        sub = cwd;
    }
    theme::inkFit(surface, x, bar.y, lim - x - 1, sub, st);
}

// The keys worth knowing on this page, most useful first.
inline std::vector<components::KeyHint> MainScene::pageHints() const {
    using S = model::DashboardSection;
    const auto& d = model_->dashboard;
    switch (d.section) {
        case S::Home:
            if (d.homePrompt) return {{"↵", "send"}, {"esc", "keep the draft"}, {"^U", "clear"}};
            if (model_->running) return {{"c", "open chat"}, {"i", "steer"}, {"x", "stop"}, {"j/k", "move"}};
            return {{"i", "ask"}, {"↵", "open"}, {"r", "resume last"}, {"j/k", "move"}, {"H", "layout"}, {"^P", "commands"}};
        case S::Sessions:
            return {{"↵", "resume"}, {"n", "new"}, {"/", "search"}, {"r", "rename"}, {"f", "fork"}, {"t", "tree"},
                    {"*", "star"}, {"d", "delete"}, {"V", "archive"}, {"y", "copy id"}};
        case S::Manifests:
            return {{"↵", "open"}, {"/", "search"}, {"0-9", "kind"}, {"I", "inspect"}, {"v", "tree"}, {"e", "export"},
                    {"i", "import"}, {"d", "archive"}};
        case S::Tools:
        case S::Feeds:
            return {{"↵", "open"}, {"/", "search"}, {"I", "inspect"}, {"v", "tree"}, {"e", "export"}, {"i", "import"}, {"d", "archive"}};
        case S::Relics:
            return {{"↵", "open"}, {"p", "probe"}, {"I", "inspect"}, {"v", "tree"}, {"e", "export"}, {"d", "archive"}};
        case S::Workflows:
            return {{"r", "run"}, {"↵", "open"}, {"x", "stop"}, {"I", "inspect"}, {"j/k", "move"}};
        case S::Evals:
            return {{"↵", "reload"}, {"f", "filter"}, {"PgDn", "scroll"}, {"y", "copy path"}, {"r", "refresh"}};
        case S::Settings:
            return {{"↵", "change"}, {"←/→", "cycle"}, {"j/k", "move"}, {"/", "search"}};
    }
    return {};
}

inline void MainScene::drawContent(inkcell::Surface& surface, inkcell::Rect frame) const {
    if (model_->manifestDebugOpen) {
        drawManifestDebug(surface, frame);
        return;
    }
    if (model_->gitGraphOpen) {
        drawGitGraph(surface, frame);
        return;
    }
    if (model_->sessionTreeOpen) {
        drawSessionTree(surface, frame);
        return;
    }
    switch (model_->dashboard.section) {
        case model::DashboardSection::Home: drawHome(surface, frame); break;
        case model::DashboardSection::Sessions: drawSessions(surface, frame); break;
        case model::DashboardSection::Manifests: drawManifests(surface, frame); break;
        case model::DashboardSection::Tools: drawTools(surface, frame); break;
        case model::DashboardSection::Relics: drawRelics(surface, frame); break;
        case model::DashboardSection::Feeds: drawFeeds(surface, frame); break;
        case model::DashboardSection::Workflows: drawWorkflows(surface, frame); break;
        case model::DashboardSection::Evals: drawEvals(surface, frame); break;
        case model::DashboardSection::Settings: drawSettings(surface, frame); break;
    }
}

inline void MainScene::drawManifestDebug(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("manifest.debug");
    surface.fill(frame, " ", theme::panel_bg());
    const int width = std::max(10, frame.w);
    int y = frame.y;
    surface.text({frame.x, y}, inkcell::text::truncate(model_->manifestDebugTitle, width - 12),
                 theme::bright());
    surface.text({frame.right() - 11, y}, "MANIFEST DBG", theme::dim());
    ++y;
    if (y < frame.bottom()) {
        surface.fill({frame.x, y, frame.w, 1}, " ", theme::panel_2());
        surface.text({frame.x, y},
                     inkcell::text::truncate(model_->manifestDebugPath, width), theme::dim());
        ++y;
    }
    if (y < frame.bottom()) {
        surface.fill({frame.x, y, frame.w, 1}, " ", theme::panel_2());
        ++y;
    }
    const int footerH = 1;
    const int bodyH = std::max(1, frame.bottom() - y - footerH);
    const int total = static_cast<int>(model_->manifestDebugLines.size());
    const int maxScroll = std::max(0, total - bodyH);
    model_->manifestDebugMaxScroll = maxScroll;
    int scroll = model_->manifestDebugScroll;
    if (scroll < 0) scroll = 0;
    if (scroll > maxScroll) scroll = maxScroll;
    model_->manifestDebugScroll = scroll;
    for (int row = 0; row < bodyH; ++row) {
        const int idx = scroll + row;
        if (idx >= total) break;
        const std::string& line = model_->manifestDebugLines[static_cast<size_t>(idx)];
        bool header = line.rfind("── ", 0) == 0;
        bool okLine = line.find("  ✓ ") == 0;
        bool warnLine = line.find("  ⚠ ") == 0;
        bool errLine = line.find("  ✗ ") == 0;
        auto st = header ? theme::bright() : (errLine ? theme::red()
                     : warnLine ? theme::amber()
                     : okLine ? theme::green() : theme::dim());
        if (header) {
            surface.fill({frame.x, y + row, frame.w, 1}, " ", theme::panel_2());
            surface.text({frame.x, y + row},
                         inkcell::text::truncate(line, width), st);
        } else {
            surface.text({frame.x, y + row},
                         inkcell::text::truncate(line, width), st);
        }
    }
    const int fy = y + bodyH;
    if (fy < frame.bottom()) {
        surface.fill({frame.x, fy, frame.w, 1}, " ", theme::panel_2());
        std::string foot = "j/k scroll · PgUp/PgDn page · g/G ends · y yank report · r refresh · Esc/I close";
        if (total > bodyH)
            foot += "  [" + std::to_string(scroll) + "/" + std::to_string(maxScroll) + "]";
        if (!model_->manifestDebugFlash.empty()) foot += "  ·  " + model_->manifestDebugFlash;
        surface.text({frame.x, fy}, inkcell::text::truncate(foot, width), theme::dim());
    }
}

inline void MainScene::drawGitGraph(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("git.graph");
    surface.fill(frame, " ", theme::panel_bg());
    const int width = std::max(10, frame.w);
    int y = frame.y;
    surface.text({frame.x, y}, "GIT GRAPH  ·  read-only repository view", theme::bright());
    surface.text({frame.right() - 9, y}, "CTRL-G", theme::dim());
    ++y;
    surface.fill({frame.x, y, frame.w, 1}, " ", theme::panel_2());
    ++y;
    const int footerH = 1;
    const int bodyH = std::max(1, frame.bottom() - y - footerH);
    const int total = static_cast<int>(model_->gitGraphLines.size());
    const int maxScroll = std::max(0, total - bodyH);
    model_->gitGraphMaxScroll = maxScroll;
    int scroll = model_->gitGraphScroll;
    if (scroll < 0) scroll = 0;
    if (scroll > maxScroll) scroll = maxScroll;
    model_->gitGraphScroll = scroll;
    for (int row = 0; row < bodyH; ++row) {
        const int idx = scroll + row;
        if (idx >= total) break;
        const std::string& line = model_->gitGraphLines[static_cast<size_t>(idx)];
        bool section = line.rfind("── ", 0) == 0;
        auto st = section ? theme::bright() : theme::text();
        if (!section) {
            if (line.find("✗") != std::string::npos || line.find(" D ") == 0)
                st = theme::red();
            else if (line.find(" M ") != std::string::npos || line.find("??") != std::string::npos ||
                     line.find("✎") != std::string::npos)
                st = theme::amber();
            else if (line.find("  * ") != std::string::npos ||
                     line.find("HEAD") != std::string::npos)
                st = theme::green();
            else if (line.size() > 4 && (line[0] == ' ' && (line[1] == '*' || line[1] == '|')))
                st = theme::cyan();
        }
        if (section) {
            surface.fill({frame.x, y + row, frame.w, 1}, " ", theme::panel_2());
            surface.text({frame.x, y + row}, inkcell::text::truncate(line, width), st);
        } else {
            surface.text({frame.x, y + row}, inkcell::text::truncate(line, width), st);
        }
    }
    const int fy = y + bodyH;
    if (fy < frame.bottom()) {
        surface.fill({frame.x, fy, frame.w, 1}, " ", theme::panel_2());
        std::string foot = "j/k scroll · PgUp/PgDn page · g/G ends · y yank report · r refresh · Esc/Ctrl-G close";
        if (total > bodyH)
            foot += "  [" + std::to_string(scroll) + "/" + std::to_string(maxScroll) + "]";
        if (!model_->gitGraphFlash.empty()) foot += "  ·  " + model_->gitGraphFlash;
        surface.text({frame.x, fy}, inkcell::text::truncate(foot, width), theme::dim());
    }
}

inline void MainScene::drawSessionTree(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("sessions.tree");
    surface.fill(frame, " ", theme::panel_bg());
    const int width = std::max(10, frame.w);
    int y = frame.y;
    surface.text({frame.x, y}, "SESSION TREE  ·  forks / subagents (J/K lineage)", theme::bright());
    surface.text({frame.right() - 7, y}, "SESSIONS", theme::dim());
    ++y;
    surface.fill({frame.x, y, frame.w, 1}, " ", theme::panel_2());
    ++y;
    const int footerH = 1;
    const int bodyH = std::max(1, frame.bottom() - y - footerH);
    const int total = static_cast<int>(model_->sessionTreeLines.size());
    const int maxScroll = std::max(0, total - bodyH);
    int sel = model_->sessionTreeSel;
    if (sel < 0) sel = 0;
    if (sel >= total) sel = std::max(0, total - 1);
    model_->sessionTreeSel = sel;
    int scroll = model_->sessionTreeScroll;
    if (sel < scroll) scroll = sel;
    if (sel >= scroll + bodyH) scroll = sel - bodyH + 1;
    if (scroll < 0) scroll = 0;
    if (scroll > maxScroll) scroll = maxScroll;
    model_->sessionTreeScroll = scroll;
    for (int row = 0; row < bodyH; ++row) {
        const int idx = scroll + row;
        if (idx >= total) break;
        const bool isSel = idx == sel;
        if (isSel)
            surface.fill({frame.x, y + row, frame.w, 1}, " ", theme::panel_3());
        const std::string& line = model_->sessionTreeLines[static_cast<size_t>(idx)];
        std::string text = std::string(isSel ? "▌ " : "  ") + line;
        surface.text({frame.x, y + row}, inkcell::text::truncate(text, width),
                     isSel ? theme::bright()
                           : (line.find("● ") != std::string::npos ? theme::green()
                                                                   : theme::text()));
    }
    const int fy = y + bodyH;
    if (fy < frame.bottom()) {
        surface.fill({frame.x, fy, frame.w, 1}, " ", theme::panel_2());
        std::string foot = "j/k select · Enter resume · y yank id · r refresh · Esc/q/t close";
        if (total > bodyH)
            foot += "  [" + std::to_string(sel + 1) + "/" + std::to_string(total) + "]";
        if (!model_->sessionTreeFlash.empty()) foot += "  ·  " + model_->sessionTreeFlash;
        surface.text({frame.x, fy}, inkcell::text::truncate(foot, width), theme::dim());
    }
}

inline void MainScene::sectionHead(inkcell::Surface& surface, inkcell::Rect frame, const std::string& title,
                 const std::string& /*subtitle*/) const {
    // No static legends — keys live in the dynamic ? help sheet.
    surface.text({frame.x, frame.y}, title, theme::bright());
    const std::string hint = "? keys";
    const int hw = inkcell::text::display_width(hint);
    if (frame.w > hw + 6)
        surface.text({frame.right() - hw, frame.y}, hint, theme::dim());
}

inline void MainScene::metricTile(inkcell::Surface& surface, inkcell::Rect r, const std::string& label,
                const std::string& value, inkcell::Style valueSt) const {
    // Borderless tile — no ─ box chrome
    surface.fill(r, " ", theme::panel_2());
    surface.text({r.x + 2, r.y + 1}, inkcell::text::truncate(label, r.w - 4), theme::dim());
    surface.text({r.x + 2, r.y + 2}, inkcell::text::truncate(value, r.w - 4), valueSt);
}

inline void MainScene::drawHome(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("home.page");
    auto& dash = model_->dashboard;
    homeui::HomeSnap S;
    S.d = &dash;
    S.now = model::DashboardState::nowMs();
    S.wall = std::time(nullptr);
    S.seconds = gfx::nowSeconds();
    S.focus = dash.focus == model::DashboardFocus::Content;
    S.cursor = dash.homeCursor;
    S.ease = selAnimTFor(dash, dash.homeCursor);
    S.agent = activeName();
    S.model = nonempty(model_->agentModel, cfg_.model);
    S.activeId = model_->activeSessionId;
    S.recents = homeui::recentIdx(dash, S.activeId);
    S.wf = model_->workflowRun.snapshot();
    S.typing = dash.homePrompt;
    S.draft = model_->composer.value;
    S.draftCursor = model_->composer.cursor;
    for (const char* k : {"agent", "tool", "workflow", "feed", "relic", "skill", "prompt", "harness", "command"}) {
        const auto it = dash.kindCountsCache.find(k);
        if (it != dash.kindCountsCache.end() && it->second > 0) S.kinds.emplace_back(k, it->second);
    }
    if (const Agent* a = model_->rootAgent) {
        const auto& c = a->config();
        S.wired = true;
        S.cost = a->sessionCostUsd();
        S.promptTokens = a->sessionPromptTokens();
        S.cachedTokens = a->sessionCachedTokens();
        S.ctxUsed = S.promptTokens > 0 || model_->running ? a->estimatedPromptTokens() : 0;
        // Same precedence as the chat footer: provider window, then manifest.
        S.ctxMax = providers::providerKnownContextWindow(c.provider, c.model);
        if (c.trim.modelContextTokens > 0) S.ctxMax = c.trim.modelContextTokens;
        S.ctxMax = std::max(S.ctxMax, c.compaction.modelContextTokens);
        if (S.ctxMax <= 0) S.ctxMax = metrics::kFallbackCtxWindow;
        S.step = a->liveIteration() > 0 ? a->liveIteration() : a->lastIteration();
        S.steps = c.iterationCap;
        if (model_->running) {
            const int stallMs = c.streamStallTimeoutSec > 0 ? c.streamStallTimeoutSec * 1000 : 45000;
            const int64_t beat = model_->lastTokenMs > 0 ? model_->lastTokenMs : model_->turnStartMs;
            S.quietMs = beat > 0 ? S.now - beat : 0;
            S.stalled = S.quietMs > stallMs;
        }
    }
    if (model_->running) {
        S.live = true;
        S.status = model_->status;
        S.turnMs = model_->turnStartMs > 0 ? S.now - model_->turnStartMs : 0;
        S.pending = model_->pendingOps;
        for (auto it = model_->rootRows.rbegin(); it != model_->rootRows.rend(); ++it)
            if (it->kind == TimelineKind::User) { S.asked = it->body; break; }
    }
    homeui::drawHomePage(surface, frame, static_cast<homeui::HomeStyle>(dash.homeStyle), S, dash.hubEntryT());
    // The preview lands from a worker; ask for the frame that shows it.
    if (homeui::previewCache().busy()) dash.selAnimStartMs = S.now - 60;
}


inline void MainScene::drawSessions(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("sessions.page");
    const auto& dash = model_->dashboard;
    const std::string& liveId = model_->activeSessionId;
    const bool liveTurn = model_->running;

    // ── Composition ───────────────────────────────────────────────────────
    // Three tiers instead of one layout squeezed three ways:
    //   wide   (>=96) list + a real detail pane side by side
    //   medium (64..95) list full width + a compact detail footer
    //   narrow (<64) one line per session, no columns, no detail
    enum class Tier { Wide, Medium, Narrow };
    const Tier tier = frame.w >= 120 ? Tier::Wide
                    : frame.w >= 64 ? Tier::Medium
                                    : Tier::Narrow;
    const bool showColumns = tier != Tier::Narrow;

    // ── Header ────────────────────────────────────────────────────────────
    surface.text({frame.x, frame.y}, "SESSIONS", theme::bright());
    {
        int onDisk = 0, armed = 0;
        for (const auto& s : dash.sessions)
            if (s.id == dash.armedSessionId && s.turnCount == 0) ++armed;
            else ++onDisk;
        std::string stat = "  " + std::to_string(onDisk) + " on disk";
        if (armed > 0) stat += "  \u00b7  " + std::to_string(armed) + " armed";
        if (!dash.showSubSessions) stat += "  \u00b7  subs hidden (u)";
        if (!liveId.empty()) stat += liveTurn ? "  \u00b7  1 live" : "  \u00b7  1 open";
        if (dash.showArchivedSessions) stat += "  \u00b7  ARCHIVED VIEW (V restores, v back)";
        surface.text({frame.x + 9, frame.y},
                     inkcell::text::truncate(stat, frame.w - 9), theme::italic_dim());
        // Compact key hint row (row 1 is otherwise unused); full registry in ?.
        surface.text({frame.x, frame.y + 1},
                     inkcell::text::truncate(
                         "j/k move · Enter resume · n new · r rename · i describe · f fork · "
                         "V archive/restore · v archived · d delete · y yank · / search · ? help",
                         frame.w),
                     theme::dim());
    }

    int y = frame.y + 2;
    if (dash.sessions.empty()) {
        surface.text({frame.x, y++}, "No sessions yet.", theme::text());
        surface.text({frame.x, y++}, "  n    start one \u2014 it arms here until the first turn",
                     theme::muted());
        surface.text({frame.x, y++}, "  a    browse agents to launch", theme::muted());
        return;
    }

    // ── Ordering: live first, then most recently touched; sub-agent
    //    sessions nest directly under their parent (indented), never
    //    interleaved by recency. Orphans (parent gone) trail at the end.
    std::vector<int> roots;
    std::vector<int> orphans;
    for (int i = 0; i < static_cast<int>(dash.sessions.size()); ++i) {
        const auto& s = dash.sessions[static_cast<size_t>(i)];
        if (!s.isSubagent() && !s.isFork()) roots.push_back(i);
    }
    auto byLiveRecency = [&](int a, int b) {
        const auto& sa = dash.sessions[static_cast<size_t>(a)];
        const auto& sb = dash.sessions[static_cast<size_t>(b)];
        const bool la = !liveId.empty() && sa.id == liveId;
        const bool lb = !liveId.empty() && sb.id == liveId;
        if (la != lb) return la;
        const bool fa = dash.favoriteSessionIds.count(sa.id);
        const bool fb = dash.favoriteSessionIds.count(sb.id);
        if (fa != fb) return fa;
        return sa.updated > sb.updated;
    };
    std::stable_sort(roots.begin(), roots.end(), byLiveRecency);
    std::vector<int> order;
    order.reserve(dash.sessions.size());
    std::vector<char> placed(dash.sessions.size(), 0);
    for (int ri : roots) {
        order.push_back(ri);
        placed[static_cast<size_t>(ri)] = 1;
        std::vector<int> kids;
        const std::string pid = dash.sessions[static_cast<size_t>(ri)].id;
        for (int i = 0; i < static_cast<int>(dash.sessions.size()); ++i) {
            const auto& s = dash.sessions[static_cast<size_t>(i)];
            if (s.isSubagent() && s.parentId == pid) kids.push_back(i);
            else if (s.isFork() && s.forkedFrom == pid) kids.push_back(i);
        }
        std::stable_sort(kids.begin(), kids.end(), byLiveRecency);
        for (int ki : kids) { order.push_back(ki); placed[static_cast<size_t>(ki)] = 1; }
    }
    for (int i = 0; i < static_cast<int>(dash.sessions.size()); ++i)
        if (!placed[static_cast<size_t>(i)]) orphans.push_back(i);
    std::stable_sort(orphans.begin(), orphans.end(), byLiveRecency);
    for (int oi : orphans) order.push_back(oi);
    // ── Geometry ──────────────────────────────────────────────────────────
    const int detailW = tier == Tier::Wide ? std::min(56, std::max(30, frame.w / 3)) : 0;
    const int listW = frame.w - detailW - (detailW > 0 ? 2 : 0);
    const int footerRow = frame.bottom() - 1;
    const int listBottom = (tier == Tier::Medium) ? frame.bottom() - 4 : footerRow;

    const int caretW = 1;
    const int dotW = 2;
    const int agentW = showColumns ? (tier == Tier::Wide ? 9 : 9) : 0;
    const int turnsW = showColumns ? 5 : 0;
    const int whenW = showColumns ? 9 : 0;
    const bool showId = (tier == Tier::Wide);
    const int idW = showId ? std::min(29, std::max(18, listW / 4)) : 0;
    const int xDot = frame.x + caretW;
    const int xAgent = xDot + dotW;
    const int xTitle = xAgent + agentW + (agentW ? 1 : 0);
    const int xWhen = frame.x + listW - whenW;
    const int xTurns = xWhen - turnsW - 1;
    const int xId = showId ? (xTurns - idW - 1) : xTurns;
    const int titleW = std::max(10, (showId ? xId : xTurns) - xTitle - 1);

    if (showColumns && y < listBottom) {
        const auto head = theme::dim();
        surface.text({xAgent, y}, "AGENT", head);
        surface.text({xTitle, y}, "TITLE", head);
        if (showId) surface.text({xId, y}, "SESSION ID", head);
        surface.text({xTurns, y}, "TURNS", head);
        surface.text({xWhen, y}, "UPDATED", head);
        ++y;
    }

    // ── Scroll window ─────────────────────────────────────────────────────
    int selPos = 0;
    for (int i = 0; i < static_cast<int>(order.size()); ++i)
        if (order[static_cast<size_t>(i)] == dash.sessionIndex) { selPos = i; break; }
    const int visible = std::max(1, listBottom - y);
    int start = std::max(0, std::min(selPos - visible / 2,
                                     static_cast<int>(order.size()) - visible));
    if (start < 0) start = 0;

    // ── List ──────────────────────────────────────────────────────────────
    const auto* sel = dash.selectedSession();
    for (int row = start; row < static_cast<int>(order.size()) && y < listBottom; ++row) {
        const int i = order[static_cast<size_t>(row)];
        const auto& s = dash.sessions[static_cast<size_t>(i)];
        const bool selected = i == dash.sessionIndex;
        const bool active = !liveId.empty() && s.id == liveId;
        const bool armedRow = s.id == dash.armedSessionId && s.turnCount == 0;

        auto rowBg = active ? theme::panel_2() : theme::panel_bg();
        if (selected) {
            float t = selAnimTFor(dash, static_cast<int>(dash.section) * 1000000 + dash.sessionIndex);
            auto mixc = [](inkcell::Color a, inkcell::Color b, float tt) {
                auto m = [&](int x, int y) { return static_cast<int>(std::lround(x + (y - x) * tt)); };
                return inkcell::Color::rgb((uint8_t)m(a.r, b.r), (uint8_t)m(a.g, b.g), (uint8_t)m(a.b, b.b));
            };
            rowBg = theme::panel_3().with_bg(mixc(theme::panel_bg().bg, theme::panel_3().bg, t));
        }
        surface.fill({frame.x, y, listW, 1}, " ", rowBg);
        if (selected) surface.text({frame.x, y}, "\u258c", theme::cyan().with_bg(rowBg.bg));

        // Status: live > open > armed > idle. One glyph, one colour.
        const char* dot = "\u00b7";
        auto dotSt = theme::dim();
        if (active && liveTurn) { dot = "\u25cf"; dotSt = theme::green(); }
        else if (active) { dot = "\u25c9"; dotSt = theme::cyan(); }
        else if (armedRow) { dot = "\u25cb"; dotSt = theme::amber(); }
        const bool childRow = s.isSubagent() || s.isFork();
        const int rowXDot = xDot + (childRow ? 2 : 0);
        surface.text({rowXDot, y}, dot, dotSt.with_bg(rowBg.bg));

        std::string label = !s.title.empty() ? s.title : suffix(s.id);
        if (s.isSubagent() && s.title.empty()) label = s.subName;
        auto st = (selected ? theme::bright() : theme::text()).with_bg(rowBg.bg);
        if (active || armedRow) st.bold = true;

        if (showColumns) {
            const int agentX = xAgent + (childRow ? 2 : 0);
            surface.text({agentX, y},
                         inkcell::text::truncate(nonempty(s.agentName, "?"), std::max(3, agentW - (childRow ? 2 : 0))), st);
            std::string title = armedRow ? "(new \u00b7 armed)" : label;
            if (s.isFork()) title = "\u21b3 " + title;
            if (!armedRow && dash.favoriteSessionIds.count(s.id))
                title = "★ " + title;
            if (active && liveTurn) title += "  \u00b7 live";
            const int titleX = xTitle + (childRow ? 2 : 0);
            surface.text({titleX, y}, inkcell::text::truncate(title, std::max(4, titleW - (childRow ? 2 : 0))),
                         armedRow ? theme::amber().with_bg(rowBg.bg) : st);
            if (showId)
                surface.text({xId, y},
                             inkcell::text::truncate(s.id, idW),
                             (selected ? theme::dim().with_bg(rowBg.bg)
                                       : theme::muted().with_bg(rowBg.bg)));
            surface.text({xTurns, y}, std::to_string(s.turnCount) + "t",
                         theme::dim().with_bg(rowBg.bg));
            surface.text({xWhen, y},
                         inkcell::text::truncate(model::relativeTimeAgo(s.updated), whenW),
                         theme::dim().with_bg(rowBg.bg));
        } else {
            std::string one = std::string(armedRow ? "(new) " : "") + label;
            if (active && liveTurn) one += " \u00b7 live";
            one += "  " + nonempty(s.agentName, "?");
            if (s.turnCount) one += "  " + std::to_string(s.turnCount) + "t";
            one += "  " + suffix(s.id);
            surface.text({xDot + dotW, y},
                         inkcell::text::truncate(one, listW - dotW - 1), st);
        }
        ++y;
    }

    // ── Detail pane (wide) ────────────────────────────────────────────────
    // A session is not just a title: agent, model, turn count, age and what the
    // keys do belong in view, not in a three-line footer.
    if (tier == Tier::Wide && sel) {
        const int dx = frame.x + listW + 2;
        // Start below the list header row; a rule on the header row reads as
        // a strikethrough over the column titles.
        const int dy0 = frame.y + 3;
        const int dw = detailW;
        const int dh = frame.bottom() - dy0 - 1;
        if (dw >= 20 && dh >= 6) {
            surface.fill({dx, dy0, dw, dh}, " ", theme::panel_bg());
            int dy = dy0;
            const bool armedRow = sel->id == dash.armedSessionId && sel->turnCount == 0;
            const bool active = !liveId.empty() && sel->id == liveId;

            // Title, wrapped to at most two lines so long prompts stay readable.
            {
                auto lines = chat::wrapWordsLossless(
                    nonempty(sel->title, suffix(sel->id)), dw);
                int shown = 0;
                for (const auto& ln : lines) {
                    if (shown >= 3 || dy >= dy0 + dh - 10) break;
                    surface.text({dx, dy++}, ln, theme::bright());
                    ++shown;
                }
            }
            surface.text({dx, dy++},
                         inkcell::text::truncate(
                             nonempty(sel->agentName, "?") + "  \u00b7  " +
                                 nonempty(sel->model, "model unknown"),
                             dw),
                         theme::kindAccent("agent", true));
            if (dy < dy0 + dh) ++dy;

            auto field = [&](const char* k, const std::string& v, inkcell::Style vs) {
                if (dy >= dy0 + dh - 3) return;
                surface.text({dx, dy}, k, theme::dim());
                constexpr int kLabelCol = 9;  // longest label + gap
                surface.text({dx + kLabelCol, dy},
                             inkcell::text::truncate(v, std::max(0, dw - kLabelCol)),
                             vs);
                ++dy;
            };
            field("agent", nonempty(sel->agentName, "?"), theme::kindAccent("agent", true));
            field("model", nonempty(sel->model, "model unknown"), theme::text());
        { auto lc = dash.lastCompaction.find(sel->id);
          if (lc != dash.lastCompaction.end()) field("compact", lc->second, theme::dim()); }
            field("turns", std::to_string(sel->turnCount), theme::text());
            field("updated", model::relativeTimeAgo(sel->updated), theme::text());
            if (!sel->description.empty())
                field("desc", sel->description, theme::text());
            field("id", sel->id, theme::text());
            if (sel->isSubagent()) field("parent", suffix(sel->parentId), theme::dim());
            if (sel->isFork()) field("forked", suffix(sel->forkedFrom), theme::dim());
            if (sel->hasUiTimeline) field("view", "ui timeline", theme::text());

            if (!dash.renameSessionId.empty() && dash.renameSessionId == sel->id &&
                dy < dy0 + dh - 3) {
                surface.text({dx, dy}, "rename>", theme::kindAccent("session", true));
                surface.text({dx + 8, dy},
                             inkcell::text::truncate(dash.renameBuffer + "▊",
                                                     std::max(0, dw - 8)),
                             theme::bright());
                ++dy;
                if (dy < dy0 + dh - 3) {
                    surface.text({dx, dy}, "↵ commit · Esc cancel", theme::dim());
                    ++dy;
                }
            }
            if (!dash.describeSessionId.empty() && dash.describeSessionId == sel->id &&
                dy < dy0 + dh - 3) {
                surface.text({dx, dy}, "describe>", theme::kindAccent("session", true));
                surface.text({dx + 10, dy},
                             inkcell::text::truncate(dash.describeBuffer + "▊",
                                                     std::max(0, dw - 10)),
                             theme::bright());
                ++dy;
                if (dy < dy0 + dh - 3) {
                    surface.text({dx, dy}, "↵ commit · Esc cancel", theme::dim());
                    ++dy;
                }
            }

            if (dy < dy0 + dh - 4) {
                ++dy;
                surface.text({dx, dy++}, armedRow ? "ARMED" : (active ? "OPEN" : "ACTIONS"),
                             armedRow ? theme::amber() : theme::violet());
                if (armedRow) {
                    surface.text({dx, dy++}, "\u21b5  start the first turn", theme::text());
                    surface.text({dx, dy++}, "d  discard", theme::text());
                } else {
                    surface.text({dx, dy++}, "\u21b5  resume   y  yank id", theme::text());
                    surface.text({dx, dy++}, "f  fork   d  delete   r  rename   i  describe", theme::text());
                    if (active && liveTurn)
                        surface.text({dx, dy++}, "k  stop the running turn", theme::amber());
                }
            }
        }
    }

    // ── Compact detail (medium): two lines under the list ─────────────────
    if (tier == Tier::Medium && sel) {
        const int py = frame.bottom() - 3;
        std::string l1 = nonempty(sel->title, suffix(sel->id));
        surface.text({frame.x, py + 1}, inkcell::text::truncate(l1, frame.w), theme::bright());
        std::string l2 = nonempty(sel->agentName, "?") + "  \u00b7  " +
                         nonempty(sel->model, "model unknown") + "  \u00b7  " +
                         std::to_string(sel->turnCount) + " turns  \u00b7  " +
                         model::relativeTimeAgo(sel->updated) + "  \u00b7  " + sel->id;
        surface.text({frame.x, py + 2},
                     inkcell::text::truncate(l2, frame.w), theme::dim());
    }

}
// Live relic health, cached 2s. Refresh runs on a worker thread:
// isHealthy() shells out to curl per relic — never block draw on it.
inline void refreshRelicHealthIfStale(model::DashboardState& dash) {
    const int64_t now = model::DashboardState::nowMs();
    if (dash.relicHealthReady.exchange(false, std::memory_order_acquire)) {
        dash.relicHealth = std::move(dash.pendingRelicHealth);
        dash.relicHealthAtMs = now;
    }
    if (dash.relicHealthBusy.load(std::memory_order_acquire)) return;
    if (dash.relicHealthAtMs > 0 && now - dash.relicHealthAtMs < 2000) return;
    dash.relicHealthBusy.store(true, std::memory_order_release);
    std::thread([&dash]() {
        dash.pendingRelicHealth =
            relics::Reliquary::instance().healthCheckAll();
        dash.relicHealthReady.store(true, std::memory_order_release);
        dash.relicHealthBusy.store(false, std::memory_order_release);
    }).detach();
}

inline void MainScene::paintManifestDetail(inkcell::Surface& s, inkcell::Rect inner, float alpha,
                                        const catalog::ManifestEntry& m) const {
        bool ghost = alpha < 0.55f;
        auto titleSt = ghost ? theme::muted() : theme::bright();
        auto kindSt = ghost ? theme::dim() : theme::kindAccent(m.kind, true);
        const std::string am = activeManifest();
        const std::string an = activeName();
        auto bodySt = ghost ? theme::italic_dim() : theme::text();
        int dy = inner.y;
        int ix = inner.x;
        int iw = inner.w;
        if (dy >= inner.bottom()) return;

        // Title row: name + version chip
        std::string title = m.name;
        if (!m.version.empty()) title += "  v" + m.version;
        s.text({ix, dy++}, inkcell::text::truncate(title, iw), titleSt);
        if (dy >= inner.bottom()) return;

        // Kind · category · flags
        std::string meta = std::string(assets::kindLabel(m.kind)) + " · " + m.category;
        if (m.nested) meta += " · nested";
        if (m.builtin) meta += " · builtin";
        if (m.launchable) meta += " · launchable";
        s.text({ix, dy++}, inkcell::text::truncate(meta, iw), kindSt);

        if (!m.summary.empty() && dy < inner.bottom() - 10) {
            for (const auto& line : chat::wrapWordsLossless(m.summary, iw)) {
                if (dy >= inner.bottom() - 10) break;
                s.text({ix, dy++}, line, bodySt);
            }
        }
        if (dy < inner.bottom()) ++dy;

        // Shared identity fields — always useful.
        if (dy < inner.bottom())
            components::fieldLine(s, ix, dy++, iw, "kind", m.kind);
        if (dy < inner.bottom() && !m.version.empty())
            components::fieldLine(s, ix, dy++, iw, "version", m.version);
        if (dy < inner.bottom())
            components::fieldLine(s, ix, dy++, iw, "category", m.category);
        if (dy < inner.bottom() && !m.ownerName.empty())
            components::fieldLine(s, ix, dy++, iw, "owner", m.ownerName);
        if (dy < inner.bottom() && (!m.manifestsRoot.empty() || !m.source.empty())) {
            std::string rootName = m.manifestsRoot.empty()
                                       ? std::string()
                                       : std::filesystem::path(m.manifestsRoot)
                                             .filename().string();
            std::string origin = rootName.empty() ? m.source
                                                  : (rootName + (m.source.empty() ? ""
                                                                               : " · " + m.source));
            components::fieldLine(s, ix, dy++, iw, "origin", origin);
        }

        // ── Per-kind card data (operator-visible, not path soup) ──
        if (m.kind == "agent") {
            if (dy < inner.bottom() && (!m.provider.empty() || !m.model.empty()))
                components::fieldLine(s, ix, dy++, iw, "engine",
                                      nonempty(m.provider, "?") + "/" +
                                          nonempty(m.model, "?"));
        } else if (m.kind == "tool") {
            if (dy < inner.bottom() && !m.runtime.empty())
                components::fieldLine(s, ix, dy++, iw, "runtime", m.runtime);
            if (dy < inner.bottom() && !m.entrypoint.empty())
                components::fieldLine(s, ix, dy++, iw, "entry", m.entrypoint);
        } else if (m.kind == "skill") {
            // Frontmatter is the product surface for skills — show it.
            if (dy < inner.bottom() && !m.summary.empty()) {
                // summary already painted above when non-empty; frontmatter extras:
            }
            for (const auto& meta : m.extraMeta) {
                if (dy >= inner.bottom() - 4) break;
                auto colon = meta.find(':');
                if (colon != std::string::npos)
                    components::fieldLine(s, ix, dy++, iw, meta.substr(0, colon),
                                          meta.substr(colon + 1));
                else if (dy < inner.bottom())
                    s.text({ix, dy++}, inkcell::text::truncate(meta, iw), bodySt);
            }
            if (m.extraMeta.empty() && dy < inner.bottom())
                components::fieldLine(s, ix, dy++, iw, "module",
                                      m.relPath.empty() ? m.name : m.relPath);
        } else if (m.kind == "relic") {
            // Prefer catalog-parsed endpoints; fall back to last inspect cache.
            std::vector<std::string> eps = m.endpoints;
            if (eps.empty() && model_->dashboard.relicRun.relicName == m.name)
                eps = model_->dashboard.relicRun.endpoints;
            {
                refreshRelicHealthIfStale(const_cast<model::DashboardState&>(model_->dashboard));
                const auto& hc = model_->dashboard.relicHealth;
                auto hit = hc.find(m.name);
                std::string hv = hit == hc.end() ? "unregistered"
                                   : (hit->second ? "● healthy" : "○ down");
                components::fieldLine(s, ix, dy++, iw, "health", hv);
            }
            if (dy < inner.bottom()) {
                char buf[24];
                std::snprintf(buf, sizeof(buf), "%zu", eps.size());
                components::fieldLine(s, ix, dy++, iw, "endpoints", buf);
            }
            for (size_t i = 0; i < eps.size() && dy < inner.bottom() - 3; ++i) {
                s.text({ix, dy++},
                       inkcell::text::truncate(std::string("  · ") + eps[i], iw),
                       bodySt);
            }
            if (eps.empty() && dy < inner.bottom())
                s.text({ix, dy++}, "no endpoints in manifest", theme::italic_dim());
        } else if (m.kind == "workflow") {
            // Card stays lean — full canvas lives on the Workflows page / ↵ open.
            if (dy < inner.bottom() && !m.summary.empty()) {
                /* summary already shown */
            }
            if (dy < inner.bottom())
                components::fieldLine(s, ix, dy++, iw, "open",
                                      "↵ workflow page · run from there");
        } else if (m.kind == "feed") {
            if (dy < inner.bottom() && !m.runtime.empty())
                components::fieldLine(s, ix, dy++, iw, "runtime", m.runtime);
            if (dy < inner.bottom() && !m.entrypoint.empty())
                components::fieldLine(s, ix, dy++, iw, "entry", m.entrypoint);
        } else if (m.kind == "harness" || m.kind == "prompt") {
            if (dy < inner.bottom())
                components::fieldLine(s, ix, dy++, iw, "module",
                                      m.relPath.empty() ? m.name : m.relPath);
        }

        // Rich manifest metadata for tool/feed/relic/workflow cards (catalog
        // extraMeta + first description line) — no path soup.
        if (m.kind == "tool" || m.kind == "feed" || m.kind == "relic" ||
            m.kind == "workflow") {
            for (const auto& meta : m.extraMeta) {
                if (dy >= inner.bottom() - 4) break;
                auto colon = meta.find(':');
                if (colon != std::string::npos)
                    components::fieldLine(s, ix, dy++, iw, meta.substr(0, colon),
                                          meta.substr(colon + 1));
                else if (dy < inner.bottom())
                    s.text({ix, dy++}, inkcell::text::truncate(meta, iw), bodySt);
            }
            if (!m.description.empty() && m.description != m.summary &&
                dy < inner.bottom() - 3) {
                std::string pe = m.description;
                auto nl = pe.find('\n');
                if (nl != std::string::npos) pe = pe.substr(0, nl);
                if (pe.size() > 100) pe = pe.substr(0, 97) + "…";
                if (!pe.empty()) {
                    ++dy;
                    if (dy < inner.bottom())
                        s.text({ix, dy++}, inkcell::text::truncate(pe, iw), bodySt);
                }
            }
        }

        // Selected-manifest debug summary + action parity (cheap, from entry
        // + loaded list; full validation/module/VCS lives under `I`).
        if (dy < inner.bottom() && !m.tags.empty()) {
            std::string tags;
            for (size_t i = 0; i < m.tags.size(); ++i) {
                if (i) tags += " ";
                tags += "#" + m.tags[i];
            }
            components::fieldLine(s, ix, dy++, iw, "tags", tags);
        }
        if (dy < inner.bottom()) {
            int owned = 0;
            for (const auto& other : model_->dashboard.manifests)
                if (other.path != m.path && !m.path.empty() && other.ownerPath == m.path)
                    ++owned;
            if (owned > 0)
                components::fieldLine(s, ix, dy++, iw, "owns",
                                      std::to_string(owned) + " manifest(s)");
        }
        if (dy < inner.bottom()) {
            std::string action = "I debug · validation/module/VCS";
            if (m.kind == "tool") action += " · ↵ tool page";
            else if (m.kind == "relic") action += " · ↵ relic page";
            else if (m.kind == "feed") action += " · ↵ feed page";
            else if (m.kind == "workflow") action += " · ↵ workflow page";
            components::fieldLine(s, ix, dy++, iw, "inspect", action);
        }
        if (dy < inner.bottom())
            components::fieldLine(s, ix, dy++, iw, "source", nonempty(m.source, "—"));
        if (dy < inner.bottom() && !m.relPath.empty())
            components::fieldLine(s, ix, dy++, iw, "rel", m.relPath);
        // Full path only if room — often noise on short cards
        if (dy < inner.bottom() - 3 && !m.path.empty())
            components::fieldLine(s, ix, dy++, iw, "path", m.path);

        if (dy < inner.bottom()) {
            std::string flags;
            if (m.launchable) flags += "launch ";
            if (m.nested) flags += "nested ";
            if (m.builtin) flags += "builtin ";
            if (flags.empty()) flags = "—";
            components::fieldLine(s, ix, dy++, iw, "flags", flags);
        }

        if (dy < inner.bottom()) {
            ++dy;
            if (dy < inner.bottom()) {
                auto tagHead = ghost ? theme::dim() : theme::violet_soft();
                s.text({ix, dy++}, "TAGS", tagHead);
            }
            std::string all;
            for (const auto& t : m.tags) {
                if (!all.empty()) all += "  ";
                all += "#" + t;
            }
            auto tagSt = ghost ? theme::italic_dim() : theme::italic();
            tagSt.fg = theme::violet_soft().fg;
            for (const auto& line : chat::wrapWordsLossless(all.empty() ? "—" : all, iw)) {
                if (dy >= inner.bottom() - 2) break;
                s.text({ix, dy++}, line, tagSt);
            }
        }
        if (m.launchable && m.kind == "agent" && dy < inner.bottom()) {
            bool isLive =
                (!am.empty() && m.path == am) || (!an.empty() && m.name == an);
            if (dy < inner.bottom()) ++dy;
            if (dy < inner.bottom())
                s.text({ix, dy++},
                       isLive ? "LIVE · enter opens chat" : "ENTER LAUNCHES",
                       ghost ? theme::green_soft() : theme::green());
        }

        if (m.kind == "tool" && !ghost && dy < inner.bottom()) {
            if (dy < inner.bottom()) ++dy;
            if (dy < inner.bottom())
                s.text({ix, dy++}, inkcell::text::truncate("↵ open tool page", iw),
                       theme::green_soft());
        }
        if (m.kind == "relic" && !ghost && dy < inner.bottom()) {
            if (dy < inner.bottom()) ++dy;
            if (dy < inner.bottom())
                s.text({ix, dy++}, inkcell::text::truncate("↵ open relic page", iw),
                       theme::green_soft());
        }
        if (m.kind == "workflow" && !ghost && dy < inner.bottom()) {
            if (dy < inner.bottom()) ++dy;
            if (dy < inner.bottom())
                s.text({ix, dy++},
                       inkcell::text::truncate("↵ open workflow page", iw),
                       theme::green_soft());
        }
}

inline void MainScene::drawManifests(inkcell::Surface& surface, inkcell::Rect frame,
                                     const std::string& title, bool showKindChips,
                                     const std::string& legendOverride) const {
    detail::ScopedProbe probe("manifests.page");
    const auto& dash = model_->dashboard;
    auto L = layout::manifestLayoutFor(frame.w);

    // Per-kind legend. Lists the binds that affect the focused manifest kind
    // (so the operator never has to guess which key is live for what type).
    // Falls back to the global legend when no selection is focused.
    std::string legend;
    const auto* focused = dash.selectedManifest();
    auto fmt = [](const std::string& k, const char* acts) { return k + " " + acts; };
    if (!focused) {
        legend = "↵ run/launch · 1-9 kind · f facet · z canvas · tab focus · / search · R reload";
    } else if (focused->kind == "agent") {
        legend = fmt("agent", "· ↵ launch · c clone");
    } else if (focused->kind == "workflow") {
        legend = fmt("workflow", "· ↵ open workflow page");
    } else if (focused->kind == "tool") {
        legend = fmt("tool", "· ↵ open tool page");
    } else if (focused->kind == "relic") {
        legend = fmt("relic", "· ↵ open relic page");
    } else if (focused->kind == "feed") {
        legend = fmt("feed", "· ↵ inspect");
    } else if (focused->kind == "harness" || focused->kind == "prompt" || focused->kind == "skill") {
        legend = fmt(focused->kind, "· ↵ inspect");
    } else {
        legend = fmt(focused->kind, "· ↵ inspect");
    }
    if (!legendOverride.empty()) legend = legendOverride;
    sectionHead(surface, frame, title, legend);
    // Compact per-view action strip on the free row under the title (full
    // registry stays in ?). Keeps overlooked pages self-describing.
    if (frame.h > 2) {
        std::string hint;
        if (dash.section == model::DashboardSection::Tools) {
            hint = "j/k select · Enter tool page · I debug · v tree · e export · i import · "
                   "d,d archive → .trash · a all manifests · ? keys";
        } else if (dash.section == model::DashboardSection::Feeds) {
            hint = "j/k select · Enter feed page · I debug · v tree · e export · i import · "
                   "d,d archive → .trash · a all manifests · ? keys";
        } else if (dash.section == model::DashboardSection::Relics) {
            int up = 0, down = 0;
            for (const auto& kv : dash.relicHealth) {
                if (kv.second) ++up; else ++down;
            }
            hint = "j/k select · Enter relic page · I debug · p probe · ";
            if (!dash.relicHealth.empty())
                hint += std::to_string(up) + " up / " + std::to_string(down) + " down · ";
            hint += "v tree · e export · i import · d,d archive · a all · ? keys";
        } else {
            hint = "j/k select · 0-9 kind · f facet · I debug · v tree · e export · i import · "
                   "d,d archive → .trash · a all · ? keys";
        }
        surface.text({frame.x, frame.y + 1},
                     inkcell::text::truncate(hint, frame.w), theme::dim());
    }

    int y = frame.y + 2;  // sectionHead is 2 rows; no dead gap

    // Operable kind chips with indices: [1 agent 12] ...
    // Counts from refresh-time cache (draw path stays discovery-free).
    const std::map<std::string, int>& kindCounts = dash.kindCountsCache;
    const int allForCountSize = dash.allManifestsTotal;

    std::vector<components::Chip> kindChips;
    kindChips.push_back({"0", "0:all", allForCountSize,
                         dash.manifestFilter.empty()});
    const auto& facets = model::DashboardState::kindFacets();
    for (size_t i = 1; i < facets.size() && i <= 9; ++i) {
        const std::string& k = facets[i];
        int c = kindCounts.count(k) ? kindCounts.at(k) : 0;
        kindChips.push_back({std::to_string(i), std::to_string(i) + ":" + k, c,
                             dash.manifestFilter == k});
    }
    int after = y;
    if (showKindChips) {
        components::drawChipStrip(surface, {frame.x, y, frame.w, 2}, kindChips, &after);
        y = after;
    }

    // Category strip (secondary) — only when useful
    std::map<std::string, int> catCounts;
    for (const auto& m : dash.manifests) catCounts[m.category]++;
    if (catCounts.size() > 1) {
        std::vector<components::Chip> catChips;
        for (const auto& kv : catCounts)
            catChips.push_back({kv.first, kv.first, kv.second, dash.tagFilter == kv.first});
        components::drawChipStrip(surface, {frame.x, y, frame.w, 1}, catChips, &after);
        y = after + 1;
    } else {
        ++y;
    }

    if (dash.manifests.empty()) {
        bool filtered = !dash.tagFilter.empty() || !dash.searchQuery.empty() ||
                        (dash.section == model::DashboardSection::Manifests &&
                         !dash.manifestFilter.empty());
        if (filtered) {
            surface.text({frame.x, y++},
                         "No matches — Esc clears filters  ·  a all manifests  ·  ? keys",
                         theme::amber());
        } else if (dash.section == model::DashboardSection::Relics) {
            surface.text({frame.x, y++}, "No relic manifests discovered.", theme::amber());
            if (y < frame.bottom())
                surface.text({frame.x, y++},
                             "Add a module under manifests/relics/<name>/relic.yml "
                             "(or a lab overlay), then R reload.",
                             theme::dim());
            if (y < frame.bottom())
                surface.text({frame.x, y++}, "p probes the selected relic health  ·  v tree  ·  ? keys",
                             theme::dim());
        } else if (dash.section == model::DashboardSection::Feeds) {
            surface.text({frame.x, y++}, "No feed manifests discovered.", theme::amber());
            if (y < frame.bottom())
                surface.text({frame.x, y++},
                             "Add a module under manifests/feeds/<name>/feed.yml "
                             "(or a lab overlay), then R reload.",
                             theme::dim());
            if (y < frame.bottom())
                surface.text({frame.x, y++},
                             "Enter opens feed page · v tree · a all manifests · ? keys",
                             theme::dim());
        } else if (dash.section == model::DashboardSection::Tools) {
            surface.text({frame.x, y++}, "No tool manifests discovered.", theme::amber());
            if (y < frame.bottom())
                surface.text({frame.x, y++},
                             "Add a module under manifests/tools/<name>/tool.yml, then R reload.",
                             theme::dim());
        } else {
            surface.text({frame.x, y++}, assets::MANIFESTS_EMPTY, theme::amber());
        }
        return;
    }

    // Grouped list
    struct Row {
        bool header = false;
        std::string text;
        int idx = -1;
    };
    std::vector<Row> rows;
    std::string last;
    std::string groupCat;
    std::map<std::string, int> groupCounts;
    std::vector<std::string> rowGroup(dash.manifests.size());
    for (int i = 0; i < static_cast<int>(dash.manifests.size()); ++i) {
        const auto& m = dash.manifests[static_cast<size_t>(i)];
        if (m.depth == 0) groupCat = m.category;
        rowGroup[static_cast<size_t>(i)] = groupCat;
        groupCounts[groupCat]++;
    }
    std::set<std::string> emittedHeaders;
    groupCat.clear();
    for (int i = 0; i < static_cast<int>(dash.manifests.size()); ++i) {
        const auto& m = dash.manifests[static_cast<size_t>(i)];
        const std::string g = rowGroup[static_cast<size_t>(i)];
        if (m.depth == 0 && emittedHeaders.insert(g).second) {
            last = g;
            rows.push_back({true,
                            "▾ " + g + "  (" + std::to_string(groupCounts[g]) + ")",
                            -1});
        }
        rows.push_back({false, "", i});
    }
    int selRow = 0;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i)
        if (!rows[static_cast<size_t>(i)].header &&
            rows[static_cast<size_t>(i)].idx == dash.manifestIndex) {
            selRow = i;
            break;
        }

    int listW = L.listW;
    const int listTopY = y;  // detail card aligns with list top (below chips)
    int listBottom = frame.bottom();
    // On narrow layouts reserve a floating swipe card strip at the bottom.
    const bool floatingCard = !L.showDetail && frame.h >= 14;
    if (floatingCard) listBottom = frame.bottom() - std::min(12, frame.h / 3);

    int visible = std::max(1, listBottom - y);
    int start = std::max(0, std::min(selRow - visible / 3,
                                     std::max(0, static_cast<int>(rows.size()) - visible)));
    const std::string am = activeManifest();
    const std::string an = activeName();

    const float cardT = dash.cardAnimT();
    const bool swiping = dash.cardAnimating();
    const int nudge = swiping ? components::listNudgeX(dash.cardAnimDir, cardT) : 0;

    for (int ri = start; ri < static_cast<int>(rows.size()) && y < listBottom; ++ri) {
        const auto& row = rows[static_cast<size_t>(ri)];
        if (row.header) {
            surface.text({frame.x, y++}, inkcell::text::truncate(row.text, listW),
                         theme::amber_soft());
            continue;
        }
        const auto& m = dash.manifests[static_cast<size_t>(row.idx)];
        bool selected = row.idx == dash.manifestIndex;
        bool wasPrev = swiping && row.idx == dash.cardPrevIndex;
        bool active =
            m.kind == "agent" && ((!an.empty() && m.name == an) || (!am.empty() && m.path == am));

        int rowX = frame.x + (selected ? nudge : (wasPrev ? -nudge / 2 : 0));
        int rowW = std::max(8, listW - (rowX - frame.x));
        components::drawCardRow(surface, {rowX, y, rowW, 1}, selected, active, selAnimTFor(dash, static_cast<int>(dash.section) * 1000000 + dash.manifestIndex));
        const int depth = std::max(0, std::min(3, m.depth));
        const int indent = depth * 2;
        components::kindChip(surface, rowX + 2 + indent, y, m.kind, selected);

        std::string name = std::string(active ? "● " : "  ");
        if (depth > 0) name += "\u21b3 ";
        name += m.name;
        if (m.launchable && m.kind == "agent") name += selected ? "  ↵ launch" : "";
        if (m.kind == "workflow") {
            name += selected ? "  ↵ page" : "  ▷";
            detail::ScopedProbe probe("workflows.page");
            auto live = model_->workflowRun.snapshot();
            if (live.live && (live.path == m.path || live.name == m.name))
                name += "  ●";
        } else if (m.kind == "tool") {
            if (!m.runtime.empty()) name += "  · " + m.runtime;
            if (selected) name += "  ↵ open";
        } else if (m.kind == "feed") {
            if (!m.runtime.empty()) name += "  · " + m.runtime;
            else if (!m.entrypoint.empty()) name += "  · " + m.entrypoint;
            if (selected) name += "  ↵ open";
        } else if (m.kind == "relic") {
            auto hit = dash.relicHealth.find(m.name);
            std::string dot = hit == dash.relicHealth.end()
                                  ? std::string("○")
                                  : (hit->second ? std::string("●") : std::string("✗"));
            name += "  " + dot;
            if (!m.endpoints.empty())
                name += " " + std::to_string(m.endpoints.size()) + "ep";
            if (selected) name += "  ↵ open";
        }
        int nameCol = rowX + 8 + indent;
        int nameBudget = rowW - 10 - indent;
        if (L.showTagColumn && L.tagColMax > 0) {
            nameBudget = std::max(10, rowW - 10 - indent - L.tagColMax);
            components::drawTagChips(surface, nameCol + nameBudget + 1, y, L.tagColMax, m.tags,
                                     4);
        }
        auto nameSt = selected ? theme::bright() : theme::text();
        if (wasPrev) nameSt = theme::italic_dim();
        surface.text({nameCol, y}, inkcell::text::truncate(name, nameBudget), nameSt);
        ++y;
    }

    // ── Detail / floating card with curved swipe ─────────────────
    inkcell::Rect det;
    if (L.showDetail) {
        det = {frame.x + L.detailX, listTopY, L.detailW, frame.bottom() - listTopY};
    } else if (floatingCard) {
        int ch = frame.bottom() - listBottom;
        det = {frame.x, listBottom, frame.w, ch};
    } else {
        return;
    }

    // Card well — always a field card. Workflow canvas lives on Workflows page.
    surface.fill(det, " ", theme::panel_bg());

    const auto* sel = dash.selectedManifest();
    if (!sel) return;

    const int cardW = det.w;
    const int cardH = det.h;
    // Rest pose fills the well
    auto restPose = components::CardPose{det.x, det.y, 1.f};

    if (swiping && dash.cardPrevIndex >= 0 &&
        dash.cardPrevIndex < static_cast<int>(dash.manifests.size())) {
        const auto& prev = dash.manifests[static_cast<size_t>(dash.cardPrevIndex)];
        auto outP = components::outgoingPose(det, dash.cardAnimDir, cardT);
        auto inP = components::incomingPose(det, dash.cardAnimDir, cardT);

        // Outgoing first (under), then incoming on top
        components::drawSwipedCard(
            surface, det, outP, cardW, cardH, 0.8f,
            [&](inkcell::Surface& s, inkcell::Rect inner, float a) {
                paintManifestDetail(s, inner, a, prev);
            });
        components::drawSwipedCard(
            surface, det, inP, cardW, cardH, 0.15f,
            [&](inkcell::Surface& s, inkcell::Rect inner, float a) {
                paintManifestDetail(s, inner, a, *sel);
            });
    } else {
        components::drawSwipedCard(
            surface, det, restPose, cardW, cardH, 0.15f,
            [&](inkcell::Surface& s, inkcell::Rect inner, float a) {
                paintManifestDetail(s, inner, a, *sel);
            });
    }
}

// AAA options: j/k focus · h/l or enter cycle · no redundant dumps
// Shared list+card registry for Tools / Relics pill pages.
inline void MainScene::drawKindRegistry(inkcell::Surface& surface, inkcell::Rect frame,
                                        const char* kind, const char* title,
                                        const char* legend) const {
    auto& dash = model_->dashboard;
    sectionHead(surface, frame, title, legend);

    int y = frame.y + 2;  // sectionHead is 2 rows; no dead gap
    // Ensure facet matches kind so dash.manifests is the right list.
    // (select path sets filter; redraw is read-only — filter is set on enter.)
    std::vector<const catalog::ManifestEntry*> items;
    for (const auto& m : dash.manifests)
        if (m.kind == kind) items.push_back(&m);
    if (items.empty()) {
        // Full discovery fallback if facet cache empty
        auto all = catalog::discoverManifestsCached(dash.manifestDir);
        for (const auto& m : all)
            if (m.kind == kind) items.push_back(&m);
    }

    if (items.empty()) {
        surface.fill({frame.x, y, frame.w, std::max(1, frame.bottom() - y)}, " ", theme::panel_bg());
        surface.text({frame.x, y},
                     std::string("No ") + kind + " manifests found.", theme::amber());
        return;
    }

    int sel = std::max(0, std::min(dash.manifestIndex, (int)items.size() - 1));
    // Prefer path match against selectedManifest when kinds align
    if (const auto* cur = dash.selectedManifest()) {
        if (cur->kind == kind) {
            for (int i = 0; i < (int)items.size(); ++i)
                if (items[static_cast<size_t>(i)]->path == cur->path) {
                    sel = i;
                    break;
                }
        }
    }

    auto L = layout::manifestLayoutFor(frame.w);
    int listW = L.listW;
    int listBottom = frame.bottom();
    const bool floatingCard = !L.showDetail && frame.h >= 14;
    if (floatingCard) listBottom = frame.bottom() - std::min(12, frame.h / 3);

    int visible = std::max(1, listBottom - y);
    int start = std::max(0, std::min(sel - visible / 3,
                                     std::max(0, (int)items.size() - visible)));

    for (int i = start; i < (int)items.size() && y < listBottom; ++i) {
        const auto& m = *items[static_cast<size_t>(i)];
        bool selected = (i == sel);
        components::drawCardRow(surface, {frame.x, y, listW, 1}, selected, false, selAnimTFor(dash, static_cast<int>(dash.section) * 1000000 + dash.manifestIndex));
        components::kindChip(surface, frame.x + 2, y, m.kind, selected);
        std::string name = std::string(selected ? "› " : "  ") + m.name;
        if (selected) name += "  ↵ open";
        // Meta chips on the right of the name when room
        std::string extra;
        if (m.kind == "tool" && !m.runtime.empty()) extra = m.runtime;
        if (m.kind == "relic") {
            const auto& hc = dash.relicHealth;
            auto hit = hc.find(m.name);
            std::string dot = hit == hc.end() ? "?" : (hit->second ? "●" : "○");
            extra = dot + " " + std::to_string(m.endpoints.size()) + " ep";
        }
        int nameCol = frame.x + 8;
        int nameBudget = listW - 10;
        if (!extra.empty() && nameBudget > 20) {
            int ew = inkcell::text::display_width(extra) + 1;
            nameBudget = std::max(8, nameBudget - ew);
            surface.text({nameCol + nameBudget + 1, y},
                         inkcell::text::truncate(extra, ew), theme::dim());
        }
        surface.text({nameCol, y},
                     inkcell::text::truncate(name, nameBudget),
                     selected ? theme::bright() : theme::text());
        ++y;
    }

    // Detail card — reuse paint path via a temporary Manifests-style body.
    inkcell::Rect det;
    if (L.showDetail)
        det = {frame.x + L.detailX, frame.y + 4, L.detailW, frame.h - 5};
    else if (floatingCard)
        det = {frame.x, listBottom, frame.w, frame.bottom() - listBottom};
    else
        return;

    surface.fill(det, " ", theme::panel_bg());
    if (sel < 0 || sel >= (int)items.size()) return;
    const auto& m = *items[static_cast<size_t>(sel)];
    // Same painter as the Manifests page card — Tools/Relics details must
    // not drift into a stripped copy again.
    paintManifestDetail(surface, {det.x + 2, det.y + 1, det.w - 4, det.h - 2}, 1.f, m);
}

inline void MainScene::drawTools(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("tools.page");
    // Same manifest browser chrome as Manifests (rows, card, swipe) — just
    // scoped to kind=tool with the kind chips hidden.
    drawManifests(surface, frame, "Tools", /*showKindChips=*/false,
                  "tool · j/k select · ↵ open tool page · v tree · a all manifests");
}

inline void MainScene::drawRelics(inkcell::Surface& surface, inkcell::Rect frame) const {
    auto& dash = model_->dashboard;
    refreshRelicHealthIfStale(dash);
    detail::ScopedProbe probe("relics.page");
    drawManifests(surface, frame, "Relics", /*showKindChips=*/false,
                  "relic · j/k select · ↵ open relic page · p probe · v tree · a all manifests");
}

inline void MainScene::drawFeeds(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("feeds.page");
    drawManifests(surface, frame, "Feeds", /*showKindChips=*/false,
                  "feed · j/k select · ↵ open feed page · v tree · a all manifests");
}

// Dedicated Workflows hub page — list + live canvas stage (not jammed into cards).
inline void MainScene::drawWorkflows(inkcell::Surface& surface, inkcell::Rect frame) const {
    auto& dash = model_->dashboard;
    std::vector<const catalog::ManifestEntry*> wfs;
    for (const auto& m : dash.manifests)
        if (m.kind == "workflow") wfs.push_back(&m);
    if (wfs.empty()) {
        auto all = catalog::discoverManifestsCached(dash.manifestDir);
        for (const auto& m : all)
            if (m.kind == "workflow") wfs.push_back(&m);
    }

    auto live = model_->workflowRun.snapshot();
    bool anyLive = live.live;
    sectionHead(surface, frame, "Workflows",
                std::to_string(wfs.size()) + " workflows" +
                    (anyLive ? "  ·  ● " + std::string(model::runStatusLabel(live.status)) : ""));
    if (frame.h > 2)
        surface.text({frame.x, frame.y + 1},
                     inkcell::text::truncate(
                         "j/k select · Enter open workflow · r run/resume · x stop live · "
                         "i inputs · . frame · z zen · ? keys",
                         frame.w),
                     theme::dim());

    if (wfs.empty()) {
        surface.text({frame.x, frame.y + 4}, "No workflows in manifests/.", theme::amber());
        if (frame.y + 5 < frame.bottom())
            surface.text({frame.x, frame.y + 5},
                         "Add manifests/workflows/<name>/workflow.yml then R reload "
                         "(or press a for all manifests · ? keys).",
                         theme::dim());
        return;
    }

    int y = frame.y + 2;  // sectionHead is 2 rows; no dead gap
    int sel = 0;
    const auto* cur = dash.selectedManifest();
    for (int i = 0; i < (int)wfs.size(); ++i)
        if (cur && wfs[(size_t)i]->path == cur->path) {
            sel = i;
            break;
        }

    // List: 2-line chrome rows | stage: canvas, 2-col gap, no divider glyph.
    const int listW = std::min(42, std::max(24, frame.w / 3));
    int listH = std::max(4, frame.bottom() - y - 1);
    int vis = std::max(1, listH / 2);
    int start = std::max(0, std::min(sel - vis / 3, std::max(0, (int)wfs.size() - vis)));

    for (int i = start; i < (int)wfs.size() && (i - start) < vis; ++i) {
        const auto& m = *wfs[(size_t)i];
        bool selected = (i == sel);
        bool liveHere = live.live && (live.path == m.path || live.name == m.name);
        int r0 = y + (i - start) * 2;
        if (r0 + 1 >= frame.bottom()) break;
        components::fillRect(surface, {frame.x, r0, listW, 2},
                             selected ? theme::panel_3() : theme::panel_bg());
        if (selected)
            components::accentBar(surface, frame.x, r0, 2, theme::footer_accent_focus());
        const std::string owner = catalog::workflowOwnerOf(m);
        const bool owned = !owner.empty();
        const int indent = owned ? 2 : 0;  // nested under owner, like sub-sessions
        std::string head = (selected ? "\u203a " : "  ") + m.name;
        surface.text({frame.x + 2 + indent, r0}, inkcell::text::truncate(head, listW - 6 - indent),
                     selected ? theme::bright() : theme::text());
        int steps = 0;
        {
            auto& e = workflows::WorkflowEngine::instance().load(m.path);
            if (e.isValid()) steps = (int)e.manifest().steps.size();
        }
        std::string rr = liveHere ? "● live" : (steps > 0 ? std::to_string(steps) + " steps" : "");
        if (!liveHere && live.path == m.path && live.status != model::RunStatus::Idle) {
            const bool runOk = live.status == model::RunStatus::Succeeded;
            rr = (runOk ? "✓ " : "✗ ") +
                 std::string(model::runStatusLabel(live.status)) + " · " +
                 components::formatRunElapsed(live.elapsedMs);
        }
        if (!rr.empty()) {
            int rw = (int)inkcell::text::display_width(rr);
            surface.text({frame.right() - 1 - rw, r0}, rr,
                         liveHere ? theme::green() : theme::dim());
        }
        {
            // Summary stays clean on line 2; ownership is a right-aligned
            // dim tag (owner tail) — or "standalone" when unowned.
            std::string tag = "standalone";
            if (owned) {
                tag = "\u21b3 " + owner;
                if ((int)tag.size() > 22) tag = "\u2026" + owner.substr(owner.rfind('/') + 1);
            }
            int tw = (int)inkcell::text::display_width(tag);
            int sumW = listW - 5 - indent - tw - 2;
            if (sumW > 6)
                surface.text({frame.x + 3 + indent, r0 + 1},
                             inkcell::text::truncate(m.summary, sumW), theme::italic_dim());
            surface.text({frame.x + listW - tw - 1, r0 + 1},
                         inkcell::text::truncate(tag, tw), theme::dim());
        }
    }

    inkcell::Rect stage{frame.x + listW + 2, y, std::max(12, frame.w - listW - 2),
                        frame.bottom() - y};
    if (stage.w >= 12 && stage.h >= 6 && sel >= 0 && sel < (int)wfs.size())
        drawWorkflowStage(surface, stage, *wfs[(size_t)sel], gfx::nowSeconds());
}
inline void MainScene::drawEvals(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("evals.page");
    const auto& dash = model_->dashboard;
    using namespace chat;
    auto kindStyle = [](const std::string& k, bool active) {
        inkcell::Style s = theme::panel_bg();
        if (k == "case") s.fg = theme::green().fg;
        else if (k == "scenario") s.fg = inkcell::Color::rgb(180, 150, 255);
        else if (k == "result") s.fg = theme::amber().fg;
        else if (k == "script") s.fg = theme::cyan().fg;
        else if (k == "doc") s.fg = theme::muted().fg;
        else s.fg = theme::dim().fg;
        if (!active) s.dim = true;
        return s;
    };
    std::map<std::string, int> kindCounts;
    for (const auto& e : dash.evals) kindCounts[e.kind]++;

    // Header: title + artifact counts + root path.
    surface.text({frame.x, frame.y}, "EVALS", theme::bright());
    {
        std::string stat = "  " + std::to_string(dash.visibleEvalCount());
        if (!dash.evalFilter.empty()) stat += "/" + std::to_string(dash.evals.size());
        stat += dash.evalFilter.empty() ? " artifacts" : (" " + dash.evalFilter + "s");
        surface.text({frame.x + 6, frame.y},
                     inkcell::text::truncate(stat, std::max(0, frame.w - 6)),
                     theme::italic_dim());
    }
    int y = frame.y + 1;
    // Kind filter chips: `all 8  case 4  script 3  doc 1` (f cycles).
    {
        int cx = frame.x;
        auto chip = [&](const std::string& key, const std::string& label, int count) {
            if (cx >= frame.right() - 4) return;
            bool active = dash.evalFilter == key;
            std::string txt = label + " " + std::to_string(count);
            inkcell::Style st = active ? kindStyle(key.empty() ? "all" : key, true)
                                       : theme::dim();
            if (active) st.bold = true;
            surface.text({cx, y}, txt, st);
            cx += static_cast<int>(inkcell::text::display_width(txt)) + 2;
            if (active) surface.text({cx - 2, y}, "·", theme::dim());
        };
        chip("", "all", static_cast<int>(dash.evals.size()));
        for (const char* k : {"case", "scenario", "result", "script", "doc"}) {
            auto it = kindCounts.find(k);
            if (it != kindCounts.end() && it->second > 0) chip(k, k, it->second);
        }
        if (!dash.evalRoot.empty() && frame.w > 90) {
            std::string rp = chat::shortHomePath(dash.evalRoot);
            int rw = static_cast<int>(inkcell::text::display_width(rp));
            if (cx + 4 < frame.right() - rw)
                surface.text({frame.right() - rw, y}, rp, theme::dim());
        }
        ++y;
    }
    // Hairline rule.
    if (frame.w > 1) {
        std::string rule;
        rule.reserve(static_cast<size_t>(frame.w) * 3);
        for (int i = 0; i < frame.w - 1; ++i) rule += "─";
        surface.text({frame.x, y++}, rule, theme::dim());
    }

    if (dash.evals.empty()) {
        surface.text({frame.x, y + 1}, "No evals found.", theme::text());
        surface.text({frame.x, y + 2}, "  expected evals/ with cases.json, scenarios/, results/, scripts",
                     theme::muted());
        surface.text({frame.x, y + 3}, "  r  refresh after adding eval files", theme::muted());
        return;
    }

    const int footerRow = frame.bottom() - 1;
    const bool twoCol = frame.w >= 104;
    const int detailW = twoCol ? std::min(64, std::max(36, frame.w / 2 + 2)) : 0;
    const int listW = twoCol ? frame.w - detailW - 3 : frame.w;
    const int listBottom = footerRow;
    const int kindW = 9;
    const int titleX = frame.x + 2 + kindW;
    const int listAvail = listW - 2 - kindW - 2;
    const int titleW = twoCol ? std::min(30, std::max(12, listAvail / 2)) : std::max(10, listAvail);
    const int summaryX = titleX + titleW + 2;

    if (twoCol) {
        surface.text({frame.x + 2, y}, "KIND", theme::dim());
        surface.text({frame.x + 2 + kindW, y}, "EVAL", theme::dim());
        surface.text({frame.x + 2 + kindW + titleW + 2, y}, "SUMMARY", theme::dim());
        ++y;
    }
    const int visible = std::max(1, listBottom - y);
    // Filtered visible list + selected position.
    std::vector<int> vis;
    vis.reserve(dash.evals.size());
    for (int i = 0; i < static_cast<int>(dash.evals.size()); ++i)
        if (dash.evalMatchesFilter(dash.evals[static_cast<size_t>(i)]))
            vis.push_back(i);
    int selPos = 0;
    for (int i = 0; i < static_cast<int>(vis.size()); ++i)
        if (vis[static_cast<size_t>(i)] == dash.evalIndex) { selPos = i; break; }
    int startPos = std::max(0, std::min(selPos - visible / 2,
                                       static_cast<int>(vis.size()) - visible));
    if (startPos < 0) startPos = 0;
    for (int p = startPos; p < static_cast<int>(vis.size()) && y < listBottom; ++p) {
        const auto& e = dash.evals[static_cast<size_t>(vis[static_cast<size_t>(p)])];
        const bool sel = vis[static_cast<size_t>(p)] == dash.evalIndex;
        auto rowBg = sel ? theme::panel_3() : theme::panel_bg();
        surface.fill({frame.x, y, listW, 1}, " ", rowBg);
        if (sel) surface.text({frame.x, y}, "▌", theme::cyan().with_bg(rowBg.bg));
        auto st = (sel ? theme::bright() : theme::text()).with_bg(rowBg.bg);
        auto ks = kindStyle(e.kind, true);
        ks = ks.with_bg(rowBg.bg);
        surface.text({frame.x + 2, y},
                     inkcell::text::truncate(e.kind, kindW - 1), ks);
        surface.text({titleX, y},
                     inkcell::text::truncate(e.title, titleW), st);
        if (twoCol) {
            std::string sm = e.summary;
            if (sm.empty()) sm = e.status;
            surface.text({summaryX, y},
                         inkcell::text::truncate(sm, std::max(4, listW - (summaryX - frame.x) - 1)),
                         (sel ? theme::text() : theme::dim()).with_bg(rowBg.bg));
        }
        ++y;
    }
    // Scroll hint for list when clipped.
    if (static_cast<int>(vis.size()) > visible && twoCol && frame.w > 40) {
        std::string hint = std::to_string(selPos + 1) + "/" + std::to_string(vis.size());
        int hw = static_cast<int>(inkcell::text::display_width(hint));
        surface.text({frame.x + listW - hw - 1, footerRow}, hint, theme::dim());
    }

    if (twoCol) {
        const auto* e = dash.selectedEval();
        const int dx = frame.x + listW + 3;
        const int dy0 = frame.y + 3;
        const int dw = detailW - 1;
        const int dh = frame.bottom() - dy0 - 1;
        // Vertical hairline divider.
        for (int yy = frame.y + 2; yy < frame.bottom(); ++yy)
            surface.put({dx - 2, yy}, "│", theme::dim());
        if (e && dw >= 24 && dh >= 6) {
            surface.fill({dx, dy0, dw, dh}, " ", theme::panel_bg());
            int dy = dy0;
            // Title + kind/size on one hierarchy block.
            surface.text({dx, dy++}, inkcell::text::truncate(e->title, dw), theme::bright());
            {
                auto ks = kindStyle(e->kind, true);
                std::string meta = e->kind + "  ·  " + e->status;
                surface.text({dx, dy}, inkcell::text::truncate(meta, dw - 12), ks);
                std::string sz = chat::fmtCompactBytes(static_cast<int>(e->bytes));
                int sw = static_cast<int>(inkcell::text::display_width(sz));
                if (dw > sw + 4)
                    surface.text({dx + dw - sw, dy}, sz, theme::dim());
                ++dy;
            }
            surface.text({dx, dy++}, inkcell::text::truncate(e->relPath, dw), theme::dim());
            if (!e->summary.empty() && dy < dy0 + dh - 2) {
                auto lines = chat::wrapWordsLossless(e->summary, dw);
                for (int i = 0; i < static_cast<int>(lines.size()) && i < 3; ++i) {
                    if (dy >= dy0 + dh - 2) break;
                    surface.text({dx, dy++}, lines[static_cast<size_t>(i)], theme::text());
                }
            }
            if (dy < dy0 + dh - 1) {
                {
                    std::string rule;
                    for (int i = 0; i < std::max(0, dw - 1); ++i) rule += "─";
                    surface.text({dx, dy++}, rule, theme::dim());
                }
            }
            // Preview pane with scroll + key/value tinting.
            std::vector<std::string> plines;
            if (!dash.evalPreview.empty()) {
                std::istringstream ps(dash.evalPreview);
                std::string line;
                while (std::getline(ps, line)) {
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    plines.push_back(line);
                }
            }
            int previewH = std::max(0, dy0 + dh - dy);
            if (previewH > 0) {
                std::string label = "PREVIEW";
                surface.text({dx, dy}, label, theme::dim());
                if (!plines.empty()) {
                    int total = static_cast<int>(plines.size());
                    int maxScroll = std::max(0, total - (previewH - 1));
                    int scroll = std::max(0, std::min(dash.evalPreviewScroll, maxScroll));
                    std::string pos = std::to_string(scroll + 1) + "–" +
                                      std::to_string(std::min(total, scroll + previewH - 1)) +
                                      " / " + std::to_string(total);
                    int pw = static_cast<int>(inkcell::text::display_width(pos));
                    if (dw > pw + 10)
                        surface.text({dx + dw - pw, dy}, pos, theme::dim());
                    ++dy;
                    previewH = std::max(0, previewH - 1);
                    for (int i = 0; i < previewH; ++i) {
                        int li = scroll + i;
                        if (li >= total) break;
                        const std::string& raw = plines[static_cast<size_t>(li)];
                        std::string shown = inkcell::text::truncate(raw, dw - 1);
                        // Tint key: value lines (cases preview) and comments/rules.
                        size_t lead = shown.find_first_not_of(' ');
                        std::string leadStr = lead == std::string::npos ? std::string() : shown.substr(0, lead);
                        std::string body = lead == std::string::npos ? std::string() : shown.substr(lead);
                        if (body.rfind("  - ", 0) == 0 || body.rfind("- ", 0) == 0) {
                            surface.text({dx, dy}, inkcell::text::truncate(leadStr + "-", dw),
                                         theme::cyan());
                            surface.text({dx + static_cast<int>(leadStr.size()) + 1, dy},
                                         inkcell::text::truncate(body.substr(body.rfind("- ") + 2), std::max(0, dw - static_cast<int>(leadStr.size()) - 1)),
                                         theme::text());
                        } else if (!body.empty() && (body[0] == '#' || body.rfind("//", 0) == 0)) {
                            surface.text({dx, dy}, shown, theme::muted());
                        } else {
                            auto colon = body.find(':');
                            if (colon != std::string::npos && colon > 0 && colon < 20 &&
                                body.find(' ', colon) == std::string::npos) {
                                surface.text({dx, dy},
                                             inkcell::text::truncate(leadStr + body.substr(0, colon + 1), dw),
                                             theme::amber());
                                int kx = dx + static_cast<int>(inkcell::text::display_width(leadStr + body.substr(0, colon + 1)));
                                if (kx < dx + dw)
                                    surface.text({kx, dy},
                                                 inkcell::text::truncate(body.substr(colon + 1), dw - (kx - dx)),
                                                 theme::text());
                            } else {
                                surface.text({dx, dy}, shown,
                                             body.rfind("expect:", 0) == 0 ? theme::green() : theme::text());
                            }
                        }
                        ++dy;
                    }
                    if (total > (previewH + 1)) {
                        int sbH = std::max(1, (previewH * previewH) / std::max(1, total));
                        int sbY = dy0 + dh - previewH + (scroll * std::max(0, previewH - sbH)) /
                                                           std::max(1, maxScroll);
                        for (int yy = dy0 + dh - previewH; yy < dy0 + dh; ++yy)
                            surface.put({dx + dw - 1, yy},
                                        (yy >= sbY && yy < sbY + sbH) ? "│" : "┆", theme::dim());
                    }
                }
            }
        }
    }
    surface.text({frame.x, footerRow},
                 inkcell::text::truncate(
                     "j/k select  ·  f filter  ·  PgUp/PgDn preview  ·  Enter reload  ·  y yank  ·  r refresh  ·  ? keys",
                     frame.w),
                 theme::italic_dim());
}

inline void MainScene::drawSettings(inkcell::Surface& surface, inkcell::Rect frame) const {
    // Settings surface is the inkcell SettingsPage widget, as in the calendar
    // daily-driver: sections, search, inline edit, confirm modals and YAML
    // round-trip all live in the widget. Leviathan only supplies the bindings
    // (see src/ui/model/settings_page_model.hpp).
    auto& page = model_->settingsPage;
    if (!model_->settingsPageReady) {
        model::initSettingsPage(page, *model_);
        model_->settingsPageReady = true;
    }
    {
        const auto& up = uiPrefShadow();
        auto& st = page.style_mut();
        st.layout = static_cast<inkcell::widgets::LayoutVariant>(
            std::max(0, std::min(4, up.settingsLayout)));
        st.toggle = static_cast<inkcell::widgets::ToggleVariant>(
            std::max(0, std::min(2, up.settingsToggle)));
        st.cycle = static_cast<inkcell::widgets::CycleVariant>(
            std::max(0, std::min(3, up.settingsCycle)));
        st.highlight = static_cast<inkcell::widgets::RowHighlight>(
            std::max(0, std::min(2, up.settingsHighlight)));
        st.show_yaml_keys = up.settingsShowYaml;
        st.show_defaults = up.settingsShowDefaults;
        st.show_inspector = up.settingsShowInspector;
    }
    page.draw(surface, frame, theme::activeInkcellTheme(), true);
}


inline void MainScene::drawWorkflowStage(inkcell::Surface& surface, inkcell::Rect frame,
                       const catalog::ManifestEntry& m, float tsec) const {
    components::drawWorkflowDetail(surface, frame, m, *model_, tsec);
}
}  // namespace leviathan::ui::scenes
