#pragma once
// Animated command palette — Ctrl-P / leader-leader (space×2).
// Faux transparency via scrim dither + elevated modal.
// Open: scale+fade from center; close: reverse; rows stagger in.

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <filesystem>
#include <fstream>
#include <vector>

#include "inkcell/surface.hpp"
#include "inkcell/input/key.hpp"
#include "inkcell/text.hpp"
#include "src/ui/chat/chat_command_catalog.hpp"
#include "src/ui/gfx/blit.hpp"
#include "src/ui/gfx/field_raster.hpp"
#include "src/ui/gfx/shaders_dedsec.hpp"
#include "src/ui/theme/leviathan_theme.hpp"
#include "src/ui/model/ui_prefs.hpp"

namespace leviathan::ui::components {

struct CmdItem {
    std::string id;     // action key
    std::string label;
    std::string hint;   // right side / subtitle
    std::string group;  // NAV · CHAT · AGENT · SYSTEM
    std::string keys;   // shortcut hint
};

inline float cpClamp01(float t) { return t < 0.f ? 0.f : (t > 1.f ? 1.f : t); }

inline float cpSmoother(float t) {
    t = cpClamp01(t);
    return t * t * t * (t * (t * 6.f - 15.f) + 10.f);
}

inline float cpEaseOutBack(float t) {
    t = cpClamp01(t);
    const float c1 = 1.70158f;
    const float c3 = c1 + 1.f;
    float u = t - 1.f;
    return 1.f + c3 * u * u * u + c1 * u * u;
}

inline float cpEaseInCubic(float t) {
    t = cpClamp01(t);
    return t * t * t;
}

struct CmdPalette {
    bool open = false;
    bool closing = false;
    int64_t animStartMs = 0;
    static constexpr int openMs = 280;
    static constexpr int closeMs = 200;
    static constexpr int leaderGapMs = 420;

    std::string query;
    int index = 0;
    std::vector<CmdItem> all;
    std::vector<CmdItem> filtered;
    // Query history (persisted, cap 50): Up at top / Down at bottom recalls.
    std::vector<std::string> history;
    int histIdx = -1;
    std::string histDraft;

    static std::string historyPath() {
        if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0])
            return std::string(xdg) + "/leviathan/palette-history";
        if (const char* home = std::getenv("HOME"); home && home[0])
            return std::string(home) + "/.config/leviathan/palette-history";
        return "/tmp/leviathan-palette-history";
    }

    void loadHistory() {
        if (!history.empty()) return;
        std::ifstream f(historyPath());
        std::string line;
        while (std::getline(f, line)) {
            if (!line.empty()) history.push_back(line);
        }
    }

    void pushHistory(const std::string& q) {
        if (q.empty()) return;
        if (!history.empty() && history.back() == q) return;
        history.push_back(q);
        while (history.size() > 50) history.erase(history.begin());
        std::string path = historyPath();
        std::error_code ec;
        std::filesystem::create_directories(
            std::filesystem::path(path).parent_path(), ec);
        std::ofstream f(path, std::ios::trunc);
        for (auto& h : history) f << h << "\n";
    }

    bool historyPrev() {
        loadHistory();
        if (history.empty()) return false;
        if (histIdx < 0) {
            histDraft = query;
            histIdx = static_cast<int>(history.size()) - 1;
        } else if (histIdx > 0) {
            --histIdx;
        } else {
            return false;
        }
        query = history[static_cast<size_t>(histIdx)];
        index = 0;
        refilter();
        return true;
    }

    bool historyNext() {
        if (histIdx < 0) return false;
        if (histIdx + 1 < static_cast<int>(history.size())) {
            ++histIdx;
            query = history[static_cast<size_t>(histIdx)];
        } else {
            histIdx = -1;
            query = histDraft;
        }
        index = 0;
        refilter();
        return true;
    }

    // Leader (space×2) detector
    int64_t lastSpaceMs = 0;

    static int64_t nowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    float animT() const {
        if (!uiPrefShadow().paletteAnimate || motion::level() == 0)
            return (open && !closing) ? 1.f : (closing ? 1.f : 0.f);
        if (animStartMs <= 0) return open && !closing ? 1.f : 0.f;
        int dur = motion::ms(closing ? closeMs : openMs);
        float t = static_cast<float>(nowMs() - animStartMs) / static_cast<float>(dur);
        return cpClamp01(t);
    }

    // 0 = fully hidden, 1 = fully shown (accounts for close reverse)
    float visibility() const {
        float t = animT();
        if (!open && !closing) return 0.f;
        if (closing) return 1.f - cpEaseInCubic(t);
        return cpSmoother(t);
    }

    bool active() const { return open || closing; }
    bool animating() const {
        if (!active()) return false;
        return animT() < 1.f;
    }

    void finishCloseIfNeeded() {
        if (closing && animT() >= 1.f) {
            closing = false;
            open = false;
            query.clear();
            index = 0;
            filtered.clear();
        }
    }

    void show(std::vector<CmdItem> items) {
        all = std::move(items);
        loadHistory();
        histIdx = -1;
        query.clear();
        index = 0;
        refilter();
        open = true;
        closing = false;
        animStartMs = nowMs();
    }

    void requestClose() {
        if (!open || closing) return;
        closing = true;
        animStartMs = nowMs();
    }

    void toggle(std::vector<CmdItem> items) {
        if (open && !closing) requestClose();
        else show(std::move(items));
    }

    // Returns true if space×2 leader fired (caller should open palette).
    bool noteSpace() {
        int64_t n = nowMs();
        if (lastSpaceMs > 0 && (n - lastSpaceMs) <= leaderGapMs) {
            lastSpaceMs = 0;
            return true;
        }
        lastSpaceMs = n;
        return false;
    }

    void clearLeader() { lastSpaceMs = 0; }

    void refilter() {
        filtered.clear();
        const auto& prefs = uiPrefShadow();
        const std::string& groupFilter = prefs.paletteGroup;
        std::vector<const CmdItem*> source;
        source.reserve(all.size());
        for (const auto& it : all)
            if (groupFilter.empty() || it.group == groupFilter) source.push_back(&it);
        if (source.empty()) return;
        const bool caseSensitive = prefs.paletteCaseSensitive;
        std::string q = query;
        if (!caseSensitive)
            for (char& c : q) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const int matchMode = uiPrefShadow().paletteMatchMode;  // 0 fuzzy 1 prefix 2 substring
        if (q.empty()) {
            for (const auto* it : source) filtered.push_back(*it);
        } else if (matchMode != 0) {
            // Prefix / substring modes: preserve registry group order and
            // label-first ranking (no fuzzy subsequence noise).
            struct Scored2 { const CmdItem* it; int group; int score; };
            std::map<std::string, int> groupRank;
            for (const auto* itp : source)
                if (!groupRank.count(itp->group))
                    groupRank[itp->group] = static_cast<int>(groupRank.size());
            std::vector<Scored2> scored;
            for (const auto* itp : source) {
                const CmdItem& it = *itp;
                auto lower = [caseSensitive](std::string v) {
                    if (caseSensitive) return v;
                    for (char& c : v)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    return v;
                };
                std::string label = lower(it.label);
                std::string hay = lower(it.label + " " + it.hint + " " + it.id + " " + it.group);
                int score = -1;
                if (matchMode == 1) {
                    if (label.rfind(q, 0) == 0) score = 0;
                    else if (hay.rfind(q, 0) == 0) score = 100;
                    else {
                        auto p = hay.find(q);
                        if (p != std::string::npos) score = 200 + static_cast<int>(p);
                    }
                } else {
                    auto p = label.find(q);
                    if (p != std::string::npos) score = static_cast<int>(p);
                    else {
                        auto hp = hay.find(q);
                        if (hp != std::string::npos) score = 100 + static_cast<int>(hp);
                    }
                }
                if (score >= 0) scored.push_back({&it, groupRank[it.group], score});
            }
            std::stable_sort(scored.begin(), scored.end(), [](const Scored2& a, const Scored2& b) {
                if (a.group != b.group) return a.group < b.group;
                return a.score < b.score;
            });
            for (auto& s : scored) filtered.push_back(*s.it);
        } else {
            // Ranked fuzzy: substring-in-label < substring-anywhere <
            // subsequence (tighter span wins). Group order preserved
            // (rank = first appearance in registry) so group headers in
            // draw stay contiguous.
            std::map<std::string, int> groupRank;
            for (const auto* itp : source)
                if (!groupRank.count(itp->group))
                    groupRank[itp->group] = static_cast<int>(groupRank.size());
            struct Scored {
                const CmdItem* it;
                int group;
                int score;
            };
            std::vector<Scored> scored;
            for (const auto* itp : source) {
                const CmdItem& it = *itp;
                std::string label = it.label;
                std::string hay = it.label + " " + it.hint + " " + it.id + " " + it.group;
                if (!caseSensitive) {
                    for (char& c : label)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    for (char& c : hay)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                }
                int score = -1;
                auto lp = label.find(q);
                if (lp != std::string::npos) {
                    score = static_cast<int>(lp);
                } else if (hay.find(q) != std::string::npos) {
                    score = 100 + static_cast<int>(hay.find(q));
                } else {
                    size_t qi = 0;
                    size_t first = std::string::npos, last = 0;
                    for (size_t i = 0; i < hay.size() && qi < q.size(); ++i) {
                        if (hay[i] == q[qi]) {
                            if (qi == 0) first = i;
                            last = i;
                            ++qi;
                        }
                    }
                    if (qi == q.size())
                        score = 1000 + static_cast<int>(last - first);
                }
                if (score >= 0)
                    scored.push_back({&it, groupRank[it.group], score});
            }
            std::stable_sort(scored.begin(), scored.end(),
                             [](const Scored& a, const Scored& b) {
                                 if (a.group != b.group) return a.group < b.group;
                                 return a.score < b.score;
                             });
            for (auto& s : scored) filtered.push_back(*s.it);
        }
        if (index >= static_cast<int>(filtered.size()))
            index = std::max(0, static_cast<int>(filtered.size()) - 1);
        if (filtered.empty()) index = 0;
    }

    
    void move(int delta) {
        if (filtered.empty()) return;
        int n = static_cast<int>(filtered.size());
        index = (index + delta) % n;
        if (index < 0) index += n;
    }

    const CmdItem* selected() const {
        if (index < 0 || index >= static_cast<int>(filtered.size())) return nullptr;
        return &filtered[static_cast<size_t>(index)];
    }

    void onQueryChar(char ch) {
        histIdx = -1;
        if (ch >= 32) {
            query.push_back(ch);
            refilter();
            index = 0;
        }
    }

    void onBackspace() {
        histIdx = -1;
        if (!query.empty()) {
            query.pop_back();
            refilter();
            index = 0;
        }
    }
};

// Build hub-scoped commands.
inline std::vector<CmdItem> hubCommands() {
    return {
        {"nav.chat", "Open chat", "live transcript", "NAV", "c"},
        {"nav.home", "Home", "ask, recent sessions", "NAV", "o"},
        {"nav.sessions", "Sessions", "resume, fork, rename, delete", "NAV", "s"},
        {"nav.manifests", "Manifests", "every module, launch agents", "NAV", "a"},
        {"nav.tools", "Tools", "tool modules", "NAV", "t"},
        {"nav.relics", "Relics", "container services", "NAV", "l"},
        {"nav.feeds", "Feeds", "context feeds", "NAV", "f"},
        {"nav.workflows", "Workflows", "canvas, run, stop", "NAV", "w"},
        {"nav.evals", "Evals", "suites and runs", "NAV", "e"},
        {"nav.git", "Git graph", "status, branches, commits", "NAV", "^G"},
        {"nav.settings", "Settings", "look, model, keys", "NAV", ","},
        {"act.launch", "Launch or run selected", "agent hot-swap, workflow run", "ACTION", "↵"},
        {"act.wf_run", "Run workflow", "the selected workflow", "ACTION", "↵"},
        {"act.wf_stop", "Stop workflow", "cancel the live run", "ACTION", "Esc"},
        {"act.wf_resume", "Resume last run", "the last workflow path", "ACTION", "r"},
        {"act.wf_canvas", "Workflow canvas", "full stage", "ACTION", "f"},
        {"nav.wf_facet", "Only workflows", "filter the manifests list", "ACTION", "4"},
        {"act.refresh", "Refresh", "sessions and manifests from disk", "ACTION", "R"},
        {"act.home_style", "Home layout", "Bridge, Tape, Quiet", "ACTION", "H"},
        {"act.idle", "Idle screen", "a clock until the next key", "ACTION", ""},
        {"act.theme", "Theme", "graphite or neon", "ACTION", "T"},
        {"act.shader", "Next field", "cycle the background", "ACTION", "S"},
        {"act.shader_off", "Field off", "plain background", "ACTION", "B"},
        {"sys.quit", "Quit", "exit leviathan", "SYSTEM", "q"},
    };
}

// Build chat-scoped commands (slash + navigation).
inline std::vector<CmdItem> chatCommands() {
    std::vector<CmdItem> out = {
        {"nav.main", "Dashboard", "back to hub", "NAV", "m"},
        {"chat.git", "Git Graph", "repo status · branches · commit graph", "NAV", "^G"},
        {"chat.thoughts", "Toggle thoughts", "show/hide model thoughts", "CHAT", "^T"},
        {"chat.truncate", "Toggle truncate", "cap long bodies", "CHAT", "^O"},
        {"chat.raw", "Toggle raw", "protocol dump view", "CHAT", "^R"},
        {"chat.scroll_down", "Fine scroll down", "transcript +1 line", "CHAT", "^J"},
        {"chat.scroll_up", "Fine scroll up", "transcript -1 line", "CHAT", "^K"},
        {"chat.clear", "Clear transcript", "wipe current view", "CHAT", "/clear"},
        {"chat.stop", "Stop agent loop", "kill switch", "CHAT", "^X"},
        {"chat.replay", "Replay first prompt", "wipe + re-run first YOU", "CHAT", "/replay"},
        {"chat.collapse", "Collapse block", "toggle selected body", "CHAT", "z"},
        {"chat.bang", "Shell from composer", "!cmd run · !!cmd insert", "PROMPT", ""},
        {"chat.at", "Path complete", "@path + Tab", "PROMPT", "@"},
        {"act.theme", "Toggle theme", "graphite ↔ neon", "ACTION", "T"},
        {"sys.quit", "Quit", "exit leviathan", "SYSTEM", "q"},
    };
    // Live slash inventory (builtins + manifests' prompts/skills) — single
    // source is completeChatCommandItems so stale aliases can't linger here.
    for (const auto& cmd : chat::completeChatCommandItems("/", false)) {
        CmdItem it;
        it.id = "slash:" + cmd.value;
        it.label = cmd.value;
        it.hint = cmd.description;
        it.group = "SLASH";
        it.keys = cmd.value;
        out.push_back(it);
    }
    return out;
}

// Palette scrim = field plasma (half-block) + light darken. Not GLSL — real samples.
inline void drawScrim(inkcell::Surface& s, inkcell::Rect page, float vis) {
    if (vis <= 0.01f) return;
    const int backdrop = uiPrefShadow().paletteBackdrop;
    if (backdrop == 0) {
        const float fieldSecs = gfx::nowSeconds();
        gfx::drawFieldBg(s, page, gfx::themeVariantIndex(), fieldSecs);
        // DedSec grit only when field is on (otherwise solid theme already drawn)
        if (gfx::fieldEnabled()) {
            const auto& grit = gfx::bakeDedSecScrim(page.w, page.h, gfx::themeVariantIndex(),
                                                   fieldSecs);
            gfx::blit(s, grit, page.x, page.y, gfx::BlitMode::Transparent, page);
        }
    } else if (backdrop == 1) {
        // Dark: clean graphite veil, no field/grit.
        s.fill(page, " ", theme::base_bg());
    } // backdrop == 2 Minimal: leave underlying frame visible; dither veil below
    if (vis < 0.9f) {
        auto veil = inkcell::Style::normal()
                        .with_bg(theme::color(inkcell::Color::rgb(0, 0, 0), inkcell::Color::rgb(0, 0, 0)))
                        .with_fg(theme::color(inkcell::Color::rgb(0, 0, 0), inkcell::Color::rgb(0, 0, 0)));
        int skip = vis > 0.55f ? 2 : 1;
        for (int y = page.y; y < page.bottom(); ++y)
            for (int x = page.x; x < page.right(); ++x)
                if (((x + y) % (skip + 1)) == 0) s.fill({x, y, 1, 1}, " ", veil);
    }
}

// Draw palette — AAA options modal (same language as Settings).
inline bool drawCmdPalette(inkcell::Surface& s, inkcell::Rect page, CmdPalette& pal) {
    pal.finishCloseIfNeeded();
    if (!pal.active()) return false;

    const auto& pp = uiPrefShadow();
    const bool animate = pp.paletteAnimate && motion::level() > 0;
    float vis = animate ? pal.visibility() : ((pal.open && !pal.closing) ? 1.f : 0.f);
    if (vis <= 0.01f) return pal.animating();

    drawScrim(s, page, vis);

    float scaleT = animate ? (pal.closing ? cpSmoother(vis) : cpEaseOutBack(std::min(1.f, vis * 1.05f))) : 1.f;
    scaleT = cpClamp01(scaleT);

    const int wPct = std::max(40, std::min(90, pp.paletteWidthPct));
    const int hPct = std::max(35, std::min(85, pp.paletteHeightPct));
    int targetW = std::min(page.w - 8, std::max(44, page.w * wPct / 100));
    int targetH = std::min(page.h - 8, std::max(12, page.h * hPct / 100));
    int boxW = std::max(28, static_cast<int>(std::lround(targetW * (0.78f + 0.22f * scaleT))));
    int boxH = std::max(10, static_cast<int>(std::lround(targetH * (0.62f + 0.38f * scaleT))));
    const bool compactDensity = pp.paletteDensity == 1;
    if (compactDensity && boxH > 8) boxH = std::max(8, boxH - 1);

    int rise = animate ? static_cast<int>(std::lround((1.f - vis) * 5.f)) : 0;
    int boxX = page.x + (page.w - boxW) / 2;
    int boxY = page.y + (page.h - boxH) / 3 + rise;
    inkcell::Rect box{boxX, boxY, boxW, boxH};

    // Depth shadow (no ─ chrome)
    if (vis > 0.25f) {
        auto sh = inkcell::Style::normal()
                      .with_bg(inkcell::Color::rgb(0, 0, 0))
                      .with_fg(inkcell::Color::rgb(0, 0, 0));
        s.fill({box.x + 2, box.y + 1, box.w, box.h}, " ", sh);
    }

    auto panel = theme::panel_2();
    panel.bg = theme::color(inkcell::Color::rgb(26, 26, 32), inkcell::Color::rgb(12, 18, 30));
    s.fill(box, " ", panel);

    // Top freckle accent (▀ not ─)
    auto ac = theme::cyan().with_bg(panel.bg);
    for (int x = box.x + 2; x < box.right() - 2; ++x) {
        float u = static_cast<float>(x - box.x) / static_cast<float>(std::max(1, box.w));
        ac.fg = theme::color(
            inkcell::Color::rgb(static_cast<uint8_t>(90 + 50 * u), static_cast<uint8_t>(150 - 10 * u),
                                static_cast<uint8_t>(170)),
            inkcell::Color::rgb(static_cast<uint8_t>(80 + 90 * u), static_cast<uint8_t>(210),
                                255));
        s.text({x, box.y}, "▀", ac);
    }

    int y = box.y + (compactDensity ? 0 : 1);
    s.text({box.x + 2, y}, "COMMANDS", theme::bright().with_bg(panel.bg));
    s.text({box.x + 12, y},
           inkcell::text::truncate(std::to_string(pal.filtered.size()) + " / " +
                                       std::to_string(pal.all.size()),
                                   12),
           theme::italic_dim().with_bg(panel.bg));
    ++y;

    // Search rail
    bool blink = (static_cast<int>(CmdPalette::nowMs() / 530) % 2) == 0;
    std::string qline = "  ⌕  " + pal.query + (blink ? "▌" : " ");
    auto qbg = theme::panel_3();
    s.fill({box.x + 1, y, box.w - 2, 1}, " ", qbg);
    s.text({box.x + 1, y}, inkcell::text::truncate(qline, box.w - 2),
           theme::cyan().with_bg(qbg.bg));
    ++y;
    if (!compactDensity) ++y;  // air

    int listTop = y;
    const bool showDetail = pp.paletteShowDetail;
    int listBot = box.bottom() - (showDetail ? 2 : 1);
    int visible = std::max(1, listBot - listTop);
    if (pp.paletteMaxRows > 0)
        visible = std::max(1, std::min(visible, pp.paletteMaxRows));

    // Count only item rows for scroll (headers still drawn)
    int start = 0;
    if (pal.index > 0) {
        // keep selection near top-third
        start = std::max(0, pal.index - visible / 3);
    }

    float rowGate = (!animate || pal.closing) ? 1.f
                                                : cpSmoother(std::min(1.f, (vis - 0.12f) / 0.88f));
    std::string lastGroup;
    int drawn = 0;

    for (int i = start; i < static_cast<int>(pal.filtered.size()) && drawn < visible; ++i) {
        const auto& it = pal.filtered[static_cast<size_t>(i)];
        if (it.group != lastGroup) {
            lastGroup = it.group;
            if (pp.paletteShowGroups) {
                if (drawn >= visible) break;
                if (rowGate > 0.2f) {
                    auto gs = theme::violet_soft().with_bg(panel.bg);
                    gs.italic = true;
                    s.text({box.x + 2, listTop + drawn},
                           inkcell::text::truncate(it.group, box.w - 4), gs);
                }
                ++drawn;
                if (drawn >= visible) break;
            }
        }

        float local = cpClamp01(rowGate * 1.15f - 0.035f * static_cast<float>(drawn));
        if (local < 0.04f) {
            ++drawn;
            continue;
        }

        bool sel = (i == pal.index);
        int rowY = listTop + drawn;
        int slide = static_cast<int>(std::lround((1.f - local) * 2.f));
        auto rowBg = sel ? theme::panel_3() : panel;
        s.fill({box.x + 1, rowY, box.w - 2, 1}, " ", rowBg);
        if (sel) s.text({box.x + 1, rowY}, "▌", theme::cyan().with_bg(rowBg.bg));

        auto lab = (sel ? theme::bright() : theme::text()).with_bg(rowBg.bg);
        if (sel) lab.bold = true;
        if (!sel && local < 0.65f) lab.dim = true;
        int lx = box.x + 3 + slide;
        // Label with query-match highlighting (subsequence positions bold cyan).
        {
            std::string shown = inkcell::text::truncate(it.label, box.w / 2);
            if (pal.query.empty() || !pp.paletteHighlight) {
                s.text({lx, rowY}, shown, lab);
            } else {
                std::string ql = pal.query;
                if (!pp.paletteCaseSensitive)
                    for (char& c : ql)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                std::string low = shown;
                if (!pp.paletteCaseSensitive)
                    for (char& c : low)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                std::vector<bool> hit(shown.size(), false);
                size_t qi = 0;
                for (size_t i = 0; i < low.size() && qi < ql.size(); ++i) {
                    if (low[i] == ql[qi]) {
                        hit[i] = true;
                        ++qi;
                    }
                }
                if (qi < ql.size()) {
                    s.text({lx, rowY}, shown, lab);
                } else {
                    auto hl = theme::cyan().with_bg(rowBg.bg);
                    hl.bold = true;
                    int cx = lx;
                    size_t i = 0;
                    while (i < shown.size()) {
                        bool on = hit[i];
                        size_t j = i;
                        while (j < shown.size() && hit[j] == on) ++j;
                        s.text({cx, rowY}, shown.substr(i, j - i), on ? hl : lab);
                        cx += static_cast<int>(inkcell::text::display_width(shown.substr(i, j - i)));
                        i = j;
                    }
                }
            }
        }

        // Right: configurable key hints / descriptions.
        std::string right;
        if (pp.paletteShowKeys && !it.keys.empty()) right = it.keys;
        else if (pp.paletteShowHints && !it.hint.empty()) right = it.hint;
        if (!pp.paletteShowKeys && !pp.paletteShowHints) right.clear();
        auto rs = (sel ? theme::italic_accent() : theme::italic_dim()).with_bg(rowBg.bg);
        int rw = inkcell::text::display_width(right);
        s.text({std::max(lx + 8, box.right() - 2 - rw), rowY},
               inkcell::text::truncate(right, box.w / 3), rs);
        ++drawn;
    }

    if (pal.filtered.empty()) {
        if (pal.query.size() > 1 && pal.query[0] == '!') {
            s.text({box.x + 3, listTop},
                   inkcell::text::truncate("⏎ run shell: " + pal.query.substr(1), box.w - 6),
                   theme::cyan().with_bg(panel.bg));
        } else {
            s.text({box.x + 3, listTop}, "no matches", theme::amber().with_bg(panel.bg));
        }
    } else if (showDetail) {
        if (const auto* sel = pal.selected()) {
            // Detail strip — one line of context for selection (no key dump)
            std::string strip = std::string("▸ ") + sel->label +
                                (sel->hint.empty() ? "" : "  —  " + sel->hint);
            if (pp.paletteShowHistory && pal.query.empty() && !pal.history.empty())
                strip += "  ·  ↑ recall: " + pal.history.back();
            s.text({box.x + 2, box.bottom() - 1},
                   inkcell::text::truncate(strip, box.w - 4),
                   theme::italic_dim().with_bg(panel.bg));
        }
    }

    return pal.animating();
}

// Key handler — returns true if consumed. On Enter success, sets *outId.
inline bool handleCmdPaletteKey(CmdPalette& pal, const inkcell::KeyEvent& event,
                                std::string* outId) {
    using inkcell::KeyCode;
    if (!pal.open || pal.closing) return false;

    if (event.code == KeyCode::Escape ||
        (event.code == KeyCode::Character && event.ctrl() &&
         (event.ch == 'p' || event.ch == 'P' || event.ch == 'g' || event.ch == 'G'))) {
        pal.requestClose();
        return true;
    }
    if (event.code == KeyCode::ArrowUp ||
        (event.code == KeyCode::Character && !event.ctrl() && (event.ch == 'k' || event.ch == 'K'))) {
        if (pal.index == 0 && pal.historyPrev()) return true;
        pal.move(-1);
        return true;
    }
    if (event.code == KeyCode::ArrowDown ||
        (event.code == KeyCode::Character && !event.ctrl() && (event.ch == 'j' || event.ch == 'J'))) {
        if ((pal.filtered.empty() || pal.index >= static_cast<int>(pal.filtered.size()) - 1) &&
            pal.historyNext())
            return true;
        pal.move(1);
        return true;
    }
    if (event.code == KeyCode::Enter) {
        // Shell escape: query "!cmd" runs exec directly (no palette match).
        if (pal.query.size() > 1 && pal.query[0] == '!') {
            pal.pushHistory(pal.query);
            if (outId) *outId = "shell:" + pal.query.substr(1);
            pal.requestClose();
            return true;
        }
        if (const auto* it = pal.selected()) {
            pal.pushHistory(pal.query);
            if (outId) *outId = it->id;
            pal.requestClose();
        }
        return true;
    }
    if (event.code == KeyCode::Backspace) {
        pal.onBackspace();
        return true;
    }
    if (event.code == KeyCode::Character && !event.ctrl() && event.ch >= 32 && event.ch != 127) {
        // Don't type spaces into query from leader residue — allow space in filter
        pal.onQueryChar(static_cast<char>(event.ch));
        return true;
    }
    return true;  // swallow while open
}

}  // namespace leviathan::ui::components
