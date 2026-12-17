#pragma once
// Home layout solver — pure geometry, no model/Surface dependency.
// Computes named panel rects from the Home content frame (w,h) and content
// needs. Every branch fills the frame to the bottom (no dead bands) and
// never emits a rect outside the frame. Focus order is always:
//   quick deck (homeCursor 0..3) -> recents (4..), matching reading order.
//
// Tiers (checked in this order):
//   Tiny      w < 58 or h < 18
//   Short     h <= 24 (2-band, no recents)
//   Portrait  w < 76 or h/w > 1.35
//   XL        w >= 150 and h >= 40
//   L         w >= 105 (and h >= 30)
//   M         everything else

#include <algorithm>

#include "inkcell/geometry.hpp"

namespace leviathan::ui::scenes::homeui {

struct HomeLayout {
    enum class Tier { Tiny, Short, M, L, XL, Portrait };
    Tier tier = Tier::M;

    inkcell::Rect identity{};
    inkcell::Rect stage{};
    inkcell::Rect meters{};
    inkcell::Rect quick{};
    inkcell::Rect recents{};
    inkcell::Rect pulse{};
    inkcell::Rect cont{};      // continue lens / waveform panel (left bottom in XL)
    inkcell::Rect footer{};    // optional single info line
    bool showRecents = false;
    bool showPulse = false;
    bool showContinue = false;
};

inline inkcell::Rect hrect(int x, int y, int w, int h) {
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    return inkcell::Rect{x, y, w, h};
}

// Returns a layout for `f`. `wantContinue` reserves (if space allows) the
// contextual continue panel. All rects are absolute (already offset by f).
inline HomeLayout layoutHome(inkcell::Rect f, bool wantContinue) {
    HomeLayout L;
    const int x = f.x;
    const int y = f.y;
    const int w = std::max(1, f.w);
    const int h = std::max(1, f.h);
    const auto bottom = [&]() { return y + h; };

    // ── Tiny: minimal single-column (identity / stage / meters / quick) ──
    if (h < 18 || (w < 58 && h <= 24)) {
        L.tier = HomeLayout::Tier::Tiny;
        L.identity = hrect(x, y, w, 1);
        if (h <= 2) {
            L.stage = hrect(x, y + 1, w, h - 1);
            return L;
        }
        const int meterH = 1;
        const int quickH = 1;
        const int stageH = std::max(1, h - 1 - meterH - quickH);
        L.stage = hrect(x, y + 1, w, stageH);
        L.meters = hrect(x, y + 1 + stageH, w, meterH);
        L.quick = hrect(x, y + 1 + stageH + meterH, w, quickH);
        return L;
    }

    // ── Short: 2-band (identity + stage/meters/pulse + quick inline) ─────
    if (h <= 24) {
        L.tier = HomeLayout::Tier::Short;
        const int idH = 2;
        const int quickH = 1;
        L.identity = hrect(x, y, w, idH);
        L.quick = hrect(x, y + h - quickH, w, quickH);
        const int top = y + idH;
        const int rem = std::max(1, h - idH - quickH);
        if (w >= 110) {
            const int sw = std::max(44, w * 58 / 100);
            const int rw = w - sw - 1;
            L.stage = hrect(x, top, sw, rem);
            if (rw >= 12) {
                const int rx = x + sw + 1;
                const int mh = std::min(5, std::max(2, rem * 2 / 5));
                L.meters = hrect(rx, top, rw, mh);
                const int ph = rem - mh - (rem - mh >= 3 ? 1 : 0);
                if (ph >= 1) {
                    L.pulse = hrect(rx, top + mh + (ph > 0 ? 1 : 0), rw,
                                    std::min(ph, rem - mh - 1));
                    L.showPulse = L.pulse.h >= 1;
                }
            }
        } else {
            // Stack stage, then meters/pulse rows; stage absorbs leftover.
            const int mh = rem >= 8 ? 2 : 1;
            const int ph = rem >= 12 ? 2 : 1;
            const int sh = std::max(1, rem - mh - ph);
            L.stage = hrect(x, top, w, sh);
            L.meters = hrect(x, top + sh, w, mh);
            L.pulse = hrect(x, top + sh + mh, w, std::max(0, rem - sh - mh));
            L.showPulse = L.pulse.h >= 1;
            (void)ph;
        }
        return L;
    }

    const bool portrait = (w < 76) || (h * 100 > w * 135);

    // ── Portrait / tall: vertical stack ──────────────────────────────────
    if (portrait) {
        L.tier = HomeLayout::Tier::Portrait;
        const bool twoColMeters = w >= 60;
        const int idH = w >= 58 ? 3 : 2;
        int quickH = w >= 60 ? 3 : 5;  // 4 tiles in a row vs 2x2 grid
        int metersH = twoColMeters ? 3 : 4;
        int pulseH = 3;
        int contH = wantContinue ? 3 : 0;

        // Shrink fixed bands if the frame is tight.
        const int minStage = 4;
        const int minRec = 2;
        auto fixedRows = [&]() {
            return idH + 1 + quickH + 1 + metersH + 1 + pulseH +
                   (contH > 0 ? contH + 1 : 0);
        };
        while (fixedRows() + minStage + minRec > h && pulseH > 1) --pulseH;
        while (fixedRows() + minStage + minRec > h && contH > 0) contH = 0;
        while (fixedRows() + minStage > h && quickH > 3) --quickH;
        while (fixedRows() + minStage > h && metersH > 2) --metersH;

        int cy = y;
        L.identity = hrect(x, cy, w, idH);
        cy += idH + 1;
        L.quick = hrect(x, cy, w, quickH);
        cy += quickH + 1;
        L.meters = hrect(x, cy, w, metersH);
        cy += metersH + 1;

        const int pulseBlock = pulseH + 1 + (contH > 0 ? contH + 1 : 0);
        // Reserve pulse/continue at the bottom; stage+recents share the rest.
        const int flexAvail = std::max(minStage, bottom() - cy - pulseBlock);
        int stageH = std::max(minStage, flexAvail * 46 / 100);
        int recH = flexAvail - stageH;
        if (recH < minRec) {
            recH = std::min(minRec, std::max(0, flexAvail - minStage));
            stageH = std::max(minStage, flexAvail - recH);
        }
        L.stage = hrect(x, cy, w, stageH);
        cy += stageH + 1;
        if (recH >= minRec) {
            L.recents = hrect(x, cy, w, recH);
            L.showRecents = true;
            cy += recH + 1;
        }
        if (contH > 0) {
            L.cont = hrect(x, cy, w, contH);
            L.showContinue = true;
            cy += contH + 1;
        }
        const int leftPulse = std::max(0, bottom() - cy);
        if (leftPulse >= 1) {
            L.pulse = hrect(x, cy, w, leftPulse);
            L.showPulse = true;
        }
        return L;
    }

    // ── XL: 3-zone command bridge ────────────────────────────────────────
    if (w >= 150 && h >= 40) {
        L.tier = HomeLayout::Tier::XL;
        const int lw = std::max(28, std::min(42, w * 22 / 100));
        const int rw = std::max(32, std::min(54, w * 24 / 100));
        const int cx = x + lw + 1;
        const int cw = std::max(24, w - lw - rw - 2);
        const int rx = cx + cw + 1;
        const int rrw = std::max(0, x + w - rx);

        // Left command column: identity -> quick deck -> continue/store.
        const int idH = std::min(9, std::max(6, h / 7));
        const int quickH = 8;  // 4 rows x 2 lines
        L.identity = hrect(x, y, lw, idH);
        int ly = y + idH + 1;
        L.quick = hrect(x, ly, lw, quickH);
        ly += quickH + 1;
        const int leftRest = std::max(0, bottom() - ly);
        if (leftRest >= 1) {
            L.cont = hrect(x, ly, lw, leftRest);
            L.showContinue = wantContinue && leftRest >= 3;
        }

        // Center: stage -> meters -> recents fill to bottom.
        const int metersH = 5;
        int stageH = std::max(8, (h - metersH - 2) * 52 / 100);
        int recY = y + stageH + 1 + metersH + 1;
        // Guarantee recents start below quick deck (reading order).
        const int quickBottom = L.quick.y + L.quick.h;
        if (recY < quickBottom && stageH + (quickBottom - recY) < h - metersH - 12) {
            stageH += quickBottom - recY;
            recY = quickBottom;
        }
        if (recY > bottom() - 2) recY = bottom() - 2;
        if (recY < y + 8 + metersH + 2) recY = y + 8 + metersH + 2;
        L.stage = hrect(cx, y, cw, std::max(4, recY - 1 - metersH - 1 - y));
        const int metersY = L.stage.y + L.stage.h + 1;
        L.meters = hrect(cx, metersY, cw, metersH);
        const int recH = std::max(0, bottom() - recY);
        if (recH >= 1) {
            L.recents = hrect(cx, recY, cw, recH);
            L.showRecents = true;
        }
        if (rrw > 0) {
            L.pulse = hrect(rx, y, rrw, h);
            L.showPulse = true;
        }
        return L;
    }

    // ── L: 2 columns + full-width quick band ─────────────────────────────
    if (w >= 105) {
        L.tier = HomeLayout::Tier::L;
        const int idH = 2;
        const int quickH = 2;
        L.identity = hrect(x, y, w, idH);
        L.quick = hrect(x, y + idH + 1, w, quickH);
        const int bodyY = y + idH + 1 + quickH + 1;
        const int bh = std::max(4, bottom() - bodyY);
        const int lw = std::max(48, w * 56 / 100);
        const int rw = std::max(0, w - lw - 1);
        const int rx = x + lw + 1;

        const int metersH = 4;
        const int contH = wantContinue && bh > metersH + 12 ? 3 : 0;
        const int stageH = std::max(4, bh - metersH - 1 - (contH > 0 ? contH + 1 : 0));
        L.stage = hrect(x, bodyY, lw, stageH);
        int ly = bodyY + stageH + 1;
        L.meters = hrect(x, ly, lw, std::min(metersH, std::max(0, bottom() - ly)));
        ly += L.meters.h + 1;
        if (contH > 0 && bottom() - ly >= 1) {
            L.cont = hrect(x, ly, lw, std::max(0, bottom() - ly));
            L.showContinue = true;
        }
        if (rw > 0) {
            const int recMin = std::min(4, std::max(0, bh - 2));
            int pulseH = std::max(4, bh * 35 / 100);
            if (bh - pulseH - 1 < recMin) pulseH = std::max(0, bh - recMin - 1);
            const int recH = std::max(0, bh - pulseH - (pulseH > 0 ? 1 : 0));
            if (recH >= 1) {
                L.recents = hrect(rx, bodyY, rw, recH);
                L.showRecents = true;
            }
            if (pulseH >= 1) {
                L.pulse = hrect(rx, bodyY + recH + (recH > 0 ? 1 : 0), rw,
                                std::min(pulseH, bottom() - (bodyY + recH + (recH > 0 ? 1 : 0))));
                L.showPulse = L.pulse.h >= 1;
            }
        }
        return L;
    }

    // ── M: single stage + meters + quick deck + recents ──────────────────
    L.tier = HomeLayout::Tier::M;
    const int idH = 2;
    const int quickH = 2;
    const int metersH = 3;
    const int pulseH = h >= 34 ? 3 : 2;
    const int contH = wantContinue ? 3 : 0;
    L.identity = hrect(x, y, w, idH);
    int cy = y + idH + 1;

    const int fixedOther = quickH + 1 + metersH + 1 + pulseH + 1 +
                           (contH > 0 ? contH + 1 : 0);
    int avail = std::max(4, h - idH - 1 - fixedOther);
    int stageH = std::max(4, avail * 52 / 100);
    int recH = std::max(0, avail - stageH);
    if (recH < 2 && avail > 4) {
        recH = std::min(2, avail - 4);
        stageH = std::max(4, avail - recH);
    }
    L.stage = hrect(x, cy, w, stageH);
    cy += stageH + 1;
    if (contH > 0 && recH >= 4) {
        L.cont = hrect(x, cy, w, contH);
        L.showContinue = true;
        cy += contH + 1;
    }
    L.meters = hrect(x, cy, w, metersH);
    cy += metersH + 1;
    L.quick = hrect(x, cy, w, quickH);
    cy += quickH + 1;
    if (cy + pulseH <= bottom() - 2) {
        L.pulse = hrect(x, cy, w, pulseH);
        L.showPulse = true;
        cy += pulseH + 1;
    }
    const int recLeft = std::max(0, bottom() - cy);
    if (recLeft >= 1) {
        L.recents = hrect(x, cy, w, recLeft);
        L.showRecents = true;
    }
    return L;
}

}  // namespace leviathan::ui::scenes::homeui
