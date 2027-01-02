#pragma once
// Glass: one sheet over the field, for a whole page.
//
// Pages paint with opaque theme tokens (panel_bg, panel_2, a green slab...).
// Composited one write at a time over a moving field, each of those writes
// blended again, so a label on a panel on a page came out as three nested dark
// boxes. Glass lets the page paint opaque on a plain sheet, then lays the
// result over the veiled field once: what was the plain sheet becomes the veil
// itself, and anything lighter or coloured becomes exactly that much lift or
// tint on top of it.
//
//   { theme::Glass g(surface, rect); drawPage(surface, rect); }
//
// Call it after the field and its veil are down. Nested text needs no care.

#include <algorithm>
#include <cstdint>
#include <vector>

#include "inkcell/surface.hpp"
#include "src/ui/gfx/field_raster.hpp"
#include "src/ui/gfx/shaders_dedsec.hpp"
#include "src/ui/theme/fx.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::theme {

// The field at full size, then the veil. Every scene opens with this.
inline void stage(inkcell::Surface& s, bool field = true) {
    const inkcell::Rect full = s.bounds();
    if (field && gfx::fieldEnabled()) {
        gfx::drawFieldBg(s, full, gfx::themeVariantIndex(), gfx::nowSeconds());
        veil(s, full, base_bg());
    } else {
        s.clear(base_bg());
    }
    fx::drawRipples(s);
}

class Glass {
   public:
    Glass(inkcell::Surface& s, inkcell::Rect r) : s_(s) {
        const auto b = s.bounds();
        const int x0 = std::max(r.x, b.x), y0 = std::max(r.y, b.y);
        r_ = {x0, y0, std::min(r.right(), b.right()) - x0, std::min(r.bottom(), b.bottom()) - y0};
        if (r_.w < 1 || r_.h < 1) return;
        under_.reserve(static_cast<size_t>(r_.w) * static_cast<size_t>(r_.h));
        for (int y = r_.y; y < r_.bottom(); ++y)
            for (int x = r_.x; x < r_.right(); ++x) under_.push_back(s.cell({x, y}).style.bg);
        s.fill(r_, " ", panel_bg());
    }
    ~Glass() { finish(); }
    Glass(const Glass&) = delete;
    Glass& operator=(const Glass&) = delete;

    void finish() {
        if (under_.empty()) return;
        const inkcell::Color sheet = panel_bg().bg;
        // Tokens that mean "the page itself" in one file or another.
        const inkcell::Color same[] = {sheet, base_bg().bg, footer_bg().bg, footer_bg_focus().bg};
        auto isPage = [&](const inkcell::Color& c) {
            for (const auto& k : same)
                if (k.r == c.r && k.g == c.g && k.b == c.b) return true;
            return false;
        };
        heal(isPage);
        const float in = fx::arrived();
        size_t i = 0;
        for (int y = r_.y; y < r_.bottom(); ++y)
            for (int x = r_.x; x < r_.right(); ++x, ++i) {
                const auto& c = s_.cell({x, y});
                auto st = c.style;
                const inkcell::Color u = under_[i];
                if (isPage(st.bg)) {
                    st.bg = u;
                } else {
                    auto over = [](uint8_t under, uint8_t over_, uint8_t plain) {
                        const int v = static_cast<int>(under) + static_cast<int>(over_) - static_cast<int>(plain);
                        return static_cast<uint8_t>(std::max(0, std::min(255, v)));
                    };
                    st.bg = inkcell::Color::rgb(over(u.r, st.bg.r, sheet.r), over(u.g, st.bg.g, sheet.g),
                                                over(u.b, st.bg.b, sheet.b));
                }
                if (in < 1.f) st.bg = mix(u, st.bg, in), st.fg = mix(u, st.fg, in);
                s_.restyle({x, y}, st);
            }
        under_.clear();
    }

   private:
    // A label written with a page-coloured style on top of a bar leaves a hole
    // in the bar the shape of the label. Where a stretch of words has the same
    // bar on both sides, the words belong to the bar.
    template <class IsPage>
    void heal(IsPage isPage) {
        for (int y = r_.y; y < r_.bottom(); ++y) {
            for (int x = r_.x + 1; x < r_.right(); ++x) {
                const inkcell::Color bar = s_.cell({x - 1, y}).style.bg;
                if (isPage(bar) || !isPage(s_.cell({x, y}).style.bg)) continue;
                int end = x, blanks = 0;
                bool words = false, gap = false;
                for (; end < r_.right() && isPage(s_.cell({end, y}).style.bg); ++end) {
                    const auto& g = s_.cell({end, y}).glyph;
                    const bool blank = g.empty() ? false : g == " ";
                    blanks = blank ? blanks + 1 : 0;
                    words = words || !blank;
                    gap = gap || blanks > 3;
                }
                if (end < r_.right() && words && !gap) {
                    const inkcell::Color other = s_.cell({end, y}).style.bg;
                    if (other.r == bar.r && other.g == bar.g && other.b == bar.b)
                        for (int k = x; k < end; ++k) {
                            auto st = s_.cell({k, y}).style;
                            st.bg = bar;
                            s_.restyle({k, y}, st);
                        }
                }
                x = end;
            }
        }
    }

    inkcell::Surface& s_;
    inkcell::Rect r_{};
    std::vector<inkcell::Color> under_;
};

}  // namespace leviathan::ui::theme
