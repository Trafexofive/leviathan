#include "writer.hpp"

#include <cctype>
#include <map>
#include <set>
#include <sstream>

#include "plan.hpp"
#include "types.hpp"
#include "value.hpp"

namespace leviathan::workflows {

namespace {

std::string pad(int n) { return std::string((size_t)n * 2, ' '); }

bool plainSafe(const std::string& s) {
    if (s.empty() || s != trimmed(s)) return false;
    if (std::string("&*!|>'\"%@`#,[]{}?-:").find(s[0]) != std::string::npos && !(s[0] == '-' && s.size() > 1 && s[1] != ' ')) return false;
    if (s.find(": ") != std::string::npos || s.find(" #") != std::string::npos || s.back() == ':') return false;
    return s.find('\n') == std::string::npos && s.find('\t') == std::string::npos;
}

std::string quoted(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else out += c;
    }
    return out + "\"";
}

// Text that would read as something else gets quotes.
std::string scalar(const Json::Value& v, bool flow = false) {
    if (v.isNull()) return "null";
    if (!v.isString()) return toJson(v);
    const std::string s = v.asString();
    double n = 0;
    const bool other = s == "true" || s == "false" || s == "null" || s == "~" || asNumber(s, n);
    if (flow && (s.find_first_of(",{}[]") != std::string::npos)) return quoted(s);
    return other || !plainSafe(s) ? quoted(s) : s;
}

bool isExec(const Step& s) { return s.older && s.verb == Verb::Tool && s.target == "exec" && s.with["command"].isString(); }

struct Out {
    std::string text;

    void line(int in, const std::string& s) { text += pad(in) + s + "\n"; }

    void string(int in, const std::string& key, const std::string& s) {
        if (s.find('\n') == std::string::npos) return line(in, key + ": " + scalar(s));
        line(in, key + ": |");
        std::istringstream ss(s);
        for (std::string l; std::getline(ss, l);) text += l.empty() ? "\n" : pad(in + 1) + l + "\n";
    }

    static std::string flow(const Json::Value& v) {
        std::string out;
        if (v.isArray()) {
            for (const auto& e : v) out += (out.empty() ? "" : ", ") + flow(e);
            return "[" + out + "]";
        }
        if (v.isObject()) {
            for (const auto& k : v.getMemberNames()) out += (out.empty() ? " " : ", ") + word(k) + ": " + flow(v[k]);
            return out.empty() ? "{}" : "{" + out + " }";
        }
        return scalar(v, true);
    }

    void value(int in, const std::string& key, const Json::Value& v) {
        if (v.isString()) return string(in, key, v.asString());
        if (!v.isObject() && !v.isArray()) return line(in, key + ": " + scalar(v));
        const std::string f = flow(v);
        bool multi = false;
        eachString(v, [&](const std::string& s) { multi = multi || s.find('\n') != std::string::npos; });
        if (!multi && f.size() + key.size() < 90) return line(in, key + ": " + f);
        line(in, key + ":");
        if (v.isObject()) {
            for (const auto& k : v.getMemberNames()) value(in + 1, word(k), v[k]);
        } else {
            for (const auto& e : v) line(in + 1, "- " + flow(e));
        }
    }

    template <typename Fn>
    static void eachString(const Json::Value& v, const Fn& fn) {
        if (v.isString()) fn(v.asString());
        else if (v.isObject() || v.isArray()) for (const auto& e : v) eachString(e, fn);
    }

    void list(int in, const std::string& key, const std::vector<std::string>& l) {
        Json::Value v(Json::arrayValue);
        for (const auto& s : l) v.append(s);
        value(in, key, v);
    }

    void contract(int in, const std::string& key, const Json::Value& s) {
        line(in, key + ":");
        for (const auto& n : propertyOrder(s)) field(in + 1, n, s["properties"][n], isRequired(s, n));
    }

    void field(int in, const std::string& name, const Json::Value& p, bool required) {
        const std::string about = p["description"].asString();
        const bool more = !about.empty() || p.isMember("minimum") || p.isMember("maximum") || p.isMember("pattern") || p.isMember("secret");
        if (p["type"] == "object" && p["properties"].isObject()) return contract(in, name, p);
        if (p["type"] == "array" && p["items"]["properties"].isObject()) {
            line(in, name + ":");
            bool first = true;
            for (const auto& n : propertyOrder(p["items"])) {
                Out one;
                one.field(0, n, p["items"]["properties"][n], isRequired(p["items"], n));
                line(in + 1, (first ? "- " : "  ") + trimmed(one.text));
                first = false;
            }
            return;
        }
        std::string type = typeText(p);
        if (!required && !p.isMember("default") && (type.empty() || type.back() != '?')) type += "?";
        if (!more) return line(in, name + ": " + scalar(type));
        Json::Value v;
        v["type"] = type;
        std::string t = "{ type: " + scalar(type, true);
        for (const auto& [k, as] : {std::pair<const char*, const char*>{"minimum", "min"}, {"maximum", "max"}, {"pattern", "pattern"}, {"secret", "secret"}})
            if (p.isMember(k)) t += std::string(", ") + as + ": " + flow(p[k]);
        if (!about.empty()) t += ", description: " + quoted(about);
        line(in, name + ": " + t + " }");
    }

    void limits(int in, const Limits& l) {
        Json::Value v(Json::objectValue);
        if (l.timeMs) v["time"] = exactDuration(l.timeMs);
        if (l.tokens) v["tokens"] = (Json::Int64)l.tokens;
        if (l.cost > 0) v["cost"] = l.cost;
        if (l.turns) v["turns"] = l.turns;
        if (l.atOnce) v["at_once"] = l.atOnce;
        if (!v.empty()) value(in, "limits", v);
    }

    void block(int in, const std::string& key, const Block& b) {
        if (b.empty()) return;
        line(in, key + ":");
        for (const auto& s : b.steps) step(in + 1, s);
    }

    static std::string word(const std::string& s) { return plainSafe(s) ? s : quoted(s); }

    void step(int in, const Step& s) {
        line(in, s.id + ":");
        ++in;
        const bool exec = isExec(s);
        if (!s.title.empty()) string(in, "title", s.title);
        if (s.needs) list(in, "needs", *s.needs);
        if (!s.when.empty()) string(in, "when", s.when);
        if (!s.each.isNull()) {
            value(in, "each", s.each);
            if (s.as != "item") line(in, "as: " + s.as);
        }
        if (!s.matrix.isNull()) value(in, "matrix", s.matrix);
        if (!s.except.isNull()) value(in, "except", s.except);
        if (!s.atOnce.isNull()) value(in, "at_once", s.atOnce);
        if (s.repeat.on) {
            Json::Value r(Json::objectValue);
            if (!s.repeat.until.empty()) r["until"] = s.repeat.until;
            r["max"] = s.repeat.max;
            if (s.repeat.everyMs) r["every"] = exactDuration(s.repeat.everyMs);
            if (s.repeat.until.empty() && !s.repeat.everyMs) value(in, "repeat", s.repeat.max);
            else value(in, "repeat", r);
        }
        switch (s.verb) {
            case Verb::Run: string(in, "run", s.text); break;
            case Verb::Tool:
                if (exec) string(in, "run", s.with["command"].asString());
                else line(in, "tool: " + word(s.target));
                break;
            case Verb::Agent: line(in, "agent: " + word(s.target)); string(in, "prompt", s.text); break;
            case Verb::Llm: string(in, "llm", s.text); break;
            case Verb::Ask: string(in, "ask", s.text); break;
            case Verb::Workflow: line(in, "workflow: " + word(s.target)); break;
            case Verb::Relic: line(in, "relic: " + word(s.target)); break;
            case Verb::Feed: line(in, "feed: " + word(s.target)); break;
            case Verb::Emit: line(in, "emit: " + word(s.target)); break;
            case Verb::Wait: {
                if (s.target.empty()) { string(in, "wait", s.text); break; }
                Json::Value w;
                w["event"] = s.target;
                if (!s.show.empty()) w["when"] = s.show;
                value(in, "wait", w);
                break;
            }
            case Verb::Set: value(in, "set", s.with); break;
            case Verb::Return: value(in, "return", s.with); break;
            case Verb::Fail: string(in, "fail", s.text); break;
            case Verb::If: string(in, "if", s.text); break;
            case Verb::Switch: string(in, "switch", s.text); break;
            case Verb::Group: break;
        }
        if (s.verb != Verb::Set && s.verb != Verb::Return && !s.with.isNull() && !s.with.empty() && !exec && s.verb != Verb::Agent)
            value(in, "with", s.with);
        if (exec) {
            if (s.with.isMember("cwd")) value(in, "cwd", s.with["cwd"]);
            if (s.with.isMember("timeout") && !s.timeoutMs) string(in, "timeout", toText(s.with["timeout"]) + "s");
        }
        if (!s.shell.empty()) string(in, "shell", s.shell);
        if (!s.cwd.empty()) string(in, "cwd", s.cwd);
        if (!s.stdinText.empty()) string(in, "stdin", s.stdinText);
        if (!s.env.isNull()) value(in, "env", s.env);
        if (!s.system.empty()) string(in, "system", s.system);
        if (s.models.size() == 1) string(in, "model", s.models[0]);
        else if (!s.models.empty()) list(in, "model", s.models);
        if (!s.session.empty()) string(in, "session", s.session);
        if (!s.files.empty()) list(in, "files", s.files);
        if (s.toolsGiven) list(in, "tools", s.tools);
        if (!s.show.empty() && s.verb == Verb::Ask) string(in, "show", s.show);
        if (!s.options.empty()) list(in, "options", s.options);
        if (s.returns.isObject()) contract(in, "returns", s.returns);
        if (s.repair != 2) line(in, "repair: " + std::to_string(s.repair));
        limits(in, s.limits);
        if (!s.sandbox.isNull()) value(in, "sandbox", s.sandbox);
        if (s.timeoutMs) line(in, "timeout: " + exactDuration(s.timeoutMs));
        if (s.hasFallback) string(in, "default", s.fallback);
        if (s.retry.times) {
            if (!s.retry.waitMs && s.retry.when.empty()) line(in, "retry: " + std::to_string(s.retry.times));
            else {
                Json::Value r;
                r["max"] = s.retry.times;
                if (s.retry.waitMs) r["wait"] = exactDuration(s.retry.waitMs);
                if (s.retry.backoff != 1) r["backoff"] = s.retry.backoff;
                if (!s.retry.when.empty()) r["when"] = s.retry.when;
                value(in, "retry", r);
            }
        }
        if (s.goOn) line(in, "on_fail: continue");
        if (s.cache.on) {
            if (s.cache.files.empty() && !s.cache.forMs) line(in, "cache: true");
            else {
                Json::Value c;
                for (const auto& f : s.cache.files) c["files"].append(f);
                if (s.cache.forMs) c["for"] = exactDuration(s.cache.forMs);
                value(in, "cache", c);
            }
        }
        if (!s.lock.empty()) {
            if (!s.lockWaitMs) string(in, "lock", s.lock);
            else {
                Json::Value l;
                l["name"] = s.lock;
                l["wait"] = exactDuration(s.lockWaitMs);
                value(in, "lock", l);
            }
        }
        if (!s.artifacts.empty()) list(in, "artifacts", s.artifacts);
        if (!s.write.empty()) string(in, "write", s.write);
        if (!s.remember.isNull()) value(in, "remember", s.remember);

        if (s.verb == Verb::Group)
            block(in, s.body.mode == Block::Mode::Serial ? "steps" : s.body.mode == Block::Mode::Race ? "race" : "parallel", s.body);
        if (s.verb == Verb::If) block(in, "then", s.body);
        if (!s.cases.empty()) {
            line(in, "cases:");
            std::set<std::string> seen;  // the first of two cases is the one that ran
            for (const auto& [v, b] : s.cases) {
                if (!seen.insert(v).second) continue;
                if (b.empty()) line(in + 1, quoted(v) + ": {}");
                block(in + 1, quoted(v), b);
            }
        }
        block(in, "else", s.otherwise);
        if (!s.escalate.empty()) {
            line(in, "escalate:");
            line(in + 1, "after: " + exactDuration(s.escalateMs));
            block(in + 1, "steps", s.escalate);
        }
        block(in, "catch", s.onCatch);
        block(in, "finally", s.onFinally);
        block(in, "undo", s.undo);
    }
};

}  // namespace

std::string writeStep(const Step& s) {
    Out o;
    o.step(0, s);
    return o.text;
}

std::string writeYaml(const std::string& key, const Json::Value& v) {
    Out o;
    o.value(0, key, v);
    return o.text;
}

std::string writeWorkflow(const Definition& given) {
    // An older file could read inputs it never declared, and name an answer twice.
    Definition d = given;
    std::map<std::string, std::string> aliases;  // "${was" -> what it is called now
    visitSteps(given, [&](const Step& s, const std::string&, int) {
        if (!s.alias.empty() && s.alias != s.id) aliases[s.alias] = s.id;
        if (isExec(s))  // the exec tool's fields, as a `run:` step has them
            for (const auto& [was, is] : {std::pair<const char*, const char*>{".stdout", ""}, {".result", ".output"}, {".exit_code", ".code"}, {".success", ".ok"}, {".elapsed_ms", ".ms"}})
                aliases[s.id + was] = s.id + is;
        readingsOf(s, [&](const Reading& r) {
            if (!given.older || r.ref.name != "input" || r.ref.path.empty()) return;
            const std::string k = r.ref.path.substr(0, r.ref.path.find('.'));
            if (d.input["properties"].isMember(k)) return;
            d.input["type"] = "object";
            d.input["properties"][k]["type"] = "string";
            d.input["required"].append(k);
            if (d.input.isMember("order")) d.input["order"].append(k);
        });
    });
    Out o;
    o.line(0, "kind: Workflow");
    o.string(0, "name", d.name);
    if (!d.version.empty()) o.string(0, "version", d.version);
    if (!d.summary.empty()) o.string(0, "summary", d.summary);
    if (!d.description.empty()) o.string(0, "description", d.description);
    if (!d.tags.empty()) o.list(0, "tags", d.tags);
    auto gap = [&] { o.text += "\n"; };
    if (!d.triggers.empty()) {
        gap();
        o.line(0, "on:");
        for (const auto& t : d.triggers) {
            static const char* kinds[] = {"every", "cron", "feed", "event", "workflow", "files"};
            Json::Value first = t.what;
            if (t.kind == Trigger::Kind::Files) { first = Json::Value(Json::arrayValue); for (const auto& f : t.files) first.append(f); }
            o.line(1, std::string("- ") + kinds[(int)t.kind] + ": " + Out::flow(first));
            if (!t.changes.empty()) o.string(2, "changes", t.changes);
            if (!t.when.empty()) o.string(2, "when", t.when);
            if (!t.input.isNull()) o.value(2, "input", t.input);
        }
    }
    if (d.input.isObject() && !d.input["properties"].empty()) { gap(); o.contract(0, "input", d.input); }
    if (!d.models.empty()) {
        gap();
        o.line(0, "models:");
        for (const auto& [k, l] : d.models) {
            if (d.modelDetails.count(k)) o.value(1, k, d.modelDetails.at(k));
            else if (l.size() == 1) o.string(1, k, l[0]);
            else o.list(1, k, l);
        }
    }
    if (!d.imports.empty()) {
        gap();
        o.line(0, "import:");
        for (const auto& [k, l] : d.imports) o.list(1, k, l);
    }
    if (d.limits.timeMs || d.limits.tokens || d.limits.cost > 0 || d.limits.atOnce) { gap(); o.limits(0, d.limits); }
    gap();
    o.line(0, "steps:");
    for (size_t i = 0; i < d.steps.steps.size(); ++i) {
        if (i) gap();
        o.step(1, d.steps.steps[i]);
    }
    if (!d.onCatch.empty()) { gap(); o.block(0, "catch", d.onCatch); }
    if (!d.onFinally.empty()) { gap(); o.block(0, "finally", d.onFinally); }
    if (!d.output.empty()) {
        gap();
        o.line(0, "output:");
        for (const auto& [k, v] : d.output) o.value(1, k, v);
    }
    for (const auto& [from, to] : aliases)
        for (size_t at = 0; (at = o.text.find("${" + from, at)) != std::string::npos; at += 2)
            if (const char next = o.text[at + 2 + from.size()]; !std::isalnum((unsigned char)next) && next != '_') o.text.replace(at + 2, from.size(), to);
    return o.text;
}

}  // namespace leviathan::workflows
