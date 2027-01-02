#include "src/cli/workflow.hpp"

#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <regex>
#include <map>
#include <set>

#include "src/cli/options.hpp"
#include "src/core/workflow_host.hpp"
#include "src/manifest/agent_catalog.hpp"
#include "src/tools/ask_protocol.hpp"
#include "src/workflows/library.hpp"
#include "src/workflows/runner.hpp"
#include "src/workflows/types.hpp"
#include "src/workflows/value.hpp"
#include "src/workflows/writer.hpp"

namespace leviathan::cli {

using namespace workflows;
using Names = std::vector<std::string>;

enum Exit { kOk = 0, kFailed = 1, kUsage = 2, kStopped = 3, kWaiting = 4 };

static volatile sig_atomic_t g_stop = 0;
static void onStop(int) {
    if (++g_stop > 1) _exit(130);  // asked twice: do not wait for cleanup
}

// ── Looks ──

static bool g_color = false;
static std::string ink(const char* code, const std::string& s) { return g_color ? "\033[" + std::string(code) + "m" + s + "\033[0m" : s; }
static std::string dim(const std::string& s) { return ink("2", s); }
static std::string bold(const std::string& s) { return ink("1", s); }
static std::string red(const std::string& s) { return ink("31", s); }
static std::string green(const std::string& s) { return ink("32", s); }
static std::string amber(const std::string& s) { return ink("33", s); }
static std::string cyan(const std::string& s) { return ink("36", s); }

static std::string cut(const std::string& text, size_t n) {
    std::string s = trimmed(text);
    for (char& c : s) if (c == '\n' || c == '\t') c = ' ';
    if (s.size() <= n) return s;
    size_t at = n - 1;
    while (at > 0 && ((unsigned char)s[at] & 0xC0) == 0x80) --at;  // not inside a character
    return s.substr(0, at) + "…";
}

static std::string pad(const std::string& s, size_t n) {
    size_t w = 0;
    for (unsigned char c : s) w += (c & 0xC0) != 0x80;
    return w >= n ? s : s + std::string(n - w, ' ');
}

static std::string status(const std::string& s) {
    if (s == "succeeded") return green("✓ " + s);
    if (s == "failed" || s == "cut off") return red("✗ " + s);
    if (s == "waiting") return amber("? " + s);
    if (s == "running") return cyan("● " + s);
    return dim("· " + s);
}

static std::string ago(double at) {
    const double s = nowSeconds() - at;
    if (s < 90) return std::to_string((int)s) + "s ago";
    if (s < 5400) return std::to_string((int)(s / 60)) + "m ago";
    if (s < 48 * 3600) return std::to_string((int)(s / 3600)) + "h ago";
    return std::to_string((int)(s / 86400)) + "d ago";
}

static std::string spent(long long tokens, double cost) {
    std::string out;
    if (tokens) out = (tokens >= 10000 ? std::to_string(tokens / 1000) + "k" : std::to_string(tokens)) + " tokens";
    if (cost > 0) {
        char b[32];
        std::snprintf(b, sizeof b, "$%.4f", cost);
        out += (out.empty() ? "" : ", ") + std::string(b);
    }
    return out;
}

// ── Arguments ──

struct Args {
    std::string verb;
    Names free;                              // names, key=value
    std::map<std::string, std::string> models;
    std::map<std::string, Json::Value> answers;
    std::string provider, model, from, only;
    bool json = false, verbose = false, keep = true;
};

static int usage(const std::string& why = "") {
    if (!why.empty()) std::cerr << red("workflow: ") << why << "\n\n";
    std::cerr <<
        "leviathan workflow <command>\n\n"
        "  list                       every workflow, with what it takes\n"
        "  check [name…]              load, and say what is wrong and where\n"
        "  plan <name> [key=value…]   what would run, in which order, calling nothing\n"
        "  run <name> [key=value…]    run it here\n"
        "  test [name…]               the tests written in the file, calling nothing\n"
        "  runs [name]                past runs\n"
        "  show <run> [step]          one of them, or what one step said\n"
        "  diff <run> <run>           what differs between two\n"
        "  resume <run>               take it on from the step that failed\n"
        "  answer <run> [step=]value  answer what it waits for, and go on\n"
        "  stop <run>                 stop one that runs in another terminal\n"
        "  mock <run>                 print a run as a test\n"
        "  migrate <file>             print an older file in the current form\n\n"
        "  --model alias=provider/model   another model for one of `models:`\n"
        "  --model provider/model         for steps that name none\n"
        "  --answer step=value            answer a question before it is asked\n"
        "  --from step                    with resume: do this step and what follows again\n"
        "  --json  --verbose  --no-save\n\n"
        "A run is its id, its last four letters, or `last`. Exit: 0 good, 1 failed, 2 not run,\n"
        "3 stopped, 4 waits for an answer.\n";
    return kUsage;
}

static bool split(const std::string& s, std::string& k, std::string& v) {
    const size_t eq = s.find('=');
    if (eq == std::string::npos || eq == 0) return false;
    k = s.substr(0, eq);
    v = s.substr(eq + 1);
    return true;
}

static std::string parse(int argc, char* argv[], Args& a) {
    for (int i = 2; i < argc; ++i) {
        std::string t = argv[i], inlineValue;
        const bool flag = t.rfind("--", 0) == 0 || t == "-v" || t == "-m";
        if (!flag) {
            if (a.verb.empty()) a.verb = t;
            else a.free.push_back(t);
            continue;
        }
        bool has = false;
        if (const size_t eq = t.find('='); eq != std::string::npos && t.rfind("--", 0) == 0) {
            inlineValue = t.substr(eq + 1);
            t = t.substr(0, eq);
            has = true;
        }
        auto value = [&](std::string& out) {
            if (has) out = inlineValue;
            else if (i + 1 < argc) out = argv[++i];
            else return false;
            return true;
        };
        std::string v, k, x;
        if (t == "--json") a.json = true;
        else if (t == "--verbose" || t == "-v") a.verbose = true;
        else if (t == "--no-save") a.keep = false;
        else if (t == "--help") a.verb = "help";
        else if (t == "--model" || t == "-m") {
            if (!value(v)) return t + " needs a value";
            if (split(v, k, x)) a.models[k] = x;
            else a.model = v;
        } else if (t == "--provider") {
            if (!value(a.provider)) return t + " needs a value";
        } else if (t == "--from") {
            if (!value(a.from)) return t + " needs a step";
        } else if (t == "--only") {
            if (!value(a.only)) return t + " needs a test name";
        } else if (t == "--answer") {
            if (!value(v) || !split(v, k, x)) return "--answer is step=value";
            a.answers[k] = x;
        } else {
            return "there is no flag " + t;
        }
    }
    return "";
}

// key=value, key=@file, key:=json. A bare word goes to the first required input.
static std::string readInput(const Definition& d, const Names& words, size_t from, Json::Value& in) {
    in = Json::Value(Json::objectValue);
    for (size_t i = from; i < words.size(); ++i) {
        std::string k, v;
        if (!split(words[i], k, v)) {
            for (const auto& n : propertyOrder(d.input))
                if (isRequired(d.input, n) && !in.isMember(n)) { k = n; break; }
            if (k.empty()) return "`" + words[i] + "`: inputs are key=value";
            v = words[i];
        }
        if (!k.empty() && k.back() == ':') {
            k.pop_back();
            if (!readJson(v, in[k])) return k + ":= is not JSON";
            continue;
        }
        if (v.size() > 1 && v[0] == '@') {
            std::ifstream f(v.substr(1));
            if (!f) return k + ": cannot read " + v.substr(1);
            v.assign(std::istreambuf_iterator<char>(f), {});
        }
        // `files=a files=b` is a list; so is `files=a,b` where a list is wanted.
        const bool list = d.input["properties"][k]["type"] == "array";
        if (list && !v.empty() && v[0] != '[') {
            size_t at = 0;
            for (size_t c; (c = v.find(',', at)) != std::string::npos; at = c + 1) in[k].append(v.substr(at, c - at));
            in[k].append(v.substr(at));
        } else {
            in[k] = v;
        }
    }
    return "";
}

// ── A person at a terminal ──

static bool readLine(std::string& out, long long seconds) {
    const double until = nowSeconds() + (double)seconds;
    while (!g_stop && nowSeconds() < until) {
        pollfd p{STDIN_FILENO, POLLIN, 0};
        if (::poll(&p, 1, 200) > 0) return (bool)std::getline(std::cin, out);
    }
    return false;
}

static Json::Value askHere(const Json::Value& params) {
    Json::Value results(Json::objectValue);
    std::cerr << "\n" << bold(amber("? ") + params["title"].asString()) << "\n";
    if (params.isMember("message")) std::cerr << dim(params["message"].asString()) << "\n";
    const long long seconds = params.get("timeout_sec", 86400).asInt64();
    for (const auto& c : params["cards"]) {
        Names options;
        for (const auto& o : c["options"]) options.push_back(o.asString());
        if (c["type"] == "confirm") options = {"yes", "no"};
        const std::string def = c.isMember("defaultValue") ? toText(c["defaultValue"]) : "";
        for (;;) {
            if (params["cards"].size() > 1) std::cerr << "  " << c["title"].asString() << "\n";
            for (size_t i = 0; i < options.size(); ++i) std::cerr << "  " << cyan(std::to_string(i + 1)) << " " << options[i] << (options[i] == def ? dim("  (default)") : "") << "\n";
            std::cerr << (def.empty() ? "> " : dim("[" + def + "]") + " > ") << std::flush;
            std::string line;
            if (!readLine(line, seconds)) return tools::askResult(false, g_stop != 0, g_stop == 0, results);
            line = trimmed(line);
            if (line.empty()) line = def;
            if (line.empty()) continue;
            if (!options.empty()) {
                double n = 0;
                if (asNumber(line, n) && n >= 1 && n <= (double)options.size()) line = options[(size_t)n - 1];
                const auto hit = std::find_if(options.begin(), options.end(), [&](const std::string& o) { return looseEqual(o, line) || ::strcasecmp(o.c_str(), line.c_str()) == 0; });
                if (hit == options.end()) {
                    std::cerr << red("  one of the above, please") << "\n";
                    continue;
                }
                line = *hit;
            }
            results[c["id"].asString()] = line;
            break;
        }
    }
    return tools::askResult(true, false, false, results);
}

// ── Running ──

static size_t depthOf(const std::string& key) { return (size_t)std::count(key.begin(), key.end(), '/'); }
static std::string leafOf(const std::string& key) { return key.substr(key.rfind('/') + 1); }

static std::function<void(const Event&)> teller(bool verbose) {
    auto open = std::make_shared<std::string>();  // the step whose text is on screen
    return [verbose, open](const Event& e) {
        if (e.kind == Event::Kind::Run) return;
        const std::string in(depthOf(e.key) * 2, ' ');
        const std::string name = pad(leafOf(e.key), 18);
        const std::string verb = e.step ? dim(pad(e.step->kind(), 9)) : "";
        if (e.kind == Event::Kind::Say) {
            if (!verbose) return;
            if (*open != e.key) std::cerr << dim("  ┌ " + e.key) << "\n";
            *open = e.key;
            std::cerr << dim(e.text) << std::flush;
            return;
        }
        if (!open->empty()) std::cerr << "\n";
        open->clear();
        const bool holds = e.step && (e.step->isGroup() || e.step->loops());
        if (e.step && e.step->isGroup() && e.key.back() == ']' && (e.kind == Event::Kind::Ok || e.kind == Event::Kind::Fail)) return;
        switch (e.kind) {
            case Event::Kind::Start:
                if (holds && leafOf(e.key).find('[') == std::string::npos) std::cerr << in << cyan("▸ ") << bold(name) << verb << dim(cut(e.text, 60)) << "\n";
                else if (holds && e.step->isGroup()) std::cerr << in << cyan("▸ ") << name << verb << dim(cut(e.text, 60)) << "\n";
                break;
            case Event::Kind::Round: std::cerr << in << dim("  round " + e.text) << "\n"; break;
            case Event::Kind::Ok: {
                if (holds && leafOf(e.key).find('[') == std::string::npos && e.record.isNull()) break;
                const Json::Value v = plain(e.record);
                std::string said = e.record.isNull() ? "" : cut(toText(v), 70);
                const std::string cost = spent(e.record.isObject() ? e.record["tokens"].asInt64() : 0, e.record.isObject() ? e.record["cost"].asDouble() : 0);
                std::cerr << in << green("✓ ") << name << verb << pad(formatDuration(e.ms), 7) << dim(said) << (cost.empty() ? "" : dim("  " + cost)) << "\n";
                break;
            }
            case Event::Kind::Reuse: std::cerr << in << dim("↺ " + name) << verb << dim(e.text.empty() ? "kept from before" : e.text) << "\n"; break;
            case Event::Kind::Skip: std::cerr << in << dim("– " + name) << verb << dim("skipped" + (e.text.empty() ? "" : ": " + cut(e.text, 60))) << "\n"; break;
            case Event::Kind::Fail: std::cerr << in << red("✗ ") << name << verb << pad(formatDuration(e.ms), 7) << red(cut(e.text, 110)) << "\n"; break;
            case Event::Kind::Retry: std::cerr << in << amber("↻ ") << name << verb << dim("again: " + cut(e.text, 90)) << "\n"; break;
            case Event::Kind::Undone: std::cerr << in << amber("⤺ ") << name << verb << "taken back\n"; break;
            case Event::Kind::Note: std::cerr << in << dim("· " + cut(e.text, 140)) << "\n"; break;
            default: break;
        }
    };
}

static WorkflowHostOptions hostOptions(const Args& a) {
    CliConfig cli;
    applyConfig(cli, loadConfigFile(defaultConfigPath()));
    WorkflowHostOptions o;
    o.provider = a.provider.empty() ? cli.provider : a.provider;
    o.model = a.model.empty() ? cli.model : a.model;
    if (const size_t slash = a.model.find('/'); slash != std::string::npos && a.provider.empty()) {
        o.provider = a.model.substr(0, slash);
        o.model = a.model.substr(slash + 1);
    }
    if (::isatty(STDIN_FILENO) && ::isatty(STDERR_FILENO)) o.ask = askHere;
    return o;
}

static int report(const RunResult& r, const Args& a) {
    if (a.json) {
        std::cout << toJson(r.toJson(), true) << "\n";
    } else {
        std::cerr << "\n" << status(r.status) << dim("  " + formatDuration(r.ms) + (spent(r.tokens, r.cost).empty() ? "" : ", " + spent(r.tokens, r.cost)) + (r.id.empty() ? "" : "  " + r.id)) << "\n";
        if (!r.error.empty() && r.status != "waiting") std::cerr << (r.errorStep.empty() ? "" : bold(r.errorStep) + ": ") << r.error << "\n";
        if (r.status == "waiting") {
            std::cerr << r.waitingFor << "\n";
            std::string options;
            for (const auto& o : r.waitingOptions) options += (options.empty() ? "" : "|") + o.asString();
            std::cerr << dim("leviathan workflow answer " + r.id + " " + (options.empty() ? "<answer>" : options)) << "\n";
        } else if (r.status == "failed" && !r.id.empty() && !r.ran.empty()) {
            std::cerr << dim("leviathan workflow resume " + r.id + "   takes it on from there") << "\n";
        }
        if (!r.output.isNull()) std::cout << (r.output.isString() ? r.output.asString() : toJson(r.output, true)) << "\n";
    }
    return r.ok() || r.status == "skipped" ? kOk : r.status == "waiting" ? kWaiting : r.status == "cancelled" ? kStopped : kFailed;
}

static DefinitionPtr need(const std::string& name) {
    const auto d = findWorkflow(name);
    if (!d) {
        Names all;
        for (const auto& m : catalog::discoverManifests()) if (m.kind == "workflow") all.push_back(m.name);
        const std::string near = nearest(name, all);
        std::cerr << red("there is no workflow `" + name + "`") << (near.empty() ? "" : ", did you mean `" + near + "`?") << "\n";
        return nullptr;
    }
    for (const auto& p : d->problems)
        if (p.fatal || d->valid()) std::cerr << (p.fatal ? red("✗ ") : amber("! ")) << d->path << ":" << p.line << ": " << p.text << "\n";
    return d->valid() ? d : nullptr;
}

static int start(const DefinitionPtr& d, RunOptions& o, const Args& a) {
    struct sigaction sa {}, was {}, wasTerm {};
    sa.sa_handler = onStop;
    sigaction(SIGINT, &sa, &was);
    sigaction(SIGTERM, &sa, &wasTerm);
    o.models = a.models;
    o.cancelled = [] { return g_stop != 0; };
    if (!a.json) o.onEvent = teller(a.verbose);
    o.keep = a.keep;
    for (const auto& [k, v] : a.answers) o.answers[k] = v;
    const auto host = makeWorkflowHost(d, hostOptions(a));
    const RunResult r = runWorkflow(d, *host, o);
    sigaction(SIGINT, &was, nullptr);
    sigaction(SIGTERM, &wasTerm, nullptr);
    return report(r, a);
}

// ── Commands ──

static int list(const Args& a) {
    Json::Value all(Json::arrayValue);
    for (const auto& m : catalog::discoverManifests()) {
        if (m.kind != "workflow") continue;
        const auto d = Library::instance().load(m.path);
        if (!d || (d->steps.empty() && !d->valid() && d->name.find("spec") != std::string::npos)) continue;
        std::string takes;
        for (const auto& n : propertyOrder(d->input)) takes += (takes.empty() ? "" : " ") + (isRequired(d->input, n) ? n : "[" + n + "]");
        if (a.json) {
            Json::Value v;
            v["name"] = d->name;
            v["path"] = d->path;
            v["summary"] = d->summary;
            v["input"] = d->input;
            v["valid"] = d->valid();
            v["older"] = d->older;
            all.append(v);
            continue;
        }
        std::cout << (d->valid() ? "  " : red("✗ ")) << bold(pad(d->name, 20)) << " " << cut(d->summary.empty() ? d->description : d->summary, 92) << "\n";
        if (!takes.empty()) std::cout << "  " << pad("", 20) << " " << dim(takes) << "\n";
    }
    if (a.json) std::cout << toJson(all, true) << "\n";
    return kOk;
}

static std::vector<DefinitionPtr> chosen(const Args& a, bool& bad) {
    std::vector<DefinitionPtr> out;
    if (a.free.empty()) {
        for (const auto& m : catalog::discoverManifests())
            if (m.kind == "workflow")
                if (auto d = Library::instance().load(m.path); d && d->name != "workflow_spec") out.push_back(d);
    }
    for (const auto& n : a.free) {
        auto d = findWorkflow(n);
        if (d) out.push_back(d);
        else {
            std::cerr << red("there is no workflow `" + n + "`") << "\n";
            bad = true;
        }
    }
    return out;
}

static int checkAll(const Args& a) {
    bool bad = false;
    for (const auto& d : chosen(a, bad)) {
        Names lost;
        if (d->valid()) lost = makeWorkflowHost(d, hostOptions(a))->missing(*d);
        bad = bad || !d->valid() || !lost.empty();
        std::cout << (d->valid() && lost.empty() ? green("✓ ") : red("✗ ")) << pad(d->name, 22) << dim(std::to_string(d->stepCount()) + " steps" + (d->older ? ", older form" : "") + (d->tests.empty() ? "" : ", " + std::to_string(d->tests.size()) + " tests")) << "\n";
        for (const auto& p : d->problems) std::cout << "  " << (p.fatal ? red("line ") : amber("line ")) << p.line << "  " << p.text << "\n";
        for (const auto& l : lost) std::cout << "  " << red(l) << "\n";
    }
    return bad ? kFailed : kOk;
}

static int testAll(const Args& a) {
    bool bad = false;
    int n = 0, passed = 0;
    for (const auto& d : chosen(a, bad)) {
        if (d->tests.empty() && a.free.empty()) continue;
        std::cout << bold(d->name) << "\n";
        if (!d->valid()) {
            std::cout << red(d->problemText()) << "\n";
            bad = true;
            continue;
        }
        if (d->tests.empty()) std::cout << dim("  has no tests") << "\n";
        for (const auto& t : runTests(d, a.only)) {
            ++n;
            passed += t.passed;
            std::cout << "  " << (t.passed ? green("✓ ") : red("✗ ")) << t.name << dim("  " + formatDuration(t.run.ms)) << "\n";
            for (const auto& w : t.why) std::cout << "      " << red(w) << "\n";
        }
    }
    std::cout << "\n" << passed << " of " << n << " passed\n";
    return bad || passed != n ? kFailed : kOk;
}

static int runs(const Args& a) {
    const auto all = listRuns(a.free.empty() ? "" : a.free[0], 40);
    if (a.json) {
        Json::Value v(Json::arrayValue);
        for (const auto& r : all) { v.append(r.meta); v[v.size() - 1]["status"] = r.status; }
        std::cout << toJson(v, true) << "\n";
        return kOk;
    }
    if (all.empty()) std::cout << dim("no runs yet") << "\n";
    for (const auto& r : all)
        std::cout << pad(status(r.status), g_color ? 21 : 12) << " " << pad(r.id, 36) << dim(pad(formatDuration(r.ms), 8) + pad(ago(r.started), 9) + cut(r.error, 60)) << "\n";
    return kOk;
}

static std::string runId(const Args& a, size_t i) {
    const std::string id = resolveRunId(i < a.free.size() ? a.free[i] : "last");
    if (id.empty()) std::cerr << red(i < a.free.size() ? "there is no one run `" + a.free[i] + "`" : "no runs yet") << "\n";
    return id;
}

// The last word on each step, in the order they started.
static std::vector<Json::Value> endings(const std::string& id) {
    std::vector<Json::Value> out;
    std::map<std::string, size_t> at;
    std::map<std::string, Json::Value> given;
    for (const auto& l : readLines(id)) {
        const std::string t = l["t"].asString(), key = l["key"].asString();
        if (t == "sent") given[key] = l["record"];
        if (key.empty() || t == "note" || t == "round" || t == "sent") continue;
        if (!at.count(key)) {
            at[key] = out.size();
            out.push_back(l);
        } else if (t != "start" || out[at[key]]["t"] != "ok") {
            const bool undone = t == "undone";
            if (undone) out[at[key]]["undone"] = true;
            else out[at[key]] = l;
        }
    }
    for (auto& l : out)
        if (auto it = given.find(l["key"].asString()); it != given.end()) l["given"] = it->second;
    return out;
}

static int show(const Args& a) {
    const std::string id = runId(a, 0);
    RunInfo r;
    if (id.empty() || !readRun(id, r)) return kUsage;
    const auto all = endings(id);
    if (a.free.size() > 1) {  // one step, whole
        bool any = false;
        for (const auto& l : all) {
            if (l["key"].asString() != a.free[1] && l["step"].asString() != a.free[1]) continue;
            any = true;
            if (a.json) { std::cout << toJson(l, true) << "\n"; continue; }
            std::cout << bold(l["key"].asString()) << " " << dim(l["verb"].asString() + "  " + formatDuration(l["ms"].asDouble())) << "\n";
            for (const auto& k : l["given"].isObject() ? l["given"].getMemberNames() : Names{}) {
                const std::string t = toText(l["given"][k]);
                std::cout << dim(k + (t.find('\n') == std::string::npos ? ": " : ":\n") + t) << "\n";
            }
            if (l.isMember("given")) std::cout << "\n";
            if (l.isMember("text")) std::cout << (l["t"] == "fail" ? red(l["text"].asString()) : l["text"].asString()) << "\n";
            const Json::Value& rec = l["record"];
            if (rec.isMember("output") && rec["output"].isString() && !rec["output"].asString().empty()) std::cout << rec["output"].asString() << "\n";
            else if (!rec.isNull()) { const Json::Value v = plain(rec); std::cout << (v.isString() ? v.asString() : toJson(v, true)) << "\n"; }
        }
        if (!any) std::cerr << red("no step `" + a.free[1] + "` in this run") << "\n";
        return any ? kOk : kUsage;
    }
    if (a.json) {
        Json::Value v = r.meta;
        v["status"] = r.status;
        for (const auto& l : all) v["steps"].append(l);
        std::cout << toJson(v, true) << "\n";
        return kOk;
    }
    std::cout << bold(r.workflow) << "  " << status(r.status) << dim("  " + formatDuration(r.ms) + "  " + ago(r.started) + "  by " + r.startedBy + (spent(r.tokens, r.cost).empty() ? "" : "  " + spent(r.tokens, r.cost))) << "\n";
    for (const auto& k : r.meta["input"].isObject() ? r.meta["input"].getMemberNames() : Names{}) std::cout << dim("  " + k + " = " + cut(toText(r.meta["input"][k]), 90)) << "\n";
    std::cout << "\n";
    for (const auto& l : all) {
        const std::string t = l["t"].asString(), key = l["key"].asString();
        const std::string mark = l.isMember("undone") ? amber("⤺ ") : t == "ok" ? green("✓ ") : t == "fail" ? red("✗ ") : t == "reuse" ? dim("↺ ") : t == "skip" ? dim("– ") : t == "wait" ? amber("? ") : cyan("● ");
        std::cout << std::string(depthOf(key) * 2, ' ') << mark << pad(leafOf(key), 20) << dim(pad(l["verb"].asString(), 9) + pad(t == "skip" ? "" : formatDuration((t == "reuse" ? l["record"]["ms"] : l["ms"]).asDouble()), 8));
        std::cout << (t == "fail" ? red(cut(l["text"].asString(), 80)) : dim(cut(l["record"].isNull() ? l["text"].asString() : toText(plain(l["record"])), 80))) << "\n";
    }
    if (!r.error.empty()) std::cout << "\n" << red(r.error) << "\n";
    if (r.meta.isMember("output")) std::cout << "\n" << toJson(r.meta["output"], true) << "\n";
    return kOk;
}

static int diff(const Args& a) {
    if (a.free.size() != 2) return usage("diff takes two runs");
    RunInfo r[2];
    std::map<std::string, Json::Value> steps[2];
    Names order;
    for (int i = 0; i < 2; ++i) {
        const std::string id = runId(a, (size_t)i);
        if (id.empty() || !readRun(id, r[i])) return kUsage;
        for (const auto& l : endings(id)) {
            const std::string key = l["key"].asString();
            if (!steps[0].count(key) && !steps[1].count(key)) order.push_back(key);
            steps[i][key] = l;
        }
    }
    auto two = [](const std::string& what, const std::string& x, const std::string& y) {
        if (x != y) std::cout << pad(what, 24) << red(pad(cut(x.empty() ? "nothing" : x, 50), 52)) << green(cut(y.empty() ? "nothing" : y, 50)) << "\n";
    };
    std::cout << pad("", 24) << bold(pad(r[0].id, 52)) << bold(r[1].id) << "\n";
    two("status", r[0].status, r[1].status);
    std::set<std::string> keys;
    for (const auto& x : r) for (const auto& k : x.meta["input"].isObject() ? x.meta["input"].getMemberNames() : Names{}) keys.insert(k);
    for (const auto& k : keys) two("input." + k, toText(r[0].meta["input"][k]), toText(r[1].meta["input"][k]));
    for (const auto& k : order) {
        auto said = [&](int i) {
            if (!steps[i].count(k)) return std::string("did not run");
            const Json::Value& l = steps[i][k];
            if (l["t"] == "skip") return std::string("skipped");
            return l["t"] == "fail" ? "failed: " + l["text"].asString() : toText(plain(l["record"]));
        };
        two(k, said(0), said(1));
        const double x = steps[0][k]["ms"].asDouble(), y = steps[1][k]["ms"].asDouble();
        if (x > 200 && y > 200 && (x > y * 1.5 || y > x * 1.5)) two(k + " time", formatDuration(x), formatDuration(y));
    }
    two("output", toText(r[0].meta["output"]), toText(r[1].meta["output"]));
    return kOk;
}

static int again(const Args& a, bool answering) {
    const std::string id = runId(a, 0);
    RunInfo r;
    if (id.empty() || !readRun(id, r)) return kUsage;
    if (r.status == "running") { std::cerr << red("it is still running") << "\n"; return kUsage; }
    if (r.status == "succeeded" && a.from.empty()) { std::cerr << "it succeeded. `--from step` does a part of it again\n"; return kUsage; }
    const auto d = need(r.path);
    if (!d) return kUsage;
    RunOptions o;
    o.resume = id;
    o.from = a.from;
    o.startedBy = r.startedBy;
    o.trigger = r.meta["trigger"];
    for (const auto& k : r.meta["models"].isObject() ? r.meta["models"].getMemberNames() : Names{}) o.models[k] = r.meta["models"][k].asString();
    if (answering) {
        if (r.status != "waiting") { std::cerr << red("it waits for nothing, it " + r.status) << "\n"; return kUsage; }
        if (a.free.size() < 2) return usage("answer " + id + " with what? It asks: " + r.meta["waiting"]["ask"].asString());
        std::string said;
        for (size_t i = 1; i < a.free.size(); ++i) said += (i > 1 ? " " : "") + a.free[i];
        std::string k, v;
        // A nested run asks under its own step's name, so an empty one answers whatever asks.
        if (split(said, k, v) && std::regex_match(k, std::regex(R"([\w\-/#\[\]]+)"))) o.answers[k] = v;
        else o.answers[""] = said;
    }
    Args with = a;
    for (const auto& [k, v] : o.models) with.models.emplace(k, v);
    return start(d, o, with);
}

static int mock(const Args& a) {
    const std::string id = runId(a, 0);
    RunInfo r;
    if (id.empty() || !readRun(id, r)) return kUsage;
    const auto d = Library::instance().load(r.path);
    if (!d) return kUsage;
    Json::Value mocks(Json::objectValue), test;
    std::map<std::string, Json::Value> seen;
    for (const auto& l : readLines(id)) {
        const std::string t = l["t"].asString(), v = l["verb"].asString();
        static const std::set<std::string> acts = {"run", "tool", "agent", "llm", "ask", "workflow", "relic", "feed"};
        if (!acts.count(v) || (t != "ok" && t != "fail")) continue;
        Json::Value one = plain(l["record"]);
        if (t == "fail") { one = Json::Value(); one["fail"] = l["text"]; }
        seen[l["step"].asString()].append(one.isNull() ? Json::Value("ok") : one);
    }
    for (const auto& [k, v] : seen) mocks[k] = v.size() == 1 && !v[0].isArray() ? v[0] : v;
    test["input"] = r.meta["input"];
    test["mock"] = mocks;
    test["expect"]["status"] = r.status;
    if (r.meta.isMember("output")) test["expect"]["output"] = r.meta["output"];
    Json::Value all;
    all["as " + id] = test;
    std::cout << writeYaml("tests", all);
    return kOk;
}

int cmdWorkflow(int argc, char* argv[]) {
    g_color = ::isatty(STDOUT_FILENO) && ::isatty(STDERR_FILENO) && !std::getenv("NO_COLOR");
    Args a;
    if (const std::string why = parse(argc, argv, a); !why.empty()) return usage(why);
    if (a.verb.empty() || a.verb == "help") return usage() == kUsage && a.verb == "help" ? kOk : kUsage;
    if (a.verb == "list" || a.verb == "ls") return list(a);
    if (a.verb == "check") return checkAll(a);
    if (a.verb == "test") return testAll(a);
    if (a.verb == "runs") return runs(a);
    if (a.verb == "show") return show(a);
    if (a.verb == "diff") return diff(a);
    if (a.verb == "resume") return again(a, false);
    if (a.verb == "answer") return again(a, true);
    if (a.verb == "mock") return mock(a);
    if (a.verb == "stop") {
        const std::string id = runId(a, 0);
        if (!id.empty()) requestStop(id);
        return id.empty() ? kUsage : kOk;
    }
    if (a.verb == "run" || a.verb == "plan" || a.verb == "migrate") {
        if (a.free.empty()) return usage(a.verb + " needs a workflow");
        const auto d = need(a.free[0]);
        if (!d) return kUsage;
        if (a.verb == "migrate") {
            std::cout << writeWorkflow(*d);
            return kOk;
        }
        RunOptions o;
        if (const std::string why = readInput(*d, a.free, 1, o.input); !why.empty()) return usage(why);
        if (a.verb == "plan") {
            std::cout << planText(*d, o.input);
            return kOk;
        }
        return start(d, o, a);
    }
    return usage("there is no command `" + a.verb + "`");
}

}  // namespace leviathan::cli
