#pragma once
// One quiet row of keys: `↵ resume   n new   / search`. Items are listed most
// useful first and dropped whole when the row runs out, never cut with an
// ellipsis. `?` always stays, because it is where the dropped ones live.

#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "src/ui/theme/ink.hpp"

namespace leviathan::ui::components {

using KeyHint = std::pair<std::string, std::string>;

inline void drawKeyHints(inkcell::Surface& s, inkcell::Rect r, const std::vector<KeyHint>& items) {
    if (r.w < 8 || r.h < 1) return;
    const int helpW = 6;  // "? keys"
    int x = r.x;
    for (const auto& [k, label] : items) {
        const int w = inkcell::text::display_width(k) + 1 + inkcell::text::display_width(label);
        if (x + w > r.right() - helpW - 3) break;
        x = theme::ink(s, {x, r.y}, k, theme::cyan_soft());
        x = theme::ink(s, {x + 1, r.y}, label, theme::dim()) + 3;
    }
    const int hx = theme::inkRight(s, r.right(), r.y, "keys", theme::dim(), x);
    if (hx < r.right()) theme::ink(s, {hx - 2, r.y}, "?", theme::cyan_soft());
}

}  // namespace leviathan::ui::components
