// The workflow language, its checker and its runner. Steps that reach outside
// go through a host here: `run` is a real bash, everything else answers from a
// table. What tools, agents and models do behind it is the host's own test.
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>

#include "src/workflows/expr.hpp"
#include "src/workflows/library.hpp"
#include "src/workflows/runner.hpp"
#include "src/workflows/text.hpp"
#include "src/workflows/types.hpp"
#include "src/workflows/value.hpp"
#include "src/workflows/writer.hpp"

using namespace leviathan::workflows;
namespace fs = std::filesystem;

static int passed = 0, failed = 0;
static void check(bool ok, const std::string& what, const std::string& got = "") {
    ok ? ++passed : ++failed;
    if (!ok) std::cout << "  FAIL " << what << (got.empty() ? "" : "\n       got: " + got) << "\n";
}
static void same(const std::string& got, const std::string& want, const std::string& what) { check(got == want, what + "\n      want: " + want, got); }

static Json::Value js(const std::string& s) {
    Json::Value v;
    readJson(s, v);
    return v;
}

// ── A host for the tests ──

struct TestHost : Host {
    std::mutex mu;
    std::map<std::string, std::function<Answer(const Call&)>> on;  // by target or step
    std::vector<std::string> calls, forgot;
    std::atomic<int> now{0}, most{0};

    Answer perform(const Call& c) override {
        {
            std::lock_guard<std::mutex> g(mu);
            calls.push_back(c.key);
        }
        for (const auto& k : {c.step->id, c.target})
            if (auto it = on.find(k); it != on.end()) return it->second(c);
        if (c.step->verb == Verb::Ask) { Answer a; a.nobody = true; return a; }
        if (c.step->verb != Verb::Run) return Answer::good(c.with.isNull() ? Json::Value(c.text) : c.with);
        const int n = ++now;
        for (int m = most; n > m && !most.compare_exchange_weak(m, n);) {}
        const std::string dir = fs::temp_directory_path() / ("wfrun-" + std::to_string(::getpid()) + "-" + std::to_string(calls.size()) + c.step->id);
        std::ofstream(dir) << c.text;
        std::string env;
        for (const auto& k : c.env.isObject() ? c.env.getMemberNames() : std::vector<std::string>{}) env += k + "=" + shellQuoteText(toText(c.env[k])) + " ";
        FILE* p = ::popen((env + "timeout 5 bash -e -o pipefail " + dir + " 2>/dev/null").c_str(), "r");
        std::string out;
        char buf[4096];
        while (size_t got = std::fread(buf, 1, sizeof buf, p)) out.append(buf, got);
        const int code = WEXITSTATUS(::pclose(p));
        fs::remove(dir);
        --now;
        while (!out.empty() && out.back() == '\n') out.pop_back();
        Answer a;
        a.ok = code == 0;
        a.value = a.fields["output"] = out;
        a.fields["code"] = code;
        if (!a.ok) a.error = "exit code " + std::to_string(code);
        return a;
    }
    void forget(const std::string& s) override { forgot.push_back(s); }
};

static DefinitionPtr read(const std::string& yaml) {
    return std::make_shared<Definition>(readWorkflow(yaml, "/tmp/test.yml"));
}
static RunResult run(const std::string& steps, TestHost& h, RunOptions o = {}) {
    const auto d = read("name: t\n" + steps);
    if (!d->valid()) std::cout << "  (does not load)\n" << d->problemText() << "\n";
    return runWorkflow(d, h, o);
}
static RunResult run(const std::string& steps) { TestHost h; return run(steps, h); }
static std::string value(const RunResult& r, const std::string& step) { return toText(plain(r.steps[step])); }

// ── Expressions ──

static void expressions() {
    const Json::Value names = js(R"({"a":{"b":[{"n":1,"k":"x"},{"n":3,"k":"y"}]},"s":"hello world","n":4,"no":false,"empty":"","env":"staging","list":["b","a","b"],"zero":0,"word":"no"})");
    const Lookup look = [&](const std::string& n, Json::Value& v) { if (!names.isMember(n)) return false; v = names[n]; return true; };
    struct Case { const char *in, *want; };
    for (const Case& c : std::initializer_list<Case>{
             {"n + 1 * 2", "6"}, {"(n + 1) * 2", "10"}, {"n / 8", "0.5"}, {"n % 3", "1"}, {"-n", "-4"},
             {"a.b.0.n", "1"}, {"a.b.*.n|sum", "4"}, {"a.b|pluck:k|join:'-'", "x-y"}, {"a.b|where:k,y|len", "1"}, {"a.b|without:k,y|len", "1"},
             {"a.b|sort:n|reverse|first", R"({"k":"y","n":3})"}, {"list|uniq|len", "2"}, {"list|sort|join:','", "a,b,b"}, {"list|majority", "b"},
             {"list|group:x ?? 'none'", R"({"":["b","a","b"]})"},
             {"env == staging", "true"}, {"env == production", "false"}, {"env != production and n > 3", "true"}, {"not no", "true"}, {"word == no", "true"},
             {"missing", ""}, {"missing ?? 'd'", "d"}, {"empty ?? 'd'", ""}, {"missing.x.y ?? s", "hello world"},
             {"n > 3 ? 'big' : 'small'", "big"}, {"s in list", "false"}, {"'a' in list", "true"}, {"s|upper|cut:5", "HELLO\n[6 more bytes]"}, {"s|replace:'world','you'", "hello you"},
             {"list|where:x,${s}|len", "0"}, {"s|split:' '|last", "world"}, {"s|match:'^hel'", "true"}, {"s|find:'w(or)'", "or"}, {"n == '4'", "true"}, {"zero or no", "false"},
             {"${n} + 1", "5"}, {"${env} == staging && ${n} >= 4", "true"}, {"!no", "true"}, {"'it is ${n}'", "it is 4"},
         }) {
        const auto e = Expr::compile(c.in);
        check(e->error().empty(), std::string(c.in) + " parses", e->error());
        same(toText(plain(e->eval(look))), c.want, c.in);
    }
    for (const char* bad : {"a ==", "a b", "(a", "a | nofilter", "a..b", "1 +"}) check(!Expr::compile(bad)->error().empty(), std::string(bad) + " is refused");
}

// What bash makes of a value, wherever the reference stands.
static void quoting() {
    const std::string nasty = "a'b\"c $(touch /tmp/pwned) `id` \\ $HOME\n*;&|";
    Json::Value names;
    names["v"] = nasty;
    names["l"].append("one two");
    names["l"].append("it's");
    names["n"] = 3;
    const Lookup look = [&](const std::string& n, Json::Value& v) { if (!names.isMember(n)) return false; v = names[n]; return true; };
    auto bash = [&](const std::string& script) {
        std::string error;
        const std::string code = Template::compile(script)->code(Lang::Shell, look, error);
        if (!error.empty()) return "refused";
        std::ofstream("/tmp/wfq.sh") << code;
        FILE* p = ::popen("bash /tmp/wfq.sh 2>&1", "r");
        static std::string out;
        out.clear();
        char buf[4096];
        while (size_t got = std::fread(buf, 1, sizeof buf, p)) out.append(buf, got);
        ::pclose(p);
        return out.c_str();
    };
    fs::remove("/tmp/pwned");
    for (const char* s : {"printf %s ${v}", "printf %s \"${v}\"", "printf %s '${v}'", "printf %s \"$(printf %s ${v})\"", "printf %s \"$(printf %s \"${v}\")\"",
                          "x=${v}; printf %s \"$x\"", "printf %s $'${v}'", "cat <<EOF | head -c -1\n${v}\nEOF", "cat <<'EOF' | head -c -1\n${v}\nEOF",
                          "# ${v}\nprintf %s ${v}", "printf %s \"`printf %s ${v}`\""})
        same(bash(s), nasty, s);
    same(bash("printf '[%s]' ${l}"), "[one two][it's]", "a list is one word per item");
    same(bash("echo $(( ${n} + 1 ))"), "4\n", "a number in arithmetic");
    same(bash("echo $(( ${v} + 1 ))"), "refused", "text in arithmetic");
    same(bash("x=1; echo ${x} ${x:-2} $x"), "1 1 1\n", "the shell's own variables");
    same(bash("echo $${n}"), "\n", "$${ is a plain ${");
    check(!fs::exists("/tmp/pwned"), "nothing in a value ran");
    std::string e;
    same(Template::compile("x = ${v}; y = '${n}'; z = ${l}")->code(Lang::Python, look, e),
         "x = " + toJson(Json::Value(nasty)) + "; y = '3'; z = [\"one two\", \"it's\"]", "python literals");
}

// ── Contracts ──

static void contracts() {
    const auto d = read("name: t\ninput:\n  env: staging | production = staging\n  runs: integer = 10\n  tag: string?\n  tags: string[]\n  who: { name: string, loud: boolean = false }\nsteps: { a: { run: x } }");
    check(d->valid(), "the notation reads", d->problemText());
    const Json::Value got = fit(js(R"({"runs":"5","tags":"x","who":{"name":"m"}})"), d->input);
    same(toJson(got), R"({"env":"staging","runs":5,"tags":["x"],"who":{"loud":false,"name":"m"}})", "defaults and types");
    check(leviathan::workflows::check(got, d->input).empty(), "fits");
    same(describe(leviathan::workflows::check(fit(js(R"({"env":"prod","tags":[],"who":{"name":"m"}})"), d->input), d->input, "input")).substr(0, 9), "input.env", "says which");
    Json::Value out;
    std::string why;
    const Json::Value s = d->steps.steps[0].returns;
    const auto r = read("name: t\nsteps: { a: { llm: x, returns: { verdict: ship | hold, why: string? } } }")->steps.steps[0].returns;
    for (const char* text : {R"({"verdict":"ship"})", "Sure!\n```json\n{\"verdict\": \"ship\",}\n```\n", "<think>{\"verdict\":\"hold\"}</think> {\"verdict\":\"SHIP\"}", "It is fine. {'verdict': 'ship'}", "ship"}) {
        check(readAnswer(text, r, out, why), std::string("reads ") + text, why);
        same(toText(out["verdict"]), "ship", text);
    }
    check(!readAnswer(R"({"verdict":"maybe"})", r, out, why) && why.find("ship") != std::string::npos, "a wrong choice names the right ones", why);
}

// ── What the checker says ──

static void checker() {
    struct Case { const char *yaml, *says; };
    for (const Case& c : std::initializer_list<Case>{
             {"steps: { a: { rum: x } }", "`rum` meant to be `run`"},
             {"steps: { a: { run: x, tool: y } }", "does two things"},
             {"steps: { a: { run: x, prompt: y } }", "goes with `agent`"},
             {"steps: { a: { run: x, retryy: 2 } }", "did you mean `retry`"},
             {"steps: { a: { run: 'echo ${b.x}' }, b: { run: x } }", "runs after this step"},
             {"steps: { a: { run: 'echo ${aa.ok}' }, ab: { run: x } }", "there is no `aa`"},
             {"input: { commit: string }\nsteps: { a: { run: 'echo ${input.comit}' } }", "did you mean `commit`"},
             {"steps: { a: { run: x, needs: [c] }, b: { run: x } }", "no such step"},
             {"steps: { p: { parallel: { a: { run: x, needs: [b] }, b: { run: x, needs: [a] } } } }", "waits for itself"},
             {"steps: { a: { run: x }, g: { steps: { a: { run: y } } } }", "two steps are called `a`"},
             {"steps: { input: { run: x } }", "is taken"},
             {"steps: { l: { each: 3, steps: { x: { run: y } } }, z: { run: 'echo ${x}' } }", "`l.*.x`"},
             {"steps: { a: { llm: x, model: smol } }", "neither in `models:`"},
             {"secrets: [TOK]\nsteps: { a: { run: 'curl ${secrets.TOK}' } }", "goes into `env:`"},
             {"steps: { a: { llm: x, returns: { ok2: bolean } } }", "did you mean `boolean`"},
             {"steps: { a: { llm: x, returns: { n: integer } }, b: { run: 'echo ${a.m}' } }", "has no `m`"},
             {"steps: { a: { run: x, timeout: soon } }", "no duration"},
             {"steps: { a: { ask: x, options: [a, b], default: c } }", "not one of its options"},
             {"steps: { a: { run: x, when: 'b ==' } }", "b =="},
             {"steps: { a: { relic: ntfy } }", "names the endpoint"},
             {"step: { a: { run: x } }", "did you mean `steps`"},
             {"on: [{ cron: '* *' }]\nsteps: { a: { run: x } }", "five fields"},
             {"steps: { a: { run: x } }\ntests: { t: { mock: { b: ok } } }", "no such step"},
             {"steps: { a: { then: { run: x }, if: y } }", "needs a step name"},
             {"input: { who: string }\nsteps: { a: { run: 'echo ${who}' } }", "did you mean `${input.who}`"},
             {"input: { who: string }\nsteps: { a: { llm: 'hi ${who}' } }", "did you mean `${input.who}`"},
             {"steps: { a: { llm: 'in ${HOME}' } }", "`${env.HOME}`"},
             {"steps: { a: { llm: x, returns: { verdict: string } }, b: { run: 'echo ${verdict}' } }", "did you mean `${a.verdict}`"},
             {"steps: { a: { ask: x }, b: { run: 'echo ${a.output}' } }", "has no `output`. It has `by`"},
             {"steps: { a: { run: x }, b: { when: a.stdout == y, run: x } }", "has no `stdout`"},
             {"steps: { a: { set: { n: 1 } }, b: { run: 'echo ${a.m}' } }", "It has `n`"},
             {"steps: { a: { run: x }, b: { when: len(a) > 1, run: x } }", "as in `x|len`"},
             {"steps: { a: [x }", "closes something else"},
             {"steps: { a: [x", "never closes"},
             {"steps:\n  a:\n    run: x\n   b: 1", "lines up with nothing"},
             {"steps: { a: { run: x } }\nsteps: { b: { run: y } }", "here twice, first on line 2"},
             {"steps: { a: { run: 'echo ${error.message}' } }", "only there inside `catch:`"},
         }) {
        const auto d = read(std::string("name: t\n") + c.yaml);
        check(!d->valid() && d->problemText().find(c.says) != std::string::npos, std::string(c.yaml) + "\n      should say: " + c.says, d->problemText());
    }
    for (const char* fine : {"input: { who: string }\nsteps: { a: { run: 'who=me; echo ${who}' } }", "input: { f: string }\nsteps: { a: { run: 'for f in *; do echo ${f}; done' } }",
                             "input: { who: string }\nsteps: { a: { run: 'echo ${who}', env: { who: '${input.who}' } } }", "steps: { a: { run: 'echo ${HOME}' } }"}) {
        const auto d = read(std::string("name: t\n") + fine);
        check(d->valid(), std::string(fine) + " is fine", d->problemText());
    }
    const auto line = read("name: t\nsteps:\n  a:\n    run: x\n  b:\n    rum: y\n");
    check(!line->problems.empty() && line->problems[0].line == 5, "names the line", std::to_string(line->problems.empty() ? 0 : line->problems[0].line));
}

// ── Running ──

static void order() {
    {
        TestHost h;
        const auto r = run("steps:\n  a: { run: echo 1 }\n  b: { run: 'echo $(( ${a} + 1 ))' }\n  c: { needs: [], run: echo free }\noutput: { b: '${b}', c: '${c}' }", h);
        same(toJson(r.output), R"({"b":"2","c":"free"})", "values flow");
    }
    {
        TestHost h;
        const auto r = run("steps:\n  p: { parallel: { a: { run: 'sleep 0.2; echo a' }, b: { run: 'sleep 0.2; echo b' }, c: { run: 'echo ${a}${b}' } } }", h);
        check(h.most == 2, "two at once", std::to_string(h.most));
        same(value(r, "c"), "ab", "a reference waits");
        same(value(r, "p"), R"({"a":"a","b":"b","c":"ab"})", "a parallel answers with all");
    }
    {
        const auto r = run("steps:\n  r: { race: { slow: { run: 'sleep 3; echo slow' }, bad: { run: exit 1 }, quick: { run: 'sleep 0.1; echo quick' } } }");
        same(value(r, "r") + " " + toText(r.steps["r"]["winner"]), "quick quick", "the first that succeeds");
    }
    {
        const auto r = run("steps:\n  a: { when: 1 == 2, run: echo a }\n  b: { needs: [a], run: echo b }\n  c: { needs: [b], when: not b, run: echo c }\n  d: { run: 'echo [${a}]' }");
        check(r.ok() && value(r, "b").empty() && value(r, "c") == "c", "a skipped need skips, unless there is a when");
        same(value(r, "d"), "[]", "a skipped step is nothing");
    }
    {
        const auto r = run("steps:\n  i: { if: 2 > 1, then: { x: { run: echo yes } }, else: { y: { run: echo no } } }\n  s: { switch: 'x', cases: { 'a | yes': { z: { run: echo hit } } }, else: { w: { run: echo miss } } }");
        same(value(r, "i") + value(r, "s"), "yeshit", "branches");
    }
    {
        const auto r = run("steps:\n  g: { steps: { a: { return: { done: true } } } }\n  b: { run: exit 1 }");
        check(r.ok(), "return ends the run from inside", r.error);
        same(toJson(r.output), R"({"done":true})", "with its value");
    }
}

static void loops() {
    {
        const auto r = run("steps:\n  e: { each: [3, 1, 2], as: n, at_once: 3, run: 'sleep 0.0${n}; echo ${n}${n_index}' }\noutput: { all: '${e}', second: '${e.1}' }");
        same(toJson(r.output), R"({"all":["30","11","22"],"second":"11"})", "each keeps its order");
    }
    {
        const auto r = run("steps:\n  e: { each: 3, on_fail: continue, run: 'test ${item} != 2 && echo ${item}' }\noutput: { bad: '${e.failed|len}', ok: '${e|where:ok ?? e}', n: '${e|len}' }");
        check(r.ok() && r.output["bad"].asInt() == 1 && r.output["n"].asInt() == 3, "on_fail is per item", toJson(r.output));
    }
    {
        const auto r = run("steps:\n  m: { matrix: { cc: [gcc, clang], o: [0, 2] }, except: [{ cc: clang, o: 0 }], run: 'echo ${matrix.cc}${matrix.o}' }\noutput: { l: \"${m|join:','}\" }");
        same(toText(r.output["l"]), "gcc0,gcc2,clang2", "matrix");
    }
    {
        TestHost h;
        int n = 0;
        h.on["probe"] = [&](const Call&) { return ++n < 3 ? Answer::fail("not yet") : Answer::good("up"); };
        const auto r = run("steps:\n  probe: { tool: x, repeat: { until: probe.ok, max: 5 } }\n  say: { run: 'echo ${probe.rounds} ${probe}' }", h);
        same(value(r, "say"), "3 up", "until it holds");
    }
    {
        const auto r = run("steps:\n  l: { repeat: { until: 1 == 2, max: 3 }, steps: { a: { run: 'echo ${round}' } } }");
        check(!r.ok() && r.error.find("3 rounds") != std::string::npos, "never holding is a failure", r.error);
    }
    {
        const auto r = run("steps:\n  l: { repeat: 3, steps: { a: { run: 'echo ${round}' } } }\noutput: { h: \"${l.history|pluck:a|join:'+'}\" }");
        same(toText(r.output["h"]), "1+2+3", "history");
    }
}

static void failing() {
    {
        TestHost h;
        int n = 0;
        h.on["t"] = [&](const Call&) { return ++n < 3 ? Answer::fail("busy") : Answer::good("ok"); };
        const auto r = run("steps: { t: { tool: x, retry: { max: 3, wait: 10ms, backoff: 2 } } }", h);
        check(r.ok() && r.steps["t"]["attempts"].asInt() == 3, "retry", r.error);
    }
    {
        TestHost h;
        h.on["t"] = [&](const Call&) { return Answer::fail("404"); };
        run("steps: { t: { tool: x, retry: { max: 3, when: 'not (t.error|match:404)' } } }", h);
        check(h.calls.size() == 1, "retry.when says no", std::to_string(h.calls.size()));
    }
    {
        TestHost h;
        h.on["t"] = [&](const Call& c) { c.stop->sleep(3000); return Answer::fail("late"); };
        const auto t0 = std::chrono::steady_clock::now();
        const auto r = run("steps: { t: { tool: x, timeout: 100ms } }", h);
        check(r.error.find("timed out") != std::string::npos && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(1), "timeout stops the work", r.error);
    }
    {
        const auto r = run("steps:\n  g: { steps: { a: { run: exit 4 } }, catch: { c: { run: 'echo ${error.step}: ${error.message}' } }, finally: { f: { run: echo f } } }\n  b: { run: 'echo ${g}/${g.ok}' }");
        same(value(r, "b"), "a: exit code 4/false", "catch sees what failed, and the run goes on");
        check(value(r, "f") == "f", "finally ran");
    }
    {
        const auto r = run("steps:\n  a: { run: echo a, undo: { ua: { run: 'echo un${a}' } } }\n  b: { run: echo b, undo: { ub: { run: x } } }\n  g: { steps: { c: { run: echo c, undo: { uc: { run: echo } } } } }\n  d: { run: exit 1 }\nfinally: { z: { run: echo z } }");
        std::string order;
        for (const auto& u : r.undone) order += u;
        same(order, "ca", "undo runs newest first, and goes on past one that fails");
        check(!r.notes.empty() && r.notes[0].find("could not undo `b`") != std::string::npos, "and says which");
        check(value(r, "z") == "z", "a top-level finally runs");
    }
    {
        TestHost h;
        h.on["slow"] = [&](const Call& c) { c.stop->sleep(3000); return Answer::fail("x"); };
        const auto r = run("steps: { p: { parallel: { slow: { tool: x }, bad: { run: 'sleep 0.1; exit 2' } } } }", h);
        check(!r.ok() && r.errorStep == "bad" && r.ms < 1500, "a failure stops its siblings", r.errorStep + " " + std::to_string(r.ms));
    }
    {
        TestHost h;
        std::atomic<bool> stop{false};
        h.on["slow"] = [&](const Call& c) { stop = true; c.stop->sleep(3000); return Answer::fail("x"); };
        RunOptions o;
        o.cancelled = [&] { return stop.load(); };
        const auto r = run("steps:\n  slow: { tool: x, catch: { c: { run: echo c } }, finally: { f: { run: echo f } } }\n  b: { run: echo b }", h, o);
        check(r.status == "cancelled" && value(r, "f") == "f" && value(r, "c").empty() && value(r, "b").empty(), "a stop cleans up and catches nothing", r.status);
    }
    {
        TestHost h;
        h.on["a"] = [](const Call&) { Answer a = Answer::good("x"); a.tokensIn = 600; return a; };
        const auto r = run("limits: { tokens: 1000 }\nsteps: { a: { each: 5, llm: x }, b: { run: echo b } }", h);
        check(!r.ok() && h.calls.size() == 2 && r.error.find("tokens") != std::string::npos, "the run ends when its tokens do", r.error + " after " + std::to_string(h.calls.size()));
    }
}

static void models() {
    TestHost h;
    std::vector<std::string> seen;
    h.on["j"] = [&](const Call& c) {
        seen.push_back(c.model + (c.again.empty() ? "" : "!"));
        return Answer::good(c.model == "p/big" ? R"({"v":"yes"})" : "dunno, really");
    };
    const auto r = run("models: { s: p/small, b: p/big }\nsteps: { j: { llm: x, model: [s, b], repair: 1, returns: { v: yes | no, w: string? } } }\noutput: { v: '${j.v}', m: '${j.model}' }", h);
    std::string all;
    for (const auto& s : seen) all += s + " ";
    same(all, "p/small p/small! p/big ", "asked again, then the next model");
    check(r.ok() && r.output["v"] == "yes" && h.forgot.size() == 2, "the answer is read", toJson(r.output));
    RunOptions o;
    o.models["s"] = "q/other";
    seen.clear();
    run("models: { s: p/small }\nsteps: { j: { llm: x, model: s } }", h, o);
    same(seen[0], "q/other", "--model swaps one");
}

// Killed in the middle of a step, and its parent never asked what became of it.
static void killed() {
    const auto d = read("name: killed\nsteps:\n  a: { run: 'echo a' }\n  b: { run: 'test -e ${input.flag} || sleep 30' }\ninput: { flag: string }");
    const std::string flag = fs::temp_directory_path() / ("wf-killed." + std::to_string(::getpid()));
    TestHost host;
    RunOptions o;
    o.input["flag"] = flag;
    const pid_t child = ::fork();
    if (child == 0) {
        runWorkflow(d, host, o);
        ::_exit(0);
    }
    RunInfo run;
    auto find = [&](const std::string& status) {
        for (const auto& r : listRuns("killed", 1)) if (r.status == status) run = r;
        return run.status == status;
    };
    for (int i = 0; i < 200 && !(find("running") && readLines(run.id).size() > 2); ++i) ::usleep(20000);
    check(run.status == "running", "a run in another process is running", run.status);
    ::kill(child, SIGKILL);
    for (int i = 0; i < 200 && processBirth(child); ++i) ::usleep(10000);
    check(::kill(child, 0) == 0, "the dead process is still there as a zombie");
    check(find("cut off"), "a zombie is not running", run.status);
    std::ofstream(flag) << "now";
    o.resume = run.id;
    const auto r = runWorkflow(d, host, o);
    check(r.ok(), "and can be taken on at once", r.error);
    ::waitpid(child, nullptr, 0);
    fs::remove(flag);

    auto log = RunLog::create("reused");
    Json::Value m;
    m["id"] = log->id();
    m["workflow"] = "reused";
    m["status"] = "running";
    m["pid"] = (int)::getpid();
    m["pid_birth"] = (Json::Int64)processBirth(::getpid());
    log->meta(m);
    check(readRun(log->id(), run) && run.status == "running", "its own process is alive", run.status);
    m["pid_birth"] = (Json::Int64)processBirth(::getpid()) - 1;
    log->meta(m);
    check(readRun(log->id(), run) && run.status == "cut off", "another process with that number is not it", run.status);
}

static void kept() {
    const auto d = read("name: resume\nsteps:\n  a: { run: 'echo a >> ${input.log}; echo 1' }\n  b: { ask: 'go?', options: [go, no] }\n  c: { when: b == go, run: 'echo c >> ${input.log}; test -e ${input.flag}' }\n  d: { run: 'echo d >> ${input.log}' }\ninput: { log: string, flag: string }");
    check(d->valid(), "loads", d->problemText());
    const std::string log = fs::temp_directory_path() / "wf-resume.log", flag = log + ".flag";
    fs::remove(log);
    fs::remove(flag);
    TestHost h;
    RunOptions o;
    o.input["log"] = log;
    o.input["flag"] = flag;
    auto r = runWorkflow(d, h, o);
    check(r.status == "waiting" && r.waitingKey == "b", "nobody there: it waits", r.status + " " + r.error);
    o.resume = r.id;
    o.answers[""] = "perhaps";
    r = runWorkflow(d, h, o);
    check(r.status == "waiting", "a wrong answer is asked again", r.status);
    o.answers[""] = "go";
    r = runWorkflow(d, h, o);
    check(r.status == "failed" && r.errorStep == "c", "goes on with the answer", r.status + " " + r.error);
    std::ofstream(flag) << "x";
    o.answers.clear();
    r = runWorkflow(d, h, o);
    std::ifstream in(log);
    std::string all((std::istreambuf_iterator<char>(in)), {});
    check(r.ok(), "resumes", r.error);
    same(all, "a\nc\nc\nd\n", "and does again only what failed and what follows");
    RunInfo info;
    check(readRun(r.id, info) && info.status == "succeeded", "the run is on disk");
    bool sent = false;
    for (const auto& l : readLines(r.id)) sent = sent || (l["t"] == "sent" && l["record"]["text"].asString().find("echo d >> ") == 0);
    check(sent, "with what each step was given");

    setenv("WF_TOKEN", "tok-sekrit-1", 1);
    TestHost h2;
    const auto s = run("secrets: [WF_TOKEN]\nsteps: { a: { run: 'echo $T', env: { T: '${secrets.WF_TOKEN}' } } }", h2);
    std::ifstream f(storeRoot() + "/runs/" + s.id + "/steps.jsonl");
    const std::string lines((std::istreambuf_iterator<char>(f)), {});
    check(value(s, "a") == "tok-sekrit-1" && lines.find("sekrit") == std::string::npos && lines.find("*****") != std::string::npos, "a secret is used and not saved");

    TestHost h3;
    for (int i = 0; i < 2; ++i) run("steps: { a: { run: echo x, cache: true } }", h3);
    check(h3.calls.size() == 1, "cache", std::to_string(h3.calls.size()));
    for (const char* want : {"", "1"}) {
        const auto m = run("steps: { a: { run: 'echo [${state.n}]' }, b: { set: { n: 1 }, remember: { n: '${b.n}' } } }");
        same(value(m, "a"), "[" + std::string(want) + "]", "remember");
    }
}

// ── Older files ──

static void older() {
    TestHost h;
    std::vector<Json::Value> seen;
    h.on["exec"] = [&](const Call& c) {
        seen.push_back(c.with);
        Answer a;
        a.raw["output"] = a.fields["output"] = c.with["command"];
        a.ok = c.with["command"]!= "fail";
        a.raw["success"] = a.ok;
        if (!a.ok) a.raw["error"] = a.error = "it failed";
        return a;
    };
    const auto r = run(R"(
input_schema: { type: object, properties: { dir: { type: string, default: src } } }
steps:
  - id: one
    type: tool
    tool: exec
    params: { command: "ls ${input.dir} ${HOME} ${one.nope}", depth: 2 }
  - id: two
    type: tool
    tool: exec
    on_error: skip
    params: { command: fail }
  - id: three
    type: condition
    condition: "${two.success} == false && ${one.output} != x"
    then:
      - id: yes3
        type: tool
        tool: exec
        params: { command: "${two.error}", whole: "${one}" }
  - id: m
    type: map
    over: ["10", "20"]
    as: x
    step: { id: v, type: tool, tool: exec, params: { command: "${x}" } }
  - id: red
    type: reduce
    over: ["1", "2"]
    as: x
    acc_var: acc
    initial: "0"
    step: { id: w, type: tool, tool: exec, params: { command: "${acc.output}${x}" } }
  - id: tc
    type: try_catch
    body: [{ id: boom, type: tool, tool: exec, params: { command: fail } }]
    catch: [{ id: fixed, type: tool, tool: exec, params: { command: ok } }]
  - id: end
    type: return
    value: { caught: "${tc.caught}", n: "${m}", last: "${red.output}" }
)", h);
    check(r.ok(), "an older file runs", r.error);
    same(seen.empty() ? "" : seen[0]["command"].asString(), "ls src ${HOME} null", "pastes as it did");
    check(seen.size() > 2 && seen[0]["depth"].isInt() && seen[2]["whole"].isObject() && seen[2]["command"] == "it failed", "keeps types, and a failed step can be read");
    check(r.output["caught"] == true && r.output["n"].size() == 2 && r.output["last"] == "null12", "map, reduce, try_catch", toJson(r.output));
    int n = 0;
    for (const auto& e : fs::recursive_directory_iterator("manifests")) {
        if (e.path().extension() != ".yml" || e.path().string().find("/workflows/") == std::string::npos || e.path().stem() == "workflow_spec") continue;
        const auto d = Library::instance().load(e.path().string());
        check(d && d->valid(), e.path().string() + " loads", d ? d->problemText() : "");
        ++n;
        if (!d || !d->valid()) continue;
        if (!d->older)
            for (const auto& t : runTests(d)) check(t.passed, d->name + ": " + t.name, t.why.empty() ? "" : t.why[0]);
        if (!d->older) continue;
        // Moved to the current form and read back, it has the same steps.
        const auto again = readWorkflow(writeWorkflow(*d), d->path);
        check(again.valid() && again.stepCount() == d->stepCount(), e.path().string() + " survives being written", again.problemText());
    }
    check(n > 12, "the manifests were found", std::to_string(n));
}

int main() {
    const std::string home = fs::temp_directory_path() / ("wf-test-" + std::to_string(::getpid()));
    setenv("LEVIATHAN_WORKFLOWS_DIR", home.c_str(), 1);
    for (const auto& [name, fn] : std::initializer_list<std::pair<const char*, void (*)()>>{
             {"expressions", expressions}, {"quoting", quoting}, {"contracts", contracts}, {"checker", checker}, {"order", order},
             {"loops", loops}, {"failing", failing}, {"models", models}, {"kept", kept}, {"killed", killed}, {"older files", older}}) {
        const int before = failed;
        fn();
        std::cout << (failed == before ? "ok    " : "FAIL  ") << name << "\n";
    }
    fs::remove_all(home);
    std::cout << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
