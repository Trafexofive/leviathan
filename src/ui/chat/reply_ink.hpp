#pragma once
// The agent's answer, drawn as text rather than as a log line.
//
// The transcript stores and wraps raw markdown, so nothing upstream changes
// when this does. At paint time the markers become weight and colour: headings
// lose their hashes, **bold** and `code` lose their fences, fenced blocks sit
// on a lighter slab. Tables are padded into columns once, in the projection
// (alignTables), because that needs every row of the table.

#include <algorithm>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "inkcell/text.hpp"
#include "src/ui/theme/ink.hpp"

namespace leviathan::ui::chat {

namespace reply_detail {
inline bool isTableRow(const std::string& l) {
    const size_t i = l.find_first_not_of(' ');
    return i != std::string::npos && l[i] == '|' && l.find('|', i + 1) != std::string::npos;
}
inline std::vector<std::string> cells(const std::string& l) {
    std::vector<std::string> out;
    std::string cur;
    bool code = false;
    const size_t first = l.find('|');
    for (size_t i = first + 1; i < l.size(); ++i) {
        if (l[i] == '`') code = !code;
        if (l[i] == '\\' && i + 1 < l.size() && l[i + 1] == '|') { cur += '|'; ++i; continue; }
        if (l[i] == '|' && !code) { out.push_back(cur); cur.clear(); continue; }
        cur += l[i];
    }
    if (cur.find_first_not_of(" \r\t") != std::string::npos) out.push_back(cur);
    for (auto& c : out) {
        const size_t a = c.find_first_not_of(" \r\t"), b = c.find_last_not_of(" \r\t");
        c = a == std::string::npos ? "" : c.substr(a, b - a + 1);
    }
    return out;
}
inline bool isRule(const std::vector<std::string>& c) {
    if (c.empty()) return false;
    for (const auto& s : c)
        if (s.empty() || s.find_first_not_of(":-") != std::string::npos || s.find('-') == std::string::npos) return false;
    return true;
}
// Columns a cell takes once its markers are gone.
inline int shownWidth(const std::string& s) {
    int w = inkcell::text::display_width(s);
    for (size_t p = s.find("**"); p != std::string::npos; p = s.find("**", p + 2)) w -= 2;
    w -= static_cast<int>(std::count(s.begin(), s.end(), '`'));
    return std::max(0, w);
}
}  // namespace reply_detail

// Pads GitHub tables into columns: `a │ b` rows under a `──┼──` rule. Text
// outside tables and inside code fences is returned byte for byte.
inline std::string alignTables(const std::string& body) {
    using namespace reply_detail;
    if (body.find('|') == std::string::npos) return body;
    std::vector<std::string> in;
    for (size_t p = 0; p <= body.size();) {
        size_t nl = body.find('\n', p);
        if (nl == std::string::npos) nl = body.size();
        in.push_back(body.substr(p, nl - p));
        p = nl + 1;
    }
    std::string out;
    bool fence = false;
    auto emit = [&](const std::string& l, size_t i) { out += l; if (i + 1 < in.size()) out += '\n'; };
    for (size_t i = 0; i < in.size();) {
        if (in[i].compare(0, 3, "```") == 0) fence = !fence;
        size_t e = i;
        if (!fence) while (e < in.size() && isTableRow(in[e])) ++e;
        // A table is a header plus its rule; anything else with pipes is prose.
        if (e - i < 2 || !isRule(cells(in[i + 1]))) {
            emit(in[i], i);
            ++i;
            continue;
        }
        std::vector<std::vector<std::string>> rows;
        std::vector<int> w;
        for (size_t k = i; k < e; ++k) {
            rows.push_back(cells(in[k]));
            if (k == i + 1) continue;
            for (size_t c = 0; c < rows.back().size(); ++c) {
                if (w.size() <= c) w.push_back(0);
                w[c] = std::max(w[c], shownWidth(rows.back()[c]));
            }
        }
        for (size_t k = 0; k < rows.size(); ++k) {
            std::string l;
            for (size_t c = 0; c < w.size(); ++c) {
                if (k == 1) {
                    if (c) l += "─┼─";
                    for (int d = 0; d < w[c]; ++d) l += "─";
                    continue;
                }
                const std::string cell = c < rows[k].size() ? rows[k][c] : "";
                if (c) l += " │ ";
                l += cell;
                // No-break spaces: the word wrapper folds runs of plain ones.
                if (c + 1 < w.size())
                    for (int d = shownWidth(cell); d < w[c]; ++d) l += "\u00a0";
            }
            emit(l, i + k);
        }
        i = e;
    }
    return out;
}

// Emphasis that a wrap split over two rows. Reset at a blank row.
struct ReplyState {
    bool bold = false, code = false;
};

// One wrapped row of an answer. `line` is the transcript row with its indent,
// of which up to `margin` columns are the page's and not the code's.
inline void paintReplyLine(inkcell::Surface& s, int x, int y, int w, const std::string& line, ReplyState& st, int margin = 4) {
    const size_t ind = line.find_first_not_of(' ');
    if (ind == std::string::npos) { st = {}; return; }
    std::string t = line.substr(ind);
    const int slab = x + std::min(margin, static_cast<int>(ind)), slabW = w - (slab - x) - (margin ? 1 : 0);
    x += static_cast<int>(ind);
    w -= static_cast<int>(ind);
    if (w < 1) return;
    auto starts = [&](const char* p) { return t.rfind(p, 0) == 0; };

    // Fenced block, as the wrapper frames it: ┌─ lang / │ code / └─
    const bool open = starts("┌─"), mid = starts("│ ") || t == "│", close = starts("└─");
    if (open || mid || close) {
        // The wrapper puts a row's own indent before the bar; the slab ignores it.
        theme::lift(s, {slab, y, slabW, 1}, 1.f, .05f);
        if (open) theme::inkRight(s, slab + slabW - 1, y, t.size() > 7 ? t.substr(7) : "", theme::dim(), x);
        if (mid && t.size() > 4) {
            const std::string code = t.substr(4);
            const size_t c0 = code.find_first_not_of(" \t");
            const bool comment = c0 != std::string::npos && (code.compare(c0, 2, "//") == 0 || code[c0] == '#' ||
                                                             code.compare(c0, 2, "--") == 0 || code.compare(c0, 2, "/*") == 0);
            theme::inkFit(s, x + 2, y, w - 2, code, comment ? theme::dim() : theme::text());
        }
        st = {};
        return;
    }
    if (starts("#")) {
        size_t n = t.find_first_not_of('#');
        if (n != std::string::npos && n <= 6 && t[n] == ' ') {
            std::string h = t.substr(n + 1);
            for (size_t p; (p = h.find("**")) != std::string::npos;) h.erase(p, 2);
            h.erase(std::remove(h.begin(), h.end(), '`'), h.end());
            theme::inkFit(s, x, y, w, h, n <= 2 ? theme::bright() : theme::text().with_fg(theme::bright().fg));
            st = {};
            return;
        }
    }
    const bool rule = t.find("─┼─") != std::string::npos || t.find_first_not_of('-') == std::string::npos;
    if (rule && t.size() >= 3) {
        if (t[0] == '-') { t.clear(); for (int i = 0; i < std::min(w, 24); ++i) t += "─"; }
        theme::inkFit(s, x, y, w, t, theme::dim());
        return;
    }
    if (starts("- ") || starts("* ") || starts("+ ")) {
        theme::ink(s, {x, y}, "•", theme::cyan_soft());
        t = t.substr(2); x += 2; w -= 2;
    } else if (starts("> ")) {
        theme::ink(s, {x, y}, "▏", theme::cyan_soft());
        t = t.substr(2); x += 2; w -= 2;
    } else if (const size_t d = t.find_first_not_of("0123456789"); d > 0 && d < 4 && d != std::string::npos &&
               t.compare(d, 2, ". ") == 0) {
        theme::ink(s, {x, y}, t.substr(0, d + 1), theme::cyan_soft());
        x += static_cast<int>(d) + 2; w -= static_cast<int>(d) + 2;
        t = t.substr(d + 2);
    }

    const int end = x + w;
    std::string run;
    auto flush = [&] {
        if (run.empty()) return;
        auto style = theme::text();
        if (st.code) style = theme::cyan_soft().with_fg(theme::mix(theme::cyan().fg, theme::text().fg, .35f));
        else if (st.bold) style = theme::bright();
        // Column rules of an aligned table stay quiet.
        for (size_t p = 0; p < run.size() && x < end;) {
            const size_t bar = st.code ? std::string::npos : run.find("│", p);
            const std::string part = run.substr(p, bar == std::string::npos ? bar : bar - p);
            if (!part.empty()) x = theme::inkFit(s, x, y, end - x, part, style);
            if (bar == std::string::npos) break;
            if (x < end) x = theme::ink(s, {x, y}, "│", theme::dim());
            p = bar + 3;
        }
        run.clear();
    };
    for (size_t i = 0; i < t.size();) {
        if (!st.code && t.compare(i, 2, "**") == 0) { flush(); st.bold = !st.bold; i += 2; continue; }
        if (t[i] == '`') { flush(); st.code = !st.code; ++i; continue; }
        run += t[i++];
    }
    flush();
}

}  // namespace leviathan::ui::chat
