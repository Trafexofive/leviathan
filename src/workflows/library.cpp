#include "library.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

#include "../manifest/yaml_check.hpp"
#include "../manifest/yaml_json.hpp"
#include "expr.hpp"
#include "plan.hpp"
#include "text.hpp"
#include "types.hpp"
#include "value.hpp"

namespace leviathan::workflows {

namespace fs = std::filesystem;
using Node = ManifestYaml::Node;
using Shape = ManifestYaml::Shape;
using Names = std::vector<std::string>;

static const Names kVerbs = {"run", "tool", "agent", "llm", "ask", "workflow", "relic", "feed", "emit", "wait",
                             "set", "steps", "parallel", "race", "if", "switch", "return", "fail"};
static const Names kEvery = {"title", "needs", "when", "each", "as", "at_once", "matrix", "except", "repeat",
                             "retry", "timeout", "on_fail", "catch", "finally", "undo", "cache", "artifacts",
                             "write", "remember", "lock", "use"};
static const std::map<std::string, Names> kOwn = {
    {"run", {"shell", "cwd", "stdin", "env", "returns", "sandbox"}},
    {"tool", {"with", "returns", "sandbox"}},
    {"agent", {"prompt", "model", "session", "files", "tools", "returns", "repair", "limits", "sandbox"}},
    {"llm", {"system", "model", "session", "files", "returns", "repair", "limits"}},
    {"ask", {"show", "options", "returns", "default", "escalate"}},
    {"workflow", {"with", "model", "limits"}},
    {"relic", {"with", "returns"}},
    {"feed", {"with", "returns"}},
    {"emit", {"with"}},
    {"wait", {}}, {"set", {}}, {"return", {}}, {"fail", {}},
    {"steps", {"limits"}}, {"parallel", {"limits"}}, {"race", {"limits"}},
    {"if", {"then", "else"}},
    {"switch", {"cases", "else"}},
};
static const Names kTop = {"kind", "name", "version", "summary", "description", "tags", "input", "output", "vars",
                           "models", "secrets", "limits", "sandbox", "concurrency", "defaults", "templates",
                           "extends", "drop", "import", "on", "steps", "catch", "finally", "tests"};
static const Names kReserved = {"input", "vars", "secrets", "state", "env", "run", "trigger", "matrix",
                                "round", "attempt", "error", "steps", "item"};
static const std::regex kName(R"([A-Za-z_][\w-]*)");

static bool has(const Names& l, const std::string& s) { return std::find(l.begin(), l.end(), s) != l.end(); }

static std::string meant(const std::string& name, const Names& among) {
    const std::string n = nearest(name, among);
    return n.empty() ? "" : ", did you mean `" + n + "`";
}

// A map item of a list keeps its first pair on itself; give it back.
static Node whole(const Node& n) {
    if (!n.isList || n.key.empty()) return n;
    Node out = n, first;
    first.key = n.key;
    first.value = n.value;
    first.quoted = n.quoted;
    first.line = n.line;
    out.key.clear();
    out.value.clear();
    out.shape = Shape::Map;
    out.children.insert(out.children.begin(), first);
    return out;
}

static Json::Value json(const Node& n) { return yamlNodeToJsonValue(n); }

static Names texts(const Node& n) {
    Names out;
    if (n.shape == Shape::List) {
        for (const auto& c : n.children) out.push_back(c.value);
    } else if (!n.value.empty()) {
        out.push_back(n.value);
    }
    return out;
}

// ── Overlays: templates, extends ──

static void setLines(Node& n, int line) {
    n.line = line;
    for (auto& c : n.children) setLines(c, line);
}

static std::string verbOf(const Node& step) {
    for (const auto& c : step.children)
        if (has(kVerbs, c.key)) return c.key;
    return "";
}

// `over` on top of `base`. Maps merge by key; a step that changes its verb
// loses what belonged to the one it had.
static Node merged(const Node& base, const Node& over, bool stepsMap = false) {
    if (base.shape != Shape::Map || over.shape != Shape::Map) return over;
    Node out = base;
    out.line = over.line;
    out.key = over.key;
    const std::string was = verbOf(base), now = verbOf(over);
    if (!stepsMap && !was.empty() && !now.empty() && was != now) {
        const auto& gone = kOwn.at(was);
        out.children.erase(std::remove_if(out.children.begin(), out.children.end(),
                                          [&](const Node& c) { return c.key == was || (has(gone, c.key) && !has(kOwn.at(now), c.key)); }),
                           out.children.end());
    }
    for (const auto& c : over.children) {
        auto it = std::find_if(out.children.begin(), out.children.end(), [&](const Node& b) { return b.key == c.key; });
        if (it == out.children.end()) out.children.push_back(c);
        else *it = merged(*it, c, c.key == "steps" || c.key == "parallel" || c.key == "race");
    }
    return out;
}

static bool dropStep(Node& steps, const std::string& name) {
    bool found = false;
    auto& k = steps.children;
    for (auto it = k.begin(); it != k.end();) {
        if (it->key == name) {
            it = k.erase(it);
            found = true;
            continue;
        }
        for (auto& c : it->children)
            if (c.key == "steps" || c.key == "parallel" || c.key == "race" || c.key == "then" || c.key == "else")
                found = dropStep(c, name) || found;
        ++it;
    }
    return found;
}

// ── The current form ──

namespace {
struct Reader {
    Definition& d;
    const Node* templates = nullptr;
    Node defaults;

    void bad(int line, const std::string& text) { d.problems.push_back({line, true, text}); }

    long long duration(const Node& n) {
        const long long ms = parseDuration(n.value);
        if (ms < 0) bad(n.line, n.key + ": `" + n.value + "` is no duration. Write 30s, 5m, 2h or 7d");
        return std::max(0ll, ms);
    }
    int whole_(const Node& n) {
        double v = 0;
        if (!asNumber(n.value, v) || v < 0 || v != (int)v) {
            bad(n.line, n.key + ": expected a whole number, got `" + n.value + "`");
            return 0;
        }
        return (int)v;
    }
    void known(const Node& n, const Names& keys, const std::string& where) {
        for (const auto& c : n.children)
            if (!has(keys, c.key)) bad(c.line, where + ": there is no `" + c.key + "` here" + meant(c.key, keys));
    }
    Json::Value contract(const Node& n) {
        std::vector<std::string> problems;
        Json::Value s = contractFromYaml(n, problems);
        for (const auto& p : problems) {
            const size_t colon = p.find(": ");
            bad(std::atoi(p.c_str()), colon == std::string::npos ? p : p.substr(colon + 2));
        }
        return s;
    }
    Json::Value countOrExpr(const Node& n) {
        Json::Value v = json(n);
        if (v.isIntegral() && !v.isBool() && v.asInt64() >= 0) return v;
        if (v.isString() && v.asString().find("${") != std::string::npos) return v;
        bad(n.line, n.key + ": expected a number or `${…}`, got `" + n.value + "`");
        return 1;
    }

    Limits limits(const Node& n) {
        Limits l;
        known(n, {"time", "tokens", "cost", "turns", "at_once"}, "limits");
        for (const auto& c : n.children) {
            if (c.key == "time") l.timeMs = duration(c);
            if (c.key == "turns") l.turns = whole_(c);
            if (c.key == "at_once") l.atOnce = whole_(c);
            if (c.key == "cost") {
                std::string v = c.value;
                if (!v.empty() && v[0] == '$') v = v.substr(1);
                if (!asNumber(v, l.cost) || l.cost < 0) bad(c.line, "cost: expected dollars, like 0.50, got `" + c.value + "`");
            }
            if (c.key == "tokens") {
                l.tokens = parseCount(c.value);
                if (l.tokens < 0) bad(c.line, "tokens: expected a count, like 400k, got `" + c.value + "`");
            }
        }
        return l;
    }

    Json::Value sandbox(const Node& n) {
        static const Names keys = {"readonly", "network", "allowed_commands", "blocked_commands", "denied_commands", "allowed_paths",
                                   "blocked_paths", "denied_paths", "allowed_hosts", "blocked_hosts", "denied_hosts", "max_output_bytes",
                                   "timeout", "enabled"};
        known(n, keys, "sandbox");
        return json(n);
    }

    Retry retry(const Node& n) {
        Retry r;
        if (n.shape != Shape::Map) {
            r.times = whole_(n);
            return r;
        }
        known(n, {"max", "wait", "backoff", "when"}, "retry");
        r.times = 1;
        for (const auto& c : n.children) {
            if (c.key == "max") r.times = whole_(c);
            if (c.key == "wait") r.waitMs = duration(c);
            if (c.key == "when") r.when = c.value;
            if (c.key == "backoff" && (!asNumber(c.value, r.backoff) || r.backoff < 1))
                bad(c.line, "backoff: expected a factor of 1 or more, got `" + c.value + "`");
        }
        return r;
    }

    Block block(const Node& n, Block::Mode mode = Block::Mode::Serial) {
        Block b;
        b.mode = mode;
        if (n.shape != Shape::Map) {
            bad(n.line, n.key + ": steps are written `name: { run: … }`, one under the other");
            return b;
        }
        for (const auto& c : n.children) {
            if (c.shape != Shape::Map && has(kVerbs, c.key)) {
                bad(c.line, "`" + c.key + "` needs a step name above it: `" + n.key + ": { name: { " + c.key + ": … } }`");
                continue;
            }
            b.steps.push_back(step(c));
        }
        return b;
    }

    void applyDefaults(Node& n, const std::string& verb) {
        static const std::map<std::string, Names> to = {
            {"model", {"agent", "llm"}},
            {"timeout", {"run", "tool", "agent", "llm", "relic", "feed"}},
            {"retry", {"run", "tool", "agent", "llm", "relic", "feed"}},
            {"shell", {"run"}}, {"cwd", {"run"}},
            {"sandbox", {"run", "tool", "agent"}},
        };
        for (const auto& c : defaults.children) {
            auto it = to.find(c.key);
            if (it != to.end() && has(it->second, verb) && !ManifestYaml::find(n, c.key)) n.children.push_back(c);
        }
    }

    Step step(const Node& given) {
        Step s;
        s.id = given.key;
        s.line = given.line;
        if (given.shape != Shape::Map) {
            bad(given.line, s.id + ": a step is a name and what it does, `" + s.id + ": { run: … }`");
            return s;
        }
        Node n = given;
        if (const auto* use = ManifestYaml::find(given, "use")) {
            const Node* t = templates ? ManifestYaml::find(*templates, use->value) : nullptr;
            if (!t) {
                Names all;
                if (templates) for (const auto& c : templates->children) all.push_back(c.key);
                bad(use->line, s.id + ": there is no template `" + use->value + "`" + meant(use->value, all));
            } else {
                n = merged(*t, given);
            }
        }
        Names verbs;
        for (const auto& c : n.children)
            if (has(kVerbs, c.key)) verbs.push_back(c.key);
        if (verbs.size() != 1) {
            std::string why;
            if (verbs.empty()) {
                for (const auto& c : n.children) {
                    if (has(kEvery, c.key)) continue;
                    const std::string near = nearest(c.key, kVerbs);
                    if (!near.empty()) why = ". Is `" + c.key + "` meant to be `" + near + "`?";
                }
                why = s.id + ": says nothing to do. It needs one of run, tool, agent, llm, ask, steps, …" + why;
            } else {
                why = s.id + ": does two things, `" + verbs[0] + "` and `" + verbs[1] + "`. Make two steps";
            }
            bad(given.line, why);
            return s;
        }
        const std::string verb = verbs[0];
        applyDefaults(n, verb);
        const Names& own = kOwn.at(verb);
        for (const auto& c : n.children) {
            if (c.key == verb || has(kEvery, c.key) || has(own, c.key)) continue;
            std::string where;
            for (const auto& [v, keys] : kOwn)
                if (has(keys, c.key)) where += (where.empty() ? "" : ", ") + ("`" + v + "`");
            Names all = kEvery;
            all.insert(all.end(), own.begin(), own.end());
            bad(c.line, s.id + ": " + (where.empty() ? "there is no `" + c.key + "`" + meant(c.key, all)
                                                     : "`" + c.key + "` does nothing on a `" + verb + "` step, it goes with " + where));
        }
        for (const auto& c : n.children) key(s, n, verb, c);
        if (s.each.isNull() && ManifestYaml::find(n, "as")) bad(s.line, s.id + ": `as` names the item of an `each:`, and there is none");
        if (!s.each.isNull() && !s.matrix.isNull()) bad(s.line, s.id + ": `each` and `matrix` on one step. Put one on a group around it");
        if (s.verb == Verb::Agent && trimmed(s.text).empty()) bad(s.line, s.id + ": an agent needs a `prompt:`");
        if (s.verb == Verb::If && s.body.empty() && s.otherwise.empty()) bad(s.line, s.id + ": an `if:` needs `then:` or `else:`");
        if (!s.escalate.empty() && !s.escalateMs) bad(s.line, s.id + ": escalate needs `after: 15m`");
        return s;
    }

    void key(Step& s, const Node& step, const std::string& verb, const Node& c) {
        const std::string& k = c.key;
        if (k == verb) return theVerb(s, verb, c);
        if (k == "title") s.title = c.value;
        else if (k == "needs") s.needs = texts(c);
        else if (k == "when") s.when = c.value;
        else if (k == "each") s.each = json(c);
        else if (k == "as") s.as = c.value;
        else if (k == "at_once") s.atOnce = countOrExpr(c);
        else if (k == "matrix") {
            s.matrix = json(c);
            if (!s.matrix.isObject() || s.matrix.empty()) bad(c.line, s.id + ": matrix is `{ name: [values], … }`");
        } else if (k == "except") {
            s.except = json(c);
            if (!ManifestYaml::find(step, "matrix")) bad(c.line, s.id + ": `except` takes combinations out of a `matrix:`, and there is none");
        } else if (k == "repeat") {
            s.repeat.on = true;
            if (c.shape != Shape::Map) {
                s.repeat.max = countOrExpr(c);
            } else {
                known(c, {"until", "max", "every"}, s.id + ": repeat");
                for (const auto& r : c.children) {
                    if (r.key == "until") s.repeat.until = r.value;
                    if (r.key == "max") s.repeat.max = countOrExpr(r);
                    if (r.key == "every") s.repeat.everyMs = duration(r);
                }
                if (s.repeat.until.empty() && !ManifestYaml::find(c, "max")) bad(c.line, s.id + ": repeat needs `until:` or `max:`");
            }
        } else if (k == "retry") s.retry = retry(c);
        else if (k == "timeout") s.timeoutMs = duration(c);
        else if (k == "on_fail") {
            s.goOn = c.value == "continue";
            if (c.value != "continue" && c.value != "stop") bad(c.line, s.id + ": on_fail is `stop` or `continue`. For more, use `catch:`");
        } else if (k == "catch") s.onCatch = block(c);
        else if (k == "finally") s.onFinally = block(c);
        else if (k == "undo") s.undo = block(c);
        else if (k == "cache") {
            s.cache.on = c.shape == Shape::Map || c.value == "true" || c.value == "yes";
            if (c.shape == Shape::Map) {
                known(c, {"files", "for"}, s.id + ": cache");
                if (const auto* f = ManifestYaml::find(c, "files")) s.cache.files = texts(*f);
                if (const auto* f = ManifestYaml::find(c, "for")) s.cache.forMs = duration(*f);
            }
        } else if (k == "artifacts") s.artifacts = texts(c);
        else if (k == "write") s.write = c.value;
        else if (k == "remember") s.remember = json(c);
        else if (k == "lock") {
            if (c.shape == Shape::Map) {
                known(c, {"name", "wait"}, s.id + ": lock");
                s.lock = ManifestYaml::get(c, "name");
                if (const auto* w = ManifestYaml::find(c, "wait")) s.lockWaitMs = duration(*w);
            } else s.lock = c.value;
        } else if (k == "shell") s.shell = c.value;
        else if (k == "cwd") s.cwd = c.value;
        else if (k == "stdin") s.stdinText = c.value;
        else if (k == "env") s.env = json(c);
        else if (k == "with") s.with = json(c);
        else if (k == "prompt") s.text = c.value;
        else if (k == "system") s.system = c.value;
        else if (k == "session") s.session = c.value;
        else if (k == "show") s.show = c.value;
        else if (k == "model") s.models = texts(c);
        else if (k == "files") s.files = texts(c);
        else if (k == "tools") { s.tools = texts(c); s.toolsGiven = true; }
        else if (k == "options") s.options = texts(c);
        else if (k == "default") { s.fallback = c.value; s.hasFallback = true; }
        else if (k == "escalate") {
            known(c, {"after", "steps"}, s.id + ": escalate");
            if (const auto* a = ManifestYaml::find(c, "after")) s.escalateMs = duration(*a);
            if (const auto* b = ManifestYaml::find(c, "steps")) s.escalate = block(*b);
        } else if (k == "returns") s.returns = contract(c);
        else if (k == "repair") s.repair = whole_(c);
        else if (k == "limits") s.limits = limits(c);
        else if (k == "sandbox") s.sandbox = sandbox(c);
        else if (k == "then") s.body = block(c);
        else if (k == "else") s.otherwise = block(c);
        else if (k == "cases") {
            if (c.shape != Shape::Map) bad(c.line, s.id + ": cases are `value: { steps }`");
            for (const auto& one : c.children) s.cases.emplace_back(one.key, block(one));
        }
    }

    void theVerb(Step& s, const std::string& verb, const Node& c) {
        auto scalar = [&](std::string& into) {
            if (c.shape != Shape::Scalar) bad(c.line, s.id + ": `" + verb + "` takes text");
            else if (trimmed(c.value).empty()) bad(c.line, s.id + ": `" + verb + "` is empty");
            into = c.value;
        };
        if (verb == "run") { s.verb = Verb::Run; scalar(s.text); }
        else if (verb == "tool") { s.verb = Verb::Tool; scalar(s.target); }
        else if (verb == "agent") { s.verb = Verb::Agent; scalar(s.target); }
        else if (verb == "llm") { s.verb = Verb::Llm; scalar(s.text); }
        else if (verb == "ask") { s.verb = Verb::Ask; scalar(s.text); }
        else if (verb == "workflow") { s.verb = Verb::Workflow; scalar(s.target); }
        else if (verb == "relic") {
            s.verb = Verb::Relic;
            scalar(s.target);
            if (s.target.find('.') == std::string::npos && s.target.find("${") == std::string::npos)
                bad(c.line, s.id + ": a relic step names the endpoint too, `" + c.value + ".endpoint`");
        } else if (verb == "feed") { s.verb = Verb::Feed; scalar(s.target); }
        else if (verb == "emit") { s.verb = Verb::Emit; scalar(s.target); }
        else if (verb == "if") { s.verb = Verb::If; scalar(s.text); }
        else if (verb == "switch") { s.verb = Verb::Switch; scalar(s.text); }
        else if (verb == "fail") { s.verb = Verb::Fail; scalar(s.text); }
        else if (verb == "return") { s.verb = Verb::Return; s.with = json(c); }
        else if (verb == "set") {
            s.verb = Verb::Set;
            s.with = json(c);
            if (!s.with.isObject()) bad(c.line, s.id + ": set is `{ name: value, … }`");
        } else if (verb == "wait") {
            s.verb = Verb::Wait;
            if (c.shape == Shape::Map) {
                known(c, {"event", "when"}, s.id + ": wait");
                s.target = ManifestYaml::get(c, "event");
                s.show = ManifestYaml::get(c, "when");
                if (s.target.empty()) bad(c.line, s.id + ": wait for what? `{ event: name }`");
            } else {
                s.text = c.value;
                if (s.text.find("${") == std::string::npos) duration(c);
            }
        } else {
            s.verb = Verb::Group;
            s.body = block(c, verb == "steps" ? Block::Mode::Serial : verb == "race" ? Block::Mode::Race : Block::Mode::Parallel);
            if (s.body.empty()) bad(c.line, s.id + ": an empty group");
        }
    }

    void top(const Node& root) {
        known(root, kTop, "workflow");
        auto each = [&](const char* k) -> std::vector<Node> {
            const auto* n = ManifestYaml::find(root, k);
            return n ? n->children : std::vector<Node>{};
        };
        templates = ManifestYaml::find(root, "templates");
        if (const auto* n = ManifestYaml::find(root, "defaults")) {
            known(*n, {"model", "timeout", "retry", "shell", "cwd", "sandbox"}, "defaults");
            defaults = *n;
        }
        if (const auto* n = ManifestYaml::find(root, "input")) d.input = contract(*n);
        if (const auto* n = ManifestYaml::find(root, "limits")) d.limits = limits(*n);
        if (const auto* n = ManifestYaml::find(root, "sandbox")) d.sandbox = sandbox(*n);
        for (const auto& c : each("vars")) {
            d.vars.emplace_back(c.key, json(c));
            d.lines[c.key] = c.line;
        }
        Node typed;
        typed.shape = Shape::Map;
        if (const auto* n = ManifestYaml::find(root, "output"); n && n->shape != Shape::Map)
            bad(n->line, "output: needs names, as in `output: { result: … }`");
        for (const auto& c : each("output")) {
            const auto* value = c.shape == Shape::Map ? ManifestYaml::find(c, "value") : nullptr;
            if (value && ManifestYaml::find(c, "type")) typed.children.push_back(c);
            d.output.emplace_back(c.key, value ? json(*value) : json(c));
            d.lines[c.key] = c.line;
        }
        if (!typed.children.empty()) d.outputSchema = contract(typed);
        for (const auto& c : each("models")) {
            if (c.shape == Shape::Map) {
                known(c, {"provider", "model", "temperature", "max_tokens", "thinking", "base_url"}, "models: " + c.key);
                d.modelDetails[c.key] = json(c);
                const std::string p = ManifestYaml::get(c, "provider"), m = ManifestYaml::get(c, "model");
                d.models[c.key] = {p.empty() ? m : p + "/" + m};
            } else {
                d.models[c.key] = texts(c);
            }
        }
        for (const auto& raw : each("secrets")) {
            const Node c = whole(raw);
            auto one = [&](const Node& s) {
                Secret x;
                x.name = s.key;
                if (s.shape == Shape::Map) {
                    known(s, {"env", "command", "file"}, "secrets: " + s.key);
                    x.env = ManifestYaml::get(s, "env");
                    x.command = ManifestYaml::get(s, "command");
                    x.file = ManifestYaml::get(s, "file");
                } else {
                    bad(s.line, "secrets: `" + s.key + "` has a value in the file. Name where it comes from: `{ env: NAME }` or `{ command: … }`");
                }
                d.secrets.push_back(x);
            };
            if (raw.isList && c.shape == Shape::Scalar) d.secrets.push_back({c.value, c.value, "", ""});
            else if (raw.isList) for (const auto& s : c.children) one(s);
            else one(c);
        }
        if (const auto* n = ManifestYaml::find(root, "concurrency")) {
            known(*n, {"key", "busy"}, "concurrency");
            d.lockKey = ManifestYaml::get(*n, "key", d.name);
            d.whenBusy = ManifestYaml::get(*n, "busy", "wait");
            if (!has({"wait", "skip", "cancel"}, d.whenBusy)) bad(n->line, "concurrency: busy is wait, skip or cancel");
        }
        imports(root, {"tools", "agents", "relics", "feeds", "workflows"});
        for (const auto& raw : each("on")) trigger(whole(raw));
        if (const auto* n = ManifestYaml::find(root, "steps")) d.steps = block(*n);
        if (const auto* n = ManifestYaml::find(root, "catch")) d.onCatch = block(*n);
        if (const auto* n = ManifestYaml::find(root, "finally")) d.onFinally = block(*n);
        for (const auto& c : each("tests")) {
            known(c, {"input", "mock", "expect", "state"}, "tests: " + c.key);
            TestCase t;
            t.name = c.key;
            t.line = c.line;
            for (const auto& k : c.children) {
                if (k.key == "input") t.input = json(k);
                if (k.key == "mock") t.mock = json(k);
                if (k.key == "state") t.state = json(k);
                if (k.key == "expect") {
                    known(k, {"status", "output", "ran", "skipped", "undone", "error", "failed"}, "tests: " + c.key + ": expect");
                    t.expect = json(k);
                }
            }
            d.tests.push_back(t);
        }
    }

    void imports(const Node& root, const Names& kinds) {
        const auto* n = ManifestYaml::find(root, "import");
        if (!n) return;
        known(*n, kinds, "import");
        for (const auto& c : n->children) {
            Names& out = d.imports[c.key];
            for (const auto& one : c.children) {
                const Node item = whole(one);
                // `{ use: watch, as: build_log, with: … }` is known as its label.
                out.push_back(item.shape == Shape::Map ? ManifestYaml::get(item, "as", ManifestYaml::get(item, "use")) : item.value);
            }
        }
    }

    void trigger(const Node& n) {
        static const Names what = {"every", "cron", "feed", "event", "workflow", "files"};
        Trigger t;
        t.line = n.line;
        known(n, {"every", "cron", "feed", "event", "workflow", "files", "changes", "when", "input"}, "on");
        int kinds = 0;
        for (const auto& c : n.children) {
            if (has(what, c.key)) ++kinds;
            if (c.key == "every") { t.kind = Trigger::Kind::Every; t.everyMs = duration(c); t.what = c.value; }
            if (c.key == "cron") { t.kind = Trigger::Kind::Cron; t.what = c.value; }
            if (c.key == "feed") { t.kind = Trigger::Kind::Feed; t.what = c.value; }
            if (c.key == "event") { t.kind = Trigger::Kind::Event; t.what = c.value; }
            if (c.key == "workflow") { t.kind = Trigger::Kind::Workflow; t.what = c.value; }
            if (c.key == "files") { t.kind = Trigger::Kind::Files; t.files = texts(c); }
            if (c.key == "changes") t.changes = c.value;
            if (c.key == "when") t.when = c.value;
            if (c.key == "input") t.input = json(c);
        }
        if (kinds != 1) bad(n.line, "on: each entry is one of every, cron, feed, event, workflow or files");
        if (t.kind == Trigger::Kind::Cron) {
            std::istringstream ss(t.what);
            int fields = 0;
            for (std::string f; ss >> f;) ++fields;
            if (fields != 5) bad(n.line, "cron: expected five fields, `minute hour day month weekday`, got `" + t.what + "`");
        }
        d.triggers.push_back(t);
    }

    // ── The older form: a list of `id:`/`type:` steps ──

    static int num(const Node& n, const std::string& k, int def) {
        try {
            return std::stoi(ManifestYaml::field(n, k, std::to_string(def)));
        } catch (...) {
            return def;
        }
    }

    Block olderBlock(const Node* n, Block::Mode mode = Block::Mode::Serial) {
        Block b;
        b.mode = mode;
        if (!n) return b;
        if (n->shape == Shape::Map && !n->isList) b.steps.push_back(olderStep(*n));
        else for (const auto& c : n->children) b.steps.push_back(olderStep(c));
        return b;
    }

    Step olderStep(const Node& n) {
        auto get = [&](const std::string& k, const std::string& def = "") { return ManifestYaml::field(n, k, def); };
        auto value = [&](const std::string& k) {
            const auto* c = ManifestYaml::find(n, k);
            return c ? json(*c) : Json::Value();
        };
        auto under = [&](const std::string& k) { return ManifestYaml::find(n, k); };
        Step s;
        s.older = true;
        s.line = n.line;
        s.id = get("id");
        s.title = get("name");
        s.alias = get("response_var");
        s.goOn = get("on_error", "abort") != "abort";
        s.retry.times = num(n, "max_retries", 0);
        s.with = value("params");
        if (const auto* t = under("timeout")) {
            // Plain seconds then. It was read and never used, so 30 is no wish.
            const long long ms = parseDuration(t->value.find_first_not_of("0123456789") == std::string::npos ? t->value + "s" : t->value);
            s.timeoutMs = std::max(0ll, ms);
        }
        std::string type = get("type");
        const Node* steps = under("steps") ? under("steps") : under("step");
        auto group = [&](Block b) { s.verb = Verb::Group; s.body = std::move(b); };
        if (type.empty()) {
            for (const char* k : {"tool", "agent", "workflow", "relic", "feed", "condition"})
                if (!get(k).empty()) { type = k; break; }
        }
        if (type == "tool") { s.verb = Verb::Tool; s.target = get("tool"); }
        else if (type == "agent") {
            s.verb = Verb::Agent;
            s.target = get("agent");
            // `prompt:` on the step was dropped before, and the agent got "Execute task".
            for (const auto& t : {s.with.isObject() ? s.with.get("instruction", "").asString() : "",
                                  s.with.isObject() ? s.with.get("query", "").asString() : "",
                                  s.with.isObject() ? s.with.get("prompt", "").asString() : "", get("prompt")})
                if (s.text.empty()) s.text = t;
            if (s.text.empty()) {  // it got "Execute task" and nothing else; give it what the step has
                s.text = "Execute task";
                for (const auto& k : s.with.isObject() ? s.with.getMemberNames() : Names{}) s.text += "\n" + k + ": " + toText(s.with[k]);
                d.problems.push_back({s.line, false, s.id + ": an agent step without `params.instruction`"});
            }
        } else if (type == "condition") {
            s.verb = Verb::If;
            s.text = get("condition");
            s.body = olderBlock(under("then"));
            s.otherwise = olderBlock(under("else"));
        } else if (type == "parallel" || type == "parallel_join") {
            group(olderBlock(steps, Block::Mode::Parallel));
            s.body.lenient = type == "parallel";
        } else if (type == "parallel_race") group(olderBlock(steps, Block::Mode::Race));
        else if (type == "workflow") { s.verb = Verb::Workflow; s.target = get("workflow"); }
        else if (type == "loop") {
            group(olderBlock(under("body") ? under("body") : steps));
            s.repeat.on = true;
            s.repeat.until = get("condition");
            s.repeat.max = num(n, "max_iterations", 100);
            s.repeat.testFirst = !s.repeat.until.empty();
        } else if (type == "map" || type == "reduce") {
            group(olderBlock(steps));
            s.each = value("over");
            s.as = get("as", "item");
            if (s.each.isNull()) bad(s.line, s.id + ": `" + type + "` needs `over:`");
            if (type == "reduce") {
                s.accVar = get("acc_var", "acc");
                s.accStart = get("initial");
            }
        } else if (type == "switch") {
            s.verb = Verb::Switch;
            s.text = get("on");
            if (const auto* cases = under("cases"))
                for (const auto& c : cases->children) s.cases.emplace_back(ManifestYaml::field(c, "value"), olderBlock(ManifestYaml::find(c, "steps")));
            s.otherwise = olderBlock(under("default"));
        } else if (type == "try_catch") {
            const Node* t = under("try_catch") ? under("try_catch") : &n;
            group(olderBlock(ManifestYaml::find(*t, "body")));
            s.onCatch = olderBlock(ManifestYaml::find(*t, "catch"));
            s.onFinally = olderBlock(ManifestYaml::find(*t, "finally"));
        } else if (type == "human") {
            s.verb = Verb::Ask;
            s.text = get("prompt");
            s.fallback = get("default");
            s.hasFallback = !s.fallback.empty();
            if (const auto* o = under("options")) s.options = texts(*o);
            s.timeoutMs = 1000ll * num(n, "timeout_sec", 0);
        } else if (type == "relic") { s.verb = Verb::Relic; s.target = get("relic") + "." + get("action"); }
        else if (type == "feed") { s.verb = Verb::Feed; s.target = get("feed"); }
        else if (type == "emit") { s.verb = Verb::Emit; s.target = get("event"); s.with = value("payload"); }
        else if (type == "checkpoint") {
            s.verb = Verb::Set;
            s.with = Json::Value(Json::objectValue);
            s.with["id"] = s.id;
            s.with["message"] = get("message");
            s.with["state"] = value("state");
        } else if (type == "return") {
            s.verb = Verb::Return;
            s.with = value("value");
            if (s.with.isNull()) s.with = get("value");
        } else {
            static const Names types = {"tool", "agent", "condition", "parallel", "parallel_join", "parallel_race", "workflow", "loop",
                                        "map", "reduce", "switch", "try_catch", "human", "relic", "feed", "emit", "checkpoint", "return"};
            bad(n.line, s.id + ": there is no step type `" + type + "`" + meant(type, types));
        }
        return s;
    }

    void older(const Node& root) {
        d.older = true;
        for (const char* k : {"input_schema", "inputSchema", "input"})
            if (const auto* n = ManifestYaml::find(root, k)) {
                const Json::Value v = json(*n);
                d.input = v.isObject() && v.isMember("properties") ? v : contract(*n);
                break;
            }
        if (const auto* n = ManifestYaml::find(root, "output_schema")) d.outputSchema = json(*n);
        imports(root, {"tools", "agents", "relics", "feeds", "workflows"});
        for (const auto& f : ManifestYaml::getList(root, "triggers")) {
            Trigger t;
            t.kind = Trigger::Kind::Feed;
            t.what = f;
            d.triggers.push_back(t);
        }
        if (const auto* n = ManifestYaml::find(root, "steps")) d.steps = olderBlock(n);
    }
};
}  // namespace

static bool isOlder(const Node& root) {
    const auto* steps = ManifestYaml::find(root, "steps");
    return steps && steps->shape == Shape::List;
}

static std::string slurp(const std::string& path) {
    std::ifstream f(path);
    return {std::istreambuf_iterator<char>(f), {}};
}

static std::string besides(const std::string& path, const std::string& name) {
    const fs::path dir = fs::path(path).parent_path();
    for (const auto& p : {fs::path(name), dir / name, dir / (name + ".yml"), dir / (name + ".yaml")}) {
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) return p.string();
    }
    return "";
}

Definition readWorkflow(const std::string& yaml, const std::string& path, const FindWorkflow& finder) {
    Definition d;
    d.path = path;
    Reader r{d, nullptr, {}};
    if (const YamlProblem bad = yamlProblem(yaml); bad.line) {
        d.name = fs::path(path).stem().string();
        r.bad(bad.line, "not valid YAML: " + bad.text);
        return d;
    }
    Node root = ManifestYaml::parse(yaml);

    std::set<std::string> seen{path};
    for (const auto* up = ManifestYaml::find(root, "extends"); up;) {
        const int line = up->line;
        const std::string want = up->value;
        std::string from = besides(path, want);
        if (from.empty() && finder) from = finder(want);
        if (from.empty() || !seen.insert(from).second) {
            r.bad(line, from.empty() ? "extends: there is no workflow `" + want + "`" : "extends: `" + want + "` extends itself");
            break;
        }
        Node base = ManifestYaml::parse(slurp(from));
        setLines(base, line);
        root.children.erase(std::remove_if(root.children.begin(), root.children.end(), [](const Node& c) { return c.key == "extends"; }),
                            root.children.end());
        if (isOlder(base) != isOlder(root) && ManifestYaml::find(root, "steps")) {
            r.bad(line, "extends: `" + want + "` is written in the older form. `leviathan workflow migrate` turns it into this one");
            break;
        }
        if (isOlder(base) && ManifestYaml::find(root, "steps")) {  // older files: the parent's steps come first
            for (auto& c : base.children)
                if (c.key == "steps")
                    for (auto& own : root.children)
                        if (own.key == "steps") own.children.insert(own.children.begin(), c.children.begin(), c.children.end());
        }
        // Names, tests and triggers are the child's own.
        base.children.erase(std::remove_if(base.children.begin(), base.children.end(),
                                           [](const Node& c) { return c.key == "tests" || c.key == "on"; }), base.children.end());
        root = merged(base, root, true);
        up = ManifestYaml::find(root, "extends");
    }
    if (const auto* drop = ManifestYaml::find(root, "drop")) {
        const Node names = *drop;
        for (auto& c : root.children)
            if (c.key == "steps")
                for (const auto& n : texts(names))
                    if (!dropStep(c, n)) r.bad(names.line, "drop: there is no step `" + n + "`");
    }

    d.name = ManifestYaml::get(root, "name");
    d.version = ManifestYaml::get(root, "version");
    d.summary = ManifestYaml::get(root, "summary");
    d.description = ManifestYaml::get(root, "description");
    d.tags = ManifestYaml::getList(root, "tags");
    if (d.name.empty()) r.bad(1, "a workflow needs a `name:`");
    if (const std::string kind = ManifestYaml::get(root, "kind"); !kind.empty() && kind != "Workflow") r.bad(1, "kind is `" + kind + "`, not Workflow");
    if (isOlder(root)) r.older(root);
    else r.top(root);
    if (d.steps.empty()) r.bad(1, "a workflow needs `steps:`");
    checkWorkflow(d);
    std::stable_sort(d.problems.begin(), d.problems.end(), [](const Problem& a, const Problem& b) { return a.line < b.line; });
    return d;
}

// ── Checks ──

namespace {
struct Checker {
    Definition& d;
    std::map<std::string, const Step*> steps;     // by name, and by alias
    std::map<std::string, std::string> owner;     // step -> the looping step around it
    Names stepNames;

    void bad(int line, const std::string& text) { d.problems.push_back({line, !d.older, text}); }
    void note(int line, const std::string& text) { d.problems.push_back({line, false, text}); }

    struct Scope {
        std::set<std::string> names;              // steps and loop names
        std::map<std::string, const Json::Value*> matrix;
        std::set<std::string> later;              // below in this block, not run yet
        bool error = false, round = false;
        const Step* matrixStep = nullptr;
    };

    void collect(const Block& b, const std::string& loop) {
        for (const auto& s : b.steps) {
            if (!s.id.empty()) {
                if (steps.count(s.id) && !d.older)
                    bad(s.line, "two steps are called `" + s.id + "` (the other is on line " + std::to_string(steps[s.id]->line) + ")");
                if (!std::regex_match(s.id, kName)) bad(s.line, "`" + s.id + "` is no step name: letters, digits, `_` and `-`");
                if (has(kReserved, s.id)) bad(s.line, "`" + s.id + "` is taken, it means something in `${ }`. Call the step something else");
                steps[s.id] = &s;
                stepNames.push_back(s.id);
                owner[s.id] = loop;
            }
            if (!s.alias.empty()) { steps[s.alias] = &s; owner[s.alias] = loop; }
            const std::string inner = !s.each.isNull() || !s.matrix.isNull() ? s.id : loop;
            for (const auto& [_, k] : blocksOf(s)) collect(*k, inner);
        }
    }

    // What can be read from a step that promised no shape. False when that depends on what it calls.
    static bool fieldsOf(const Step& s, Names& out) {
        switch (s.verb) {
            case Verb::Run: out = {"output", "stderr", "code"}; break;
            case Verb::Llm: out = {"output", "model", "tokens", "cost"}; break;
            case Verb::Agent: out = {"output", "model", "tokens", "cost", "turns"}; break;
            case Verb::Ask: out = {"by"}; break;
            case Verb::Set:
                if (!s.with.isObject()) return false;
                out = s.with.getMemberNames();
                break;
            default: return false;
        }
        for (const char* k : {"value", "ok", "error", "ms", "attempts"}) out.push_back(k);
        if (s.cache.on) out.push_back("cached");
        if (!s.artifacts.empty()) out.push_back("artifacts");
        if (!s.write.empty()) out.push_back("wrote");
        return true;
    }

    // `who` for `input.who`: the whole name of something named by half of it.
    std::string whereIs(const std::string& n) const {
        if (d.input["properties"].isObject() && d.input["properties"].isMember(n)) return "input." + n;
        for (const auto& [k, _] : d.vars) if (k == n) return "vars." + n;
        for (const auto& s : d.secrets) if (s.name == n) return "secrets." + n;
        for (const auto& [name, s] : steps) {
            if (s->returns.isObject() && s->returns["properties"].isMember(n)) return name + "." + n;
            if (s->verb == Verb::Set && s->with.isObject() && s->with.isMember(n)) return name + "." + n;
        }
        return "";
    }

    // A script that gives `n` a value of its own means that one.
    static bool setsItself(const Step& s, const std::string& n) {
        if (s.env.isObject() && s.env.isMember(n)) return true;
        if (std::regex_search(s.text, std::regex("(^|[^A-Za-z0-9_$.])" + n + "[+]?="))) return true;
        return std::regex_search(s.text, std::regex("(for|read|local|declare|export|mapfile|readarray)[^\n;|]*[ \t]" + n + "([^A-Za-z0-9_]|$)"));
    }

    void path(const Step* at, int line, const Reading& r, const Scope& sc) {
        const std::string who = at ? at->id + ": " : "output: ";
        const std::string& n = r.ref.name;
        const std::string first = r.ref.path.substr(0, r.ref.path.find('.'));
        auto field = [&](const Json::Value& schema, const std::string& of, bool record) {
            const Json::Value* s = &schema;
            std::istringstream parts(r.ref.path);
            std::string said = of;
            bool top = true;
            for (std::string p; std::getline(parts, p, '.'); top = false) {
                if (!s->isObject()) return;
                if ((*s)["type"] == "array") {
                    if (p != "*" && p.find_first_not_of("0123456789") != std::string::npos) return;
                    s = &(*s)["items"];
                    continue;
                }
                if (!(*s)["properties"].isObject()) return;
                if (!(*s)["properties"].isMember(p)) {
                    static const Names common = {"ok", "error", "ms", "value", "output", "skipped", "items", "failed", "rounds",
                                                 "history", "attempts", "model", "tokens", "cost", "code"};
                    if (top && record && has(common, p)) return;
                    Names all = (*s)["properties"].getMemberNames();
                    bad(line, who + "`" + said + "` has no `" + p + "`" + meant(p, all));
                    return;
                }
                said += "." + p;
                s = &(*s)["properties"][p];
            }
        };
        if (n == "input") {
            if (!d.input.isNull()) return field(d.input, "input", false);
            if (r.ref.path.empty() || d.older) return;
            return bad(line, who + "`input." + r.ref.path + "`, and the workflow takes no input");
        }
        if (n == "vars") {
            for (const auto& [k, _] : d.vars) if (k == first) return;
            return bad(line, who + "there is no `vars." + first + "`");
        }
        if (n == "secrets") {
            if (std::none_of(d.secrets.begin(), d.secrets.end(), [&](const Secret& s) { return s.name == first; }))
                return bad(line, who + "`" + first + "` is not in `secrets:`");
            if (r.place != Place::Params)
                bad(line, who + "a secret goes into `env:` or `with:` and nowhere else. Give it to the script as `env: { " + first +
                              ": \"${secrets." + first + "}\" }` and read `$" + first + "`");
            return;
        }
        if (n == "run") {
            static const Names fields = {"id", "dir", "here", "date", "time", "started_by", "workflow"};
            if (!r.ref.path.empty() && !has(fields, first)) bad(line, who + "`run` has no `" + first + "`" + meant(first, fields));
            return;
        }
        if (n == "state" || n == "env" || n == "trigger" || n == "attempt") return;
        if (n == "steps") return;
        if (n == "error") {
            if (!sc.error) bad(line, who + "`error` is only there inside `catch:`");
            return;
        }
        if (n == "round") {
            if (!sc.round) bad(line, who + "`round` is only there inside a `repeat:`");
            return;
        }
        if (n == "matrix" && sc.matrixStep) {
            if (!first.empty() && !sc.matrixStep->matrix.isMember(first))
                bad(line, who + "the matrix has no `" + first + "`" + meant(first, sc.matrixStep->matrix.getMemberNames()));
            return;
        }
        if (sc.names.count(n)) {
            auto it = steps.find(n);
            if (it != steps.end() && it->second != at && sc.later.count(n))
                return bad(line, who + "`" + n + "` runs after this step, so it has no answer yet");
            if (it == steps.end() || first.empty()) return;
            const Step& s = *it->second;
            if (!s.each.isNull() || !s.matrix.isNull() || s.repeat.on) return;
            if (s.returns.isObject()) return field(s.returns, n, true);
            Names own;
            if (!fieldsOf(s, own) || has(own, first)) return;
            std::string all;
            for (const auto& f : own) all += (all.empty() ? "`" : ", `") + f + "`";
            return bad(line, who + "`" + n + "` has no `" + first + "`" + meant(first, own) + ". It has " + all +
                                 (s.verb == Verb::Run || s.verb == Verb::Llm || s.verb == Verb::Agent ? ", and what its `returns:` names" : ""));
        }
        if (steps.count(n)) {
            const std::string& loop = owner[n];
            if (!loop.empty() && sc.names.count(loop))
                return bad(line, who + "`" + n + "` runs once per item of `" + loop + "`. Read all of them as `" + loop + ".*." + n + "`");
            if (!r.ref.needed) return;
            return bad(line, who + "`" + n + "` cannot be seen from here");
        }
        // Unknown. In a script `${x}` on its own may be the shell's, unless it names something here.
        if (!r.ref.needed && r.ref.path.empty()) {
            const std::string is = whereIs(n);
            if (r.place == Place::Script && (is.empty() || (at && setsItself(*at, n)))) return;
            if (r.place != Place::Script && is.empty() && r.source != "${" + n + "}") return;  // left of `??`
            return bad(line, who + "there is no `" + n + "`" +
                                 (!is.empty() ? ", did you mean `${" + is + "}`" : ". For the text itself write `$${" + n + "}`, for the environment `${env." + n + "}`"));
        }
        if (!r.ref.needed && r.place == Place::Script) return;
        Names all(sc.names.begin(), sc.names.end());
        for (const char* k : {"input", "vars", "secrets", "state", "env", "run", "trigger"}) all.push_back(k);
        bad(line, who + "there is no `" + n + "`" + meant(n, all));
    }

    void expect(const Step& s, const Scope& outer, const Scope& inner) {
        std::set<std::string> said;
        auto error = [&](const std::string& e) { if (said.insert(e).second) bad(s.line, s.id + ": " + e); };
        bool rawInput = false;
        readingsOf(s, [&](const Reading& r) {
            if (!said.insert(r.source + "\n" + r.ref.name + "." + r.ref.path).second) return;
            path(&s, s.line, r, inner);
            const std::string in = r.source.rfind("${", 0) == 0 && r.source.back() == '}' ? r.source.substr(2, r.source.size() - 3) : r.source;
            if (!s.older)
                for (const auto& w : Expr::compile(in)->words())
                    if (inner.names.count(w) && said.insert("word " + w + in).second)
                        note(s.line, s.id + ": in `" + trimmed(in) + "`, `" + w + "` is the word and not the value of `" + w + "`. Write `${" + w + "}` for that");
            if (r.raw && r.place == Place::Script && (r.ref.name == "input" || r.ref.name == "trigger")) rawInput = true;
        }, error);
        if (rawInput && !s.older) note(s.line, s.id + ": pastes an input into the script with `raw`, so who starts the workflow can run anything");
        (void)outer;
    }

    void block(const Block& b, Scope sc) {
        for (const auto& s : b.steps) visibleNames(s, sc.names);
        const auto waits = waitsOf(b);
        if (!d.older) {
            if (const std::string c = cycleIn(b, waits); !c.empty()) bad(b.steps[0].line, "`" + c + "` waits for itself through the steps it needs");
        }
        for (size_t i = 0; i < b.steps.size(); ++i) {
            const Step& s = b.steps[i];
            if (s.needs)
                for (const auto& want : *s.needs) {
                    Names here;
                    std::set<std::string> visible;
                    for (const auto& o : b.steps) { here.push_back(o.id); if (&o != &s) visibleNames(o, visible); }
                    if (want == s.id) bad(s.line, s.id + ": needs itself");
                    else if (!visible.count(want))
                        bad(s.line, s.id + ": needs `" + want + "`, " + (steps.count(want) ? "which is not in the same block" : "and there is no such step" + meant(want, here)));
                }
            Scope in = sc;
            if (b.mode == Block::Mode::Serial && !sc.round && !s.needs)
                for (size_t j = i + 1; j < b.steps.size(); ++j) {
                    std::set<std::string> v;
                    visibleNames(b.steps[j], v);
                    in.later.insert(v.begin(), v.end());
                }
            if (!s.each.isNull()) {
                if (!std::regex_match(s.as, kName)) bad(s.line, s.id + ": `as: " + s.as + "` is no name");
                if (steps.count(s.as) && !s.older) bad(s.line, s.id + ": `as: " + s.as + "` is also a step");
                in.names.insert(s.as);
                in.names.insert(s.as + "_index");
            }
            if (!s.matrix.isNull()) { in.matrixStep = &s; in.names.insert("matrix"); }
            if (!s.accVar.empty()) in.names.insert(s.accVar);
            if (s.repeat.on) in.round = true;
            expect(s, sc, in);
            if (s.verb == Verb::Workflow && s.target == d.name && s.when.empty()) bad(s.line, s.id + ": runs this same workflow without a `when:`, so it never ends");
            for (const auto& m : s.models)
                if (m.find('/') == std::string::npos && !d.models.count(m) && m.find("${") == std::string::npos) {
                    Names all;
                    for (const auto& [k, _] : d.models) all.push_back(k);
                    bad(s.line, s.id + ": model `" + m + "` is neither in `models:` nor `provider/model`" + meant(m, all));
                }
            if (s.hasFallback && !s.options.empty() && !has(s.options, s.fallback) && s.fallback.find("${") == std::string::npos && !s.older)
                bad(s.line, s.id + ": default `" + s.fallback + "` is not one of its options");
            for (const auto& [name, k] : blocksOf(s)) {
                Scope sub = in;
                if (name == "catch") sub.error = true;
                block(*k, sub);
            }
        }
    }

    void all() {
        collect(d.steps, "");
        collect(d.onCatch, "");
        collect(d.onFinally, "");
        Scope sc;
        block(d.steps, sc);
        for (const auto& s : d.steps.steps) visibleNames(s, sc.names);
        Scope c = sc;
        c.error = true;
        block(d.onCatch, c);
        block(d.onFinally, sc);
        for (const auto& s : d.onCatch.steps) visibleNames(s, sc.names);
        for (const auto& s : d.onFinally.steps) visibleNames(s, sc.names);
        const auto line = [&](const std::string& name) { const auto it = d.lines.find(name); return it == d.lines.end() ? 0 : it->second; };
        for (const auto* group : {&d.output, &d.vars})
            for (const auto& [name, v] : *group)
                eachText(v, [&, &name = name](const std::string& t) {
                    for (const auto& e : Template::compile(t)->errors()) bad(line(name), name + ": " + e);
                    for (const auto& r : Template::compile(t)->refs()) path(nullptr, line(name), {t, r, Place::Output}, sc);
                });
        for (const auto& t : d.tests) {
            for (const auto& k : t.mock.isObject() ? t.mock.getMemberNames() : Names{})
                if (!steps.count(k)) bad(t.line, "tests: " + t.name + ": mocks `" + k + "`, and there is no such step" + meant(k, stepNames));
            for (const char* k : {"ran", "skipped", "undone", "failed"})
                for (const auto& n : t.expect.isObject() ? t.expect[k] : Json::Value())
                    if (!steps.count(n.asString()))
                        bad(t.line, "tests: " + t.name + ": expects `" + n.asString() + "`, and there is no such step" + meant(n.asString(), stepNames));
        }
        for (const auto& t : d.triggers) {
            if (!t.when.empty())
                if (const auto e = Expr::compile(t.when); !e->error().empty()) bad(t.line, "on: `" + t.when + "`: " + e->error());
            for (const auto& k : t.input.isObject() ? t.input.getMemberNames() : Names{})
                if (d.input.isObject() && !d.input["properties"].isMember(k)) bad(t.line, "on: the workflow has no input `" + k + "`" + meant(k, d.input["properties"].getMemberNames()));
        }
    }
};
}  // namespace

void checkWorkflow(Definition& d) {
    Checker{d, {}, {}, {}}.all();
}

// ── Library ──

Library& Library::instance() {
    static Library l;
    return l;
}

void Library::setFinder(FindWorkflow f) {
    std::lock_guard<std::mutex> g(mu_);
    finder_ = std::move(f);
}

DefinitionPtr Library::load(const std::string& given) {
    std::error_code ec;
    const std::string path = fs::weakly_canonical(given, ec).string();
    struct stat st {};
    if (ec || stat(path.c_str(), &st) != 0) return nullptr;
    const long long stamp = (long long)st.st_mtim.tv_sec * 1000000000ll + st.st_mtim.tv_nsec + st.st_size;
    FindWorkflow finder;
    {
        std::lock_guard<std::mutex> g(mu_);
        auto it = byPath_.find(path);
        if (it != byPath_.end() && it->second.stamp == stamp) return it->second.def;
        finder = finder_;
    }
    auto def = std::make_shared<Definition>(readWorkflow(slurp(path), path, finder));
    std::lock_guard<std::mutex> g(mu_);
    Entry& e = byPath_[path];
    e.def = def;
    e.stamp = stamp;
    if (def->valid()) e.good = def;
    if (!def->name.empty()) byName_[def->name] = path;
    return def;
}

DefinitionPtr Library::loaded(const std::string& name) {
    std::string path;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (auto it = byName_.find(name); it != byName_.end()) path = it->second;
    }
    const auto def = path.empty() ? nullptr : load(path);
    if (def && def->valid()) return def;
    std::lock_guard<std::mutex> g(mu_);
    const auto it = byPath_.find(path);
    return it != byPath_.end() && it->second.good ? it->second.good : def;
}

DefinitionPtr Library::find(const std::string& nameOrPath) {
    std::string path;
    FindWorkflow finder;
    {
        std::lock_guard<std::mutex> g(mu_);
        auto it = byName_.find(nameOrPath);
        if (it != byName_.end()) path = it->second;
        finder = finder_;
    }
    std::error_code ec;
    if (path.empty() && fs::is_regular_file(nameOrPath, ec)) path = nameOrPath;
    if (path.empty() && finder) path = finder(nameOrPath);
    return path.empty() ? nullptr : load(path);
}

}  // namespace leviathan::workflows
