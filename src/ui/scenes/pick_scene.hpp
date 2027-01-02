#pragma once
// A page that asks for one thing out of a list, before there is a session: the
// provider, its model, the session to resume. It is an app of its own that ends
// with the pick. Like every page it stands on the field and keeps its keys on
// the "?" sheet.

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

#include "inkcell/app.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "src/ui/components/help_sheet.hpp"
#include "src/ui/model/pick_list.hpp"
#include "src/ui/model/ui_prefs.hpp"
#include "src/ui/theme/fx.hpp"
#include "src/ui/theme/glass.hpp"

namespace leviathan::ui::scenes {

class PickScene final : public inkcell::Scene {
   public:
    PickScene(const PickList& list, int& picked) : list_(list), picked_(picked) {
        find();
        sel_ = std::max(0, std::min(list_.start, static_cast<int>(shown_.size()) - 1));
    }
    std::string name() const override { return "Pick"; }
    void on_enter() override { motion::arrive(); openedAt_ = motion::now(); }

    bool on_key(const inkcell::KeyEvent& e) override {
        using inkcell::KeyCode;
        const bool plain = e.code == KeyCode::Character && !e.ctrl() && !e.alt();
        if (e.code == KeyCode::CtrlC || e.code == KeyCode::CtrlD) return leave(-1);
        if (help_) {
            const auto k = components::helpKey(e);
            if (k != components::HelpKey::Scrolled) help_ = false;
            if (k != components::HelpKey::CloseAndAct) return true;
        }
        if (typing_) {
            if (e.code == KeyCode::Escape) query_.clear(), typing_ = false, find();
            else if (e.code == KeyCode::Backspace) {
                if (query_.empty()) typing_ = false;
                else {
                    while (!query_.empty() && (static_cast<unsigned char>(query_.back()) & 0xC0) == 0x80) query_.pop_back();
                    query_.pop_back();
                    find();
                }
            } else if (e.code == KeyCode::Enter) {
                typing_ = false;
                if (shown_.size() == 1) return choose();
            } else if (plain && !e.text.empty()) query_ += e.text, find();
            else if (plain) query_ += e.ch, find();
            else if (e.code == KeyCode::ArrowDown || e.code == KeyCode::ArrowUp) step(e.code == KeyCode::ArrowDown ? 1 : -1);
            return true;
        }
        if (e.code == KeyCode::Enter) return choose();
        if (e.code == KeyCode::Escape && !query_.empty()) { query_.clear(); find(); return true; }
        if (e.code == KeyCode::Escape || (plain && (e.ch == 'q' || e.ch == 'Q'))) return leave(-1);
        const int last = static_cast<int>(shown_.size()) - 1;
        if (e.code == KeyCode::ArrowDown || (plain && e.ch == 'j')) step(1);
        else if (e.code == KeyCode::ArrowUp || (plain && e.ch == 'k')) step(-1);
        else if (e.code == KeyCode::PageDown || (plain && e.ch == 'd')) sel_ = std::min(last, sel_ + page_);
        else if (e.code == KeyCode::PageUp || (plain && e.ch == 'u')) sel_ = std::max(0, sel_ - page_);
        else if (e.code == KeyCode::Home || (plain && e.ch == 'g')) sel_ = 0;
        else if (e.code == KeyCode::End || (plain && e.ch == 'G')) sel_ = last;
        else if (plain && e.ch >= '1' && e.ch <= '9' && e.ch - '1' <= last) sel_ = e.ch - '1';
        else if (plain && e.ch == '/') typing_ = true;
        else if ((plain && e.ch == '?') || (e.code == KeyCode::Function && e.function == 1)) {
            help_ = true, helpAt_ = motion::now();
            components::helpState().scroll = 0;
            motion::keepAlive(std::max(motion::ms(uiPrefShadow().overlayAnimMs), motion::ms(240)));
        }
        sel_ = std::max(0, sel_);
        return true;
    }

    bool on_mouse(const inkcell::KeyEvent& e) override {
        using inkcell::MouseButton;
        if (e.mouse_button == MouseButton::WheelUp || e.mouse_button == MouseButton::WheelDown) {
            const int last = static_cast<int>(shown_.size()) - 1;
            sel_ = std::max(0, std::min(last, sel_ + (e.mouse_button == MouseButton::WheelUp ? -1 : 1)));
            return true;
        }
        if (!e.mouse_press) return false;
        if (help_) { help_ = false; return true; }
        const int row = e.mouse_y - body_.y + top_;
        if (e.mouse_y < body_.y || e.mouse_y >= body_.bottom() || row >= static_cast<int>(shown_.size())) return false;
        if (row == sel_) return choose();  // a second click takes it
        sel_ = row;
        return true;
    }

    void draw(inkcell::Surface& s) const override {
        theme::stage(s);
        const auto page = s.bounds();
        // One column, as wide as its rows need, standing where the eye lands.
        int nameW = 0, aboutW = 0, asideW = 0;
        for (const auto& r : list_.rows) {
            nameW = std::max(nameW, inkcell::text::display_width(r.name));
            aboutW = std::max(aboutW, inkcell::text::display_width(r.about));
            asideW = std::max(asideW, inkcell::text::display_width(r.aside));
        }
        const int room = std::max(1, page.w - 4);
        const int w = std::min(room, std::max({56, nameW + aboutW + asideW + 10, inkcell::text::display_width(list_.title + list_.about) + 4}));
        const int total = static_cast<int>(list_.rows.size());
        const int h = std::min(std::max(1, page.h - 5), total);
        const int x = page.x + (page.w - w) / 2;
        const int y = page.y + std::max(1, (page.h - h - 2) * 2 / 5);
        body_ = {x, y + 2, w, h};
        page_ = std::max(1, h - 1);

        int lim = x + w - 1;
        const int count = static_cast<int>(shown_.size());
        if (typing_ || !query_.empty() || total > h)
            lim = theme::inkRight(s, lim, y, query_.empty() ? std::to_string(total) : std::to_string(count) + " of " + std::to_string(total),
                                  theme::dim(), x + 8) - 2;
        const int tx = theme::inkFit(s, x + 1, y, lim - x - 1, fx::decode(list_.title, motion::now() - openedAt_, motion::ms(260)), theme::bright()) + 2;
        const bool finding = typing_ || !query_.empty();
        theme::inkFit(s, tx, y, lim - tx, finding ? "/" + query_ + (typing_ ? "█" : "") : list_.about, finding ? theme::text() : theme::muted());

        if (sel_ < top_) top_ = sel_;
        if (sel_ >= top_ + h) top_ = sel_ - h + 1;
        top_ = std::max(0, std::min(top_, count - h));
        if (!count) theme::inkFit(s, x + 1, body_.y, w - 2, "Nothing matches", theme::dim());
        else fx::listBar().draw(s, {x, body_.y + sel_ - top_, w, 1}, body_, .13f);
        // Names take what they need, but never so much that nothing else shows.
        const int nameCol = std::min(nameW, std::max(12, (w - asideW - 6) * (aboutW ? 3 : 5) / 5));
        for (int i = 0; i < h && top_ + i < count; ++i) {
            const auto& r = list_.rows[static_cast<size_t>(shown_[static_cast<size_t>(top_ + i)])];
            const bool on = top_ + i == sel_;
            const int ry = body_.y + i;
            int right = x + w - 1;
            if (!r.aside.empty()) right = theme::inkRight(s, right, ry, r.aside, on ? theme::muted() : theme::dim(), x + nameCol + 3) - 2;
            theme::inkFit(s, x + 1, ry, std::min(nameCol, right - x - 1), r.name, on ? theme::bright() : theme::text());
            if (!r.about.empty()) theme::inkFit(s, x + nameCol + 4, ry, right - x - nameCol - 4, r.about, on ? theme::text() : theme::dim());
        }
        fx::comeUp(s, {x, y, w, h + 2}, fx::arrived());
        if (help_) chat::drawHelpOverlay(s, page, sheet(), motion::now() - helpAt_);
    }

    components::HelpSheet sheet() const {
        components::HelpSheet h;
        h.title = list_.title;
        h.about = list_.about;
        h.group("The list")
            .key("Enter", "Take it")
            .key("j / k", "Down and up", "the arrows too")
            .key("d / u", "A page down and up", "PageDown and PageUp too")
            .key("g / G", "First and last")
            .key("1 / 9", "Straight to one of the first nine");
        h.group("Finding")
            .key("/", "Type part of a name", "Esc clears it");
        h.group("Leaving")
            .key("Esc / q", "Leave without picking")
            .key("?", "These keys");
        return h;
    }

   private:
    void step(int by) {
        const int n = static_cast<int>(shown_.size());
        if (n) sel_ = (sel_ + by + n) % n;
    }
    bool choose() { return shown_.empty() ? true : leave(shown_[static_cast<size_t>(sel_)]); }
    bool leave(int with) {
        picked_ = with;
        if (engine()) engine()->quit();
        return true;
    }
    void find() {
        auto low = [](std::string v) {
            for (auto& c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return v;
        };
        shown_.clear();
        const auto q = low(query_);
        for (size_t i = 0; i < list_.rows.size(); ++i) {
            const auto& r = list_.rows[i];
            if (q.empty() || low(r.name + " " + r.about + " " + r.aside).find(q) != std::string::npos) shown_.push_back(static_cast<int>(i));
        }
        sel_ = top_ = 0;
    }

    const PickList& list_;
    int& picked_;
    std::vector<int> shown_;
    std::string query_;
    bool typing_ = false, help_ = false;
    int64_t openedAt_ = 0, helpAt_ = 0;
    int sel_ = 0;
    mutable int top_ = 0, page_ = 10;
    mutable inkcell::Rect body_{};
};

// Shows the list and waits. The row picked, or -1.
inline int runPicker(const PickList& list) {
    if (list.rows.empty()) return -1;
    loadUiPrefs();
    int picked = -1;
    inkcell::App app;
    app.tick_ms(33).scene<PickScene>("pick", list, picked).initial_scene("pick");
    app.engine().input_poll_ms(16).skip_idle_draw(true).on_tick([&app](inkcell::Tick t) {
        static uint64_t last = 0;
        const bool field = gfx::fieldEnabled() && gfx::fieldAnimated() &&
                           t.now_ms - last >= static_cast<uint64_t>(std::max(16, gfx::fieldAnimIntervalMs()));
        if (field) last = t.now_ms;
        if (field || motion::alive()) app.engine().clock().mark();
    });
    app.run("pick");
    return picked;
}

}  // namespace leviathan::ui::scenes
