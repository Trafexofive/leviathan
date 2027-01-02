#pragma once
// /login in the chat: the page to open, its code, and what came of it.

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "inkcell/key.hpp"
#include "inkcell/surface.hpp"
#include "src/auth/auth_login.hpp"
#include "src/ui/components/help_sheet.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::chat {

enum class LoginDo { None, Open, Copy, Use, Again, Close };

struct LoginPanel {
    struct Row {
        LoginDo what;
        char key;
        std::string title;
    };
    std::unique_ptr<auth::Login> run;
    auth::Progress now;
    bool inUse = false;   // this chat is on that provider already
    bool opened = false;  // a browser came up here
    bool copied = false;
    int cursor = 0;
    int64_t left = 0;     // seconds, as drawn
    inkcell::Rect box{};  // written by draw
    int firstRow = 0;

    bool open() const { return run != nullptr; }

    std::vector<Row> rows() const {
        using Stage = auth::Progress::Stage;
        std::vector<Row> r;
        if (now.stage == Stage::Waiting) {
            r.push_back({LoginDo::Copy, 'y', copied ? "Copied" : "Copy the address"});
            r.push_back({LoginDo::Open, 'o', opened ? "Open it here again" : "Open it here"});
        }
        if (now.stage == Stage::Done && !inUse)
            r.push_back({LoginDo::Use, 'u', "Use " + run->provider().model + " in this chat"});
        if (now.stage == Stage::Failed) r.push_back({LoginDo::Again, 'r', "Try again"});
        const bool over = now.stage == Stage::Done || now.stage == Stage::Failed;
        r.push_back({LoginDo::Close, 'q', over ? "Close" : "Cancel"});
        return r;
    }
};

inline void startLogin(LoginPanel& p, const auth::Provider& who, bool inUse, std::function<void()> wake) {
    p = LoginPanel{};
    p.inUse = inUse;
    p.run = std::make_unique<auth::Login>(who, std::move(wake));
}

// Takes over what the sign-in reached. True when there is something new to draw.
inline bool tickLogin(LoginPanel& p) {
    if (!p.run) return false;
    using Stage = auth::Progress::Stage;
    const auto was = p.now.stage;
    const std::string note = p.now.note;
    p.now = p.run->progress();
    const int64_t left = p.now.stage == Stage::Waiting ? std::max<int64_t>(0, p.now.deadline - auth::now()) : 0;
    const bool fresh = p.now.stage != was || p.now.note != note || left != p.left;
    p.left = left;
    if (p.now.stage != was) {
        p.cursor = 0;
        if (p.now.stage == Stage::Waiting) p.opened = auth::openPage(p.now.url);
    }
    return fresh;
}

inline LoginDo loginKey(LoginPanel& p, const inkcell::KeyEvent& ev) {
    using inkcell::KeyCode;
    const auto rows = p.rows();
    const int n = static_cast<int>(rows.size());
    p.cursor = std::min(p.cursor, n - 1);
    const char ch = ev.code == KeyCode::Character && !ev.ctrl() && !ev.alt() ? ev.ch : 0;
    if (ev.code == KeyCode::ArrowDown || ch == 'j' || ev.code == KeyCode::Tab) p.cursor = (p.cursor + 1) % n;
    else if (ev.code == KeyCode::ArrowUp || ch == 'k' || ev.code == KeyCode::BackTab) p.cursor = (p.cursor + n - 1) % n;
    else if (ev.code == KeyCode::Enter) return rows[static_cast<size_t>(p.cursor)].what;
    else if (ev.code == KeyCode::Escape) return LoginDo::Close;
    else
        for (const auto& r : rows)
            if (ch == r.key) return r.what;
    return LoginDo::None;
}

inline LoginDo loginMouse(LoginPanel& p, const inkcell::KeyEvent& ev) {
    if (!ev.mouse_press || ev.mouse_button != inkcell::MouseButton::Left) return LoginDo::None;
    const auto rows = p.rows();
    const int i = ev.mouse_y - p.firstRow;
    const bool in = ev.mouse_x >= p.box.x && ev.mouse_x < p.box.right();
    if (!in || i < 0 || i >= static_cast<int>(rows.size())) return LoginDo::None;
    p.cursor = i;
    return rows[static_cast<size_t>(i)].what;
}

inline components::HelpSheet loginHelp(const LoginPanel& p) {
    components::HelpSheet h;
    h.title = "Sign in";
    h.about = "to " + p.run->provider().label;
    for (const auto& r : p.rows())
        h.key(r.what == LoginDo::Close ? "Esc / q" : std::string(1, r.key), r.title);
    return h.key("j / k", "Move").key("Enter", "Do it");
}

inline void drawLoginPanel(inkcell::Surface& s, inkcell::Rect page, LoginPanel& p) {
    if (!p.run) return;
    using Stage = auth::Progress::Stage;
    const std::string who = p.run->provider().label;
    const int w = std::min(page.w - 2, 76), in = w - 4;
    if (in < 12) return;
    struct Line {
        std::string text;
        inkcell::Style style;
    };
    std::vector<Line> body;
    // Words wrap; an address is cut by the cell, so a click or a copy by hand
    // still gets all of it.
    const auto say = [&](std::string t, inkcell::Style st) {
        while (static_cast<int>(t.size()) > in) {
            size_t at = t.rfind(' ', static_cast<size_t>(in));
            const bool word = at != std::string::npos && at > 0;
            if (!word) at = static_cast<size_t>(in);
            while (!word && at > 1 && (t[at] & 0xC0) == 0x80) --at;
            body.push_back({t.substr(0, at), st});
            t.erase(0, at + (word ? 1 : 0));
        }
        body.push_back({t, st});
    };
    auto strong = theme::bright();
    strong.bold = true;
    switch (p.now.stage) {
        case Stage::Starting: say("Asking " + who + " for a code…", theme::text()); break;
        case Stage::Waiting: {
            say(p.opened ? "Your browser has the page. Any other device works too:" : "Open this page on any device and say yes there:", theme::text());
            say(p.now.url, theme::cyan());
            body.push_back({"", theme::text()});
            char left[16];
            std::snprintf(left, sizeof left, "%d:%02d", static_cast<int>(p.left / 60), static_cast<int>(p.left % 60));
            body.push_back({"It shows the code " + p.now.code, strong});
            say("Waiting for your yes, " + std::string(left) + " left", theme::dim());
            if (!p.now.note.empty()) say(p.now.note + ", still trying", theme::amber());
            break;
        }
        case Stage::Done:
            say("Signed in" + (p.now.account.who.empty() ? std::string() : " as " + p.now.account.who) + ". It renews itself.", strong);
            if (!p.now.warning.empty()) say(p.now.warning, theme::amber());
            break;
        case Stage::Failed: say("Not signed in: " + p.now.error, theme::red()); break;
    }
    const auto rows = p.rows();
    const int n = static_cast<int>(rows.size()), lines = static_cast<int>(body.size());
    const int h = std::min(page.h, 1 + lines + 1 + n);
    p.box = {page.x + (page.w - w) / 2, page.y + std::max(0, (page.h - h) / 2), w, h};
    p.firstRow = p.box.bottom() - n;
    auto solid = s.scoped_compositing(false, 255);
    theme::recede(s, page, .45f);
    s.fill(p.box, " ", theme::panel_2());
    s.fill({p.box.x, p.box.y, w, 1}, " ", theme::panel_3());
    for (int i = 0; i < h; ++i)
        s.text({p.box.x, p.box.y + i}, "▌", theme::cyan_soft().with_bg(i ? theme::panel_2().bg : theme::panel_3().bg));
    s.text({p.box.x + 2, p.box.y}, "Sign in to " + who, strong.with_bg(theme::panel_3().bg));
    for (int i = 0; i < lines && p.box.y + 1 + i < p.firstRow; ++i)
        s.text({p.box.x + 2, p.box.y + 1 + i}, body[static_cast<size_t>(i)].text,
               body[static_cast<size_t>(i)].style.with_bg(theme::panel_2().bg));
    for (int i = 0; i < n; ++i) {
        const auto& r = rows[static_cast<size_t>(i)];
        const bool on = i == std::min(p.cursor, n - 1);
        const auto bg = on ? theme::panel_3().bg : theme::panel_2().bg;
        const int y = p.firstRow + i;
        if (on) s.fill({p.box.x + 1, y, w - 1, 1}, " ", theme::panel_3());
        s.text({p.box.x + 2, y}, std::string(1, r.key), theme::cyan().with_bg(bg));
        auto st = (on ? theme::bright() : theme::text()).with_bg(bg);
        st.bold = on;
        s.text({p.box.x + 5, y}, r.title, st);
    }
}

// /logout tells the provider too, which may take a while: not on the draw path.
struct LogoutJob {
    std::atomic<bool> ready{false};
    std::string said;
};
inline std::shared_ptr<LogoutJob> startLogout(const std::string& provider, std::function<void()> wake) {
    auto job = std::make_shared<LogoutJob>();
    std::thread([job, provider, wake = std::move(wake)] {
        auth::signOut(provider, job->said);
        job->ready.store(true, std::memory_order_release);
        if (wake) wake();
    }).detach();
    return job;
}

}  // namespace leviathan::ui::chat
