// Pill dock geometry harness — the utility for a problem that colour-blind
// terminal captures cannot show. Renders the dock into an off-screen Surface
// and asserts, numerically, that the label highlight and the bottom bar cover
// exactly the same span as the selected segment.
#include <cstdio>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "src/ui/components/pill_nav.hpp"

using namespace cortex::mk3::ui::components;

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
    const std::vector<PillItem> items = {
        {"a", "Manifests"}, {"t", "Tools"},  {"l", "Relics"}, {"g", "Home"},
        {"s", "Sessions"},  {"w", "Workflows"}, {"?", "Settings"},
    };
    const int current = 3;  // Home
    const int W = 100, H = 8, bottomY = 5;

    inkcell::Surface surface({W, H});
    const int dock_h = drawPillDock(surface, 0, W, bottomY, items, current, -1, 1.f, false);
    check(dock_h == 3, "dock returns its height", "h=" + std::to_string(dock_h));

    const int box_y = bottomY - (dock_h - 1);
    const int label_y = box_y + 1;
    const int track_y = box_y + 2;

    const PillTheme T = pillTheme(false);
    const Span label = bg_span(surface, label_y, T.activeBg);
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
        if (a.r == T.activeBg.r && a.g == T.activeBg.g && a.b == T.activeBg.b &&
            (x == 0 || !(surface.cell({x - 1, label_y}).style.bg.r == T.activeBg.r)))
            ++labelRuns;
        if (b.r == T.thumb.r && b.g == T.thumb.g && b.b == T.thumb.b &&
            (x == 0 || !(surface.cell({x - 1, track_y}).style.bg.r == T.thumb.r)))
            ++trackRuns;
    }
    check(labelRuns == 1, "exactly one label highlight", "runs=" + std::to_string(labelRuns));
    check(trackRuns == 1, "exactly one bottom bar", "runs=" + std::to_string(trackRuns));

    std::printf("\n%s\n", failures == 0 ? "pill geometry: PASS" : "pill geometry: FAIL");
    return failures == 0 ? 0 : 1;
}
