#pragma once
// page_chrome.hpp — shared identity strip for dedicated manifest pages
// (Tool / Relic / Feed / Workflow / ManifestConfig).
//
// One 2-row bar so every manifest page reads the same:
//   LEVIATHAN  ·  KIND  ·  name                    ring i/n · ctrl-j/k · status
//   sub (ownership / path / notice / category)
//
// Callers pass the kind/name/sub/status they own; placement of the body starts
// at page.y + 3. The page ring position comes from ShellModel::manifestPages.

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>

#include "inkcell/surface.hpp"
#include "inkcell/text.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::components {

struct PageChrome {
    std::string kind;  // "TOOL" | "RELIC" | "FEED" | "WORKFLOW" | "CONFIG"
    std::string name;
    std::string sub;
    std::string status;
    inkcell::Style statusSt = theme::dim();
};

inline std::string chromeLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// 1-based ring position of the active manifest page, plus ring size.
// {0, n} if the active page is not in the ring (or ring empty).
inline std::pair<int, int> manifestRingPos(const ShellModel& m) {
    const int n = static_cast<int>(m.manifestPages.size());
    if (n <= 0) return {0, 0};
    int cur = -1;
    for (int i = 0; i < n; ++i) {
        const auto& pg = m.manifestPages[static_cast<size_t>(i)];
        bool here = false;
        if (pg.kind == "chat")
            here = (m.activePage == "Chat");
        else if (pg.kind == "workflow")
            here = (m.activePage == "Workflow");
        else if (pg.kind == "tool")
            here = (m.activePage == "Tool");
        else if (pg.kind == "relic")
            here = (m.activePage == "Relic");
        else if (pg.kind == "feed")
            here = (m.activePage == "Feed");
        if (here) {
            cur = i;
            break;
        }
    }
    return {cur >= 0 ? cur + 1 : 0, n};
}

inline void drawPageChrome(inkcell::Surface& surface, inkcell::Rect page, const ShellModel& model,
                           const PageChrome& c) {
    using namespace inkcell;
    if (page.w <= 0 || page.h < 2) return;
    auto barBg = theme::panel_2();
    surface.fill({page.x, page.y, page.w, 2}, " ", barBg);
    auto onBar = [barBg](Style st) { return st.with_bg(barBg.bg); };

    // Right hand: ring position + context chip (`ctrl-j/k`) and status.
    std::string ring;
    const auto pos = manifestRingPos(model);
    if (pos.second > 1 && pos.first > 0)
        ring = std::to_string(pos.first) + "/" + std::to_string(pos.second) + " ctrl-j/k";
    const int ringW = ring.empty() ? 0 : static_cast<int>(inkcell::text::display_width(ring));
    const int statW = c.status.empty() ? 0 : static_cast<int>(inkcell::text::display_width(c.status));
    int rightW = statW + (ringW ? ringW + (statW ? 3 : 0) : 0);
    if (rightW > 0) rightW += 2;

    int x = page.x;
    surface.text({x, page.y}, "LEVIATHAN", onBar(theme::cyan()));
    x += static_cast<int>(inkcell::text::display_width("LEVIATHAN"));
    if (x + 5 < page.right()) {
        surface.text({x, page.y}, "  ·  ", onBar(theme::dim()));
        x += 5;
    }
    if (!c.kind.empty()) {
        surface.text({x, page.y}, c.kind,
                     onBar(theme::kindAccent(chromeLower(c.kind), true)));
        x += static_cast<int>(inkcell::text::display_width(c.kind));
    }
    if (!c.name.empty() && x + 5 < page.right()) {
        surface.text({x, page.y}, "  ·  ", onBar(theme::dim()));
        x += 5;
        const int avail = std::max(4, page.right() - rightW - x);
        surface.text({x, page.y}, inkcell::text::truncate(c.name, avail),
                     onBar(theme::bright()));
    }
    if (rightW > 0) {
        int rx = std::max(page.x + 10, page.right() - rightW + 2);
        if (statW > 0) {
            rx = std::max(page.x + 10, page.right() - 2 - statW);
            surface.text({rx, page.y},
                         inkcell::text::truncate(c.status, page.w - (rx - page.x)),
                         onBar(c.statusSt));
            if (ringW > 0)
                rx = std::max(page.x + 10, rx - 3 - ringW);
        }
        if (ringW > 0)
            surface.text({rx, page.y}, inkcell::text::truncate(ring, ringW + 1),
                         onBar(theme::dim()));
    }
    if (!c.sub.empty())
        surface.text({page.x, page.y + 1}, inkcell::text::truncate(c.sub, page.w),
                     onBar(theme::dim()));
}

// Shared kind-page browser: lists the active agent's owned instances of one
// manifest kind (Workflows / Tools / Relics / Feeds). Enter opens the instance;
// backspace in the detail page returns here.
inline void drawKindListPage(inkcell::Surface& surface, inkcell::Rect page, ShellModel& model,
                             const std::string& kind, const std::string& title) {
    using namespace inkcell;
    PageChrome pc;
    pc.kind = title;
    pc.name = title;
    pc.sub = model.agentName.empty() ? "owned by active agent"
                                     : "owned by " + model.agentName;
    drawPageChrome(surface, page, model, pc);
    int y = page.y + 3;
    const auto& items = model.kindPageItems(kind);
    if (items.empty()) {
        surface.text({page.x, y}, "no " + kind + " manifests owned", theme::amber());
        return;
    }
    int sel = model.pageKindIndex;
    if (sel < 0 || sel >= static_cast<int>(items.size()))
        sel = static_cast<int>(items.size()) - 1;
    model.pageKindIndex = sel;
    const int visible = std::max(1, page.bottom() - y);
    int start = 0;
    if (static_cast<int>(items.size()) > visible)
        start = std::max(0, std::min(sel - visible / 3,
                                     static_cast<int>(items.size()) - visible));
    for (int i = start; i < static_cast<int>(items.size()) && y < page.bottom(); ++i) {
        const auto& it = items[static_cast<size_t>(i)];
        const bool selected = (i == sel);
        if (selected)
            surface.fill({page.x, y, page.w, 1}, " ", theme::panel_3());
        surface.text({page.x + 1, y}, selected ? "\u25b8" : " ",
                     selected ? theme::amber() : theme::dim());
        surface.text({page.x + 3, y}, inkcell::text::truncate(it.name, std::max(8, page.w - 12)),
                     selected ? theme::bright() : theme::text());
        if (selected && page.w > 40) {
            std::string tail = "\u21b5 open";
            int tw = inkcell::text::display_width(tail);
            surface.text({page.right() - tw - 1, y}, tail, theme::green_soft());
        }
        ++y;
    }
    if (start > 0)
        surface.text({page.right() - 2, page.y + 3}, "\u2191", theme::dim());
    if (start + visible < static_cast<int>(items.size()))
        surface.text({page.right() - 2, page.bottom() - 1}, "\u2193", theme::dim());
}

}  // namespace leviathan::ui::components
