#pragma once
// Ctrl-O, Agent: the running agent at a glance. Facts in groups, laid into as
// many columns as fit, the context as a gauge, the last steps the protocol saw.

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "inkcell/surface.hpp"
#include "inkcell/text.hpp"
#include "src/ui/theme/ink.hpp"

namespace leviathan::ui::chat {

struct FactGroup {
    std::string title;
    std::vector<std::pair<std::string, std::string>> facts;  // a fact with no name is a line of its own
    float gauge = -1.f;                                      // 0..1 draws a bar under the title
    std::vector<float> marks;                                // where something happens on that bar
};

struct FactLine {
    enum Kind : uint8_t { Gap, Head, Bar, Fact, More, Words } kind = Gap;
    std::string key, text;
    const FactGroup* group = nullptr;
};

template <class Wrap>
inline std::vector<FactLine> factLines(const FactGroup& g, int w, Wrap wrap) {
    std::vector<FactLine> out;
    out.push_back({FactLine::Head, "", g.title, &g});
    if (g.gauge >= 0) out.push_back({FactLine::Bar, "", "", &g});
    int kw = 0;
    for (const auto& f : g.facts) kw = std::max(kw, inkcell::text::display_width(f.first));
    kw = std::min(kw, std::max(8, w / 3));
    for (const auto& f : g.facts) {
        if (f.first.empty()) {
            for (const auto& l : wrap(f.second, w)) out.push_back({FactLine::Words, "", l, &g});
            continue;
        }
        bool first = true;
        for (const auto& l : wrap(f.second.empty() ? "none" : f.second, std::max(8, w - kw - 2))) {
            out.push_back({first ? FactLine::Fact : FactLine::More, first ? f.first : "", l, &g});
            first = false;
        }
    }
    return out;
}

// Returns how far it can scroll.
template <class Wrap>
inline int drawFacts(inkcell::Surface& s, inkcell::Rect r, const std::vector<FactGroup>& groups, int& scroll, Wrap wrap) {
    if (r.w < 12 || r.h < 1) return 0;
    if (groups.empty()) {
        theme::inkFit(s, r.x, r.y, r.w, "No agent is loaded", theme::dim());
        return 0;
    }
    const int cols = std::max(1, std::min(3, (r.w + 4) / 52)), cw = (r.w + 4) / cols - 4;
    std::vector<std::vector<FactLine>> col(static_cast<size_t>(cols));
    for (const auto& g : groups) {  // each group goes where there is most room
        auto& to = *std::min_element(col.begin(), col.end(), [](const auto& a, const auto& b) { return a.size() < b.size(); });
        if (!to.empty()) to.push_back({});
        for (auto& l : factLines(g, cw, wrap)) to.push_back(std::move(l));
    }
    int tall = 0;
    for (const auto& c : col) tall = std::max(tall, static_cast<int>(c.size()));
    const int most = std::max(0, tall - r.h);
    scroll = std::max(0, std::min(scroll, most));
    for (int c = 0; c < cols; ++c) {
        const int x = r.x + c * (cw + 4);
        for (int i = 0; i < r.h; ++i) {
            const size_t k = static_cast<size_t>(i + scroll);
            if (k >= col[static_cast<size_t>(c)].size()) break;
            const auto& l = col[static_cast<size_t>(c)][k];
            const int y = r.y + i;
            int kw = 0;
            if (l.group)
                for (const auto& f : l.group->facts) kw = std::max(kw, inkcell::text::display_width(f.first));
            kw = std::min(kw, std::max(8, cw / 3));
            switch (l.kind) {
                case FactLine::Head: theme::inkFit(s, x, y, cw, l.text, theme::amber_soft()); break;
                case FactLine::Bar: {
                    const float f = l.group->gauge;
                    const auto on = f >= .85f ? theme::red() : f >= .6f ? theme::amber() : theme::cyan();
                    for (int b = 0; b < cw; ++b) {
                        auto st = theme::dim();
                        const float part = std::max(0.f, std::min(1.f, f * static_cast<float>(cw) - static_cast<float>(b)));
                        st.fg = theme::mix(theme::panel_3().bg, on.fg, b == 0 && f > 0 ? std::max(.5f, part) : part);
                        for (const float m : l.group->marks)
                            if (m > 0 && m < 1 && static_cast<int>(m * static_cast<float>(cw)) == b) st.fg = theme::amber().fg;
                        theme::ink(s, {x + b, y}, "━", st);
                    }
                    break;
                }
                case FactLine::Fact: theme::inkFit(s, x, y, kw, l.key, theme::dim()); [[fallthrough]];
                case FactLine::More: theme::inkFit(s, x + kw + 2, y, cw - kw - 2, l.text, theme::text()); break;
                case FactLine::Words: theme::inkFit(s, x, y, cw, l.text, theme::muted()); break;
                default: break;
            }
        }
    }
    if (most > 0) {
        const int len = std::max(1, r.h * r.h / tall), pos = scroll * (r.h - len) / most;
        for (int i = 0; i < len; ++i) theme::ink(s, {r.right(), r.y + pos + i}, "▐", theme::dim());
    }
    return most;
}

}  // namespace leviathan::ui::chat
