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

inline void MainScene::drawAppBar(inkcell::Surface& surface, inkcell::Rect page, layout::DensityTier tier) const {
    detail::ScopedProbe probe("appbar");
    auto bar = theme::panel_2();
    // Two rows only — no hairline under bar; wallpaper/ripple owns the gap.
    surface.fill({page.x, page.y, page.w, 2}, " ", bar);

    // Brand: LEVIATHAN bold (single word after cortex/mk3 drop)
    auto brand = theme::bright().with_bg(bar.bg);
    auto mk = theme::cyan().with_bg(bar.bg);
    surface.text({page.x, page.y}, "LEVIATHAN", brand);
    auto sec = theme::italic_accent().with_bg(bar.bg);
    surface.text({page.x + 9, page.y},
                 "  ·  " + std::string(model::dashboardSectionName(model_->dashboard.section)),
                 sec);

    // Right-hand identity block. It is right-aligned, so it MUST be measured
    // against the space left of the brand. The previous version aligned to
    // page.right() unconditionally: on a narrow page that x landed inside the
    // brand and printed through it (the LEVIATHAN/builtin-agent collision). It
    // also computed the same string twice, discarding the first result.
    const std::string section =
        "  ·  " + std::string(model::dashboardSectionName(model_->dashboard.section));
    const int leftW = inkcell::text::display_width("LEVIATHAN") +
                      inkcell::text::display_width(section) + 2;
    const int avail = page.w - leftW - 1;

    const std::string agent = activeName();
    const std::string provModel =
        nonempty(model_->agentProvider, nonempty(cfg_.provider, "?")) + "/" +
        nonempty(model_->agentModel, nonempty(cfg_.model, "?"));
    // Shed segments cheapest-first: density, then agent name, then the pair.
    // Frame readout. Presents-per-second is a poor headline: with
    // skip_idle_draw an idle app correctly presents almost nothing, so "2fps"
    // reads as broken when the loop is actually parked. Show the real cost
    // (work ms) always, and the rate only while something is animating.
    auto fpsTag = [&]() -> std::string {
        if (!model_->uiDevMode) return std::string();
        char buf[64];
        // Only a live turn or an in-flight nav slide counts as animating. The
        // pill being merely visible (reveal == 1) is not motion.
        const bool live = model_->running || model_->dashboard.navAnimating();
        if (model_->devFps <= 0.0f) {
            std::snprintf(buf, sizeof(buf), "  ·  idle %dms", model_->devFrameMs);
        } else if (live) {
            std::snprintf(buf, sizeof(buf), "  ·  %dms %0.0ffps", model_->devFrameMs,
                          model_->devFps);
        } else {
            std::snprintf(buf, sizeof(buf), "  ·  idle %dms", model_->devFrameMs);
        }
        return std::string(buf);
    };
    // Right block is section-dynamic (header overhaul): identity on Home,
    // live counts elsewhere. Page features (search keys etc.) stay in the
    // page body — never dumped into the header.
    const auto& dash = model_->dashboard;
    std::string right;
    switch (dash.section) {
        case model::DashboardSection::Home:
            right = agent + "  ·  " + provModel;
            break;
        case model::DashboardSection::Sessions: {
            int armed = 0;
            for (const auto& s : dash.sessions)
                if (s.id == dash.armedSessionId && s.turnCount == 0) ++armed;
            right = std::to_string(dash.sessions.size()) + " sessions";
            if (armed > 0) right += "  ·  " + std::to_string(armed) + " armed";
            if (model_->running) right += "  ·  live";
            break;
        }
        case model::DashboardSection::Manifests:
            right = std::to_string(dash.manifests.size()) + " manifests  ·  " +
                    (dash.manifestFilter.empty() ? std::string("all")
                                                 : dash.manifestFilter);
            break;
        case model::DashboardSection::Tools:
        case model::DashboardSection::Relics:
        case model::DashboardSection::Workflows:
            right = std::to_string(dash.manifests.size()) + "  ·  " +
                    dash.manifestFilter;
            break;
        case model::DashboardSection::Settings:
            right = "settings.yml";
            break;
    }
    right += fpsTag();
    if (avail > 0) {
        right = inkcell::text::truncate(right, avail);
        const int rw = inkcell::text::display_width(right);
        surface.text({page.right() - rw, page.y}, right, theme::dim().with_bg(bar.bg));
    }

    std::string sub;
    if (!model_->launchError.empty()) {
        sub = "error  " + model_->launchError;
    } else if (model_->dashboard.searchMode || !model_->dashboard.searchQuery.empty()) {
        sub = "/" + model_->dashboard.searchQuery +
              (model_->dashboard.searchMode ? "█" : "") + "   esc clears";
    } else if (!model_->dashboard.notice.empty()) {
        sub = model_->dashboard.notice;
    } else {
        sub = "session " + suffix(model_->activeSessionId) + "   registry " +
              std::to_string(model_->dashboard.manifests.size()) + "   " +
              (model_->running ? "● live" : "○ idle");
    }
    surface.text({page.x, page.y + 1}, inkcell::text::truncate(sub, page.w),
                 (!model_->launchError.empty() ? theme::red() : theme::dim()).with_bg(bar.bg));
}

inline void MainScene::drawContent(inkcell::Surface& surface, inkcell::Rect frame) const {
    switch (model_->dashboard.section) {
        case model::DashboardSection::Home: drawHome(surface, frame); break;
        case model::DashboardSection::Sessions: drawSessions(surface, frame); break;
        case model::DashboardSection::Manifests: drawManifests(surface, frame); break;
        case model::DashboardSection::Tools: drawTools(surface, frame); break;
        case model::DashboardSection::Relics: drawRelics(surface, frame); break;
        case model::DashboardSection::Workflows: drawWorkflows(surface, frame); break;
        case model::DashboardSection::Settings: drawSettings(surface, frame); break;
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

// ── Home dashboard toolkit ─────────────────────────────────────────────
// Free helpers (no MainScene membership) so the Home redesign lives wholly
// inside this peel — main_scene.hpp keeps only the drawHome declaration.
namespace homeui {

inline float clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }

inline float easeOut(float t) {
    t = clamp01(t);
    const float u = 1.f - t;
    return 1.f - u * u;
}

inline inkcell::Color lerpColor(inkcell::Color a, inkcell::Color b, float t) {
    t = clamp01(t);
    const auto mix = [&](uint8_t va, uint8_t vb) {
        return static_cast<uint8_t>(
            static_cast<int>(va) +
            static_cast<int>((static_cast<float>(vb) - static_cast<float>(va)) * t));
    };
    return inkcell::Color::rgb(mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b));
}

// Braille spinner — same frames and pace as the chat footer live chip.
inline const char* spinFrame(int64_t nowMs) {
    static const char* kFrames[] = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};
    return kFrames[(nowMs / 90) % 10];
}

inline std::string fmtDur(int64_t ms) {
    if (ms < 0) ms = 0;
    const long long s = ms / 1000;
    char buf[32];
    if (s < 60) std::snprintf(buf, sizeof(buf), "%llds", s);
    else if (s < 3600) std::snprintf(buf, sizeof(buf), "%lldm%02llds", s / 60, s % 60);
    else std::snprintf(buf, sizeof(buf), "%lldh%02lldm", s / 3600, (s % 3600) / 60);
    return buf;
}

// Selection ease for the Home cursor. Same clock discipline as selAnimTFor
// (updates the shared anim clock through the const ref on purpose); Home
// keys are section-0 index space, so they never collide with other pages.
inline float focusT(const model::DashboardState& dashIn, int key) {
    auto& dash = const_cast<model::DashboardState&>(dashIn);
    const int64_t now = model::DashboardState::nowMs();
    if (key != dash.selAnimKey) {
        dash.selAnimKey = key;
        dash.selAnimStartMs = now;
    }
    const float t = static_cast<float>(now - dash.selAnimStartMs) / 120.f;
    return clamp01(t);
}

// Recent-session ordering — MUST match activate()'s ordering exactly
// (live first, then disk order, capped) so ↵ resumes what j/k selected.
inline std::vector<int> recentIdx(const model::DashboardState& dash,
                                  const std::string& liveId, int cap) {
    std::vector<int> out;
    if (cap <= 0) return out;
    out.reserve(static_cast<size_t>(cap));
    if (!liveId.empty()) {
        for (int i = 0; i < static_cast<int>(dash.sessions.size()); ++i)
            if (dash.sessions[static_cast<size_t>(i)].id == liveId) {
                out.push_back(i);
                break;
            }
    }
    for (int i = 0; i < static_cast<int>(dash.sessions.size()) &&
                  static_cast<int>(out.size()) < cap; ++i) {
        if (!liveId.empty() && dash.sessions[static_cast<size_t>(i)].id == liveId)
            continue;
        out.push_back(i);
    }
    return out;
}

// First display line of a response body, control-char scrubbed. Cheap
// enough for a per-frame draw (sanitizeForDisplay scans KBs; don't).
inline std::string firstLineSnippet(const std::string& body, int maxChars) {
    if (body.empty() || maxChars <= 0) return {};
    std::string out;
    out.reserve(static_cast<size_t>(maxChars));
    for (char c : body) {
        if (c == '\n' || c == '\r') break;
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
        out.push_back(c);
        if (static_cast<int>(out.size()) >= maxChars) break;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// Inline block gauge: `label value ███│░░░` with an optional compact-arm
// tick and a single bright scan cell while data is flowing. O(width).
inline void meter(inkcell::Surface& surface, int x, int y, int w, const char* label,
                  const std::string& value, float frac, inkcell::Style accent,
                  float armFrac = -1.f, int64_t nowMs = -1) {
    if (w < 16) return;
    frac = clamp01(frac);
    surface.text({x, y}, label, theme::dim());
    surface.text({x + 5, y}, value, accent);
    const int vw = inkcell::text::display_width(value);
    const int bw = w - 7 - vw;
    if (bw < 3) return;
    const int fillN = static_cast<int>(frac * static_cast<float>(bw) + 0.5f);
    const int armCell = armFrac >= 0.f
        ? static_cast<int>(clamp01(armFrac) * static_cast<float>(bw))
        : -1;
    const int scanPos =
        nowMs >= 0 ? static_cast<int>((nowMs / 110) % static_cast<int64_t>(bw)) : -1;
    for (int i = 0; i < bw; ++i) {
        std::string g = i < fillN ? "█" : "░";
        inkcell::Style st = i < fillN ? accent : theme::muted();
        if (i == armCell) {
            g = "│";
            st = theme::amber();
        } else if (i == scanPos) {
            st = accent;
            st.bold = true;
        }
        surface.put({x + 7 + vw + i, y}, g, st);
    }
}

// Live runtime snapshot — degrades to zero when no Agent is wired, so the
// hero never invents numbers it cannot back.
struct Live {
    bool wired = false;
    double cost = 0.0, maxCost = 0.0;
    long long tokens = 0;
    int ctxUsed = 0, ctxMax = 0;
    int compactAt = 0;   // nearest live trigger (trim first, like the footer)
    int iterCur = 0, iterCap = 0;
    int stallMs = 45000;
};

inline Live liveSnapshot(const Agent* ra) {
    Live lv;
    if (!ra) return lv;
    lv.wired = true;
    lv.cost = ra->sessionCostUsd();
    lv.maxCost = ra->maxCostUsd();
    lv.tokens = ra->sessionTotalTokens();
    lv.ctxUsed = ra->estimatedPromptTokens();
    lv.iterCur = ra->liveIteration();
    if (lv.iterCur <= 0) lv.iterCur = ra->lastIteration();
    const auto& c = ra->config();
    lv.iterCap = c.iterationCap;
    lv.stallMs = c.streamStallTimeoutSec > 0 ? c.streamStallTimeoutSec * 1000 : 45000;
    if (c.trim.modelContextTokens > 0) lv.ctxMax = c.trim.modelContextTokens;
    if (c.compaction.modelContextTokens > lv.ctxMax)
        lv.ctxMax = c.compaction.modelContextTokens;
    if (lv.ctxMax <= 0) lv.ctxMax = metrics::kFallbackCtxWindow;
    auto armTokens = [&](int tokens, double pct) -> int {
        if (tokens > 0) return tokens;
        if (pct > 0.0 && lv.ctxMax > 0)
            return static_cast<int>(pct * static_cast<double>(lv.ctxMax));
        return 0;
    };
    const int trimArm = armTokens(c.trim.triggerContextTokens, c.trim.triggerContextPct);
    const int compArm =
        armTokens(c.compaction.triggerContextTokens, c.compaction.triggerContextPct);
    if (c.trim.filterEnabled && trimArm > 0) lv.compactAt = trimArm;
    else if (compArm > 0) lv.compactAt = compArm;
    return lv;
}

// One-line workflow rail: `run  name  status  ○○●○  3/7  42s`.
inline void workflowRail(inkcell::Surface& surface, int x, int y, int w, int64_t nowMs,
                         const model::WorkflowRunState& wf) {
    if (w < 20) return;
    surface.text({x, y}, "run", theme::dim());
    inkcell::Style st = theme::muted();
    if (model::runStatusActive(wf.status)) st = theme::violet();
    else if (wf.status == model::RunStatus::Succeeded) st = theme::green();
    else if (wf.status == model::RunStatus::Failed) st = theme::red();
    else if (wf.status == model::RunStatus::Cancelled) st = theme::italic_dim();
    std::string head = wf.name.empty() ? std::string("workflow") : wf.name;
    if (model::runStatusActive(wf.status)) head += std::string("  ") + spinFrame(nowMs);
    head += "  " + std::string(model::runStatusLabel(wf.status));
    surface.text({x + 4, y}, inkcell::text::truncate(head, std::max(1, w - 4)), st);
    // Step strip: one glyph per top-level step, colored by status.
    int sx = x + 4 + inkcell::text::display_width(
                         inkcell::text::truncate(head, std::max(1, w - 4))) + 2;
    const int maxSteps = std::min<int>(wf.steps.size(), std::max(0, w - 18));
    for (int i = 0; i < maxSteps; ++i, sx += 2) {
        const auto ss = wf.steps[static_cast<size_t>(i)].status;
        inkcell::Style gs = theme::muted();
        if (ss == model::StepStatus::Running) gs = theme::violet();
        else if (ss == model::StepStatus::Ok) gs = theme::green();
        else if (ss == model::StepStatus::Fail) gs = theme::red();
        else if (ss == model::StepStatus::Skip) gs = theme::italic_dim();
        surface.put({sx, y}, model::stepStatusGlyph(ss), gs);
    }
    if (sx + 9 < x + w) {
        char tail[40];
        std::snprintf(tail, sizeof(tail), "%d/%d  %s",
                      wf.currentIdx + 1, static_cast<int>(wf.steps.size()),
                      fmtDur(static_cast<int64_t>(wf.elapsedMs)).c_str());
        surface.text({x + w - 12, y}, tail, theme::italic_dim());
    }
}

}  // namespace homeui

inline void MainScene::drawHome(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("home.page");
    const auto& dash = model_->dashboard;
    const std::string name = activeName();
    const std::string engine =
        nonempty(model_->agentProvider, nonempty(cfg_.provider, "?")) + "/" +
        nonempty(model_->agentModel, nonempty(cfg_.model, "?"));
    const std::string liveId = model_->activeSessionId;
    const bool live = model_->running;
    const bool contentFocus = dash.focus == model::DashboardFocus::Content;
    const int64_t now = model::DashboardState::nowMs();
    const int W = frame.w;
    const int YB = frame.bottom() - 2;  // reserve cwd strip + error line

    const homeui::Live lv = homeui::liveSnapshot(model_->rootAgent);

    // ── Phase: what the harness is actually doing right now ─────────────
    enum class Phase { Empty, Ready, Live, Stalled };
    Phase phase = Phase::Empty;
    if (live) {
        const int64_t beat =
            model_->lastTokenMs > 0 ? model_->lastTokenMs : model_->turnStartMs;
        phase = (beat > 0 && now - beat > lv.stallMs) ? Phase::Stalled : Phase::Live;
    } else {
        phase = liveId.empty() ? Phase::Empty : Phase::Ready;
    }
    auto phaseStyle = [&]() -> inkcell::Style {
        switch (phase) {
            case Phase::Live: return theme::green();
            case Phase::Stalled: return theme::amber();
            case Phase::Ready: return theme::cyan();
            case Phase::Empty: break;
        }
        return theme::muted();
    };
    const inkcell::Style accent = phaseStyle();

    // ── Hero (2 rows) ───────────────────────────────────────────────────
    // Gradient accent rail: hot at the name line, cooling into the page.
    // Graphite, subtle, and the only decoration the hero needs.
    for (int r = 0; r < 2 && frame.y + r < frame.bottom(); ++r) {
        const float t = (phase == Phase::Live ? 0.95f : 0.55f) * (1.f - 0.45f * r);
        surface.put({frame.x, frame.y + r}, "▌",
                    inkcell::Style::normal()
                        .with_bg(theme::panel_bg().bg)
                        .with_fg(homeui::lerpColor(theme::panel_bg().bg, accent.fg, t)));
    }
    const int hx = frame.x + 2;
    const std::string nameCut = inkcell::text::truncate(name, std::max(8, W / 3));
    surface.text({hx, frame.y}, nameCut, theme::bright());
    const int nameW = inkcell::text::display_width(nameCut);
    int cx = hx + nameW + 2;
    std::string chip;
    switch (phase) {
        case Phase::Live: chip = std::string("● LIVE  ") + homeui::spinFrame(now); break;
        case Phase::Stalled:
            chip = ((now / 480) % 2 == 0) ? "▲ STALLED" : "  stalled";
            break;
        case Phase::Ready: chip = "○ READY"; break;
        case Phase::Empty: chip = "○ NO SESSION"; break;
    }
    surface.text({cx, frame.y}, chip, accent);
    {  // engine right-aligned, only where it truly fits beside the chip
        const int used = cx + inkcell::text::display_width(chip) - frame.x;
        const int avail = W - used - 1;
        if (avail > 8) {
            const std::string eng = inkcell::text::truncate(engine, avail);
            surface.text({frame.right() - inkcell::text::display_width(eng), frame.y},
                         eng, theme::italic_dim());
        }
    }

    // Hero row 2 — session state line; idle pages echo the last response so
    // Home answers "what did this agent do" without opening chat.
    if (frame.y + 1 < frame.bottom()) {
        std::string line;
        if (phase == Phase::Empty) {
            line = "no session armed  ·  n starts one";
        } else {
            line = "sess " + suffix(liveId);
            if (live) {
                line += "  ·  turn " + homeui::fmtDur(now - model_->turnStartMs);
                if (lv.iterCur > 0 && lv.iterCap > 0)
                    line += "  ·  iter " + std::to_string(lv.iterCur) + "/" +
                            std::to_string(lv.iterCap);
                if (model_->pendingOps > 0)
                    line += "  ·  " + std::to_string(model_->pendingOps) + " open";
                if (model_->tokenBytes > 0)
                    line += "  ·  " + std::to_string(model_->tokenBytes / 1024) + "k rx";
            } else if (model_->lastTurnElapsedMs > 0) {
                line += "  ·  last turn " + homeui::fmtDur(model_->lastTurnElapsedMs);
            }
            if (!live && !model_->status.empty() && model_->status != "idle")
                line += "  ·  " + model_->status;
        }
        const std::string lineCut = inkcell::text::truncate(line, std::max(0, W - 2));
        surface.text({hx, frame.y + 1}, lineCut,
                     (phase == Phase::Live || phase == Phase::Stalled) ? theme::text()
                                                                       : theme::muted());
        if (phase == Phase::Ready && W >= 60) {
            const std::string snip = homeui::firstLineSnippet(model_->lastResponseBody(), 64);
            if (!snip.empty()) {
                const int left = W - 2 - inkcell::text::display_width(lineCut);
                if (left >= 24) {
                    const std::string cut = inkcell::text::truncate(snip, left - 3);
                    surface.text(
                        {frame.right() - inkcell::text::display_width(cut), frame.y + 1},
                        cut, theme::italic_dim());
                }
            }
        }
    }

    if (frame.y + 3 >= frame.bottom()) return;  // ultra-short frame: hero only
    int y = frame.y + 3;

    // ── Live meters band (only when an agent is wired) ──────────────────
    // ctx gauge with compact-arm tick · money · iter-or-tokens. The scan
    // shimmer only moves while a turn is actually streaming.
    if (lv.wired && y < YB) {
        const float ctxFrac = static_cast<float>(lv.ctxUsed) /
                              static_cast<float>(std::max(1, lv.ctxMax));
        const float armFrac = lv.compactAt > 0
            ? static_cast<float>(lv.compactAt) / static_cast<float>(std::max(1, lv.ctxMax))
            : -1.f;
        if (W >= 76) {
            const int ctxW = std::max(20, W * 42 / 100);
            const int costW = std::max(16, W * 30 / 100);
            homeui::meter(surface, frame.x, y, ctxW, "ctx",
                          formatTokensShort(lv.ctxUsed), ctxFrac, theme::cyan_soft(),
                          armFrac, live ? now : -1);
            if (lv.maxCost > 0.0) {
                homeui::meter(surface, frame.x + ctxW, y, costW, "cost",
                              formatUsd(lv.cost) + "/" + formatUsd(lv.maxCost),
                              static_cast<float>(lv.cost / lv.maxCost),
                              theme::amber_soft());
            } else {
                surface.text({frame.x + ctxW, y}, "cost", theme::dim());
                surface.text({frame.x + ctxW + 5, y},
                             formatUsd(lv.cost) + "  ·  no cap", theme::amber_soft());
            }
            const int tailW = W - ctxW - costW;
            if (tailW >= 16) {
                if (live && lv.iterCap > 0) {
                    homeui::meter(surface, frame.x + ctxW + costW, y, tailW, "iter",
                                  std::to_string(std::max(1, lv.iterCur)) + "/" +
                                      std::to_string(lv.iterCap),
                                  static_cast<float>(std::max(1, lv.iterCur)) /
                                      static_cast<float>(lv.iterCap),
                                  theme::violet_soft());
                } else {
                    surface.text({frame.x + ctxW + costW, y}, "tok",
                                 theme::dim());
                    surface.text({frame.x + ctxW + costW + 5, y},
                                 formatTokensShort(lv.tokens) + " session",
                                 theme::violet_soft());
                }
            }
            ++y;
        } else {
            // Narrow: ctx owns a full row; economy compresses to a line.
            homeui::meter(surface, frame.x, y, W, "ctx", formatTokensShort(lv.ctxUsed),
                          ctxFrac, theme::cyan_soft(), armFrac, live ? now : -1);
            ++y;
            if (y < YB) {
                std::string eco = "cost " + formatUsd(lv.cost);
                if (lv.maxCost > 0.0) eco += "/" + formatUsd(lv.maxCost);
                eco += "  ·  " + formatTokensShort(lv.tokens) + " tok";
                if (live && lv.iterCap > 0)
                    eco += "  ·  iter " + std::to_string(std::max(1, lv.iterCur)) + "/" +
                           std::to_string(lv.iterCap);
                surface.text({frame.x, y++}, inkcell::text::truncate(eco, W),
                             theme::amber_soft());
            }
        }
        ++y;  // breathing room under the band
    }

    // ── Layout split: wide frames get a right-hand ops column ───────────
    const bool wide = W >= 104;
    const int listW = wide ? std::max(52, W * 58 / 100) : W;
    const int yActions = y;

    // ── Quick actions (homeCursor 0..3) ─────────────────────────────────
    if (y + 1 < YB) {
        const float selT = homeui::easeOut(homeui::focusT(dash, dash.homeCursor));
        static const char* kActs[] = {"OPEN", "NEW", "SESS", "REG"};
        if (listW >= 47) {
            const int tileW = std::max(10, (listW - 3) / 4);
            for (int i = 0; i < 4; ++i) {
                const bool on = contentFocus && dash.homeCursor == i;
                inkcell::Rect t{frame.x + i * (tileW + 1), y, tileW, 2};
                const auto bg =
                    on ? inkcell::Style::normal().with_bg(homeui::lerpColor(
                             theme::panel_2().bg, theme::panel_3().bg, selT))
                       : theme::panel_2();
                surface.fill(t, " ", bg);
                auto st = (on ? theme::bright() : theme::dim()).with_bg(bg.bg);
                st.bold = on;
                if (on) {
                    // focus rail eases in with the same clock
                    surface.put(
                        {t.x, t.y}, "▌",
                        inkcell::Style::normal().with_bg(bg.bg).with_fg(homeui::lerpColor(
                            bg.bg, theme::cyan().fg, 0.4f + 0.6f * selT)));
                    surface.text({t.x + 2, t.y}, kActs[i], st);
                } else {
                    surface.text({t.x + 1, t.y}, kActs[i], st);
                }
                std::string sub;
                if (i == 0) sub = live ? "● live · open" : "open chat";
                else if (i == 1) sub = "arm + chat";
                else if (i == 2) sub = std::to_string(dash.sessions.size()) + " sessions";
                else sub = std::to_string(dash.allManifestsTotal) + " manifests";
                surface.text({t.x + 2, t.y + 1},
                             inkcell::text::truncate(sub, std::max(1, tileW - 3)),
                             (on ? theme::muted() : theme::dim()).with_bg(bg.bg));
            }
            y += 3;
        } else {
            // Very narrow: one row, four focused segments.
            const int segW = std::max(6, (listW - 3) / 4);
            for (int i = 0; i < 4; ++i) {
                const bool on = contentFocus && dash.homeCursor == i;
                inkcell::Rect t{frame.x + i * (segW + 1), y, segW, 1};
                const auto bg =
                    on ? inkcell::Style::normal().with_bg(homeui::lerpColor(
                             theme::panel_2().bg, theme::panel_3().bg, selT))
                       : theme::panel_2();
                surface.fill(t, " ", bg);
                auto st = (on ? theme::bright() : theme::dim()).with_bg(bg.bg);
                st.bold = on;
                surface.text({t.x + 1, t.y},
                             inkcell::text::truncate(kActs[i], std::max(1, segW - 1)), st);
            }
            ++y;
        }
    }

    // ── Recent sessions (homeCursor 4..) ───────────────────────────────
    const auto recents = homeui::recentIdx(dash, liveId, 6);
    if (y < YB) {
        int favN = 0, armedN = 0;
        for (const auto& s : dash.sessions) {
            if (dash.favoriteSessionIds.count(s.id)) ++favN;
            if (s.id == dash.armedSessionId && s.turnCount == 0) ++armedN;
        }
        surface.text({frame.x, y}, "RECENT", theme::violet());
        std::string meta = "  " + std::to_string(dash.sessions.size()) + " on disk";
        if (favN > 0) meta += "  ·  ★" + std::to_string(favN);
        if (armedN > 0) meta += "  ·  " + std::to_string(armedN) + " armed";
        if (live) meta += "  ·  1 live";
        surface.text({frame.x + 6, y}, inkcell::text::truncate(meta, std::max(1, listW - 6)),
                     theme::italic_dim());
        ++y;
        if (recents.empty()) {
            if (y < YB)
                surface.text({frame.x, y++}, "  n  arm a new session", theme::muted());
        } else {
            const float rowSelT = homeui::easeOut(homeui::focusT(dash, dash.homeCursor));
            for (int r = 0; r < static_cast<int>(recents.size()) && y < YB; ++r) {
                const auto& s =
                    dash.sessions[static_cast<size_t>(recents[static_cast<size_t>(r)])];
                const bool on = contentFocus &&
                                dash.homeCursor == model::DashboardState::kHomeActionN + r;
                const bool cur = !liveId.empty() && s.id == liveId;
                const bool fav = dash.favoriteSessionIds.count(s.id) > 0;
                const auto bg =
                    on ? inkcell::Style::normal().with_bg(homeui::lerpColor(
                             theme::panel_bg().bg, theme::panel_3().bg, rowSelT))
                       : theme::panel_bg();
                surface.fill({frame.x, y, listW, 1}, " ", bg);
                const std::string mark = on ? "▸ " : (cur && live ? "● " : "  ");
                std::string lab = !s.title.empty()
                    ? s.title
                    : (s.agentName.empty() ? suffix(s.id) : s.agentName);
                if (fav) lab = "★ " + lab;
                std::string rowLine =
                    mark + lab + "  ·  " + nonempty(s.agentName, "?") + "  ·  " +
                    std::to_string(s.turnCount) + "t  ·  " +
                    model::relativeTimeAgo(s.updated);
                if (cur && live) rowLine += "  ·  live";
                auto st = (on ? theme::bright()
                              : (cur && live ? theme::green()
                                             : (cur ? theme::text() : theme::muted())))
                              .with_bg(bg.bg);
                if (on) st.bold = true;
                surface.text({frame.x, y++},
                             inkcell::text::truncate(rowLine, listW), st);
            }
        }
    }

    // ── Ops widgets ──────────────────────────────────────────────────────
    // Kind counts (registry surface) — draw order is the priority order:
    // registry, live run, compaction. Each line is dropped (never clipped)
    // when the frame runs out of rows.
    std::vector<std::pair<std::string, int>> kinds;
    for (const char* k : {"agent", "workflow", "tool", "relic", "feed", "harness",
                           "skill", "prompt"}) {
        const auto it = dash.kindCountsCache.find(k);
        if (it != dash.kindCountsCache.end() && it->second > 0)
            kinds.emplace_back(k, it->second);
    }
    const std::string* comp = nullptr;
    {
        const auto it = dash.lastCompaction.find(liveId);
        if (!liveId.empty() && it != dash.lastCompaction.end() && !it->second.empty())
            comp = &it->second;
        else
            for (const auto& kv : dash.lastCompaction)
                if (!kv.second.empty()) {
                    comp = &kv.second;
                    break;
                }
    }

    if (wide) {
        const int rx = frame.x + listW + 2;
        const int rw = W - listW - 2;
        if (rw >= 24) {
            int ry = yActions;
            if (ry < YB) {
                surface.text({rx, ry}, "REGISTRY", theme::bright());
                surface.text({rx + 8, ry},
                             std::to_string(dash.allManifestsTotal) + " total",
                             theme::italic_dim());
                ++ry;
            }
            int maxN = 0;
            for (const auto& k : kinds) maxN = std::max(maxN, k.second);
            const int barW = rw - 14;
            for (size_t ki = 0; ki < kinds.size() && ki < 7 && ry < YB; ++ki) {
                const auto& k = kinds[ki];
                surface.text({rx, ry}, inkcell::text::truncate(k.first, 8),
                             theme::kindAccent(k.first, false));
                char cnt[8];
                std::snprintf(cnt, sizeof(cnt), "%3d", k.second);
                surface.text({rx + 9, ry}, cnt, theme::text());
                if (barW > 2) {
                    const int fillN = maxN > 0 ? k.second * barW / maxN : 0;
                    for (int i = 0; i < barW; ++i)
                        surface.put({rx + 14 + i, ry}, i < fillN ? "█" : "░",
                                    i < fillN ? theme::kindAccent(k.first, false)
                                              : theme::muted());
                }
                ++ry;
            }
            if (ry < YB) {
                std::string st = std::to_string(dash.sessions.size()) + " sessions";
                if (live) st += " · 1 live";
                int favN = 0, armedN = 0;
                for (const auto& s : dash.sessions) {
                    if (dash.favoriteSessionIds.count(s.id)) ++favN;
                    if (s.id == dash.armedSessionId && s.turnCount == 0) ++armedN;
                }
                if (favN > 0) st += " · ★" + std::to_string(favN);
                if (armedN > 0) st += " · " + std::to_string(armedN) + " armed";
                surface.text({rx, ry}, "state", theme::dim());
                surface.text({rx + 7, ry},
                             inkcell::text::truncate(st, std::max(1, rw - 7)),
                             theme::text());
                ++ry;
            }
            if (ry < YB && !dash.relicHealth.empty()) {
                int up = 0;
                for (const auto& kv : dash.relicHealth)
                    if (kv.second) ++up;
                surface.text({rx, ry}, "relics", theme::dim());
                const std::string val =
                    std::to_string(up) + "/" + std::to_string(dash.relicHealth.size()) +
                    " up";
                surface.text({rx + 7, ry}, val,
                             up == static_cast<int>(dash.relicHealth.size())
                                 ? theme::green_soft()
                                 : theme::amber_soft());
                ++ry;
            }
            const auto wf = model_->workflowRun.snapshot();
            if (ry < YB && (wf.live || wf.status != model::RunStatus::Idle)) {
                homeui::workflowRail(surface, rx, ry, rw, now, wf);
                ++ry;
            }
            if (ry < YB && comp) {
                surface.text({rx, ry}, "compact", theme::dim());
                surface.text({rx + 8, ry},
                             inkcell::text::truncate(*comp, std::max(1, rw - 8)),
                             theme::violet_soft());
                ++ry;
            }
        }
    } else if (y < YB) {
        // Medium/narrow: chips strip + one-line rails.
        std::string strip;
        int x = frame.x + 4;
        surface.text({frame.x, y}, "reg", theme::dim());
        for (const auto& k : kinds) {
            std::string chipS = std::to_string(k.second) + " " + k.first;
            if (x + inkcell::text::display_width(chipS) + 3 > frame.x + W) break;
            if (!strip.empty()) {
                surface.text({x, y}, "·", theme::muted());
                x += 2;
            }
            surface.text({x, y}, chipS, theme::kindAccent(k.first, false));
            x += inkcell::text::display_width(chipS) + 2;
            strip = chipS;
        }
        ++y;
        const auto wf = model_->workflowRun.snapshot();
        if (y < YB && (wf.live || wf.status != model::RunStatus::Idle)) {
            homeui::workflowRail(surface, frame.x, y, W, now, wf);
            ++y;
        }
        if (y < YB && comp) {
            surface.text({frame.x, y}, "compact", theme::dim());
            surface.text({frame.x + 8, y},
                         inkcell::text::truncate(*comp, std::max(1, W - 8)),
                         theme::violet_soft());
            ++y;
        }
    }

    // Zen retracts the whole frame, and it animates with the pill reveal so
    // the footer slides out on the same timer (navPillHideMs) instead of
    // blinking away. Rows are pushed down by the un-revealed fraction.
    int zenSlide = 0;
    if (model_->zenMode) {
        const float reveal = model_->dashboard.pillRevealT();
        if (reveal <= 0.02f) return;
        zenSlide = static_cast<int>(std::lround((1.f - reveal) * 4.f));
    }
    // Clamp the info strip so it can never occupy the footer row. On short
    // frames the computed y must stay off the key-hint line (80x24 garble).
    y = std::max(y + 1, frame.bottom() - 3) + zenSlide;
    if (y > frame.bottom() - 2) y = frame.bottom() - 2;
    if (y < frame.bottom()) {
        char buf[1024] = {0};
        std::string cwd = (::getcwd(buf, sizeof(buf) - 1)) ? buf : ".";
        std::string strip = basename(activeManifest());
        strip += "  ·  ";
        strip += cwd;
        int toolN = model_->rootAgent ? static_cast<int>(model_->rootAgent->toolNames().size()) : 0;
        int subN = model_->rootAgent ? static_cast<int>(model_->rootAgent->subAgentNames().size()) : 0;
        strip += "  ·  ";
        strip += std::to_string(toolN) + " tools  ·  " + std::to_string(subN) + " children";
        surface.text({frame.x, y++}, inkcell::text::truncate(strip, frame.w), theme::dim());
    }
    if (!model_->launchError.empty() && y < frame.bottom()) {
        surface.text({frame.x, y++},
                     inkcell::text::truncate("⚠  " + model_->launchError, frame.w), theme::red());
    }
}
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
        surface.text({frame.x + 9, frame.y},
                     inkcell::text::truncate(stat, frame.w - 9), theme::italic_dim());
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
        if (!s.isSubagent()) roots.push_back(i);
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
        for (int i = 0; i < static_cast<int>(dash.sessions.size()); ++i) {
            const auto& s = dash.sessions[static_cast<size_t>(i)];
            if (s.isSubagent() && s.parentId == dash.sessions[static_cast<size_t>(ri)].id)
                kids.push_back(i);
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
    const int agentW = showColumns ? 11 : 0;
    const int turnsW = showColumns ? 5 : 0;
    const int whenW = showColumns ? 10 : 0;
    const int xDot = frame.x + caretW;
    const int xAgent = xDot + dotW;
    const int xTitle = xAgent + agentW + (agentW ? 1 : 0);
    const int xTurns = frame.x + listW - turnsW - whenW - 2;
    const int xWhen = frame.x + listW - whenW;
    const int titleW = std::max(10, xTurns - xTitle - 1);

    if (showColumns && y < listBottom) {
        const auto head = theme::dim();
        surface.text({xAgent, y}, "AGENT", head);
        surface.text({xTitle, y}, "TITLE", head);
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
        const int rowXDot = xDot + (s.isSubagent() ? 2 : 0);
        surface.text({rowXDot, y}, dot, dotSt.with_bg(rowBg.bg));

        std::string label = !s.title.empty() ? s.title : suffix(s.id);
        if (s.isSubagent() && s.title.empty()) label = s.subName;
        auto st = (selected ? theme::bright() : theme::text()).with_bg(rowBg.bg);
        if (active || armedRow) st.bold = true;

        if (showColumns) {
            const int agentX = xAgent + (s.isSubagent() ? 2 : 0);
            surface.text({agentX, y},
                         inkcell::text::truncate(nonempty(s.agentName, "?"), std::max(3, agentW - (s.isSubagent() ? 2 : 0))), st);
            std::string title = armedRow ? "(new \u00b7 armed)" : label;
            if (!armedRow && dash.favoriteSessionIds.count(s.id))
                title = "★ " + title;
            if (active && liveTurn) title += "  \u00b7 live";
            const int titleX = xTitle + (s.isSubagent() ? 2 : 0);
            surface.text({titleX, y}, inkcell::text::truncate(title, std::max(4, titleW - (s.isSubagent() ? 2 : 0))),
                         armedRow ? theme::amber().with_bg(rowBg.bg) : st);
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
            {
                std::string sid = sel->id;
                if (sid.size() > 14) sid = "\u2026" + sid.substr(sid.size() - 13);
                field("id", sid, theme::dim());
            }
            if (sel->isSubagent()) field("parent", suffix(sel->parentId), theme::dim());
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
                    surface.text({dx, dy++}, "\u21b5  resume", theme::text());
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
                         model::relativeTimeAgo(sel->updated) + "  \u00b7  " + suffix(sel->id);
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
            // First line of PE description if richer than summary
            if (dy < inner.bottom() && !m.description.empty() &&
                m.description != m.summary) {
                std::string pe = m.description;
                auto nl = pe.find('\n');
                if (nl != std::string::npos) pe = pe.substr(0, nl);
                if (pe.size() > 90) pe = pe.substr(0, 87) + "…";
                if (dy < inner.bottom()) ++dy;
                if (dy < inner.bottom())
                    s.text({ix, dy++}, inkcell::text::truncate(pe, iw), bodySt);
            }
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
        bool filtered = !dash.manifestFilter.empty() || !dash.tagFilter.empty() ||
                        !dash.searchQuery.empty();
        surface.text({frame.x, y++},
                     filtered ? "No matches — Esc clears filters." : assets::MANIFESTS_EMPTY,
                     theme::amber());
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
    for (int i = 0; i < static_cast<int>(dash.manifests.size()); ++i) {
        const auto& m = dash.manifests[static_cast<size_t>(i)];
        if (m.depth == 0 && m.category != last) {
            last = m.category;
            rows.push_back({true,
                            "▸ " + m.category + "  (" + std::to_string(catCounts[m.category]) + ")",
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

    if (wfs.empty()) {
        surface.text({frame.x, frame.y + 4}, "No workflows in manifests/.", theme::amber());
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
