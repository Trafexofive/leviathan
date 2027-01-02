// Layout gate. Solvers are pure geometry, so the whole size matrix is checked
// here instead of by eye: every block stays inside its parent, no two blocks
// overlap, and the blocks a page cannot do without survive every size.
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "src/ui/components/dock.hpp"
#include "src/ui/components/help_sheet.hpp"
#include "src/ui/gfx/pixel_type.hpp"
#include "src/ui/home/home_layout.hpp"
#include "src/ui/layout/hub_layout.hpp"
#include "src/ui/settings/layout.hpp"

using inkcell::Rect;
using namespace leviathan::ui;

namespace {

int checks = 0, failures = 0;

void check(bool ok, const std::string& what) {
    ++checks;
    if (ok) return;
    if (++failures <= 20) std::printf("  ✗ %s\n", what.c_str());
}

std::string str(Rect r) {
    return std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.w) + "x" + std::to_string(r.h);
}

using Named = std::vector<std::pair<const char*, Rect>>;

void tiles(const std::string& at, Rect parent, const Named& blocks) {
    for (size_t i = 0; i < blocks.size(); ++i) {
        const auto& [name, r] = blocks[i];
        if (r.w == 0 && r.h == 0) continue;
        check(r.w > 0 && r.h > 0, at + " " + name + " has a size: " + str(r));
        check(r.x >= parent.x && r.y >= parent.y && r.right() <= parent.right() && r.bottom() <= parent.bottom(),
              at + " " + name + " stays inside " + str(parent) + ": " + str(r));
        for (size_t j = i + 1; j < blocks.size(); ++j) {
            const auto& [other, o] = blocks[j];
            if (o.w == 0 || o.h == 0) continue;
            const bool apart = r.right() <= o.x || o.right() <= r.x || r.bottom() <= o.y || o.bottom() <= r.y;
            check(apart, at + " " + name + " (" + str(r) + ") clears " + other + " (" + str(o) + ")");
        }
    }
}

// The matrix from docs/plans/HOME_OVERHAUL_PLAN.md, the edges around each
// breakpoint, and the odd shapes tiling window managers hand out.
std::vector<std::pair<int, int>> sizes() {
    std::vector<std::pair<int, int>> v;
    for (int w : {24, 30, 40, 48, 59, 60, 63, 64, 80, 95, 96, 99, 100, 104, 120, 140, 160, 183, 184, 190, 200, 240, 320})
        for (int h : {8, 10, 12, 13, 15, 16, 18, 20, 22, 24, 27, 28, 30, 34, 36, 40, 42, 46, 50, 60, 80, 100})
            v.push_back({w, h});
    return v;
}

void settingsPage() {
    for (auto [w, h] : sizes())
        for (const bool about : {false, true}) {
            const auto f = layout::solveHub(w, h, true, 1);
            const auto L = settings::solve(f.content, about);
            const std::string at = "settings " + std::to_string(w) + "x" + std::to_string(h);
            tiles(at, f.content, {{"nav", L.nav}, {"tabs", L.tabs}, {"find", L.find}, {"rows", L.rows}, {"about", L.about}});
            check(L.rows.w >= 20 && L.rows.h >= 1, at + " keeps the rows: " + str(L.rows));
            check(L.nav.h > 0 || L.tabs.h > 0 || f.content.h < 4, at + " keeps the sections");
            check(about || L.about.h == 0, at + " leaves the text out when it is off");
        }
}

// Nothing else on screen names a key, so the sheet may scroll but never drop one.
void helpSheets() {
    components::HelpSheet h;
    h.title = "sheet";
    int rows = 0;
    for (int g = 0; g < 5; ++g) {
        h.group("Group " + std::to_string(g));
        for (int i = 0; i < 3 + g * 3; ++i, ++rows)
            h.key(i % 4 ? "j / k" : "Ctrl-Shift-O", "Action number " + std::to_string(i),
                  i % 3 ? "" : "a description long enough to need a second line in a narrow column");
    }
    for (const auto& [w, ht] : sizes())
        for (int style = 0; style < 3; ++style) {
            if (ht < 10) continue;
            const Rect page{0, 0, w, ht};
            const auto L = components::solveHelp(page, h, style);
            const std::string at = "help " + std::to_string(w) + "x" + std::to_string(ht) + " style " + std::to_string(style);
            check(L.sheet.w > 0 && L.sheet.x >= 0 && L.sheet.y >= 0 && L.sheet.right() <= w && L.sheet.bottom() <= ht, at + " sheet inside " + str(L.sheet));
            check(L.body.x >= L.sheet.x && L.body.right() <= L.sheet.right() && L.body.bottom() <= L.sheet.bottom(), at + " body inside");
            check(L.cols * L.colW + (L.cols - 1) * 4 <= L.body.w, at + " columns fit");
            check(L.maxScroll + L.body.h >= L.rows, at + " every line can be reached");
            int seen = 0;
            for (const auto& c : L.col) {
                for (const auto& ln : c) seen += ln.kind == components::HelpLine::Key;
                check(c.empty() || c.back().kind != components::HelpLine::Head, at + " no heading left behind");
            }
            check(seen == rows, at + " keeps all " + std::to_string(rows) + " keys, has " + std::to_string(seen));
        }
}

}  // namespace

int main() {
    settingsPage();
    helpSheets();
    const std::vector<components::DockItem> dock = {{"a", "Manifests"}, {"t", "Tools"}, {"l", "Relics"}, {"f", "Feeds"},
                                                    {"o", "Home"}, {"s", "Sessions"}, {"w", "Workflows"},
                                                    {"e", "Evals"}, {",", "Settings"}};
    homeui::HomeNeeds needs;
    needs.markW = gfx::pixelTextWidth("LEVIATHAN");
    needs.clockW = gfx::pixelTextWidth("00:00");

    for (const auto& [w, h] : sizes()) {
        const std::string at = std::to_string(w) + "x" + std::to_string(h);
        for (int chrome = 0; chrome < 6; ++chrome) {
            const auto f = layout::solveHub(w, h, chrome & 1, chrome / 2 == 2 ? 3 : chrome / 2);
            tiles(at + " hub", {0, 0, w, h}, {{"bar", f.bar}, {"content", f.content}, {"dock", f.dock}});
            check(f.content.h >= std::min(5, h), at + " hub keeps content rows");
        }

        const auto idle = homeui::solveIdle(w, h, needs.clockW);
        tiles(at + " idle", {0, 0, w, h}, {{"clock", idle.clock}, {"date", idle.date}, {"status", idle.status}});
        check(idle.date.h == 1, at + " idle shows the date");

        const auto f = layout::solveHub(w, h, true, 1);
        if (w >= 32 && f.dock.h)
            for (int cur = 0; cur < static_cast<int>(dock.size()); ++cur) {
                const auto L = components::solveDock(f.dock, dock, cur);
                int end = f.dock.x;
                for (const auto& s : L.segs) {
                    check(s.x >= end, at + " dock segments do not overlap");
                    end = s.x + s.w;
                }
                check(L.segs[static_cast<size_t>(cur)].label, at + " dock names the current page");
                check(w < 40 || end <= f.dock.right(), at + " dock fits");
            }

        for (int style = 0; style < homeui::kHomeStyleN; ++style)
            for (int live = 0; live < 2; ++live)
                for (int sessions : {0, 1, 5, 24}) {
                    needs.panels = (sessions + live + w) % 5;
                    needs.logo = static_cast<homeui::Logo>((sessions + h) % 3);
                    needs.live = live;
                    needs.sessions = sessions;
                    const auto hs = static_cast<homeui::HomeStyle>(style);
                    const auto L = homeui::solveHome(f.content, hs, needs);
                    const std::string tag = at + " " + homeui::homeStyleName(hs) + (live ? " live " : " idle ") +
                                            std::to_string(sessions);
                    tiles(tag, f.content,
                          {{"mark", L.mark}, {"clock", L.clock}, {"now", L.now}, {"prompt", L.prompt},
                           {"actions", L.actions}, {"axis", L.axis}, {"recents", L.recents}, {"preview", L.preview},
                           {"week", L.week}, {"side", L.side}, {"foot", L.foot},
                           {"panel 0", L.panel[0]}, {"panel 1", L.panel[1]}, {"panel 2", L.panel[2]}, {"panel 3", L.panel[3]}});
                    for (const auto& p : L.panel) check(!p.h || (p.w >= 38 && p.h >= homeui::kPanelH), tag + " panels are whole: " + str(p));
                    check(!live || L.now.h > 0, tag + " shows the running turn");
                    if (h >= 10) check(L.prompt.h > 0, tag + " keeps the prompt");
                    if (h >= 16 && sessions >= 5) check(L.recents.h >= 3, tag + " lists sessions");
                }
    }
    std::printf("layout: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
