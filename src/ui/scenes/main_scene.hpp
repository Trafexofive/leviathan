#pragma once
// Dashboard hub — tight IA, operable facets, real agent launch.
// Pill: Home · Sessions · Manifests · Settings
// ctrl-j = prev · ctrl-k = next (inverted). Enter on agent = hot-swap launch.

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

#include "base_scene.hpp"
#include "inkcell/runtime/engine.hpp"
#include "src/ui/scenes/chat_sample.hpp"
#include "src/ui/model/settings_table.hpp"
#include "src/core/agent.hpp"
#include "src/session/controller.hpp"
#include "src/session/manager.hpp"
#include "src/ui/assets/glyphs.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "src/ui/model/section_help.hpp"
#include "src/ui/components/card_swipe.hpp"
#include "src/ui/components/chips.hpp"
#include "src/ui/components/chrome.hpp"
#include "src/ui/components/cmd_palette.hpp"
#include "src/ui/components/workflow_canvas.hpp"
#include "src/ui/components/workflow_rail.hpp"
#include "src/ui/components/workflow_run.hpp"
#include "src/ui/gfx/blit.hpp"
#include "src/ui/gfx/field_raster.hpp"
#include "src/ui/gfx/shaders_dedsec.hpp"
#include "src/ui/components/dock.hpp"
#include "src/ui/components/pill_nav.hpp"
#include "src/ui/home/home_view.hpp"
#include "src/ui/settings/view.hpp"
#include "src/ui/layout/hub_layout.hpp"
#include "src/ui/theme/glass.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/ui/layout/density.hpp"
#include "src/ui/layout/sbtui_layout.hpp"
#include "src/ui/model/dashboard_controller.hpp"
#include "src/ui/model/ui_prefs.hpp"
#include "src/ui/model/workflow_runner.hpp"
#include "src/ui/model/manifest_debug_model.hpp"
#include "src/ui/model/git_graph_model.hpp"
#include "src/ui/model/session_tree_model.hpp"
#include "src/workflows/workflow_engine.hpp"

namespace leviathan::ui::scenes {

class MainScene final : public BaseScene {
   public:
    using BaseScene::BaseScene;
    std::string name() const override { return "Dashboard"; }

    void on_enter() override {
        BaseScene::on_enter();
        loadUiPrefs();  // theme + shader + chrome prefs from ui.json
        applyUiPrefsToModel(*model_);
        model_->dashboard.bumpNavActivity();  // pill visible on hub enter
        model_->dashboard.startHubEntry();    // smooth cold-start slide
        if (!cfg_.manifestDir.empty())
            model_->dashboard.manifestDir = cfg_.manifestDir;
        else if (!activeManifest().empty())
            model_->dashboard.manifestDir = activeManifest();
        else
            model_->dashboard.manifestDir.clear();
        model_->dashboard.refreshAll();
        model_->dashboard.focus = model::DashboardFocus::Content;
        model_->dashboard.searchMode = false;
        // A turn that died without a TurnDone must not stay "live" forever. Ask
        // the worker, not the event stream: a turn that has not said anything yet
        // is running too, and dropping it here let another session take its agent.
        if (!bridge_.turnActive() && !bridge_.snapshot().running) {
            model_->running = false;
            if (model_->status.empty() || model_->status == "cancelling") model_->status = "ready";
        }
        bumpNotice();
        highlightActiveAgent();
    }

    bool on_key(const inkcell::KeyEvent& event) override;
    void draw(inkcell::Surface& surface) const override {
        const auto ask = askOverlay(surface);
        auto& dash = model_->dashboard;
        // Home solves down to 24x8; the list pages still need room for a row.
        const bool home = dash.section == model::DashboardSection::Home;
        if (layout::render_min_size_notice(surface, home ? 24 : 44, home ? 8 : 12)) return;
        surface.clear(theme::base_bg());
        const auto full = surface.bounds();
        if (dash.section != model::DashboardSection::Settings) model_->settingsPageReady = model_->settingsClassicReady = false;  // read again next time
        dash.tickNotice();  // flash TTL; context notices (bumpNotice) stay

        if (model_->idleShown) {
            theme::stage(surface);
            homeui::drawIdle(surface, homeSnap());
            return;
        }

        // ── Chrome visibility ─────────────────────────────────────────────
        // Zen hides bar and dock; navigation brings them back briefly.
        const bool dockOn = model_->navPillEnabled;
        const int hideMs = model_->navPillHideMs;
        const bool zen = model_->zenMode;
        // Seed the clock once, but never while the operator has explicitly hidden
        // the chrome (zen on): reseeding would instantly mark it hot again.
        if (dash.lastNavActivityMs <= 0 && !dash.chromeHiddenNow)
            dash.lastNavActivityMs = model::DashboardState::nowMs();
        const int64_t idle = model::DashboardState::nowMs() - dash.lastNavActivityMs;
        const bool navHot = !dash.chromeHiddenNow &&
                            (dash.focus == model::DashboardFocus::Dock || dash.navAnimating() ||
                             (hideMs > 0 ? idle < hideMs : true));
        const bool wantDock = dockOn && (!zen || hideMs <= 0 || navHot);
        if (std::fabs(dash.pillRevealTo - (wantDock ? 1.f : 0.f)) > 0.01f)
            dash.requestPillReveal(wantDock ? 1.f : 0.f);
        const bool dockShown = dockOn && dash.pillRevealT() > 0.5f;
        // An error, a search or an import prompt must show even in deep zen.
        const bool wantBar = (model_->headerVisible && (!zen || navHot)) || dash.searchMode ||
                             dash.manifestImportMode || !model_->launchError.empty() ||
                             (zen && dash.noticeExpireAtMs > 0);

        // One sheet over the whole field: no frame, no boxes inside boxes.
        theme::stage(surface);

        const layout::HubFrame f =
            layout::solveHub(full.w, full.h, wantBar, !dockShown ? 0 : model_->dockStyle == 1 ? 3 : 1);
        if (f.bar.h) drawAppBar(surface, f);

        // Page slide: content travels with the dock marker. Clipped, so a page
        // in motion never paints over the chrome.
        {
            auto clip = surface.scoped_clip(f.content);
            inkcell::Rect c = f.content;
            const int yOff = dash.pageSlideRows(std::max(3, std::min(8, c.h / 4)));
            const int lift = static_cast<int>(std::lround((1.f - dash.hubEntryT()) * 4.f));
            c.y += std::max(0, yOff) + lift;
            // Height stays: a page must not re-solve its layout while it slides.
            if (dash.section == model::DashboardSection::Home && !model_->gitGraphOpen) {
                drawContent(surface, c);  // inks straight onto the veil
            } else {
                theme::Glass glass(surface, f.content);
                drawContent(surface, c);
            }
        }
        if (f.dock.h == 3) {
            syncPill(dash);
            const bool dockFocused = dash.focus == model::DashboardFocus::Dock;
            pill_.pill_colors(components::pillColors(dockFocused));
            inkcell::widgets::WidgetState st;
            st.focused = dockFocused;
            static const inkcell::Theme skin = inkcell::Theme::deep_space();
            pill_.draw(surface, f.dock, st, skin);
        } else if (f.dock.h)
            components::drawDock(surface, f.dock, dockItems(), takenKeys(dash.section), dash.navigationIndex, dash.navPrevIndex,
                                 dash.navAnimT(), dash.focus == model::DashboardFocus::Dock);

        // Diff ghosting heals on SECTION switches only. (Selection moves
        // requested full frames too until 2026-12-11 — that flashed the
        // whole screen on every j/k press.)
        {
            int secNow = static_cast<int>(dash.section);
            if (secNow != model_->lastDrawnSection) {
                // Immediate: full frame THIS present (no ghost cells on the
                // switch frame itself, not one tick later).
                if (model_->engineRef) model_->engineRef->request_full_frame();
                model_->lastDrawnSection = secNow;
            }
            model_->lastDrawnSessionIdx = dash.sessionIndex;
            model_->lastDrawnManifestIdx = dash.manifestIndex;
        }

        if (const char* dbg = std::getenv("LEVIATHAN_DUMP_CELLS")) {
            int dx0 = 0, dy0 = 0;
            if (std::sscanf(dbg, "%d,%d", &dx0, &dy0) == 2) {
                const auto& c = surface.cell({dx0, dy0});
                std::fprintf(stderr, "[cell %d,%d] glyph=%s span=%d cont=%d fg=%d,%d,%d bg=%d,%d,%d\n", dx0, dy0, c.glyph.c_str(), c.span, (int)c.continuation, c.style.fg.r, c.style.fg.g, c.style.fg.b, c.style.bg.r, c.style.bg.g, c.style.bg.b);
            }
        }

        // Contextual help last: it is modal-ish and must sit above the pill.
        if (model_->helpVisible)
            chat::drawHelpOverlay(surface, full, helpSheet(), model::helpOpenElapsed(model_->helpOpenedAtMs));
        components::drawCmdPalette(surface, full, model_->cmdPalette);
    }

   private:
    // The boxed pill with the sliding thumb (Settings, LOOK, Dock Style).
    static inkcell::widgets::Tabs makePill() {
        inkcell::widgets::Tabs t;
        t.skin(inkcell::widgets::TabsSkin::Pill).number_keys(false).animation_ms(model::DashboardState::navAnimDurationMs);
        for (const auto& it : dockItems()) t.tab(it.label, it.key);
        return t;
    }
    mutable inkcell::widgets::Tabs pill_ = makePill();

    // Dock order is visual (Home centred) and matches kPillOrder.
    static const std::vector<components::DockItem>& dockItems() {
        static const std::vector<components::DockItem> k = {
            {"a", "Manifests"}, {"t", "Tools"},    {"l", "Relics"},    {"f", "Feeds"}, {"o", "Home"},
            {"s", "Sessions"},  {"w", "Workflows"}, {"e", "Evals"},     {",", "Settings"}};
        return k;
    }

    // Dock letters this page uses for itself (hub_keys.hpp): there they do the
    // page's job, so neither the dock nor the "?" sheet may offer them as a jump.
    static std::string takenKeys(model::DashboardSection s) {
        using S = model::DashboardSection;
        switch (s) {
            case S::Sessions: return "tfe";   // tree, fork, export
            case S::Manifests: return "fe";   // next kind, export
            case S::Tools:
            case S::Relics:
            case S::Feeds: return "e";
            case S::Evals: return "f";
            case S::Settings: return "l";     // next value
            default: return "";
        }
    }
    void syncPill(const model::DashboardState& dash) const {
        const std::string taken = takenKeys(dash.section);
        pill_.select(dash.navigationIndex);
        if (taken == pillTaken_) return;
        pillTaken_ = taken;
        pill_.clear();
        for (const auto& it : dockItems())
            pill_.tab(it.label, taken.find(it.key[0]) == std::string::npos ? it.key : "·");
        pill_.select(dash.navigationIndex);  // clear() keeps the slide that just began
    }
    mutable std::string pillTaken_;
    mutable ChatSample chatSample_;  // Settings shows what its chat rows do

   public:
    components::HelpSheet helpSheet() const;

   private:
    // Draw panels — definitions in hub_draw.hpp
    void drawAppBar(inkcell::Surface& surface, const layout::HubFrame& frame) const;
    std::string pageFacts() const;
    void drawContent(inkcell::Surface& surface, inkcell::Rect frame) const;
    void sectionHead(inkcell::Surface& surface, inkcell::Rect frame, const std::string& title,
                     const std::string& subtitle) const;
    void metricTile(inkcell::Surface& surface, inkcell::Rect r, const std::string& label,
                    const std::string& value, inkcell::Style valueStyle) const;
    homeui::HomeSnap homeSnap() const;
    void drawHome(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawSessions(inkcell::Surface& surface, inkcell::Rect frame) const;
    void paintManifestDetail(inkcell::Surface& s, inkcell::Rect inner, float alpha,
                             const catalog::ManifestEntry& m) const;
    void drawManifests(inkcell::Surface& surface, inkcell::Rect frame,
                       const std::string& title = "Manifests", bool showKindChips = true) const;
    void drawTools(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawRelics(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawFeeds(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawWorkflows(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawManifestDebug(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawGitGraph(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawSessionTree(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawEvals(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawSettings(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawWorkflowStage(inkcell::Surface& surface, inkcell::Rect frame,
                           const catalog::ManifestEntry& m, float tsec) const;

    void runPaletteAction(const std::string& id) {
        if (id.rfind("shell:", 0) == 0) {
            chat::runBangCommand(*model_, "!" + id.substr(6));
            return;
        }
        auto& dash = model_->dashboard;
        if (id == "nav.home") {
            dash.select(model::DashboardSection::Home);
            model_->launchError.clear();
        } else if (id == "nav.sessions") {
            dash.select(model::DashboardSection::Sessions);
            model_->launchError.clear();
        } else if (id == "nav.manifests") {
            dash.select(model::DashboardSection::Manifests);
            dash.refreshManifests();
            model_->launchError.clear();
        } else if (id == "nav.tools") {
            dash.select(model::DashboardSection::Tools);
            dash.manifestFilter = "tool";
            dash.refreshManifests();
            model_->launchError.clear();
        } else if (id == "nav.relics") {
            dash.select(model::DashboardSection::Relics);
            dash.manifestFilter = "relic";
            dash.refreshManifests();
            model_->launchError.clear();
        } else if (id == "nav.feeds") {
            dash.select(model::DashboardSection::Feeds);
            dash.manifestFilter = "feed";
            dash.refreshManifests();
            model_->launchError.clear();
        } else if (id == "act.idle") {
            model_->idleShown = true;
        } else if (id == "act.home_style") {
            dash.select(model::DashboardSection::Home);
            dash.homeStyle = (dash.homeStyle + 1) % homeui::kHomeStyleN;
            persistUiPrefs(*model_);
        } else if (id == "nav.workflows") {
            dash.select(model::DashboardSection::Workflows);
            dash.manifestFilter = "workflow";
            dash.refreshManifests();
            model_->launchError.clear();
        } else if (id == "nav.evals") {
            dash.select(model::DashboardSection::Evals);
            dash.refreshEvals();
            model_->launchError.clear();
        } else if (id == "nav.help" || id == "nav.settings") {
            dash.select(model::DashboardSection::Settings);
            model_->launchError.clear();
        }
        else if (id == "nav.chat") model_->requestRoute(PendingRoute::Agent);
        else if (id == "nav.git") {
            auto info = model::buildGitGraph();
            model_->gitGraphOpen = true;
            model_->gitGraphScroll = 0;
            model_->gitGraphMaxScroll = 0;
            model_->gitGraphFlash.clear();
            model_->gitGraphLines = std::move(info.lines);
        }
        else if (id == "act.refresh") {
            dash.refreshAll();
            dash.flashNotice("refreshed");
        } else if (id == "act.theme") {
            theme::toggle();
            persistUiPrefs(*model_);
        } else if (id == "act.shader") {
            gfx::cycleField(1);
            persistUiPrefs(*model_);
        } else if (id == "act.shader_off") {
            gfx::setFieldEnabled(false);
            persistUiPrefs(*model_);
        } else if (id == "act.shader_on") {
            gfx::setFieldEnabled(true);
            persistUiPrefs(*model_);
        } else if (id == "act.launch" || id == "act.wf_run") activate();
        else if (id == "act.wf_stop") {
            model_->pendingStopWorkflow = true;
            model_->workflowRun.requestCancel();
            dash.flashNotice("stopping workflow…");
        } else if (id == "act.wf_resume") {
            resumeLastWorkflow();
        } else if (id == "nav.wf_facet") {
            dash.select(model::DashboardSection::Manifests);
            dash.manifestFilter = "workflow";
            dash.refreshManifests();
            dash.flashNotice("facet · workflow");
        } else if (id == "act.wf_canvas") {
            if (workflowSelectionActive()) {
                dash.wfCanvasExpanded = !dash.wfCanvasExpanded;
                dash.wfCanvasFocus = true;
                dash.flashNotice(dash.wfCanvasExpanded ? "infinite canvas" : "canvas docked");
            } else {
                dash.flashNotice("select a workflow first");
            }
        } else if (id == "sys.quit") model_->requestRoute(PendingRoute::Quit);
        bumpNotice();
    }
    std::string activeName() const {
        return !model_->agentName.empty() ? model_->agentName : nonempty(cfg_.agentName, "builtin");
    }
    std::string activeManifest() const {
        return !model_->activeManifestPath.empty() ? model_->activeManifestPath : cfg_.manifestPath;
    }

    void highlightActiveAgent() {
        const std::string am = activeManifest();
        const std::string an = activeName();
        if (am.empty() && an.empty()) return;
        for (int i = 0; i < static_cast<int>(model_->dashboard.manifests.size()); ++i) {
            const auto& m = model_->dashboard.manifests[static_cast<size_t>(i)];
            if (m.kind != "agent") continue;
            if ((!an.empty() && m.name == an) || (!am.empty() && m.path == am)) {
                model_->dashboard.manifestIndex = i;
                break;
            }
        }
    }

    void bumpNotice() {
        auto& dash = model_->dashboard;
        // Context lines are sticky (no TTL). Ephemeral feedback uses flashNotice.
        dash.noticeExpireAtMs = 0;
        // What the page holds is pageFacts(), counted when drawn. The notice is
        // only ever a message, and moving on clears it.
        dash.notice.clear();
    }

    static std::string suffix(const std::string& value) {
        if (value.empty()) return "none";
        return value.size() > 14 ? value.substr(value.size() - 14) : value;
    }
    static std::string basename(const std::string& path) {
        if (path.empty()) return "none";
        size_t slash = path.find_last_of('/');
        return slash == std::string::npos ? path : path.substr(slash + 1);
    }

    // Apply sessionCwd: stop any live session first (worker must die before
    // process CWD changes — otherwise in-flight tool results would arrive
    // after the chdir and confuse the operator about which workspace ran what).
    // Then expand ~ and chdir. Returns resolved absolute path on success,
    // empty string on failure (path invalid / chdir denied).
    std::string applySessionCwd() {
        // keepLiveOnCwdChange OFF (default): kill live + drop file.
        // ON: leave the live session alone — chat stays, tools see the new
        // CWD on their next call, activeSessionId is preserved.
        if (!model_->keepLiveOnCwdChange &&
            model_->running && !model_->activeSessionId.empty()) {
            if (model_->rootAgent)
                model_->rootAgent->requestStop(RunStopKind::Operator);
            else
                requestRunStop(RunStopKind::Operator);
            model_->running = false;
            model_->status = "stopped";
            session::activeSession().clear();
            model_->pendingSubmit.clear();
            if (model_->rootAgent) model_->rootAgent->clearHistory();
            std::string killedId = suffix(model_->activeSessionId);
            model_->activeSessionId.clear();
            model_->dashboard.flashNotice(
                "killed live " + killedId + " · cwd change");
        } else if (model_->keepLiveOnCwdChange && !model_->activeSessionId.empty()) {
            model_->dashboard.flashNotice("cwd · live kept in session");
        }
        if (model_->sessionCwd.empty()) return std::string();
        std::string target = expandHome(model_->sessionCwd);
        if (::chdir(target.c_str()) != 0) return std::string();
        char resolved[1024] = {0};
        if (::getcwd(resolved, sizeof(resolved) - 1)) {
            model_->dashboard.refreshSessions(
                session::SessionManager(), uiPrefShadow().globalSessions);
            return resolved;
        }
        return target;
    }


    int dashFocus() const { return model_->dashboard.settingsFocus; }

    static std::string upperCopy(const std::string& s) {
        std::string o = s;
        for (char& c : o) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return o;
    }

    // The agent is inside a turn, or still winding one down after a stop.
    // Nothing may point it at another session until this is false.
    bool agentBusy() const { return model_->running || bridge_.turnActive(); }

    // Session/workflow ops — definitions in hub_session_ops.hpp
    bool workflowSelectionActive() const;
    void openHelp();
    void settingsKeys(components::HelpSheet& h) const;
    void activate();
    void queueWorkflowRun(const catalog::ManifestEntry& m);
    void queueToolRun(const catalog::ManifestEntry& m);
    void queueRelicRun(const catalog::ManifestEntry& m);
    void resumeLastWorkflow();
    void resumeSelectedSession();
    void createSession();
    void submitHomePrompt();
    void stopSelectedTurn();
    void deleteOpenSession();
    void forkSelectedSession();
    void retitleSelectedSession();
    void exportSelectedSession();
    void deleteSelectedSession();
    void archiveSelectedSession();
    void restoreSelectedSession();
    void exportSelectedManifest();
    void archiveSelectedManifest();
    void importManifestFromPath(const std::string& source);

    void handle(const inkcell::Action& action) override {
        if (action.is("scroll.up")) model_->dashboard.moveNavigation(-1);
        else if (action.is("scroll.down")) model_->dashboard.moveNavigation(1);
    }
};

}  // namespace leviathan::ui::scenes

#include "src/ui/scenes/hub_draw.hpp"
#include "src/ui/scenes/hub_session_ops.hpp"
#include "src/ui/scenes/hub_help.hpp"
#include "src/ui/scenes/hub_keys.hpp"
