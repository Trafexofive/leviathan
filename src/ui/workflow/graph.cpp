#include "graph.hpp"

#include <algorithm>
#include <cmath>
#include <functional>

#include "inkcell/core/text.hpp"
#include "src/workflows/plan.hpp"
#include "src/workflows/types.hpp"
#include "src/workflows/value.hpp"

namespace leviathan::ui::flow {

using inkcell::text::display_width;

const Node* Graph::find(const std::string& path) const {
    for (const auto& n : nodes)
        if (n.path == path) return &n;
    return nullptr;
}

const Node* Graph::next(const std::string& from, int dx, int dy) const {
    const Node* a = find(from);
    if (!a) return nodes.empty() ? nullptr : &nodes[0];
    const float ax = (float)a->r.x + (float)a->r.w / 2, ay = (float)a->r.y + (float)a->r.h / 2;
    const Node* best = nullptr;
    float bestCost = 1e9f;
    for (const auto& n : nodes) {
        if (&n == a) continue;
        const float x = (float)n.r.x + (float)n.r.w / 2 - ax, y = ((float)n.r.y + (float)n.r.h / 2 - ay) * 2;
        const bool side = dx ? (dx > 0 ? n.r.x >= a->r.right() : n.r.right() <= a->r.x) : (dy > 0 ? n.r.y >= a->r.bottom() : n.r.bottom() <= a->r.y);
        if (!side) continue;
        // Straight ahead first, then whatever is near.
        const float ahead = std::fabs(dx ? x : y), off = std::fabs(dx ? y : x);
        const bool inLine = dx ? n.r.y < a->r.bottom() && n.r.bottom() > a->r.y : n.r.x < a->r.right() && n.r.right() > a->r.x;
        const float cost = ahead + off * (inLine ? .2f : dx ? 3.f : 1.2f);
        if (cost < bestCost) { bestCost = cost; best = &n; }
    }
    return best;
}

std::string titleOf(const wf::Step& s) { return s.id; }

// The first line, and `${a.b}` as a.b: on a card the braces are noise.
static std::string oneLine(std::string s) {
    s = wf::trimmed(s);
    s = s.substr(0, s.find('\n'));
    for (size_t at = 0; (at = s.find("${", at)) != std::string::npos;) {
        const size_t end = s.find('}', at);
        if (end == std::string::npos) break;
        s = s.substr(0, at) + s.substr(at + 2, end - at - 2) + s.substr(end + 1);
    }
    return s;
}

static std::string times(const wf::Step& s) {
    std::string t;
    if (!s.matrix.isNull()) {
        t = "every";
        for (const auto& k : s.matrix.getMemberNames()) t += (t == "every" ? " " : " × ") + k;
    } else if (!s.each.isNull()) {
        const std::string over = oneLine(wf::toText(s.each));
        t = "each " + s.as + " of " + (over.size() > 28 ? "the list" : over);
    }
    if (s.repeat.on) {
        t += t.empty() ? "" : ", ";
        t += s.repeat.until.empty() ? oneLine(wf::toText(s.repeat.max)) + " times" : "until " + oneLine(s.repeat.until);
    }
    return t;
}

std::string aboutStep(const wf::Step& s) {
    std::string t;
    if (s.isGroup()) {
        t = s.loops() ? times(s) : s.verb == wf::Verb::If ? "if " + oneLine(s.text) : s.verb == wf::Verb::Switch ? "by " + oneLine(s.text) : s.subject();
    } else if (s.verb == wf::Verb::Return && s.with.isObject()) {
        for (const auto& k : s.with.getMemberNames()) t += (t.empty() ? "" : ", ") + k;
    } else {
        t = s.verb == wf::Verb::Tool && s.target == "exec" && s.with["command"].isString() ? oneLine(s.with["command"].asString()) : oneLine(s.subject());
        if (s.loops()) t = times(s) + (t.empty() ? "" : ": " + t);
    }
    if (!s.when.empty()) t = "when " + oneLine(s.when) + (t.empty() ? "" : ": " + t);
    return t;
}

static const char* wordFor(const std::string& block) {
    if (block == "catch") return "if it fails";
    if (block == "finally") return "always, at the end";
    if (block == "undo") return "to take it back";
    return "if nobody answers";
}

namespace {

struct Box {
    int w = 0, h = 0, axis = 0;
    bool card = false;
    std::string first;  // the step its entry leads to
    std::function<void(int, int)> place;
};

class Flow {
   public:
    Graph g;

    void down(int x, int y0, int y1, const std::string& to) {  // rows y0..y1-1
        for (int y = y0; y < y1; ++y) mark(x, y, Line::Up | Line::Down, to);
    }
    void across(int x0, int x1, int y, const std::string& to) {
        if (x0 > x1) std::swap(x0, x1);
        for (int x = x0; x <= x1; ++x) mark(x, y, (x > x0 ? Line::Left : 0) | (x < x1 ? Line::Right : 0), to);
    }
    void mark(int x, int y, int mask, const std::string& to) {
        Line& l = g.lines[{y, x}];
        l.mask |= mask;
        l.to = to;
    }

    static bool extra(const std::string& n) { return n == "catch" || n == "finally" || n == "undo" || n == "escalate"; }

    Box card(const wf::Step& s, const std::string& path, int depth, int maxW, int wide = 0) {
        const auto parts = wf::blocksOf(s);
        std::vector<std::pair<std::string, const wf::Block*>> more;
        for (const auto& p : parts) if (extra(p.first)) more.push_back(p);
        const std::string about = aboutStep(s);
        int w = std::max(display_width(s.id) + 13, display_width(s.kind()) + display_width(about) + 6);
        w = std::max(22, std::min({w, 36, maxW}));
        Box b;
        b.w = std::min(std::max(w, wide), maxW);
        b.axis = b.w / 2;
        b.card = true;
        b.first = path;
        const int own = s.loops() ? 3 : 2;  // a third row shows its items
        int rows = 0;
        for (const auto& [n, blk] : more) { rows += 1; wf::visitSteps(*blk, [&](const wf::Step&, const std::string&, int) { ++rows; }); }
        b.h = own + rows;
        b.place = [this, &s, path, depth, b, own, more](int x, int y) {
            g.nodes.push_back({path, &s, Node::Kind::Card, {x, y, b.w, own}, depth});
            if (!more.empty()) g.regions.push_back({{x, y, b.w, b.h}, path});
            listed(more, path, x, y + own, b.w, depth);
        };
        return b;
    }

    // The steps of catch, finally and undo, a line each.
    void listed(const std::vector<std::pair<std::string, const wf::Block*>>& more, const std::string& path, int x, int y, int w, int depth) {
        for (const auto& [n, blk] : more) {
            g.words.push_back({x + 2, y++, wordFor(n), ""});
            wf::visitSteps(*blk, [&](const wf::Step& e, const std::string& p, int dd) {
                g.nodes.push_back({p, &e, Node::Kind::Row, {x + 2 + dd * 2, y++, std::max(4, w - 3 - dd * 2), 1}, depth + 1});
            }, path + "/" + n + "/");
        }
    }

    Box serial(std::vector<Box> all) {
        Box b;
        if (all.empty()) { b.w = 3; b.axis = 1; b.h = 1; b.place = [this](int x, int y) { down(x + 1, y, y + 1, ""); }; return b; }
        int left = 0, right = 0;
        for (const auto& c : all) { left = std::max(left, c.axis); right = std::max(right, c.w - c.axis); b.h += c.h + 1; }
        --b.h;
        b.w = left + right;
        b.axis = left;
        b.first = all[0].first;
        b.place = [this, all, left](int x, int y) {
            for (size_t i = 0; i < all.size(); ++i) {
                all[i].place(x + left - all[i].axis, y);
                y += all[i].h;
                if (i + 1 < all.size()) down(x + left, y, y + 1, all[i + 1].first);
                ++y;
            }
        };
        return b;
    }

    static constexpr int kGap = 3;

    Box beside(std::vector<Box> all, std::vector<std::string> labels) {
        Box b;
        const int lab = labels.empty() ? 0 : 1;
        for (size_t i = 0; i < all.size(); ++i) {
            if (lab) all[i].w = std::max(all[i].w, all[i].axis + 2 + display_width(labels[i]) + 1);
            b.w += all[i].w + (i ? kGap : 0);
            b.h = std::max(b.h, all[i].h);
        }
        const int tall = b.h;
        b.h += 2 + lab;
        b.axis = b.w / 2;
        b.first = all.empty() ? "" : all[0].first;
        b.place = [this, all, labels, lab, tall, b](int x, int y) {
            int cx = x;
            const int fork = y, join = y + 1 + lab + tall, mid = x + b.axis;
            mark(mid, fork, Line::Up, "");
            mark(mid, join, Line::Down, "");
            for (size_t i = 0; i < all.size(); ++i) {
                const int ax = cx + all[i].axis;
                across(mid, ax, fork, all[i].first);
                mark(ax, fork, Line::Down, all[i].first);
                if (lab) {
                    down(ax, fork + 1, fork + 2, all[i].first);
                    g.words.push_back({ax + 2, fork + 1, labels[i], all[i].first});
                }
                all[i].place(cx, fork + 1 + lab);
                down(ax, fork + 1 + lab + all[i].h, join, all[i].first);
                across(mid, ax, join, all[i].first);
                mark(ax, join, Line::Up, all[i].first);
                cx += all[i].w + kGap;
            }
        };
        return b;
    }

    // Too many to stand side by side: a rail with a branch each.
    Box stacked(std::vector<Box> all, std::vector<std::string> labels) {
        Box b;
        const int lab = labels.empty() ? 0 : 1;
        for (const auto& c : all) { b.w = std::max(b.w, c.w + 3); b.h += c.h + lab; }
        b.h += 1 + (int)all.size();
        b.axis = b.w / 2;
        b.first = all.empty() ? "" : all[0].first;
        b.place = [this, all, labels, lab, b](int x, int y) {
            const int end = y + b.h - 1;
            mark(x + b.axis, y, Line::Up, b.first);
            across(x, x + b.axis, y, b.first);
            mark(x, y, Line::Down, b.first);
            int cy = y + 1;
            for (size_t i = 0; i < all.size(); ++i) {
                if (lab) g.words.push_back({x + 3, cy, labels[i], all[i].first});
                mark(x, cy + lab, Line::Right, all[i].first);
                across(x, x + 2, cy + lab, all[i].first);
                mark(x + 2, cy + lab, Line::Right, all[i].first);
                all[i].place(x + 3, cy + lab);
                cy += lab + all[i].h + 1;
            }
            for (int r = y + 1; r < end; ++r) mark(x, r, Line::Up | Line::Down, b.first);
            mark(x, end, Line::Up, b.first);
            across(x, x + b.axis, end, b.first);
            mark(x + b.axis, end, Line::Down, b.first);
        };
        return b;
    }

    // Steps of a `parallel:` that wait for each other, in waves.
    Box waves(const wf::Block& blk, const std::vector<wf::Waits>& waits, const std::vector<Box>& all) {
        const size_t n = all.size();
        std::vector<int> wave(n, 0);
        for (size_t pass = 0; pass < n; ++pass)
            for (size_t i = 0; i < n; ++i)
                for (int o : waits[i].on) wave[i] = std::max(wave[i], wave[(size_t)o] + 1);
        const int last = *std::max_element(wave.begin(), wave.end());
        (void)blk;
        struct At { int x = 0, y = 0; };
        std::vector<At> at(n);
        std::vector<int> rowW((size_t)last + 1, 0), rowH((size_t)last + 1, 0);
        for (size_t i = 0; i < n; ++i) {
            auto& w = rowW[(size_t)wave[i]];
            w += all[i].w + (w ? kGap : 0);
            rowH[(size_t)wave[i]] = std::max(rowH[(size_t)wave[i]], all[i].h);
        }
        Box b;
        b.w = *std::max_element(rowW.begin(), rowW.end());
        b.axis = b.w / 2;
        int y = 1;
        for (int k = 0; k <= last; ++k) {
            int x = (b.w - rowW[(size_t)k]) / 2;
            for (size_t i = 0; i < n; ++i)
                if (wave[i] == k) { at[i] = {x, y}; x += all[i].w + kGap; }
            y += rowH[(size_t)k] + (k < last ? 3 : 0);
        }
        b.h = y + 1;
        b.first = all[0].first;
        b.place = [this, all, at, waits, wave, b](int x, int y0) {
            const int mid = x + b.axis, end = y0 + b.h - 1;
            std::vector<bool> read(all.size(), false);
            for (const auto& w : waits) for (int o : w.on) read[(size_t)o] = true;
            mark(mid, y0, Line::Up, "");
            for (size_t i = 0; i < all.size(); ++i) {
                const int ax = x + at[i].x + all[i].axis, top = y0 + at[i].y;
                if (waits[i].on.empty()) {
                    across(mid, ax, y0, all[i].first);
                    mark(ax, y0, Line::Down, all[i].first);
                    down(ax, y0 + 1, top, all[i].first);
                }
                for (int o : waits[i].on) {
                    const int ox = x + at[(size_t)o].x + all[(size_t)o].axis, from = y0 + at[(size_t)o].y + all[(size_t)o].h, turn = top - 2;
                    down(ox, from, turn, all[i].first);
                    mark(ox, turn, Line::Up, all[i].first);
                    across(ox, ax, turn, all[i].first);
                    mark(ax, turn, Line::Down, all[i].first);
                    down(ax, turn + 1, top, all[i].first);
                }
                if (!read[i]) {
                    down(ax, top + all[i].h, end, all[i].first);
                    mark(ax, end, Line::Up, all[i].first);
                    across(mid, ax, end, all[i].first);
                }
            }
            mark(mid, end, Line::Down, "");
            for (size_t i = 0; i < all.size(); ++i) all[i].place(x + at[i].x, y0 + at[i].y);
        };
        return b;
    }

    Box block(const wf::Block& blk, const std::string& under, int depth, int maxW) {
        if (blk.mode == wf::Block::Mode::Serial) {
            std::vector<Box> all;
            int wide = 0;
            for (const auto& s : blk.steps) { all.push_back(step(s, under + s.id, depth, maxW)); if (all.back().card) wide = std::max(wide, all.back().w); }
            // Cards under each other are as wide as the widest of them.
            for (size_t i = 0; i < all.size(); ++i)
                if (all[i].card && all[i].w < wide) all[i] = card(blk.steps[i], under + blk.steps[i].id, depth, maxW, wide);
            return serial(all);
        }
        auto make = [&](int w) {
            std::vector<Box> all;
            for (const auto& s : blk.steps) all.push_back(step(s, under + s.id, depth, w));
            return all;
        };
        if (blk.mode == wf::Block::Mode::Parallel) {
            const auto waits = wf::waitsOf(blk);
            if (std::any_of(waits.begin(), waits.end(), [](const wf::Waits& w) { return !w.on.empty(); })) {
                Box b = waves(blk, waits, make(maxW));
                if (b.w <= maxW) return b;
                b = waves(blk, waits, make(24));
                if (b.w <= maxW) return b;
            }
        }
        return split(make, {}, maxW);
    }

    Box split(const std::function<std::vector<Box>(int)>& make, const std::vector<std::string>& labels, int maxW) {
        auto all = make(maxW);
        if (all.size() == 1 && labels.empty()) return all[0];
        Box b = beside(all, labels);
        if (b.w <= maxW) return b;
        const int each = (maxW - kGap * ((int)all.size() - 1)) / (int)all.size();
        if (each >= 22) {
            b = beside(make(each), labels);
            if (b.w <= maxW) return b;
        }
        return stacked(make(std::max(14, maxW - 3)), labels);
    }

    Box step(const wf::Step& s, const std::string& path, int depth, int maxW) {
        if (!s.isGroup()) return card(s, path, depth, maxW);
        std::vector<std::pair<std::string, const wf::Block*>> more;
        for (const auto& p : wf::blocksOf(s)) if (extra(p.first)) more.push_back(p);
        const bool framed = s.loops() || !more.empty();
        const int inner = framed ? std::max(16, maxW - 4) : maxW;

        Box body;
        if (s.verb == wf::Verb::Group) body = block(s.body, path + "/", depth + 1, inner);
        else {
            std::vector<std::string> labels;
            std::vector<std::pair<const wf::Block*, std::string>> ways;
            if (s.verb == wf::Verb::If) { ways.push_back({&s.body, path + "/then/"}); labels.push_back("yes"); }
            for (const auto& [v, b] : s.cases) { ways.push_back({&b, path + "/case " + v + "/"}); labels.push_back(v); }
            if (!s.otherwise.empty() || s.verb == wf::Verb::If) { ways.push_back({&s.otherwise, path + "/else/"}); labels.push_back(s.verb == wf::Verb::If ? "no" : "otherwise"); }
            body = split([&](int w) {
                std::vector<Box> all;
                for (const auto& [b, under] : ways) all.push_back(block(*b, under, depth + 1, w));
                return all;
            }, labels, inner);
        }

        int rows = 0;
        for (const auto& [n, blk] : more) { rows += 1; wf::visitSteps(*blk, [&](const wf::Step&, const std::string&, int) { ++rows; }); }
        const int title = std::min(maxW, display_width(s.id) + display_width(aboutStep(s)) + (framed ? 22 : 7));
        Box b;
        b.first = path;
        if (!framed) {
            const int half = std::max(body.axis, title / 2), rest = std::max(body.w - body.axis, title - title / 2);
            b.axis = half;
            b.w = half + rest;
            b.h = 2 + body.h;
            b.place = [this, &s, path, depth, body, title, half](int x, int y) {
                g.nodes.push_back({path, &s, Node::Kind::Bar, {x + half - title / 2, y, title, 1}, depth});
                down(x + half, y + 1, y + 2, body.first);
                body.place(x + half - body.axis, y + 2);
            };
            return b;
        }
        b.w = std::max(body.w + 4, title);
        const int pad = (b.w - body.w) / 2;
        b.axis = pad + body.axis;
        b.h = 2 + body.h + 1 + rows + (rows ? 1 : 0);
        b.place = [this, &s, path, depth, body, b, pad, more](int x, int y) {
            g.regions.push_back({{x, y, b.w, b.h}, path});
            g.nodes.push_back({path, &s, Node::Kind::Bar, {x, y, b.w, 1}, depth});
            down(x + b.axis, y + 1, y + 2, body.first);
            body.place(x + pad, y + 2);
            listed(more, path, x, y + 2 + body.h + 1, b.w, depth);
        };
        return b;
    }

    Box end(const char* path, const std::string& about, int maxW) {
        Box b;
        b.w = std::min(maxW, std::max(12, display_width(about) + 11));
        b.axis = b.w / 2;
        b.h = 1;
        b.first = path;
        b.place = [this, path, b](int x, int y) { g.nodes.push_back({path, nullptr, Node::Kind::End, {x, y, b.w, 1}, 0}); };
        return b;
    }
};

std::string namesOf(const wf::Definition& d, bool in) {
    std::string t;
    if (in) for (const auto& n : wf::propertyOrder(d.input)) t += (t.empty() ? "" : ", ") + n;
    else for (const auto& [n, _] : d.output) t += (t.empty() ? "" : ", ") + n;
    return t;
}

}  // namespace

Graph layoutFlow(const wf::Definition& d, int width) {
    Flow f;
    const int maxW = std::max(20, width);
    std::vector<Box> all{f.end(kIn, namesOf(d, true), maxW)};
    all.push_back(f.block(d.steps, "", 0, maxW));
    all.push_back(f.end(kOut, namesOf(d, false), maxW));
    const Box b = f.serial(all);
    b.place(std::max(0, (width - b.w) / 2), 0);
    int y = b.h + 1;
    for (const auto& [n, blk] : {std::pair<std::string, const wf::Block*>{"catch", &d.onCatch}, {"finally", &d.onFinally}}) {
        if (blk->empty()) continue;
        const int x = std::max(0, (width - b.w) / 2) + b.axis - 18;
        f.g.words.push_back({x, y++, wordFor(n), ""});
        wf::visitSteps(*blk, [&](const wf::Step& s, const std::string& p, int dd) {
            f.g.nodes.push_back({p, &s, Node::Kind::Row, {x + dd * 2, y++, 36 - dd * 2, 1}, dd});
        }, n + "/");
    }
    f.g.w = std::max(width, b.w);
    f.g.h = y;
    return f.g;
}

Graph layoutRows(const wf::Definition& d, int width) {
    Graph g;
    int y = 0;
    g.nodes.push_back({kIn, nullptr, Node::Kind::Row, {0, y++, width, 1}, 0});
    wf::visitSteps(d, [&](const wf::Step& s, const std::string& p, int depth) {
        g.nodes.push_back({p, &s, Node::Kind::Row, {0, y++, width, 1}, depth});
    });
    g.nodes.push_back({kOut, nullptr, Node::Kind::Row, {0, y++, width, 1}, 0});
    g.w = width;
    g.h = y;
    return g;
}

}  // namespace leviathan::ui::flow
