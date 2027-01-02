#pragma once
// The list a card opens when it can do more than one thing: "." on any card,
// a right click, and Enter where Settings > CARDS says to ask.

#include <algorithm>
#include <string>
#include <vector>

#include "inkcell/key.hpp"
#include "inkcell/surface.hpp"
#include "src/ui/model/card_actions.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::chat {

struct CardMenuState {
    bool open = false;
    cards::Card card;
    std::string title;
    std::vector<cards::Action> items;
    int cursor = 0;
    inkcell::Rect box{};  // written by draw
};

inline void openCardMenu(CardMenuState& m, cards::Card card, const std::string& first) {
    m = CardMenuState{};
    m.items = cards::actionsFor(card);
    for (size_t i = 0; i < m.items.size(); ++i)
        if (m.items[i].id == first) m.cursor = static_cast<int>(i);
    m.title = card.tool.empty() ? "This block" : card.tool == "!" ? "Your command" : card.tool;
    if (card.failed) m.title += ", failed";
    m.card = std::move(card);
    m.open = !m.items.empty();
}

// The action picked, or "" while it is still open or was closed.
inline std::string handleCardMenuKey(CardMenuState& m, const inkcell::KeyEvent& ev) {
    using inkcell::KeyCode;
    const int n = static_cast<int>(m.items.size());
    const char ch = ev.code == KeyCode::Character && !ev.ctrl() && !ev.alt() ? ev.ch : 0;
    if (ev.code == KeyCode::ArrowDown || ch == 'j' || ev.code == KeyCode::Tab) m.cursor = (m.cursor + 1) % n;
    else if (ev.code == KeyCode::ArrowUp || ch == 'k' || ev.code == KeyCode::BackTab) m.cursor = (m.cursor + n - 1) % n;
    else if (ev.code == KeyCode::Enter) {
        m.open = false;
        return m.items[static_cast<size_t>(m.cursor)].id;
    } else if (ev.code == KeyCode::Escape || ev.code == KeyCode::Backspace || ch == 'q') m.open = false;
    else
        for (const auto& a : m.items)
            if (ch == a.key) {
                m.open = false;
                return a.id;
            }
    return {};
}

inline std::string handleCardMenuMouse(CardMenuState& m, const inkcell::KeyEvent& ev) {
    const int n = static_cast<int>(m.items.size());
    if (ev.mouse_button == inkcell::MouseButton::WheelDown) m.cursor = (m.cursor + 1) % n;
    if (ev.mouse_button == inkcell::MouseButton::WheelUp) m.cursor = (m.cursor + n - 1) % n;
    if (!ev.mouse_press || ev.mouse_button != inkcell::MouseButton::Left) return {};
    const int i = ev.mouse_y - m.box.y - 1;
    const bool in = ev.mouse_x >= m.box.x && ev.mouse_x < m.box.right();
    if (in && ev.mouse_y == m.box.y) return {};
    m.open = false;
    return in && i >= 0 && i < n ? m.items[static_cast<size_t>(i)].id : std::string();
}

// Near `anchorY`, the row of the card it belongs to, and always whole.
inline void drawCardMenu(inkcell::Surface& s, inkcell::Rect page, CardMenuState& m, int anchorY) {
    if (!m.open) return;
    const int n = static_cast<int>(m.items.size());
    int titleW = 0, whatW = 0;
    for (const auto& a : m.items) {
        titleW = std::max(titleW, inkcell::text::display_width(a.title));
        whatW = std::max(whatW, std::min(48, inkcell::text::display_width(a.what.substr(0, a.what.find('\n')))));
    }
    const int w = std::min(page.w - 2, std::max(inkcell::text::display_width(m.title) + 5,
                                                7 + titleW + (whatW ? whatW + 3 : 0)));
    const int h = n + 1;
    const int y = std::max(page.y, std::min(anchorY + 1, page.bottom() - h));
    m.box = {page.x + std::min(4, page.w - w), y, w, h};
    auto solid = s.scoped_compositing(false, 255);
    theme::recede(s, page, .45f);
    s.fill(m.box, " ", theme::panel_2());
    s.fill({m.box.x, y, w, 1}, " ", theme::panel_3());
    for (int i = 0; i < h; ++i)
        s.text({m.box.x, y + i}, "▌", theme::cyan_soft().with_bg(i ? theme::panel_2().bg : theme::panel_3().bg));
    auto head = (m.card.failed ? theme::red() : theme::bright()).with_bg(theme::panel_3().bg);
    head.bold = true;
    s.text({m.box.x + 2, y}, inkcell::text::truncate(m.title, w - 3), head);
    for (int i = 0; i < n; ++i) {
        const auto& a = m.items[static_cast<size_t>(i)];
        const bool on = i == m.cursor;
        const auto bg = on ? theme::panel_3().bg : theme::panel_2().bg;
        const int ry = y + 1 + i;
        if (on) s.fill({m.box.x + 1, ry, w - 1, 1}, " ", theme::panel_3());
        s.text({m.box.x + 2, ry}, std::string(1, a.key), theme::cyan().with_bg(bg));
        auto st = (on ? theme::bright() : theme::text()).with_bg(bg);
        st.bold = on;
        s.text({m.box.x + 5, ry}, inkcell::text::truncate(a.title, w - 6), st);
        const int x = m.box.x + 5 + titleW + 3;
        if (!a.what.empty() && x < m.box.right() - 4)
            s.text({x, ry}, inkcell::text::truncate(a.what.substr(0, a.what.find('\n')), m.box.right() - x - 1),
                   theme::dim().with_bg(bg));
    }
}

}  // namespace leviathan::ui::chat
