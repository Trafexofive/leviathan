#pragma once
// Ink: text that sits ON whatever is already painted.
//
// theme::text() and friends carry an opaque panel background. Over a
// translucent panel that background is blended a second time, so every label
// punched its own dark rectangle into the backdrop. ink() keeps the cell's
// background and only lays down the glyph. Use it for all text over a veil or
// a selection bar; use surface.text() only when the background IS the message
// (a filled chip, a cursor).

#include <algorithm>
#include <string>

#include "inkcell/surface.hpp"
#include "inkcell/text.hpp"
#include "src/ui/gfx/field_raster.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::theme {

inline inkcell::Color mix(inkcell::Color a, inkcell::Color b, float t) {
    t = std::max(0.f, std::min(1.f, t));
    auto ch = [t](uint8_t x, uint8_t y) {
        return static_cast<uint8_t>(static_cast<float>(x) +
                                    (static_cast<float>(y) - static_cast<float>(x)) * t + 0.5f);
    };
    return inkcell::Color::rgb(ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b));
}

// Returns the column after the last glyph, so runs can be chained.
inline int ink(inkcell::Surface& s, inkcell::Point p, const std::string& str, inkcell::Style st) {
    int x = p.x;
    for (size_t i = 0; i < str.size();) {
        const unsigned char ch = static_cast<unsigned char>(str[i]);
        size_t len = ch < 0x80 ? 1 : (ch & 0xE0) == 0xC0 ? 2 : (ch & 0xF0) == 0xE0 ? 3
                                 : (ch & 0xF8) == 0xF0 ? 4 : 1;
        if (i + len > str.size()) len = 1;
        const std::string g = str.substr(i, len);
        st.bg = s.cell({x, p.y}).style.bg;
        s.put({x, p.y}, g, st);
        x += std::max(0, inkcell::text::display_width(g));
        i += len;
    }
    return x;
}

// Truncating variants. `maxW` counts columns.
inline int inkFit(inkcell::Surface& s, int x, int y, int maxW, const std::string& str,
                  inkcell::Style st) {
    if (maxW <= 0) return x;
    return ink(s, {x, y}, inkcell::text::truncate(str, maxW), st);
}
// Right-aligned so the last glyph lands on column rightX - 1. Draws nothing
// when it would cross minX: half a number is worse than none.
inline int inkRight(inkcell::Surface& s, int rightX, int y, const std::string& str,
                    inkcell::Style st, int minX = 0) {
    const int w = inkcell::text::display_width(str);
    if (w <= 0 || rightX - w < minX) return rightX;
    ink(s, {rightX - w, y}, str, st);
    return rightX - w;
}

// One translucent sheet over the field. Alpha follows Settings · LOOK
// (overlay opacity); with the field off it is a plain fill.
inline void veil(inkcell::Surface& s, inkcell::Rect r, inkcell::Style fill) {
    if (r.w < 1 || r.h < 1) return;
    auto g = s.scoped_compositing(gfx::fieldEnabled(), gfx::fieldOverlayAlpha8());
    s.fill(r, " ", fill);
}

// Selection bar: lift what is there instead of replacing it. t eases in.
inline void lift(inkcell::Surface& s, inkcell::Rect r, float t = 1.f, float amount = 0.13f) {
    const inkcell::Color hi = color(inkcell::Color::rgb(190, 205, 220), inkcell::Color::rgb(90, 220, 255));
    for (int y = r.y; y < r.bottom(); ++y)
        for (int x = r.x; x < r.right(); ++x) {
            auto c = s.cell({x, y});
            auto st = c.style;
            st.bg = mix(st.bg, hi, amount * t);
            s.restyle({x, y}, st);
        }
}

// Push the page back behind an overlay: everything stays readable enough to
// place, nothing competes. t 0..1.
inline void recede(inkcell::Surface& s, inkcell::Rect r, float t = .72f) {
    const inkcell::Color base = base_bg().bg;
    for (int y = r.y; y < r.bottom(); ++y)
        for (int x = r.x; x < r.right(); ++x) {
            auto st = s.cell({x, y}).style;
            st.bg = mix(st.bg, base, t * .8f);
            st.fg = mix(st.fg, base, t);
            st.bold = false;
            s.restyle({x, y}, st);
        }
}

}  // namespace leviathan::ui::theme
