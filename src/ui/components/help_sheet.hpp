#pragma once
// The "?" sheet: every key that works right now, for whatever is highlighted.
//
// It is the only place keys are written down (pages carry no legends), so it
// must hold all of them: rows flow into as many columns as the window has room
// for, and whatever still does not fit scrolls. Keys stay live while it is up:
// the movement keys scroll, Esc / ? / q close, anything else closes the sheet
// and does its job.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "inkcell/key.hpp"
#include "inkcell/command.hpp"
#include "inkcell/surface.hpp"
#include "inkcell/text.hpp"
#include "src/ui/theme/fx.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::components {

struct HelpRow { std::string key, title, desc; };
struct HelpGroup { std::string name; std::vector<HelpRow> rows; };
struct HelpSheet {
    std::string title;  // the thing the keys act on
    std::string about;  // what it is, in a few words
    std::vector<HelpGroup> groups;

    HelpSheet& group(std::string name) {
        groups.push_back({std::move(name), {}});
        return *this;
    }
    HelpSheet& key(std::string k, std::string t, std::string d = "") {
        if (groups.empty()) group("");
        groups.back().rows.push_back({std::move(k), std::move(t), std::move(d)});
        return *this;
    }
};

// Registries written for the old sheet: THIS VIEW first, GLOBAL last.
inline HelpSheet helpFromRegistry(const inkcell::CommandRegistry& reg, std::string title) {
    HelpSheet s;
    s.title = std::move(title);
    for (const auto& c : reg.all()) {
        if (!c.visible || !c.enabled) continue;
        const std::string name = c.category == "THIS VIEW" ? "Here" : c.category == "GLOBAL" ? "Anywhere" : c.category;
        HelpGroup* g = nullptr;
        for (auto& have : s.groups) if (have.name == name) g = &have;
        if (!g) { s.group(name); g = &s.groups.back(); }
        g->rows.push_back({c.default_key, c.title, c.description});
    }
    if (s.groups.size() == 1) s.groups[0].name.clear();
    return s;
}

// The single keys behind a row's key text: "Ctrl-J / K" is Ctrl-J and Ctrl-K,
// "g g / G" is g then g, or G.
inline std::vector<std::string> helpKeys(const std::string& text) {
    std::vector<std::string> out;
    std::string mod;
    for (size_t at = 0; at <= text.size();) {
        const size_t cut = text.size() > 1 ? std::min(text.find(" / ", at), text.size()) : text.size();
        const std::string part = text.substr(at, cut - at);
        at = cut + 3;
        for (size_t i = 0; i < part.size();) {
            const size_t sp = std::min(part.find(' ', i), part.size());
            std::string k = part.substr(i, sp - i);
            i = sp + 1;
            const size_t dash = k.rfind('-');
            if (dash != std::string::npos && dash > 0 && dash + 1 < k.size() && k.size() > 3 && k[1] != '-') mod = k.substr(0, dash + 1);
            else if (!mod.empty() && k.size() == 1) k = mod + k;
            if (!k.empty() && std::find(out.begin(), out.end(), k) == out.end()) out.push_back(k);
        }
    }
    return out;
}

// Rows that promise the same key for two different things.
inline std::vector<std::string> helpClashes(const HelpSheet& s) {
    std::vector<std::pair<std::string, std::string>> seen;
    std::vector<std::string> bad;
    for (const auto& g : s.groups)
        for (const auto& r : g.rows)
            for (const auto& k : helpKeys(r.key)) {
                for (const auto& [key, title] : seen)
                    if (key == k) bad.push_back(k + ": " + title + " and " + r.title);
                seen.emplace_back(k, r.title);
            }
    return bad;
}

struct HelpState { int scroll = 0, maxScroll = 0, view = 0; };
inline HelpState& helpState() { static HelpState s; return s; }

enum class HelpKey { Scrolled, Close, CloseAndAct };
inline HelpKey helpKey(const inkcell::KeyEvent& e) {
    using inkcell::KeyCode;
    auto& s = helpState();
    const bool plain = e.code == KeyCode::Character && !e.ctrl() && !e.alt();
    const int page = std::max(1, s.view - 2);
    int by = 0;
    if (e.code == KeyCode::ArrowDown || (plain && e.ch == 'j')) by = 1;
    else if (e.code == KeyCode::ArrowUp || (plain && e.ch == 'k')) by = -1;
    else if (e.code == KeyCode::PageDown || (plain && e.ch == ' ')) by = page;
    else if (e.code == KeyCode::PageUp) by = -page;
    else if (e.code == KeyCode::Home) by = -100000;
    else if (e.code == KeyCode::End) by = 100000;
    if (by) {
        s.scroll = std::max(0, std::min(s.maxScroll, s.scroll + by));
        return HelpKey::Scrolled;
    }
    const bool close = e.code == KeyCode::Escape || (plain && (e.ch == '?' || e.ch == 'q')) ||
                       (e.code == KeyCode::Function && e.function == 1);
    return close ? HelpKey::Close : HelpKey::CloseAndAct;
}

// ── Layout ──────────────────────────────────────────────────────────────

struct HelpLine {
    enum Kind { Blank, Head, Key, More } kind = Blank;
    std::string key, title, desc;
};
struct HelpLayout {
    inkcell::Rect sheet{}, body{};
    bool under = false;  // descriptions on their own line
    int cols = 1, colW = 0, keyW = 0, titleW = 0, rows = 0, maxScroll = 0;
    std::vector<std::vector<HelpLine>> col;
};

inline std::vector<std::string> helpWrap(const std::string& s, int w) {
    std::vector<std::string> out;
    std::string line;
    size_t i = 0;
    while (i < s.size()) {
        const size_t sp = std::min(s.find(' ', i), s.size());
        const std::string word = s.substr(i, sp - i);
        i = sp + 1;
        if (word.empty()) continue;
        if (!line.empty() && inkcell::text::display_width(line) + 1 + inkcell::text::display_width(word) > w) {
            out.push_back(line);
            line.clear();
        }
        line += (line.empty() ? "" : " ") + word;
    }
    if (!line.empty()) out.push_back(line);
    for (auto& l : out) l = inkcell::text::truncate(l, std::max(1, w));
    return out;
}

// style: 0 rises from the bottom edge, 1 floats in the middle, 2 whole screen.
inline HelpLayout solveHelp(inkcell::Rect page, const HelpSheet& s, int style) {
    HelpLayout L;
    if (page.w < 20 || page.h < 6) return L;
    int keyW = 1, titleW = 1;
    int lone = 0, descNat = 0;  // widest title with the line to itself; widest description
    for (const auto& g : s.groups)
        for (const auto& r : g.rows) {
            const int tw = inkcell::text::display_width(r.title);
            keyW = std::max(keyW, inkcell::text::display_width(r.key));
            lone = std::max(lone, tw);
            if (r.desc.empty()) continue;
            titleW = std::max(titleW, tw);
            descNat = std::max(descNat, inkcell::text::display_width(r.desc));
        }
    L.keyW = std::min(keyW, 16);
    L.titleW = std::min(titleW, 22);
    const int padX = 3, gap = 4;
    const int roomW = style == 2 ? page.w : page.w - (page.w >= 64 ? 6 : 2);
    const int roomH = (style == 2 ? page.h : page.h - (page.h >= 20 ? 4 : 1)) - 4;

    auto build = [&](int cols) {
        HelpLayout t = L;
        t.cols = cols;
        const int natural = t.keyW + 2 + std::max(lone, descNat ? t.titleW + 2 + std::min(descNat, 40) : 0);
        t.colW = std::min(natural, (roomW - 2 * padX - gap * (cols - 1)) / cols);
        const int descX = t.keyW + 2 + t.titleW + 2;
        const bool under = t.colW - descX < std::min(18, descNat);  // no room beside: description goes below
        const int descW = std::max(6, under ? t.colW - t.keyW - 2 : t.colW - descX);
        std::vector<HelpLine> all;
        for (const auto& g : s.groups) {
            if (g.rows.empty()) continue;
            if (!all.empty()) all.push_back({});
            if (!g.name.empty()) all.push_back({HelpLine::Head, "", g.name, ""});
            for (const auto& r : g.rows) {
                auto d = helpWrap(r.desc, descW);
                HelpLine first{HelpLine::Key, r.key, r.title, ""};
                size_t k = 0;
                if (!under && !d.empty()) first.desc = d[k++];
                all.push_back(first);
                for (; k < d.size(); ++k) all.push_back({HelpLine::More, "", "", d[k]});
            }
        }
        const int n = static_cast<int>(all.size());
        t.under = under;
        // Cut between groups when that costs little height, else where a row
        // starts; a heading never ends a column.
        const int even = std::max(1, (n + cols - 1) / cols);
        for (int pass = 0; pass < 2; ++pass)
        for (int h = even; h <= (pass == 0 ? even + 4 + even / 3 : n + 1); ++h) {
            t.col.assign(static_cast<size_t>(cols), {});
            int c = 0;
            bool fits = true;
            for (int i = 0; i < n && fits;) {
                int len = 1;
                if (pass == 0 && all[static_cast<size_t>(i)].kind != HelpLine::Blank)
                    while (i + len < n && all[static_cast<size_t>(i + len)].kind != HelpLine::Blank) ++len;
                while (i + len < n && (all[static_cast<size_t>(i + len)].kind == HelpLine::More ||
                                       all[static_cast<size_t>(i + len - 1)].kind == HelpLine::Head))
                    ++len;
                auto* cur = &t.col[static_cast<size_t>(c)];
                if (static_cast<int>(cur->size()) + len > h && !cur->empty()) {
                    if (++c >= cols) { fits = false; break; }
                    cur = &t.col[static_cast<size_t>(c)];
                }
                if (cur->empty() && all[static_cast<size_t>(i)].kind == HelpLine::Blank) { ++i; continue; }
                for (int k = 0; k < len; ++k) cur->push_back(all[static_cast<size_t>(i + k)]);
                i += len;
            }
            if (fits) { pass = 2; break; }
        }
        for (const auto& c : t.col) t.rows = std::max(t.rows, static_cast<int>(c.size()));
        return t;
    };

    const int most = std::max(1, std::min(4, (roomW - 2 * padX + gap) / (40 + gap)));
    HelpLayout t;
    for (int c = 1; c <= most; ++c) {
        t = build(c);
        // Roughly as tall as it is wide reads better than one long ribbon.
        if (t.rows <= (c < most ? std::min(roomH, std::max(10, roomH * 2 / 3)) : roomH)) break;
    }
    const int view = std::max(1, std::min(roomH, t.rows));
    t.maxScroll = std::max(0, t.rows - view);
    const int w = style == 2 ? page.w
                             : std::min(roomW, std::max({24, t.cols * t.colW + (t.cols - 1) * gap + 2 * padX,
                                                         inkcell::text::display_width(s.title + s.about) + 2 + 2 * padX}));
    const int h = style == 2 ? page.h : view + 4;
    t.sheet = {page.x + (page.w - w) / 2, style == 0 ? page.bottom() - h : page.y + (page.h - h) / 2, w, h};
    t.body = {t.sheet.x + padX, t.sheet.y + 3, w - 2 * padX, view};
    return t;
}

// ── Draw ────────────────────────────────────────────────────────────────

// Frosted glass: the page's own colours show through, its letters do not.
inline void frost(inkcell::Surface& s, inkcell::Rect r, inkcell::Color tint, float amount) {
    for (int y = std::max(0, r.y); y < std::min(s.height(), r.bottom()); ++y)
        for (int x = std::max(0, r.x); x < std::min(s.width(), r.right()); ++x) {
            auto st = theme::text();
            st.bg = theme::mix(s.cell({x, y}).style.bg, tint, amount);
            s.put({x, y}, " ", st);
        }
}

inline void drawHelpSheet(inkcell::Surface& s, inkcell::Rect page, const HelpSheet& sheet, int style,
                          int dim, int animMs, int64_t sinceMs) {
    const HelpLayout L = solveHelp(page, sheet, style);
    auto& st = helpState();
    st.maxScroll = L.maxScroll;
    st.view = L.body.h;
    st.scroll = std::max(0, std::min(st.scroll, L.maxScroll));
    if (L.sheet.w < 1) return;
    const float raw = animMs <= 0 ? 1.f : std::max(0.f, std::min(1.f, static_cast<float>(sinceMs) / static_cast<float>(animMs)));
    const float t = 1.f - std::pow(1.f - raw, 3.f);
    theme::recede(s, page, t * std::min(.9f, .5f + .15f * static_cast<float>(dim)));

    const int drop = style == 2 ? 0 : static_cast<int>(std::lround((1.f - t) * (style == 0 ? 6.f : 2.f)));
    inkcell::Rect r = L.sheet;
    r.y += drop;
    frost(s, r, theme::panel_3().bg, .6f + .33f * t);
    auto fade = [&](inkcell::Style c, int x, int y) {
        c.fg = theme::mix(s.cell({x, y}).style.bg, c.fg, t);
        return c;
    };
    auto put = [&](int x, int y, int maxW, const std::string& str, inkcell::Style c) {
        if (y < 0 || y >= s.height() || maxW < 1) return x;
        return theme::inkFit(s, x, y, maxW, str, fade(c, x, y));
    };
    for (int y = r.y; y < std::min(s.height(), r.bottom()); ++y) put(r.x, y, 1, "▎", theme::cyan_soft());

    const int top = r.y + 1;
    const int tx = put(L.body.x, top, L.body.w, fx::decode(sheet.title.empty() ? "Keys" : sheet.title, sinceMs, motion::ms(240)), theme::bright());
    if (!sheet.about.empty()) put(tx + 2, top, L.body.right() - tx - 2, sheet.about, theme::dim());

    for (size_t c = 0; c < L.col.size(); ++c) {
        const int x = L.body.x + static_cast<int>(c) * (L.colW + 4);
        for (int i = 0; i < L.body.h; ++i) {
            const size_t k = static_cast<size_t>(i + st.scroll);
            if (k >= L.col[c].size()) break;
            const auto& ln = L.col[c][k];
            const int y = L.body.y + drop + i;
            if (ln.kind == HelpLine::Head) {
                put(x, y, L.colW, ln.title, theme::amber_soft());
            } else if (ln.kind == HelpLine::Key) {
                const std::string key = inkcell::text::truncate(ln.key, L.keyW);
                put(x + L.keyW - inkcell::text::display_width(key), y, L.keyW, key, theme::cyan());
                put(x + L.keyW + 2, y, ln.desc.empty() ? L.colW - L.keyW - 2 : std::min(L.titleW, L.colW - L.keyW - 2), ln.title, theme::text());
                if (!ln.desc.empty())
                    put(x + L.keyW + 2 + L.titleW + 2, y, L.colW - L.keyW - L.titleW - 4, ln.desc, theme::dim());
            } else if (ln.kind == HelpLine::More) {
                const int descX = L.keyW + 2 + L.titleW + 2;
                const int dx = L.under ? L.keyW + 2 : descX;
                put(x + dx, y, L.colW - dx, ln.desc, theme::dim());
            }
        }
    }
    if (L.maxScroll > 0) {  // the rail says there is more, and where you are
        const int rows = L.body.h + L.maxScroll, len = std::max(1, L.body.h * L.body.h / rows);
        const int at = st.scroll * (L.body.h - len) / L.maxScroll;
        for (int i = 0; i < len; ++i) put(r.right() - 2, L.body.y + drop + at + i, 1, "▐", theme::muted());
    }
}

}  // namespace leviathan::ui::components
