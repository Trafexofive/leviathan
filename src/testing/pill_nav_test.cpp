// Pill dock geometry harness — the utility for a problem that colour-blind
// terminal captures cannot show. Renders the dock into an off-screen Surface
// and asserts, numerically, that the label highlight and the bottom bar cover
// exactly the same span as the selected segment. The dock is inkcell's
// Tabs(Pill) with leviathan's palette; this gate guards the integration.
#include <cstdio>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "inkcell/widgets.hpp"
#include "src/ui/components/pill_nav.hpp"

using namespace leviathan::ui::components;

namespace {

struct Span {
    int start = -1;
    int end = -1;  // exclusive
    bool valid() const { return start >= 0 && end > start; }
    std::string str() const {
        return valid() ? std::to_string(start) + ".." + std::to_string(end) : std::string("<none>");
    }
};

// Columns whose background equals the give colour.
Span bg_span(const inkcell::Surface& s, int y, inkcell::Color want) {
    Span out;
    for (int x = 0; x < s.size().w; ++x) {
        const auto& c = s.cell({x, y});
        const auto bg = c.style.bg;
        const bool match = bg.r == want.r && bg.g == want.g && bg.b == want.b;
        if (match) {
            if (out.start < 0) out.start = x;
            out.end = x + 1;
        }
    }
    return out;
}

int glyph_x(const inkcell::Surface& s, int y, const std::string& glyph) {
    for (int x = 0; x < s.size().w; ++x)
        if (s.cell({x, y}).glyph == glyph) return x;
    return -1;
}

int failures = 0;

void check(bool ok, const std::string& what, const std::string& detail) {
    std::printf("%s  %-46s %s\n", ok ? "ok  " : "FAIL", what.c_str(), detail.c_str());
    if (!ok) ++failures;
}

}  // namespace

int main() {
    struct Item {
        std::string key;
        std::string label;
    };
    const std::vector<Item> items = {
        {"a", "Manifests"}, {"t", "Tools"},  {"l", "Relics"}, {"g", "Home"},
        {"s", "Sessions"},  {"w", "Workflows"}, {"?", "Settings"},
    };
    const int current = 3;  // Home
    const int W = 100, H = 8, bottomY = 5;

    inkcell::Surface surface({W, H});
    inkcell::widgets::Tabs dock;
    dock.skin(inkcell::widgets::TabsSkin::Pill).number_keys(false);
    for (const auto& it : items) dock.tab(it.label, it.key);
    dock.select(current);
    dock.pill_colors(pillColors(false));
    const inkcell::Theme theme = inkcell::Theme::deep_space();
    const int dock_h = dock.measure({W, H}).h;
    check(dock_h == 3, "dock reports its height", "h=" + std::to_string(dock_h));
    dock.draw(surface, {0, bottomY - (dock_h - 1), W, dock_h}, inkcell::widgets::WidgetState{}, theme);

    const int box_y = bottomY - (dock_h - 1);
    const int label_y = box_y + 1;
    const int track_y = box_y + 2;

    const inkcell::widgets::PillColors T = pillColors(false);
    const Span label = bg_span(surface, label_y, T.active_bg);
    const Span track = bg_span(surface, track_y, T.thumb);

    std::printf("\n  label highlight %s\n  bottom bar      %s\n\n", label.str().c_str(),
                track.str().c_str());

    // The key glyph of the selected segment, and the segment origin two columns
    // to its left (two-space pad in Comfort density).
    const int key_x = glyph_x(surface, label_y, "g");
    check(key_x > 0, "selected key glyph present", "x=" + std::to_string(key_x));
    const int seg_x = key_x - 2;
    // Comfort density renders "  key label  " (two-space pads).
    // Comfort density pads with two spaces on each side.
    const int seg_w = 2 + static_cast<int>(items[static_cast<size_t>(current)].key.size()) +
                       1 + static_cast<int>(items[static_cast<size_t>(current)].label.size()) + 2;

    check(label.valid(), "label highlight drawn", label.str());
    check(track.valid(), "bottom bar drawn", track.str());

    // Invariant 1: both highlights agree with each other.
    check(label.start == track.start && label.end == track.end,
          "label and bar cover the same span",
          label.str() + " vs " + track.str());

    // Invariant 2: both cover the selected segment, pads included.
    check(label.start == seg_x, "highlight starts at segment origin",
          "got " + std::to_string(label.start) + " want " + std::to_string(seg_x));
    check(label.end == seg_x + seg_w, "highlight ends at segment end",
          "got " + std::to_string(label.end) + " want " + std::to_string(seg_x + seg_w));

    // Invariant 3: exactly one highlight span (no stale markers elsewhere).
    int labelRuns = 0, trackRuns = 0;
    for (int x = 0; x < W; ++x) {
        const auto& a = surface.cell({x, label_y}).style.bg;
        const auto& b = surface.cell({x, track_y}).style.bg;
        if (a.r == T.active_bg.r && a.g == T.active_bg.g && a.b == T.active_bg.b &&
            (x == 0 || !(surface.cell({x - 1, label_y}).style.bg.r == T.active_bg.r)))
            ++labelRuns;
        if (b.r == T.thumb.r && b.g == T.thumb.g && b.b == T.thumb.b &&
            (x == 0 || !(surface.cell({x - 1, track_y}).style.bg.r == T.thumb.r)))
            ++trackRuns;
    }
    check(labelRuns == 1, "exactly one label highlight", "runs=" + std::to_string(labelRuns));
    check(trackRuns == 1, "exactly one bottom bar", "runs=" + std::to_string(trackRuns));

    // Slide: ticks drive the thumb; mid-slide label fill and bar still agree,
    // and the thumb really is between the two segments.
    {
        inkcell::widgets::Tabs d;
        d.skin(inkcell::widgets::TabsSkin::Pill).number_keys(false).animation_ms(280);
        for (const auto& it : items) d.tab(it.label, it.key);
        d.pill_colors(pillColors(false));
        d.select(0);
        d.on_tick(1000);
        d.select(6);
        check(d.animating(), "selection change starts the slide", "");
        d.on_tick(1140);
        inkcell::Surface mid({W, H});
        d.draw(mid, {0, bottomY - 2, W, 3}, inkcell::widgets::WidgetState{}, theme);
        const Span mid_bar = bg_span(mid, track_y, T.thumb);
        d.on_tick(1280);
        inkcell::Surface end({W, H});
        d.draw(end, {0, bottomY - 2, W, 3}, inkcell::widgets::WidgetState{}, theme);
        const Span end_bar = bg_span(end, track_y, T.thumb);
        check(!d.animating(), "slide finishes after animation_ms", "");
        check(mid_bar.valid() && end_bar.valid() && mid_bar.start < end_bar.start &&
                  mid_bar.start > 0,
              "mid-slide thumb sits between start and end", mid_bar.str() + " -> " + end_bar.str());
    }

    // Narrow: even Keys density can exceed the shell. Nothing may be drawn
    // outside it (the old dock spilled one segment past the right edge).
    {
        const int NW = 36;
        inkcell::Surface narrow({NW, H});
        inkcell::widgets::Tabs d;
        d.skin(inkcell::widgets::TabsSkin::Pill).number_keys(false);
        for (const auto& it : items) d.tab(it.label, it.key);
        d.select(5);
        d.pill_colors(pillColors(false));
        d.draw(narrow, {0, bottomY - 2, NW, 3}, inkcell::widgets::WidgetState{}, theme);
        bool spill = false;
        for (int y = bottomY - 2; y <= bottomY; ++y)
            for (int x : {0, NW - 1})
                if (narrow.cell({x, y}).glyph != " ") spill = true;
        check(!spill, "narrow dock stays inside its shell", "");
    }

    std::printf("\n%s\n", failures == 0 ? "pill geometry: PASS" : "pill geometry: FAIL");
    return failures == 0 ? 0 : 1;
}
