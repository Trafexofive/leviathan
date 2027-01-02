#pragma once
// The chat as a list of steps: what was asked, what the agent did about it, how
// long each thing took, what came back. One row per step; a tool call and its
// result are one step. Two views are built on it (Ctrl-O):
//
//   Outline    the whole conversation on one screen
//   Inspector  the same list narrow, and the selected step in full beside it
//
// steps() is pure, so the keys and the drawing agree on what a row is.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "inkcell/text.hpp"
#include "src/ui/chat/reply_ink.hpp"
#include "src/ui/model/timeline_codec.hpp"
#include "src/ui/model/tool_cards.hpp"
#include "src/ui/theme/fx.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/ui/theme/motion.hpp"

namespace leviathan::ui::chat {

struct Step {
    enum Kind : uint8_t { You, Thought, Tool, Answer, Note, Bad } kind = Note;
    int row = -1, result = -1;  // timeline rows: the block, and what answered it
    std::string name, about, took, size;
    std::string more;  // a second line, for when there is room
    int ms = -1;
    bool ok = true, live = false, agent = false;
};

enum StepFilter { AllSteps, OnlyFailed, OnlyTools, OnlyYou, OnlyAnswers, OnlyThoughts, OnlyNotes, StepFilterCount };
inline const char* stepFilterName(int f) {
    static const char* k[] = {"everything", "failures", "tools", "prompts", "answers", "thoughts", "notes"};
    return k[std::max(0, std::min(static_cast<int>(StepFilterCount) - 1, f))];
}

namespace outline_detail {
inline std::string firstLine(const std::string& s) {
    const size_t a = s.find_first_not_of(" \n\r\t");
    return a == std::string::npos ? "" : s.substr(a, std::min(s.find('\n', a), a + 400) - a);
}
// The first thing an answer says, without its markdown.
inline std::string plain(const std::string& body) {
    std::string s = firstLine(body);
    s.erase(0, std::min(s.size(), s.find_first_not_of("# >-*")));
    std::string out;
    for (size_t i = 0; i < s.size(); ++i)
        if (s[i] != '`' && s.compare(i, 2, "**") != 0) out += s[i];
        else if (s[i] == '*') ++i;
    return out;
}
// "276ms · 71B · exit 2", the line a stored result opens with.
inline bool isMeta(const std::string& line) {
    const size_t unit = line.find("ms");
    return unit != std::string::npos && unit > 0 && unit < 10 && line.size() < 80 &&
           std::all_of(line.begin(), line.begin() + static_cast<long>(unit), [](unsigned char c) { return std::isdigit(c) || c == '.'; });
}
// What follows the first line.
inline std::string rest(const std::string& s) {
    const size_t a = s.find_first_not_of(" \n\r\t"), nl = a == std::string::npos ? a : s.find('\n', a);
    return nl == std::string::npos ? "" : s.substr(nl, 2000);
}
inline std::string metaOf(const TimelineRow& r) {
    const std::string first = firstLine(r.body);
    return isMeta(first) ? first : isMeta(r.actionMeta) ? r.actionMeta : "";
}
inline std::string payloadOf(const TimelineRow& r) {
    if (!isMeta(firstLine(r.body))) return r.body;
    const size_t nl = r.body.find('\n', r.body.find_first_not_of(" \n\r\t"));
    return nl == std::string::npos ? "" : r.body.substr(nl + 1);
}
inline std::string shownTime(int ms) {
    char b[24];
    if (ms < 1) return "<1ms";
    if (ms < 1000) return std::to_string(ms) + "ms";
    if (ms < 60000) std::snprintf(b, sizeof b, "%.1fs", ms / 1000.0);
    else std::snprintf(b, sizeof b, "%dm%02d", ms / 60000, ms / 1000 % 60);
    return b;
}
inline bool args(const TimelineRow& r, Json::Value& v) {
    return tryParseJsonBody(r.body, v) || (r.partial && tryParseJsonBody(closePartialJson(r.body), v)) || xmlParamsToJsonLoose(r.body, v, true);
}
// What a call is about: the command, the path, the question.
inline std::string aim(const TimelineRow& r) {
    Json::Value v;
    if (!args(r, v) || !v.isObject()) return firstLine(r.body);
    auto str = [&](const char* k) { return v.isMember(k) && v[k].isString() ? firstLine(v[k].asString()) : std::string(); };
    const std::string pattern = str("pattern"), path = str("path");
    if (!pattern.empty()) return pattern + (path.empty() ? "" : "  in " + path);
    for (const char* k : {"command", "cmd", "path", "file", "url", "query", "question", "title", "prompt", "task", "name", "id"}) {
        const std::string s = str(k);
        if (!s.empty()) return s;
    }
    for (const auto& k : v.getMemberNames())
        if (v[k].isString() && !v[k].asString().empty()) return firstLine(v[k].asString());
        else if (v[k].isNumeric() || v[k].isBool()) return k + " " + v[k].asString();
    return "";
}
}  // namespace outline_detail

inline std::vector<Step> steps(const std::deque<TimelineRow>& rows, bool thoughts, bool raw, int filter = AllSteps) {
    using namespace outline_detail;
    std::vector<Step> out;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const TimelineRow& r = rows[static_cast<size_t>(i)];
        Step s;
        s.row = i;
        s.live = r.partial;
        switch (r.kind) {
            case TimelineKind::User: s.kind = Step::You; s.about = firstLine(r.body); break;
            case TimelineKind::Thought:
                if (!thoughts) continue;
                s.kind = Step::Thought;
                s.about = plain(r.body);
                break;
            case TimelineKind::Stream:
                if (!raw) continue;
                s.name = "raw";
                s.about = r.body;
                break;
            case TimelineKind::Response:
            case TimelineKind::Final:
                s.kind = Step::Answer;
                s.about = plain(r.body);
                s.more = plain(rest(r.body));
                break;
            case TimelineKind::Error: s.kind = Step::Bad; s.ok = false; s.about = firstLine(r.body.empty() ? r.title : r.body); break;
            case TimelineKind::Action:
                s.kind = Step::Tool;
                s.agent = r.actionType == "agent";
                s.name = r.actionName.empty() ? (r.actionType.empty() ? "call" : r.actionType) : r.actionName;
                s.about = aim(r);
                break;
            case TimelineKind::Result: {
                // Goes with its call, which may be several rows up when calls run side by side.
                Step* call = nullptr;
                for (auto it = out.rbegin(); it != out.rend() && it->kind != Step::You; ++it)
                    if (it->kind == Step::Tool && it->result < 0 && !r.actionId.empty() && rows[static_cast<size_t>(it->row)].actionId == r.actionId) {
                        call = &*it;
                        break;
                    }
                if (!call) {
                    s.kind = Step::Tool;
                    s.name = r.actionName.empty() ? "result" : r.actionName;
                    s.about = firstLine(payloadOf(r));
                    s.result = i;
                }
                Step& to = call ? *call : s;
                to.result = i;
                to.ok = r.ok;
                to.live = r.partial;
                std::string meta = metaOf(r);
                for (size_t at = 0; at < meta.size();) {
                    const size_t e = std::min(meta.find(" · ", at), meta.size());
                    const std::string m = meta.substr(at, e - at);
                    at = e + std::string(" · ").size();
                    if (to.ms < 0 && isMeta(m)) to.ms = std::atoi(m.c_str()), to.took = shownTime(to.ms);
                    else if (!m.empty() && m.back() == 'B') to.size = m;
                }
                const std::string got = firstLine(payloadOf(r));
                if (call) to.more = got;
                if (!r.ok && !got.empty()) {  // what went wrong is the news of a failed step
                    if (call) to.more = to.about;
                    to.about = got;
                }
                if (call) continue;
                break;
            }
            default:
                if (r.body.empty() && r.title.empty()) continue;
                s.kind = Step::Note;
                s.name = r.kind == TimelineKind::Ledger ? "ledger" : "";
                s.about = firstLine(r.body.empty() ? r.title : r.body);
        }
        out.push_back(std::move(s));
    }
    if (filter != AllSteps)
        out.erase(std::remove_if(out.begin(), out.end(), [&](const Step& s) {
            switch (filter) {
                case OnlyYou: return s.kind != Step::You;
                case OnlyThoughts: return s.kind != Step::Thought;
                case OnlyTools: return s.kind != Step::Tool;
                case OnlyFailed: return s.ok;
                case OnlyAnswers: return s.kind != Step::Answer;
                default: return s.kind != Step::Note && s.kind != Step::Bad;
            }
        }), out.end());
    return out;
}

// Which step a timeline row belongs to; the last one when it is in none.
inline int stepOf(const std::vector<Step>& v, int row) {
    int at = static_cast<int>(v.size()) - 1;
    for (int i = 0; i < static_cast<int>(v.size()); ++i) {
        const auto& s = v[static_cast<size_t>(i)];
        if (s.row == row || s.result == row) return i;
        if (s.row > row) return std::max(0, i - 1);
    }
    return at;
}

// ── Drawing ───────────────────────────────────────────────────────────────

inline inkcell::Style stepTone(const Step& s) {
    if (!s.ok) return theme::red();
    switch (s.kind) {
        case Step::You: return theme::green();
        case Step::Thought: return theme::violet_soft();
        case Step::Answer: return theme::cyan();
        case Step::Tool: return s.agent ? theme::violet() : theme::amber_soft();
        default: return theme::dim();
    }
}
inline const char* stepSign(const Step& s, uint64_t nowMs) {
    static const char* spin[] = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧"};
    if (s.live) return motion::level() ? spin[nowMs / 90 % 8] : "…";
    if (!s.ok) return "✗";
    switch (s.kind) {
        case Step::You: return "▌";
        case Step::Thought: return "·";
        case Step::Answer: return "▸";
        case Step::Tool: return s.result < 0 ? "○" : "●";
        default: return "·";
    }
}

struct Passage {
    enum Kind : uint8_t { Reply, Code, Head, Plain } kind = Plain;
    std::string text;
    bool bad = false;
};

// What the two views remember between frames. Reading every call's arguments
// again for each frame of a long session would show, so the list is kept until
// the timeline says it changed.
struct OutlineView {
    motion::Glide bar;
    int scroll = 0, rows = 0;
    std::vector<int> painted;  // the timeline row on each line, -1 for none: what a click finds

    const std::vector<Step>& list(const std::deque<TimelineRow>& from, uint64_t version, bool thoughts, bool raw, int filter) {
        // The first row's address tells sessions apart: opening another swaps the rows in place.
        const Key k{from.empty() ? nullptr : &from.front(), version, from.size(), thoughts, raw, filter};
        if (!(k == key_)) {
            key_ = k;
            steps_ = steps(from, thoughts, raw, filter);
            textRow_ = -1;
        }
        return steps_;
    }
    template <class Make>
    const std::vector<Passage>& text(const Step& st, int w, Make make) {
        if (textRow_ != st.row || textW_ != w) text_ = make(), textRow_ = st.row, textW_ = w;
        return text_;
    }

   private:
    struct Key {
        const void* rows = nullptr;
        uint64_t version = ~0ull;
        size_t n = 0;
        bool thoughts = false, raw = false;
        int filter = 0;
        bool operator==(const Key& o) const {
            return rows == o.rows && version == o.version && n == o.n && thoughts == o.thoughts && raw == o.raw && filter == o.filter;
        }
    } key_;
    std::vector<Step> steps_;
    std::vector<Passage> text_;
    int textRow_ = -1, textW_ = 0;
};

// A list of steps in r. `full`: with the time and size columns. Returns nothing
// to lay out around: it scrolls to keep `sel` in view, or to the end.
inline void drawSteps(inkcell::Surface& s, inkcell::Rect r, const std::vector<Step>& v, int sel, const std::vector<int>& picked, bool focused, bool full,
                      uint64_t nowMs, OutlineView& view) {
    view.painted.clear();
    if (r.w < 8 || r.h < 1) return;
    if (v.empty()) {
        theme::inkFit(s, r.x + 2, r.y, r.w - 2, "Nothing here yet", theme::dim());
        return;
    }
    // A prompt opens a stretch of its own.
    struct Row { int step; bool more; };
    std::vector<Row> line;
    int all = 0;
    for (const auto& st : v) all += 1 + !st.more.empty() + (st.kind == Step::You);
    const bool roomy = full && all <= r.h;  // what came back, under each step
    for (int i = 0; i < static_cast<int>(v.size()); ++i) {
        const Step& st = v[static_cast<size_t>(i)];
        if (i && st.kind == Step::You) line.push_back({-1, false});
        line.push_back({i, false});
        if (roomy && !st.more.empty()) line.push_back({i, true});
    }
    const int n = static_cast<int>(line.size());
    int at = n - 1;
    for (int i = n; i-- > 0;)
        if (line[static_cast<size_t>(i)].step == sel) at = i;
    const int margin = std::min(2, r.h / 4);
    view.scroll = std::max(at + margin - r.h + 1, std::min(view.scroll, at - margin));
    view.scroll = std::max(0, std::min(view.scroll, n - r.h));
    const float want = static_cast<float>(at - view.scroll);
    if (view.rows != n || !fx::on(fx::GlidingBar)) view.bar.jump(want);  // it grew: do not fly across the page
    else view.bar.to(want, motion::ms(110));
    view.rows = n;
    if (sel >= 0)
        for (int i = 0; i < r.h; ++i) {
            const float c = 1.f - std::min(1.f, std::fabs(static_cast<float>(i) - view.bar.at()));
            if (c > 0) theme::lift(s, {r.x, r.y + i, r.w, 1}, c, focused ? .2f : .08f);
        }

    int nameW = 6, slowest = 1;
    for (const auto& st : v) {
        if (st.kind == Step::Tool) nameW = std::max(nameW, inkcell::text::display_width(st.name));
        slowest = std::max(slowest, st.ms);
    }
    nameW = std::min(nameW, full ? 18 : 11);
    const bool columns = full && r.w >= 72;
    const int timeW = columns ? 20 : 0;
    for (int i = 0; i < r.h && i + view.scroll < n; ++i) {
        const int k = line[static_cast<size_t>(i + view.scroll)].step;
        view.painted.push_back(k < 0 ? -1 : v[static_cast<size_t>(k)].row);
        if (k < 0) continue;
        const Step& st = v[static_cast<size_t>(k)];
        if (line[static_cast<size_t>(i + view.scroll)].more) {
            const int x = r.x + 4 + (st.kind == Step::Tool ? nameW + 2 : 0);
            theme::inkFit(s, x, r.y + i, r.right() - 1 - timeW - x, st.more, theme::dim());
            continue;
        }
        const int y = r.y + i;
        const bool on = k == sel;
        const int in = st.kind == Step::You ? 0 : 2;
        if (std::find(picked.begin(), picked.end(), st.row) != picked.end() || (st.result >= 0 && std::find(picked.begin(), picked.end(), st.result) != picked.end()))
            theme::lift(s, {r.x, y, r.w, 1}, 1.f, .12f), theme::ink(s, {r.right() - 1, y}, "◂", theme::cyan());
        theme::ink(s, {r.x + in, y}, stepSign(st, nowMs), stepTone(st));
        int x = r.x + in + 2;
        int right = r.right() - 1;
        if (columns) {
            // Time as a length too, so the slow step is the one you see.
            if (st.ms >= 0) {
                theme::inkRight(s, right, y, st.took, st.ms * 2 >= slowest && st.ms > 500 ? theme::text() : theme::dim());
                const int len = static_cast<int>(std::lround(std::sqrt(static_cast<float>(st.ms) / static_cast<float>(slowest)) * 10.f));
                auto bar = theme::dim();
                bar.fg = theme::mix(s.cell({right - 8, y}).style.bg, stepTone(st).fg, .6f);
                for (int b = 0; b < len; ++b) theme::ink(s, {right - 8 - 10 + b, y}, "▬", bar);
            }
            right -= timeW;
        }
        if (st.kind == Step::Tool || !st.name.empty()) {
            theme::inkFit(s, x, y, nameW, st.name, st.ok ? (on ? theme::bright() : stepTone(st)) : theme::red());
            x += nameW + 2;
        }
        const auto said = st.kind == Step::You ? theme::bright() : st.kind == Step::Answer ? (on ? theme::bright() : theme::text())
                          : !st.ok ? theme::red() : st.kind == Step::Tool ? (on ? theme::text() : theme::muted()) : on ? theme::text() : theme::dim();
        theme::inkFit(s, x, y, right - x, st.about, said);
    }
    if (n > r.h) {
        const int len = std::max(1, r.h * r.h / n), pos = view.scroll * (r.h - len) / std::max(1, n - r.h);
        for (int i = 0; i < len; ++i) theme::ink(s, {r.right() - 1, r.y + pos + i}, "▐", theme::dim());
    }
}

// ── The selected step in full ─────────────────────────────────────────────

// wrapTranscript lives in chat_view.hpp; the caller passes its result for answers.
template <class WrapReply, class WrapWords>
inline std::vector<Passage> stepText(const std::deque<TimelineRow>& rows, const Step& st, int w, BodyRenderMode asked, BodyRenderMode back, WrapReply wrapReply, WrapWords wrapWords) {
    using namespace outline_detail;
    std::vector<Passage> out;
    const TimelineRow& r = rows[static_cast<size_t>(st.row)];
    constexpr size_t kMost = 65536;
    auto add = [&](const std::string& text, Passage::Kind k, bool bad = false) {
        size_t at = 0;
        const std::string t = text.substr(0, kMost);
        while (at <= t.size() && out.size() < 4000) {
            const size_t e = std::min(t.find('\n', at), t.size());
            for (const auto& l : wrapWords(t.substr(at, e - at), w)) out.push_back(Passage{k, l, bad});
            at = e + 1;
        }
        while (!out.empty() && out.back().text.empty() && out.back().kind == k) out.pop_back();
    };
    if (st.kind == Step::Answer) {
        for (const auto& l : wrapReply(alignTables(r.body.substr(0, kMost)), w)) out.push_back(Passage{Passage::Reply, l, false});
        return out;
    }
    if (st.kind != Step::Tool) {
        add(r.body.empty() ? r.title : r.body, Passage::Plain, !st.ok);
        return out;
    }
    const bool call = r.kind == TimelineKind::Action;
    if (call) {
        Json::Value v;
        std::string in;
        if (asked != BodyRenderMode::Raw && args(r, v)) in = toolCardBody(r.actionName, v, r.partial);
        if (in.empty()) in = formatActionBodyForChat(r.body, asked, true);
        out.push_back(Passage{Passage::Head, "Asked", false});
        add(in.empty() ? "nothing" : in, Passage::Code);
        out.push_back(Passage{Passage::Plain, "", false});
    }
    out.push_back(Passage{Passage::Head, st.ok ? "Came back" : "Failed", !st.ok});
    if (st.result < 0) {
        out.push_back(Passage{Passage::Plain, "nothing yet", false});
        return out;
    }
    const TimelineRow& res = rows[static_cast<size_t>(st.result)];
    const std::string got = res.partial ? payloadOf(res) : formatStoredResultBody(res.body, back, true);
    add(got.find_first_not_of(" \n") == std::string::npos ? "nothing" : got, Passage::Code, !st.ok);
    return out;
}

inline void drawPassages(inkcell::Surface& s, inkcell::Rect r, const std::vector<Passage>& v, int scroll) {
    ReplyState state;
    for (int i = 0; i < r.h && i + scroll < static_cast<int>(v.size()); ++i) {
        const auto& p = v[static_cast<size_t>(i + scroll)];
        const int y = r.y + i;
        switch (p.kind) {
            case Passage::Reply: paintReplyLine(s, r.x, y, r.w, p.text, state, 0); break;
            case Passage::Head: theme::inkFit(s, r.x, y, r.w, p.text, p.bad ? theme::red() : theme::amber_soft()); break;
            case Passage::Code:
                theme::lift(s, {r.x, y, r.w, 1}, 1.f, .05f);
                theme::inkFit(s, r.x + 1, y, r.w - 2, p.text, p.bad ? theme::red() : p.text.rfind("$ ", 0) == 0 ? theme::bright() : theme::text());
                break;
            default: theme::inkFit(s, r.x, y, r.w, p.text, p.bad ? theme::red() : theme::text());
        }
    }
    const int n = static_cast<int>(v.size());
    if (n > r.h) {
        const int len = std::max(1, r.h * r.h / n), pos = scroll * (r.h - len) / std::max(1, n - r.h);
        for (int i = 0; i < len; ++i) theme::ink(s, {r.right(), r.y + pos + i}, "▐", theme::dim());
    }
}

struct InspectorLayout {
    inkcell::Rect list{}, title{}, text{};
};
// Side by side from 84 columns, one over the other below that.
inline InspectorLayout solveInspector(inkcell::Rect r) {
    InspectorLayout L;
    if (r.w < 1 || r.h < 1) return L;
    inkcell::Rect d = r;
    if (r.w >= 84) {
        const int lw = std::max(30, std::min(58, r.w * 2 / 5));
        L.list = {r.x, r.y, lw, r.h};
        d = {r.x + lw + 3, r.y, r.w - lw - 3, r.h};
    } else if (r.h >= 10) {
        const int lh = std::max(3, r.h / 3);
        L.list = {r.x, r.y, r.w, lh};
        d = {r.x, r.y + lh + 1, r.w, r.h - lh - 1};
    }
    L.title = {d.x, d.y, d.w, 1};
    const int gap = d.h >= 8 ? 2 : 1;
    if (d.h > gap) L.text = {d.x, d.y + gap, std::max(1, d.w - 1), d.h - gap};
    return L;
}

}  // namespace leviathan::ui::chat
