#pragma once
// Filter / tag chips — leviathan-local frontend widgets.

#include <algorithm>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "inkcell/text.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::components {

struct Chip {
    std::string id;
    std::string label;
    int count = -1;  // -1 = hide count
    bool active = false;
};

// Horizontal chip strip. Returns rows consumed.
inline int drawChipStrip(inkcell::Surface& s, inkcell::Rect frame, const std::vector<Chip>& chips,
                         int* outEndY = nullptr) {
    int x = frame.x;
    int y = frame.y;
    int rows = 1;
    for (const auto& c : chips) {
        const std::string countPart =
            c.count >= 0 ? " " + std::to_string(c.count) : std::string();
        const int lw = inkcell::text::display_width(c.label);
        const int cw = inkcell::text::display_width(countPart);
        const int w = 1 + lw + cw + 1;  // padded cell, no bracket glyphs
        if (x + w > frame.right() && x > frame.x) {
            ++y;
            ++rows;
            x = frame.x;
            if (y >= frame.bottom()) break;
        }
        if (y >= frame.bottom()) break;
        auto stLabel = theme::dim();
        auto stCount = theme::muted();
        if (c.active) {
            s.fill({x, y, w, 1}, " ", theme::panel_3());
            stLabel = theme::bright();
            stLabel.bold = true;
            stCount = theme::cyan();
            stCount.bold = true;
        }
        s.text({x + 1, y}, inkcell::text::truncate(c.label, lw), stLabel);
        if (cw > 0)
            s.text({x + 1 + lw, y}, inkcell::text::truncate(countPart, cw), stCount);
        x += w + 2;
    }
    if (outEndY) *outEndY = y + 1;
    return rows;
}

inline void drawTagChips(inkcell::Surface& s, int x, int y, int maxW,
                         const std::vector<std::string>& tags, size_t maxN = 8) {
    int cx = x;
    size_t n = 0;
    for (const auto& t : tags) {
        if (n >= maxN) {
            s.text({cx, y}, "…", theme::dim());
            break;
        }
        std::string cell = "#" + t;
        int w = inkcell::text::display_width(cell);
        if (cx + w > x + maxW) break;
        auto ts = theme::violet_soft();
        ts.italic = true;
        s.text({cx, y}, cell, ts);
        cx += w + 1;
        ++n;
    }
}

// Soft elevated card background for selected rows (2-line cards on wide).
inline void drawCardRow(inkcell::Surface& s, inkcell::Rect r, bool selected, bool active,
                        float selT = 1.f) {
    auto bg = theme::panel_bg();
    if (selected) {
        // Animate the highlight in (120ms): lerp panel_bg -> panel_3.
        float t = std::max(0.f, std::min(1.f, selT));
        auto mixc = [](inkcell::Color a, inkcell::Color b, float t) {
            auto m = [&](int x, int y) { return static_cast<int>(std::lround(x + (y - x) * t)); };
            return inkcell::Color::rgb((uint8_t)m(a.r, b.r), (uint8_t)m(a.g, b.g), (uint8_t)m(a.b, b.b));
        };
        bg = theme::panel_3().with_bg(mixc(theme::panel_bg().bg, theme::panel_3().bg, t));
    }
    s.fill(r, " ", bg);
    if (selected) {
        for (int i = 0; i < r.h; ++i)
            s.text({r.x, r.y + i}, "▌", theme::footer_accent_focus());
    } else if (active) {
        s.text({r.x, r.y}, "●", theme::green());
    }
}

}  // namespace leviathan::ui::components
