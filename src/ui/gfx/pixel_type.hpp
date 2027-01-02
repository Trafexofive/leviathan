#pragma once
// Pixel type: a small 5x7 face drawn in half blocks, lit by the active field.
//
// The field runs inside the letterforms at full brightness while the page
// around it stays quiet, so the animated backdrop reads as light coming
// through the word instead of noise behind the content. Used for the Home
// wordmark and the clock.

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>

#include "inkcell/surface.hpp"
#include "src/ui/gfx/field_raster.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::gfx {

// Rows top to bottom, bit 4 = leftmost column.
inline const std::array<uint8_t, 7>& pixelGlyph(char c) {
    static const std::array<uint8_t, 7> L{16, 16, 16, 16, 16, 16, 31}, E{31, 16, 16, 30, 16, 16, 31},
        V{17, 17, 17, 17, 17, 10, 4}, I{31, 4, 4, 4, 4, 4, 31}, A{14, 17, 17, 31, 17, 17, 17},
        T{31, 4, 4, 4, 4, 4, 4}, H{17, 17, 17, 31, 17, 17, 17}, N{17, 25, 25, 21, 19, 19, 17},
        colon{0, 4, 4, 0, 4, 4, 0}, none{0, 0, 0, 0, 0, 0, 0};
    static const std::array<std::array<uint8_t, 7>, 10> D{{{14, 17, 19, 21, 25, 17, 14},
                                                           {4, 12, 4, 4, 4, 4, 14},
                                                           {14, 17, 1, 6, 8, 16, 31},
                                                           {14, 17, 1, 6, 1, 17, 14},
                                                           {2, 6, 10, 18, 31, 2, 2},
                                                           {31, 16, 30, 1, 1, 17, 14},
                                                           {6, 8, 16, 30, 17, 17, 14},
                                                           {31, 1, 2, 4, 8, 8, 8},
                                                           {14, 17, 17, 14, 17, 17, 14},
                                                           {14, 17, 17, 15, 1, 2, 12}}};
    if (c >= '0' && c <= '9') return D[static_cast<size_t>(c - '0')];
    switch (c) {
        case 'L': return L;
        case 'E': return E;
        case 'V': return V;
        case 'I': return I;
        case 'A': return A;
        case 'T': return T;
        case 'H': return H;
        case 'N': return N;
        case ':': return colon;
        default: return none;
    }
}

// I and the colon are narrow letters; a fixed 5-wide cell leaves holes.
inline void pixelSpan(char c, int& first, int& width) {
    first = 0;
    width = 5;
    if (c == 'I' || c == '1') { first = 1; width = 3; }
    if (c == ':') { first = 2; width = 1; }
}

inline int pixelTextWidth(const std::string& s, int scale = 1) {
    int w = 0;
    for (char c : s) {
        int f, n;
        pixelSpan(c, f, n);
        w += (n + 1) * scale;
    }
    return std::max(0, w - scale);
}
inline int pixelTextRows(int scale = 1) { return (7 * scale + 1) / 2; }

// Light for one pixel: the active field's own intensity at that spot, mapped
// onto a bright version of its ramp. `live` leans the whole word green.
inline inkcell::Color letterLight(float u, float v, float t, bool live) {
    const float i = fieldEnabled() ? activeField().fn(u, v, t) : 0.55f;
    const auto lo = theme::color(inkcell::Color::rgb(92, 104, 118), inkcell::Color::rgb(44, 88, 120));
    const auto mid = live ? theme::green().fg : theme::cyan().fg;
    const auto hi = theme::color(inkcell::Color::rgb(214, 202, 240), inkcell::Color::rgb(222, 205, 255));
    return i < 0.5f ? theme::mix(lo, mid, i * 2.f) : theme::mix(mid, hi, (i - 0.5f) * 2.f);
}

inline void drawPixelText(inkcell::Surface& s, int x, int y, const std::string& str, int scale,
                          float seconds, bool live = false, float strength = 1.f) {
    const int w = pixelTextWidth(str, scale), rows = pixelTextRows(scale);
    const float speed = static_cast<float>(fieldSpeedPermille()) / 1000.f;
    // Quantised like the backdrop, so an idle screen repaints at its cadence.
    const float step = static_cast<float>(std::max(50, fieldBucketMs())) / 1000.f;
    const float t = fieldStatic() ? 1.f : std::floor(seconds * speed / step) * step * 0.7f;
    auto on = [&](const std::array<uint8_t, 7>& g, int col, int py) {
        const int gy = py / scale;
        return gy < 7 && (g[static_cast<size_t>(gy)] >> (4 - col)) & 1;
    };
    int cx = x;
    for (char c : str) {
        int first, cols;
        pixelSpan(c, first, cols);
        const auto& g = pixelGlyph(c);
        for (int px = 0; px < cols * scale; ++px)
            for (int row = 0; row < rows; ++row) {
                const int col = first + px / scale;
                const bool top = on(g, col, row * 2), bot = on(g, col, row * 2 + 1);
                if (!top && !bot) continue;
                const inkcell::Point p{cx + px, y + row};
                const auto under = s.cell(p).style.bg;
                const float u = static_cast<float>(cx + px - x) / static_cast<float>(std::max(1, w));
                auto light = [&](int half) {
                    const float v = (static_cast<float>(row * 2 + half) + .5f) / static_cast<float>(rows * 2);
                    return theme::mix(under, letterLight(u, v * .7f + .1f, t, live), strength);
                };
                inkcell::Style st = inkcell::Style::normal();
                if (top && bot) {
                    st.fg = light(0);
                    st.bg = light(1);
                    s.put(p, "▀", st);
                } else {
                    st.fg = light(top ? 0 : 1);
                    st.bg = under;
                    s.put(p, top ? "▀" : "▄", st);
                }
            }
        cx += (cols + 1) * scale;
    }
}

}  // namespace leviathan::ui::gfx
