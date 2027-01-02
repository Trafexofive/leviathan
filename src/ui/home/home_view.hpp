#pragma once
// Home, drawn. Three styles over the same snapshot and the same cursor:
// 0..3 are the actions, 4.. are recent sessions. home_layout.hpp decides
// where things go; nothing here measures the terminal.

#include <algorithm>
#include <cmath>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

#include "src/core/agent.hpp"
#include "src/core/cost.hpp"
#include "src/ui/gfx/pixel_type.hpp"
#include "src/ui/home/home_facts.hpp"
#include "src/ui/home/home_layout.hpp"
#include "src/ui/home/session_preview.hpp"
#include "src/ui/model/dashboard_model.hpp"
#include "src/ui/model/workflow_run_model.hpp"
#include "src/ui/theme/fx.hpp"
#include "src/ui/theme/ink.hpp"

namespace leviathan::ui::homeui {

using inkcell::Rect;
using inkcell::Surface;
using SessionInfo = session::SessionManager::SessionInfo;
namespace th = leviathan::ui::theme;
namespace txt = inkcell::text;

inline constexpr const char* kMark = "LEVIATHAN";
inline constexpr const char* kHomeActions[] = {"Open chat", "New session", "All sessions", "Manifests"};

// ── Time ────────────────────────────────────────────────────────────────

inline std::time_t parseIso(const std::string& iso) {
    if (iso.size() < 19) return 0;
    std::tm tm{};
    if (std::sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
                    &tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6)
        return 0;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    return timegm(&tm);
}

// 28m · 4h · 3d · 18 Dec. Four to six columns, so lists stay aligned.
inline std::string shortAge(std::time_t then, std::time_t now) {
    if (then <= 0) return "";
    const long long s = std::max<long long>(0, now - then);
    if (s < 60) return "now";
    if (s < 3600) return std::to_string(s / 60) + "m";
    if (s < 86400) return std::to_string(s / 3600) + "h";
    if (s < 86400 * 14) return std::to_string(s / 86400) + "d";
    std::tm tm{};
    localtime_r(&then, &tm);
    char buf[16];
    std::strftime(buf, sizeof(buf), "%-d %b", &tm);
    return buf;
}

inline std::string fmtSpan(int64_t ms) {
    const long long s = std::max<int64_t>(0, ms) / 1000;
    if (s < 60) return std::to_string(s) + "s";
    if (s < 3600) return std::to_string(s / 60) + "m " + std::to_string(s % 60) + "s";
    return std::to_string(s / 3600) + "h " + std::to_string((s % 3600) / 60) + "m";
}

inline const char* spin(int64_t ms) {
    static const char* f[] = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};
    return f[(ms / 90) % 10];
}

inline std::string plural(long long n, const std::string& one) {
    return std::to_string(n) + " " + one + (n == 1 ? "" : "s");
}

inline std::string oneLine(const std::string& s, size_t cap = 600) {
    std::string out;
    bool sp = true;
    for (char c : s) {
        if (static_cast<unsigned char>(c) <= 0x20) c = ' ';
        if (c == ' ' && sp) continue;
        sp = c == ' ';
        out.push_back(c);
        if (out.size() >= cap) break;
    }
    return out;
}

// ── Recents ─────────────────────────────────────────────────────────────

// Live first, then starred, then newest. The disk order groups forks with
// their parent, which puts a two-day-old fork above this morning's work. Sub-agent files belong to their
// parent and are left to the Sessions page. activate() uses this same order,
// so Enter resumes the row that is lit.
inline std::vector<int> recentIdx(const model::DashboardState& d, const std::string& liveId,
                                  int cap = model::DashboardState::kHomeRecentN) {
    std::vector<int> out;
    const int n = static_cast<int>(d.sessions.size());
    auto push = [&](int i) {
        if (static_cast<int>(out.size()) < cap && !d.sessions[static_cast<size_t>(i)].isSubagent() &&
            std::find(out.begin(), out.end(), i) == out.end())
            out.push_back(i);
    };
    // Open ones first, in the order that numbers them.
    for (const auto& r : d.open)
        for (int i = 0; i < n; ++i)
            if (d.sessions[static_cast<size_t>(i)].id == r.id) push(i);
    for (int i = 0; i < n; ++i)
        if (!liveId.empty() && d.sessions[static_cast<size_t>(i)].id == liveId) push(i);
    for (int i = 0; i < n; ++i)
        if (d.favoriteSessionIds.count(d.sessions[static_cast<size_t>(i)].id)) push(i);
    std::vector<int> byAge(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) byAge[static_cast<size_t>(i)] = i;
    std::stable_sort(byAge.begin(), byAge.end(), [&](int a, int b) {
        return d.sessions[static_cast<size_t>(a)].updated > d.sessions[static_cast<size_t>(b)].updated;
    });
    for (int i : byAge) push(i);
    return out;
}

inline std::string sessionTitle(const SessionInfo& s) {
    const std::string t = oneLine(s.title, 200);
    return t.empty() ? "untitled" : t;
}

// ── How an open session stands: one word and one mark, the same everywhere ──

struct LiveMark {
    std::string mark, word;
    inkcell::Style style;
};

inline LiveMark liveMark(const LiveRow& r, int64_t now) {
    switch (r.state) {
        case LiveState::Waiting: return {"?", "asks", th::amber()};
        case LiveState::Running: return {spin(now), "live", th::green()};
        case LiveState::Stopping: return {spin(now), "ending", th::muted()};
        default: break;
    }
    if (r.unseen && r.failed) return {"●", "failed", th::red()};
    if (r.unseen) return {"●", "done", th::cyan()};
    return {"●", "open", th::green_soft()};
}

// "2 live   1 asks   1 open", in the order of what needs you.
inline std::string openSummary(const std::vector<LiveRow>& open, const std::string& gap) {
    std::string out;
    for (const char* word : {"asks", "live", "ending", "failed", "done", "open"}) {
        int n = 0;
        for (const auto& r : open) n += liveMark(r, 0).word == word;
        if (n) out += (out.empty() ? "" : gap) + std::to_string(n) + " " + (n > 1 && std::string(word) == "asks" ? "ask" : word);
    }
    return out;
}

// ── Snapshot ────────────────────────────────────────────────────────────

struct HomeSnap {
    const model::DashboardState* d = nullptr;
    int64_t now = 0;
    std::time_t wall = 0;
    float seconds = 0.f;
    bool focus = true, live = false, stalled = false;
    int cursor = 0;
    float ease = 1.f;
    std::string agent, model, activeId, status, asked;
    int64_t turnMs = 0, quietMs = 0;
    int step = 0, steps = 0, pending = 0;
    long long tokens = 0, promptTokens = 0, cachedTokens = 0;
    int ctxUsed = 0, ctxMax = 0;
    double cost = 0;
    bool wired = false;
    std::vector<int> recents;
    std::vector<std::pair<std::string, int>> kinds;
    model::WorkflowRunState wf;
    Logo logo = Logo::Big;
    std::vector<Panel> panels;  // the ones with something to show
    Machine machine;
    Repo repo;
    bool typing = false;
    std::string draft;
    int draftCursor = 0;

    const SessionInfo* selected() const {
        const int r = cursor - model::DashboardState::kHomeActionN;
        const int i = r >= 0 && r < static_cast<int>(recents.size()) ? r : 0;
        return recents.empty() ? nullptr
                               : &d->sessions[static_cast<size_t>(recents[static_cast<size_t>(i)])];
    }
};

inline std::string tokens(long long n) {
    std::string s = formatTokensShort(n);
    const size_t dot = s.find(".0");
    if (dot != std::string::npos) {
        size_t e = dot + 1;
        while (e < s.size() && s[e] == '0') ++e;
        if (e >= s.size() || !std::isdigit(static_cast<unsigned char>(s[e]))) s.erase(dot, e - dot);
    }
    return s;
}

inline std::string clockText(std::time_t t) {
    std::tm tm{};
    localtime_r(&t, &tm);
    char b[8];
    std::strftime(b, sizeof(b), "%H:%M", &tm);
    return b;
}
inline std::string dateText(std::time_t t) {
    std::tm tm{};
    localtime_r(&t, &tm);
    char b[40];
    std::strftime(b, sizeof(b), "%A %-d %B", &tm);
    return b;
}

// ── Blocks ──────────────────────────────────────────────────────────────

inline void heading(Surface& s, Rect r, const std::string& title, const std::string& right = {}) {
    const int x = th::inkFit(s, r.x, r.y, r.w, title, th::muted());
    th::inkRight(s, r.right(), r.y, right, th::dim(), x + 2);
}

// `list` is where the rows are, so the bar never leaves them on its way.
inline void selectBar(Surface& s, Rect r, Rect list) {
    const int y = fx::listBar().draw(s, r, list, .13f);
    th::ink(s, {r.x, y}, "▌", th::cyan());
}

// Thin gauge, one row. The marker is where trimming starts.
inline void gauge(Surface& s, int x, int y, int w, float frac, inkcell::Style on, float arm = -1.f) {
    if (w < 4) return;
    const int fill = frac <= 0.f ? 0 : std::max(1, static_cast<int>(frac * static_cast<float>(w) + .5f));
    auto off = th::dim();
    off.fg = th::mix(th::panel_bg().bg, off.fg, .45f);
    for (int i = 0; i < w; ++i) th::ink(s, {x + i, y}, "━", i < fill ? on : off);
    if (arm >= 0.f && arm <= 1.f)
        th::ink(s, {x + std::min(w - 1, static_cast<int>(arm * static_cast<float>(w))), y}, "╋", th::amber_soft());
}

inline void drawPrompt(Surface& s, Rect r, const HomeSnap& S) {
    if (r.w < 10 || r.h < 1) return;
    th::lift(s, r, 1.f, S.typing ? .12f : .065f);
    const int y = r.y + r.h / 2, x = r.x + 2, w = r.w - 4;
    for (int yy = r.y; yy < r.bottom(); ++yy)
        th::ink(s, {r.x, yy}, "▌", S.typing ? th::green() : S.live ? th::green_soft() : th::cyan_soft());
    th::ink(s, {x, y}, "›", S.typing ? th::green() : th::cyan_soft());
    const int tx = x + 2, tw = w - 2;
    if (S.typing || !S.draft.empty()) {
        const int lim = S.typing ? r.right() - 2 : th::inkRight(s, r.right() - 2, y, "draft", th::dim(), tx + 12);
        // Show the part around the cursor: the line the cursor is on, from its end.
        const int c = std::max(0, std::min(S.draftCursor, static_cast<int>(S.draft.size())));
        std::string left = oneLine(S.draft.substr(0, static_cast<size_t>(c)), 4000);
        if (c > 0 && S.draft[static_cast<size_t>(c - 1)] == ' ' && (left.empty() || left.back() != ' ')) left += ' ';
        const std::string tail = oneLine(S.draft.substr(static_cast<size_t>(c)), 4000);
        const int room = std::max(4, lim - tx - 2);
        while (txt::display_width(left) > room - 1 && !left.empty()) {
            left.erase(0, 1);
            while (!left.empty() && (static_cast<unsigned char>(left[0]) & 0xC0) == 0x80) left.erase(0, 1);
        }
        int cx = th::ink(s, {tx, y}, left, th::text());
        if (S.typing) {
            auto cur = th::bright();
            cur.bg = th::bright().fg;
            cur.fg = th::base_bg().bg;
            s.put({cx, y}, " ", cur);
            ++cx;
        }
        th::inkFit(s, cx, y, tx + room - cx, tail, th::text());
        return;
    }
    const std::string ask = S.live ? "Steer the running turn" : "Ask " + S.agent + " something";
    const int end = th::inkFit(s, tx, y, tw, ask, th::muted());
}

inline void drawActions(Surface& s, Rect r, const HomeSnap& S) {
    if (r.w < 12 || r.h < 1) return;
    int full = 0;
    for (const char* a : kHomeActions) full += txt::display_width(a) + 4;
    const bool labels = full - 2 <= r.w;
    int x = r.x;
    for (int i = 0; i < 4; ++i) {
        const bool on = S.focus && !S.typing && S.cursor == i;
        std::string label = kHomeActions[i];
        if (!labels) label = label.substr(0, label.find(' '));
        const int w = txt::display_width(label) + 2;
        if (x + w > r.right() + 1) break;
        if (on) th::lift(s, {x, r.y, w, 1}, .4f + .6f * S.ease, .2f);
        th::ink(s, {x + 1, r.y}, label, on ? th::bright() : th::muted());
        x += w + (labels ? 2 : 1);
    }
}

inline void drawNow(Surface& s, Rect r, const HomeSnap& S) {
    if (r.h < 1 || r.w < 16) return;
    const bool wfOnly = !S.live && S.wf.live;
    const auto st = S.stalled ? th::amber() : th::green();
    int x = th::ink(s, {r.x, r.y}, S.stalled ? "▲" : spin(S.now), st) + 1;
    std::string head, tail;
    if (wfOnly) {
        head = S.wf.name.empty() ? "workflow" : S.wf.name;
        tail = "step " + std::to_string(S.wf.currentIdx + 1) + " of " + std::to_string(S.wf.steps.size()) +
               "   " + fmtSpan(static_cast<int64_t>(S.wf.elapsedMs));
    } else {
        head = S.stalled ? "No tokens for " + fmtSpan(S.quietMs) : (S.status.empty() ? "Working" : S.status);
        if (!S.stalled && !head.empty()) head[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(head[0])));
        tail = fmtSpan(S.turnMs);
        if (S.steps > 0) tail = "step " + std::to_string(std::max(1, S.step)) + " of " + std::to_string(S.steps) + "   " + tail;
        if (S.pending > 0) tail = plural(S.pending, "tool") + " open   " + tail;
    }
    const int lim = th::inkRight(s, r.right(), r.y, tail, th::muted(), x + 12);
    th::inkFit(s, x, r.y, lim - x - 2, head, st);
    if (r.h >= 2) {
        const int at = S.wf.currentIdx;
        const std::string line = !wfOnly ? S.asked : at >= 0 && at < static_cast<int>(S.wf.steps.size()) ? S.wf.steps[static_cast<size_t>(at)].name : "";
        th::inkFit(s, r.x + 2, r.y + 1, r.w - 4, oneLine(line), th::dim());
    }
}

inline int firstRecent(int total, int rows, int sel) {
    return total <= rows ? 0 : std::max(0, std::min(sel - rows / 2, total - rows));
}

inline void drawRecents(Surface& s, Rect r, const HomeSnap& S) {
    if (r.w < 14 || r.h < 1) return;
    int y = r.y;
    int roots = 0;
    for (const auto& se : S.d->sessions) roots += se.isSubagent() ? 0 : 1;
    if (r.h >= 3) {
        heading(s, {r.x + 1, y, r.w - 2, 1}, "Recent", roots ? plural(roots, "session") : "");
        ++y;
    }
    const int rows = r.bottom() - y, total = static_cast<int>(S.recents.size());
    if (!total) {
        th::inkFit(s, r.x + 1, y, r.w - 2, "Nothing yet. Ask for something above.", th::dim());
        return;
    }
    const int sel = S.cursor - model::DashboardState::kHomeActionN;
    const int start = firstRecent(total, rows, std::max(0, sel));
    const bool cols = r.w >= 54;
    const int agentW = cols ? std::min(14, r.w / 5) : 0;
    for (int i = start; i < total && y < r.bottom(); ++i, ++y) {
        const auto& se = S.d->sessions[static_cast<size_t>(S.recents[static_cast<size_t>(i)])];
        const bool on = S.focus && !S.typing && sel == i;
        const LiveRow* open = S.d->openRow(se.id);
        const LiveMark m = open ? liveMark(*open, S.now) : LiveMark{};
        if (on) selectBar(s, {r.x, y, r.w, 1}, {r.x, r.y + (r.h >= 3), r.w, r.h - (r.h >= 3)});
        int rx = r.right() - 1;
        th::inkRight(s, rx, y, open ? m.word : shortAge(parseIso(se.updated), S.wall), open ? m.style : th::dim());
        rx -= 8;
        if (cols) {
            th::inkRight(s, rx, y, std::to_string(se.turnCount), th::dim());
            rx -= 5 + agentW;
            th::inkFit(s, rx, y, agentW, se.agentName, th::dim());
            rx -= 1;
        }
        const bool star = S.d->favoriteSessionIds.count(se.id) > 0;
        int x = r.x + 2;
        if (const int n = S.d->openNumber(se.id)) x = th::ink(s, {x, y}, std::to_string(n) + " ", th::dim());
        if (open) x = th::ink(s, {x, y}, m.mark + " ", m.style);
        if (star) x = th::ink(s, {x, y}, "★ ", th::amber());
        const auto st = on ? th::bright() : open ? th::text() : th::text().with_fg(th::mix(th::muted().fg, th::text().fg, .55f));
        th::inkFit(s, x, y, rx - x - 1, sessionTitle(se), st);
    }
    if (start + rows < total) th::inkRight(s, r.right(), r.bottom() - 1, "↓", th::cyan_soft());
    if (start > 0) th::inkRight(s, r.right(), r.y + (r.h >= 3 ? 1 : 0), "↑", th::cyan_soft());
}

// Wrapped paragraph text; returns the next free row.
inline int paragraph(Surface& s, int x, int y, int w, int maxRows, const std::string& body, inkcell::Style st) {
    int row = 0;
    std::string line;
    auto flush = [&](const std::string& l, bool last) {
        if (row >= maxRows) return;
        th::inkFit(s, x, y + row, w, last ? l + " …" : l, st);
        ++row;
    };
    size_t pos = 0;
    while (pos <= body.size() && row < maxRows) {
        size_t nl = body.find('\n', pos);
        if (nl == std::string::npos) nl = body.size();
        line = body.substr(pos, nl - pos);
        pos = nl + 1;
        // Markdown scaffolding reads as noise in a preview.
        if (line.rfind("```", 0) == 0 || line.rfind("|--", 0) == 0) continue;
        while (!line.empty() && line[0] == '#') line.erase(0, 1);
        for (const char* m : {"**", "`"})
            for (size_t k; (k = line.find(m)) != std::string::npos;) line.erase(k, std::char_traits<char>::length(m));
        if (txt::display_width(line) == 0) {
            if (row > 0 && row < maxRows - 1) ++row;
            continue;
        }
        const auto wrapped = txt::wrap_words(line, w);
        for (const auto& l : wrapped) {
            const bool more = row == maxRows - 1 && pos < body.size();
            flush(l, more && txt::display_width(l) < w - 2);
        }
    }
    return y + row;
}

// What was asked last, and the answer.
inline void drawExchange(Surface& s, Rect r, const SessionInfo& se) {
    const SessionPreview p = previewCache().get(se.id, se.updated);
    if (!p.ready) return;
    int y = r.y;
    if (!p.asked.empty()) {
        th::ink(s, {r.x, y}, "›", th::cyan_soft());
        y = paragraph(s, r.x + 2, y, r.w - 2, r.h >= 8 ? 3 : r.h >= 4 ? 2 : 1, p.asked, th::text());
        if (r.bottom() - y >= 3) ++y;
    }
    if (r.bottom() - y >= 1 && !p.answered.empty())
        paragraph(s, r.x + 2, y, r.w - 2, r.bottom() - y, p.answered, th::muted());
}

inline void drawPreview(Surface& s, Rect r, const HomeSnap& S) {
    if (r.w < 20 || r.h < 3) return;
    const SessionInfo* se = S.selected();
    if (!se) return;
    int y = r.y;
    const bool active = se->id == S.activeId;
    const std::string meta = se->agentName + "   " + se->model + "   " + plural(static_cast<long long>(se->turnCount), "turn");
    th::inkFit(s, r.x, y++, r.w, sessionTitle(*se), th::bright());
    th::inkFit(s, r.x, y++, r.w, meta, th::dim());
    if (active && S.wired && S.ctxUsed > 0 && r.bottom() - y >= 4 && r.w >= 34) {
        const float f = static_cast<float>(S.ctxUsed) / static_cast<float>(std::max(1, S.ctxMax));
        const std::string lab = tokens(S.ctxUsed) + " of " + tokens(S.ctxMax);
        int x = th::ink(s, {r.x, y}, lab, th::muted()) + 1;
        std::string right = S.cost > 0 ? formatUsd(S.cost) : "";
        if (S.promptTokens > 0)
            right += (right.empty() ? "" : "   ") + std::to_string(S.cachedTokens * 100 / std::max<long long>(1, S.promptTokens)) + "% cached";
        const int lim = right.empty() ? r.right() : th::inkRight(s, r.right(), y, right, th::dim(), x + 8) - 2;
        gauge(s, x, y, std::min(30, lim - x), f, f > .9f ? th::red() : f > .7f ? th::amber() : th::cyan_soft());
        ++y;
    }
    if (r.bottom() - y >= 3) ++y;
    if (r.bottom() > y) drawExchange(s, {r.x, y, r.w, r.bottom() - y}, *se);
}

// Turns per day, last two weeks. Real counts: a session's turns land on the
// day it was last touched.
inline void drawWeek(Surface& s, Rect r, const HomeSnap& S) {
    if (r.w < 30 || r.h < 5) return;
    const int days = r.w >= 42 ? 14 : 7;
    std::vector<int> v(static_cast<size_t>(days), 0);
    std::tm today{};
    localtime_r(&S.wall, &today);
    today.tm_hour = today.tm_min = today.tm_sec = 0;
    const std::time_t midnight = std::mktime(&today);
    int total = 0;
    for (const auto& se : S.d->sessions) {
        const std::time_t t = parseIso(se.updated);
        if (t <= 0 || se.isSubagent()) continue;
        const int ago = t >= midnight ? 0 : static_cast<int>((midnight - t) / 86400) + 1;
        if (ago < days) {
            v[static_cast<size_t>(days - 1 - ago)] += static_cast<int>(se.turnCount);
            total += static_cast<int>(se.turnCount);
        }
    }
    if (!total) return;  // a fresh install has no week to show
    heading(s, r, days == 14 ? "Two weeks" : "This week", plural(total, "turn"));
    const int rows = r.h - 2, slot = r.w / days, bw = std::max(1, slot - 1);
    int peak = 1;
    for (int n : v) peak = std::max(peak, n);
    static const char* k[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    for (int i = 0; i < days; ++i) {
        const int x = r.x + i * slot, n = v[static_cast<size_t>(i)];
        const int lvl = n ? std::max(1, n * rows * 8 / peak) : 0;
        const bool now = i == days - 1;
        for (int row = 0; row < rows; ++row) {
            const int cell = lvl - (rows - 1 - row) * 8;
            auto st = now ? th::cyan() : th::violet_soft();
            st.fg = th::mix(st.fg, th::bright().fg, .25f * (1.f - static_cast<float>(row) / static_cast<float>(rows)));
            for (int b = 0; b < bw; ++b) {
                if (cell > 0) th::ink(s, {x + b, r.y + 1 + row}, k[std::min(8, cell) - 1], st);
                else if (row == rows - 1) {
                    auto base = th::dim();
                    base.fg = th::mix(th::panel_bg().bg, base.fg, .5f);
                    th::ink(s, {x + b, r.y + 1 + row}, "▁", base);
                }
            }
        }
        std::time_t dt = midnight - static_cast<std::time_t>(days - 1 - i) * 86400 + 43200;
        std::tm tm{};
        localtime_r(&dt, &tm);
        static const char* wd[] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
        th::inkFit(s, x, r.bottom() - 1, std::max(1, std::min(2, slot)), wd[tm.tm_wday], now ? th::cyan() : th::dim());
    }
}

inline std::string relicText(const HomeSnap& S) {
    if (S.d->relicHealth.empty()) return {};
    int up = 0;
    for (const auto& kv : S.d->relicHealth) up += kv.second ? 1 : 0;
    return std::to_string(up) + " of " + plural(static_cast<long long>(S.d->relicHealth.size()), "relic") + " up";
}

inline void drawFoot(Surface& s, Rect r, const HomeSnap& S) {
    if (r.h < 1) return;
    int x = r.x + 1;
    for (const auto& [kind, n] : S.kinds) {
        const std::string num = std::to_string(n), lab = n == 1 ? kind : kind + (kind.back() == 's' ? "es" : "s");
        if (x + static_cast<int>(num.size() + lab.size()) + 1 > r.right()) break;
        x = th::ink(s, {x, r.y}, num, th::kindAccent(kind, false));
        x = th::ink(s, {x + 1, r.y}, lab, th::dim()) + 3;
    }
    th::inkRight(s, r.right() - 1, r.y, relicText(S), th::green_soft(), x);
}

inline void drawSide(Surface& s, Rect r, const HomeSnap& S) {
    if (r.w < 20 || r.h < 3) return;
    int total = 0, peak = 1;
    for (const auto& kv : S.kinds) { total += kv.second; peak = std::max(peak, kv.second); }
    heading(s, r, "Modules", std::to_string(total));
    int y = r.y + 1;
    for (const auto& [kind, n] : S.kinds) {
        if (y >= r.bottom()) return;
        th::inkFit(s, r.x, y, 10, kind, th::muted());
        gauge(s, r.x + 11, y, r.w - 17, static_cast<float>(n) / static_cast<float>(peak), th::kindAccent(kind, false));
        th::inkRight(s, r.right(), y, std::to_string(n), th::text());
        ++y;
    }
    const std::string rel = relicText(S);
    if (!rel.empty() && y + 1 < r.bottom()) th::inkFit(s, r.x, y + 1, r.w, rel, th::green_soft());
}

// ── Panels ──────────────────────────────────────────────────────────────

inline std::string bytes(double b) {
    char out[24];
    const char* unit[] = {"B", "KB", "MB", "GB", "TB"};
    int i = 0;
    while (b >= 1000 && i < 4) b /= 1024, ++i;
    std::snprintf(out, sizeof out, b < 10 && i > 2 ? "%.1f %s" : "%.0f %s", b, unit[i]);
    return out;
}

inline inkcell::Style heat(float f) { return f > .9f ? th::red() : f > .7f ? th::amber() : th::cyan_soft(); }

inline void drawRepo(Surface& s, Rect r, const HomeSnap& S) {
    const Repo& g = S.repo;
    std::string state;
    auto say = [&](int n, const std::string& what) { if (n) state += (state.empty() ? "" : ", ") + std::to_string(n) + " " + what; };
    say(g.changed, "changed");
    say(g.ahead, "to push");
    say(g.behind, "to pull");
    const int lim = th::inkRight(s, r.right(), r.y, state.empty() ? "clean" : state, state.empty() ? th::dim() : th::amber_soft(), r.x + 12);
    const int x = th::inkFit(s, r.x, r.y, lim - r.x - 2, g.name, th::muted());
    th::inkFit(s, x + 2, r.y, lim - x - 4, g.branch, th::cyan_soft());
    int y = r.y + 1;
    for (const auto& c : g.log) {
        if (y >= r.bottom()) break;
        th::ink(s, {r.x, y}, c.pushed ? "●" : "○", c.pushed ? th::dim() : th::amber_soft());
        const int end = th::inkRight(s, r.right(), y, shortAge(c.at, S.wall), th::dim());
        th::inkFit(s, r.x + 2, y, end - r.x - 4, c.what, y == r.y + 1 ? th::text() : th::muted());
        ++y;
    }
}

inline void drawMachine(Surface& s, Rect r, const HomeSnap& S) {
    const Machine& m = S.machine;
    const long long up = m.up;
    const std::string since = up >= 86400 ? plural(up / 86400, "day") : up >= 3600 ? plural(up / 3600, "hour") : plural(up / 60, "minute");
    heading(s, r, m.host.empty() ? "This machine" : m.host, up > 0 ? "up " + since : "");
    // Processor over time, newest on the right.
    const int ch = std::max(2, std::min(4, r.h - (m.gpu >= 0 ? 7 : 5) - 2)), n = static_cast<int>(m.cpu.size());
    static const char* k[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    auto base = th::dim();
    base.fg = th::mix(th::panel_bg().bg, base.fg, .4f);
    // A quiet machine gets a smaller scale, so its graph has a shape; the colour
    // still says how busy it really is.
    float peak = 0.f;
    for (int i = std::max(0, n - r.w); i < n; ++i) peak = std::max(peak, m.cpu[static_cast<size_t>(i)]);
    const float top = peak > .5f ? 1.f : peak > .25f ? .5f : peak > .1f ? .25f : .1f;
    for (int i = 0; i < r.w; ++i) {
        const int at = n - r.w + i;
        // Before the first reading there is nothing to know: carry it back flat.
        const float f = n == 0 ? -1.f : m.cpu[static_cast<size_t>(std::max(0, at))];
        const int lvl = f < 0 ? 0 : std::max(1, static_cast<int>(std::lround(std::min(1.f, f / top) * static_cast<float>(ch) * 8.f)));
        auto st = heat(f);
        st.fg = th::mix(th::panel_bg().bg, st.fg, at < 0 ? .18f : .45f + .5f * static_cast<float>(i) / static_cast<float>(r.w));
        for (int row = 0; row < ch; ++row) {
            const int cell = lvl - (ch - 1 - row) * 8;
            if (cell > 0) th::ink(s, {r.x + i, r.y + 1 + row}, k[std::min(8, cell) - 1], st);
            else if (row == ch - 1) th::ink(s, {r.x + i, r.y + 1 + row}, "▁", base);
        }
    }
    int y = r.y + 1 + ch;
    auto row = [&](const std::string& name, float f, const std::string& what) {
        if (y >= r.bottom()) return;
        th::inkFit(s, r.x, y, 11, name, th::muted());
        const int end = th::inkRight(s, r.right(), y, what, th::text());
        gauge(s, r.x + 11, y, end - r.x - 13, f, heat(f));
        ++y;
    };
    char b[48];
    const float cpu = n ? m.cpu.back() : 0.f;
    std::snprintf(b, sizeof b, "%.0f%%", cpu * 100.f);
    row("Processor", cpu, b);
    if (m.memAll > 0) row("Memory", static_cast<float>(m.memUsed / m.memAll), bytes(m.memUsed) + " of " + bytes(m.memAll));
    if (m.gpu >= 0) {
        std::snprintf(b, sizeof b, "%.0f%%", m.gpu * 100.f);
        row("Graphics", m.gpu, b);
        if (m.vramAll > 0) row("Its memory", static_cast<float>(m.vramUsed / m.vramAll), bytes(m.vramUsed) + " of " + bytes(m.vramAll));
    }
    if (m.diskAll > 0) row("Disk", static_cast<float>(m.diskUsed / m.diskAll), bytes(m.diskAll - m.diskUsed) + " free");
    if (m.cores > 0) {
        std::snprintf(b, sizeof b, "%.1f  %.1f  %.1f", m.load[0], m.load[1], m.load[2]);
        row("Load", std::min(1.f, m.load[0] / static_cast<float>(m.cores)), b);
    }
}

// Turns per day as a calendar: one column a week, Monday on top, as many weeks as fit.
inline void drawDays(Surface& s, Rect r, const HomeSnap& S) {
    const int weeks = std::min(53, (r.w - 3) / 2);
    std::tm today{};
    localtime_r(&S.wall, &today);
    today.tm_hour = 12, today.tm_min = today.tm_sec = 0;
    const std::time_t noon = std::mktime(&today);
    const int wd = (today.tm_wday + 6) % 7, days = (weeks - 1) * 7 + wd + 1;
    std::vector<int> v(static_cast<size_t>(weeks * 7), 0);
    int total = 0, active = 0, peak = 1;
    for (const auto& se : S.d->sessions) {
        const std::time_t t = parseIso(se.updated);
        if (t <= 0 || se.isSubagent()) continue;
        std::tm at{};
        localtime_r(&t, &at);
        at.tm_hour = 12, at.tm_min = at.tm_sec = 0;
        const int ago = static_cast<int>(std::lround(std::difftime(noon, std::mktime(&at)) / 86400.0));
        if (ago < 0 || ago >= days) continue;
        v[static_cast<size_t>(days - 1 - ago)] += static_cast<int>(se.turnCount);
        total += static_cast<int>(se.turnCount);
    }
    for (const int n : v) peak = std::max(peak, n), active += n > 0;
    heading(s, r, weeks > 26 ? "The last year" : "The last " + std::to_string(weeks) + " weeks", plural(total, "turn") + " on " + plural(active, "day"));
    int month = -1, free = r.x + 3;
    for (int w = 0; w < weeks; ++w) {
        const int x = r.x + 3 + w * 2;
        for (int d = 0; d < 7; ++d) {
            const int i = w * 7 + d;
            if (i >= days || r.y + 2 + d >= r.bottom()) break;
            const int n = v[static_cast<size_t>(i)];
            auto st = th::dim();
            st.fg = n ? th::mix(th::violet_soft().fg, th::cyan().fg, static_cast<float>(n) / static_cast<float>(peak)) : th::mix(th::panel_bg().bg, st.fg, .32f);
            if (n) st.fg = th::mix(th::panel_bg().bg, st.fg, .5f + .5f * std::sqrt(static_cast<float>(n) / static_cast<float>(peak)));
            if (i == days - 1) st.fg = th::mix(st.fg, th::bright().fg, .6f);
            th::ink(s, {x, r.y + 2 + d}, "■", st);
        }
        const std::time_t at = noon - static_cast<std::time_t>(days - 1 - w * 7) * 86400;
        std::tm tm{};
        localtime_r(&at, &tm);
        if (tm.tm_mon != month && x >= free && x + 3 <= r.right()) {
            char m[8];
            std::strftime(m, sizeof m, "%b", &tm);
            if (month >= 0 || tm.tm_mday < 22) th::ink(s, {x, r.y + 1}, m, th::dim()), free = x + 4;
            month = tm.tm_mon;
        }
    }
    static const char* name[] = {"Mo", "", "We", "", "Fr", "", "Su"};
    for (int d = 0; d < 7 && r.y + 2 + d < r.bottom(); ++d) th::ink(s, {r.x, r.y + 2 + d}, name[d], th::dim());
}

inline std::vector<std::pair<std::string, long long>> turnsByAgent(const model::DashboardState& d) {
    std::vector<std::pair<std::string, long long>> v;
    for (const auto& se : d.sessions) {
        const std::string name = se.isSubagent() ? se.subName : se.agentName;
        if (name.empty() || !se.turnCount) continue;
        auto it = std::find_if(v.begin(), v.end(), [&](const auto& e) { return e.first == name; });
        if (it == v.end()) v.emplace_back(name, static_cast<long long>(se.turnCount));
        else it->second += static_cast<long long>(se.turnCount);
    }
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    return v;
}

inline void drawAgents(Surface& s, Rect r, const HomeSnap& S) {
    const auto v = turnsByAgent(*S.d);
    heading(s, r, "Who does the work", v.empty() ? "" : "turns");
    int y = r.y + 1;
    for (const auto& [name, n] : v) {
        if (y >= r.bottom()) break;
        const int nw = std::min(18, r.w / 3);
        th::inkFit(s, r.x, y, nw, name, th::muted());
        gauge(s, r.x + nw + 1, y, r.w - nw - 8, static_cast<float>(n) / static_cast<float>(v.front().second), th::violet_soft());
        th::inkRight(s, r.right(), y, std::to_string(n), th::text());
        ++y;
    }
}

inline void drawPanel(Surface& s, Rect r, Panel p, const HomeSnap& S) {
    switch (p) {
        case Panel::Repo: drawRepo(s, r, S); break;
        case Panel::Machine: drawMachine(s, r, S); break;
        case Panel::Days: drawDays(s, r, S); break;
        case Panel::Agents: drawAgents(s, r, S); break;
    }
}

// ── Tape ────────────────────────────────────────────────────────────────

// Log axis: the last hour gets as much room as the last week.
inline float tapePos(double ageSec) {
    const double a = std::max(60.0, ageSec) / 60.0;                // minutes
    return static_cast<float>(1.0 - std::min(1.0, std::log(a) / std::log(60.0 * 24 * 30)));  // 30 days
}

inline void drawTape(Surface& s, const HomeLayout& L, const HomeSnap& S) {
    const Rect r = L.recents;
    if (r.h < 1 || r.w < 30) return;
    const int x0 = r.x + 2, span = r.w - 6;
    auto at = [&](double age) { return x0 + static_cast<int>(tapePos(age) * static_cast<float>(span) + .5f); };
    struct Tick { double age; const char* lab; };
    static const Tick ticks[] = {{60, "now"}, {3600, "1h"}, {6 * 3600, "6h"}, {86400, "1d"}, {3 * 86400, "3d"},
                                 {7 * 86400, "1w"}, {30 * 86400, "1mo"}};
    auto grid = th::dim();
    grid.fg = th::mix(th::panel_bg().bg, grid.fg, .38f);
    for (const auto& t : ticks) {
        const int x = at(t.age);
        if (L.axis.h) th::inkRight(s, x + txt::display_width(t.lab), L.axis.y, t.lab, t.age == 60 ? th::cyan_soft() : th::dim());
        for (int y = r.y; y < r.bottom(); ++y) th::ink(s, {x, y}, "┊", grid);
    }
    const int total = static_cast<int>(S.recents.size()), sel = S.cursor - model::DashboardState::kHomeActionN;
    const int start = firstRecent(total, r.h, std::max(0, sel));
    int peak = 1;
    for (int i : S.recents) peak = std::max<int>(peak, static_cast<int>(S.d->sessions[static_cast<size_t>(i)].turnCount));
    for (int i = start, y = r.y; i < total && y < r.bottom(); ++i, ++y) {
        const auto& se = S.d->sessions[static_cast<size_t>(S.recents[static_cast<size_t>(i)])];
        const bool on = S.focus && !S.typing && sel == i, active = se.id == S.activeId;
        if (on) selectBar(s, {r.x, y, r.w, 1}, r);
        const double age = std::difftime(S.wall, parseIso(se.updated));
        const int x = at(age);
        // Length is work done, not duration: turns against the busiest session.
        const int len = std::max(1, static_cast<int>(se.turnCount) * std::min(18, r.w / 6) / peak);
        const auto st = active ? th::green() : on ? th::cyan() : th::violet_soft();
        int bx = std::max(x0, x - len + 1);
        for (int k = bx; k <= x; ++k) th::ink(s, {k, y}, "━", st);
        th::ink(s, {x, y}, "●", st);
        const std::string title = sessionTitle(se);
        const int tw = txt::display_width(title) + 2 + txt::display_width(se.agentName);
        const auto tst = on ? th::bright() : th::text().with_fg(th::mix(th::muted().fg, th::text().fg, .5f));
        if (x + 3 + tw <= r.right() - 1) {
            const int e = th::ink(s, {x + 2, y}, title, tst);
            th::ink(s, {e + 2, y}, se.agentName, th::dim());
        } else {
            const int e = th::inkRight(s, bx - 1, y, txt::truncate(title, std::max(1, bx - x0 - 2)), tst, x0);
            if (e - txt::display_width(se.agentName) - 2 > x0) th::inkRight(s, e - 2, y, se.agentName, th::dim(), x0);
        }
    }
    if (!total) th::inkFit(s, x0, r.y, span, "Nothing on the tape yet. Ask for something above.", th::muted());
}

// ── Page ────────────────────────────────────────────────────────────────

inline HomeNeeds needsOf(const HomeSnap& S) {
    HomeNeeds n;
    n.live = S.live || S.wf.live;
    n.sessions = static_cast<int>(S.recents.size());
    n.markW = gfx::pixelTextWidth(kMark);
    n.clockW = gfx::pixelTextWidth("00:00");
    n.panels = static_cast<int>(S.panels.size());
    n.logo = S.logo;
    return n;
}

inline HomeLayout drawHomePage(Surface& s, Rect frame, HomeStyle style, const HomeSnap& S, float enter = 1.f) {
    const HomeLayout L = solveHome(frame, style, needsOf(S));
    if (L.mark.h) gfx::drawPixelText(s, L.mark.x, L.mark.y, kMark, L.markScale, S.seconds, S.live, enter);
    if (L.clock.h) {
        const std::string t = clockText(S.wall);
        const int w = gfx::pixelTextWidth(t, L.clockScale);
        const bool quiet = style == HomeStyle::Quiet;
        gfx::drawPixelText(s, quiet ? L.clock.x + (L.clock.w - w) / 2 : L.clock.right() - w, L.clock.y, t, L.clockScale,
                           S.seconds, S.live, quiet ? enter : enter * .55f);
        if (quiet) {
            const std::string d = dateText(S.wall);
            th::inkFit(s, frame.x + (frame.w - txt::display_width(d)) / 2, L.clock.bottom() + 1, frame.w, d, th::muted());
        }
    }
    if (L.now.h) drawNow(s, L.now, S);
    if (L.prompt.h) drawPrompt(s, L.prompt, S);
    if (L.actions.h) drawActions(s, L.actions, S);
    if (style == HomeStyle::Tape) drawTape(s, L, S);
    else if (L.recents.h) drawRecents(s, L.recents, S);
    if (L.preview.h) drawPreview(s, L.preview, S);
    if (L.week.h) drawWeek(s, L.week, S);
    if (L.side.h) drawSide(s, L.side, S);
    if (L.foot.h) drawFoot(s, L.foot, S);
    for (size_t i = 0; i < S.panels.size(); ++i)
        if (L.panel[i].h) drawPanel(s, L.panel[i], S.panels[i], S);
    return L;
}

// ── Idle ────────────────────────────────────────────────────────────────

// Drawn over the whole terminal. The status row says the one thing worth
// walking back for: a running turn, or what was open last.
inline void drawIdle(Surface& s, const HomeSnap& S) {
    const Rect b = s.bounds();
    const IdleLayout L = solveIdle(b.w, b.h, gfx::pixelTextWidth("00:00"));
    const std::string t = clockText(S.wall);
    if (L.clock.h) {
        const int w = gfx::pixelTextWidth(t, L.scale);
        gfx::drawPixelText(s, L.clock.x + (L.clock.w - w) / 2, L.clock.y, t, L.scale, S.seconds, S.live);
    }
    auto centre = [&](Rect r, const std::string& str, inkcell::Style st) {
        const std::string line = txt::truncate(str, std::max(1, r.w - 4));
        th::ink(s, {r.x + (r.w - txt::display_width(line)) / 2, r.y}, line, st);
    };
    if (L.date.h) centre(L.date, (L.clock.h ? "" : t + "   ") + dateText(S.wall), th::muted());
    if (!L.status.h) return;
    if (S.stalled) centre(L.status, "▲ No tokens for " + fmtSpan(S.quietMs), th::amber());
    else if (S.live) centre(L.status, std::string(spin(S.now)) + " " + S.agent + " is working   " + fmtSpan(S.turnMs), th::green());
    else if (S.wf.live) centre(L.status, std::string(spin(S.now)) + " " + S.wf.name + " is running", th::green());
    else if (const SessionInfo* se = S.selected())
        centre(L.status, sessionTitle(*se) + "   " + shortAge(parseIso(se->updated), S.wall), th::dim());
}

}  // namespace leviathan::ui::homeui
