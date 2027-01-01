#pragma once
// Hub page frame: one pure solver for the chrome every hub page shares.
//
//   bar      1 row    page name + context, agent + model + state
//   content  the page
//   hints    1 row    the keys that matter here, dropped on short screens
//   dock     1 row    sections, sliding marker
//
// Nothing overlaps, nothing leaves the terminal, content gets every row the
// chrome does not use. Covered by layout_test across the size matrix.

#include <algorithm>

#include "inkcell/geometry.hpp"

namespace leviathan::ui::layout {

struct HubFrame {
    inkcell::Rect bar{}, content{}, hints{}, dock{};
};

inline HubFrame solveHub(int w, int h, bool wantBar, bool wantHints, bool wantDock) {
    HubFrame f;
    w = std::max(1, w);
    h = std::max(1, h);
    const int padX = w >= 100 ? 4 : w >= 64 ? 2 : 1;
    const int padTop = h >= 20 ? 1 : 0;
    const int iw = std::max(1, w - padX * 2);
    int top = padTop, bot = h;  // content rows are [top, bot)
    if (wantBar && h >= 6) {
        f.bar = {padX, top, iw, 1};
        top += h >= 16 ? 2 : 1;
    }
    if (wantDock && h >= 10) {
        bot -= h >= 28 ? 2 : 1;  // breathing row under the dock on tall screens
        f.dock = {padX, bot, iw, 1};
        bot -= h >= 16 ? 1 : 0;
    }
    if (wantHints && h >= 22 && w >= 60) {
        bot -= 1;
        f.hints = {padX, bot, iw, 1};
        bot -= h >= 28 ? 1 : 0;
    }
    f.content = {padX, top, iw, std::max(1, bot - top)};
    return f;
}

}  // namespace leviathan::ui::layout
