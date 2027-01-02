#pragma once
// Settings on screen. Sections on the left, rows in the middle with their
// controls in one column right after the label, and, where there is room, what
// the selected row is about and what it will look like. page.hpp holds the state.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "inkcell/text.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "src/ui/chat/foot_line.hpp"
#include "src/ui/components/help_sheet.hpp"
#include "src/ui/settings/layout.hpp"
#include "src/ui/settings/page.hpp"
#include "src/ui/theme/fx.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/ui/theme/motion.hpp"

namespace leviathan::ui::settings {

// ── Lines of the middle column ────────────────────────────────────────────

struct Line {
    enum Kind { Gap, Head, Row } kind = Row;
    std::string text;
    size_t item = 0;
    int row = -1;  // index among the rows
};

inline std::vector<Line> lines(const Page& p) {
    std::vector<Line> out;
    std::string head;
    int n = 0;
    const bool found = !p.query().empty();
    for (const size_t i : p.rows()) {
        const auto& it = p.items()[i];
        const std::string g = found ? it.section : Page::group(it);
        if (g != head) {
            if (!out.empty()) out.push_back({Line::Gap, "", 0, -1});
            if (!g.empty()) out.push_back({Line::Head, g, 0, -1});
            head = g;
        }
        out.push_back({Line::Row, "", i, n++});
    }
    return out;
}

// ── Controls ──────────────────────────────────────────────────────────────

struct Pen {
    inkcell::Surface& s;
    float t = 1.f;  // fades in with the section
    int put(int x, int y, int maxW, const std::string& str, inkcell::Style st) {
        if (maxW < 1 || y < 0 || y >= s.height() || x >= s.width()) return x;
        st.fg = theme::mix(s.cell({x, y}).style.bg, st.fg, t);
        return theme::inkFit(s, x, y, maxW, str, st);
    }
    void tint(inkcell::Rect r, inkcell::Color c, float amount) {
        for (int y = std::max(0, r.y); y < std::min(s.height(), r.bottom()); ++y)
            for (int x = std::max(0, r.x); x < std::min(s.width(), r.right()); ++x) {
                auto st = s.cell({x, y}).style;
                st.bg = theme::mix(st.bg, c, amount * t);
                s.restyle({x, y}, st);
            }
    }
};

inline int optionWidth(const Item& it) {
    int w = 0;
    for (const auto& o : it.options) w += inkcell::text::display_width(o) + 2;
    return w;
}
inline int indexOf(const Item& it, const Value& v) {
    const std::string s = v.as_string();
    for (size_t i = 0; i < it.options.size(); ++i)
        if (it.options[i] == s) return static_cast<int>(i);
    return 0;
}

inline std::string shownNumber(const Item& it) {
    char b[48];
    std::snprintf(b, sizeof b, "%.*f", it.precision, it.value.as_float());
    return b;
}

// t: how far the last change has travelled, 1 when it has arrived.
inline void drawControl(Pen& pen, int x, int y, int w, const Page& p, const Item& it, bool on, float t) {
    using theme::mix;
    if (w < 4) return;
    const bool live = it.is_enabled();
    const Value& from = p.moved().key == it.key ? p.moved().from : it.value;
    if (it.kind == Kind::Bool) {
        // A track with a knob that slides along it, and the word.
        const bool v = it.value.as_bool(), was = from.as_bool();
        const float k = (was ? 1.f : 0.f) + ((v ? 1.f : 0.f) - (was ? 1.f : 0.f)) * t;
        auto track = theme::dim(), knob = theme::text();
        track.fg = mix(mix(theme::panel_3().bg, theme::dim().fg, .5f), theme::cyan().fg, live ? k : k * .3f);
        knob.fg = live ? mix(theme::muted().fg, theme::bright().fg, k) : theme::dim().fg;
        for (int i = 0; i < 4; ++i) pen.put(x + 1 + i, y, 1, "━", track);
        pen.put(x + 1 + static_cast<int>(std::lround(k * 3.f)), y, 1, "●", knob);
        pen.put(x + 7, y, w - 7, v ? "on" : "off", live && v ? theme::text() : theme::dim());
        return;
    }
    if (it.kind == Kind::Enum) {
        const int n = static_cast<int>(it.options.size());
        if (optionWidth(it) <= w && n <= 6) {  // all of them, with a light under the chosen one
            std::vector<int> xs, ws;
            int cx = x;
            for (const auto& o : it.options) {
                xs.push_back(cx);
                ws.push_back(inkcell::text::display_width(o) + 2);
                cx += ws.back();
            }
            const auto a = static_cast<size_t>(indexOf(it, from)), b = static_cast<size_t>(indexOf(it, it.value));
            auto between = [&](int f, int g) { return static_cast<int>(std::lround(static_cast<float>(f) + static_cast<float>(g - f) * t)); };
            if (live) pen.tint({between(xs[a], xs[b]), y, between(ws[a], ws[b]), 1}, theme::cyan().fg, on ? .36f : .13f);
            for (int i = 0; i < n; ++i) {
                const auto k = static_cast<size_t>(i);
                pen.put(xs[k] + 1, y, ws[k], it.options[k], k == b ? (live ? theme::bright() : theme::muted()) : theme::dim());
            }
        } else {
            const int at = indexOf(it, it.value);
            const std::string count = std::to_string(at + 1) + " of " + std::to_string(n);
            const int end = pen.put(x + 1, y, w - 12, it.value.as_string(), live ? (on ? theme::bright() : theme::text()) : theme::dim());
            pen.put(end + 2, y, x + w - end - 2, count, theme::dim());
        }
        return;
    }
    if (it.kind == Kind::Float) {
        if (on && p.mode() == Mode::Edit) {
            // falls through to the text field below
        } else {
            const int bw = std::min(20, w - 16);
            const float lo = static_cast<float>(it.min_f), hi = static_cast<float>(it.max_f);
            auto frac = [&](const Value& v) { return motion::clamp01((static_cast<float>(v.as_float()) - lo) / std::max(1e-6f, hi - lo)); };
            const float f = frac(from) + (frac(it.value) - frac(from)) * t;
            for (int i = 0; i < bw; ++i) {
                const float part = motion::clamp01(f * static_cast<float>(bw) - static_cast<float>(i));
                auto st = theme::dim();
                st.fg = mix(theme::panel_3().bg, theme::cyan().fg, part);
                pen.put(x + 1 + i, y, 1, "━", st);
            }
            const bool none = it.value.as_float() <= 0 && it.key.rfind("engine.max_cost", 0) == 0;  // a cap of 0 is no cap
            pen.put(x + std::max(0, bw) + 3, y, w - bw - 3, none ? "no limit" : shownNumber(it) + (it.unit.empty() ? "" : " " + it.unit),
                    on ? theme::bright() : theme::text());
            return;
        }
    }
    if (on && p.mode() == Mode::Edit && (it.kind == Kind::Path || it.kind == Kind::Float)) {
        pen.tint({x, y, w, 1}, theme::cyan().fg, .16f);
        // Keep the cursor in view on values longer than the field.
        const std::string head = p.editText().substr(0, static_cast<size_t>(p.editCursor())), tail = p.editText().substr(static_cast<size_t>(p.editCursor()));
        std::string h = head;
        while (inkcell::text::display_width(h) > w - 4 && !h.empty()) {
            size_t cut = 1;
            while (cut < h.size() && (static_cast<unsigned char>(h[cut]) & 0xC0) == 0x80) ++cut;
            h.erase(0, cut);
        }
        const int cx = pen.put(x + 1, y, w - 2, h, theme::bright());
        pen.put(cx, y, x + w - 1 - cx, tail, theme::bright());
        pen.tint({cx, y, 1, 1}, theme::bright().fg, .75f);
        return;
    }
    if (it.kind == Kind::Action) {
        const bool armed = p.armed(it);
        const std::string label = armed ? "Enter again to " + it.action_label : it.action_label;
        const int lw = std::min(w, inkcell::text::display_width(label) + 2);
        pen.tint({x, y, lw, 1}, armed ? theme::amber().fg : theme::cyan().fg, on ? .34f : .16f);
        pen.put(x + 1, y, lw - 2, label, on ? theme::bright() : theme::text());
        return;
    }
    const std::string v = it.kind == Kind::Info && it.info_getter ? it.info_getter() : it.value.as_string();
    pen.put(x + 1, y, w - 1, v.empty() ? "not set" : v, v.empty() ? theme::dim() : it.kind == Kind::Info ? theme::muted() : live ? theme::text() : theme::dim());
}

// ── Previews: what the row changes, drawn by the code that draws it ───────

inline chat::ChatFooterModel sampleFooter() {
    chat::ChatFooterModel f;
    f.agentName = "default", f.provider = "nvidia", f.model = "a model", f.manifestStem = "default";
    f.ctxMaxTokens = 128000, f.ctxUsedTokens = 41000, f.compactArmTokens = 90000, f.trimArmTokens = 70000;
    f.running = true, f.phaseKey = "act", f.phaseDetail = "running make test", f.turnElapsedMs = 23400;
    f.iterCurrent = 3, f.iterMax = 40, f.turnCount = 2, f.historyUsed = 14, f.historyMax = 200, f.totalTokens = 58000;
    f.promptTokens = 41000, f.cachedTokens = 30000, f.runtimeMode = "normal", f.sessionId = "sample";
    return f;
}

// Draws into r, returns the rows it used. 0: this row has no picture.
inline int drawPreview(Pen& pen, inkcell::Rect r, const Page& p, const Item& it) {
    auto& s = pen.s;
    const std::string& k = it.key;
    if (r.w < 20 || r.h < 3) return 0;
    if (k == "look.theme") {
        const std::pair<const char*, inkcell::Style> tone[] = {
            {"Bright", theme::bright()}, {"Text", theme::text()}, {"Muted", theme::muted()}, {"Dim", theme::dim()},
            {"Accent", theme::cyan()}, {"Live", theme::green()}, {"Warning", theme::amber()}, {"Error", theme::red()}, {"Thought", theme::violet()}};
        int i = 0;
        for (const auto& c : tone) {
            const int x = r.x + (i % 2) * (r.w / 2), y = r.y + i / 2;
            if (y >= r.bottom()) break;
            pen.tint({x, y, 3, 1}, c.second.fg, 1.f);
            pen.put(x + 5, y, r.w / 2 - 6, c.first, c.second);
            ++i;
        }
        return (i + 1) / 2;
    }
    if (k.rfind("chat.footer", 0) == 0 && r.h >= 3) {
        auto f = sampleFooter();
        f.nowMs = motion::now();
        const Item *style = p.find("chat.footer_style"), *det = p.find("chat.footer_details"), *den = p.find("chat.footer_density"),
                   *pane = p.find("chat.footer_pane");
        f.line = !style || style->value.as_string() != "Panel";
        f.details = det && det->value.as_bool();
        const Item* others = p.find("chat.footer_others");
        f.othersLive = others && others->value.as_bool() ? 2 : 0;
        f.footerDensity = den ? indexOf(*den, den->value) : 0;
        f.pane = static_cast<chat::ChatFooterPane>(pane ? indexOf(*pane, pane->value) : 0);
        motion::keepAlive(120);
        const inkcell::Rect box{r.x, r.y, r.w, 1};
        pen.tint(box, theme::panel_3().bg, .8f);
        pen.put(box.x + 2, box.y, box.w - 4, "Steer the running turn", theme::dim());
        if (f.line) {
            chat::drawContextRail(s, {r.x, r.y + 1, r.w, 1}, f, motion::level() > 0);
            const int h = chat::footLineHeight(f, r.h - 2, r.w);
            chat::drawFootLine(s, {r.x, r.y + 2, r.w, h}, f);
            return h + 2;
        }
        const int h = std::min(r.h - 1, f.footerDensity == 1 ? 2 : f.footerDensity == 2 ? 5 : 3);
        chat::drawChatFooter(s, {r.x, r.y + 1, r.w, h}, f);
        return h + 1;
    }
    if (k.rfind("fx.", 0) == 0) {  // the effect itself, over and over
        if (motion::level() == 0 || !it.value.as_bool()) return 0;
        const int64_t now = motion::now();
        const int cycle = 2400, at = static_cast<int>(now % cycle);
        motion::keepAlive(120);
        if (k == "fx.ripples") {
            static int64_t last = 0;
            const inkcell::Color tone[] = {theme::green().fg, theme::cyan().fg, theme::amber().fg, theme::red().fg};
            const char* when[] = {"You send something", "The turn ends", "The agent asks", "The turn fails"};
            const int i = static_cast<int>(now / cycle % 4);
            if (now / cycle != last) {
                last = now / cycle;
                fx::ripple((static_cast<float>(r.x) + 1.f) / static_cast<float>(s.width()), (static_cast<float>(r.y) + .5f) / static_cast<float>(s.height()), tone[i]);
            }
            auto st = theme::text();
            st.fg = tone[i];
            pen.put(r.x, r.y, r.w, "● ", st);
            pen.put(r.x + 2, r.y, r.w - 2, when[i], theme::muted());
            return 1;
        }
        if (k == "fx.decoding") {
            pen.put(r.x, r.y, r.w, fx::decode("Sessions", at, motion::ms(260)), theme::bright());
            return 1;
        }
        if (k == "fx.fresh_text") {
            const std::string all = "The wait is in the health probe, not in Docker. It sleeps a full second between tries.";
            const std::string now_ = all.substr(0, std::min(all.size(), static_cast<size_t>(at) * all.size() / 1700));
            int y = r.y;
            for (const auto& l : chat::wrapWordsLossless(now_, r.w)) pen.put(r.x, y++, r.w, l, theme::text());
            fx::freshTail(s, {r.x, r.y, r.w, std::max(1, y - r.y)}, theme::cyan().fg, at < 1700 ? 1.f : 1.f - motion::clamp01(static_cast<float>(at - 1700) / 420.f));
            return std::max(1, y - r.y);
        }
        // A bar, or a page, that goes down a list and comes back.
        static const char* row[] = {"relic cold start", "port the squeezer", "sqlite vs lmdb", "review the refactor", "nginx 502"};
        static const int stop[] = {0, 1, 2, 4, 3, 1};
        const int step = static_cast<int>(now / 700 % 6);
        if (k == "fx.gliding_bar") {
            static fx::Bar bar;
            for (int i = 0; i < 5; ++i) {
                if (i == stop[step]) bar.draw(s, {r.x, r.y + i, std::min(r.w, 30), 1}, {r.x, r.y, r.w, 5}, .15f);
                pen.put(r.x + 2, r.y + i, r.w - 2, row[i], i == stop[step] ? theme::bright() : theme::muted());
            }
            return 5;
        }
        if (k == "fx.fading_pages") {
            const float t = motion::easeOut(motion::clamp01(static_cast<float>(at) / static_cast<float>(motion::ms(200))));
            for (int i = 0; i < 5; ++i) pen.put(r.x + 2, r.y + i, r.w - 2, row[(i + now / cycle) % 5], theme::muted());
            fx::comeUp(s, {r.x, r.y, r.w, 5}, t);
            return 5;
        }
        static motion::Glide page;
        const int top = fx::scrolled(page, stop[step] * 4, 10);
        for (int i = 0; i < 5; ++i) pen.put(r.x, r.y + i, r.w, std::to_string(top + i + 1) + "  " + row[(top + i) % 5], theme::muted());
        return 5;
    }
    const bool route = k == "look.route_anim", overlay = k == "overlay.anim";
    if (k == "motion.level" || route || overlay || k == "palette.animate") {
        // A chip that makes the trip again and again, at the speed you picked.
        const std::string v = it.value.as_string();
        int dur = motion::ms(280);
        if (route) dur = v == "Off" ? 0 : motion::ms(v == "Smooth" ? 320 : 160);
        if (overlay) dur = v == "Off" ? 0 : motion::ms(v == "Fast" ? 120 : v == "Slow" ? 600 : 300);
        if (k == "palette.animate") dur = it.value.as_bool() ? motion::ms(240) : 0;
        const int64_t now = motion::now(), leg = now / 1100;
        const float t = dur > 0 ? motion::easeOut(static_cast<float>(now % 1100) / static_cast<float>(dur)) : 1.f;
        const float a = leg % 2 ? t : 1.f - t;
        motion::keepAlive(1100);
        pen.tint({r.x, r.y, r.w, 1}, theme::panel_3().bg, .6f);
        pen.tint({r.x + static_cast<int>(std::lround(a * static_cast<float>(r.w - 8))), r.y, 8, 1}, theme::cyan().fg, .6f);
        pen.put(r.x, r.y + 2, r.w, dur > 0 ? std::to_string(dur) + " ms" : "no movement", theme::dim());
        return 3;
    }
    if (k == "chat.pad_x" || k == "chat.pad_y") {
        const Item *px = p.find("chat.pad_x"), *py = p.find("chat.pad_y");
        const int x = px ? indexOf(*px, px->value) : 0, y = py ? indexOf(*py, py->value) : 0, h = std::min(r.h, 9);
        pen.tint({r.x, r.y, r.w, h}, theme::panel_3().bg, .7f);
        const inkcell::Rect in{r.x + x, r.y + y, r.w - 2 * x, h - 2 * y};
        pen.tint(in, theme::cyan().fg, .14f);
        for (int i = 0; i < in.h; ++i) pen.put(in.x + 1, in.y + i, in.w - 2, i == 0 ? "The chat starts here" : i == in.h - 1 ? "and ends here" : "", theme::muted());
        return h;
    }
    return 0;
}

// ── About the selected row ────────────────────────────────────────────────

inline std::string shownValue(const Item& it, const Value& v) {
    if (it.kind == Kind::Bool) return v.as_bool() ? "on" : "off";
    const std::string s = v.as_string();
    return s.empty() ? "not set" : s;
}

struct Options {
    bool about = true, keys = false, defaults = true;
    // Draws a picture of a row at the top of the rectangle; returns the rows it used, 0 for none.
    std::function<int(inkcell::Surface&, inkcell::Rect, const Item&)> picture;
};

inline void drawAbout(Pen& pen, const Layout& L, const Page& p, const Item& it, const Options& o) {
    const bool keys = o.keys, defaults = o.defaults;
    const inkcell::Rect r = L.about;
    if (r.h < 1) return;
    auto wrap = [](const std::string& s, int w) { return chat::wrapWordsLossless(s, std::max(8, std::min(w, 72))); };
    std::string facts;
    if (!it.is_enabled()) facts = it.key.rfind("look.field", 0) == 0 || it.key == "look.shader" || it.key == "look.see_through" ? "Needs the background on" : "Not in use right now";
    else if (Page::changed(it) && defaults) facts = "Was " + shownValue(it, it.default_value) + " on a fresh install";
    else if (Page::hasDefault(it) && defaults) facts = "As on a fresh install";
    if (!L.side) {
        int y = r.y;
        for (const auto& l : wrap(it.description, r.w)) {
            if (y >= r.bottom()) break;
            pen.put(r.x, y++, r.w, l, theme::muted());
        }
        if (y < r.bottom()) {
            int x = pen.put(r.x, y, r.w, facts, theme::dim());
            if (keys) pen.put(x + (facts.empty() ? 0 : 3), y, r.right() - x - 3, it.key, theme::dim());
        }
        return;
    }
    int y = r.y;
    pen.put(r.x, y, r.w, it.label, theme::bright());
    y += 2;
    for (const auto& l : wrap(it.description, r.w)) {
        if (y >= r.bottom()) return;
        pen.put(r.x, y++, r.w, l, theme::muted());
    }
    if (!facts.empty() && ++y < r.bottom()) pen.put(r.x, y++, r.w, facts, Page::changed(it) ? theme::amber_soft() : theme::dim());
    if (keys && y < r.bottom()) pen.put(r.x, y++, r.w, it.key, theme::dim());
    if (++y >= r.bottom()) return;
    inkcell::Rect left{r.x, y, r.w, r.bottom() - y};
    if (it.key == "look.theme") {  // the colours by name, then in use
        const int used = drawPreview(pen, left, p, it) + 1;
        left = {left.x, left.y + used, left.w, left.h - used};
        if (o.picture) o.picture(pen.s, left, it);
        return;
    }
    if (!o.picture || !o.picture(pen.s, left, it)) drawPreview(pen, left, p, it);
}

// ── The page ──────────────────────────────────────────────────────────────

inline void draw(inkcell::Surface& s, inkcell::Rect frame, const Page& p, ViewState& v, const Options& o) {
    const Layout L = solve(frame, o.about);
    const auto secs = p.sections();
    const int cur = std::max(0, std::min(p.sectionIndex(), static_cast<int>(secs.size()) - 1));
    Pen still{s};
    const bool found = p.searching();

    // Sections
    if (L.nav.h > 0) {
        const bool typing = p.mode() == Mode::Search;
        still.tint(L.find, theme::panel_3().bg, typing ? 1.f : .55f);
        const std::string q = p.query();
        const int cx = still.put(L.find.x + 1, L.find.y, L.find.w - 3, q.empty() && !typing ? "Search" : q, q.empty() && !typing ? theme::dim() : theme::bright());
        if (typing) still.tint({cx, L.find.y, 1, 1}, theme::bright().fg, .75f);
        const int top = std::max(0, std::min(cur - L.nav.h / 2, static_cast<int>(secs.size()) - L.nav.h));
        fx::on(fx::GlidingBar) ? v.nav.to(static_cast<float>(cur - top), motion::ms(160)) : v.nav.jump(static_cast<float>(cur - top));
        if (!found) {
            const float at = v.nav.at();
            for (int i = 0; i < L.nav.h; ++i) {
                const float c = 1.f - std::min(1.f, std::fabs(static_cast<float>(i) - at));
                if (c > 0) theme::lift(s, {L.nav.x, L.nav.y + i, L.nav.w, 1}, c, p.onSections() ? .24f : .11f);
            }
        }
        for (int i = 0; i < L.nav.h && i + top < static_cast<int>(secs.size()); ++i) {
            const auto& name = secs[static_cast<size_t>(i + top)];
            const bool on = i + top == cur && !found;
            still.put(L.nav.x + 1, L.nav.y + i, L.nav.w - 5, name, on ? theme::bright() : found ? theme::dim() : theme::muted());
            const int n = p.changedIn(name);
            if (n && o.defaults) theme::inkRight(s, L.nav.right() - 1, L.nav.y + i, std::to_string(n), theme::amber_soft());
        }
    } else if (L.tabs.w > 0) {
        if (found) {
            const int cx = still.put(L.tabs.x + 1, L.tabs.y, L.tabs.w - 2, p.query(), theme::bright());
            if (p.mode() == Mode::Search) still.tint({cx, L.tabs.y, 1, 1}, theme::bright().fg, .75f);
        } else {
            // Start far enough left that the current one and its neighbour show.
            int first = cur;
            for (int w = 0; first > 0; --first) {
                w += inkcell::text::display_width(secs[static_cast<size_t>(first - 1)]) + 3;
                if (w > L.tabs.w / 2) break;
            }
            int x = L.tabs.x;
            for (size_t i = static_cast<size_t>(first); i < secs.size(); ++i) {
                const int w = inkcell::text::display_width(secs[i]) + 2;
                if (x + w > L.tabs.right()) break;
                const bool on = static_cast<int>(i) == cur;
                if (on) theme::lift(s, {x, L.tabs.y, w, 1}, 1.f, p.onSections() ? .24f : .13f);
                still.put(x + 1, L.tabs.y, w - 2, secs[i], on ? theme::bright() : theme::dim());
                x += w + 1;
            }
        }
    }

    // Rows
    const auto ls = lines(p);
    const inkcell::Rect r = L.rows;
    if (ls.empty()) {
        still.put(r.x, r.y, r.w, "Nothing matches \"" + p.query() + "\"", theme::dim());
        return;
    }
    const int total = static_cast<int>(ls.size());
    int at = 0;
    for (int i = 0; i < total; ++i)
        if (ls[static_cast<size_t>(i)].row == p.cursor()) at = i;
    const std::string shown = found ? "/" + p.query() : secs.empty() ? "" : secs[static_cast<size_t>(cur)];
    const bool fresh = shown != v.shown;
    if (fresh) v.scroll = 0, v.shown = shown;
    const int margin = std::min(2, r.h / 4);
    v.scroll = std::max(at + margin - r.h + 1, std::min(v.scroll, at - margin));
    v.scroll = std::max(0, std::min(v.scroll, total - r.h));
    const float want = static_cast<float>(at - v.scroll);
    if (fresh || !fx::on(fx::GlidingBar)) v.bar.jump(want);
    else v.bar.to(want, motion::ms(110));

    const int labelW = std::min(26, std::max(10, r.w * 2 / 5));
    const bool active = !p.onSections();
    if (active)
        for (int i = 0; i < r.h; ++i) {
            const float c = 1.f - std::min(1.f, std::fabs(static_cast<float>(i) - v.bar.at()));
            if (c > 0) theme::lift(s, {r.x, r.y + i, r.w, 1}, c, .15f);
        }
    const Item* sel = p.selected();
    const float change = motion::since(p.moved().at, motion::ms(160));
    for (int i = 0; i < r.h && i + v.scroll < total; ++i) {
        const auto& ln = ls[static_cast<size_t>(i + v.scroll)];
        if (ln.kind == Line::Gap) continue;
        Pen pen{s, found ? 1.f : motion::since(p.sectionAt(), motion::ms(170), motion::ms(std::min(i, 12) * 7))};
        const int y = r.y + i, dx = static_cast<int>(std::lround((1.f - pen.t) * 4.f)), x = r.x + dx;
        if (ln.kind == Line::Head) {
            pen.put(x + 2, y, r.w - 2, ln.text, theme::amber_soft());
            continue;
        }
        const Item& it = p.items()[ln.item];
        const bool on = active && &it == sel;
        if (o.defaults && Page::changed(it)) pen.put(x, y, 1, "•", theme::amber_soft());
        pen.put(x + 2, y, labelW - 2, it.label, !it.is_enabled() ? theme::dim() : on ? theme::bright() : theme::text());
        drawControl(pen, x + labelW + 1, y, r.w - labelW - 2 - dx, p, it, on, change);
    }
    if (total > r.h) {  // how much there is, and where you are
        const int len = std::max(1, r.h * r.h / total), pos = v.scroll * (r.h - len) / std::max(1, total - r.h);
        for (int i = 0; i < len; ++i) still.put(r.right(), r.y + pos + i, 1, "▐", theme::dim());
    }
    if (sel) drawAbout(still, L, p, *sel, o);

    // The list a long choice opens: on top of the rows, each value live as you pass it.
    if (p.mode() == Mode::Pick && sel) {
        const int n = static_cast<int>(sel->options.size());
        int w = 12;
        for (const auto& op : sel->options) w = std::max(w, inkcell::text::display_width(op) + 6);
        w = std::min(w, std::max(8, r.w - labelW));
        const int h = std::min({n, r.h, 14}), row = r.y + at - v.scroll;
        const int y0 = std::max(r.y, std::min(row - std::min(p.pickIndex(), h / 2), r.bottom() - h)), x0 = r.x + labelW + 1;
        components::frost(s, {x0, y0, w, h}, theme::panel_3().bg, .94f);
        const int top = std::max(0, std::min(p.pickIndex() - h / 2, n - h));
        for (int i = 0; i < h; ++i) {
            const int k = i + top;
            const bool on = k == p.pickIndex();
            if (on) still.tint({x0, y0 + i, w, 1}, theme::cyan().fg, .3f);
            still.put(x0 + 2, y0 + i, w - 4, sel->options[static_cast<size_t>(k)], on ? theme::bright() : theme::muted());
        }
        if (n > h) still.put(x0 + w - 1, y0 + top * (h - 1) / std::max(1, n - h), 1, "▐", theme::dim());
    }
}

}  // namespace leviathan::ui::settings
