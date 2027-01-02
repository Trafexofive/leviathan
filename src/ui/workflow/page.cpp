#include "page.hpp"

#include <algorithm>
#include <cmath>

#include "inkcell/text.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/workflows/plan.hpp"
#include "src/workflows/types.hpp"
#include "src/workflows/value.hpp"
#include "src/workflows/writer.hpp"

namespace leviathan::ui::flow {

using inkcell::Color;
using inkcell::Rect;
using inkcell::Style;
using inkcell::Surface;
using inkcell::text::display_width;
using inkcell::text::truncate;
using theme::ink;
using theme::inkFit;
using theme::inkRight;
using theme::mix;

Style styleOf(Look l, bool soft) {
    if (soft && l == Look::Fail) return theme::amber_soft();
    switch (l) {
        case Look::Running: return theme::cyan();
        case Look::Ok: return theme::green_soft();
        case Look::Fail: return theme::red();
        case Look::Wait: return theme::amber();
        case Look::Undone: return theme::amber_soft();
        default: return theme::dim();
    }
}

namespace {

Style plainOf(Style s) { s.bold = false; return s; }

Style kindStyle(const wf::Step& s) {
    switch (s.verb) {
        case wf::Verb::Agent: case wf::Verb::Llm: return theme::violet_soft();
        case wf::Verb::Ask: return theme::amber_soft();
        case wf::Verb::Tool: case wf::Verb::Relic: case wf::Verb::Feed: case wf::Verb::Workflow: return theme::cyan_soft();
        default: return theme::muted();
    }
}

void tint(Surface& s, Rect r, Color to, float amount) {
    const Rect c = s.clip_bounds();
    for (int y = std::max(r.y, c.y); y < std::min(r.bottom(), c.bottom()); ++y)
        for (int x = std::max(r.x, c.x); x < std::min(r.right(), c.right()); ++x) {
            auto st = s.cell({x, y}).style;
            st.bg = mix(st.bg, to, amount);
            s.restyle({x, y}, st);
        }
}

Color lightColor() { return theme::color(Color::rgb(190, 205, 220), Color::rgb(90, 220, 255)); }
void raise(Surface& s, Rect r, float amount) { tint(s, r, lightColor(), amount); }

std::string dur(double ms) {
    char b[24];
    if (ms < 1000) std::snprintf(b, sizeof b, "%.0fms", ms);
    else if (ms < 10000) std::snprintf(b, sizeof b, "%.1fs", ms / 1000);
    else if (ms < 60000) std::snprintf(b, sizeof b, "%.0fs", ms / 1000);
    else return wf::formatDuration(ms);
    return b;
}

float ease(float t) { t = std::max(0.f, std::min(1.f, t)); const float u = 1 - t; return 1 - u * u * u; }

const char* glyphOf(int mask) {
    static const char* g[16] = {" ", "╵", "╷", "│", "╴", "╯", "╮", "┤", "╶", "╰", "╭", "├", "─", "┴", "┬", "┼"};
    return g[mask & 15];
}

std::string firstLineOf(const std::string& s) {
    const size_t from = s.find_first_not_of(" \n\t\r");
    if (from == std::string::npos) return "";
    return s.substr(from, s.find('\n', from) - from);
}

// One cell per item of a loop, newest state.
void drawItems(Surface& s, int x, int y, int w, const RunView& run, const std::string& path, int picked, double now) {
    std::vector<Look> looks;
    for (const auto& k : run.items(path))
        if (k != path) looks.push_back(run.steps.at(k).look());
    const int want = std::max((int)looks.size(), run.planned(path));
    if (want <= 0) return;
    int done = 0;
    for (const Look l : looks) done += l == Look::Ok;
    const std::string count = std::to_string(done) + " of " + std::to_string(want);
    const int room = w - display_width(count) - 2;
    for (int i = 0; i < want && i < room; ++i) {
        const Look l = i < (int)looks.size() ? looks[(size_t)i] : Look::Idle;
        const bool dot = i == room - 1 && want > room;
        Style st = plainOf(styleOf(l));
        if (l == Look::Running) st.fg = mix(st.fg, lightColor(), .5f + .5f * (float)std::sin(now * 6));
        if (i == picked) st = theme::bright();
        ink(s, {x + i, y}, dot ? "…" : l == Look::Idle ? "▫" : "▪", st);
    }
    inkRight(s, x + w, y, count, theme::dim());
}

}  // namespace

const char* markOf(Look l, double now) {
    static const char* spin[] = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};
    switch (l) {
        case Look::Running: return spin[(int)(now * 12) % 10];
        case Look::Ok: return "✓";
        case Look::Fail: return "✗";
        case Look::Skip: return "–";
        case Look::Wait: return "?";
        case Look::Undone: return "↶";
        default: return "·";
    }
}

void lift(Surface& s, Rect r, float amount) { raise(s, r, amount); }

Look lookOf(const wf::RunInfo& r) {
    return r.status == "succeeded" ? Look::Ok : r.status == "running" ? Look::Running : r.status == "waiting" ? Look::Wait
         : r.status == "cancelled" ? Look::Skip : Look::Fail;
}

void drawHistory(Surface& s, Rect r, const std::vector<wf::RunInfo>& runs, int selected) {
    static const char* bars[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    const int n = std::min((int)runs.size(), r.w / 2);
    double most = 1;
    for (int i = 0; i < n; ++i) most = std::max(most, runs[(size_t)i].ms);
    for (int i = 0; i < n; ++i) {
        const auto& run = runs[(size_t)i];
        const int x = r.x + (n - 1 - i) * 2;
        // Lengths span from milliseconds to hours, so their order counts, not their size.
        const double part = std::log1p(run.ms) / std::log1p(most);
        int eighths = std::max(1, (int)std::lround(part * r.h * 8));
        Style st = plainOf(styleOf(lookOf(run)));
        if (i == selected) st = theme::bright();
        for (int y = r.bottom() - 1; y >= r.y && eighths > 0; --y, eighths -= 8) ink(s, {x, y}, bars[std::min(8, eighths) - 1], st);
    }
}

// ── The page ──

void Page::setShape(Shape shape, double now) {
    view.shape = shape;
    motion.shapeAt = now;
    motion.moving = true;
}

void Page::step(int dx, int dy) {
    const Node* n = nullptr;
    if (view.shape == Shape::Flow) n = graph.next(view.selected, dx, dy);
    else if (dy) n = graph.next(view.selected, 0, dy);
    if (n) {
        view.selected = n->path;
        view.item = -1;
        view.scroll = 0;
        view.planned.clear();
        return;
    }
    if (dx < 0) view.pane = Pane::Runs;
    if (dx > 0) view.pane = Pane::Step;
}

void Page::items(int by) {
    const int n = (int)view.now.items(view.selected).size();
    if (n < 2) return;
    const int from = view.item < 0 ? n - 1 : view.item;
    view.item = std::max(0, std::min(n - 1, from + by));
    view.scroll = 0;
}

void Page::camera(int viewH, double now) {
    (void)now;
    const Node* n = graph.find(view.selected);
    float want = motion.cam;
    if (graph.h <= viewH) want = -(float)(viewH - graph.h) / (view.shape == Shape::Flow ? 2.f : 1e9f);
    else if (n) {
        const float margin = (float)std::min(5, viewH / 4);
        want = std::min(want, (float)n->r.y - margin);
        want = std::max(want, (float)n->r.bottom() + margin - (float)viewH);
        want = std::max(0.f, std::min(want, (float)(graph.h - viewH)));
    }
    const float gap = want - motion.cam;
    if (motion.still || std::fabs(gap) < .4f) motion.cam = want;
    else { motion.cam += gap * .28f; motion.moving = true; }
}

void Page::draw(Surface& s, Rect r, double now) {
    motion.moving = false;
    if (r.w < 20 || r.h < 6) return;
    drawHead(s, {r.x, r.y, r.w, 2}, now);
    Rect b{r.x, r.y + 3, r.w, r.h - 3};
    runsAt = graphAt = stepAt = {};
    if (!view.file || !view.file->valid()) {
        if (view.now.id.empty() || !view.def || !view.def->valid()) { drawProblems(s, b); return; }
    }
    if (view.whole) {
        stepAt = b;
        drawStep(s, b, now);
    } else {
        // Three panes, then two, then one: the focused pane takes the place of what has no room.
        const bool three = b.w >= 128, two = b.w >= 84;
        int x = b.x, right = b.right();
        if (three) {
            runsAt = {x, b.y, 25, b.h};
            x += 28;
        } else if (view.pane == Pane::Runs) {
            runsAt = {x, b.y, two ? 25 : b.w, b.h};
            x += 28;
        }
        if (three || (two && view.pane != Pane::Runs) || (!two && view.pane == Pane::Step)) {
            const int w = two ? std::max(34, std::min(58, b.w * (view.pane == Pane::Step ? 40 : 32) / 100)) : b.w;
            stepAt = {right - w, b.y, w, b.h};
            right = stepAt.x - 3;
        }
        if (two || view.pane == Pane::Graph) graphAt = {x, b.y, right - x, b.h};
        if (runsAt.w) drawRuns(s, runsAt, now);
        if (graphAt.w > 10) {
            auto clip = s.scoped_clip(graphAt);
            if (view.shape == Shape::Flow) drawGraph(s, graphAt, now, false);
            else if (view.shape == Shape::Timeline) drawTimeline(s, graphAt, now);
            else drawOutline(s, graphAt, now);
        }
        if (stepAt.w) drawStep(s, stepAt, now);
    }
    if (view.form.open) drawForm(s, r, now);
    motion.last = now;
}

void Page::drawHead(Surface& s, Rect r, double now) {
    const auto& run = view.now;
    const wf::Definition* d = view.file.get();
    int right = r.right();
    if (!run.id.empty()) {
        const Look l = lookOf(run.info);
        const std::string word = l == Look::Ok ? "done" : l == Look::Running ? "running" : l == Look::Wait ? "waits for you" : l == Look::Skip ? "stopped" : run.info.status == "cut off" ? "cut off" : "failed";
        right = inkRight(s, right, r.y, word, styleOf(l), r.x + 20) - 2;
        if (right > r.x + 20) ink(s, {right, r.y}, markOf(l, now), styleOf(l));
        right -= 3;
        const std::string cost = spent(run.info);
        right = inkRight(s, right, r.y, dur(run.elapsedMs()) + (cost.empty() ? "" : "  " + cost), theme::muted(), r.x + 30) - 3;
    }
    int x = inkFit(s, r.x, r.y, right - r.x, d ? d->name : view.path, theme::bright()) + 2;
    if (!notice.empty()) {
        // The name stands right before it.
        const bool twice = d && notice.rfind(d->name + " ", 0) == 0;
        inkFit(s, x, r.y, right - x, twice ? notice.substr(d->name.size() + 1) : notice, theme::text());
        d = nullptr;
    } else if (view.comparing) {
        x = inkFit(s, x, r.y, right - x, "against " + ago(view.before.info.started), theme::amber_soft()) + 2;
    } else if (view.edited) {
        x = inkFit(s, x, r.y, right - x, "the file changed since this run", theme::amber_soft()) + 2;
    }
    if (d) inkFit(s, x, r.y, right - x, d->summary, theme::dim());

    // How far it is: a line that fills.
    int all = 0, done = 0;
    if (view.def)
        wf::visitSteps(view.def->steps, [&](const wf::Step& st, const std::string& p, int) {
            if (st.isGroup()) return;
            ++all;
            const Look l = run.look(p);
            done += l == Look::Ok || l == Look::Skip;
        });
    float want = run.id.empty() || !all ? 0.f : run.info.status == "succeeded" ? 1.f : (float)done / (float)all;
    if (motion.still || std::fabs(want - motion.meter) < .004f) motion.meter = want;
    else { motion.meter += (want - motion.meter) * .18f; motion.moving = true; }
    const float cells = motion.meter * (float)r.w;
    const Style on = plainOf(styleOf(run.id.empty() ? Look::Idle : lookOf(run.info)));
    Style off = theme::dim();
    off.fg = mix(theme::base_bg().bg, off.fg, .38f);
    for (int i = 0; i < r.w; ++i) {
        Style st = (float)i < cells ? on : off;
        if (run.live() && (float)i < cells) {  // a glint runs along it
            const float d2 = std::fabs((float)i - (float)std::fmod(now * 46, (double)r.w));
            if (d2 < 7) st.fg = mix(st.fg, lightColor(), 1 - d2 / 7);
        }
        ink(s, {r.x + i, r.y + 1}, "━", st);
    }
}

void Page::drawRuns(Surface& s, Rect r, double now) {
    const bool focus = view.pane == Pane::Runs;
    ink(s, {r.x + 2, r.y}, "Runs", focus ? theme::bright() : theme::muted());
    if (!view.runs.empty()) inkRight(s, r.right(), r.y, std::to_string(view.runs.size()), theme::dim());
    int y = r.y + 2;
    const int history = r.h > 26 && view.runs.size() > 2 ? 4 : 0;
    const int rows = (r.bottom() - y - (history ? history + 1 : 0)) / 1;
    auto row = [&](int i, int at) {
        const bool on = i == view.run;
        if (on) {
            raise(s, {r.x, at, r.w, 1}, focus ? .17f : .08f);
            if (focus) ink(s, {r.x, at}, "▌", theme::cyan());
        }
        if (i < 0) { inkFit(s, r.x + 2, at, r.w - 2, "the file", on ? theme::bright() : theme::text()); return; }
        const auto& run = view.runs[(size_t)i];
        const Look l = lookOf(run);
        ink(s, {r.x + 2, at}, markOf(l, now), styleOf(l));
        ink(s, {r.x + 4, at}, ago(run.started), on ? theme::bright() : theme::text());
        const int mid = r.x + 11;
        const std::string by = run.startedBy.rfind("agent ", 0) == 0 ? run.startedBy.substr(6) : "";
        const int lim = inkRight(s, r.right(), at, dur(run.status == "running" ? (wf::nowSeconds() - run.started) * 1000 : run.ms), theme::dim());
        if (!by.empty()) inkFit(s, mid, at, lim - mid - 1, by, theme::violet_soft());
    };
    const int n = (int)view.runs.size() + 1;  // the file comes first
    const int sel = view.run + 1;
    const int from = std::max(0, std::min(sel - rows / 2, n - rows));
    for (int i = 0; i < rows && from + i < n; ++i) row(from + i - 1, y + i);
    if (n == 1 && r.h > 6) ink(s, {r.x + 2, y + 2}, "not run yet", theme::dim());
    if (history) drawHistory(s, {r.x + 2, r.bottom() - history, r.w - 2, history}, view.runs, view.run);
}

// ── Flow ──

void Page::drawGraph(Surface& s, Rect r, double now, bool still) {
    if (!view.def) return;
    const std::string key = std::to_string((size_t)view.def.get()) + "/" + std::to_string(r.w) + "/flow";
    if (key != graphKey) { graph = layoutFlow(*view.def, r.w); graphKey = key; }
    const auto& run = view.now;
    if (!still) camera(r.h, now);
    else motion.cam = graph.h <= r.h ? 0.f : 0.f;
    const int oy = r.y - (int)std::lround(motion.cam), ox = r.x;
    // While cards travel, the lines between them fade in.
    const float shown = motion.still || still ? 1.f : ease((float)(now - motion.shapeAt - .12) / .25f);
    if (shown < 1) motion.moving = true;

    for (const auto& g : graph.regions) {
        const Look l = run.look(g.path);
        raise(s, {ox + g.r.x, oy + g.r.y, g.r.w, g.r.h}, .035f);
        if (l == Look::Running) tint(s, {ox + g.r.x, oy + g.r.y, g.r.w, g.r.h}, theme::cyan().fg, .03f);
    }
    const Color ground = theme::panel_bg().bg;
    for (const auto& [at, line] : graph.lines) {
        const Look l = line.to.empty() ? Look::Idle : run.look(line.to);
        Color c = l == Look::Idle || l == Look::Skip ? mix(ground, theme::dim().fg, .62f) : mix(ground, styleOf(l).fg, .85f);
        if (l == Look::Running && !still) {  // light travels toward the step
            const float wave = (float)std::fmod(now * 9 - (at.first + at.second * .5), 6.0);
            c = mix(c, lightColor(), std::max(0.f, 1.f - std::fabs(wave - 1.f)) * .9f);
        }
        Style st = theme::text();
        st.fg = mix(ground, c, shown);
        ink(s, {ox + at.second, oy + at.first}, glyphOf(line.mask), st);
    }
    for (const auto& w : graph.words) {
        const Look l = w.path.empty() ? Look::Idle : run.look(w.path);
        ink(s, {ox + w.x, oy + w.y}, w.text, l == Look::Idle || l == Look::Skip ? theme::dim() : theme::muted());
    }

    for (const auto& n : graph.nodes) {
        const Look l = run.look(n.path);
        const bool on = n.path == view.selected && !still;
        const bool soft = n.step && n.step->goOn;  // a failure the run goes on from
        // From where it was to where it belongs.
        auto& p = motion.cards[n.path];
        const Motion::Place to{(float)n.r.x, (float)n.r.y, (float)n.r.w, (float)n.r.h};
        if (motion.still || still || p.w == 0) p = to;
        else {
            auto near = [&](float& a, float b) { if (std::fabs(a - b) < .45f) a = b; else { a += (b - a) * .3f; motion.moving = true; } };
            near(p.x, to.x); near(p.y, to.y); near(p.w, to.w); near(p.h, to.h);
        }
        const Rect c{ox + (int)std::lround(p.x), oy + (int)std::lround(p.y), (int)std::lround(p.w), n.r.h};
        if (c.bottom() <= r.y || c.y >= r.bottom()) continue;

        auto& was = motion.looks[n.path];
        if (was.first != l) was = {l, was.second == 0 ? -10 : now};
        if (was.second == 0) was.second = -10;
        const float flash = motion.still ? 0.f : 1.f - ease((float)(now - was.second) / .5f);
        if (flash > .01f) motion.moving = true;

        // After a run, what it never reached steps back.
        const bool quiet = l == Look::Skip || (l == Look::Idle && !run.id.empty() && !run.live() && n.step);
        const float lift = n.kind == Node::Kind::Row ? 0.f : on ? .24f : n.kind == Node::Kind::End ? .05f : .085f;
        // Lines pass behind a card.
        if (n.kind != Node::Kind::Row) for (int y = c.y; y < c.bottom(); ++y) for (int x = c.x; x < c.right(); ++x) ink(s, {x, y}, " ", theme::text());
        if (lift > 0) raise(s, c, lift);
        if (on && n.kind == Node::Kind::Row) raise(s, c, .2f);
        if (l == Look::Fail || l == Look::Wait) tint(s, c, styleOf(l, soft).fg, .1f);
        if (l == Look::Running) {
            tint(s, c, theme::cyan().fg, .1f);
            if (!still && !motion.still) {  // a sheen passes over it
                const float at = (float)std::fmod(now * 30, (double)c.w + 24) - 12;
                for (int y = c.y; y < c.bottom(); ++y)
                    for (int x = c.x; x < c.right(); ++x) {
                        const float d = std::fabs((float)(x - c.x) - at + (float)(y - c.y) * 2);
                        if (d < 6) raise(s, {x, y, 1, 1}, .14f * (1 - d / 6));
                    }
            }
        }
        if (flash > .01f && l != Look::Idle) tint(s, c, styleOf(l, soft).fg, .45f * flash);

        const Style name = quiet ? theme::dim() : on || l == Look::Running ? theme::bright() : theme::text();
        if (n.kind == Node::Kind::End) {
            const bool in = n.path == kIn;
            const int x = ink(s, {c.x + 2, c.y}, in ? "input" : "output", on ? theme::bright() : theme::muted()) + 2;
            std::string names;
            if (in) for (const auto& k : wf::propertyOrder(view.def->input)) names += (names.empty() ? "" : ", ") + k;
            else for (const auto& [k, _] : view.def->output) names += (names.empty() ? "" : ", ") + k;
            inkFit(s, x, c.y, c.right() - x - 1, names, theme::dim());
            continue;
        }
        const wf::Step& step = *n.step;
        const StepState* st = run.at(n.path, n.path == view.selected ? view.item : -1);
        if (n.kind != Node::Kind::Row) for (int y = c.y; y < c.bottom(); ++y) ink(s, {c.x, y}, "▌", l == Look::Idle || quiet ? plainOf(theme::dim()) : styleOf(l, soft));

        // The right end: how long it took, or how much longer than last time.
        int lim = c.right() - 1;
        if (st && l != Look::Skip) {
            const bool going = l == Look::Running || l == Look::Wait;
            const double ms = going && run.live() ? (wf::nowSeconds() - st->at) * 1000 : st->ms;
            std::string t = ms >= 1 ? dur(ms) : "";
            Style ts = theme::dim();
            if (view.comparing) {
                const StepState* b = view.before.at(n.path);
                if (b && b->ms > 0 && ms > 0) {
                    const double more = ms - b->ms;
                    t = (more >= 0 ? "+" : "-") + dur(std::fabs(more));
                    ts = std::fabs(more) < .1 * b->ms ? theme::dim() : more > 0 ? theme::amber_soft() : theme::green_soft();
                }
                if (b && wf::plain(b->record) != wf::plain(st->record)) t += " ≠";
            }
            if (!t.empty()) lim = inkRight(s, lim, c.y, t, ts, c.x + 8) - 1;
        }
        int x = ink(s, {c.x + 2, c.y}, markOf(l, now), styleOf(l, soft)) + 1;
        x = inkFit(s, x, c.y, lim - x, titleOf(step), name) + 1;
        const std::string about = aboutStep(step);
        if (n.kind != Node::Kind::Card) {
            if (n.kind == Node::Kind::Row) x = inkFit(s, x, c.y, lim - x, step.kind(), kindStyle(step)) + 1;
            if (n.kind == Node::Kind::Bar && step.loops()) {
                const int room = std::min(18, lim - x - display_width(about) - 3);
                if (room > 10) { drawItems(s, lim - room, c.y, room, run, n.path, on ? view.item : -1, now); lim -= room + 2; }
            }
            inkFit(s, x, c.y, lim - x, about, theme::dim());
            continue;
        }
        x = ink(s, {c.x + 4, c.y + 1}, step.kind(), quiet ? theme::dim() : kindStyle(step)) + 1;
        std::string second = about;
        Style ss = theme::dim();
        if (l == Look::Fail && st && !st->text.empty()) { second = firstLineOf(st->text); ss = plainOf(styleOf(l, soft)); }
        inkFit(s, x, c.y + 1, c.right() - x - 1, second, ss);
        if (c.h > 2) drawItems(s, c.x + 4, c.y + 2, c.w - 5, run, n.path, on ? view.item : -1, now);
    }
}

void Page::drawPreview(Surface& s, Rect r, double now) {
    if (!view.def || !view.def->valid()) { drawProblems(s, r); return; }
    auto clip = s.scoped_clip(r);
    drawGraph(s, r, now, true);
}

// ── Timeline ──

void Page::drawTimeline(Surface& s, Rect r, double now) {
    if (!view.def) return;
    const std::string key = std::to_string((size_t)view.def.get()) + "/" + std::to_string(r.w) + "/rows";
    if (key != graphKey) { graph = layoutRows(*view.def, r.w); graphKey = key; }
    const auto& run = view.now;
    int nameW = 10;
    for (const auto& n : graph.nodes) if (n.step) nameW = std::max(nameW, n.depth * 2 + display_width(n.step->id) + 4);
    nameW = std::min(nameW, r.w / 3);
    const Rect area{r.x + nameW + 1, r.y + 2, r.w - nameW - 10, r.h - 2};
    const double total = std::max(1.0, run.elapsedMs());
    // Round ticks: 1, 2 or 5 of something.
    double unit = 1;
    while (total / unit > area.w / 12.0) {
        for (const double f : {2.0, 2.5, 2.0}) { unit *= f; if (total / unit <= area.w / 12.0) break; }
    }
    auto at = [&](double ms) { return area.x + (int)std::lround(ms / total * (area.w - 1)); };
    Style grid = theme::dim();
    grid.fg = mix(theme::panel_bg().bg, grid.fg, .25f);
    if (!run.id.empty())
        for (double t = 0; t <= total; t += unit) {
            inkFit(s, at(t), r.y, 8, t == 0 ? "0" : dur(t), theme::dim());
            for (int y = area.y; y < area.bottom(); ++y) ink(s, {at(t), y}, "│", grid);
        }
    camera(area.h, now);
    motion.cam = std::max(0.f, motion.cam);
    const float grow = motion.still ? 1.f : ease((float)(now - motion.shapeAt) / .35f);
    if (grow < 1) motion.moving = true;
    for (const auto& n : graph.nodes) {
        const int y = area.y + n.r.y - (int)std::lround(motion.cam);
        if (y < area.y || y >= area.bottom()) continue;
        const Look l = run.look(n.path);
        const bool on = n.path == view.selected;
        if (on) { raise(s, {r.x, y, r.w, 1}, view.pane == Pane::Graph ? .17f : .09f); ink(s, {r.x, y}, "▌", theme::cyan()); }
        motion.cards[n.path] = {(float)n.depth * 2, (float)n.r.y, (float)nameW, 1};
        if (!n.step) { inkFit(s, r.x + 2, y, nameW, n.path == kIn ? "input" : "output", on ? theme::bright() : theme::muted()); continue; }
        int x = ink(s, {r.x + 2 + n.depth * 2, y}, markOf(l, now), styleOf(l)) + 1;
        inkFit(s, x, y, r.x + nameW - x, n.step->id, l == Look::Skip || l == Look::Idle ? theme::dim() : on ? theme::bright() : theme::text());
        const auto keys = run.items(n.path);
        double sum = 0;
        int idx = 0;
        for (const auto& k : keys) {
            const StepState& st = run.steps.at(k);
            const Look kl = st.look();
            const int i = idx++;
            if (kl == Look::Skip || kl == Look::Idle || !st.at) continue;
            const bool going = (kl == Look::Running || kl == Look::Wait) && run.live();
            const double begin = (st.at - run.info.started) * 1000, ms = going ? total - begin : st.ms;
            if (st.t == "reuse" || begin < 0) continue;
            sum += ms;
            const int x0 = at(begin), x1 = std::max(x0 + 1, at(begin + ms * grow));
            // A failure the file allows for is a warning, not an alarm.
            Color c = styleOf(kl == Look::Fail && n.step->goOn ? Look::Wait : kl).fg;
            if (going) c = mix(c, lightColor(), .25f + .25f * (float)std::sin(now * 5));
            const bool picked = on && (view.item == i || (view.item < 0 && keys.size() == 1));
            for (int cx = x0; cx < std::min(x1, area.right()); ++cx) {
                Style b = theme::text();
                b.fg = mix(theme::panel_bg().bg, c, n.step->isGroup() ? .35f : picked ? 1.f : .72f);
                // Neighbours of one loop keep a seam between them.
                ink(s, {cx, y}, n.step->isGroup() ? "▂" : cx == x1 - 1 && x1 - x0 > 1 ? "▊" : "█", b);
            }
        }
        if (sum > 0) inkRight(s, r.right(), y, dur(sum), on ? theme::text() : theme::dim());
    }
    if (run.id.empty()) inkFit(s, area.x, r.y, area.w, "times appear once it has run", theme::dim());
}

// ── Outline ──

void Page::drawOutline(Surface& s, Rect r, double now) {
    if (!view.def) return;
    const std::string key = std::to_string((size_t)view.def.get()) + "/" + std::to_string(r.w) + "/rows";
    if (key != graphKey) { graph = layoutRows(*view.def, r.w); graphKey = key; }
    const auto& run = view.now;
    camera(r.h, now);
    motion.cam = std::max(0.f, motion.cam);
    int nameW = 12;
    for (const auto& n : graph.nodes) if (n.step) nameW = std::max(nameW, n.depth * 2 + display_width(n.step->id) + 6);
    nameW = std::min(nameW, r.w / 2);
    for (const auto& n : graph.nodes) {
        const int y = r.y + n.r.y - (int)std::lround(motion.cam);
        if (y < r.y || y >= r.bottom()) continue;
        motion.cards[n.path] = {(float)n.depth * 2, (float)n.r.y, (float)nameW, 1};
        const Look l = run.look(n.path);
        const bool on = n.path == view.selected;
        if (on) { raise(s, {r.x, y, r.w, 1}, view.pane == Pane::Graph ? .17f : .09f); ink(s, {r.x, y}, "▌", theme::cyan()); }
        if (!n.step) { inkFit(s, r.x + 2, y, r.w - 2, n.path == kIn ? "input" : "output", on ? theme::bright() : theme::muted()); continue; }
        const StepState* st = run.at(n.path);
        int x = ink(s, {r.x + 2 + n.depth * 2, y}, markOf(l, now), styleOf(l)) + 1;
        inkFit(s, x, y, r.x + nameW - x, n.step->id, l == Look::Skip ? theme::dim() : on ? theme::bright() : theme::text());
        x = r.x + nameW + 1;
        ink(s, {x, y}, n.step->kind(), kindStyle(*n.step));
        x += 10;
        int lim = r.right();
        if (st && l != Look::Skip && l != Look::Idle) lim = inkRight(s, lim, y, dur((l == Look::Running && run.live()) ? (wf::nowSeconds() - st->at) * 1000 : st->ms), theme::dim()) - 2;
        if (n.step->loops() && run.keys.count(n.path)) { drawItems(s, x, y, std::min(40, lim - x), run, n.path, on ? view.item : -1, now); continue; }
        const std::string answer = l == Look::Fail && st ? firstLineOf(st->text) : st && l == Look::Ok && !n.step->isGroup() ? wf::toText(wf::plain(st->record)) : "";
        inkFit(s, x, y, lim - x, answer.empty() ? aboutStep(*n.step) : firstLineOf(answer), l == Look::Fail ? plainOf(theme::red()) : answer.empty() ? theme::dim() : theme::muted());
    }
}

// ── The selected step ──

namespace {
struct Text {
    struct L { std::string t; Style st; int in = 0; };
    std::vector<L> lines;
    int w;
    explicit Text(int width) : w(std::max(8, width)) {}
    void gap() { if (!lines.empty() && !lines.back().t.empty()) lines.push_back({"", theme::text()}); }
    void head(const std::string& t) { gap(); lines.push_back({t, theme::muted()}); }
    // Keeps its own line breaks, and breaks what is too long between words.
    void body(const std::string& t, Style st, int in = 0) {
        size_t from = 0;
        while (from <= t.size()) {
            const size_t nl = std::min(t.find('\n', from), t.size());
            std::string line = t.substr(from, nl - from);
            for (size_t i; (i = line.find('\t')) != std::string::npos;) line.replace(i, 1, "    ");
            line.erase(std::remove_if(line.begin(), line.end(), [](char c) { return (unsigned char)c < 32; }), line.end());
            const int room = w - in;
            while (display_width(line) > room) {
                size_t cut = 0;
                int col = 0;
                size_t space = 0;
                while (cut < line.size()) {
                    const size_t len = inkcell::text::utf8_codepoint_len((unsigned char)line[cut]);
                    const int cw = display_width(line.substr(cut, len));
                    if (col + cw > room) break;
                    if (line[cut] == ' ' && col > room / 2) space = cut;
                    col += cw;
                    cut += std::max<size_t>(1, len);
                }
                if (space) cut = space;
                if (!cut) break;
                lines.push_back({line.substr(0, cut), st, in});
                line = line.substr(cut + (space ? 1 : 0));
            }
            lines.push_back({line, st, in});
            if (nl == t.size()) break;
            from = nl + 1;
        }
    }
};
}  // namespace

void Page::drawStep(Surface& s, Rect r, double now) {
    const bool focus = view.pane == Pane::Step || view.whole;
    const auto& run = view.now;
    Text t(r.w - 3);
    std::string title, kind;
    Look l = run.look(view.selected);
    const wf::Step* step = view.step(view.selected);
    const StepState* st = step ? run.at(view.selected, view.item) : nullptr;
    if (st && view.item >= 0) l = st->look();
    std::string right;

    if (!view.planned.empty()) {
        title = "Dry run";
        t.body(view.planned, theme::text());
    } else if (view.selected == kIn || view.selected == kOut || !step) {
        const bool in = view.selected != kOut;
        title = in ? "Input" : "Output";
        if (in) {
            const Json::Value& given = run.info.meta["input"];
            for (const auto& n : wf::propertyOrder(view.def->input)) {
                const Json::Value& p = view.def->input["properties"][n];
                t.gap();
                t.body(n, theme::text());
                if (!run.id.empty() && given.isObject() && given.isMember(n)) t.body(prettyValue(given[n]), theme::muted(), 2);
                else t.body(wf::typeText(p) + (wf::isRequired(view.def->input, n) ? "" : ", optional"), theme::dim(), 2);
                if (!p["description"].asString().empty()) t.body(p["description"].asString(), theme::dim(), 2);
            }
            if (t.lines.empty()) t.body("It takes none.", theme::dim());
            if (!view.def->description.empty()) { t.head("About"); t.body(wf::trimmed(view.def->description), theme::muted()); }
            const auto uses = view.members();
            if (!uses.empty()) { t.head("Uses"); for (const auto& [k, n] : uses) t.body(k + "  " + n, theme::kindAccent(k, false)); }
            if (!view.def->triggers.empty()) { t.head("Starts by itself"); t.body("Triggers are in the file, and nothing listens to them yet.", theme::dim()); }
        } else {
            if (!run.info.error.empty()) { t.head("What went wrong"); t.body(run.info.error, plainOf(theme::red())); }
            if (run.info.meta.isMember("output")) { t.gap(); t.body(prettyValue(run.info.meta["output"]), theme::text()); }
            else if (run.id.empty()) for (const auto& [k, v] : view.def->output) { t.body(k, theme::text()); t.body(prettyValue(v), theme::dim(), 2); }
            else if (run.info.error.empty()) t.body(run.live() ? "Not there yet." : "It gives none.", theme::dim());
            if (view.comparing && view.before.info.meta.isMember("output")) { t.head("Before, " + ago(view.before.info.started)); t.body(prettyValue(view.before.info.meta["output"]), theme::dim()); }
            if (!run.notes.empty()) { t.head("Notes"); for (const auto& n : run.notes) t.body(n, theme::dim()); }
        }
    } else {
        title = step->title.empty() ? step->id : step->title;
        kind = step->kind();
        const auto keys = run.items(view.selected);
        const int many = (int)keys.size();
        if (st) {
            if (st->ms >= 1) right = dur(st->ms);
            const Json::Value& u = st->record;
            const long long tokens = u["tokens"].isNumeric() ? u["tokens"].asInt64() : 0;
            std::string more;
            if (u["model"].isString()) more = u["model"].asString();
            if (tokens) more += (more.empty() ? "" : "  ") + std::to_string(tokens) + " tokens";
            if (many > 1) {
                const int i = view.item >= 0 ? view.item : (int)(std::find_if(keys.begin(), keys.end(), [&](const std::string& k) { return &run.steps.at(k) == st; }) - keys.begin());
                if (i < many) t.body(std::to_string(i + 1) + " of " + std::to_string(many) + (st->label.empty() ? "" : "  " + st->label), theme::cyan_soft());
            }
            if (!more.empty()) t.body(more, theme::dim());
            if (l == Look::Wait) { t.head("Waits for you"); t.body(st->given["text"].asString(), theme::amber()); }
            if (l == Look::Fail && !st->text.empty()) { t.head("What went wrong"); t.body(st->text, plainOf(theme::red())); }
            if (l == Look::Skip) { t.head("Skipped"); t.body(st->text, theme::dim()); }
            const std::string key = keys.empty() ? "" : keys[(size_t)std::max(0, view.item >= 0 ? view.item : many - 1)];
            const auto live = view.said.find(key);
            if (l == Look::Running && live != view.said.end() && !live->second.empty()) {
                t.head("So far");
                t.body(live->second, theme::text());
                if (view.scroll == 0 && (int)t.lines.size() > r.h - 3) view.scroll = -1;  // stays at the end
            }
            const std::string answer = prettyValue(st->record);
            const std::string out = st->record["output"].isString() ? st->record["output"].asString() : "";
            if (!step->isGroup()) {
                if (!answer.empty()) { t.head("Answer"); t.body(answer, theme::text()); }
                if (view.comparing)
                    if (const StepState* b = view.before.at(view.selected)) {
                        const std::string old = prettyValue(b->record);
                        t.head("Before, " + ago(view.before.info.started) + (b->ms > 0 ? ", " + dur(b->ms) : ""));
                        t.body(old == answer ? "the same" : old.empty() ? "nothing" : old, theme::dim());
                    }
                const Json::Value& g = st->given;
                if (g.isObject()) {
                    const std::string text = g["text"].asString();
                    if (!text.empty() && l != Look::Wait) { t.head(step->verb == wf::Verb::Run ? "Script" : step->verb == wf::Verb::Ask ? "Question" : "Asked"); t.body(text, theme::muted()); }
                    if (g.isMember("with")) { t.head("With"); t.body(prettyValue(g["with"]), theme::muted()); }
                    for (const char* k : {"cwd", "stdin", "system"}) if (g.isMember(k)) { t.head(k); t.body(g[k].asString(), theme::muted()); }
                }
                if (!out.empty() && out != answer) { t.head("Printed"); t.body(out, theme::muted()); }
                const std::string err = st->record["stderr"].isString() ? st->record["stderr"].asString() : "";
                if (!err.empty() && st->text.find(firstLineOf(err)) == std::string::npos) { t.head("Errors it printed"); t.body(err, theme::dim()); }
            }
            if (!st->notes.empty()) { t.head("On the way"); for (const auto& n : st->notes) t.body(n, theme::dim()); }
        }
        if (!st || step->isGroup()) {
            std::string own = wf::writeStep(*step);
            if (!st) { t.head("In the file"); t.body(own, theme::muted()); }
        }
    }

    // Header
    int lim = r.right();
    if (!right.empty()) lim = inkRight(s, lim, r.y, right, theme::dim()) - 2;
    int x = r.x + 1;
    if (step) x = ink(s, {x, r.y}, markOf(l, now), styleOf(l)) + 1;
    x = inkFit(s, x, r.y, lim - x, title, focus ? theme::bright() : theme::text()) + 2;
    if (!kind.empty()) inkFit(s, x, r.y, lim - x, kind + (step && !step->target.empty() && step->verb != wf::Verb::Wait ? " " + step->target : ""), kindStyle(*step));

    const int rows = r.h - 2, n = (int)t.lines.size();
    const int most = std::max(0, n - rows);
    int from = view.scroll < 0 ? most : std::min(view.scroll, most);
    if (view.scroll > most) view.scroll = most;
    for (int i = 0; i < rows && from + i < n; ++i) {
        const auto& L = t.lines[(size_t)(from + i)];
        inkFit(s, r.x + 1 + L.in, r.y + 2 + i, r.w - 2 - L.in, L.t, L.st);
    }
    if (most > 0) {  // where in it this is
        const int len = std::max(1, rows * rows / n), top = (rows - len) * from / most;
        Style bar = focus ? theme::cyan_soft() : theme::dim();
        for (int i = 0; i < len; ++i) ink(s, {r.right() - 1, r.y + 2 + top + i}, "▐", bar);
    }
}

// ── The form ──

void Page::drawForm(Surface& s, Rect page, double now) {
    Form& f = view.form;
    const float t = motion.still ? 1.f : ease((float)(now - f.openedAt) / .2f);
    if (t < 1) motion.moving = true;
    theme::recede(s, s.bounds(), .6f * t);
    int h = 4;
    Text show(std::min(84, page.w - 12));
    if (!f.show.empty()) { show.body(f.show, theme::muted()); if (show.lines.size() > 12) show.lines.resize(12); h += (int)show.lines.size() + 1; }
    // One line more where any field has something to say, so the box keeps its size as you move.
    int rows = (int)f.fields.size();
    for (const auto& x : f.fields) if (!x.about.empty() || !x.error.empty()) { ++rows; break; }
    h += rows + (f.fields.empty() ? 0 : 1);
    const int w = std::min(88, page.w - 4);
    h = std::min(h + 1, page.h - 2);
    const Rect r{page.x + (page.w - w) / 2, page.y + std::max(1, (page.h - h) / 3) + (int)std::lround((1 - t) * 3), w, h};
    Style bg = theme::panel_3();
    s.fill(r, " ", bg);
    for (int y = r.y; y < r.bottom(); ++y) ink(s, {r.x, y}, "▌", f.what == Form::For::Answer ? theme::amber() : theme::cyan());
    int y = r.y + 1;
    inkFit(s, r.x + 3, y, w - 6, f.title, theme::bright());
    y += 2;
    for (const auto& L : show.lines) inkFit(s, r.x + 3, y++, w - 6, L.t, L.st);
    if (!show.lines.empty()) ++y;

    int nameW = 8;
    for (const auto& x : f.fields) nameW = std::max(nameW, display_width(x.name) + 2);
    nameW = std::min(nameW, w / 3);
    const int valueX = r.x + 3 + nameW, typeW = w >= 70 ? 22 : 0, valueW = r.right() - 3 - typeW - valueX;
    // The focused field stays in sight.
    const int room = r.bottom() - 2 - y;
    const int first = rows <= room ? 0 : std::max(0, std::min(f.at, (int)f.fields.size() - 1) - std::max(0, room - 3));
    for (size_t i = (size_t)first; i < f.fields.size() && y < r.bottom() - 2; ++i) {
        const Field& x = f.fields[i];
        const bool on = (int)i == f.at;
        if (on) raise(s, {r.x + 1, y, r.w - 1, 1}, .12f);
        inkFit(s, r.x + 3, y, nameW - 1, x.name, on ? theme::bright() : theme::text());
        if (!x.choices.empty()) {
            int cx = valueX;
            for (const auto& c : x.choices) {
                const bool is = c == x.text;
                if (cx + display_width(c) + 2 > valueX + valueW) { ink(s, {cx, y}, "…", theme::dim()); break; }
                if (is) raise(s, {cx, y, display_width(c) + 2, 1}, on ? .3f : .15f);
                cx = ink(s, {cx + 1, y}, c, is ? theme::bright() : theme::dim()) + 2;
            }
        } else {
            // A window on the text around the cursor.
            const std::string before = x.text.substr(0, std::min(f.cursor, x.text.size()));
            const int over = on ? std::max(0, display_width(before) - valueW + 2) : 0;
            std::string shown = x.text;
            for (int k = 0; k < over && !shown.empty(); ++k) shown.erase(0, std::max<size_t>(1, inkcell::text::utf8_codepoint_len((unsigned char)shown[0])));
            if (shown.empty() && !on) ink(s, {valueX, y}, x.required ? "needed" : "", x.required ? theme::amber_soft() : theme::dim());
            else inkFit(s, valueX, y, valueW, shown, on ? theme::bright() : theme::text());
            if (on && std::fmod(now, 1.0) < .6) {
                const int cx = valueX + display_width(before) - over;
                auto st = s.cell({cx, y}).style;
                std::swap(st.fg, st.bg);
                st.bg = theme::cyan().fg;
                s.restyle({cx, y}, st);
            }
        }
        if (typeW) inkRight(s, r.right() - 2, y, truncate(x.type, typeW), !x.error.empty() ? theme::amber_soft() : theme::dim());
        ++y;
        if (on && y < r.bottom() - 2 && (!x.error.empty() || !x.about.empty()))
            inkFit(s, valueX, y++, r.right() - 3 - valueX, x.error.empty() ? x.about : x.error, x.error.empty() ? theme::dim() : theme::amber_soft());
    }
    const bool go = f.at == (int)f.fields.size(), ok = f.valid();
    const std::string word = f.what == Form::For::Answer ? " Answer " : " Run ";
    const int by = r.bottom() - 2;
    raise(s, {r.x + 3, by, display_width(word), 1}, go ? .4f : .15f);
    const int bx = ink(s, {r.x + 3, by}, word, ok ? (go ? theme::bright() : theme::text()) : theme::dim());
    if (!ok) {
        int bad = 0;
        for (const auto& x : f.fields) bad += !x.error.empty();
        inkFit(s, bx + 2, by, r.right() - bx - 4, std::to_string(bad) + (bad == 1 ? " value is missing or wrong" : " values are missing or wrong"), theme::amber_soft());
    }
}

void Page::drawProblems(Surface& s, Rect r) {
    Text t(std::min(r.w - 4, 100));
    if (!view.file) t.body("This file cannot be read.", theme::red());
    else {
        t.body("This file does not load.", theme::red());
        t.gap();
        for (const auto& p : view.file->problems)
            t.body("line " + std::to_string(p.line) + "  " + p.text, p.fatal ? theme::text() : theme::dim());
        t.gap();
        t.body("It is read again as soon as you save it.", theme::dim());
    }
    for (int i = 0; i < r.h && i < (int)t.lines.size(); ++i) inkFit(s, r.x + 2, r.y + i, r.w - 4, t.lines[(size_t)i].t, t.lines[(size_t)i].st);
}

}  // namespace leviathan::ui::flow
