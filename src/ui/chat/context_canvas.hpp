#pragma once
// Ctrl-G, the context map: every block in the chat as a patch of tiles, as big
// as the room it takes in the context. What fills the window is what you see
// first. The rows are copied when it opens, so it holds still while you look.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "src/ui/chat/outline.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::chat {

struct ContextCanvasState {
    bool open = false;
    std::vector<TimelineRow> rows;  // copied at open
    int cursor = 0;                 // index into rows
    int zoom = 1;                   // 1..3: tiles of 2, 4 or 6 columns
    int lastCols = 1;               // tiles in a line at the last draw
    std::vector<int> owner;         // tile -> row, from the last draw
};

inline int roughTokens(const TimelineRow& r) { return static_cast<int>((r.body.size() + 3) / 4) + 4; }

// Tiles per row of the timeline: at least one each, the rest by size.
inline std::vector<int> shareTiles(const std::vector<TimelineRow>& rows, int tiles) {
    std::vector<int> out(rows.size(), 1);
    const int spare = tiles - static_cast<int>(rows.size());
    if (spare <= 0) return out;
    double total = 0;
    for (const auto& r : rows) total += roughTokens(r);
    for (size_t i = 0; i < rows.size(); ++i) out[i] += static_cast<int>(std::floor(spare * (roughTokens(rows[i]) / std::max(1.0, total))));
    return out;
}

struct BlockSort {
    const char* name;
    inkcell::Color color;
};
inline BlockSort sortOf(const TimelineRow& r) {
    switch (r.kind) {
        case TimelineKind::User: return {"You", theme::green().fg};
        case TimelineKind::Thought: return {"Thoughts", theme::violet().fg};
        case TimelineKind::Response:
        case TimelineKind::Final: return {"Answers", theme::cyan().fg};
        case TimelineKind::Action: return {"Calls", theme::amber().fg};
        case TimelineKind::Result: return r.ok ? BlockSort{"Results", theme::mix(theme::amber().fg, theme::muted().fg, .55f)} : BlockSort{"Failures", theme::red().fg};
        default: return {"Notes", theme::dim().fg};
    }
}

// j and k: the block whose tiles are right below or above.
inline int mapStep(const ContextCanvasState& c, int lines) {
    int at = -1;
    for (size_t i = 0; i < c.owner.size(); ++i)
        if (c.owner[i] == c.cursor) { at = static_cast<int>(i); break; }
    if (at < 0) return c.cursor;
    for (int to = at + lines * c.lastCols; to >= 0 && to < static_cast<int>(c.owner.size()); to += lines * c.lastCols)
        if (c.owner[static_cast<size_t>(to)] >= 0 && c.owner[static_cast<size_t>(to)] != c.cursor) return c.owner[static_cast<size_t>(to)];
    return lines > 0 ? static_cast<int>(c.rows.size()) - 1 : 0;
}

inline void drawContextCanvas(inkcell::Surface& s, inkcell::Rect page, ContextCanvasState& c) {
    if (page.w < 12 || page.h < 4) return;
    s.fill(page, " ", theme::panel_bg());
    const int pad = page.w >= 60 ? 3 : 1;
    inkcell::Rect r{page.x + pad, page.y + 1, page.w - pad * 2, page.h - 2};
    if (c.rows.empty()) {
        theme::inkFit(s, r.x, r.y, r.w, "Nothing in the chat yet", theme::dim());
        return;
    }
    c.cursor = std::max(0, std::min(c.cursor, static_cast<int>(c.rows.size()) - 1));

    // What kind of thing takes how much, largest first.
    std::vector<std::pair<BlockSort, int>> sorts;
    int total = 0;
    for (const auto& b : c.rows) {
        const auto k = sortOf(b);
        const int t = roughTokens(b);
        total += t;
        auto it = std::find_if(sorts.begin(), sorts.end(), [&](const auto& e) { return e.first.name == std::string(k.name); });
        if (it == sorts.end()) sorts.push_back({k, t});
        else it->second += t;
    }
    std::sort(sorts.begin(), sorts.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    auto count = [](int t) { return t >= 1000 ? std::to_string(t / 1000) + "." + std::to_string(t % 1000 / 100) + "k" : std::to_string(t); };
    int x = theme::inkFit(s, r.x, r.y, r.w, "Context map", theme::bright());
    x = theme::inkFit(s, x + 2, r.y, r.right() - x - 2, "about " + count(total) + " tokens of chat in " + std::to_string(c.rows.size()) + " blocks", theme::muted());
    int y = r.y + 2;
    x = r.x;
    for (const auto& e : sorts) {
        const std::string t = std::string(e.first.name) + " " + std::to_string((e.second * 100 + total / 2) / std::max(1, total)) + "%";
        const int w = inkcell::text::display_width(t) + 3;
        if (x + w > r.right()) break;
        auto tile = theme::text();
        tile.fg = e.first.color;
        theme::ink(s, {x, y}, "■", tile);
        theme::ink(s, {x + 2, y}, t, theme::muted());
        x += w + 2;
    }

    // The selected block, in words, at the bottom.
    const int detailH = r.h >= 16 ? 5 : r.h >= 10 ? 3 : 0;
    const inkcell::Rect map{r.x, y + 2, r.w, std::max(1, r.h - 4 - detailH - (detailH ? 1 : 0))};
    const int tw = 2 * std::max(1, std::min(3, c.zoom));
    const int cols = std::max(1, map.w / tw);
    c.lastCols = cols;
    const auto share = shareTiles(c.rows, cols * map.h);
    c.owner.clear();
    for (size_t i = 0; i < c.rows.size(); ++i) c.owner.insert(c.owner.end(), static_cast<size_t>(share[i]), static_cast<int>(i));
    // More blocks than tiles: scroll by lines to keep the selected one in view.
    int first = 0, sel = 0;
    for (size_t i = 0; i < c.owner.size(); ++i)
        if (c.owner[i] == c.cursor) { sel = static_cast<int>(i); break; }
    if (static_cast<int>(c.owner.size()) > cols * map.h) first = std::max(0, sel / cols - map.h + 2);
    for (int i = 0; i < cols * map.h; ++i) {
        const size_t k = static_cast<size_t>(i + first * cols);
        if (k >= c.owner.size()) break;
        const int who = c.owner[k];
        const bool on = who == c.cursor;
        // Neighbours of one kind differ a little, so each block keeps its outline.
        auto st = theme::text();
        st.bg = s.cell({map.x + i % cols * tw, map.y + i / cols}).style.bg;
        const auto color = sortOf(c.rows[static_cast<size_t>(who)]).color;
        st.fg = on ? theme::mix(color, theme::bright().fg, .65f) : theme::mix(st.bg, color, who % 2 ? .5f : .78f);
        for (int g = 0; g < tw - 1; ++g) theme::ink(s, {map.x + i % cols * tw + g, map.y + i / cols}, "■", st);
    }

    if (!detailH) return;
    const auto& b = c.rows[static_cast<size_t>(c.cursor)];
    y = r.bottom() - detailH;
    const int t = roughTokens(b);
    std::string name = b.actionName.empty() ? sortOf(b).name : b.actionName;
    auto tone = theme::bright();
    x = theme::inkFit(s, r.x, y, r.w, name, tone);
    const int pct = t * 100 / std::max(1, total);
    theme::inkFit(s, x + 2, y, r.right() - x - 2,
                  (b.actionName.empty() ? "" : std::string(b.kind == TimelineKind::Result ? "result, " : "call, ")) + count(t) + " tokens, " +
                      (pct ? std::to_string(pct) : "under 1") + "% of it, block " + std::to_string(c.cursor + 1) + " of " + std::to_string(c.rows.size()),
                  theme::muted());
    const std::string body = b.kind == TimelineKind::Action ? outline_detail::aim(b) : b.body.empty() ? b.title : b.body;
    size_t at = 0;
    for (int i = 1; i < detailH && at < body.size(); ++i) {
        const size_t e = std::min(body.find('\n', at), body.size());
        theme::inkFit(s, r.x, y + i, r.w, body.substr(at, e - at), theme::dim());
        at = e + 1;
    }
}

}  // namespace leviathan::ui::chat
