#pragma once
// Home layout solver. Pure geometry: no model, no Surface, no clock.
//
// Input is the content rect, the chosen style and what there is to show.
// Width decides the columns, height decides what earns a row. Blocks are
// dropped whole when they do not fit, never squeezed below the size at which
// they can be read. Covered by layout_test across the size matrix.

#include <algorithm>

#include "inkcell/geometry.hpp"

namespace leviathan::ui::homeui {

// Bridge: everything at once. Tape: sessions on a time axis. Quiet: a clock,
// a prompt, five rows.
enum class HomeStyle { Bridge = 0, Tape = 1, Quiet = 2 };
inline constexpr int kHomeStyleN = 3;
inline const char* homeStyleName(HomeStyle s) {
    return s == HomeStyle::Tape ? "Tape" : s == HomeStyle::Quiet ? "Quiet" : "Bridge";
}

// What fills a window that has rows to spare, in the order they are handed out.
enum class Panel { Repo = 0, Machine, Days, Agents };
inline constexpr int kPanelN = 4;
inline constexpr int kPanelH = 10, kPanelTall = 14;

// The name in big letters: as large as fits, never more than one size, or not at all.
enum class Logo { Big = 0, Small, Off };

struct HomeNeeds {
    bool live = false;   // a turn or workflow is running: the NOW strip earns rows
    int sessions = 0;    // rows the list could use
    int markW = 0;       // wordmark width at scale 1
    int clockW = 0;      // clock width at scale 1
    int panels = 0;      // how many panels have something to show
    Logo logo = Logo::Big;
};

struct HomeLayout {
    inkcell::Rect mark{}, clock{}, now{}, prompt{}, actions{};
    inkcell::Rect recents{}, axis{}, preview{}, week{}, side{}, foot{};
    int markScale = 1, clockScale = 1;
    bool previewBeside = false;  // preview has its own column
    inkcell::Rect panel[kPanelN]{};
};

namespace detail {
inline int pixRows(int scale) { return (7 * scale + 1) / 2; }
inline int clampi(int v, int lo, int hi) { return std::max(lo, std::min(hi, v)); }
}  // namespace detail

// Hands the bottom of `body` to panels, leaving at least `keep` rows above, and
// returns how many rows went. Side by side while each has 40 columns.
inline int placePanels(HomeLayout& L, inkcell::Rect body, int keep, int n) {
    if (n < 1 || body.w < 40) return 0;
    const int gap = 5, cols = std::min(n, std::max(1, (body.w + gap) / (40 + gap)));
    const int rows = std::min((n + cols - 1) / cols, (body.h - keep) / (kPanelH + 1));
    if (rows < 1) return 0;
    const int ph = std::min(kPanelTall, (body.h - keep) / rows - 1);
    const int top = body.bottom() - rows * (ph + 1) + 1;
    for (int i = 0; i < std::min(n, rows * cols); ++i) {
        const int inRow = i / cols == rows - 1 || n - i / cols * cols < cols ? std::min(cols, n - i / cols * cols) : cols;
        const int w = std::min(80, (body.w - gap * (inRow - 1)) / inRow);  // one alone need not span the window
        L.panel[i] = {body.x + i % cols * (w + gap), top + i / cols * (ph + 1), w, ph};
    }
    return rows * (ph + 1);
}

// The big wordmark earns its rows; the app bar drops its own copy when it shows.
inline bool bridgeShowsMark(int w, int h, int markW) { return h >= 30 && w >= markW + 4; }

inline HomeLayout solveBridge(inkcell::Rect c, const HomeNeeds& n) {
    HomeLayout L;
    const int w = c.w, h = c.h;
    int y = c.y, bot = c.bottom();

    int promptW = w;
    if (n.logo == Logo::Off && h >= 24 && w >= n.clockW + 50) {
        // No name: the clock stands beside the prompt.
        const int rows = detail::pixRows(1);
        L.clock = {c.right() - n.clockW, y + (n.live ? 3 : 0), n.clockW, rows};
        promptW = w - n.clockW - 4;
    } else if (n.logo != Logo::Off && bridgeShowsMark(w, h, n.markW)) {
        L.markScale = (n.logo == Logo::Big && w >= n.markW * 2 + n.clockW * 2 + 12 && h >= 42) ? 2 : 1;
        const int rows = detail::pixRows(L.markScale);
        L.mark = {c.x, y, n.markW * L.markScale, rows};
        if (w >= (n.markW + n.clockW) * L.markScale + 6) {
            L.clockScale = L.markScale;
            L.clock = {c.right() - n.clockW * L.clockScale, y, n.clockW * L.clockScale, rows};
        }
        y += rows + (h >= 36 ? 2 : 1);
    }
    if (n.live) {
        const int nh = h >= 18 ? 2 : 1;
        L.now = {c.x, y, w, std::min(nh, bot - y)};
        y += nh + (h >= 14 ? 1 : 0);
    }
    if (bot - y >= 4) {
        const int ph = h >= 20 ? 3 : 1;
        L.prompt = {c.x, y, promptW, ph};
        y += ph + (ph == 3 ? 1 : 0);
        L.actions = {c.x, y, w, 1};
        y += 1 + (h >= 14 ? 1 : 0) + (h >= 40 ? 1 : 0);
    }

    const bool three = w >= 176 && bot - y >= 16;
    if (!three && h >= 13 && bot - y >= 6) {
        L.foot = {c.x, bot - 1, w, 1};
        bot -= h >= 22 ? 2 : 1;
    }
    // The list and the answer come first; panels take what is left under them.
    {
        const int list = detail::clampi(n.sessions + 1, 10, 25);
        const int keep = three ? std::max(list, 20) : w >= 96 ? std::max(list, 18) : list + 18;
        bot -= placePanels(L, {c.x, y, w, std::max(0, bot - y)}, keep, n.panels);
    }
    const int bh = std::max(0, bot - y);
    if (bh <= 0) return L;

    if (three) {
        const int gap = 5, sw = detail::clampi(w * 20 / 100, 34, 44);
        const int lw = (w - sw - gap * 2) * 52 / 100, pw = w - sw - gap * 2 - lw;
        L.recents = {c.x, y, lw, bh};
        L.preview = {c.x + lw + gap, y, pw, bh};
        if (n.sessions) L.week = {c.right() - sw, y, sw, 7};
        const int under = n.sessions ? 9 : 0;  // no turns yet, no week to draw
        L.side = {c.right() - sw, y + under, sw, bh - under};
        L.previewBeside = true;
        return L;
    }
    if (w >= 96 && bh >= 6) {
        const int gap = 4, lw = detail::clampi(w * 55 / 100, 50, 96), rw = w - lw - gap;
        L.recents = {c.x, y, lw, bh};
        const int wk = bh >= 15 ? 7 : 0;
        L.preview = {c.x + lw + gap, y, rw, bh - (wk ? wk + 1 : 0)};
        if (wk) L.week = {c.x + lw + gap, bot - wk, rw, wk};
        L.previewBeside = true;
        return L;
    }
    // One column: the list first, then preview, then the week, as height allows.
    int listH = bh, pv = 0, wk = 0;
    if (bh >= 16) pv = detail::clampi(bh * 38 / 100, 6, 16);
    if (bh >= 30 && w >= 40) wk = 7;
    if (pv) pv = std::max(6, std::min(pv, bh - 1 - (wk ? wk + 1 : 0) - (n.sessions + 1)));
    listH = bh - (pv ? pv + 1 : 0) - (wk ? wk + 1 : 0);
    // A short list hands its spare rows to the preview instead of staying blank.
    if (pv && n.sessions + 1 < listH) {
        pv += listH - (n.sessions + 1);
        listH = n.sessions + 1;
    }
    L.recents = {c.x, y, w, listH};
    if (pv) L.preview = {c.x, y + listH + 1, w, pv};
    if (wk) L.week = {c.x, bot - wk, w, wk};
    return L;
}

inline HomeLayout solveTape(inkcell::Rect c, const HomeNeeds& n) {
    HomeLayout L;
    int y = c.y, bot = c.bottom();
    const int w = c.w, h = c.h;
    if (n.live) {
        const int nh = h >= 18 ? 2 : 1;
        L.now = {c.x, y, w, nh};
        y += nh + (h >= 14 ? 1 : 0);
    }
    if (bot - y >= 4) {
        const int ph = h >= 24 ? 3 : 1;
        L.prompt = {c.x, y, w, ph};
        y += ph + (ph == 3 ? 1 : 0);
        L.actions = {c.x, y, w, 1};
        y += 1 + (h >= 14 ? 1 : 0) + (h >= 40 ? 1 : 0);
    }
    if (h >= 13 && bot - y >= 6) {
        L.foot = {c.x, bot - 1, w, 1};
        bot -= h >= 22 ? 2 : 1;
    }
    if (bot - y >= 3) {
        L.axis = {c.x, y, w, 1};
        y += 1;
    }
    bot -= placePanels(L, {c.x, y, w, std::max(0, bot - y)}, detail::clampi(n.sessions, 8, 24) + 14, n.panels);
    const int bh = std::max(0, bot - y);
    int pv = bh >= 15 ? detail::clampi(bh - n.sessions - 1, 6, std::max(6, bh / 2)) : 0;
    L.recents = {c.x, y, w, bh - (pv ? pv + 1 : 0)};
    if (pv) L.preview = {c.x, bot - pv, w, pv};
    return L;
}

inline HomeLayout solveQuiet(inkcell::Rect c, const HomeNeeds& n) {
    HomeLayout L;
    const int w = std::min(c.w, 76), x = c.x + (c.w - w) / 2, h = c.h;
    L.clockScale = h >= 34 && c.w >= n.clockW * 3 + 4 ? 3 : h >= 24 ? 2 : 1;
    const int clockH = h >= 17 && c.w >= n.clockW * L.clockScale ? detail::pixRows(L.clockScale) : 0;
    const int nowH = n.live ? 2 : 0;
    const int ph = h >= 20 ? 3 : 1;
    const int fixed = (clockH ? clockH + 3 : 0) + (nowH ? nowH + 1 : 0) + ph + 2 + (ph == 3 ? 1 : 0);
    const int rows = detail::clampi(h - fixed, 0, std::min(7, n.sessions + 1));
    int y = c.y + std::max(0, (h - fixed - rows) * 2 / 5);
    if (clockH) {
        const int cw = n.clockW * L.clockScale;
        L.clock = {c.x + (c.w - cw) / 2, y, cw, clockH};
        y += clockH + 3;  // the date line sits in this gap
    }
    if (nowH) {
        L.now = {x, y, w, nowH};
        y += nowH + 1;
    }
    L.prompt = {x, y, w, std::min(ph, std::max(0, c.bottom() - y))};
    y += ph + (ph == 3 ? 1 : 0);
    if (y < c.bottom()) L.actions = {x, y, w, 1};
    y += 2;
    if (rows > 0) L.recents = {x, y, w, rows};
    return L;
}

// The screen nobody is at: one clock as large as fits, a date, one status row.
struct IdleLayout {
    inkcell::Rect clock{}, date{}, status{};
    int scale = 1;
};
inline IdleLayout solveIdle(int w, int h, int clockW) {
    IdleLayout L;
    for (L.scale = 6; L.scale > 1; --L.scale)
        if (clockW * L.scale <= w * 7 / 10 && detail::pixRows(L.scale) + 4 <= h * 7 / 10) break;
    const int cw = clockW * L.scale, ch = detail::pixRows(L.scale);
    if (cw > w || ch + 2 > h) {
        L.date = {0, h / 2, w, 1};
        if (h / 2 + 1 < h) L.status = {0, h / 2 + 1, w, 1};
        return L;
    }
    const int y = std::max(0, (h - ch - 4) / 2);
    L.clock = {(w - cw) / 2, y, cw, ch};
    L.date = {0, y + ch + 1, w, 1};
    if (y + ch + 3 < h) L.status = {0, y + ch + 3, w, 1};
    return L;
}

inline HomeLayout solveHome(inkcell::Rect c, HomeStyle style, const HomeNeeds& n) {
    switch (style) {
        case HomeStyle::Tape: return solveTape(c, n);
        case HomeStyle::Quiet: return solveQuiet(c, n);
        case HomeStyle::Bridge: break;
    }
    return solveBridge(c, n);
}

}  // namespace leviathan::ui::homeui
