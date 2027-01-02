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
    float t = static_cast<float>(now - dash.selAnimStartMs) / static_cast<float>(std::max(1, motion::ms(120)));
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
// What the old bar counted for each page: how many, which filter, which view.
inline std::string MainScene::pageFacts() const {
    using S = model::DashboardSection;
    const auto& d = model_->dashboard;
    const std::string gap = "   ";
    switch (d.section) {
        case S::Sessions: {
            int armed = 0;
            for (const auto& s : d.sessions) armed += s.id == d.armedSessionId && s.turnCount == 0;
            std::string out = homeui::plural(static_cast<long long>(d.sessions.size()) - armed, "session");
            if (armed) out += gap + "1 waiting for its first turn";
            // Counted when drawn: a turn can end, and a message can expire, with the page open.
            std::vector<LiveRow> open = d.open;  // the armed one is counted above
            if (armed) open.erase(std::remove_if(open.begin(), open.end(), [&](const LiveRow& r) { return r.id == d.armedSessionId; }), open.end());
            if (!open.empty()) out += gap + homeui::openSummary(open, gap);
            return out + gap + (d.showArchivedSessions ? "archived" : d.showSubSessions ? "sub-agents nested" : "sub-agents hidden");
        }
        case S::Relics: {
            int up = 0;
            for (const auto& kv : d.relicHealth) up += kv.second;
            std::string out = homeui::plural(static_cast<long long>(d.manifests.size()), "relic");
            if (!d.relicHealth.empty()) out += gap + std::to_string(up) + " up" + gap + std::to_string(d.relicHealth.size() - static_cast<size_t>(up)) + " down";
            return out + (d.manifestTree ? gap + "tree" : "");
        }
        case S::Manifests:
        case S::Tools:
        case S::Feeds:
        case S::Workflows: {
            const char* what = d.section == S::Tools ? "tool" : d.section == S::Feeds ? "feed" : d.section == S::Workflows ? "workflow" : "manifest";
            std::string out = homeui::plural(static_cast<long long>(d.manifests.size()), what);
            if (d.section == S::Manifests && !d.manifestFilter.empty()) out += gap + d.manifestFilter + "s only";
            if (!d.tagFilter.empty()) out += gap + "#" + d.tagFilter;
            return out + (d.manifestTree ? gap + "tree" : "");
        }
        case S::Evals:
            return homeui::plural(static_cast<long long>(d.evals.size()), "eval") + gap +
                   (d.evalRoot.empty() ? std::string("no evals folder") : chat::shortHomePath(d.evalRoot));
        case S::Settings: {
            const int n = model_->settingsPageReady ? model_->settingsPage.changedIn("") : 0;
            return n ? std::to_string(n) + " changed from a fresh install" : "";
        }
        default: return "";
    }
}

inline void MainScene::drawAppBar(inkcell::Surface& surface, const layout::HubFrame& frame) const {
    const inkcell::Rect bar = frame.bar;
    detail::ScopedProbe probe("appbar");
    const auto& dash = model_->dashboard;
    const bool home = dash.section == model::DashboardSection::Home;

    std::string right = nonempty(model_->agentModel, nonempty(cfg_.model, "no model"));
    if (model_->uiDevMode)
        right += "   " + std::to_string(model_->devFrameMs) + "ms" +
                 (model_->devFps > 0.f ? " " + std::to_string(static_cast<int>(model_->devFps + .5f)) + "fps" : " idle");
    int lim = bar.right();
    if (bar.w >= 44) {
        lim = theme::inkRight(surface, bar.right(), bar.y, right, theme::dim(), bar.x + 24) - 2;
        lim = theme::inkRight(surface, lim, bar.y, activeName(), theme::muted(), bar.x + 24) - 2;
        if (std::any_of(dash.open.begin(), dash.open.end(), [](const LiveRow& r) { return r.state == LiveState::Running; }))
            lim = theme::inkRight(surface, lim, bar.y, homeui::spin(model::DashboardState::nowMs()),
                                  theme::green(), bar.x + 24) - 2;
    }

    const bool mark = home && dash.homeStyle == static_cast<int>(homeui::HomeStyle::Bridge) && uiPrefShadow().homeLogo != 2 &&
                      homeui::bridgeShowsMark(frame.content.w, frame.content.h, gfx::pixelTextWidth(homeui::kMark));
    int x = bar.x;
    if (!mark)
        x = theme::inkFit(surface, x, bar.y, lim - x,
                          fx::decode(home ? homeui::kMark : model::sectionDisplayName(dash.section),
                                     model::DashboardState::nowMs() - dash.navAnimStartMs, motion::ms(260)), theme::bright()) + 2;
    std::string sub;
    auto st = theme::muted();
    if (dash.manifestImportMode) {
        sub = "import from " + dash.manifestImportBuffer + "█";
        st = theme::text();
    } else if (!model_->launchError.empty()) {
        sub = model_->launchError;
        st = theme::red();
    } else if (dash.searchMode || (!dash.searchQuery.empty() && dash.noticeExpireAtMs <= 0)) {
        sub = "/" + dash.searchQuery + (dash.searchMode ? "█" : "");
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
    } else {
        sub = pageFacts();
    }
    theme::inkFit(surface, x, bar.y, lim - x - 1, sub, st);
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
        std::string foot;
        if (total > bodyH)
            foot += "[" + std::to_string(scroll) + "/" + std::to_string(maxScroll) + "]";
        if (!model_->manifestDebugFlash.empty()) foot += (foot.empty() ? "" : "   ") + model_->manifestDebugFlash;
        surface.text({frame.x, fy}, inkcell::text::truncate(foot, width), theme::dim());
    }
}

inline void MainScene::drawGitGraph(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("git.graph");
    surface.fill(frame, " ", theme::panel_bg());
    const int width = std::max(10, frame.w);
    int y = frame.y;
    surface.text({frame.x, y}, "GIT GRAPH  ·  read-only repository view", theme::bright());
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
        std::string foot;
        if (total > bodyH)
            foot += "[" + std::to_string(scroll) + "/" + std::to_string(maxScroll) + "]";
        if (!model_->gitGraphFlash.empty()) foot += (foot.empty() ? "" : "   ") + model_->gitGraphFlash;
        surface.text({frame.x, fy}, inkcell::text::truncate(foot, width), theme::dim());
    }
}

inline void MainScene::drawSessionTree(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("sessions.tree");
    surface.fill(frame, " ", theme::panel_bg());
    const int width = std::max(10, frame.w);
    int y = frame.y;
    surface.text({frame.x, y}, "SESSION TREE  ·  forks / subagents", theme::bright());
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
        std::string foot;
        if (total > bodyH)
            foot += "[" + std::to_string(sel + 1) + "/" + std::to_string(total) + "]";
        if (!model_->sessionTreeFlash.empty()) foot += (foot.empty() ? "" : "   ") + model_->sessionTreeFlash;
        surface.text({frame.x, fy}, inkcell::text::truncate(foot, width), theme::dim());
    }
}

inline void MainScene::sectionHead(inkcell::Surface& surface, inkcell::Rect frame, const std::string& title,
                 const std::string& /*subtitle*/) const {
    // No static legends — keys live in the dynamic ? help sheet.
    surface.text({frame.x, frame.y}, title, theme::bright());
}

inline void MainScene::metricTile(inkcell::Surface& surface, inkcell::Rect r, const std::string& label,
                const std::string& value, inkcell::Style valueSt) const {
    // Borderless tile — no ─ box chrome
    surface.fill(r, " ", theme::panel_2());
    surface.text({r.x + 2, r.y + 1}, inkcell::text::truncate(label, r.w - 4), theme::dim());
    surface.text({r.x + 2, r.y + 2}, inkcell::text::truncate(value, r.w - 4), valueSt);
}

inline homeui::HomeSnap MainScene::homeSnap() const {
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
    {
        const auto& p = uiPrefShadow();
        S.logo = static_cast<homeui::Logo>(std::max(0, std::min(2, p.homeLogo)));
        homeui::homeFacts().want(p.homeMachine, p.homeRepo);
        if (p.homeRepo) S.repo = homeui::homeFacts().repo();
        if (p.homeMachine) S.machine = homeui::homeFacts().machine();
        if (!S.repo.name.empty()) S.panels.push_back(homeui::Panel::Repo);
        if (S.machine.memAll > 0) S.panels.push_back(homeui::Panel::Machine);
        if (p.homeDays && !dash.sessions.empty()) S.panels.push_back(homeui::Panel::Days);
        if (p.homeAgents && !dash.sessions.empty()) S.panels.push_back(homeui::Panel::Agents);
    }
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
    return S;
}

inline void MainScene::drawHome(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("home.page");
    auto& dash = model_->dashboard;
    const homeui::HomeSnap S = homeSnap();
    homeui::drawHomePage(surface, frame, static_cast<homeui::HomeStyle>(dash.homeStyle), S, dash.hubEntryT());
    // The preview lands from a worker; ask for the frame that shows it.
    if (homeui::previewCache().busy()) dash.selAnimStartMs = S.now - 60;
}


inline void MainScene::drawSessions(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("sessions.page");
    const auto& dash = model_->dashboard;

    // Wide: list beside the selected session's last exchange. Medium: list over
    // two lines about the selection. Narrow: one line per session.
    enum class Tier { Wide, Medium, Narrow };
    const Tier tier = frame.w >= 104 ? Tier::Wide : frame.w >= 60 ? Tier::Medium : Tier::Narrow;
    const std::time_t wall = std::time(nullptr);

    int y = frame.y;
    if (dash.sessions.empty()) {
        theme::inkFit(surface, frame.x + 1, y, frame.w - 2,
                      dash.searchQuery.empty() ? "Nothing here yet." : "Nothing matches.",
                      theme::muted());
        return;
    }

    // ── Ordering: open first, by number, then most recently touched; sub-agent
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
        const LiveRow *la = dash.openRow(sa.id), *lb = dash.openRow(sb.id);
        if (la && lb) return la < lb;  // the order in dash.open
        if (la || lb) return la != nullptr;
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
    const int detailW = tier == Tier::Wide ? std::max(36, frame.w * 43 / 100) : 0;
    const int listW = frame.w - detailW - (detailW ? 4 : 0);
    const int listBottom = frame.bottom() - (tier == Tier::Medium && frame.h >= 10 ? 3 : 0);
    const int agentW = tier == Tier::Narrow ? 0 : std::min(14, listW / 5);
    const int right = frame.x + listW - 1;
    const int xTurns = right - 8;                      // right edge of the turn count
    const int idW = listW >= 96 ? 28 : 0;
    const int xId = xTurns - 5 - idW;
    const int xAgent = (idW ? xId - 2 : xTurns - 5) - agentW;
    const int titleEnd = (agentW ? xAgent : right - 7) - 1;

    if (tier != Tier::Narrow && frame.h >= 8) {
        theme::ink(surface, {frame.x + 2, y}, "Session", theme::dim());
        theme::inkFit(surface, xAgent, y, agentW, "Agent", theme::dim());
        if (idW) theme::ink(surface, {xId, y}, "Id", theme::dim());
        theme::inkRight(surface, xTurns, y, "Turns", theme::dim());
        theme::inkRight(surface, right, y, "Last", theme::dim());
        ++y;
    }

    // ── List ──────────────────────────────────────────────────────────────
    const int total = static_cast<int>(order.size());
    int selPos = 0;
    for (int i = 0; i < total; ++i)
        if (order[static_cast<size_t>(i)] == dash.sessionIndex) { selPos = i; break; }
    const int listTop = y, visible = std::max(1, listBottom - y);
    const int start = homeui::firstRecent(total, visible, selPos);
    const auto* sel = dash.selectedSession();
    for (int row = start; row < total && y < listBottom; ++row, ++y) {
        const int i = order[static_cast<size_t>(row)];
        const auto& s = dash.sessions[static_cast<size_t>(i)];
        const bool on = i == dash.sessionIndex;
        const LiveRow* open = dash.openRow(s.id);
        const homeui::LiveMark mark = open ? homeui::liveMark(*open, model::DashboardState::nowMs()) : homeui::LiveMark{};
        const bool armed = s.id == dash.armedSessionId && s.turnCount == 0;
        const bool child = s.isSubagent() || s.isFork();
        if (on)
            homeui::selectBar(surface, {frame.x, y, listW, 1}, {frame.x, listTop, listW, listBottom - listTop});

        int x = frame.x + 2;
        if (child) {
            const bool last = row + 1 >= total || !(dash.sessions[static_cast<size_t>(order[static_cast<size_t>(row + 1)])].isSubagent() ||
                                                    dash.sessions[static_cast<size_t>(order[static_cast<size_t>(row + 1)])].isFork());
            x = theme::ink(surface, {x, y}, last ? "└ " : "├ ", theme::dim());
        }
        if (const int n = dash.openNumber(s.id)) x = theme::ink(surface, {x, y}, std::to_string(n) + " ", theme::dim());
        if (open && !armed) x = theme::ink(surface, {x, y}, mark.mark, mark.style) + 1;
        else if (armed) x = theme::ink(surface, {x, y}, "○ ", theme::amber());
        if (!armed && dash.favoriteSessionIds.count(s.id)) x = theme::ink(surface, {x, y}, "★ ", theme::amber());

        std::string title = armed ? "New session, starts on the first turn" : homeui::sessionTitle(s);
        if (s.isSubagent()) title = nonempty(s.subName, nonempty(s.agentName, title));
        else if (!armed && s.title.empty()) title = "untitled " + suffix(s.id);
        auto st = on ? theme::bright() : child ? theme::muted() : open ? theme::text()
                  : theme::text().with_fg(theme::mix(theme::muted().fg, theme::text().fg, .55f));
        if (armed) st = theme::amber_soft();
        theme::inkFit(surface, x, y, titleEnd - x, title, st);

        if (agentW) {
            theme::inkFit(surface, xAgent, y, agentW, s.isSubagent() ? "sub-agent" : s.isFork() ? "fork" : nonempty(s.agentName, "?"),
                          theme::dim());
            if (idW) theme::inkFit(surface, xId, y, idW, s.id, theme::dim());
            if (!armed) theme::inkRight(surface, xTurns, y, std::to_string(s.turnCount), theme::dim());
        }
        theme::inkRight(surface, right, y, open ? mark.word : homeui::shortAge(homeui::parseIso(s.updated), wall),
                        open ? mark.style : theme::dim());
    }
    if (start > 0) theme::inkRight(surface, frame.x + listW, listTop, "↑", theme::cyan_soft());
    if (start + visible < total) theme::inkRight(surface, frame.x + listW, listBottom - 1, "↓", theme::cyan_soft());
    if (!sel || tier == Tier::Narrow) return;

    // ── Selection ─────────────────────────────────────────────────────────
    const bool renaming = !dash.renameSessionId.empty() && dash.renameSessionId == sel->id;
    const bool describing = !dash.describeSessionId.empty() && dash.describeSessionId == sel->id;
    auto editor = [&](int x, int yy, int w) {
        const std::string& buf = renaming ? dash.renameBuffer : dash.describeBuffer;
        theme::lift(surface, {x, yy, w, 1}, 1.f, .1f);
        const int tx = theme::ink(surface, {x + 1, yy}, renaming ? "Name  " : "About  ", theme::cyan_soft());
        // Keep the end of the line in view: that is where typing happens.
        std::string shown = buf;
        while (inkcell::text::display_width(shown) > w - (tx - x) - 3 && !shown.empty()) {
            shown.erase(0, 1);
            while (!shown.empty() && (static_cast<unsigned char>(shown[0]) & 0xC0) == 0x80) shown.erase(0, 1);
        }
        theme::ink(surface, {theme::ink(surface, {tx, yy}, shown, theme::bright()), yy}, "▊", theme::bright());
    };
    const std::string meta = nonempty(sel->agentName, "?") + "   " + nonempty(sel->model, "model unknown") + "   " +
                             homeui::plural(static_cast<long long>(sel->turnCount), "turn");

    if (tier == Tier::Medium) {
        if (listBottom == frame.bottom()) return;
        const int py = frame.bottom() - 2;
        if (renaming || describing) editor(frame.x, py, frame.w);
        else theme::inkFit(surface, frame.x + 2, py, frame.w - 3, homeui::sessionTitle(*sel), theme::bright());
        theme::inkFit(surface, frame.x + 2, py + 1, frame.w - 3, meta + "   " + sel->id, theme::dim());
        return;
    }

    const inkcell::Rect d{frame.right() - detailW, frame.y, detailW, frame.h};
    int dy = d.y;
    if (renaming) editor(d.x, dy++, d.w);
    else {
        int n = 0;
        for (const auto& ln : chat::wrapWordsLossless(homeui::sessionTitle(*sel), d.w)) {
            if (n++ >= 2) break;
            theme::inkFit(surface, d.x, dy++, d.w, ln, theme::bright());
        }
    }
    theme::inkFit(surface, d.x, dy++, d.w, meta, theme::dim());
    if (describing) editor(d.x, dy++, d.w);
    else if (!sel->description.empty())
        dy = homeui::paragraph(surface, d.x, dy, d.w, 2, sel->description, theme::muted());

    // Facts at the bottom, the conversation in between.
    std::vector<std::pair<std::string, std::string>> facts;
    facts.push_back({"id", sel->id});
    if (sel->isSubagent()) facts.push_back({"parent", sel->parentId});
    if (sel->isFork()) facts.push_back({"fork of", sel->forkedFrom});
    if (auto lc = dash.lastCompaction.find(sel->id); lc != dash.lastCompaction.end())
        facts.push_back({"compact", lc->second});
    const int factsH = static_cast<int>(facts.size());
    const int exchangeH = d.bottom() - factsH - 1 - (dy + 1);
    if (exchangeH >= 2) homeui::drawExchange(surface, {d.x, dy + 1, d.w, exchangeH}, *sel);
    int fy = d.bottom() - factsH;
    if (fy > dy)
        for (const auto& [k, v] : facts) {
            theme::ink(surface, {d.x, fy}, k, theme::dim());
            theme::inkFit(surface, d.x + 9, fy, d.w - 9, v, theme::dim());
            ++fy;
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

inline void MainScene::paintManifestDetail(inkcell::Surface& s, inkcell::Rect r, float,
                                           const catalog::ManifestEntry& m) const {
    if (r.w < 12 || r.h < 2) return;
    const std::string am = activeManifest(), an = activeName();
    const bool isLive = m.kind == "agent" && ((!am.empty() && m.path == am) || (!an.empty() && m.name == an));
    int y = r.y;
    const int nx = theme::inkFit(s, r.x, y, r.w, m.name, theme::bright());
    theme::inkFit(s, nx + 2, y, r.right() - nx - 2, m.version.empty() ? "" : "v" + m.version, theme::dim());
    ++y;
    std::string what = m.kind;
    if (!m.category.empty() && m.category != m.kind) what += "   " + m.category;
    if (m.builtin) what += "   builtin";
    if (isLive) what += "   running here";
    if (y < r.bottom()) theme::inkFit(s, r.x, y++, r.w, what, theme::kindAccent(m.kind, false));
    const std::string about = !m.summary.empty() ? m.summary : m.description;
    if (!about.empty() && r.bottom() - y >= 3) {
        ++y;
        y = homeui::paragraph(s, r.x, y, r.w, std::min(5, r.bottom() - y), about, theme::text());
    }

    // Facts, one per row. Only what this module actually declares.
    std::vector<std::pair<std::string, std::string>> facts;
    auto add = [&](const std::string& k, const std::string& v) { if (!v.empty()) facts.push_back({k, v}); };
    if (m.kind == "agent" && (!m.provider.empty() || !m.model.empty()))
        add("engine", nonempty(m.provider, "?") + "/" + nonempty(m.model, "?"));
    std::vector<std::string> eps;
    if (m.kind == "relic") {
        eps = m.endpoints;
        if (eps.empty() && model_->dashboard.relicRun.relicName == m.name) eps = model_->dashboard.relicRun.endpoints;
        refreshRelicHealthIfStale(const_cast<model::DashboardState&>(model_->dashboard));
        const auto& hc = model_->dashboard.relicHealth;
        auto hit = hc.find(m.name);
        add("health", hit == hc.end() ? "not registered" : hit->second ? "up" : "down");
        for (size_t i = 0; i < eps.size(); ++i) add(i ? "" : "endpoints", eps[i]);
        if (eps.empty()) add("endpoints", "none declared");
    }
    add("runtime", m.runtime);
    add("entry", m.entrypoint);
    for (const auto& kv : m.extraMeta) {
        const auto colon = kv.find(':');
        if (colon == std::string::npos) { add("", kv); continue; }
        size_t v = colon + 1;
        while (v < kv.size() && kv[v] == ' ') ++v;
        const std::string k = kv.substr(0, colon);
        if (k != "runtime" && k != "entry" && k != "entrypoint") add(k, kv.substr(v));
    }
    add("part of", m.ownerName);
    int owned = 0;
    for (const auto& o : model_->dashboard.manifests)
        if (o.path != m.path && !m.path.empty() && o.ownerPath == m.path) ++owned;
    if (owned) add("brings", homeui::plural(owned, "module"));
    std::string tags;
    for (const auto& t : m.tags) tags += (tags.empty() ? "" : " ") + t;
    add("tags", tags);
    std::string root = m.manifestsRoot.empty() ? std::string() : std::filesystem::path(m.manifestsRoot).filename().string();
    add("file", m.relPath.empty() ? m.path : root.empty() ? m.relPath : root + "/" + m.relPath);
    if (!m.source.empty() && m.source != "override") add("source", m.source);

    if (r.bottom() - y >= 2) ++y;
    const int end = r.bottom(), label = std::min(12, r.w / 3);
    for (const auto& [k, v] : facts) {
        if (y >= end) break;
        theme::inkFit(s, r.x, y, label - 1, k, theme::dim());
        auto st = theme::muted();
        if (k == "health") st = v == "up" ? theme::green() : v == "down" ? theme::red() : theme::dim();
        const bool wrap = k == "tags" || k == "file";
        y = homeui::paragraph(s, r.x + label, y, r.w - label, std::min(wrap ? 2 : 1, end - y), v, st);
    }
}

inline void MainScene::drawManifests(inkcell::Surface& surface, inkcell::Rect frame,
                                     const std::string& title, bool showKindChips) const {
    detail::ScopedProbe probe("manifests.page");
    const auto& dash = model_->dashboard;
    auto L = layout::manifestLayoutFor(frame.w);

    (void)title;
    int y = frame.y;

    // One filter row. On Manifests the digits pick a kind; on the kind pages
    // the categories are shown for orientation.
    std::vector<components::Chip> chips;
    if (showKindChips) {
        chips.push_back({"0", "all", dash.allManifestsTotal, dash.manifestFilter.empty()});
        const auto& facets = model::DashboardState::kindFacets();
        for (size_t i = 1; i < facets.size() && i <= 9; ++i) {
            auto it = dash.kindCountsCache.find(facets[i]);
            chips.push_back({std::to_string(i), facets[i], it == dash.kindCountsCache.end() ? 0 : it->second,
                             dash.manifestFilter == facets[i]});
        }
    }
    if (!chips.empty()) components::drawFilterRow(surface, {frame.x, y++, frame.w, 1}, chips);
    // Categories with their counts; the lit one is the facet in force.
    std::map<std::string, int> cats;
    for (const auto& m : dash.manifests) ++cats[m.category];
    if ((cats.size() > 1 && frame.h >= 16) || !dash.tagFilter.empty()) {
        // Biggest first, whole names only, the rest as a count.
        std::vector<std::pair<std::string, int>> row(cats.begin(), cats.end());
        std::stable_sort(row.begin(), row.end(), [&](const auto& a, const auto& b) {
            const bool fa = a.first == dash.tagFilter, fb = b.first == dash.tagFilter;
            return fa != fb ? fa : a.second > b.second;
        });
        int x = frame.x;
        size_t i = 0;
        for (; i < row.size(); ++i) {
            const std::string n = std::to_string(row[i].second);
            const int w = inkcell::text::display_width(row[i].first) + static_cast<int>(n.size()) + 3;
            if (x + w + (i + 1 < row.size() ? 9 : 0) > frame.right()) break;
            const bool lit = row[i].first == dash.tagFilter;
            if (lit) theme::lift(surface, {x, y, w, 1}, 1.f, .17f);
            const int nx = theme::ink(surface, {x + 1, y}, row[i].first, lit ? theme::bright() : theme::amber_soft());
            theme::ink(surface, {nx + 1, y}, n, theme::dim());
            x += w + 1;
        }
        if (i < row.size()) theme::ink(surface, {x + 1, y}, "+" + std::to_string(row.size() - i) + " more", theme::dim());
        ++y;
    }
    if (y > frame.y && frame.h >= 14) ++y;

    if (dash.manifests.empty()) {
        bool filtered = !dash.tagFilter.empty() || !dash.searchQuery.empty() ||
                        (dash.section == model::DashboardSection::Manifests &&
                         !dash.manifestFilter.empty());
        if (filtered) {
            surface.text({frame.x, y++},
                         "Nothing matches the filter.",
                         theme::amber());
        } else if (dash.section == model::DashboardSection::Relics) {
            surface.text({frame.x, y++}, "No relic manifests discovered.", theme::amber());
            if (y < frame.bottom())
                surface.text({frame.x, y++},
                             "Add a module under manifests/relics/<name>/relic.yml "
                             "(or a lab overlay). It shows up on reload.",
                             theme::dim());
        } else if (dash.section == model::DashboardSection::Feeds) {
            surface.text({frame.x, y++}, "No feed manifests discovered.", theme::amber());
            if (y < frame.bottom())
                surface.text({frame.x, y++},
                             "Add a module under manifests/feeds/<name>/feed.yml "
                             "(or a lab overlay). It shows up on reload.",
                             theme::dim());
        } else if (dash.section == model::DashboardSection::Tools) {
            surface.text({frame.x, y++}, "No tool manifests discovered.", theme::amber());
            if (y < frame.bottom())
                surface.text({frame.x, y++},
                             "Add a module under manifests/tools/<name>/tool.yml. It shows up on reload.",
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
                            g + "  " + std::to_string(groupCounts[g]), -1});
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

    const int rowsTop = y;
    for (int ri = start; ri < static_cast<int>(rows.size()) && y < listBottom; ++ri) {
        const auto& row = rows[static_cast<size_t>(ri)];
        if (row.header) {
            theme::inkFit(surface, frame.x + 1, y++, listW - 1, row.text, theme::amber_soft());
            continue;
        }
        const auto& m = dash.manifests[static_cast<size_t>(row.idx)];
        bool selected = row.idx == dash.manifestIndex;
        const bool wasPrev = swiping && row.idx == dash.cardPrevIndex;
        bool active =
            m.kind == "agent" && ((!an.empty() && m.name == an) || (!am.empty() && m.path == am));

        int rowX = frame.x + (selected ? nudge : (wasPrev ? -nudge / 2 : 0));
        int rowW = std::max(8, listW - (rowX - frame.x));
        if (selected) homeui::selectBar(surface, {frame.x, y, listW, 1}, {frame.x, rowsTop, listW, listBottom - rowsTop});
        else if (active) theme::ink(surface, {rowX, y}, "●", theme::green());
        // name · kind · what it is. The tree carries ownership; the kind word
        // only shows where kinds are mixed.
        const int depth = std::max(0, std::min(3, m.depth));
        int nx = rowX + 2 + depth * 2;
        if (depth > 0) {
            const bool more = ri + 1 < static_cast<int>(rows.size()) && !rows[static_cast<size_t>(ri + 1)].header &&
                              dash.manifests[static_cast<size_t>(rows[static_cast<size_t>(ri + 1)].idx)].depth >= m.depth;
            theme::ink(surface, {nx - 2, y}, more ? "├" : "└", theme::dim());
        }
        const int nameW = std::min(34, std::max(18, rowW * 2 / 5));
        const int kindW = showKindChips && rowW >= 40 ? 10 : 0;
        const int nameEnd = rowX + 2 + nameW;
        auto nameSt = selected ? theme::bright() : depth ? theme::muted()
                      : theme::text().with_fg(theme::mix(theme::muted().fg, theme::text().fg, .7f));
        int after = theme::inkFit(surface, nx, y, nameEnd - nx - 1, m.name, nameSt);
        if (m.kind == "workflow") {
            const auto run = model_->workflowRun.snapshot();
            if (run.live && (run.path == m.path || run.name == m.name))
                theme::ink(surface, {after + 1, y}, homeui::spin(model::DashboardState::nowMs()), theme::green());
        }
        if (m.kind == "relic") {
            auto hit = dash.relicHealth.find(m.name);
            if (hit != dash.relicHealth.end())
                theme::inkFit(surface, after + 1, y, nameEnd - after - 2, hit->second ? "● up" : "○ down",
                              hit->second ? theme::green() : theme::red());
        }
        if (kindW) theme::inkFit(surface, nameEnd, y, kindW - 1, m.kind, theme::kindAccent(m.kind, false));
        const int sx = nameEnd + kindW;
        int ex = rowX + rowW - 1;
        if (L.showTagColumn && rowW >= 96 && !m.tags.empty()) {
            std::string tags;
            for (const auto& t : m.tags) {
                if (inkcell::text::display_width(tags) + inkcell::text::display_width(t) + 2 > L.tagColMax) break;
                tags += (tags.empty() ? "" : "  ") + t;
            }
            ex = theme::inkRight(surface, ex, y, tags, theme::violet_soft(), sx + 24) - 2;
        }
        std::string about = homeui::oneLine(nonempty(m.summary, m.runtime), 240);
        if (m.kind == "relic" && !m.endpoints.empty())
            about = homeui::plural(static_cast<long long>(m.endpoints.size()), "endpoint") + (about.empty() ? "" : "   " + about);
        theme::inkFit(surface, sx, y, ex - sx, about, theme::dim());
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

    const auto* sel = dash.selectedManifest();
    if (!sel) return;
    // The detail follows the cursor with a short nudge, no card, no shadow.
    const inkcell::Rect card = L.showDetail ? inkcell::Rect{det.x + 1, det.y, det.w - 1, det.h}
                                            : inkcell::Rect{det.x + 1, det.y + 1, det.w - 2, det.h - 1};
    // Cards swipe on a soft arc, the old one leaving as the new one lands. No
    // box: each layer clears its own patch of the sheet and fades with its pose.
    auto layer = [&](const catalog::ManifestEntry& m, components::CardPose pose) {
        auto clip = surface.scoped_clip(card);
        const inkcell::Rect r{pose.x, pose.y, card.w, card.h};
        const int x0 = std::max(r.x, card.x), x1 = std::min(r.right(), card.right());
        const int y0 = std::max(r.y, card.y), y1 = std::min(r.bottom(), card.bottom());
        if (x1 <= x0 || y1 <= y0) return;
        surface.fill({x0, y0, x1 - x0, y1 - y0}, " ", theme::panel_bg());
        paintManifestDetail(surface, {r.x + 1, r.y, r.w - 1, r.h}, pose.alpha, m);
        if (pose.alpha >= .995f) return;
        for (int yy = y0; yy < y1; ++yy)
            for (int xx = x0; xx < x1; ++xx) {
                const inkcell::Cell c = surface.cell({xx, yy});
                if (c.continuation || c.glyph == " ") continue;
                surface.put({xx, yy}, c.glyph, c.style.with_fg(theme::mix(c.style.bg, c.style.fg, pose.alpha)));
            }
    };
    if (swiping && dash.cardPrevIndex >= 0 && dash.cardPrevIndex < static_cast<int>(dash.manifests.size())) {
        layer(dash.manifests[static_cast<size_t>(dash.cardPrevIndex)], components::outgoingPose(card, dash.cardAnimDir, cardT));
        layer(*sel, components::incomingPose(card, dash.cardAnimDir, cardT));
    } else {
        layer(*sel, {card.x, card.y, 1.f});
    }
}

inline void MainScene::drawTools(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("tools.page");
    drawManifests(surface, frame, "Tools", /*showKindChips=*/false);
}

inline void MainScene::drawRelics(inkcell::Surface& surface, inkcell::Rect frame) const {
    auto& dash = model_->dashboard;
    refreshRelicHealthIfStale(dash);
    detail::ScopedProbe probe("relics.page");
    drawManifests(surface, frame, "Relics", /*showKindChips=*/false);
}

inline void MainScene::drawFeeds(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("feeds.page");
    drawManifests(surface, frame, "Feeds", /*showKindChips=*/false);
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

    if (wfs.empty()) {
        surface.text({frame.x, frame.y + 4}, "No workflows in manifests/.", theme::amber());
        if (frame.y + 5 < frame.bottom())
            surface.text({frame.x, frame.y + 5},
                         "Add manifests/workflows/<name>/workflow.yml. It shows up on reload.",
                         theme::dim());
        return;
    }

    int y = frame.y;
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
        surface.text({frame.x + 2 + indent, r0}, inkcell::text::truncate(head, listW - 14 - indent),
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
            surface.text({frame.x + listW - 1 - rw, r0}, rr,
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

    int y = frame.y;
    {
        std::vector<components::Chip> chips{{"", "all", static_cast<int>(dash.evals.size()), dash.evalFilter.empty()}};
        for (const char* k : {"case", "scenario", "result", "script", "doc"})
            if (auto it = kindCounts.find(k); it != kindCounts.end() && it->second > 0)
                chips.push_back({"", k, it->second, dash.evalFilter == k});
        components::drawFilterRow(surface, {frame.x, y, frame.w, 1}, chips);
        if (!dash.evalRoot.empty() && frame.w > 100)
            theme::inkRight(surface, frame.right(), y, chat::shortHomePath(dash.evalRoot), theme::dim(), frame.x + 60);
        y += frame.h >= 14 ? 2 : 1;
    }

    if (dash.evals.empty()) {
        surface.text({frame.x, y + 1}, "No evals found.", theme::text());
        surface.text({frame.x, y + 2}, "  expected evals/ with cases.json, scenarios/, results/, scripts",
                     theme::muted());
        surface.text({frame.x, y + 3}, "  r  refresh after adding eval files", theme::muted());
        return;
    }

    const int footerRow = frame.bottom();
    const bool twoCol = frame.w >= 104;
    const int detailW = twoCol ? std::min(64, std::max(36, frame.w / 2 + 2)) : 0;
    const int listW = twoCol ? frame.w - detailW - 3 : frame.w;
    const int listBottom = footerRow;
    const int kindW = 9;
    const int titleX = frame.x + 2 + kindW;
    const int listAvail = listW - 2 - kindW - 2;
    const int titleW = twoCol ? std::min(30, std::max(12, listAvail / 2)) : std::max(10, listAvail);
    const int summaryX = titleX + titleW + 2;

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
        surface.text({frame.x + listW - hw - 1, footerRow - 1}, hint, theme::dim());
    }

    if (twoCol) {
        const auto* e = dash.selectedEval();
        const int dx = frame.x + listW + 3;
        const int dy0 = frame.y + (frame.h >= 14 ? 2 : 1);
        const int dw = detailW - 1;
        const int dh = frame.bottom() - dy0;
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
            if (dy < dy0 + dh - 1) ++dy;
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
                std::string label = "Preview";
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
}

inline void MainScene::drawSettings(inkcell::Surface& surface, inkcell::Rect frame) const {
    model::openSettings(*model_);
    const auto& prefs = uiPrefShadow();
    if (!prefs.settingsClassic) {
        settings::draw(surface, frame, model_->settingsPage, model_->settingsView,
                       {prefs.settingsShowInspector, prefs.settingsShowYaml, prefs.settingsShowDefaults,
                        [this](inkcell::Surface& s, inkcell::Rect r, const settings::Item& it) {
                            const bool seen = it.key == "look.theme" || (it.key.rfind("chat.", 0) == 0 && it.key != "chat.prompt_history_scope" && it.key != "chat.field_bg");
                            return seen ? chatSample_.draw(s, r, *model_) : 0;
                        }});
        return;
    }
    auto& page = model_->settingsClassicPage;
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
    // The widget draws every unselected label in the muted tone, which is most
    // of the page: give it the readable one.
    inkcell::Theme skin = theme::activeInkcellTheme();
    skin.palette.text_muted = theme::muted().fg;
    page.draw(surface, frame, skin, true);
}


inline void MainScene::drawWorkflowStage(inkcell::Surface& surface, inkcell::Rect frame,
                       const catalog::ManifestEntry& m, float tsec) const {
    components::drawWorkflowDetail(surface, frame, m, *model_, tsec);
}
}  // namespace leviathan::ui::scenes
