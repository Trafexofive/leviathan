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
#include "src/ui/home_layout.hpp"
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

    // Brand: LEVIATHAN bold (single word)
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
                                                 : dash.manifestFilter) +
                    (dash.manifestTree ? "  ·  tree on" : "  ·  flat");
            break;
        case model::DashboardSection::Tools:
        case model::DashboardSection::Relics:
        case model::DashboardSection::Feeds:
            right = std::to_string(dash.manifests.size()) + "  ·  " +
                    dash.manifestFilter + (dash.manifestTree ? "  ·  tree on" : "  ·  flat");
            break;
        case model::DashboardSection::Workflows:
            right = std::to_string(dash.manifests.size()) + "  ·  " +
                    dash.manifestFilter;
            break;
        case model::DashboardSection::Evals:
            right = std::to_string(dash.evals.size()) + " evals" +
                    (dash.evalRoot.empty() ? std::string("  ·  no evals/ root")
                                           : ("  ·  " + dash.evalRoot));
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
    if (dash.manifestImportMode) {
        sub = "import module path: " + dash.manifestImportBuffer +
              "█   Enter import  ·  Esc cancel";
    } else if (!model_->launchError.empty()) {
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

inline std::string idSuffix(const std::string& value) {
    if (value.empty()) return "none";
    return value.size() > 14 ? value.substr(value.size() - 14) : value;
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
// (live first, then starred, then disk order, capped) so ↵ resumes what
// j/k selected.
inline std::vector<int> recentIdx(const model::DashboardState& dash,
                                  const std::string& liveId, int cap) {
    std::vector<int> out;
    if (cap <= 0) return out;
    out.reserve(static_cast<size_t>(cap));
    auto pushIf = [&](int i) {
        for (int v : out)
            if (v == i) return;
        if (static_cast<int>(out.size()) < cap) out.push_back(i);
    };
    if (!liveId.empty()) {
        for (int i = 0; i < static_cast<int>(dash.sessions.size()); ++i)
            if (dash.sessions[static_cast<size_t>(i)].id == liveId) {
                pushIf(i);
                break;
            }
    }
    for (int i = 0; i < static_cast<int>(dash.sessions.size()) &&
                  static_cast<int>(out.size()) < cap; ++i) {
        const auto& s = dash.sessions[static_cast<size_t>(i)];
        if (dash.favoriteSessionIds.count(s.id)) pushIf(i);
    }
    for (int i = 0; i < static_cast<int>(dash.sessions.size()) &&
                  static_cast<int>(out.size()) < cap; ++i) {
        if (!liveId.empty() && dash.sessions[static_cast<size_t>(i)].id == liveId)
            continue;
        pushIf(i);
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
    long long promptTokens = 0, cachedTokens = 0;
    int ctxUsed = 0, ctxMax = 0;
    int compactAt = 0;   // nearest live trigger (trim first, like the footer)
    int iterCur = 0, iterCap = 0;
    int stallMs = 45000;
    int historyCap = 40;
    int tailCap = 0;
    bool trimOn = false;
    bool trimFilter = false;
    std::string compProfile;
};

inline Live liveSnapshot(const Agent* ra) {
    Live lv;
    if (!ra) return lv;
    lv.wired = true;
    lv.cost = ra->sessionCostUsd();
    lv.maxCost = ra->maxCostUsd();
    lv.tokens = ra->sessionTotalTokens();
    lv.promptTokens = ra->sessionPromptTokens();
    lv.cachedTokens = ra->sessionCachedTokens();
    lv.ctxUsed = ra->estimatedPromptTokens();
    lv.iterCur = ra->liveIteration();
    if (lv.iterCur <= 0) lv.iterCur = ra->lastIteration();
    const auto& c = ra->config();
    lv.iterCap = c.iterationCap;
    lv.stallMs = c.streamStallTimeoutSec > 0 ? c.streamStallTimeoutSec * 1000 : 45000;
    lv.historyCap = c.historyCap;
    lv.tailCap = c.trim.tailCap > 0 ? c.trim.tailCap : c.historyCap;
    lv.trimOn = c.trim.enabled;
    lv.trimFilter = c.trim.filterEnabled;
    lv.compProfile = c.compaction.profile;
    // Same precedence as the chat footer: provider-advertised window first
    // (e.g. SubQ Savant 4M), then explicit manifest trim/compaction overrides.
    lv.ctxMax = providers::providerKnownContextWindow(c.provider, c.model);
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


// ── Home responsive panels (v2 command bridge) ──────────────────────────
enum class HPhase { Empty, Ready, Live, Stalled };

struct Snap {
    HPhase phase = HPhase::Empty;
    bool live = false;
    bool contentFocus = false;
    int cursor = 0;
    float focusT = 1.f;
    int64_t now = 0;
    int64_t stallMs = 45000;
    std::string name, tags, engine;
    std::string sessId, sessTitle, sessAge;
    std::string clockStr, workspace, uptime, build;
    std::string promptSnip, respSnip;
    Live lv;
    int pendingOps = 0, tokenBytes = 0, actionCount = 0, resultCount = 0;
    int lastStreamBytes = 0;
    int64_t turnStartMs = 0, lastTurnElapsedMs = 0, lastTokenMs = 0;
    int64_t procStartMs = 0;
    int iterCur = 0, iterCap = 0;
    float ctxShown = 0.f, costShown = 0.f;
    double tokShown = 0.0;
    float ctxFrac = 0.f, armFrac = -1.f, costFrac = -1.f;
    bool hasCostCap = false;
    const ShellModel* m = nullptr;
    const model::DashboardState* d = nullptr;
    model::WorkflowRunState wf;
    std::vector<std::pair<std::string, int>> kinds;
    const std::string* comp = nullptr;
    int labCount = 0;
    int allManifests = 0;
    std::vector<int> recents;
    std::vector<int> activity;  // sessions touched per day, oldest first
    int maxTurns = 1;           // busiest recent session (turn-bar scale)
};

inline std::string bodySnippet(const std::string& body, int maxChars) {
    if (body.empty() || maxChars <= 0) return {};
    std::string out;
    out.reserve(static_cast<size_t>(maxChars + 4));
    bool prevSpace = true;
    for (char c : body) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
        if (c == ' ') {
            if (prevSpace) continue;
            prevSpace = true;
        } else {
            prevSpace = false;
        }
        out.push_back(c);
        if (static_cast<int>(out.size()) >= maxChars) {
            out += "…";
            break;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

inline std::string lastUserSnippet(const ShellModel& m, int maxChars) {
    for (auto it = m.rootRows.rbegin(); it != m.rootRows.rend(); ++it)
        if (it->kind == TimelineKind::User && !it->body.empty())
            return bodySnippet(it->body, maxChars);
    return {};
}

inline std::string wallClock() {
    std::time_t t = std::time(nullptr);
    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M", &tmv);
    return buf;
}

inline std::string cachedWorkspace() {
    static std::string ws = [] {
        char buf[1024] = {0};
        if (!::getcwd(buf, sizeof(buf) - 1)) return std::string("—");
        std::string p(buf);
        const size_t slash = p.find_last_of('/');
        const std::string base = slash == std::string::npos ? p : p.substr(slash + 1);
        return base.empty() ? std::string("/") : base;
    }();
    return ws;
}

inline int64_t processStartMs() {
    static const int64_t t = model::DashboardState::nowMs();
    return t;
}

inline const std::vector<int>& tokenRing(const ShellModel& m, bool live, int64_t now) {
    static std::vector<int> ring(16, 0);
    static int64_t lastSample = 0;
    if (live) {
        if (lastSample == 0 || now - lastSample >= 220) {
            lastSample = now;
            for (size_t i = 0; i + 1 < ring.size(); ++i) ring[i] = ring[i + 1];
            ring[ring.size() - 1] = m.tokenBytes;
        }
    } else {
        lastSample = 0;
    }
    return ring;
}

struct Tween {
    double from = 0.0, to = -1.0, val = -1.0;
    int64_t start = 0;
};
inline double tweenTo(Tween& tw, double target, int64_t now, bool animate) {
    if (tw.to < 0.0) {
        tw.from = tw.to = tw.val = target;
        tw.start = now;
        return target;
    }
    if (target != tw.to) {
        tw.from = tw.val;
        tw.to = target;
        tw.start = now;
    }
    if (!animate) {
        tw.val = target;
        return target;
    }
    const float t = clamp01(static_cast<float>(now - tw.start) / 180.f);
    tw.val = tw.from + (tw.to - tw.from) * easeOut(t);
    return tw.val;
}

inline void well(inkcell::Surface& s, inkcell::Rect r, inkcell::Style st) {
    if (r.w < 1 || r.h < 1) return;
    s.fill(r, " ", st);
}

inline void putRight(inkcell::Surface& s, int rightX, int y, const std::string& str,
                     inkcell::Style st, int minX = -100000) {
    const std::string cut = inkcell::text::truncate(str, std::max(0, rightX - minX));
    const int w = inkcell::text::display_width(cut);
    if (rightX - w >= minX) s.text({rightX - w, y}, cut, st);
}

inline std::string phaseWord(HPhase p, int64_t now) {
    switch (p) {
        case HPhase::Live: return std::string("● LIVE  ") + spinFrame(now);
        case HPhase::Stalled:
            return ((now / 480) % 2 == 0) ? "▲ STALLED" : "  stalled";
        case HPhase::Ready: return "○ READY";
        case HPhase::Empty: break;
    }
    return "○ NO SESSION";
}

inline inkcell::Style phaseStyle(HPhase p) {
    switch (p) {
        case HPhase::Live: return theme::green();
        case HPhase::Stalled: return theme::amber();
        case HPhase::Ready: return theme::cyan();
        case HPhase::Empty: break;
    }
    return theme::muted();
}

// Live token-rate strip. Only ever drawn from real stream samples; idle
// surfaces use the activity strip instead of a synthetic waveform.
inline void waveformStrip(inkcell::Surface& s, int x, int y, int w, const Snap& S) {
    if (w < 4 || !S.live) return;
    static const char* kBlocks[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    const auto& ring = tokenRing(*S.m, S.live, S.now);
    int maxV = 1;
    for (int v : ring) maxV = std::max(maxV, v);
    const int n = static_cast<int>(ring.size());
    for (int i = 0; i < w; ++i) {
        const int v = ring[static_cast<size_t>((i + std::max(0, n - w)) % n)];
        const int lvl = std::max(0, std::min(7, v * 7 / maxV));
        s.put({x + i, y}, kBlocks[lvl], theme::cyan_soft());
    }
}

// Days since an ISO-8601 UTC timestamp (-1 on garbage).
inline int daysAgo(const std::string& iso, std::time_t nowT) {
    if (iso.size() < 19) return -1;
    std::tm tm{};
    tm.tm_year = std::atoi(iso.substr(0, 4).c_str()) - 1900;
    tm.tm_mon = std::atoi(iso.substr(5, 2).c_str()) - 1;
    tm.tm_mday = std::atoi(iso.substr(8, 2).c_str());
    tm.tm_hour = std::atoi(iso.substr(11, 2).c_str());
    tm.tm_min = std::atoi(iso.substr(14, 2).c_str());
    tm.tm_sec = std::atoi(iso.substr(17, 2).c_str());
    const std::time_t then = timegm(&tm);
    if (then <= 0 || then > nowT + 86400) return -1;
    return static_cast<int>((nowT - then) / 86400);
}

// Sessions touched per day over the last `days` days, oldest first. Cached
// per minute so the draw loop never re-parses timestamps every frame.
inline const std::vector<int>& activityBuckets(const std::vector<session::SessionManager::SessionInfo>& sessions,
                                               int days, int64_t nowMs) {
    static std::vector<int> out;
    static int64_t stamp = -1;
    static size_t cnt = 0;
    static int cachedDays = 0;
    const int64_t minute = nowMs / 60000;
    if (minute != stamp || cnt != sessions.size() || cachedDays != days) {
        stamp = minute;
        cnt = sessions.size();
        cachedDays = days;
        out.assign(static_cast<size_t>(days), 0);
        const std::time_t nowT = std::time(nullptr);
        for (const auto& se : sessions) {
            if (se.isSubagent()) continue;
            const int d = daysAgo(se.updated, nowT);
            if (d >= 0 && d < days) ++out[static_cast<size_t>(days - 1 - d)];
        }
    }
    return out;
}

// `label  ▁▃·█▅  N` heat strip of sessions per day (right edge = today).
inline void activityStrip(inkcell::Surface& s, int x, int y, int w, const Snap& S,
                          const char* label) {
    if (w < 12) return;
    static const char* kBlocks[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    const int lw = inkcell::text::display_width(label);
    int total = 0;
    const int cells = std::max(4, std::min(28, w - lw - 8));
    const auto& act = activityBuckets(S.d->sessions, cells, S.now);
    int maxV = 1;
    for (int v : act) { maxV = std::max(maxV, v); total += v; }
    s.text({x, y}, label, theme::dim());
    for (int i = 0; i < cells; ++i) {
        const int v = act[static_cast<size_t>(i)];
        if (v <= 0) {
            s.put({x + lw + 1 + i, y}, "·", theme::muted());
        } else {
            const int lvl = std::max(0, std::min(7, (v * 7 + maxV - 1) / maxV));
            s.put({x + lw + 1 + i, y}, kBlocks[lvl],
                  i == cells - 1 ? theme::cyan() : theme::violet_soft());
        }
    }
    s.text({x + lw + 2 + cells, y},
           inkcell::text::truncate(std::to_string(total) + " sess", std::max(1, w - lw - cells - 2)),
           theme::italic_dim());
}

inline void drawIdentityPanel(inkcell::Surface& s, inkcell::Rect r, const Snap& S) {
    if (r.w < 6 || r.h < 1) return;
    auto clip = s.scoped_compositing(s.compositing(), s.composite_alpha());
    well(s, r, theme::panel_2());
    const int x = r.x + 2;
    const int right = r.x + r.w - 2;
    const int w = std::max(4, right - x);
    const auto accent = phaseStyle(S.phase);
    const std::string chip = phaseWord(S.phase, S.now);

    // Gradient accent rail on the left edge.
    for (int row = 0; row < r.h; ++row) {
        const float t = (S.phase == HPhase::Live ? 0.95f : 0.55f) * (1.f - 0.12f * row);
        s.put({r.x, r.y + row}, "▌",
              inkcell::Style::normal().with_bg(theme::panel_2().bg).with_fg(
                  lerpColor(theme::panel_2().bg, accent.fg, clamp01(t))));
    }

    if (r.h == 1) {
        s.text({x, r.y}, "LEVIATHAN", theme::cyan());
        int cx = x + 9;
        const std::string nm = inkcell::text::truncate(S.name, std::max(4, w / 4));
        if (cx + 2 + inkcell::text::display_width(nm) < right) {
            s.text({cx + 2, r.y}, nm, theme::bright());
            cx += 2 + inkcell::text::display_width(nm);
        }
        if (cx + 2 + inkcell::text::display_width(chip) < right) {
            s.text({cx + 2, r.y}, chip, accent);
            cx += 2 + inkcell::text::display_width(chip);
        }
        putRight(s, right, r.y, S.engine, theme::italic_dim(), cx + 1);
        return;
    }

    if (r.h >= 6) {
        // Tall command rail (XL left column).
        int y = r.y + 0;
        s.text({x, y}, "LEVIATHAN", theme::cyan());
        putRight(s, right, y, S.clockStr, theme::text(), x + 10);
        ++y;
        s.text({x, y}, inkcell::text::truncate(S.name, w), theme::bright());
        ++y;
        if (!S.tags.empty()) {
            s.text({x, y}, inkcell::text::truncate(S.tags, w), theme::muted());
            ++y;
        }
        if (y < r.y + r.h) { s.text({x, y}, chip, accent); ++y; }
        if (y < r.y + r.h) {
            s.text({x, y}, inkcell::text::truncate(S.engine, w), theme::italic_dim());
            ++y;
        }
        if (y < r.y + r.h) {
            std::string sess;
            if (S.sessId.empty()) sess = "no session armed";
            else {
                sess = "sess " + S.sessId;
                if (!S.sessTitle.empty()) sess += "  ·  " + S.sessTitle;
                if (!S.sessAge.empty()) sess += "  ·  " + S.sessAge;
            }
            s.text({x, y}, inkcell::text::truncate(sess, w),
                   S.sessId.empty() ? theme::muted() : theme::text());
            ++y;
        }
        if (y < r.y + r.h) {
            s.text({x, y},
                   inkcell::text::truncate(S.workspace + "  ·  " + S.build + "  ·  up " + S.uptime, w),
                   theme::dim());
            ++y;
        }
        if (y < r.y + r.h) {
            std::string liveLine;
            if (S.live) {
                liveLine = "turn " + fmtDur(std::max<int64_t>(0, S.now - S.turnStartMs));
                if (S.iterCap > 0)
                    liveLine += "  ·  iter " + std::to_string(std::max(1, S.iterCur)) + "/" +
                                std::to_string(S.iterCap);
                if (S.pendingOps > 0) liveLine += "  ·  " + std::to_string(S.pendingOps) + " open";
                if (S.tokenBytes > 0)
                    liveLine += "  ·  " + std::to_string(S.tokenBytes / 1024) + "k rx";
            } else if (S.lastTurnElapsedMs > 0) {
                liveLine = "last turn " + fmtDur(S.lastTurnElapsedMs);
            } else {
                liveLine = "idle";
            }
            s.text({x, y}, inkcell::text::truncate(liveLine, w),
                   S.live ? theme::text() : theme::muted());
            ++y;
        }
        return;
    }

    // Compact horizontal strip (2..5 rows).
    int y = r.y;
    s.text({x, y}, "LEVIATHAN", theme::cyan());
    int cx = x + 11;
    const std::string nm = inkcell::text::truncate(S.name, std::max(4, w / 3));
    s.text({cx, y}, nm, theme::bright());
    cx += inkcell::text::display_width(nm) + 2;
    if (cx + inkcell::text::display_width(chip) + 1 <= right) {
        s.text({cx, y}, chip, accent);
        cx += inkcell::text::display_width(chip) + 2;
    }
    if (!S.tags.empty() && cx < right - 6)
        s.text({cx, y}, inkcell::text::truncate(S.tags, right - cx), theme::muted());
    putRight(s, right, y, S.clockStr, theme::text(), cx + 1);
    ++y;
    if (y >= r.y + r.h) return;

    // Row 1: engine + session + workspace.
    s.text({x, y}, inkcell::text::truncate(S.engine, std::max(6, w / 3)), theme::italic_dim());
    int sx = x + std::min(w / 3, inkcell::text::display_width(S.engine)) + 3;
    std::string sess;
    if (S.sessId.empty()) sess = "no session armed  ·  n new";
    else {
        sess = "sess " + S.sessId;
        if (!S.sessTitle.empty()) sess += "  ·  " + S.sessTitle;
        if (!S.sessAge.empty()) sess += "  ·  " + S.sessAge;
    }
    if (sx < right - 10)
        s.text({sx, y}, inkcell::text::truncate(sess, right - sx), 
               S.sessId.empty() ? theme::muted() : theme::text());
    ++y;

    if (r.h >= 3 && y < r.y + r.h) {
        std::string line = S.workspace + "  ·  " + S.build + "  ·  up " + S.uptime;
        if (S.live) {
            line += "  ·  turn " + fmtDur(std::max<int64_t>(0, S.now - S.turnStartMs));
            if (S.iterCap > 0)
                line += "  ·  iter " + std::to_string(std::max(1, S.iterCur)) + "/" +
                        std::to_string(S.iterCap);
            if (S.pendingOps > 0) line += "  ·  " + std::to_string(S.pendingOps) + " open";
        } else if (S.lastTurnElapsedMs > 0) {
            line += "  ·  last turn " + fmtDur(S.lastTurnElapsedMs);
        }
        s.text({x, y}, inkcell::text::truncate(line, w),
               S.live ? theme::text() : theme::dim());
        ++y;
    }
    if (r.h >= 4 && y < r.y + r.h && S.live) {
        // Live token-rate strip on the spare row.
        waveformStrip(s, x, y, w, S);
        ++y;
    }
}

inline void drawStagePanel(inkcell::Surface& s, inkcell::Rect r, const Snap& S) {
    if (r.w < 8 || r.h < 1) return;
    well(s, r, theme::panel_2());
    const auto accent = phaseStyle(S.phase);
    const int x = r.x + 2;
    const int w = std::max(4, r.w - 4);
    const int right = r.x + r.w - 2;

    // Accent rail + live scan.
    for (int row = 0; row < r.h; ++row) {
        const float t = 0.85f * (1.f - 0.08f * row);
        s.put({r.x, r.y + row}, "▌",
              inkcell::Style::normal().with_bg(theme::panel_2().bg).with_fg(
                  lerpColor(theme::panel_2().bg, accent.fg, clamp01(t))));
    }
    if (S.live && r.h >= 3) {
        const int scanRow = r.y + static_cast<int>((S.now / 140) % std::max(1, r.h));
        s.put({r.x, scanRow}, "▌", accent);
    }

    int y = r.y;
    // Header line: NOW + phase + key telemetry.
    if (r.h >= 2) {
        s.text({x, y}, "NOW", theme::bright());
        int hx = x + 4;
        const std::string chip = phaseWord(S.phase, S.now);
        if (hx + inkcell::text::display_width(chip) <= right) {
            s.text({hx, y}, chip, accent);
            hx += inkcell::text::display_width(chip) + 2;
        }
        std::string tele;
        if (S.live) {
            tele = "turn " + fmtDur(std::max<int64_t>(0, S.now - S.turnStartMs));
            if (S.iterCap > 0)
                tele += "  iter " + std::to_string(std::max(1, S.iterCur)) + "/" +
                        std::to_string(S.iterCap);
            if (S.pendingOps > 0) tele += "  " + std::to_string(S.pendingOps) + " open";
            if (S.tokenBytes > 0)
                tele += "  " + std::to_string(S.tokenBytes / 1024) + "k rx";
        } else if (S.phase == HPhase::Stalled) {
            tele = "no token for " +
                   fmtDur(std::max<int64_t>(0, S.now - S.lastTokenMs)) + " (stall)";
        } else if (S.lastTurnElapsedMs > 0) {
            tele = "last turn " + fmtDur(S.lastTurnElapsedMs);
        }
        const std::string cut = inkcell::text::truncate(tele, std::max(0, right - hx));
        if (!cut.empty() && hx < right) s.text({hx, y}, cut, theme::italic_dim());
        ++y;
    }

    const int actionRows = (r.h >= 4) ? 1 : 0;
    const int bodyBottom = r.y + r.h - actionRows;
    const int lineBudget = std::max(0, bodyBottom - y);

    if (S.phase == HPhase::Empty) {
        if (lineBudget >= 1) {
            s.text({x, y}, "Start a new session", theme::bright());
            ++y;
        }
        if (lineBudget >= 2) {
            s.text({x, y}, "arm an agent, then type the first prompt",
                   theme::muted());
            ++y;
        }
        // Ready agents (prod first) with their engine; real manifests only.
        if (y + 1 < bodyBottom) ++y;
        if (y < bodyBottom && !S.d->agents.empty() && (bodyBottom - y) >= 3) {
            int prod = 0;
            for (const auto& a : S.d->agents)
                if (a.source != "lab") ++prod;
            s.text({x, y}, "READY", theme::violet_soft());
            putRight(s, right, y, std::to_string(prod) + " agents  ·  m browse", theme::dim(),
                     x + 7);
            ++y;
            // Preferred agents first, then the rest of the prod registry, as
            // many rows as the stage can actually hold.
            std::vector<const catalog::AgentEntry*> order;
            static const char* kPrefAgents[] = {"default", "deepsearch", "brainstormer"};
            for (const char* want : kPrefAgents)
                for (const auto& a : S.d->agents)
                    if (a.source != "lab" && a.name == want) order.push_back(&a);
            for (const auto& a : S.d->agents) {
                if (a.source == "lab") continue;
                bool seen = false;
                for (const auto* o : order) seen = seen || o == &a;
                if (!seen) order.push_back(&a);
            }
            int agShown = 0;
            for (const auto* ap : order) {
                if (y >= bodyBottom - 1) break;
                const auto& a = *ap;
                s.text({x, y}, "▸", agShown == 0 ? theme::cyan() : theme::muted());
                s.text({x + 2, y}, inkcell::text::truncate(a.name, 16),
                       agShown == 0 ? theme::text() : theme::muted());
                if (!a.provider.empty() || !a.model.empty())
                    s.text({x + 19, y},
                           inkcell::text::truncate(nonempty(a.provider, "?") + "/" +
                                                       nonempty(a.model, "?"),
                                                   std::max(1, w - 19)),
                           theme::italic_dim());
                ++y;
                ++agShown;
            }
        }
    } else {
        const int promptLines = (lineBudget >= 5) ? std::min(2, lineBudget / 3) : 1;
        if (!S.promptSnip.empty() && lineBudget >= 1) {
            const auto wrapped = inkcell::text::wrap_words("› " + S.promptSnip, w);
            for (int i = 0; i < promptLines && y < bodyBottom && i < (int)wrapped.size(); ++i) {
                s.text({x, y}, wrapped[static_cast<size_t>(i)],
                       i == 0 ? theme::text() : theme::muted());
                ++y;
            }
        }
        if (y >= bodyBottom) return;
        if (!S.respSnip.empty()) {
            const auto wrapped = inkcell::text::wrap_words(S.respSnip, w);
            int emitted = 0;
            for (const auto& ln : wrapped) {
                if (y >= bodyBottom) break;
                s.text({x, y}, inkcell::text::truncate(ln, w),
                       emitted == 0 ? theme::italic() : theme::muted());
                ++y;
                ++emitted;
            }
        } else if (S.phase == HPhase::Live) {
            const std::string st = S.m->status.empty() ? std::string("working") : S.m->status;
            s.text({x, y}, inkcell::text::truncate(st + "…", w), theme::italic_dim());
            ++y;
        } else if (S.phase == HPhase::Ready) {
            s.text({x, y}, "idle  ·  c chat  ·  n new",
                   theme::muted());
            ++y;
        }
    }

    // Contextual action line (real keys only).
    if (actionRows > 0) {
        const int ay = r.y + r.h - 1;
        std::string acts;
        if (S.phase == HPhase::Live || S.phase == HPhase::Stalled) {
            acts = "Open chat · c    Stop · x    New · n";
        } else if (S.phase == HPhase::Ready) {
            acts = "Open chat · c    Resume latest · r    New · n";
        } else {
            acts = "Start new · n    Open chat · c";
        }
        s.text({x, ay}, inkcell::text::truncate(acts, w), theme::cyan_soft());
    }
}

inline void drawQuickPanel(inkcell::Surface& s, inkcell::Rect r, const Snap& S) {
    if (r.w < 12 || r.h < 1) return;
    static const char* kActs[] = {"OPEN", "NEW", "SESSIONS", "REGISTRY"};
    std::string subs[4];
    subs[0] = S.live ? "● live · open" : (S.sessId.empty() ? "open chat" : "resume chat");
    subs[1] = "arm + chat";
    subs[2] = std::to_string(S.d->sessions.size()) + " sessions" +
              (S.live ? " · 1 live" : "");
    subs[3] = std::to_string(S.allManifests) + " manifests";
    const float selT = easeOut(S.focusT);
    auto tile = [&](inkcell::Rect t, int i) {
        if (t.w < 4 || t.h < 1) return;
        const bool on = S.contentFocus && S.cursor == i;
        auto bg = on ? inkcell::Style::normal().with_bg(lerpColor(theme::panel_2().bg,
                                                                  theme::panel_3().bg, selT))
                     : theme::panel_2();
        s.fill(t, " ", bg);
        auto st = (on ? theme::bright() : theme::dim()).with_bg(bg.bg);
        st.bold = on;
        if (on) {
            s.put({t.x, t.y}, "▌",
                  inkcell::Style::normal().with_bg(bg.bg).with_fg(
                      lerpColor(bg.bg, theme::cyan().fg, 0.4f + 0.6f * selT)));
        }
        const int tx = t.x + (on ? 2 : 1);
        s.text({tx, t.y}, inkcell::text::truncate(kActs[i], std::max(1, t.w - (tx - t.x))), st);
        if (t.h >= 2) {
            s.text({tx, t.y + 1},
                   inkcell::text::truncate(subs[i], std::max(1, t.w - (tx - t.x))),
                   (on ? theme::muted() : theme::dim()).with_bg(bg.bg));
        }
    };

    if (r.h >= 7 && r.w < 46) {
        // Vertical command column (XL).
        const int rowH = std::max(1, r.h / 4);
        for (int i = 0; i < 4; ++i) {
            inkcell::Rect t{r.x, r.y + i * rowH, r.w, std::min(rowH, r.h - i * rowH)};
            if (t.h < 1) break;
            tile(t, i);
        }
    } else if (r.h >= 4 && r.w < 64) {
        // 2x2 grid (portrait narrow).
        const int tw = std::max(1, (r.w - 1) / 2);
        const int th = std::max(1, (r.h - 1) / 2);
        for (int i = 0; i < 4; ++i) {
            const int col = i % 2, row = i / 2;
            inkcell::Rect t{r.x + col * (tw + 1), r.y + row * (th + 1), tw,
                            std::min(th, r.h - row * (th + 1))};
            tile(t, i);
        }
    } else {
        // Horizontal deck (M / L / short / tiny).
        const int gap = 1;
        const int tw = std::max(1, (r.w - gap * 3) / 4);
        const int th = std::min(r.h, 2);
        for (int i = 0; i < 4; ++i) {
            inkcell::Rect t{r.x + i * (tw + gap), r.y, tw, th};
            tile(t, i);
        }
    }
}

inline void drawMetersPanel(inkcell::Surface& s, inkcell::Rect r, const Snap& S) {
    if (r.w < 14 || r.h < 1) return;
    well(s, r, theme::panel_2());
    const int x = r.x + 2;
    const int w = std::max(8, r.w - 4);
    int y = r.y;
    const int bottom = r.y + r.h;

    auto drawCtx = [&](int mx, int my, int mw) {
        if (mw < 14 || my >= bottom) return;
        const float arm = S.armFrac;
        const float f = S.ctxFrac;
        const auto st = f > 0.92f ? theme::red() : (f > 0.72f ? theme::amber() : theme::cyan_soft());
        // Match chat-footer token formatting ("4.0M" not "4.00M").
        auto tok = [](int n) {
            std::string s = formatTokensShort(n);
            auto dot = s.find('.');
            if (dot != std::string::npos) {
                size_t end = s.find_first_not_of("0123456789", dot + 1);
                if (end == std::string::npos) end = s.size();
                while (end > dot + 2 && s[end - 1] == '0') {
                    s.erase(end - 1, 1);
                    --end;
                }
            }
            return s;
        };
        std::string val = tok(static_cast<int>(S.ctxShown));
        const std::string maxS = "/" + tok(S.lv.ctxMax);
        if (mw >= 30 && static_cast<int>(val.size() + maxS.size()) < 14) val += maxS;
        meter(s, mx, my, mw, "ctx", val, f, st, arm, S.live ? S.now : -1);
        // pressure chip on far right if space (one decimal under 10%)
        if (mw >= 34) {
            char pb[16];
            const float pct = f * 100.f;
            if (pct < 9.95f) std::snprintf(pb, sizeof(pb), "%.1f%%", pct);
            else std::snprintf(pb, sizeof(pb), "%d%%", static_cast<int>(pct + 0.5f));
            putRight(s, mx + mw, my, pb,
                     f > 0.72f ? (f > 0.92f ? theme::red() : theme::amber()) : theme::dim(),
                     mx + mw - 4);
        }
    };
    auto drawSpend = [&](int mx, int my, int mw) {
        if (mw < 14 || my >= bottom) return;
        if (S.hasCostCap) {
            const std::string val = formatUsd(S.costShown) + "/" + formatUsd(S.lv.maxCost);
            const auto st = S.costFrac > 0.85f ? theme::red() : theme::amber_soft();
            meter(s, mx, my, mw, "spend", val, std::max(0.f, S.costFrac), st, -1.f,
                  S.live ? S.now : -1);
        } else {
            s.text({mx, my}, "spend", theme::dim());
            s.text({mx + 6, my},
                   inkcell::text::truncate(formatUsd(S.costShown) + "  ·  no cap",
                                           std::max(1, mw - 6)),
                   theme::amber_soft());
        }
    };
    auto drawThroughput = [&](int mx, int my, int mw) {
        if (mw < 14 || my >= bottom) return;
        s.text({mx, my}, "tok", theme::dim());
        const std::string v = formatTokensShort(static_cast<int>(S.tokShown));
        s.text({mx + 4, my}, inkcell::text::truncate(v, std::max(1, mw - 12)),
               theme::violet_soft());
        const int vw = inkcell::text::display_width(v);
        const int sx = mx + 4 + std::min(vw, std::max(1, mw - 12)) + 2;
        const int sw = std::min(16, mx + mw - sx);
        if (sw >= 4) {
            static const char* kBlocks[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
            const auto& ring = tokenRing(*S.m, S.live, S.now);
            int maxV = 1;
            for (int vv : ring) maxV = std::max(maxV, vv);
            const int n = static_cast<int>(ring.size());
            for (int i = 0; i < sw; ++i) {
                int lvl = ring[static_cast<size_t>((i + (n - sw > 0 ? n - sw : 0)) % n)] * 7 / maxV;
                lvl = std::max(0, std::min(7, lvl));
                s.put({sx + i, my}, kBlocks[lvl],
                      S.live ? theme::violet_soft() : theme::muted());
            }
        }
    };
    // Prompt-cache hit rate for this session: cached / prompt tokens.
    auto drawCache = [&](int mx, int my, int mw) {
        if (mw < 14 || my >= bottom) return;
        if (S.lv.promptTokens <= 0) {
            s.text({mx, my}, "cache", theme::dim());
            s.text({mx + 6, my}, "no calls yet", theme::muted());
            return;
        }
        const float f = clamp01(static_cast<float>(S.lv.cachedTokens) /
                                static_cast<float>(S.lv.promptTokens));
        char v[16];
        std::snprintf(v, sizeof(v), "%d%%", static_cast<int>(f * 100.f + 0.5f));
        const auto st = f >= 0.6f ? theme::green_soft()
                                  : (f >= 0.25f ? theme::amber_soft() : theme::red());
        meter(s, mx, my, mw, "cache", v, f, st, -1.f, -1);
    };
    // Compaction state as glyphs: trim/filter/compaction armed + last event.
    auto drawGuards = [&](int mx, int my, int mw) {
        if (mw < 14 || my >= bottom || !S.lv.wired) return;
        int cx = mx;
        auto chip = [&](const char* name, bool on) {
            const int cw = inkcell::text::display_width(name) + 3;
            if (cx + cw > mx + mw) return;
            s.text({cx, my}, on ? "●" : "○", on ? theme::green_soft() : theme::muted());
            s.text({cx + 2, my}, name, on ? theme::muted() : theme::dim());
            cx += cw;
        };
        chip("trim", S.lv.trimOn);
        chip("filter", S.lv.trimFilter);
        chip("compact", !S.lv.compProfile.empty());
        if (S.comp && cx + 8 < mx + mw)
            s.text({cx + 1, my}, inkcell::text::truncate("· " + *S.comp, mx + mw - cx - 1),
                   theme::italic_dim());
    };

    if (r.w >= 72 && r.h >= 2) {
        const int cw = (w - 1) / 2;
        drawCtx(x, y, cw - 1);
        drawSpend(x + cw + 1, y, w - cw - 1);
        ++y;
        if (y < bottom) {
            drawThroughput(x, y, cw);
            drawCache(x + cw + 1, y, w - cw - 1);
            ++y;
        }
        if (y < bottom) {
            const int r2 = x + cw + 1;
            if (S.live && S.iterCap > 0) {
                const float itf = static_cast<float>(std::max(1, S.iterCur)) /
                                  static_cast<float>(S.iterCap);
                meter(s, x, y, cw, "iter",
                      std::to_string(std::max(1, S.iterCur)) + "/" + std::to_string(S.iterCap),
                      itf, theme::violet_soft(), -1.f, S.now);
            } else {
                s.text({x, y}, "act", theme::dim());
                s.text({x + 4, y},
                       inkcell::text::truncate(std::to_string(S.actionCount) + " actions  " +
                                                   std::to_string(S.resultCount) + " results",
                                               std::max(1, cw - 4)),
                       theme::muted());
            }
            drawGuards(r2, y, w - cw - 1);
            ++y;
        }
    } else {
        drawCtx(x, y, w);
        ++y;
        if (y < bottom) { drawSpend(x, y, w); ++y; }
        if (y < bottom) { drawCache(x, y, w); ++y; }
        if (y < bottom) { drawThroughput(x, y, w); ++y; }
        if (y < bottom) { drawGuards(x, y, w); ++y; }
    }
}

inline void drawRecentsPanel(inkcell::Surface& s, inkcell::Rect r, const Snap& S) {
    if (r.w < 10 || r.h < 1) return;
    well(s, r, theme::panel_2());
    const int x = r.x + 2;
    const int w = std::max(6, r.w - 4);
    const int right = r.x + r.w - 2;
    int y = r.y;

    int favN = 0, armedN = 0;
    for (const auto& sess : S.d->sessions) {
        if (S.d->favoriteSessionIds.count(sess.id)) ++favN;
        if (sess.id == S.d->armedSessionId && sess.turnCount == 0) ++armedN;
    }
    if (r.h >= 2) {
        s.text({x, y}, "RECENT", theme::violet());
        std::string meta = "  " + std::to_string(S.d->sessions.size()) + " on disk";
        if (favN > 0) meta += "  ★" + std::to_string(favN);
        if (armedN > 0) meta += "  " + std::to_string(armedN) + " armed";
        if (S.live) meta += "  · 1 live";
        s.text({x + 6, y}, inkcell::text::truncate(meta, std::max(0, right - x - 6)),
               theme::italic_dim());
        ++y;
    }
    const int rowsAvail = std::max(0, r.y + r.h - y);
    if (rowsAvail <= 0) return;
    if (S.recents.empty()) {
        s.text({x, y}, "no sessions yet — n new", theme::muted());
        return;
    }
    const int total = static_cast<int>(S.recents.size());
    int focusRow = 0;
    if (S.cursor >= model::DashboardState::kHomeActionN)
        focusRow = S.cursor - model::DashboardState::kHomeActionN;
    focusRow = std::max(0, std::min(total - 1, focusRow));
    int start = 0;
    if (total > rowsAvail) start = std::max(0, std::min(focusRow - rowsAvail / 2, total - rowsAvail));
    const float rowSelT = easeOut(S.focusT);
    for (int row = start; row < total && y < r.y + r.h; ++row) {
        const int idx = S.recents[static_cast<size_t>(row)];
        const auto& sess = S.d->sessions[static_cast<size_t>(idx)];
        const bool on = S.contentFocus && S.cursor == model::DashboardState::kHomeActionN + row;
        const bool cur = !S.sessId.empty() && sess.id == S.m->activeSessionId;
        const bool fav = S.d->favoriteSessionIds.count(sess.id) > 0;
        auto bg = on ? inkcell::Style::normal().with_bg(lerpColor(theme::panel_2().bg,
                                                                  theme::panel_3().bg, rowSelT))
                     : theme::panel_2();
        s.fill({r.x, y, r.w, 1}, " ", bg);
        if (on) s.text({r.x, y}, "▌", theme::cyan().with_bg(bg.bg));
        std::string title = !sess.title.empty() ? sess.title
                                                : (sess.agentName.empty() ? idSuffix(sess.id)
                                                                          : sess.agentName);
        if (fav) title = "★ " + title;
        const std::string mark = on ? "▸ " : ((cur && S.live) ? "● " : (cur ? "◉ " : "  "));
        // Right block: agent, turn-weight bar (scaled to the busiest listed
        // session), relative age. Fixed columns so rows align.
        const std::string age = model::relativeTimeAgo(sess.updated);
        const int barW = 5;
        const int ageW = 8;
        const int agentW = std::min(12, std::max(0, w / 4));
        const bool showRight = w >= 44;
        const int rightW = showRight ? agentW + 1 + barW + 1 + ageW : 0;
        const int availW = w - 2;
        std::string label = mark + inkcell::text::truncate(title, std::max(1, availW - rightW - 2 - (showRight ? 1 : 0)));
        auto st = (on ? theme::bright()
                      : (cur && S.live ? theme::green()
                                       : (cur ? theme::text() : theme::muted())))
                      .with_bg(bg.bg);
        if (on) st.bold = true;
        s.text({x, y}, label, st);
        if (showRight) {
            const int rx0 = x + availW - rightW;
            s.text({rx0, y},
                   inkcell::text::truncate(nonempty(sess.agentName, "?"), agentW),
                   theme::dim().with_bg(bg.bg));
            const int fillN = sess.turnCount == 0
                                  ? 0
                                  : std::max(1, static_cast<int>(sess.turnCount) * barW /
                                                    std::max(1, S.maxTurns));
            for (int i = 0; i < barW; ++i)
                s.put({rx0 + agentW + 1 + i, y}, i < fillN ? "▰" : "▱",
                      (i < fillN ? (cur && S.live ? theme::green_soft() : theme::violet_soft())
                                 : theme::muted())
                          .with_bg(bg.bg));
            putRight(s, x + availW, y, (cur && S.live) ? std::string("live") : age,
                     (cur && S.live ? theme::green() : theme::italic_dim()).with_bg(bg.bg),
                     rx0 + agentW + barW + 2);
        }
        ++y;
    }
}

inline void drawPulsePanel(inkcell::Surface& s, inkcell::Rect r, const Snap& S) {
    if (r.w < 12 || r.h < 1) return;
    well(s, r, theme::panel_2());
    const int x = r.x + 2;
    const int right = r.x + r.w - 2;
    const int w = std::max(6, right - x);
    int y = r.y;
    const int bottom = r.y + r.h;

    if (r.w >= 56 && r.h <= 5) {
        // Compact chip strip (M / short / wide short pulse).
        int cx = x;
        s.text({cx, y}, "REG", theme::dim());
        cx += 4;
        for (const auto& kv : S.kinds) {
            const std::string chipS = std::to_string(kv.second) + " " + kv.first;
            if (cx + inkcell::text::display_width(chipS) + 3 > right) break;
            if (cx > x + 4) {
                s.text({cx, y}, "·", theme::muted());
                cx += 2;
            }
            s.text({cx, y}, chipS, theme::kindAccent(kv.first, false));
            cx += inkcell::text::display_width(chipS) + 1;
        }
        ++y;
        const auto& wf = S.wf;
        if (y < bottom && (wf.live || wf.status != model::RunStatus::Idle ||
                           !wf.path.empty())) {
            if (y < bottom) {
                workflowRail(s, x, y, w, S.now, wf);
                ++y;
            }
        }
        if (y < bottom) {
            activityStrip(s, x, y, w, S, "activity");
            ++y;
        }
        if (y < bottom && S.live) {
            waveformStrip(s, x, y, w, S);
            ++y;
        }
        return;
    }

    // Full vertical pulse rail.
    s.text({x, y}, "PULSE", theme::bright());
    putRight(s, right, y, std::to_string(S.allManifests) + " total", theme::italic_dim(), x + 6);
    ++y;

    int maxN = 1;
    for (const auto& kv : S.kinds) maxN = std::max(maxN, kv.second);
    int kindRows = 0;
    const int reserved = 5;  // workflow/relic/activity/waveform headroom
    const int maxKindRows = std::max(2, (bottom - y) - reserved);
    for (const auto& kv : S.kinds) {
        if (y >= bottom || kindRows >= maxKindRows) break;
        const int labelW = 8;
        s.text({x, y}, inkcell::text::truncate(kv.first, labelW),
               theme::kindAccent(kv.first, false));
        char cnt[8];
        std::snprintf(cnt, sizeof(cnt), "%3d", kv.second);
        s.text({x + labelW, y}, cnt, theme::text());
        const int bx = x + labelW + 4;
        const int bw = right - bx;
        if (bw >= 2) {
            const int fillN = maxN > 0 ? kv.second * bw / maxN : 0;
            for (int i = 0; i < bw; ++i)
                s.put({bx + i, y}, i < fillN ? "█" : "░",
                      i < fillN ? theme::kindAccent(kv.first, false) : theme::muted());
        }
        ++y;
        ++kindRows;
    }
    if (y < bottom) ++y;
    const auto& wf = S.wf;
    if (y < bottom && (wf.live || wf.status != model::RunStatus::Idle || !wf.path.empty())) {
        workflowRail(s, x, y, w, S.now, wf);
        ++y;
    }
    if (y < bottom && !S.d->relicHealth.empty()) {
        int up = 0;
        for (const auto& kv : S.d->relicHealth)
            if (kv.second) ++up;
        s.text({x, y}, "relics", theme::dim());
        int dx = x + 7;
        int shown = 0;
        for (const auto& kv : S.d->relicHealth) {
            if (dx + 2 > right || shown >= 12) break;
            s.text({dx, y}, kv.second ? "●" : "○",
                   kv.second ? theme::green_soft() : theme::red());
            dx += 2;
            ++shown;
        }
        putRight(s, right, y,
                 std::to_string(up) + "/" + std::to_string(S.d->relicHealth.size()) + " up",
                 up == static_cast<int>(S.d->relicHealth.size()) ? theme::green_soft()
                                                                  : theme::amber_soft(),
                 dx + 1);
        ++y;
    }
    if (y < bottom) {
        activityStrip(s, x, y, w, S, "activity");
        ++y;
    }
    if (y < bottom && S.live) {
        waveformStrip(s, x, y, w, S);
        ++y;
    }
}

inline void drawContinuePanel(inkcell::Surface& s, inkcell::Rect r, const Snap& S,
                              bool asContinue) {
    if (r.w < 12 || r.h < 1) return;
    well(s, r, theme::panel_2());
    const int x = r.x + 2;
    const int w = std::max(6, r.w - 4);
    const int right = r.x + r.w - 2;
    int y = r.y;
    const int bottom = r.y + r.h;

    const bool wfExists = !S.wf.path.empty() || S.wf.status != model::RunStatus::Idle;
    if (asContinue && wfExists) {
        s.text({x, y}, "CONTINUE", theme::bright());
        putRight(s, right, y, "r resume", theme::cyan_soft(), x + 9);
        ++y;
        if (y < bottom) {
            const std::string nm = S.wf.name.empty() ? std::string("workflow") : S.wf.name;
            s.text({x, y}, inkcell::text::truncate(nm + "  ·  " +
                                                       model::runStatusLabel(S.wf.status),
                                                   w),
                   theme::violet_soft());
            ++y;
        }
        if (y < bottom) {
            workflowRail(s, x, y, w, S.now, S.wf);
            ++y;
        }
    } else if (asContinue && !S.d->sessions.empty()) {
        s.text({x, y}, "CONTINUE", theme::bright());
        putRight(s, right, y, "↵ latest", theme::cyan_soft(), x + 9);
        ++y;
        const int idx = S.recents.empty() ? 0 : S.recents[0];
        if (idx >= 0 && idx < static_cast<int>(S.d->sessions.size())) {
            const auto& sess = S.d->sessions[static_cast<size_t>(idx)];
            if (y < bottom) {
                const std::string title = !sess.title.empty() ? sess.title : idSuffix(sess.id);
                s.text({x, y}, inkcell::text::truncate(title, w), theme::text());
                ++y;
            }
            if (y < bottom) {
                const std::string meta = nonempty(sess.agentName, "?") + "  ·  " +
                                         std::to_string(sess.turnCount) + " turns  ·  " +
                                         model::relativeTimeAgo(sess.updated);
                s.text({x, y}, inkcell::text::truncate(meta, w), theme::muted());
                ++y;
            }
        }
    } else if (asContinue) {
        s.text({x, y}, "CONTINUE", theme::bright());
        ++y;
        if (y < bottom) {
            s.text({x, y}, "no run history yet — n new session", theme::muted());
            ++y;
        }
    } else if (r.h >= 2) {
        activityStrip(s, x, y, w, S, "activity");
        ++y;
    }
    (void)right;
}


}  // namespace homeui

inline void MainScene::drawHome(inkcell::Surface& surface, inkcell::Rect frame) const {
    detail::ScopedProbe probe("home.page");
    const auto& dash = model_->dashboard;
    const int64_t now = model::DashboardState::nowMs();
    const bool live = model_->running;
    const bool contentFocus = dash.focus == model::DashboardFocus::Content;
    const homeui::Live lv = homeui::liveSnapshot(model_->rootAgent);
    const std::string liveId = model_->activeSessionId;

    // ── Snapshot (pure model reads; no fs/network in draw) ───────────────
    homeui::Snap S;
    S.now = now;
    S.live = live;
    S.contentFocus = contentFocus;
    S.cursor = dash.homeCursor;
    S.focusT = homeui::focusT(dash, dash.homeCursor);
    S.stallMs = lv.stallMs;
    S.lv = lv;
    S.m = model_.get();
    S.d = &dash;
    S.lv = lv;
    S.name = activeName();
    S.engine = nonempty(model_->agentProvider, nonempty(cfg_.provider, "?")) + "/" +
               nonempty(model_->agentModel, nonempty(cfg_.model, "?"));
    S.procStartMs = homeui::processStartMs();
    S.clockStr = homeui::wallClock();
    S.workspace = homeui::cachedWorkspace();
    S.uptime = homeui::fmtDur(std::max<int64_t>(0, now - S.procStartMs));
    S.build = "leviathan";

    // Phase.
    if (live) {
        const int64_t beat = model_->lastTokenMs > 0 ? model_->lastTokenMs : model_->turnStartMs;
        S.phase = (beat > 0 && now - beat > S.stallMs) ? homeui::HPhase::Stalled
                                                        : homeui::HPhase::Live;
    } else {
        S.phase = liveId.empty() ? homeui::HPhase::Empty : homeui::HPhase::Ready;
    }

    // Active agent tags / version from loaded manifest cache.
    for (const auto& me : dash.manifests) {
        if (me.kind != "agent") continue;
        const std::string ap = activeManifest();
        if (me.name == S.name || (!ap.empty() && me.path == ap)) {
            std::string tags;
            for (size_t i = 0; i < me.tags.size() && i < 4; ++i) {
                if (!tags.empty()) tags += " · ";
                tags += me.tags[i];
            }
            S.tags = tags;
            if (!me.version.empty()) S.build = "v" + me.version;
            break;
        }
    }

    // Session identity.
    if (!liveId.empty()) {
        S.sessId = suffix(liveId);
        for (const auto& sess : dash.sessions) {
            if (sess.id == liveId) {
                S.sessTitle = sess.title;
                S.sessAge = model::relativeTimeAgo(sess.updated);
                break;
            }
        }
    }
    S.promptSnip = homeui::lastUserSnippet(*model_, 260);
    S.respSnip = homeui::bodySnippet(model_->lastResponseBody(), 520);

    // Live telemetry.
    S.pendingOps = model_->pendingOps;
    S.tokenBytes = model_->tokenBytes;
    S.actionCount = model_->actionCount;
    S.resultCount = model_->resultCount;
    S.lastStreamBytes = model_->lastStreamBytes;
    S.turnStartMs = model_->turnStartMs;
    S.lastTurnElapsedMs = model_->lastTurnElapsedMs;
    S.lastTokenMs = model_->lastTokenMs;
    S.iterCur = lv.iterCur;
    S.iterCap = lv.iterCap;

    // Tweened instrument values (only animate while live; snap when idle so
    // idle-skip never parks a tween mid-flight).
    static homeui::Tween ctxTw, costTw, tokTw;
    S.ctxShown = static_cast<float>(homeui::tweenTo(ctxTw, lv.ctxUsed, now, live));
    S.costShown = static_cast<float>(homeui::tweenTo(costTw, lv.cost, now, live));
    S.tokShown = homeui::tweenTo(tokTw, static_cast<double>(lv.tokens), now, live);
    S.ctxFrac = static_cast<float>(lv.ctxUsed) /
                static_cast<float>(std::max(1, lv.ctxMax));
    S.armFrac = lv.compactAt > 0
                    ? static_cast<float>(lv.compactAt) /
                          static_cast<float>(std::max(1, lv.ctxMax))
                    : -1.f;
    S.hasCostCap = lv.maxCost > 0.0;
    S.costFrac = S.hasCostCap ? static_cast<float>(lv.cost / lv.maxCost) : -1.f;

    // Registry kinds (include commands + lab modules when present).
    for (const char* k : {"agent", "workflow", "tool", "relic", "feed", "command",
                           "harness", "skill", "prompt", "artifact"}) {
        const auto it = dash.kindCountsCache.find(k);
        if (it != dash.kindCountsCache.end() && it->second > 0)
            S.kinds.emplace_back(k, it->second);
    }
    S.allManifests = dash.allManifestsTotal;
    for (const auto& me : dash.manifests)
        if (me.source == "lab") ++S.labCount;

    // Last compaction one-liner (live session preferred).
    {
        const auto it = dash.lastCompaction.find(liveId);
        if (!liveId.empty() && it != dash.lastCompaction.end() && !it->second.empty())
            S.comp = &it->second;
        else
            for (const auto& kv : dash.lastCompaction)
                if (!kv.second.empty()) {
                    S.comp = &kv.second;
                    break;
                }
    }

    S.wf = model_->workflowRun.snapshot();
    S.recents = homeui::recentIdx(dash, liveId, 6);
    for (int idx : S.recents)
        S.maxTurns = std::max<int>(S.maxTurns, static_cast<int>(dash.sessions[static_cast<size_t>(idx)].turnCount));

    // ── Responsive layout ────────────────────────────────────────────────
    const bool wfExists = !S.wf.path.empty() || S.wf.status != model::RunStatus::Idle;
    const bool wantContinue = wfExists || !dash.sessions.empty();
    const homeui::HomeLayout L = homeui::layoutHome(frame, wantContinue);

    // Full-bleed field through translucent wells: re-prime the field inside
    // the Home content frame (the shared stage fill above is opaque), then
    // enable compositing so every panel fill veils rather than blocks.
    gfx::drawFieldBg(surface, frame, gfx::themeVariantIndex(), gfx::nowSeconds());
    auto compGuard = surface.scoped_compositing(gfx::fieldEnabled(),
                                                gfx::fieldOverlayAlpha8());

    // Bounded entry rise/stagger (respects routeAnimMs; 0 = off).
    auto entryOffset = [&](int idx) -> int {
        if (dash.hubEntryStartMs <= 0) return 0;
        const int animMs = ui::uiPrefShadow().routeAnimMs;
        if (animMs <= 0) return 0;
        const int duration = std::max(120, animMs);
        const int start = idx * 65;
        const int64_t elapsed = now - dash.hubEntryStartMs - start;
        if (elapsed >= duration) return 0;
        if (elapsed <= 0) return 4;
        const float t = static_cast<float>(elapsed) / static_cast<float>(duration);
        return static_cast<int>(std::lround((1.f - homeui::easeOut(t)) * 4.f));
    };
    auto panel = [&](inkcell::Rect r, int idx, auto&& fn) {
        if (r.w < 1 || r.h < 1) return;
        const int off = entryOffset(idx);
        if (off >= r.h) return;
        inkcell::Rect rr{r.x, r.y + off, r.w, r.h - off};
        inkcell::Surface::ClipGuard clip(surface, rr);
        fn(rr);
    };

    panel(L.identity, 0, [&](inkcell::Rect r) { homeui::drawIdentityPanel(surface, r, S); });
    panel(L.stage, 1, [&](inkcell::Rect r) { homeui::drawStagePanel(surface, r, S); });
    panel(L.quick, 2, [&](inkcell::Rect r) { homeui::drawQuickPanel(surface, r, S); });
    panel(L.meters, 3, [&](inkcell::Rect r) { homeui::drawMetersPanel(surface, r, S); });
    if (L.showRecents)
        panel(L.recents, 4, [&](inkcell::Rect r) { homeui::drawRecentsPanel(surface, r, S); });
    if (L.cont.h > 0)
        panel(L.cont, 5, [&](inkcell::Rect r) {
            homeui::drawContinuePanel(surface, r, S, L.showContinue);
        });
    if (L.showPulse)
        panel(L.pulse, 6, [&](inkcell::Rect r) { homeui::drawPulsePanel(surface, r, S); });

    if (!model_->launchError.empty() && frame.h >= 2) {
        const int ey = frame.bottom() - 1;
        surface.fill({frame.x, ey, frame.w, 1}, " ", theme::panel_bg());
        surface.text({frame.x + 2, ey},
                     inkcell::text::truncate("⚠  " + model_->launchError, frame.w - 4),
                     theme::red());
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
