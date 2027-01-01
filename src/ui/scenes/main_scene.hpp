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
#include "src/ui/components/pill_nav.hpp"
#include "src/ui/components/workflow_canvas.hpp"
#include "src/ui/components/workflow_rail.hpp"
#include "src/ui/components/workflow_run.hpp"
#include "src/ui/gfx/blit.hpp"
#include "src/ui/gfx/field_raster.hpp"
#include "src/ui/gfx/shaders_dedsec.hpp"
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
        // Vet-fix: phantom-live UX guard. The hub used to inherit a stale
        // `model_->running = true` carry-over after a previous turn that
        // crashed before TurnDone got published. Reconcile against the
        // bridge's authoritative snapshot so the dashboard never shows
        // "● live" before the operator actually sent anything.
        {
            auto snap = bridge_.snapshot();
            if (!snap.running) {
                model_->running = false;
                if (model_->status.empty() || model_->status == "cancelling")
                    model_->status = "ready";
            }
        }
        bumpNotice();
        highlightActiveAgent();
    }

    // The engine tick drives the pill thumb: Tabs never reads a clock itself.
    void on_tick(inkcell::Tick t) override {
        BaseScene::on_tick(t);
        pill_.on_tick(t.now_ms);
        syncPill();
        if (pill_.animating() && t.clock) t.clock->mark();  // keep frames coming while it slides
    }

    bool on_key(const inkcell::KeyEvent& event) override;
    void draw(inkcell::Surface& surface) const override {
        const auto ask = askOverlay(surface);
        auto& dash = model_->dashboard;
        // Home has a full Tiny/Portrait solver; allow narrow/tall terminals
        // there (operator asked any aspect/size). Other hub pages keep a
        // practical minimum until their layouts are similarly adaptive.
        if (dash.section == model::DashboardSection::Home) {
            if (layout::render_min_size_notice(surface, 44, 12)) return;
        } else if (layout::render_min_size_notice(surface, 80, 18)) {
            return;
        }
        surface.clear(theme::base_bg());

        const auto full = surface.bounds();
        // Horizontal breathing; bottom keeps 1px page padding. Nav pill floats
        // above the stage (does not own a permanent chrome strip).
        inkcell::Rect page{full.x + 2, full.y + 1, std::max(1, full.w - 4),
                           std::max(1, full.h - 2)};  // 1-cell bottom pad

        const auto tier = layout::densityOf(page.w);
        dash.tickNotice();  // flash TTL — context notices (bumpNotice) stay
        const float tsec = gfx::nowSeconds();
        const int tvar = gfx::themeVariantIndex();

        // ── Chrome visibility ─────────────────────────────────────────────
        // Zen: hide app bar + auto-hide pill. Nav activity briefly resurfaces both.
        const bool pillMaster = model_->navPillEnabled;
        const int hideMs = model_->navPillHideMs;
        const bool zen = model_->zenMode;
        // Seed the clock once, but never while the operator has explicitly hidden
        // the chrome (zen on): reseeding would instantly mark it hot again.
        if (dash.lastNavActivityMs <= 0 && !dash.chromeHiddenNow)
            dash.lastNavActivityMs = model::DashboardState::nowMs();
        const int64_t idle =
            model::DashboardState::nowMs() - dash.lastNavActivityMs;
        const bool navHot = !dash.chromeHiddenNow &&
                            (dash.focus == model::DashboardFocus::Dock ||
                             dash.navAnimating() ||
                             (hideMs > 0 ? idle < hideMs : true));

        // App bar: always on when not zen; in zen only while nav is "hot"
        // (sticky context notices must NOT pin the header open — the pill and
        // header retract together; transient notices use the flash line).
        bool wantBar = model_->headerVisible && (!zen || navHot || dash.searchMode);
        // Pill: master off → never; zen → only when hot (or never-hide=0 → always).
        bool wantPill = pillMaster;
        if (pillMaster && zen) {
            wantPill = (hideMs <= 0) ? true : navHot;
        }
        {
            float target = wantPill ? 1.f : 0.f;
            if (std::fabs(dash.pillRevealTo - target) > 0.01f) dash.requestPillReveal(target);
        }
        const float pillReveal = pillMaster ? dash.pillRevealT() : 0.f;

        // Cold-start entry: whole hub content slides up + fades in via y offset.
        const float entry = dash.hubEntryT();
        const int entryLift = static_cast<int>(std::lround((1.f - entry) * 6.f));

        gfx::drawFieldBg(surface, full, tvar, tsec);

        // App bar height: 2 rows when shown, 0 in deep zen.
        if (wantBar) {
            // Slide bar in from above during entry / zen resurface.
            inkcell::Rect barPage = page;
            if (entryLift > 0) barPage.y += entryLift;
            drawAppBar(surface, barPage, tier);
        } else if (!dash.notice.empty() || !model_->launchError.empty()) {
            // Deep zen still needs operator feedback — one dim flash line at top.
            std::string line = !model_->launchError.empty()
                                   ? ("error  " + model_->launchError)
                                   : dash.notice;
            auto st = !model_->launchError.empty() ? theme::red() : theme::dim();
            surface.text({page.x, page.y},
                         inkcell::text::truncate(line, page.w), st);
        }

        // Stage fills remaining page; pill floats over bottom.
        const int pillBodyH = 3;
        int stageTop = page.y + (wantBar ? 3 : (dash.notice.empty() && model_->launchError.empty() ? 0 : 1));
        if (entryLift > 0) stageTop += entryLift;
        int stageBot = page.bottom();
        const int reservedForPill =
            static_cast<int>(std::lround(pillReveal * (pillBodyH + 1)));
        int contentBot = stageBot - reservedForPill;
        int stageH = std::max(6, contentBot - stageTop);
        inkcell::Rect stage{page.x, stageTop, page.w, stageH};
        gfx::drawBorderlessPanel(surface, stage, theme::panel_bg());

        inkcell::Rect content{stage.x + 3, stage.y + 1, std::max(1, stage.w - 6),
                              std::max(1, stage.h - 2)};
        const int maxSlide = std::max(4, std::min(12, content.h / 3));
        int yOff = dash.pageSlideRows(maxSlide);
        if (yOff != 0) {
            inkcell::Rect slid = content;
            slid.y += yOff;
            slid.h = std::max(1, content.h - yOff);
            drawContent(surface, slid);
        } else {
            drawContent(surface, content);
        }

        // Floating nav pill — draw last so it sits above the stage.
        if (pillMaster && pillReveal > 0.02f) {
            const bool dockFocused = dash.focus == model::DashboardFocus::Dock;
            const int restBottomY = page.bottom() - 1;
            const int hiddenBottomY = page.bottom() + pillBodyH;
            int pillBottomY = static_cast<int>(
                std::lround(hiddenBottomY + (restBottomY - hiddenBottomY) * pillReveal));
            // Entry: pill rides up with the hub.
            if (entryLift > 0) pillBottomY += entryLift;

            // (nav-key legend removed — the pill dock already labels every
            // segment with its key; a duplicate hint row was redundant).

            syncPill();
            pill_.pill_colors(components::pillColors(dockFocused));
            inkcell::widgets::WidgetState pillState;
            pillState.focused = dockFocused;
            pill_.draw(surface, {page.x, pillBottomY - (pillBodyH - 1), page.w, pillBodyH},
                       pillState, pillTheme());
        }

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
            chat::drawHelpOverlay(
                surface, full, model::sectionHelpRegistry(dash.section),
                (std::string("HELP  ·  ") + model::sectionDisplayName(dash.section)).c_str(),
                model_->helpOpenedAtMs > 0 ? (model::DashboardState::nowMs() - model_->helpOpenedAtMs) : int64_t{100000});
        components::drawCmdPalette(surface, full, model_->cmdPalette);
    }

   private:
    // The hub dock. Dock order is visual (Home centered); keys still jump by
    // section via the existing dispatch, so Tabs' own key handling stays off.
    // Selection mirrors the model (navigationIndex); the thumb slide runs over
    // the same duration as the page slide so the two finish together.
    static inkcell::widgets::Tabs makePill() {
        inkcell::widgets::Tabs t;
        t.skin(inkcell::widgets::TabsSkin::Pill)
            .number_keys(false)
            .animation_ms(model::DashboardState::navAnimDurationMs);
        for (const auto& [key, label] : {std::pair<const char*, const char*>{"a", "Manifests"},
                                         {"t", "Tools"},
                                         {"l", "Relics"},
                                         {"f", "Feeds"},
                                         {"g", "Home"},
                                         {"s", "Sessions"},
                                         {"w", "Workflows"},
                                         {"e", "Evals"},
                                         {"?", "Settings"}})
            t.tab(label, key);
        return t;
    }

    // Only consulted for hover tint and unset colours; the dock sets its own colours.
    static const inkcell::Theme& pillTheme() {
        static const inkcell::Theme t = inkcell::Theme::deep_space();
        return t;
    }

    void syncPill() const { pill_.select(model_->dashboard.navigationIndex); }

    mutable inkcell::widgets::Tabs pill_ = makePill();

    // Draw panels — definitions in hub_draw.hpp
    void drawAppBar(inkcell::Surface& surface, inkcell::Rect page, layout::DensityTier tier) const;
    void drawContent(inkcell::Surface& surface, inkcell::Rect frame) const;
    void sectionHead(inkcell::Surface& surface, inkcell::Rect frame, const std::string& title,
                     const std::string& subtitle) const;
    void metricTile(inkcell::Surface& surface, inkcell::Rect r, const std::string& label,
                    const std::string& value, inkcell::Style valueStyle) const;
    void drawHome(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawSessions(inkcell::Surface& surface, inkcell::Rect frame) const;
    void paintManifestDetail(inkcell::Surface& s, inkcell::Rect inner, float alpha,
                             const catalog::ManifestEntry& m) const;
    void drawManifests(inkcell::Surface& surface, inkcell::Rect frame,
                       const std::string& title = "Manifests", bool showKindChips = true,
                       const std::string& legendOverride = {}) const;
    void drawTools(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawRelics(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawFeeds(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawWorkflows(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawManifestDebug(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawGitGraph(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawSessionTree(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawEvals(inkcell::Surface& surface, inkcell::Rect frame) const;
    void drawSettings(inkcell::Surface& surface, inkcell::Rect frame) const;
    // Shared kind-list helper for Tools / Relics hub pages.
    void drawKindRegistry(inkcell::Surface& surface, inkcell::Rect frame, const char* kind,
                          const char* title, const char* legend) const;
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
        if (dash.searchMode) {
            dash.notice = "search: " + dash.searchQuery;
            return;
        }
        // Section context for the app-bar subline. No keybind advertisements
        // here (search state lives in the page body); state only.
        const bool kindPage =
            dash.section == model::DashboardSection::Tools ||
            dash.section == model::DashboardSection::Relics ||
            dash.section == model::DashboardSection::Feeds ||
            dash.section == model::DashboardSection::Workflows;
        if (dash.section == model::DashboardSection::Manifests || kindPage) {
            dash.notice = std::to_string(dash.manifests.size()) + " shown";
            if (!dash.manifestFilter.empty()) dash.notice += " · " + dash.manifestFilter;
            if (!dash.tagFilter.empty()) dash.notice += " · #" + dash.tagFilter;
        } else if (dash.section == model::DashboardSection::Sessions) {
            dash.notice = std::to_string(dash.sessions.size()) + " sessions";
            dash.notice += dash.showSubSessions ? " · sub-agents nested" : " · sub-agents hidden";
        } else if (dash.section == model::DashboardSection::Settings) {
            dash.notice = "ui.json + settings.yml";
        } else {
            dash.notice.clear();  // Home — app bar pulse is enough
        }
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

    // Session/workflow ops — definitions in hub_session_ops.hpp
    bool workflowSelectionActive() const;
    void activate();
    void queueWorkflowRun(const catalog::ManifestEntry& m);
    void queueToolRun(const catalog::ManifestEntry& m);
    void queueRelicRun(const catalog::ManifestEntry& m);
    void resumeLastWorkflow();
    void resumeSelectedSession();
    void createSession();
    void killLiveSession();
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
#include "src/ui/scenes/hub_keys.hpp"
