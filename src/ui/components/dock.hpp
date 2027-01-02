#pragma once
// Hub dock: one row of sections. The lit chip slides to the new section over
// the same clock as the page (DashboardState::navAnimT). Narrow terminals
// drop labels before they drop sections: labels, then only the current label.

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "src/ui/theme/ink.hpp"

namespace leviathan::ui::components {

struct DockItem {
    const char* key;
    const char* label;
};

struct DockLayout {
    struct Seg { int x = 0, w = 0; bool label = true; };
    std::vector<Seg> segs;
    int x = 0, w = 0;
};

inline DockLayout solveDock(inkcell::Rect r, const std::vector<DockItem>& items, int current) {
    DockLayout L;
    const int n = static_cast<int>(items.size());
    auto build = [&](int gap, int mode) {  // 0 all labels · 1 current label only
        L.segs.clear();
        int x = 0;
        for (int i = 0; i < n; ++i) {
            const bool lab = mode == 0 || i == current;
            const int w = 2 + inkcell::text::display_width(items[static_cast<size_t>(i)].key) +
                          (lab ? 1 + inkcell::text::display_width(items[static_cast<size_t>(i)].label) : 0);
            L.segs.push_back({x, w, lab});
            x += w + gap;
        }
        L.w = x - gap;
        return L.w <= r.w;
    };
    if (!build(2, 0) && !build(0, 0) && !build(1, 1)) build(0, 1);
    L.x = r.x + std::max(0, (r.w - L.w) / 2);
    for (auto& s : L.segs) s.x += L.x;
    return L;
}

inline void drawDock(inkcell::Surface& s, inkcell::Rect r, const std::vector<DockItem>& items,
                     const std::string& taken, int current, int previous, float t, bool focused) {
    if (r.w < 12 || r.h < 1 || items.empty()) return;
    const DockLayout L = solveDock(r, items, current);
    const float u = 1.f - t, e = 1.f - u * u * u;
    const auto& to = L.segs[static_cast<size_t>(current)];
    const auto& from = L.segs[static_cast<size_t>(
        std::max(0, std::min(previous, static_cast<int>(L.segs.size()) - 1)))];
    const int mx = static_cast<int>(std::lround(static_cast<float>(from.x) + static_cast<float>(to.x - from.x) * e));
    const int mw = static_cast<int>(std::lround(static_cast<float>(from.w) + static_cast<float>(to.w - from.w) * e));
    theme::lift(s, {mx, r.y, mw, 1}, 1.f, focused ? .34f : .17f);
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& seg = L.segs[i];
        if (seg.x + seg.w > r.right()) break;
        const bool on = static_cast<int>(i) == current;
        const bool live = taken.find(items[i].key[0]) == std::string::npos;  // else the page has the letter
        const int x = theme::ink(s, {seg.x + 1, r.y}, live ? items[i].key : "·",
                                 on ? theme::cyan() : live ? theme::cyan_soft() : theme::dim());
        if (seg.label) theme::ink(s, {x + 1, r.y}, items[i].label, on ? theme::bright() : theme::dim());
    }
}

}  // namespace leviathan::ui::components
