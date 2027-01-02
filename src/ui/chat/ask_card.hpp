// src/ui/chat/ask_card.hpp — the ask_tool card, docked where the composer sits
// so the chat stays readable while the operator answers.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "inkcell/command.hpp"
#include "inkcell/surface.hpp"
#include "src/ui/chat/ask_dialog_model.hpp"
#include "src/ui/chat/chat_blocks.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::chat {

// A run of text in one style; a row is a few of them.
struct AskSpan {
    std::string text;
    inkcell::Style style;
    int hit = -1;  // a button: what a click on it means
};
struct AskRow {
    std::vector<AskSpan> spans;
    bool lit = false;      // full-width selection wash
    bool field = false;    // full-width input wash
    bool focus = false;    // keep this row in view
    int cursorCol = -1;    // draw the text cursor at this column
    int option = -1;       // the option a click here means
};

struct AskLayout {
    AskRow header;
    std::vector<AskRow> context;  // message, notes, earlier answers
    std::vector<AskRow> question;
    std::vector<AskRow> body;     // options, buttons or the input
    AskRow foot;
};

namespace askui {

inline inkcell::Style bg(inkcell::Style s) { return s.with_bg(theme::panel_2().bg); }
inline inkcell::Style accent() {
    const auto p = kindPalette(ChatBlockKind::ToolAsk);
    return bg(theme::bright()).with_fg(theme::color(p.railG, p.railN));
}
inline inkcell::Style title() {
    const auto p = kindPalette(ChatBlockKind::ToolAsk);
    return bg(theme::bright()).with_fg(theme::color(p.headG, p.headN));
}
inline inkcell::Style text() { return bg(theme::text()); }
inline inkcell::Style bright() { return bg(theme::bright()); }
inline inkcell::Style muted() { return bg(theme::muted()); }
inline inkcell::Style faint() { return bg(theme::muted()).with_dim(true); }

inline int width(const std::string& s) { return inkcell::text::display_width(s); }

inline void wrap(std::vector<AskRow>& out, const std::string& s, int w, inkcell::Style st,
                 const std::string& lead = "", inkcell::Style leadStyle = {}) {
    const int lw = width(lead);
    bool first = true;
    for (const auto& para : inkcell::text::split_lines(s)) {
        // Lists and code keep their own lines; only long ones fold.
        for (const auto& r : inkcell::widgets::wrap_layout(para, std::max(4, w - lw))) {
            AskRow row;
            if (lw) row.spans.push_back({first ? lead : std::string(static_cast<size_t>(lw), ' '),
                                         leadStyle});
            row.spans.push_back({para.substr(static_cast<size_t>(r.start),
                                             static_cast<size_t>(r.end - r.start)), st});
            out.push_back(std::move(row));
            first = false;
        }
    }
}

inline std::string clock(int64_t ms) {
    const int64_t s = (ms + 999) / 1000;
    const std::string sec = std::to_string(s % 60);
    return std::to_string(s / 60) + ":" + (sec.size() < 2 ? "0" + sec : sec);
}

inline void optionRows(const DialogState& st, int w, AskLayout& out) {
    const DialogCard& c = *st.current();
    const AskDraft& d = st.draft();
    const auto seen = st.visibleOptions();
    const int typed = static_cast<int>(c.options.size());
    const bool multi = c.type == "multi_choice", rank = c.type == "ranker";

    if (d.filtering || !d.filter.empty()) {
        AskRow row;
        row.field = true;
        row.spans.push_back({"/ ", accent()});
        row.spans.push_back({d.filter, bright()});
        if (d.filtering) row.cursorCol = 2 + width(d.filter);
        out.question.push_back(row);
    }
    // One column for labels when every label and description fits beside it.
    int labelW = 0;
    bool columns = true;
    const int lead = multi ? 6 : rank ? 6 : 5;
    for (const auto& o : c.options) labelW = std::max(labelW, width(o.label));
    for (const auto& o : c.options)
        if (lead + labelW + 3 + width(o.description) > w) columns = false;

    int place = 0;
    for (int i : seen) {
        ++place;
        const bool here = i == d.cursor;
        AskRow row;
        row.lit = here;
        row.focus = here;
        row.option = i;
        row.spans.push_back({here ? "› " : "  ", accent()});
        if (i == typed) {
            row.spans.push_back({multi ? (tools::askTrim(d.text.value).empty() ? "[ ] " : "[x] ")
                                       : "·  ", faint()});
            if (here || !d.text.value.empty()) {
                const int room = std::max(4, w - lead - 1);
                const auto rows = inkcell::widgets::wrap_layout(d.text.value, room);
                const int cur = [&] {
                    int n = 0;
                    for (size_t k = 0; k < rows.size(); ++k)
                        if (rows[k].start <= d.text.cursor) n = static_cast<int>(k);
                    return n;
                }();
                st.inputWidth = room;
                for (size_t k = 0; k < rows.size(); ++k) {
                    AskRow r = k ? AskRow{} : row;
                    if (k) r.lit = r.focus = here, r.option = i, r.spans.push_back({std::string(static_cast<size_t>(lead), ' '), faint()});
                    const std::string part = d.text.value.substr(
                        static_cast<size_t>(rows[k].start), static_cast<size_t>(rows[k].end - rows[k].start));
                    if (d.text.value.empty())
                        r.spans.push_back({"Type your own answer", faint().with_italic(true)});
                    else r.spans.push_back({part, bright()});
                    if (here && static_cast<int>(k) == cur)
                        r.cursorCol = lead + width(d.text.value.substr(
                            static_cast<size_t>(rows[k].start),
                            static_cast<size_t>(std::max(0, std::min(d.text.cursor, rows[k].end) - rows[k].start))));
                    out.body.push_back(std::move(r));
                }
            } else {
                row.spans.push_back({"Something else", muted()});
                out.body.push_back(std::move(row));
            }
            continue;
        }
        const DialogOption& o = c.options[static_cast<size_t>(i)];
        const auto st0 = o.disabled ? faint() : here ? bright() : text();
        if (multi) {
            const bool on = d.checked.count(i) > 0;
            row.spans.push_back({on ? "[x] " : "[ ] ", on ? accent() : faint()});
        } else if (rank) {
            const std::string n = std::to_string(place);
            row.spans.push_back({(here && d.grabbed ? "↕" : " ") + n + (n.size() < 2 ? "  " : " "),
                                 here && d.grabbed ? bg(theme::amber()) : accent()});
        } else {
            row.spans.push_back({i < 9 ? std::to_string(i + 1) + "  " : "   ", faint()});
        }
        const std::string desc = o.disabled ? (o.description.empty() ? "not available"
                                                                     : o.description + ", not available")
                                            : o.description;
        if (columns && lead + labelW + 3 + width(desc) <= w) {
            row.spans.push_back({o.label, st0});
            if (!desc.empty()) {
                row.spans.push_back({std::string(static_cast<size_t>(labelW - width(o.label) + 3), ' '), faint()});
                row.spans.push_back({desc, faint()});
            }
            out.body.push_back(std::move(row));
            continue;
        }
        bool first = true;
        for (const auto& r : inkcell::widgets::wrap_layout(o.label, std::max(4, w - lead))) {
            AskRow line = first ? row : AskRow{};
            if (!first) {
                line.lit = line.focus = here;
                line.option = i;
                line.spans.push_back({std::string(static_cast<size_t>(lead), ' '), faint()});
            }
            line.spans.push_back({o.label.substr(static_cast<size_t>(r.start),
                                                 static_cast<size_t>(r.end - r.start)), st0});
            out.body.push_back(std::move(line));
            first = false;
        }
        if (!desc.empty()) {
            const size_t from = out.body.size();
            wrap(out.body, desc, w, faint(), std::string(static_cast<size_t>(lead), ' '), faint());
            for (size_t k = from; k < out.body.size(); ++k) {
                out.body[k].lit = out.body[k].focus = here;
                out.body[k].option = i;
            }
        }
    }
    if (seen.empty()) out.body.push_back({{{"Nothing matches. Esc clears the filter.", faint()}}});
}

inline void inputRows(const DialogState& st, int w, AskLayout& out) {
    const DialogCard& c = *st.current();
    const AskDraft& d = st.draft();
    std::string shown = d.text.value;
    int cursor = d.text.cursor;
    if (c.type == "secret") {
        shown.clear();
        cursor = 0;
        for (size_t i = 0; i < d.text.value.size();) {
            const size_t n = inkcell::text::utf8_codepoint_len(static_cast<unsigned char>(d.text.value[i]));
            if (static_cast<int>(i) < d.text.cursor) cursor += 3;
            shown += "•";
            i += n;
        }
    }
    const int room = std::max(4, w - 3);
    st.inputWidth = room;
    const auto rows = inkcell::widgets::wrap_layout(shown, room);
    int cur = 0;
    for (size_t k = 0; k < rows.size(); ++k)
        if (rows[k].start <= cursor) cur = static_cast<int>(k);
    for (size_t k = 0; k < rows.size(); ++k) {
        AskRow r;
        r.field = true;
        r.spans.push_back({k ? "  " : "› ", accent()});
        const std::string part = shown.substr(static_cast<size_t>(rows[k].start),
                                              static_cast<size_t>(rows[k].end - rows[k].start));
        if (c.type == "type_confirm") {
            // Right letters light up; the rest of the word waits behind them.
            size_t ok = 0;
            while (ok < part.size() && ok < c.confirmWord.size() && part[ok] == c.confirmWord[ok]) ++ok;
            r.spans.push_back({part.substr(0, ok), bg(theme::green())});
            if (ok < part.size()) r.spans.push_back({part.substr(ok), bg(theme::red())});
            else r.spans.push_back({c.confirmWord.substr(ok), faint()});
        } else if (shown.empty()) {
            const std::string ghost = c.type == "text" || c.type == "number" ? c.defaultText() : "";
            r.spans.push_back({ghost, faint()});
        } else if (c.type == "key_value") {
            const size_t eq = part.find('=');
            r.spans.push_back({part.substr(0, eq == std::string::npos ? part.size() : eq), bright()});
            if (eq != std::string::npos) {
                r.spans.push_back({"=", faint()});
                r.spans.push_back({part.substr(eq + 1), text()});
            }
        } else {
            r.spans.push_back({part, bright()});
        }
        if (static_cast<int>(k) == cur) {
            r.focus = true;
            r.cursorCol = 2 + width(shown.substr(static_cast<size_t>(rows[k].start),
                static_cast<size_t>(std::max(0, std::min(cursor, rows[k].end) - rows[k].start))));
        }
        out.body.push_back(std::move(r));
    }
    for (size_t k = rows.size(); c.isMultiline() && k < 3; ++k) {
        AskRow r;
        r.field = true;
        out.body.push_back(r);
    }
}

}  // namespace askui

inline AskLayout layoutAskCard(const DialogState& st, int w, int64_t leftMs) {
    using namespace askui;
    AskLayout out;
    const DialogCard* c = st.current();
    if (!c) return out;
    const AskDraft& d = st.draft();

    // Header: what this is about, how far along, how long it waits.
    const int total = st.questionCount();
    std::string right = total > 1 ? std::to_string(st.questionNumber()) + " of " + std::to_string(total) : "";
    const bool soon = leftMs >= 0 && leftMs < 30000;
    const std::string left = leftMs >= 0 && leftMs < 600000 ? clock(leftMs) : "";
    const int rw = width(right) + (right.empty() || left.empty() ? 0 : 3) + width(left);
    const bool oneTitle = tools::askTrim(st.chainTitle) == tools::askTrim(c->title);
    const std::string head = inkcell::text::truncate(st.chainTitle, std::max(4, w - rw - 2));
    out.header.spans.push_back({head, title()});
    out.header.spans.push_back({std::string(static_cast<size_t>(std::max(1, w - width(head) - rw)), ' '), faint()});
    out.header.spans.push_back({right, muted()});
    if (!right.empty() && !left.empty()) out.header.spans.push_back({" · ", faint()});
    out.header.spans.push_back({left, soon ? bg(theme::amber()) : muted()});

    // Context: the reason first, then what has been answered so far.
    bool answered = false;
    for (size_t i = 0; i < st.index; ++i) {
        const auto& q = st.cards[i];
        if (q.isNote() || !st.results.isMember(q.id)) continue;
        answered = true;
        const int tw = std::max(8, std::min(28, w / 3));
        const std::string name = inkcell::text::truncate(q.title, tw);
        AskRow r;
        r.spans.push_back({"✓ ", bg(theme::green())});
        r.spans.push_back({name + std::string(static_cast<size_t>(std::max(0, tw - width(name)) + 2), ' '), muted()});
        std::string val = tools::askAnswerText(q, st.results[q.id]);
        std::replace(val.begin(), val.end(), '\n', ' ');
        r.spans.push_back({inkcell::text::truncate(val, std::max(4, w - tw - 4)), text()});
        out.context.push_back(std::move(r));
    }
    if (!answered && !st.message.empty()) wrap(out.context, st.message, w, text());
    for (size_t i : st.notesHere()) {
        const auto& n = st.cards[i];
        if (!out.context.empty()) out.context.push_back({});
        if (!n.title.empty())
            wrap(out.context, n.title, w, n.type == "section_header" ? bright() : bg(theme::amber()));
        if (!n.message.empty()) wrap(out.context, n.message, w, muted());
    }

    if (!oneTitle) wrap(out.question, c->title, w, bright());
    if (!c->message.empty() && c->message != st.message) wrap(out.question, c->message, w, muted());
    std::string help = c->help;
    if (c->type == "number" && !askRange(*c).empty())
        help = askRange(*c) + (help.empty() ? "" : " · " + help);
    if (c->type == "multi_choice" && (c->minSelect > 1 || c->maxSelect > 0))
        help = (c->maxSelect > 0 && c->maxSelect == c->minSelect
                    ? "Pick " + std::to_string(c->minSelect)
                    : c->maxSelect > 0 && c->minSelect > 0
                          ? "Pick " + std::to_string(c->minSelect) + " to " + std::to_string(c->maxSelect)
                          : c->maxSelect > 0 ? "Pick up to " + std::to_string(c->maxSelect)
                                             : "Pick at least " + std::to_string(c->minSelect)) +
               (help.empty() ? "" : " · " + help);
    if (c->type == "secret" && help.empty())
        help = "Hidden here, but the model and the session file get it as typed.";
    if (!c->required && !c->hasOptions()) help = "Optional" + (help.empty() ? std::string() : " · " + help);
    if (!help.empty()) wrap(out.question, help, w, faint());

    if (c->type == "confirm") {
        AskRow r;
        r.focus = true;
        auto chip = [&](const std::string& key, const std::string& label, bool on) {
            auto s = on ? theme::base_bg() : bg(theme::text());
            if (on) {
                const auto a = accent();
                s = a.with_bg(a.fg).with_fg(theme::base_bg().bg);
                s.bold = true;
            } else {
                s = s.with_bg(theme::panel_3().bg);
            }
            r.spans.push_back({"  " + label + "  ", s, key == "y" ? 1 : 0});
            r.spans.push_back({" " + key + "     ", faint()});
        };
        chip("y", c->yesLabel, d.confirm == 1);
        chip("n", c->noLabel, d.confirm == 0);
        out.body.push_back(std::move(r));
    } else if (c->hasOptions()) {
        optionRows(st, w, out);
    } else {
        inputRows(st, w, out);
    }

    if (st.confirmCancel) {
        out.foot.spans.push_back({"Esc again cancels and drops your answers. Any other key keeps going.",
                                  bg(theme::amber())});
        return out;
    }
    if (!st.error.empty()) {
        out.foot.spans.push_back({st.error, bg(theme::red())});
        return out;
    }
    return out;
}

// What "?" shows for the question on the card: only keys that do something now.
inline inkcell::CommandRegistry askHelp(const DialogState& st) {
    inkcell::CommandRegistry reg;
    const DialogCard* c = st.current();
    if (!c) return reg;
    auto add = [&](const char* key, const std::string& title, const std::string& what = "") {
        inkcell::Command cmd;
        cmd.id = std::string("ask.") + key;
        cmd.category = "THIS VIEW";
        cmd.default_key = key;
        cmd.title = title;
        cmd.description = what;
        reg.add(cmd);
    };
    const AskDraft& d = st.draft();
    const std::string go = st.questionNumber() == st.questionCount() ? "Send the answer" : "Next question";
    if (c->type == "confirm") {
        add("y / n", "Answer", c->yesLabel + " / " + c->noLabel);
        add("←/→", "Move", "Enter takes it");
    } else if (c->hasOptions()) {
        add("j/k ↑/↓", d.grabbed ? "Carry the option" : "Move");
        add("g/G", "Ends", "first and last option");
        if (c->type == "ranker") {
            add("Space", d.grabbed ? "Put it down" : "Pick it up");
            add("J/K", "Carry", "move this option without picking it up");
        } else {
            add("1-9", "Go to an option");
            add("/", "Filter", "type part of an option");
        }
        if (c->type == "multi_choice") add("Space", "Pick or drop");
        add("Enter", go);
    } else {
        add("Enter", go);
        if (c->isMultiline()) add("Ctrl-J", "New line", "Shift-Enter too");
        if (!c->defaultText().empty()) add("Tab", "Edit the suggested answer", "Enter alone accepts it");
        if (c->type == "number") add("↑/↓", "Step", "Shift steps by ten");
        add("Ctrl-U", "Clear the line");
    }
    if (st.questionNumber() > 1) add("Shift-Tab", "Back", "the question before, answer kept");
    if (st.contextMax > 0) add("PgUp/PgDn", "Scroll the message");
    add("Esc", "Cancel", "the agent is told you didn't answer");
    return reg;
}

constexpr int kAskRail = 2;  // rail and its gap
constexpr int kAskMaxWidth = 110;

inline int askInnerWidth(int frameW) {
    return std::max(8, std::min(kAskMaxWidth, frameW - kAskRail - 2));
}

// Rows the card wants, at most `maxH`.
inline int askCardHeight(const DialogState& st, int frameW, int maxH) {
    if (!st.current()) return 0;
    const AskLayout l = layoutAskCard(st, askInnerWidth(frameW), 0);
    const int parts = static_cast<int>(l.context.size() + l.question.size() + l.body.size());
    const int gaps = 3 + (l.context.empty() ? 0 : 1) + (l.question.empty() ? 0 : 1);
    return std::max(1, std::min(parts + 1 + (l.foot.spans.empty() ? 0 : 2) + gaps, maxH));
}

inline void drawAskCard(inkcell::Surface& surface, inkcell::Rect frame, const DialogState& st,
                        int64_t leftMs = -1) {
    using namespace askui;
    if (!st.current() || frame.w < 8 || frame.h < 1) return;
    // Opaque over an animated field: this is the one thing to read now.
    auto solid = surface.scoped_compositing(false, 255);
    const int w = askInnerWidth(frame.w);
    const AskLayout l = layoutAskCard(st, w, leftMs);
    surface.fill(frame, " ", theme::panel_2());
    for (int y = 0; y < frame.h; ++y) surface.text({frame.x, frame.y + y}, "▌", accent());
    st.hits.clear();

    auto draw = [&](int y, const AskRow& row) {
        if (y < frame.y || y >= frame.bottom()) return;
        int x = frame.x + kAskRail;
        const int right = x + w;
        if (row.option >= 0) st.hits.push_back({y, x - 1, right + 1, row.option});
        const auto wash = theme::panel_3().bg;
        const bool washed = row.lit || row.field;
        if (washed) surface.fill({x - 1, y, w + 2, 1}, " ", theme::panel_3());
        for (const auto& s : row.spans) {
            if (x >= right + 1) break;
            const std::string t = inkcell::text::truncate(s.text, right - x + 1);
            // Chips bring their own background; the rest takes the row's.
            const auto base = theme::panel_2().bg;
            if (s.hit >= 0) st.hits.push_back({y, x, x + width(t), s.hit});
            const bool own = s.style.bg.r != base.r || s.style.bg.g != base.g || s.style.bg.b != base.b;
            surface.text({x, y}, t, washed && !own ? s.style.with_bg(wash) : s.style);
            x += width(t);
        }
        if (row.cursorCol >= 0) {
            const int cx = std::min(right, frame.x + kAskRail + row.cursorCol);
            std::string under = " ";
            int at = 0;
            for (const auto& s : row.spans)
                for (size_t i = 0; i < s.text.size();) {
                    const size_t n = inkcell::text::utf8_codepoint_len(static_cast<unsigned char>(s.text[i]));
                    const std::string g = s.text.substr(i, n);
                    if (at == row.cursorCol) under = g;
                    at += width(g);
                    i += n;
                }
            surface.text({cx, y}, under, bright().with_bg(accent().fg).with_fg(theme::base_bg().bg));
        }
    };

    const int nc = static_cast<int>(l.context.size());
    const int nq = static_cast<int>(l.question.size());
    const int nb = static_cast<int>(l.body.size());
    // The header always shows, and the line that says what is wrong. Then the question, a few rows to answer in,
    // and the reason, which scrolls when it doesn't fit. Blank lines come last.
    const int foot = l.foot.spans.empty() ? 0 : 1;
    int room = std::max(1, frame.h - 1 - foot);
    const int q = nq ? std::min(nq, std::max(1, room - std::min(nb, 3))) : 0;
    room = std::max(1, room - q);
    int body = std::min(nb, room - std::min(nc, 3));
    body = std::min(room, std::max(body, std::min(nb, std::min(room, 4))));
    const int ctx = std::max(0, std::min(nc, room - body));
    int spare = room - body - ctx;
    auto gap = [&](bool wanted) { return wanted && spare > 0 ? (--spare, 1) : 0; };
    const int beforeQuestion = gap(nq > 0);
    const int beforeBody = gap(true);
    const int beforeFoot = gap(foot > 0);
    const int beforeContext = gap(ctx > 0);
    const int top = gap(true);
    const int bottom = gap(true);
    (void)beforeFoot;

    int y = frame.y + top;
    draw(y++, l.header);
    st.contextPage = std::max(1, ctx);
    st.contextMax = std::max(0, nc - ctx);
    if (ctx > 0) {
        y += beforeContext;
        const int from = std::max(0, std::min(st.contextScroll, st.contextMax));
        for (int i = 0; i < ctx; ++i) draw(y + i, l.context[static_cast<size_t>(from + i)]);
        const int below = nc - ctx - from;
        if (st.contextMax > 0) {
            const std::string more = below > 0 ? " ↓ " + std::to_string(below) + " more, PgDn "
                                               : " ↑ PgUp ";
            surface.text({frame.x + kAskRail + w - width(more), y + ctx - 1}, more,
                         muted().with_bg(theme::panel_3().bg));
        }
        y += ctx;
    }
    y += beforeQuestion;
    for (int i = 0; i < q; ++i) draw(y++, l.question[static_cast<size_t>(i)]);
    y += beforeBody;
    int first = nb, lastFocus = 0;
    for (int i = 0; i < nb; ++i)
        if (l.body[static_cast<size_t>(i)].focus) first = std::min(first, i), lastFocus = i;
    int from = 0;
    if (nb > body && first < nb) {
        from = std::max(0, lastFocus - body + 1);
        if (first < from) from = first;
        // Keep a row of what comes next in view.
        if (lastFocus + 1 < nb && lastFocus - from == body - 1 && body > 2) ++from;
        from = std::min(from, nb - body);
    }
    for (int i = 0; i < body; ++i) draw(y + i, l.body[static_cast<size_t>(from + i)]);
    if (nb > body) {
        const auto tag = [&](int row, const std::string& t) {
            surface.text({frame.x + kAskRail + w - width(t), row}, t, muted().with_bg(theme::panel_2().bg));
        };
        if (from > 0) tag(y, " ↑ " + std::to_string(from));
        if (from + body < nb) tag(y + body - 1, " ↓ " + std::to_string(nb - body - from));
    }
    if (foot) draw(frame.bottom() - 1 - bottom, l.foot);
}

}  // namespace leviathan::ui::chat
