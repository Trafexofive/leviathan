#pragma once
// Effects: what moves beyond pages and bars. Each has a switch in Settings,
// Motion, and all of them stop with Motion off.
//
//   Ripples      a ring runs through the background when you send, when a turn
//                ends, when it fails and when the agent asks
//   Fresh Text   the newest words of an answer glow and cool down
//   Decoding     titles settle out of noise when a page opens
//   Gliding Bar  the selection travels from row to row
//   Smooth Scroll
//   Fading Pages a page comes up out of the background when it opens

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/ui/theme/motion.hpp"

namespace leviathan::ui::fx {

enum Effect { Ripples = 0, FreshText, Decoding, GlidingBar, SmoothScroll, FadingPages, EffectCount };
inline bool (&switches())[EffectCount] {
    static bool on[EffectCount] = {true, true, true, true, true, true};
    return on;
}
inline bool on(Effect e) { return motion::level() > 0 && switches()[e]; }

// ── Ripples ───────────────────────────────────────────────────────────────

struct Ripple {
    float x = .5f, y = .5f;  // where it starts, as a part of the window
    inkcell::Color color;
    float strength = 1.f;
    int64_t at = 0;
};
inline std::vector<Ripple>& ripples() { static std::vector<Ripple> v; return v; }
inline int rippleMs() { return motion::ms(900); }

inline void ripple(float x, float y, inkcell::Color color, float strength = 1.f) {
    if (!on(Ripples)) return;
    auto& v = ripples();
    if (v.size() >= 4) v.erase(v.begin());
    v.push_back({x, y, color, strength, motion::now()});
    motion::keepAlive(rippleMs());
}

// How bright a ripple is at a distance (0 at its origin, 1 at the far corner).
// Pure, so the test can follow the ring.
inline float ringAt(float distance, float t) {
    if (t <= 0.f || t >= 1.f) return 0.f;
    const float front = motion::easeOut(t) * 1.15f, width = .05f + .09f * t, d = (distance - front) / width;
    const float wake = distance < front ? .22f * std::exp(-(front - distance) * 5.f) : 0.f;
    return (std::exp(-d * d) + wake) * (1.f - t) * (1.f - t * .3f);
}

// On the background alone: call it after the field and before the page.
inline void drawRipples(inkcell::Surface& s) {
    auto& v = ripples();
    const int64_t now = motion::now();
    const int dur = rippleMs();
    v.erase(std::remove_if(v.begin(), v.end(), [&](const Ripple& r) { return dur <= 0 || now - r.at >= dur; }), v.end());
    if (v.empty()) return;
    const auto b = s.bounds();
    for (const auto& r : v) {
        const float t = static_cast<float>(now - r.at) / static_cast<float>(dur);
        // A cell is twice as tall as it is wide.
        const float cx = r.x * static_cast<float>(b.w), cy = r.y * static_cast<float>(b.h) * 2.f;
        const float fx = std::max(cx, static_cast<float>(b.w) - cx), fy = std::max(cy, static_cast<float>(b.h) * 2.f - cy);
        const float reach = std::max(1.f, std::sqrt(fx * fx + fy * fy));
        for (int y = b.y; y < b.bottom(); ++y)
            for (int x = b.x; x < b.right(); ++x) {
                const float dx = static_cast<float>(x) + .5f - cx, dy = static_cast<float>(y) * 2.f + 1.f - cy;
                const float a = ringAt(std::sqrt(dx * dx + dy * dy) / reach, t) * r.strength * .34f;
                if (a < .012f) continue;
                auto st = s.cell({x, y}).style;
                st.bg = theme::mix(st.bg, r.color, std::min(.6f, a));
                s.restyle({x, y}, st);
            }
    }
}

// ── Fresh text ────────────────────────────────────────────────────────────

// Lights the last words in r, brightest at the end. heat 0..1.
inline void freshTail(inkcell::Surface& s, inkcell::Rect r, inkcell::Color glow, float heat, int length = 34) {
    if (heat <= .02f) return;
    int y = r.bottom() - 1, end = -1;
    for (; y >= r.y && end < 0; --y)
        for (int x = r.right() - 1; x >= r.x; --x)
            if (const auto& c = s.cell({x, y}); !c.continuation && c.glyph != " ") { end = x; break; }
    if (end < 0) return;
    ++y;
    int i = 0;
    for (int x = end; i < length && y >= r.y; ++i) {
        auto st = s.cell({x, y}).style;
        const float k = (1.f - static_cast<float>(i) / static_cast<float>(length)) * heat;
        st.fg = theme::mix(st.fg, glow, k * .85f);
        s.restyle({x, y}, st);
        if (--x < r.x) {  // up to the end of the line above
            --y;
            x = r.right() - 1;
            while (y >= r.y && x > r.x && s.cell({x, y}).glyph == " ") --x;
        }
    }
}

// ── Decoding ──────────────────────────────────────────────────────────────

// Text that settles from the left. Letters that have not arrived are noise of
// the same width; anything that isn't plain ASCII stands still.
inline std::string decode(const std::string& text, int64_t elapsedMs, int durationMs) {
    if (!on(Decoding) || durationMs <= 0 || elapsedMs < 0 || elapsedMs >= durationMs) return text;
    static const char noise[] = "/\\|<>=+*#%$&01xz:;-_";
    std::string out = text;
    const size_t settled = static_cast<size_t>(static_cast<double>(text.size()) * static_cast<double>(elapsedMs) / durationMs);
    for (size_t i = settled; i < out.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(out[i]);
        if (c <= ' ' || c > 126) continue;
        out[i] = noise[(i * 7919u + static_cast<size_t>(elapsedMs / 35) * 104729u) % (sizeof noise - 1)];
    }
    return out;
}

// ── Gliding bar ───────────────────────────────────────────────────────────

// Lifts one row of a list. When the list is the one drawn last time, the light
// travels there from the row it was on. A list that moved (a page sliding in)
// takes its bar along.
struct Bar {
    motion::Glide y;
    int x = -1, w = 0, top = -1;
    int draw(inkcell::Surface& s, inkcell::Rect r, inkcell::Rect list, float amount) {
        const float want = static_cast<float>(r.y);
        if (!on(GlidingBar) || x != r.x || w != r.w || top != list.y || std::fabs(want - y.target()) > static_cast<float>(list.h)) y.jump(want);
        else y.to(want, motion::ms(110));
        x = r.x, w = r.w, top = list.y;
        const float at = y.at();
        for (int k = static_cast<int>(std::floor(at)); k <= static_cast<int>(std::floor(at)) + 1; ++k) {
            const float c = 1.f - std::fabs(static_cast<float>(k) - at);
            if (c > .02f && k >= list.y && k < list.bottom()) theme::lift(s, {r.x, k, r.w, 1}, c, amount);
        }
        return static_cast<int>(std::lround(at));
    }
};
inline Bar& listBar() { static Bar b; return b; }

// ── Fading pages ──────────────────────────────────────────────────────────

// How far the page in view has come up, 0..1.
inline float risen(int64_t at) {
    if (!on(FadingPages) || at == 0) return 1.f;
    return motion::since(at, motion::ms(200));
}
inline float arrived() { return risen(motion::arrivedAt()); }
// For what is inked straight onto the background.
inline void comeUp(inkcell::Surface& s, inkcell::Rect r, float t) {
    if (t >= 1.f) return;
    for (int y = r.y; y < r.bottom(); ++y)
        for (int x = r.x; x < r.right(); ++x) {
            auto st = s.cell({x, y}).style;
            st.fg = theme::mix(st.bg, st.fg, t);
            s.restyle({x, y}, st);
        }
}

// ── Smooth scroll ─────────────────────────────────────────────────────────

// The row to draw first on the way to `offset`. Far jumps and short ones by a
// single row go at once.
inline int scrolled(motion::Glide& g, int offset, int page) {
    const float want = static_cast<float>(offset), gone = std::fabs(want - g.target());
    if (!on(SmoothScroll) || gone > static_cast<float>(page * 3)) g.jump(want);
    else if (gone > 0.f) g.to(want, motion::ms(130));
    return static_cast<int>(std::lround(g.at()));
}

}  // namespace leviathan::ui::fx
