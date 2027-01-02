#pragma once
// =============================================================================
// InkcellRuntime — single place for wake/tick coalesce + session flush RAII (F5)
// Product owns domain; this owns the inkcell Engine glue Leviathan kept re-copying.
// =============================================================================

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "inkcell/app.hpp"
#include "src/core/agent.hpp"
#include "src/session/controller.hpp"
#include "src/ui/bridge/agent_bridge.hpp"
#include "src/ui/gfx/field_raster.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/ui/model/ui_prefs.hpp"

namespace leviathan::ui {

// ── Session flush (explicit + atexit safety net) ─────────────────────────────

inline void flushAgentSession(Agent& agent, const std::string& sessionId, bool ephemeral) {
    // Drain async ui_timeline first when we have an id — even if save is skipped.
    if (!sessionId.empty() && !ephemeral && !session::activeSession().isEphemeral())
        session::AsyncUiTimelineWriter::instance().flush();
    if (ephemeral || sessionId.empty()) return;
    if (session::activeSession().isEphemeral()) return;
    agent.saveSession(sessionId);
    session::AsyncUiTimelineWriter::instance().flush();
}

namespace flush {

struct State {
    std::mutex mtx;
    Agent* agent = nullptr;
    std::string sessionId;
    std::string cfgSessionId;
    bool active = false;
};

inline State& state() {
    static State s;
    return s;
}

inline void activate(Agent& agent, const std::string& cfgSessionId) {
    std::lock_guard<std::mutex> g(state().mtx);
    state().agent = &agent;
    state().cfgSessionId = cfgSessionId;
    state().active = true;
}

inline void setActiveSession(const std::string& sessionId) {
    std::lock_guard<std::mutex> g(state().mtx);
    state().sessionId = sessionId;
}

inline void disarm() {
    std::lock_guard<std::mutex> g(state().mtx);
    state().active = false;
}

inline void runOnce() {
    Agent* a = nullptr;
    bool wasActive = false;
    {
        std::lock_guard<std::mutex> g(state().mtx);
        wasActive = state().active;
        a = state().agent;
        state().active = false;
    }
    if (!wasActive || a == nullptr) return;
    std::string sid = session::activeSession().get();
    if (sid.empty()) {
        std::lock_guard<std::mutex> g(state().mtx);
        sid = state().sessionId.empty() ? state().cfgSessionId : state().sessionId;
    }
    flushAgentSession(*a, sid, session::activeSession().isEphemeral());
    session::AsyncUiTimelineWriter::instance().flush();
}

inline void installAtexit() {
    static std::once_flag once;
    std::call_once(once, []() { std::atexit(&runOnce); });
}

}  // namespace flush

// RAII: activate flush on construct, flush+disarm on destroy if still armed.
// Use around every app.run() so SIGINT atexit path and normal return both work.
class SessionFlushGuard {
   public:
    SessionFlushGuard(Agent& agent, std::string cfgSessionId, bool noSession)
        : agent_(&agent), cfgSessionId_(std::move(cfgSessionId)), noSession_(noSession) {
        flush::installAtexit();
        flush::activate(*agent_, cfgSessionId_);
    }

    SessionFlushGuard(const SessionFlushGuard&) = delete;
    SessionFlushGuard& operator=(const SessionFlushGuard&) = delete;

    ~SessionFlushGuard() {
        if (!armed_) return;
        finish(/*model=*/nullptr);
    }

    void setSessionId(const std::string& sid) { flush::setActiveSession(sid); }

    // Normal exit: sync model id, flush, disarm (atexit becomes no-op).
    void finish(const std::shared_ptr<ShellModel>& model) {
        if (!armed_) return;
        armed_ = false;
        if (model && !model->activeSessionId.empty())
            session::activeSession().set(model->activeSessionId, noSession_);
        std::string sid = session::activeSession().get();
        if (sid.empty() && model)
            sid = model->activeSessionId.empty() ? cfgSessionId_ : model->activeSessionId;
        if (sid.empty()) sid = cfgSessionId_;
        flushAgentSession(*agent_, sid, noSession_ || session::activeSession().isEphemeral());
        if (model) model->persistUiTimelineFlush();
        flush::setActiveSession(sid);
        flush::disarm();
    }

    // Hot-swap: point atexit at a new live agent without finishing.
    void rebind(Agent& agent, const std::string& sessionId) {
        agent_ = &agent;
        flush::activate(agent, sessionId);
        if (!sessionId.empty()) flush::setActiveSession(sessionId);
    }

   private:
    Agent* agent_ = nullptr;
    std::string cfgSessionId_;
    bool noSession_ = false;
    bool armed_ = true;
};

// ── Engine tick / wake (COOKBOOK: coalesce on tick, not on wake) ─────────────

// Extra tick work after drain + pendingRoute handling (one-shot exit, REPL workers).
using TickHook = std::function<void(inkcell::App&, ShellModel&, AgentBridge&)>;

// Wire wake_fd + 33ms tick: drain bridge once per frame; route pendingRoute.
// Do not drain on wake — that is the wake-storm anti-pattern.
inline void installCoalescedTick(inkcell::App& app, AgentBridge& bridge,
                                 const std::shared_ptr<ShellModel>& model,
                                 TickHook extra = {}) {
    app.engine().input_poll_ms(16).wake_fd(bridge.wakeFd()).on_wake([]() {});
    model->wakeHook = [&bridge]() { bridge.wakeNow(); };
    // Frame profiler -> model. Cheap (two stores); no redraw requested.
    app.engine().on_frame_end([model](const inkcell::FrameStats& fs) {
        // LEVIATHAN_FRAME_LOG=/tmp/f.log appends one line per presented frame so
        // per-section draw cost can be attributed without a profiler.
        const char* logPath = std::getenv("LEVIATHAN_FRAME_LOG");
        static const int logMinMs = [] { const char* e = std::getenv("LEVIATHAN_FRAME_LOG_MS"); return e ? std::atoi(e) : 4; }();
        if (logPath && logPath[0] && fs.frame_ms >= logMinMs) {
            if (FILE* f = std::fopen(logPath, "a")) {
                std::fprintf(f, "%d ms draw=%d fps=%.0f  section=%s%c", fs.frame_ms, fs.draw_ms, fs.fps,
                             model::dashboardSectionName(model->dashboard.section), 10);
                std::fclose(f);
            }
        }
        model->devFps = fs.fps;
        model->devFrameMs = fs.frame_ms;
    });
    // Idle-skip is legal only if live chrome marks. Field / palette / notice
    // used to freeze after the first present (one key → one frame → still).
    app.engine().skip_idle_draw(true);
    app.engine().on_tick([model, &bridge, &app, extra = std::move(extra)](inkcell::Tick t) {
        model->drain(model->bridge ? *model->bridge : bridge);  // the session in front
        if (model->fullFrameRequested) {
            app.engine().request_full_frame();
            model->fullFrameRequested = false;
        }
        bool live = model->running || model->routeTicks > 0;
        {
            // The background answers what happens to the session in front.
            static std::string whose;
            static bool ran = false, asked = false;
            const bool same = whose == model->activeSessionId;
            const float y = model->activePage == "Chat" ? .93f : .3f;
            if (same && model->running && !ran) fx::ripple(.5f, y, theme::green().fg);
            if (same && !model->running && ran)
                model->failed ? fx::ripple(.05f, .97f, theme::red().fg, 1.4f) : fx::ripple(.05f, .97f, theme::cyan().fg);
            if (same && model->askActive && !asked) fx::ripple(.5f, .8f, theme::amber().fg, 1.2f);
            whose = model->activeSessionId, ran = model->running, asked = model->askActive;
        }
        // Shell escape worker (!cmd / !!cmd) signals via atomic only — keep
        // ticking until drain() lands the Log row (otherwise idle-skip parks
        // and output never appears until the next keypress).
        if (!model->shellBusyCmd.empty())
            live = true;
        if (model->cmdPalette.active()) live = true;
        if (model->dashboard.noticeExpireAtMs > 0) live = true;
        if (model->dashboard.navAnimating() || motion::alive()) live = true;
        if (model->dashboard.rowAnimActive()) live = true;
        // Slide/entry animations move whole rows; diff spans at span edges
        // can miss tail cells of moved text (ghost fragments). Heal with ONE
        // full frame when the animation completes (edge trigger) — issuing
        // one per tick flashed the screen for the whole animation.
        {
            static thread_local bool animWasActive = false;
            const bool animActive = model->dashboard.navAnimating() ||
                                    model->dashboard.cardAnimating() ||
                                    model->dashboard.hubEntryT() < 1.f;
            if (!animActive && animWasActive)
                app.engine().request_full_frame();
            animWasActive = animActive;
        }
        {
            const int64_t now = model::DashboardState::nowMs();
            if (model->lastKeyMs == 0 || model->activePage != "Dashboard") model->lastKeyMs = now;
            if (!model->idleShown && model->idleMinutes > 0 && !model->cmdPalette.active() && !model->helpVisible &&
                !model->dashboard.homePrompt && now - model->lastKeyMs > int64_t{60000} * model->idleMinutes) {
                model->idleShown = true;
                live = true;
            }
            // With the field off nothing else repaints the clock, or the machine panel.
            static int64_t lastClock = 0;
            const bool machine = model->dashboard.section == model::DashboardSection::Home && uiPrefShadow().homeMachine;
            const int64_t tick = now / (machine ? 1500 : 5000);
            if (model->activePage == "Dashboard" && tick != lastClock) {
                lastClock = tick;
                live = true;
            }
        }
        // Help sheet open animation is time-driven; without a mark the
        // idle-skip parks it at the first frame (openFrac stuck at 0.24).
        if (model->helpVisible && model->helpOpenedAtMs > 0 &&
            model::DashboardState::nowMs() - model->helpOpenedAtMs <
                std::max<int64_t>(300, motion::ms(ui::uiPrefShadow().overlayAnimMs)))
            live = true;
        if (gfx::fieldEnabled() && gfx::fieldAnimated()) {
            // Every page sits on the field now; only a chat with its underlay
            // switched off has nothing to animate. Match the configured bucket
            // interval (speed-adjusted).
            const bool fieldVisible = model->cmdPalette.active() || model->activePage != "Chat" ||
                                      model->chatFieldEnabled;
            if (fieldVisible) {
                static uint64_t lastFieldMark = 0;
                const uint64_t interval = static_cast<uint64_t>(std::max(16, gfx::fieldAnimIntervalMs()));
                if (t.now_ms - lastFieldMark >= interval) {
                    lastFieldMark = t.now_ms;
                    live = true;
                }
            }
        }
        // Zen auto-hide is time-driven, so the retraction must be able to
        // paint itself when the idle timer expires. Without a mark here the
        // loop parked and the bars only dropped on the next keypress, which
        // made navPillHideMs look dead.
        if (model->zenMode &&
            (model->dashboard.pillRevealTo > 0.01f || model->dashboard.pillRevealT() > 0.01f))
            live = true;
        if (live) {
            if (t.clock) t.clock->mark();
            else app.engine().clock().mark();
        }
        // Extra first so hub launch/submit can set pendingRoute same frame.
        if (extra) extra(app, *model, bridge);
        const PendingRoute route = model->pendingRoute;
        if (route == PendingRoute::None) return;
        model->clearRoute();
        if (!model->pageKindCycleRoute) {
            model->pageKindList = false;
            model->detailFromKindList = false;
        }
        model->pageKindCycleRoute = false;
        if (pendingRoutePersistBefore(route)) {
            model->persistUiTimeline();
            // Route transitions are the only place a quit can happen, so this is
            // where app state must reach disk: cursor, filter, theme, chrome. Any
            // quit path (q, sys.quit, a scene action) funnels through here.
            persistUiPrefs(*model);
        }
        const char* action = pendingRouteAction(route);
        if (action && action[0]) app.engine().post_action(inkcell::Action{action});
    });
}

}  // namespace leviathan::ui
