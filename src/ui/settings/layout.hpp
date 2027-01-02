#pragma once
// Where the parts of Settings go at any size. Pure: layout_test runs it over
// the whole matrix.
//
//   wide     sections | rows | about the row, with a preview
//   medium   sections | rows, about the row underneath
//   narrow   sections as one row of tabs, then rows, then about

#include <algorithm>

#include "inkcell/geometry.hpp"

namespace leviathan::ui::settings {

struct Layout {
    inkcell::Rect nav{}, tabs{}, find{}, rows{}, about{};
    bool side = false;  // about is a column on the right, with a preview
};

inline Layout solve(inkcell::Rect r, bool wantAbout) {
    Layout L;
    if (r.w < 1 || r.h < 1) return L;
    const bool wide = r.w >= 64 && r.h >= 10;
    int x = r.x, w = r.w, y = r.y, h = r.h;
    if (wide) {
        const int nw = r.w >= 110 ? 20 : 16;
        L.find = {r.x, r.y, nw, 1};
        L.nav = {r.x, r.y + 2, nw, r.h - 2};
        x += nw + 3;
        w -= nw + 3;
    } else if (h >= 4) {
        L.tabs = {r.x, r.y, r.w, 1};
        const int gap = h >= 12 ? 2 : 1;
        y += gap;
        h -= gap;
    }
    if (wantAbout && w >= 96) {
        const int aw = std::min(56, w * 2 / 5);
        L.side = true;
        L.about = {x + w - aw, y, aw, h};
        w -= aw + 4;
    } else if (wantAbout && h >= 12) {
        const int ah = h >= 20 ? 3 : 2;
        L.about = {x, y + h - ah, w, ah};
        h -= ah + 1;
    }
    L.rows = {x, y, std::max(1, w - (L.side ? 0 : 1)), h};  // the scroll mark sits right after
    return L;
}

}  // namespace leviathan::ui::settings
