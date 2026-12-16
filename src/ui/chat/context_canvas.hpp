#pragma once
// Infinite 2D context canvas: timeline blocks as spatial cards.
// Pan with hjkl offsets, +/- zoom, Enter opens the block reader.
// Rows are snapshotted at open time (state.rows) so the draw stays pure.

#include <algorithm>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "src/ui/theme/cortex_theme.hpp"
#include "src/ui/model/timeline_codec.hpp"

namespace cortex::mk3::ui::chat {

struct ContextCanvasState {
    bool open = false;
    std::vector<TimelineRow> rows;  // snapshot at open
    int cursor = 0;                 // index into rows
    int panX = 0;                   // cells
    int panY = 0;                   // cells
    int zoom = 1;                   // 1..3 -> cellW 26/39/52
    int lastCols = 1;               // cols from last draw (key nav)
};

inline int canvasCellW(const ContextCanvasState& c) {
    return 26 * std::max(1, std::min(3, c.zoom));
}

inline int canvasCols(const ContextCanvasState& c, int frameW) {
    return std::max(1, frameW / std::max(8, canvasCellW(c)));
}

inline void drawContextCanvas(inkcell::Surface& s, inkcell::Rect frame,
                              ContextCanvasState& c) {
    s.fill(frame, " ", theme::panel_bg());
    const int ix = frame.x + 1;
    const int iw = std::max(8, frame.w - 2);
    int y = frame.y + 1;
    s.text({ix, y++},
           inkcell::text::truncate(
               "CONTEXT CANVAS \u00b7 hjkl pan \u00b7 +/- zoom \u00b7 r refresh \u00b7 Enter read \u00b7 q close", iw),
           theme::dim());
    if (y < frame.bottom()) ++y;
    const int cellW = canvasCellW(c);
    const int cellH = 4;
    const int cols = canvasCols(c, frame.w);
    c.lastCols = cols;
    const int gridY = y;
    const int visRows = std::max(1, (frame.bottom() - gridY) / cellH);
    for (int i = 0; i < (int)c.rows.size(); ++i) {
        const int gx = i % cols;
        const int gy = i / cols;
        const int sx = frame.x + (gx - c.panX) * cellW;
        const int sy = gridY + (gy - c.panY) * cellH;
        if (gx < c.panX || sy < gridY || sy + cellH > frame.bottom() ||
            sx + cellW < frame.x || sx >= frame.right())
            continue;
        const auto& r = c.rows[static_cast<size_t>(i)];
        const bool sel = i == c.cursor;
        const int cw = std::min(cellW, frame.right() - sx);
        if (cw < 6) continue;
        if (sel) s.fill({sx, sy, cw, cellH}, " ", theme::panel_3());
        auto st = sel ? theme::bright() : theme::text();
        auto dimSt = theme::dim();
        std::string head = std::string(kindGlyph(r.kind, r.ok)) + " " +
                           timelineKindName(r.kind);
        if (!r.actionName.empty()) head += " \u00b7 " + r.actionName;
        if (!r.actionId.empty()) head += " #" + r.actionId;
        s.text({sx + 1, sy}, inkcell::text::truncate(head, cw - 2),
               sel ? theme::cyan() : theme::dim());
        const std::string& body = r.body.empty() ? r.title : r.body;
        const int linesFit = std::min(2, std::max(0, cellH - 2));
        int shown = 0;
        size_t pos = 0;
        while (pos < body.size() && shown < linesFit) {
            const size_t nl = body.find('\n', pos);
            const std::string line =
                body.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            s.text({sx + 1, sy + 1 + shown}, inkcell::text::truncate(line, cw - 2), st);
            ++shown;
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
        (void)dimSt;
        (void)visRows;
    }
    if (c.rows.empty() && y < frame.bottom())
        s.text({ix, y}, "no blocks to canvas", theme::italic_dim());
}

}  // namespace cortex::mk3::ui::chat
