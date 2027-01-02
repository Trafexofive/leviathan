#include "plan.hpp"

#include <algorithm>

#include "text.hpp"
#include "value.hpp"

namespace leviathan::workflows {

const char* verbName(Verb v) {
    switch (v) {
        case Verb::Run: return "run";
        case Verb::Tool: return "tool";
        case Verb::Agent: return "agent";
        case Verb::Llm: return "llm";
        case Verb::Ask: return "ask";
        case Verb::Workflow: return "workflow";
        case Verb::Relic: return "relic";
        case Verb::Feed: return "feed";
        case Verb::Emit: return "emit";
        case Verb::Wait: return "wait";
        case Verb::Set: return "set";
        case Verb::Group: return "steps";
        case Verb::If: return "if";
        case Verb::Switch: return "switch";
        case Verb::Return: return "return";
        case Verb::Fail: return "fail";
    }
    return "?";
}

static std::string firstLine(const std::string& s) {
    const std::string t = trimmed(s);
    return t.substr(0, t.find('\n'));
}

const char* Step::kind() const {
    if (verb != Verb::Group) return verbName(verb);
    return body.mode == Block::Mode::Parallel ? "parallel" : body.mode == Block::Mode::Race ? "race" : "steps";
}

std::string Step::subject() const {
    switch (verb) {
        case Verb::Run: case Verb::Llm: case Verb::Ask: case Verb::If: case Verb::Switch: case Verb::Fail:
            return firstLine(text);
        case Verb::Wait:
            return target.empty() ? text : target;
        case Verb::Group:
            return body.mode == Block::Mode::Race ? "first to finish" : body.mode == Block::Mode::Parallel ? "at once" : "in order";
        case Verb::Set: {
            std::string t;
            if (with.isObject()) for (const auto& k : with.getMemberNames()) t += (t.empty() ? "" : ", ") + k;
            return t;
        }
        case Verb::Return:
            return firstLine(toText(with));
        default:
            return target;
    }
}

bool Definition::valid() const {
    if (name.empty()) return false;
    return std::none_of(problems.begin(), problems.end(), [](const Problem& p) { return p.fatal; });
}

std::string Definition::problemText() const {
    std::string out;
    for (const auto& p : problems)
        out += (out.empty() ? "" : "\n") + path + ":" + std::to_string(p.line) + ": " + (p.fatal ? "" : "note: ") + p.text;
    return out;
}

int Definition::stepCount() const {
    int n = 0;
    visitSteps(steps, [&](const Step&, const std::string&, int) { ++n; });
    return n;
}

std::vector<std::pair<std::string, const Block*>> blocksOf(const Step& s) {
    std::vector<std::pair<std::string, const Block*>> out;
    auto add = [&](const std::string& n, const Block& b) { if (!b.empty()) out.emplace_back(n, &b); };
    add(s.verb == Verb::If ? "then" : "", s.body);
    add("else", s.otherwise);
    for (const auto& [v, b] : s.cases) add("case " + v, b);
    add("escalate", s.escalate);
    add("catch", s.onCatch);
    add("finally", s.onFinally);
    add("undo", s.undo);
    return out;
}

void visitSteps(const Block& b, const StepVisitor& fn, const std::string& under, int depth) {
    for (const auto& s : b.steps) {
        const std::string path = under + s.id;
        fn(s, path, depth);
        for (const auto& [name, block] : blocksOf(s))
            visitSteps(*block, fn, path + "/" + (name.empty() ? "" : name + "/"), depth + 1);
    }
}

void visitSteps(const Definition& d, const StepVisitor& fn) {
    visitSteps(d.steps, fn);
    visitSteps(d.onCatch, fn, "catch/");
    visitSteps(d.onFinally, fn, "finally/");
}

std::string exprText(const std::string& text) { return trimmed(text); }

void readingsOf(const Step& s, const ReadFn& fn, const std::function<void(const std::string&)>& bad) {
    auto expr = [&](const std::string& text, Place at) {
        if (trimmed(text).empty()) return;
        const auto e = Expr::compile(exprText(text));
        if (!e->error().empty()) {
            if (bad) bad("`" + trimmed(text) + "`: " + e->error());
            return;
        }
        for (const auto& r : e->refs()) fn({text, r, at, e->usesFilter("raw")});
    };
    auto templ = [&](const std::string& text, Place at) {
        const auto t = Template::compile(text);
        if (bad) for (const auto& e : t->errors()) bad(e);
        for (const auto& p : t->parts())
            if (p.expr)
                for (const auto& r : p.expr->refs()) {
                    // `${out}` in a script may be the script's own variable.
                    Reading g{p.source, r, at, p.expr->usesFilter("raw")};
                    if (p.source == "${" + r.name + "}") g.ref.needed = false;
                    fn(g);
                }
    };
    auto deep = [&](const Json::Value& v, Place at) { eachText(v, [&](const std::string& t) { templ(t, at); }); };

    switch (s.verb) {
        case Verb::If: expr(s.text, Place::Input); break;
        case Verb::Switch: s.older ? templ(s.text, Place::Input) : expr(s.text, Place::Input); break;
        case Verb::Run: templ(s.text, Place::Script); break;
        case Verb::Agent: case Verb::Llm: case Verb::Ask: templ(s.text, Place::Prompt); break;
        default: templ(s.text, Place::Input); break;
    }
    templ(s.target, Place::Input);
    deep(s.with, s.verb == Verb::Set || s.verb == Verb::Return ? Place::Output
                 : s.verb == Verb::Emit ? Place::Prompt : Place::Params);
    deep(s.env, Place::Params);
    for (const auto* t : {&s.cwd, &s.stdinText, &s.lock, &s.fallback}) templ(*t, Place::Input);
    for (const auto* t : {&s.system, &s.show, &s.session}) templ(*t, Place::Prompt);
    for (const auto* l : {&s.files, &s.options, &s.cache.files, &s.models}) for (const auto& t : *l) templ(t, Place::Input);
    expr(s.when, Place::Input);
    if (s.each.isString() && s.each.asString().find("${") == std::string::npos) expr(s.each.asString(), Place::Input);
    else deep(s.each, Place::Input);
    deep(s.matrix, Place::Input);
    deep(s.atOnce, Place::Input);
    deep(s.repeat.max, Place::Input);
    expr(s.repeat.until, Place::After);
    expr(s.retry.when, Place::After);
    templ(s.write, Place::After);
    for (const auto& t : s.artifacts) templ(t, Place::After);
    deep(s.remember, Place::After);
    if (s.verb == Verb::Wait) expr(s.show, Place::After);
}

void allReadingsOf(const Step& s, const ReadFn& fn) {
    readingsOf(s, fn);
    for (const auto& [_, b] : blocksOf(s))
        for (const auto& k : b->steps) allReadingsOf(k, fn);
}

void visibleNames(const Step& s, std::set<std::string>& out) {
    out.insert(s.id);
    if (!s.alias.empty()) out.insert(s.alias);
    if (!s.each.isNull() || !s.matrix.isNull()) return;
    for (const auto& [_, b] : blocksOf(s))
        for (const auto& k : b->steps) visibleNames(k, out);
}

std::vector<Waits> waitsOf(const Block& b) {
    const int n = (int)b.steps.size();
    std::vector<std::set<std::string>> names((size_t)n);
    for (int i = 0; i < n; ++i) visibleNames(b.steps[(size_t)i], names[(size_t)i]);
    std::vector<Waits> out((size_t)n);
    for (int i = 0; i < n; ++i) {
        const Step& s = b.steps[(size_t)i];
        std::set<int> on;
        if (s.needs) {
            for (const auto& want : *s.needs)
                for (int j = 0; j < n; ++j)
                    if (names[(size_t)j].count(want)) {
                        on.insert(j);
                        if (b.steps[(size_t)j].id == want) out[(size_t)i].demanded.insert(j);
                    }
        } else if (b.mode == Block::Mode::Serial && i > 0) {
            on.insert(i - 1);
        }
        if (!s.older)
            allReadingsOf(s, [&](const Reading& r) {
                for (int j = 0; j < n; ++j) {
                    if (j == i || !names[(size_t)j].count(r.ref.name) || names[(size_t)i].count(r.ref.name)) continue;
                    // In order, a later step's answer can only be last round's.
                    if (b.mode == Block::Mode::Serial && j > i) continue;
                    on.insert(j);
                }
            });
        on.erase(i);
        out[(size_t)i].on.assign(on.begin(), on.end());
    }
    return out;
}

std::string cycleIn(const Block& b, const std::vector<Waits>& w) {
    std::vector<int> state(w.size(), 0);
    std::string found;
    std::function<void(int)> go = [&](int i) {
        state[(size_t)i] = 1;
        for (int j : w[(size_t)i].on) {
            if (state[(size_t)j] == 1) found = b.steps[(size_t)j].id;
            else if (state[(size_t)j] == 0) go(j);
        }
        state[(size_t)i] = 2;
    };
    for (size_t i = 0; i < w.size(); ++i)
        if (!state[i]) go((int)i);
    return found;
}

}  // namespace leviathan::workflows
