#include "view.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>

#include "src/workflows/library.hpp"
#include "src/workflows/plan.hpp"
#include "src/workflows/types.hpp"
#include "src/workflows/value.hpp"
#include "src/workflows/writer.hpp"

namespace leviathan::ui::flow {

namespace fs = std::filesystem;

Look StepState::look() const {
    if (t == "start" || t == "sent" || t == "retry" || t == "round") return verb == "ask" ? Look::Wait : Look::Running;
    if (t == "ok" || t == "reuse") return Look::Ok;
    if (t == "fail") return Look::Fail;
    if (t == "skip") return Look::Skip;
    if (t == "wait") return Look::Wait;
    if (t == "undone" || t == "again") return Look::Undone;
    return Look::Idle;
}

const char* shapeName(Shape s) { return s == Shape::Flow ? "flow" : s == Shape::Timeline ? "timeline" : "outline"; }

static long long mtimeOf(const std::string& path) {
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000ll + st.st_mtim.tv_nsec : 0;
}

// ── A run ──

static bool isItem(const std::string& key);

void RunView::open(const std::string& run) {
    *this = RunView();
    id = run;
    poll();
}

void RunView::take(const Json::Value& l) {
    const std::string t = l["t"].asString(), key = l["key"].asString(), path = l["path"].asString();
    if (key.empty()) {
        if (t == "note") notes.push_back(l["text"].asString());
        return;
    }
    if (!steps.count(key)) keys[path].push_back(key);
    StepState& s = steps[key];
    s.verb = l["verb"].asString();
    if (t == "start") {
        s = StepState();
        s.verb = l["verb"].asString();
        s.at = l["at"].asDouble();
        s.label = l["text"].asString();
    } else if (t == "sent") {
        s.given = l["record"];
        ++s.tries;
    } else if (t == "note") {
        s.notes.push_back(l["text"].asString());
        return;
    } else if (t == "retry" || t == "round") {
        if (t == "round") {  // the one before did not do it
            s.at = l["at"].asDouble();
            s.label = "round " + l["text"].asString();
            s.t = "start";
            auto& all = keys[path];
            if (all.size() > 1 && isItem(all[all.size() - 2])) closeRound(all[all.size() - 2], "again", s.at);
            return;
        }
        s.notes.push_back(l["text"].asString());
    } else {
        s.ms = l["ms"].asDouble();
        s.text = l["text"].asString();
        if (l.isMember("record") && t != "undone") s.record = l["record"];
        if (t == "reuse") s.ms = s.record["ms"].asDouble();
        if (!s.at) s.at = l["at"].asDouble();
    }
    s.t = t;
    if (!isItem(key) && !keys[path].empty() && isItem(keys[path].back()) && steps[keys[path].back()].look() == Look::Running)
        closeRound(keys[path].back(), t, l["at"].asDouble());
}

void RunView::closeRound(const std::string& key, const std::string& how, double at) {
    StepState& s = steps[key];
    s.t = how;
    s.ms = (at - s.at) * 1000;
}

bool RunView::poll() {
    if (id.empty()) return false;
    bool grew = false;
    std::ifstream in(wf::storeRoot() + "/runs/" + id + "/steps.jsonl", std::ios::binary);
    in.seekg(offset_);
    for (std::string line; std::getline(in, line);) {
        if (in.eof()) break;  // half a line: next time
        offset_ += (long long)line.size() + 1;
        Json::Value v;
        if (wf::readJson(line, v)) take(v);
        grew = true;
    }
    const std::string was = info.status;
    wf::readRun(id, info);
    grew = grew || was != info.status;
    version += grew;
    return grew;
}

// "loop#2" and "race[3]" are one round or item, "loop" is all of it.
static bool isItem(const std::string& key) {
    return !key.empty() && (key.back() == ']' || key.find('#', key.rfind('/') == std::string::npos ? 0 : key.rfind('/')) != std::string::npos);
}

std::vector<std::string> RunView::items(const std::string& path) const {
    const auto it = keys.find(path);
    if (it == keys.end()) return {};
    std::vector<std::string> out;
    for (const auto& k : it->second) if (isItem(k)) out.push_back(k);
    return out.empty() ? it->second : out;
}

const StepState* RunView::at(const std::string& path, int item) const {
    if (item >= 0) {
        const auto all = items(path);
        return item < (int)all.size() ? &steps.at(all[(size_t)item]) : nullptr;
    }
    const auto it = keys.find(path);
    if (it == keys.end()) return nullptr;
    const StepState *latest = nullptr, *did = nullptr;
    const bool whole = std::any_of(it->second.begin(), it->second.end(), [](const std::string& k) { return !isItem(k); });
    for (const auto& k : it->second) {
        if (whole && isItem(k)) continue;
        const StepState* s = &steps.at(k);
        const Look l = s->look();
        if (l == Look::Wait) return s;
        if (l == Look::Running && live()) return s;
        latest = s;
        if (l != Look::Skip) did = s;
    }
    return did ? did : latest;
}

Look RunView::look(const std::string& path) const {
    if (path == kIn) return id.empty() ? Look::Idle : Look::Ok;
    if (path == kOut) {
        if (id.empty() || live()) return Look::Idle;
        return info.status == "succeeded" ? Look::Ok : info.status == "waiting" ? Look::Wait : Look::Fail;
    }
    const StepState* s = at(path);
    if (!s) return Look::Idle;
    const Look l = s->look();
    // Its process is gone, so nothing is running any more.
    return l == Look::Running && !live() ? Look::Fail : l;
}

int RunView::planned(const std::string& path) const {
    const StepState* s = at(path);
    if (!s || s->label.find(" item") == std::string::npos) return 0;
    return std::atoi(s->label.c_str());
}

double RunView::elapsedMs() const { return live() ? (wf::nowSeconds() - info.started) * 1000 : info.ms; }

// ── The page's state ──

void View::open(const std::string& workflowFile) {
    if (workflowFile == path && file) return;
    const Shape keep = shape;
    *this = View();
    shape = keep;
    path = workflowFile;
    reload();
    tick(0);
    pick(runs.empty() ? -1 : 0);
}

void View::reload() {
    stamp_ = mtimeOf(path);
    file = wf::Library::instance().load(path);
    drawn();
}

// A run is drawn as the file was when it ran.
void View::drawn() {
    def = file;
    edited = false;
    if (now.id.empty() || !file) return;
    std::ifstream kept(wf::storeRoot() + "/runs/" + now.id + "/workflow.yml", std::ios::binary), is(path, std::ios::binary);
    if (!kept) return;
    const std::string was((std::istreambuf_iterator<char>(kept)), {}), today((std::istreambuf_iterator<char>(is)), {});
    if (was == today) return;
    auto d = std::make_shared<wf::Definition>(wf::readWorkflow(was, path));
    edited = true;
    if (d->valid()) def = d;
}

bool View::tick(double t) {
    if (path.empty()) return false;
    bool changed = false;
    if (t == 0 || t - stamped_ > 0.5) {
        stamped_ = t;
        if (mtimeOf(path) != stamp_) {
            reload();
            changed = true;
        }
    }
    if (t == 0 || t - listed_ > (follow ? 0.15 : 1.0)) {
        listed_ = t;
        const std::string dir = std::to_string(mtimeOf(wf::storeRoot() + "/runs"));
        if (dir != dirStamp_ || t == 0) {
            dirStamp_ = dir;
            const std::string was = run >= 0 && run < (int)runs.size() ? runs[(size_t)run].id : "";
            runs = file ? wf::listRuns(file->name, 60) : std::vector<wf::RunInfo>();
            run = -1;
            for (size_t i = 0; i < runs.size(); ++i)
                if (runs[i].id == was) run = (int)i;
            if (follow && !runs.empty() && runs[0].id != was && runs[0].started >= followFrom_) {
                follow = false;
                pick(0);
            }
            changed = true;
        }
        for (auto& r : runs)
            if (r.status == "running" && r.id != now.id) changed = wf::readRun(r.id, r) || changed;
    }
    // One that is over can be taken on, from here or from a shell.
    if (!now.id.empty() && (t - polled_ > (now.live() ? 0.1 : 0.5) || t == 0)) {
        polled_ = t;
        if (now.poll()) {
            changed = true;
            if (run >= 0) runs[(size_t)run] = now.info;
        }
    }
    return changed;
}

void View::pick(int index) {
    run = std::max(-1, std::min(index, (int)runs.size() - 1));
    item = -1;
    scroll = 0;
    planned.clear();
    comparing = false;
    before.clear();
    if (run < 0) now.clear();
    else now.open(runs[(size_t)run].id);
    drawn();
    if (!def) return;
    // Look at what matters: where it failed, or waits, or works.
    for (const Look want : {Look::Wait, Look::Fail, Look::Running}) {
        std::string found;
        wf::visitSteps(*def, [&](const wf::Step& s, const std::string& p, int) {
            if (now.look(p) == want && (!s.isGroup() || found.empty())) found = p;
        });
        if (!found.empty() && (want != Look::Fail || now.info.status != "succeeded")) {
            selected = found;
            return;
        }
    }
    if (selected != kIn && selected != kOut && !step(selected)) selected = kIn;
}

void View::followNext() {
    follow = true;
    followFrom_ = wf::nowSeconds() - 1;
    selected = kIn;
}

void View::watch() {
    selected = kIn;
    polled_ = 0;
}

void View::compare() {
    comparing = !comparing && run >= 0 && run + 1 < (int)runs.size();
    if (comparing) before.open(runs[(size_t)run + 1].id);
    else before.clear();
}

const wf::Step* View::step(const std::string& want) const {
    const wf::Step* out = nullptr;
    if (def) wf::visitSteps(*def, [&](const wf::Step& s, const std::string& p, int) { if (p == want) out = &s; });
    return out;
}

std::vector<std::string> View::order() const {
    std::vector<std::string> out{kIn};
    if (def) wf::visitSteps(*def, [&](const wf::Step&, const std::string& p, int) { out.push_back(p); });
    out.push_back(kOut);
    return out;
}

std::vector<std::pair<std::string, std::string>> View::members() const {
    std::vector<std::pair<std::string, std::string>> out;
    auto add = [&](const char* kind, std::string name) {
        if (name.empty() || name.find("${") != std::string::npos) return;
        const std::pair<std::string, std::string> m{kind, name};
        if (std::find(out.begin(), out.end(), m) == out.end()) out.push_back(m);
    };
    if (def)
        wf::visitSteps(*def, [&](const wf::Step& s, const std::string&, int) {
            if (s.verb == wf::Verb::Agent) add("agent", s.target);
            else if (s.verb == wf::Verb::Tool) add("tool", s.target);
            else if (s.verb == wf::Verb::Workflow) add("workflow", s.target);
            else if (s.verb == wf::Verb::Relic) add("relic", s.target.substr(0, s.target.find('.')));
            else if (s.verb == wf::Verb::Feed) add("feed", s.target);
        });
    return out;
}

// ── The form ──

static Json::Value typed(const Field& f) {
    const std::string t = wf::trimmed(f.text);
    if (t.empty()) return Json::Value();
    const std::string type = f.schema["type"].asString();
    if (type == "array" || type == "object") {
        Json::Value v;
        if ((t[0] == '[' || t[0] == '{') && wf::readJson(t, v)) return v;
        if (type == "array") {  // a, b, c
            Json::Value list(Json::arrayValue);
            for (size_t from = 0; from <= t.size();) {
                const size_t at = std::min(t.find(',', from), t.size());
                const std::string one = wf::trimmed(t.substr(from, at - from));
                if (!one.empty()) list.append(one);
                from = at + 1;
            }
            return list;
        }
    }
    return f.text;
}

Json::Value Form::values() const {
    Json::Value v(Json::objectValue);
    for (const auto& f : fields)
        if (const Json::Value x = typed(f); !x.isNull()) v[f.name] = x;
    return v;
}

void Form::check() {
    for (auto& f : fields) {
        f.error.clear();
        Json::Value one, schema;
        if (const Json::Value x = typed(f); !x.isNull()) one[f.name] = x;
        else one = Json::Value(Json::objectValue);
        schema["type"] = "object";
        schema["properties"][f.name] = f.schema;
        if (f.required) schema["required"].append(f.name);
        const auto bad = wf::check(wf::fit(one, schema), schema);
        if (!bad.empty()) f.error = bad[0].why;
    }
}

bool Form::valid() const {
    return std::all_of(fields.begin(), fields.end(), [](const Field& f) { return f.error.empty(); });
}

static std::string asText(const Json::Value& v) { return v.isString() ? v.asString() : v.isNull() ? "" : wf::toJson(v); }

static std::vector<Field> fieldsOf(const Json::Value& schema, const Json::Value& last) {
    std::vector<Field> out;
    for (const auto& n : wf::propertyOrder(schema)) {
        Field f;
        f.name = n;
        f.schema = schema["properties"][n];
        f.required = wf::isRequired(schema, n);
        f.about = f.schema["description"].asString();
        f.type = wf::typeText(f.schema);
        if (const size_t eq = f.type.find(" = "); eq != std::string::npos) f.type = f.type.substr(0, eq);
        for (const auto& e : f.schema["enum"]) f.choices.push_back(asText(e));
        if (f.schema["type"] == "boolean") f.choices = {"true", "false"};
        f.text = asText(last.isMember(n) ? last[n] : f.schema["default"]);
        out.push_back(std::move(f));
    }
    return out;
}

void View::openRunForm(double t) {
    if (!file) return;
    form = Form();
    form.open = true;
    form.openedAt = t;
    form.title = "Run " + file->name;
    Json::Value last(Json::objectValue);
    if (run >= 0 && now.info.meta["input"].isObject()) last = now.info.meta["input"];
    else if (!runs.empty() && runs[0].meta["input"].isObject()) last = runs[0].meta["input"];
    Json::Value schema = file->input;
    if (file->older) {  // what its steps read is all it says about its inputs
        wf::visitSteps(*file, [&](const wf::Step& s, const std::string&, int) {
            wf::readingsOf(s, [&](const wf::Reading& r) {
                const std::string k = r.ref.name == "input" ? r.ref.path.substr(0, r.ref.path.find('.')) : "";
                if (!k.empty() && !schema["properties"].isMember(k)) {
                    schema["properties"][k]["type"] = "string";
                    if (schema["order"].isArray()) schema["order"].append(k);
                }
            });
        });
    }
    form.fields = fieldsOf(schema, last);
    form.check();
    form.at = (int)form.fields.size();
    for (size_t i = 0; i < form.fields.size(); ++i)
        if (!form.fields[i].error.empty()) { form.at = (int)i; break; }
    if (form.at < (int)form.fields.size()) form.cursor = form.fields[(size_t)form.at].text.size();
}

void View::openAnswerForm(double t) {
    const Json::Value& w = now.info.meta["waiting"];
    if (!w.isObject()) return;
    form = Form();
    form.open = true;
    form.openedAt = t;
    form.what = Form::For::Answer;
    form.title = w["ask"].asString();
    const std::string key = w["step"].asString();
    if (auto it = now.steps.find(key); it != now.steps.end()) form.show = it->second.given["show"].asString();
    const wf::Step* s = nullptr;
    for (const auto& [p, ks] : now.keys)
        if (std::find(ks.begin(), ks.end(), key) != ks.end()) s = step(p);
    if (s && s->returns.isObject()) {
        form.fields = fieldsOf(s->returns, Json::Value(Json::objectValue));
    } else {
        Field f;
        f.name = "answer";
        f.required = true;
        f.schema["type"] = "string";
        for (const auto& o : w["options"]) { f.choices.push_back(o.asString()); f.schema["enum"].append(o); }
        if (!f.choices.empty()) f.text = f.choices[0];
        form.fields = {f};
    }
    form.check();
}

// ── Words ──

std::string ago(double at) {
    const double s = wf::nowSeconds() - at;
    char b[32];
    if (s < 60) return "now";
    if (s < 3600) std::snprintf(b, sizeof b, "%dm", (int)(s / 60));
    else if (s < 86400) std::snprintf(b, sizeof b, "%dh", (int)(s / 3600));
    else if (s < 86400 * 14) std::snprintf(b, sizeof b, "%dd", (int)(s / 86400));
    else {
        const std::time_t t = (std::time_t)at;
        std::tm tm{};
        localtime_r(&t, &tm);
        std::strftime(b, sizeof b, "%d %b", &tm);
    }
    return b;
}

std::string spent(const wf::RunInfo& r) {
    std::string out;
    char b[48];
    if (r.tokens >= 10000) std::snprintf(b, sizeof b, "%.0fk tokens", (double)r.tokens / 1000);
    else if (r.tokens >= 1000) std::snprintf(b, sizeof b, "%.1fk tokens", (double)r.tokens / 1000);
    else std::snprintf(b, sizeof b, "%lld tokens", r.tokens);
    if (r.tokens) out = b;
    if (r.cost > 0) {
        std::snprintf(b, sizeof b, r.cost < 0.01 ? "$%.4f" : "$%.2f", r.cost);
        out += (out.empty() ? "" : "  ") + std::string(b);
    }
    return out;
}

std::string prettyValue(const Json::Value& raw) {
    const Json::Value v = wf::plain(raw);
    if (v.isNull()) return "";
    if (v.isString()) return v.asString();
    if (!v.isObject() && !v.isArray()) return wf::toText(v);
    std::string out;
    if (v.isObject())
        for (const auto& k : v.getMemberNames()) out += wf::writeYaml(k, v[k]);
    else
        for (const auto& e : v) out += e.isObject() || e.isArray() ? "- " + wf::trimmed(wf::toJson(e)) + "\n" : "- " + wf::toText(e) + "\n";
    while (!out.empty() && out.back() == '\n') out.pop_back();
    return out;
}

}  // namespace leviathan::ui::flow
