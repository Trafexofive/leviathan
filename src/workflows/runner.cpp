#include "runner.hpp"

#include <glob.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>

#include "expr.hpp"
#include "plan.hpp"
#include "text.hpp"
#include "types.hpp"
#include "value.hpp"
#include "writer.hpp"

extern char** environ;

namespace leviathan::workflows {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

// ── Stop ──

void Stop::trip(const std::string& why) {
    std::lock_guard<std::mutex> g(mu_);
    if (tripped_) return;
    why_ = why;
    tripped_ = true;
}

void Stop::limitTime(long long ms, const std::string& why) {
    if (ms <= 0) return;
    std::lock_guard<std::mutex> g(mu_);
    deadline_ = Clock::now() + std::chrono::milliseconds(ms);
    lateWhy_ = why;
}

bool Stop::ownStop() const {
    if (tripped_) return true;
    std::lock_guard<std::mutex> g(mu_);
    return deadline_ != Clock::time_point{} && Clock::now() >= deadline_;
}

bool Stop::stopped() const { return ownStop() || (up_ && up_->stopped()); }

std::string Stop::why() const {
    if (ownStop()) {
        std::lock_guard<std::mutex> g(mu_);
        return tripped_ ? why_ : lateWhy_;
    }
    return up_ ? up_->why() : "";
}

void Stop::sleep(long long ms) const {
    const auto end = Clock::now() + std::chrono::milliseconds(ms);
    while (Clock::now() < end && !stopped())
        std::this_thread::sleep_for(std::min<Clock::duration>(std::chrono::milliseconds(50), end - Clock::now()));
}

void Stop::use(long long tokens, double cost) {
    std::string over;
    {
        std::lock_guard<std::mutex> g(mu_);
        tokens_ += tokens;
        cost_ += cost;
        char buf[120];
        if (limits_.tokens && tokens_ >= limits_.tokens) {
            std::snprintf(buf, sizeof buf, "spent its tokens: %lld of %lld", (long long)tokens_, limits_.tokens);
            over = buf;
        } else if (limits_.cost > 0 && cost_ >= limits_.cost) {
            std::snprintf(buf, sizeof buf, "spent its money: $%.4f of $%.4f", cost_, limits_.cost);
            over = buf;
        }
    }
    if (!over.empty()) trip(over);
    if (up_) up_->use(tokens, cost);
}

long long Stop::tokensLeft() const {
    const long long above = up_ ? up_->tokensLeft() : 0;
    std::lock_guard<std::mutex> g(mu_);
    if (!limits_.tokens) return above;
    const long long mine = std::max(1ll, limits_.tokens - tokens_);
    return above ? std::min(above, mine) : mine;
}

long long Stop::msLeft() const {
    const long long above = up_ ? up_->msLeft() : 0;
    std::lock_guard<std::mutex> g(mu_);
    if (deadline_ == Clock::time_point{}) return above;
    const long long mine = std::max<long long>(1, std::chrono::duration_cast<std::chrono::milliseconds>(deadline_ - Clock::now()).count());
    return above ? std::min(above, mine) : mine;
}

const char* kindName(Event::Kind k) {
    switch (k) {
        case Event::Kind::Start: return "start";
        case Event::Kind::Sent: return "sent";
        case Event::Kind::Say: return "say";
        case Event::Kind::Round: return "round";
        case Event::Kind::Retry: return "retry";
        case Event::Kind::Ok: return "ok";
        case Event::Kind::Fail: return "fail";
        case Event::Kind::Skip: return "skip";
        case Event::Kind::Reuse: return "reuse";
        case Event::Kind::Wait: return "wait";
        case Event::Kind::Undone: return "undone";
        case Event::Kind::Note: return "note";
        case Event::Kind::Run: return "run";
    }
    return "?";
}

Json::Value RunResult::toJson() const {
    Json::Value j;
    j["run"] = id;
    j["workflow"] = workflow;
    j["status"] = status;
    j["success"] = ok();
    j["ms"] = (Json::Int64)ms;
    j["output"] = output;
    if (!error.empty()) j["error"] = error;
    if (!errorStep.empty()) j["failed_step"] = errorStep;
    if (!waitingFor.empty()) {
        j["waiting_for"] = waitingFor;
        j["waiting_step"] = waitingKey;
        if (!waitingOptions.empty()) j["options"] = waitingOptions;
    }
    if (tokens) j["tokens"] = (Json::Int64)tokens;
    if (cost > 0) j["cost"] = cost;
    for (const auto& n : notes) j["notes"].append(n);
    return j;
}

namespace {

// ── Names in scope ──

struct Frame {
    std::shared_ptr<Frame> up;
    // Holds `round`, `attempt` or `error` only; steps inside answer to the
    // frame below it, so they are seen after the loop too.
    bool overlay = false;
    std::map<std::string, Json::Value> names;
};
using FramePtr = std::shared_ptr<Frame>;

enum class Outcome { Ok, Failed, Skipped, Returned, Stopped, Waiting };

struct Done {
    Outcome o = Outcome::Ok;
    Json::Value record;
    std::string error, step;  // what went wrong, and where
    bool fresh = false;       // something in it really ran: what follows may not be reused
    bool final = false;
    static Done failed(const std::string& why, const std::string& step) {
        Done d;
        d.o = Outcome::Failed;
        d.error = why;
        d.step = step;
        d.fresh = true;
        return d;
    }
};

struct Undo {
    const Step* step;
    FramePtr frame;
    std::string key, path;
};

// ── Older files read values as they were pasted: whole results, null as "null" ──

std::string olderText(const std::string& s, const Lookup& names) {
    std::string out;
    for (const auto& p : Template::compile(s)->parts()) {
        if (!p.expr) { out += p.text; continue; }
        const auto& refs = p.expr->refs();
        Json::Value v;
        if (refs.size() == 1 && p.source == "${" + refs[0].name + "}" && !names(refs[0].name, v)) {
            out += p.source;
            continue;
        }
        v = plain(p.expr->eval(names));
        out += v.isNull() ? "null" : toText(v);
    }
    return out;
}

Json::Value olderValue(const Json::Value& v, const Lookup& names) {
    if (v.isString()) {
        const auto t = Template::compile(v.asString());
        if (t->single()) {
            const Json::Value got = plain(t->parts()[0].expr->eval(names));
            if (!got.isNull() && !got.isString()) return got;
        }
        const std::string s = olderText(v.asString(), names);
        Json::Value parsed;
        if (!s.empty() && (s[0] == '{' || s[0] == '[') && readJson(s, parsed)) return parsed;
        return s;
    }
    if (v.isObject()) {
        Json::Value out(Json::objectValue);
        for (const auto& k : v.getMemberNames()) out[k] = olderValue(v[k], names);
        return out;
    }
    if (v.isArray()) {
        Json::Value out(Json::arrayValue);
        for (const auto& e : v) out.append(olderValue(e, names));
        return out;
    }
    return v;
}

std::string shorten(const std::string& s, size_t n) {
    const std::string t = trimmed(s);
    const std::string line = t.substr(0, t.find('\n'));
    return line.size() <= n ? line : line.substr(0, n - 1) + "…";
}

// ── A run ──

class Run {
   public:
    Run(DefinitionPtr def, Host& host, const RunOptions& opt) : def_(std::move(def)), d_(*def_), host_(host), opt_(opt) {}

    RunResult go() {
        begin_ = Clock::now();
        res_.workflow = d_.name;
        if (!d_.valid()) return refuse("the file does not load:\n" + d_.problemText());
        if (opt_.depth > 8) return refuse("workflows call each other 8 deep. One of them calls itself without an end");
        visitSteps(d_, [&](const Step& s, const std::string&, int) {
            known_.insert(s.id);
            if (!s.alias.empty()) known_.insert(s.alias);
        });
        for (const auto& [k, _] : opt_.models)
            if (!d_.models.count(k)) return refuse("--model " + k + ": the workflow has no model called `" + k + "`");

        RunInfo before;
        if (!opt_.resume.empty()) {
            if (!readRun(opt_.resume, before)) return refuse("there is no run " + opt_.resume);
            log_ = RunLog::open(opt_.resume);
            res_.input = before.meta["input"];
            trigger_ = before.meta["trigger"];
            recall();
        } else {
            res_.input = opt_.input.isNull() ? Json::Value(Json::objectValue) : opt_.input;
            trigger_ = opt_.trigger;
        }
        if (const std::string bad = takeInput(); !bad.empty()) return refuse(bad);
        if (!opt_.test)
            for (const auto& m : host_.missing(d_)) return refuse(m);
        if (opt_.keep && !opt_.test && !log_) log_ = RunLog::create(d_.name);
        if (log_) {
            std::error_code ec;
            fs::remove(log_->dir() + "/stop", ec);
            res_.id = log_->id();
            // The file as it is now. A later edit must not change what this run was.
            if (!fs::exists(log_->dir() + "/workflow.yml", ec)) fs::copy_file(d_.path, log_->dir() + "/workflow.yml", ec);
        }
        if (const std::string bad = takeSecrets(); !bad.empty()) return refuse(bad);

        started_ = before.started > 0 ? before.started : nowSeconds();
        run_["id"] = res_.id;
        run_["dir"] = log_ ? log_->dir() : "";
        run_["here"] = fs::path(d_.path).parent_path().string();
        run_["workflow"] = d_.name;
        run_["date"] = isoTime(started_).substr(0, 10);
        run_["time"] = isoTime(started_);
        run_["started_by"] = opt_.startedBy;
        env_ = Json::Value(Json::objectValue);
        for (char** e = environ; *e; ++e) {
            const std::string kv = *e;
            if (const size_t eq = kv.find('='); eq != std::string::npos) env_[kv.substr(0, eq)] = kv.substr(eq + 1);
        }
        state_ = opt_.test ? opt_.test->state : loadState(d_.name);
        if (!state_.isObject()) state_ = Json::Value(Json::objectValue);

        top_ = std::make_shared<Stop>(opt_.under);
        if (d_.limits.timeMs) top_->limitTime(d_.limits.timeMs, "took longer than its limit of " + formatDuration((double)d_.limits.timeMs));
        top_->limitUse(d_.limits);
        frame_ = std::make_shared<Frame>();
        for (const auto& [k, v] : d_.vars) vars_[k] = resolve(v, names(frame_));

        save("running");
        tell({Event::Kind::Run, res_.id, "", nullptr, "running", 0, {}});
        std::atomic<bool> over{false};
        std::thread watch;
        if (!opt_.test)
            watch = std::thread([&] {
                int n = 0;
                while (!over) {
                    if (opt_.cancelled && opt_.cancelled()) top_->trip("stopped");
                    if (log_ && ++n % 10 == 0 && ::access((log_->dir() + "/stop").c_str(), F_OK) == 0) top_->trip("stopped");
                    std::this_thread::sleep_for(std::chrono::milliseconds(30));
                }
            });
        std::unique_ptr<Lock> held;
        Done end = underLock(held);
        over = true;
        if (watch.joinable()) watch.join();
        finish(end);
        return res_;
    }

   private:
    DefinitionPtr def_;
    const Definition& d_;
    Host& host_;
    const RunOptions& opt_;
    std::shared_ptr<RunLog> log_;
    StopPtr top_;
    FramePtr frame_;
    RunResult res_;
    Clock::time_point begin_;
    double started_ = 0;
    std::set<std::string> known_;
    Json::Value run_, env_, state_, trigger_, secrets_{Json::objectValue}, vars_{Json::objectValue}, remember_{Json::objectValue};
    std::mutex mu_;    // frames, lists, remember_
    std::mutex tell_;
    std::map<std::string, Json::Value> prior_;      // key -> its line in the run taken on
    std::map<std::string, double> askedAt_;
    std::map<std::string, std::string> childRuns_;
    std::map<std::string, int> ran_, skipped_, failed_, mocked_;
    std::vector<std::string> order_;
    std::string lockKey_;

    RunResult refuse(const std::string& why) {
        res_.status = "failed";
        res_.error = why;
        if (log_) save("failed");
        return res_;
    }

    std::string takeInput() {
        if (d_.input.isObject()) {
            Json::Value in = fit(res_.input, d_.input);
            if (!d_.older)
                for (const auto& k : in.isObject() ? in.getMemberNames() : std::vector<std::string>{})
                    if (d_.input["properties"].isObject() && !d_.input["properties"].isMember(k)) {
                        const std::string near = nearest(k, d_.input["properties"].getMemberNames());
                        return "there is no input `" + k + "`" + (near.empty() ? "" : ", did you mean `" + near + "`?");
                    }
            const auto wrong = check(in, d_.input, "input", !opt_.test);
            if (!wrong.empty()) return describe(wrong);
            res_.input = in;
        } else if (!d_.older && !res_.input.empty()) {
            return "the workflow takes no input, and got `" + res_.input.getMemberNames()[0] + "`";
        }
        return "";
    }

    std::string takeSecrets() {
        if (opt_.test) {
            for (const auto& s : d_.secrets) secrets_[s.name] = "secret";
            return "";
        }
        for (const auto& s : d_.secrets) {
            std::string v;
            if (!s.command.empty()) {
                FILE* p = ::popen(s.command.c_str(), "r");
                char buf[512];
                while (p && ::fgets(buf, sizeof buf, p)) v += buf;
                if (!p || ::pclose(p) != 0) return "secret " + s.name + ": its command failed";
            } else if (!s.file.empty()) {
                std::ifstream f(s.file);
                v.assign(std::istreambuf_iterator<char>(f), {});
            } else if (const char* e = std::getenv((s.env.empty() ? s.name : s.env).c_str())) {
                v = e;
            }
            v = trimmed(v);
            if (v.empty()) return "secret " + s.name + " is not set";
            secrets_[s.name] = v;
            if (log_) log_->mask(v);
        }
        return "";
    }

    // ── Telling ──

    void tell(Event e) {
        if (log_ && e.kind != Event::Kind::Say && e.kind != Event::Kind::Run) {
            Json::Value v;
            v["t"] = kindName(e.kind);
            v["key"] = e.key;
            v["path"] = e.path;
            if (e.step) { v["step"] = e.step->id; v["verb"] = e.step->kind(); }
            v["at"] = nowSeconds();
            if (e.ms > 0) v["ms"] = e.ms;
            if (!e.text.empty()) v["text"] = e.text;
            if (!e.record.isNull()) v["record"] = e.record;
            log_->line(v);
        }
        if (opt_.onEvent) {
            std::lock_guard<std::mutex> g(tell_);
            opt_.onEvent(e);
        }
    }

    // What the step was given, as it went out.
    void sent(const Call& c, const Step& s, const std::string& key, const std::string& path) {
        Json::Value v(Json::objectValue);
        auto put = [&](const char* k, const std::string& t) { if (!t.empty()) v[k] = t; };
        put("to", c.target);
        put("text", c.text);
        put("system", c.system);
        put("show", c.show);
        put("cwd", c.cwd);
        put("stdin", c.stdinText);
        put("model", c.model);
        if (!c.with.isNull() && !(c.with.isObject() && c.with.empty())) v["with"] = c.with;
        if (c.env.isObject() && !c.env.empty()) v["env"] = c.env;
        for (const auto& o : c.options) v["options"].append(o);
        for (const auto& f : c.files) v["files"].append(f);
        tell({Event::Kind::Sent, key, path, &s, "", 0, v});
    }

    void note(const std::string& text) {
        {
            std::lock_guard<std::mutex> g(mu_);
            res_.notes.push_back(text);
        }
        tell({Event::Kind::Note, "", "", nullptr, text, 0, {}});
    }

    void save(const std::string& status) {
        if (!log_) return;
        Json::Value v;
        v["id"] = res_.id;
        v["workflow"] = d_.name;
        v["path"] = d_.path;
        v["status"] = status;
        v["input"] = res_.input;
        v["started"] = started_;
        v["started_by"] = opt_.startedBy;
        v["pid"] = (int)::getpid();
        v["pid_birth"] = (Json::Int64)processBirth(::getpid());
        v["ms"] = (Json::Int64)res_.ms;
        v["tokens"] = (Json::Int64)res_.tokens;
        v["cost"] = res_.cost;
        if (!lockKey_.empty()) v["lock"] = lockKey_;
        if (!trigger_.isNull()) v["trigger"] = trigger_;
        if (!res_.error.empty()) v["error"] = res_.error;
        if (!res_.errorStep.empty()) v["error_step"] = res_.errorStep;
        if (!res_.output.isNull()) v["output"] = res_.output;
        for (const auto& [k, m] : opt_.models) v["models"][k] = m;
        if (!res_.waitingKey.empty()) {
            v["waiting"]["step"] = res_.waitingKey;
            v["waiting"]["ask"] = res_.waitingFor;
            v["waiting"]["options"] = res_.waitingOptions;
        }
        log_->meta(v);
    }

    void recall() {
        std::set<std::string> open;
        for (const auto& l : readLines(opt_.resume)) {
            const std::string t = l["t"].asString(), key = l["key"].asString();
            if (t == "start") open.insert(key);
            if (t == "ok" || t == "fail" || t == "skip") open.erase(key);
            if (t == "ok" || t == "reuse") prior_[key] = l;
            if (t == "fail" || t == "undone") prior_.erase(key);
            if (t == "wait") {
                if (!askedAt_.count(key)) askedAt_[key] = l["at"].asDouble();
                if (l["record"].isMember("run")) childRuns_[key] = l["record"]["run"].asString();
            }
        }
        stopLeftovers(opt_.resume, {open.begin(), open.end()});
        if (opt_.from.empty()) return;
        for (auto it = prior_.begin(); it != prior_.end();) {
            const std::string p = "/" + it->second["path"].asString() + "/";
            it = p.find("/" + opt_.from + "/") != std::string::npos ? prior_.erase(it) : std::next(it);
        }
    }

    // ── Names ──

    Lookup names(FramePtr f) {
        return [this, f](const std::string& n, Json::Value& out) {
            std::lock_guard<std::mutex> g(mu_);
            for (Frame* x = f.get(); x; x = x->up.get()) {
                auto it = x->names.find(n);
                if (it != x->names.end()) {
                    out = it->second;
                    return true;
                }
            }
            if (n == "input") out = res_.input;
            else if (n == "vars") out = vars_;
            else if (n == "run") out = run_;
            else if (n == "env") out = env_;
            else if (n == "state") out = state_;
            else if (n == "secrets") out = secrets_;
            else if (n == "trigger") out = trigger_;
            else if (n == "attempt") out = 1;
            else if (n == "steps") {
                out = Json::Value(Json::objectValue);
                for (Frame* x = f.get(); x; x = x->up.get())
                    for (const auto& [k, v] : x->names)
                        if (known_.count(k) && !out.isMember(k)) out[k] = v;
            } else {
                out = Json::Value();
                return known_.count(n) > 0;  // a step that has not run reads as null
            }
            return true;
        };
    }

    void setStep(const Step& s, const FramePtr& f, const Json::Value& record) {
        std::lock_guard<std::mutex> g(mu_);
        Frame* x = f.get();
        while (x->overlay && x->up) x = x->up.get();
        x->names[s.id] = record;
        if (!s.alias.empty()) x->names[s.alias] = record;
    }

    static FramePtr overlay(const FramePtr& up, const std::string& name, Json::Value v) {
        auto f = std::make_shared<Frame>();
        f->up = up;
        f->overlay = true;
        f->names[name] = std::move(v);
        return f;
    }

    bool holds(const std::string& cond, const FramePtr& f, std::string& problem) {
        std::vector<std::string> problems;
        const bool r = truthy(Expr::compile(exprText(cond))->eval(names(f), &problems));
        if (!problems.empty() && !d_.older) problem = "`" + trimmed(cond) + "`: " + problems[0];
        return r;
    }

    // ── The whole ──

    Done underLock(std::unique_ptr<Lock>& held) {
        if (!d_.lockKey.empty() && !opt_.test) {
            const std::string key = "run-" + Template::compile(d_.lockKey)->text(names(frame_));
            bool asked = false;
            lockKey_ = key;
            save("running");
            held = Lock::take(key, [&] {
                if (d_.whenBusy == "skip") return false;
                if (!asked) {
                    asked = true;
                    if (d_.whenBusy == "cancel") {
                        for (const auto& r : listRuns("", 50))
                            if (r.status == "running" && r.id != res_.id && r.meta["lock"] == key) requestStop(r.id);
                    } else {
                        note("waits for another run that holds `" + key.substr(4) + "`");
                    }
                }
                return !top_->stopped();
            });
            if (!held) {
                if (top_->stopped()) return stoppedAt("");
                Done d;
                d.o = Outcome::Skipped;
                d.error = "another run holds `" + key.substr(4) + "`";
                return d;
            }
        }
        std::vector<Undo> undos;
        Done end = block(d_.steps, frame_, "", "", top_, true, 0, undos);
        if (end.o == Outcome::Stopped && top_->ownStop() && top_->why() != "stopped") {
            end.o = Outcome::Failed;  // its own limits, not a person
            end.error = top_->why();
        }
        if (end.o == Outcome::Waiting) return end;
        if (end.o == Outcome::Failed && !d_.onCatch.empty()) end = caught(d_.onCatch, end, frame_, "catch/", "catch/", calm());
        if (!d_.onFinally.empty()) end = cleaned(d_.onFinally, end, frame_, "finally/", "finally/");
        return end;
    }

    // A stop that only its own clock can trip, for cleanup.
    StopPtr calm() {
        auto s = std::make_shared<Stop>();
        s->limitTime(10 * 60 * 1000, "cleanup took longer than 10m");
        return s;
    }

    void finish(Done& end) {
        res_.ms = std::chrono::duration<double, std::milli>(Clock::now() - begin_).count();
        res_.tokens = top_->tokens();
        res_.cost = top_->cost();
        for (const auto& id : order_) {
            if (ran_[id]) res_.ran.push_back(id);
            else res_.skipped.push_back(id);
            if (failed_[id]) res_.failed.push_back(id);
        }
        switch (end.o) {
            case Outcome::Waiting: res_.status = "waiting"; break;
            case Outcome::Stopped: res_.status = "cancelled"; break;
            case Outcome::Failed: res_.status = "failed"; break;
            case Outcome::Skipped: res_.status = "skipped"; break;
            default: res_.status = "succeeded";
        }
        res_.error = end.error;
        res_.errorStep = end.step;
        res_.steps = Json::Value(Json::objectValue);
        {
            std::lock_guard<std::mutex> g(mu_);
            for (const auto& [k, v] : frame_->names) res_.steps[k] = v;
        }
        if (res_.status == "succeeded") {
            if (end.o == Outcome::Returned) {
                res_.output = plain(end.record);
            } else if (!d_.output.empty()) {
                res_.output = Json::Value(Json::objectValue);
                for (const auto& [k, v] : d_.output) {
                    std::vector<std::string> problems;
                    res_.output[k] = plain(resolve(v, names(frame_), &problems));
                    for (const auto& p : problems) note("output " + k + ": " + p);
                }
            } else if (!d_.older) {
                res_.output = plain(end.record);
            }
            if (d_.outputSchema.isObject() && res_.output.isObject() && (!d_.older || end.o == Outcome::Returned)) {
                res_.output = fit(res_.output, d_.outputSchema);
                if (const auto wrong = check(res_.output, d_.outputSchema, "output"); !wrong.empty()) {
                    if (d_.older) {
                        note(describe(wrong));
                    } else {
                        res_.status = "failed";
                        res_.error = describe(wrong);
                    }
                }
            }
        }
        if (res_.status == "succeeded" && !opt_.test && !remember_.empty()) saveState(d_.name, remember_);
        save(res_.status);
        tell({Event::Kind::Run, "", "", nullptr, res_.status, res_.ms, res_.output});
        if (!opt_.test && log_ && opt_.depth == 0) pruneRuns();
    }

    // ── Blocks ──

    Done stoppedAt(const std::string& step) {
        Done d;
        d.o = Outcome::Stopped;
        d.error = top_->stopped() ? top_->why() : "stopped";
        d.step = step;
        d.fresh = true;
        return d;
    }

    Done block(const Block& b, const FramePtr& f, const std::string& key, const std::string& path, const StopPtr& up,
               bool reuse, int atOnce, std::vector<Undo>& outer) {
        const int n = (int)b.steps.size();
        const auto waits = waitsOf(b);
        const bool race = b.mode == Block::Mode::Race;
        int cap = atOnce > 0 ? atOnce : d_.limits.atOnce > 0 ? d_.limits.atOnce : 16;
        if (opt_.test) cap = 1;  // tests read mocks in order
        auto here = std::make_shared<Stop>(up);
        std::vector<Done> done((size_t)n);
        std::vector<int> state((size_t)n, 0);  // 0 waits, 1 runs, 2 over
        std::vector<Undo> undos;
        std::vector<std::thread> threads;
        std::mutex m;
        std::condition_variable cv;
        int running = 0, winner = -1, bad = -1, returned = -1;

        auto over = [&](int i, Done r) {  // m is held
            done[(size_t)i] = std::move(r);
            state[(size_t)i] = 2;
            const Outcome o = done[(size_t)i].o;
            if (race) {
                if (o == Outcome::Ok && winner < 0) {
                    winner = i;
                    here->trip("`" + b.steps[(size_t)i].id + "` was first");
                }
            } else if (o == Outcome::Failed && !b.lenient && bad < 0) {
                bad = i;
                here->trip("`" + b.steps[(size_t)i].id + "` failed");
            }
            if (o == Outcome::Returned && returned < 0) {
                returned = i;
                here->trip("the run returned");
            }
        };
        auto work = [&](int i, bool again) {
            std::vector<Undo> mine;
            Done r = step(b.steps[(size_t)i], f, key, path, here, again, mine);
            std::lock_guard<std::mutex> g(m);
            undos.insert(undos.end(), mine.begin(), mine.end());
            over(i, std::move(r));
            --running;
            cv.notify_all();
        };

        std::unique_lock<std::mutex> g(m);
        while (true) {
            std::vector<int> ready;
            const bool halted = winner >= 0 || bad >= 0 || returned >= 0 || here->stopped();
            if (!halted)
                for (int i = 0; i < n && running + (int)ready.size() < cap; ++i) {
                    if (state[(size_t)i]) continue;
                    bool go = true, skip = false;
                    for (int j : waits[(size_t)i].on) {
                        go = go && state[(size_t)j] == 2 && done[(size_t)j].o != Outcome::Waiting;
                        if (go && done[(size_t)j].o == Outcome::Skipped && waits[(size_t)i].demanded.count(j)) skip = true;
                    }
                    if (!go) continue;
                    if (skip && b.steps[(size_t)i].when.empty()) {
                        g.unlock();
                        Done r = skipStep(b.steps[(size_t)i], f, key, path, "a step it needs was skipped");
                        g.lock();
                        over(i, std::move(r));
                        i = -1;  // others may be free now
                        ready.clear();
                        continue;
                    }
                    ready.push_back(i);
                }
            if (ready.empty() && running == 0) break;
            auto fresh = [&](int i) {
                for (int j : waits[(size_t)i].on)
                    if (done[(size_t)j].fresh) return true;
                return false;
            };
            if (ready.size() == 1 && running == 0) {  // one thing to do: do it here
                const int i = ready[0];
                const bool again = reuse && !fresh(i);
                state[(size_t)i] = 1;
                ++running;
                g.unlock();
                work(i, again);
                g.lock();
                continue;
            }
            for (int i : ready) {
                const bool again = reuse && !fresh(i);
                state[(size_t)i] = 1;
                ++running;
                threads.emplace_back([&, i, again] { work(i, again); });
            }
            cv.wait_for(g, std::chrono::milliseconds(200));
        }
        g.unlock();
        for (auto& t : threads) t.join();

        Done out;
        Json::Value values(Json::objectValue), last;
        Json::Value& rec = out.record;
        rec = Json::Value(Json::objectValue);
        rec[kRecord] = true;
        int waiting = -1;
        for (int i = 0; i < n; ++i) {
            const Step& s = b.steps[(size_t)i];
            const Done& r = done[(size_t)i];
            out.fresh = out.fresh || r.fresh;
            if (r.o == Outcome::Waiting) waiting = i;
            if (state[(size_t)i] != 2) continue;
            rec[s.id] = r.record;
            values[s.id] = r.record;
            if (r.o == Outcome::Ok) last = r.record;
            // What is inside a group can be read through it.
            if (s.isGroup() && !s.loops() && isRecord(r.record))
                for (const auto& k : r.record.getMemberNames())
                    if (known_.count(k) && !rec.isMember(k)) rec[k] = r.record[k];
        }
        if (returned >= 0) {
            out.o = Outcome::Returned;
            out.record = done[(size_t)returned].record;
            return out;
        }
        auto fail = [&](const std::string& why, const std::string& at) {
            out.o = Outcome::Failed;
            out.error = why;
            out.step = at;
            takeBack(undos);
        };
        if (race) {
            if (winner >= 0) {
                rec["winner"] = b.steps[(size_t)winner].id;
                rec["value"] = plain(done[(size_t)winner].record);
            } else if (!up->stopped() && waiting < 0) {
                std::string why;
                for (int i = 0; i < n; ++i)
                    if (done[(size_t)i].o == Outcome::Failed) why += (why.empty() ? "" : "; ") + b.steps[(size_t)i].id + ": " + shorten(done[(size_t)i].error, 120);
                fail("nobody won: " + why, b.steps[0].id);
                return out;
            }
        } else {
            rec["value"] = plain(b.mode == Block::Mode::Parallel ? values : last);
        }
        if (bad >= 0) {
            out.final = false;
            fail(done[(size_t)bad].error, done[(size_t)bad].step);
            return out;
        }
        if (up->stopped() && winner < 0) {
            const bool all = std::all_of(state.begin(), state.end(), [](int s) { return s == 2; }) &&
                             std::none_of(done.begin(), done.end(), [](const Done& r) { return r.o == Outcome::Stopped; });
            if (!all) {
                Done r = stoppedAt("");
                r.record = rec;
                r.error = up->why();
                takeBack(undos);
                return r;
            }
        }
        if (waiting >= 0) {
            out.o = Outcome::Waiting;
            return out;
        }
        outer.insert(outer.end(), undos.begin(), undos.end());
        return out;
    }

    // Newest first.
    void takeBack(std::vector<Undo>& undos) {
        for (auto it = undos.rbegin(); it != undos.rend(); ++it) {
            std::vector<Undo> none;
            Done r = block(it->step->undo, it->frame, it->key + "/undo/", it->path + "/undo/", calm(), false, 0, none);
            if (r.o == Outcome::Ok || r.o == Outcome::Returned) {
                {
                    std::lock_guard<std::mutex> g(mu_);
                    res_.undone.push_back(it->step->id);
                }
                tell({Event::Kind::Undone, it->key, it->path, it->step, "", 0, {}});
            } else {
                note("could not undo `" + it->step->id + "`: " + r.error);
            }
        }
        undos.clear();
    }

    Done caught(const Block& b, const Done& bad, const FramePtr& f, const std::string& key, const std::string& path, const StopPtr& stop) {
        Json::Value e;
        e["step"] = bad.step;
        e["message"] = bad.error;
        if (isRecord(bad.record)) e["output"] = plain(bad.record["output"]);
        std::vector<Undo> none;
        Done r = block(b, overlay(f, "error", e), key, path, stop, false, 0, none);
        if (r.o == Outcome::Ok) {
            Json::Value rec = isRecord(bad.record) ? bad.record : r.record;
            rec["ok"] = false;
            rec["error"] = bad.error;
            rec["value"] = r.record["value"];
            for (const auto& k : r.record.getMemberNames())
                if (!rec.isMember(k)) rec[k] = r.record[k];
            r.record = rec;
        }
        return r;
    }

    Done cleaned(const Block& b, Done end, const FramePtr& f, const std::string& key, const std::string& path) {
        std::vector<Undo> none;
        const Done r = block(b, f, key, path, calm(), false, 0, none);
        if (r.o == Outcome::Returned) return end;
        if (r.o == Outcome::Failed) {
            if (end.o != Outcome::Ok && end.o != Outcome::Returned) note("cleanup failed: " + r.error);
            else return r;
        }
        return end;
    }

    // ── A step ──

    void count(std::map<std::string, int>& list, const Step& s) {
        std::lock_guard<std::mutex> g(mu_);
        if (!ran_.count(s.id) && !skipped_.count(s.id)) order_.push_back(s.id);
        ++list[s.id];
    }

    Done skipStep(const Step& s, const FramePtr& f, const std::string& key, const std::string& path, const std::string& why) {
        Done d;
        d.o = Outcome::Skipped;
        count(skipped_, s);
        setStep(s, f, Json::Value());
        tell({Event::Kind::Skip, key + s.id, path + s.id, &s, why, 0, {}});
        return d;
    }

    static bool aboutItem(const Step& s) {
        if (s.each.isNull() && s.matrix.isNull()) return false;
        for (const auto& r : Expr::compile(exprText(s.when))->refs())
            if (r.name == "matrix" || r.name == s.as || r.name == s.as + "_index") return true;
        return false;
    }

    Done step(const Step& s, const FramePtr& f, const std::string& under, const std::string& pathUnder, const StopPtr& stop,
              bool reuse, std::vector<Undo>& undos) {
        const std::string key = under + s.id, path = pathUnder + s.id;
        if (!s.when.empty() && !aboutItem(s)) {
            std::string problem;
            const bool go = holds(s.when, f, problem);
            if (!problem.empty()) return settle(s, f, key, path, Done::failed("when: " + problem, s.id), Clock::now());
            if (!go) return skipStep(s, f, under, pathUnder, trimmed(s.when));
        }
        const auto t0 = Clock::now();
        std::vector<Undo> mine;
        Done d = !s.each.isNull() || !s.matrix.isNull() ? each(s, f, key, path, stop, reuse, mine)
                                                        : once(s, f, key, path, stop, reuse, "", mine);
        if (d.o == Outcome::Failed && !s.onCatch.empty()) {
            const Done bad = d;
            d = caught(s.onCatch, d, f, key + "/catch/", path + "/catch/", stop);
            if (d.o == Outcome::Ok && s.older) d.record["value"] = Json::Value(Json::objectValue);
            if (d.o == Outcome::Ok && s.older) d.record["value"]["caught"] = true;
        } else if (s.older && !s.onCatch.empty() && d.o == Outcome::Ok) {
            d.record["value"] = Json::Value(Json::objectValue);
            d.record["value"]["caught"] = false;
        }
        if (!s.onFinally.empty() && d.o != Outcome::Waiting) d = cleaned(s.onFinally, d, f, key + "/finally/", path + "/finally/");
        if (d.o == Outcome::Ok) {
            undos.insert(undos.end(), mine.begin(), mine.end());
            if (!s.undo.empty() && s.each.isNull() && s.matrix.isNull()) undos.push_back({&s, f, key, path});
        }
        return settle(s, f, key, path, d, t0);
    }

    Done settle(const Step& s, const FramePtr& f, const std::string& key, const std::string& path, Done d, Clock::time_point t0) {
        if (d.o == Outcome::Waiting) return d;
        const bool looped = !s.each.isNull() || !s.matrix.isNull();
        if (d.o == Outcome::Failed) {
            if (!isRecord(d.record)) {
                d.record = Json::Value(Json::objectValue);
                d.record[kRecord] = true;
                d.record["value"] = Json::Value();
            }
            d.record["ok"] = false;
            d.record["error"] = d.error;
            if (d.step.empty()) d.step = s.id;
        } else if (isRecord(d.record) && !d.record.isMember("ok")) {
            d.record["ok"] = true;
        }
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        if (isRecord(d.record) && !d.record.isMember("ms")) d.record["ms"] = (Json::Int64)ms;
        if (d.o != Outcome::Returned) setStep(s, f, d.record);
        count(ran_, s);
        if (d.o == Outcome::Failed) count(failed_, s);
        // Leaves have told their own end; this is for what holds others.
        if (s.isGroup() || looped || s.repeat.on) {
            if (d.o == Outcome::Failed) tell({Event::Kind::Fail, key, path, &s, d.error, ms, {}});
            else if (d.o == Outcome::Stopped) tell({Event::Kind::Fail, key, path, &s, d.error, ms, {}});
            else tell({Event::Kind::Ok, key, path, &s, "", ms, {}});
        }
        if (d.o == Outcome::Failed && s.goOn) {
            d.o = Outcome::Ok;
            if (!looped) note("`" + s.id + "` failed and the run goes on: " + shorten(d.error, 160));
        }
        return d;
    }

    // ── each, matrix ──

    Done each(const Step& s, const FramePtr& f, const std::string& key, const std::string& path, const StopPtr& up,
              bool reuse, std::vector<Undo>& undos) {
        std::vector<std::pair<std::string, Json::Value>> items;  // label, value
        std::vector<std::string> problems;
        if (!s.matrix.isNull()) {
            Json::Value m = resolve(s.matrix, names(f), &problems), skip = resolve(s.except, names(f));
            std::vector<Json::Value> all{Json::Value(Json::objectValue)};
            for (const auto& k : s.matrix.getMemberNames()) {
                Json::Value list = plain(m[k]);
                if (double n = 0; !list.isArray() && asNumber(list, n)) {  // 3: one, two, three
                    list = Json::Value(Json::arrayValue);
                    for (int i = 1; i <= (int)n; ++i) list.append(i);
                }
                std::vector<Json::Value> next;
                for (const auto& sofar : all)
                    for (const auto& v : list.isArray() ? list : Json::Value(Json::arrayValue)) {
                        next.push_back(sofar);
                        next.back()[k] = v;
                    }
                if (!list.isArray()) return Done::failed("matrix: `" + k + "` is neither a list nor a count", s.id);
                all = std::move(next);
            }
            for (const auto& c : all) {
                bool drop = false;
                for (const auto& e : skip.isArray() ? skip : Json::Value(Json::arrayValue)) {
                    bool same = e.isObject() && !e.empty();
                    for (const auto& k : e.getMemberNames()) same = same && looseEqual(c[k], e[k]);
                    drop = drop || same;
                }
                std::string label;
                for (const auto& k : c.getMemberNames()) label += (label.empty() ? "" : " ") + toText(c[k]);
                if (!drop) items.emplace_back(label, c);
            }
        } else {
            Json::Value list;
            if (s.older) {
                list = olderValue(s.each, names(f));
                if (list.isString()) list = plain(Expr::compile(list.asString())->eval(names(f)));
            } else if (s.each.isString() && s.each.asString().find("${") == std::string::npos) {
                list = plain(Expr::compile(s.each.asString())->eval(names(f), &problems));
            } else {
                list = plain(resolve(s.each, names(f), &problems));
            }
            double count = 0;
            if (list.isString() && !asNumber(list, count)) {
                Json::Value parsed;
                if (readJson(list.asString(), parsed) && parsed.isArray()) list = parsed;
            }
            if (!list.isArray() && asNumber(list, count) && count >= 0 && count == std::floor(count) && count < 1e6) {
                list = Json::Value(Json::arrayValue);
                for (int i = 1; i <= (int)count; ++i) list.append(i);
            }
            if (list.isNull()) list = Json::Value(Json::arrayValue);
            if (!list.isArray()) return Done::failed("each: `" + shorten(toText(s.each), 60) + "` is no list, it is " + shorten(toText(list), 60), s.id);
            for (const auto& v : list) items.emplace_back(shorten(toText(v), 60), v);
        }
        if (!problems.empty()) return Done::failed((s.matrix.isNull() ? "each: " : "matrix: ") + problems[0], s.id);

        int cap = 1;
        if (!s.atOnce.isNull()) {
            double v = 1;
            if (asNumber(resolve(s.atOnce, names(f)), v)) cap = std::max(1, (int)v);
        }
        if (d_.limits.atOnce) cap = std::min(cap, d_.limits.atOnce);
        if (opt_.test || !s.accVar.empty()) cap = 1;
        tell({Event::Kind::Start, key, path, &s, std::to_string(items.size()) + (items.size() == 1 ? " item" : " items"), 0, {}});

        auto here = std::make_shared<Stop>(up);
        std::vector<Done> done(items.size());
        std::vector<char> was(items.size(), 0);
        std::atomic<size_t> next{0};
        std::mutex m;
        Json::Value acc = s.accStart;
        auto lane = [&] {
            for (size_t i; (i = next++) < items.size();) {
                if (here->stopped()) return;
                auto inner = std::make_shared<Frame>();
                inner->up = f;
                if (!s.matrix.isNull()) inner->names["matrix"] = items[i].second;
                else inner->names[s.as] = items[i].second;
                inner->names[s.as + "_index"] = (Json::UInt64)i;
                if (!s.accVar.empty()) inner->names[s.accVar] = acc;
                const std::string k = key + "[" + std::to_string(i) + "]";
                Done r;
                std::vector<Undo> mine;
                std::string problem;
                const bool go = !aboutItem(s) || holds(s.when, inner, problem);
                if (!problem.empty()) r = Done::failed("when: " + problem, s.id);
                else if (!go) { r.o = Outcome::Skipped; tell({Event::Kind::Skip, k, path, &s, items[i].first, 0, {}}); }
                else {
                    const auto t0 = Clock::now();
                    r = once(s, inner, k, path, here, reuse, items[i].first, mine);
                    // A step says how it ended itself. A group does not, and its items are looked at one by one.
                    if (s.isGroup() && (r.o == Outcome::Ok || r.o == Outcome::Failed))
                        tell({r.o == Outcome::Ok ? Event::Kind::Ok : Event::Kind::Fail, k, path, &s, r.error, std::chrono::duration<double, std::milli>(Clock::now() - t0).count(), {}});
                }
                if (!s.accVar.empty() && r.o == Outcome::Ok) acc = plain(r.record);
                if (r.o == Outcome::Ok) {
                    if (!s.undo.empty()) mine.push_back({&s, inner, k, path});
                    if (isRecord(r.record) && !r.record.isMember("ok")) r.record["ok"] = true;
                }
                std::lock_guard<std::mutex> g(m);
                undos.insert(undos.end(), mine.begin(), mine.end());
                if (r.o == Outcome::Failed && !s.goOn) here->trip("`" + k + "` failed");
                if (r.o == Outcome::Returned) here->trip("the run returned");
                done[i] = std::move(r);
                was[i] = 1;
            }
        };
        if (cap == 1 || items.size() < 2) {
            lane();
        } else {
            std::vector<std::thread> lanes;
            for (int i = 0; i < std::min<int>(cap, (int)items.size()); ++i) lanes.emplace_back(lane);
            for (auto& t : lanes) t.join();
        }

        Done out;
        Json::Value& rec = out.record;
        rec = Json::Value(Json::objectValue);
        rec[kRecord] = true;
        rec["items"] = Json::Value(Json::arrayValue);
        Json::Value values(Json::arrayValue), failed(Json::arrayValue);
        const Done* bad = nullptr;
        bool waits = false, cut = false;
        for (size_t i = 0; i < items.size(); ++i) {
            const Done& r = done[i];
            out.fresh = out.fresh || r.fresh;
            if (!was[i] || r.o == Outcome::Stopped) { cut = true; continue; }
            if (r.o == Outcome::Returned) { out.o = Outcome::Returned; out.record = r.record; return out; }
            if (r.o == Outcome::Waiting) { waits = true; continue; }
            if (r.o == Outcome::Skipped) continue;
            Json::Value one = r.record;
            if (r.o == Outcome::Failed) {
                if (!isRecord(one)) { one = Json::Value(Json::objectValue); one[kRecord] = true; }
                one["ok"] = false;
                one["error"] = r.error;
                one["value"] = Json::Value();
                Json::Value e;
                e["index"] = (Json::UInt64)i;
                e["item"] = items[i].second;
                e["error"] = r.error;
                failed.append(e);
                if (!bad) bad = &r;
            }
            one["item"] = items[i].second;
            rec["items"].append(one);
            values.append(plain(one));
        }
        rec["value"] = s.accVar.empty() ? values : acc;
        rec["failed"] = failed;
        rec["ok"] = failed.empty();
        if (bad && !s.goOn) {
            out.o = Outcome::Failed;
            out.error = bad->error;
            out.step = bad->step.empty() ? s.id : bad->step;
            takeBack(undos);
        } else if (cut && up->stopped()) {
            out.o = Outcome::Stopped;
            out.error = up->why();
        } else if (waits) {
            out.o = Outcome::Waiting;
        } else if (bad) {
            note("`" + s.id + "`: " + std::to_string(failed.size()) + " of " + std::to_string(items.size()) + " failed and the run goes on");
        }
        return out;
    }

    // ── One item: cache, lock, repeat, retry ──

    // What the step is and what it reads, as one hash.
    std::string signature(const Step& s, const FramePtr& f) {
        std::string text = writeStep(s);
        for (const auto& m : ladder(s)) text += "\n" + m;
        std::set<std::string> inner, said;
        std::function<void(const Step&)> own = [&](const Step& x) {
            for (const auto& [_, b] : blocksOf(x))
                for (const auto& k : b->steps) { inner.insert(k.id); own(k); }
        };
        own(s);
        const Lookup look = names(f);
        allReadingsOf(s, [&](const Reading& r) {
            if (r.place == Place::After || inner.count(r.ref.name) || r.ref.name == "run" || r.ref.name == "secrets" || r.ref.name == "env") return;
            if (!said.insert(r.ref.name + "." + r.ref.path).second) return;
            Json::Value v;
            look(r.ref.name, v);
            text += "\n" + r.ref.name + "." + r.ref.path + "=" + toJson(plain(r.ref.path.empty() ? v : descend(v, r.ref.path)));
        });
        return hashText(text);
    }

    std::string cacheKey(const Step& s, const FramePtr& f) {
        std::string text = d_.name + "\n" + signature(s, f);
        for (const auto& pattern : s.cache.files)
            for (const auto& file : filesFor(Template::compile(pattern)->text(names(f)))) {
                std::ifstream in(file, std::ios::binary);
                text += "\n" + file + " " + hashText({std::istreambuf_iterator<char>(in), {}});
            }
        return hashText(text);
    }

    // `src/**/*.h`, `*.cpp`, a directory (all below it), a file.
    static std::vector<std::string> filesFor(const std::string& pattern) {
        std::vector<std::string> out;
        std::error_code ec;
        const size_t deep = pattern.find("**");
        if (deep != std::string::npos || fs::is_directory(pattern, ec)) {
            const std::string root = deep == std::string::npos ? pattern : deep == 0 ? "." : pattern.substr(0, deep);
            std::string tail = deep == std::string::npos ? "" : pattern.substr(deep + 2);
            if (!tail.empty() && tail[0] == '/') tail = tail.substr(1);
            for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                const std::string name = it->path().filename().string();
                if (it->is_directory(ec) && (name == ".git" || name == "node_modules")) { it.disable_recursion_pending(); continue; }
                if (!it->is_regular_file(ec)) continue;
                if (tail.empty() || eventMatches(tail, name)) out.push_back(it->path().string());
                if (out.size() > 20000) break;
            }
        } else {
            glob_t g {};
            if (::glob(pattern.c_str(), GLOB_TILDE, nullptr, &g) == 0)
                for (size_t i = 0; i < g.gl_pathc; ++i) out.push_back(g.gl_pathv[i]);
            ::globfree(&g);
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    Done once(const Step& s, const FramePtr& f, const std::string& key, const std::string& path, const StopPtr& stop,
              bool reuse, const std::string& label, std::vector<Undo>& undos) {
        std::string cached;
        if (s.cache.on && !opt_.test) {
            cached = cacheKey(s, f);
            Done d;
            if (loadCache(cached, s.cache.forMs, d.record)) {
                d.record["cached"] = true;
                setStep(s, f, d.record);
                tell({Event::Kind::Reuse, key, path, &s, "from the cache", 0, d.record});
                return d;
            }
        }
        std::unique_ptr<Lock> held;
        if (!s.lock.empty() && !opt_.test) {
            const std::string name = Template::compile(s.lock)->text(names(f));
            const auto until = Clock::now() + std::chrono::milliseconds(s.lockWaitMs);
            bool said = false;
            held = Lock::take(name, [&] {
                if (!said) tell({Event::Kind::Note, key, path, &s, "waits for `" + name + "`", 0, {}});
                said = true;
                return !stop->stopped() && (!s.lockWaitMs || Clock::now() < until);
            });
            if (!held) return stop->stopped() ? stoppedAt(s.id) : Done::failed("`" + name + "` was still taken after " + formatDuration((double)s.lockWaitMs), s.id);
        }
        Done d = s.repeat.on ? rounds(s, f, key, path, stop, reuse, label, undos) : attempts(s, f, key, path, stop, reuse, label, undos);
        if (d.o == Outcome::Ok) {
            setStep(s, f, d.record);  // `write`, `remember` and `undo` read it
            const std::string bad = keep(s, f, key, d);
            if (!bad.empty()) return Done::failed(bad, s.id);
            if (!cached.empty()) saveCache(cached, d.record);
        }
        return d;
    }

    Done rounds(const Step& s, const FramePtr& f, const std::string& key, const std::string& path, const StopPtr& stop,
                bool reuse, const std::string& label, std::vector<Undo>& undos) {
        double max = 1;
        if (!asNumber(resolve(s.repeat.max, names(f)), max) || max < 0) return Done::failed("repeat: max is no number", s.id);
        if (!s.isGroup() || s.each.isNull()) tell({Event::Kind::Start, key, path, &s, label, 0, {}});
        Done d;
        Json::Value history(Json::arrayValue);
        bool met = s.repeat.until.empty(), fresh = false;
        std::string problem;
        int r = 0;
        const FramePtr o = overlay(f, "round", 1);
        while (true) {
            if (s.repeat.testFirst && holds(s.repeat.until, o, problem)) { met = true; break; }
            if (r >= (int)max) break;
            ++r;
            {
                std::lock_guard<std::mutex> g(mu_);
                o->names["round"] = r;
            }
            tell({Event::Kind::Round, key + "#" + std::to_string(r), path, &s, std::to_string(r), 0, {}});
            d = attempts(s, o, key + "#" + std::to_string(r), path, stop, reuse && !fresh, label, undos);
            fresh = fresh || d.fresh;
            if (d.o == Outcome::Returned || d.o == Outcome::Stopped || d.o == Outcome::Waiting) return d;
            if (d.o == Outcome::Failed) {
                if (!isRecord(d.record)) { d.record = Json::Value(Json::objectValue); d.record[kRecord] = true; }
                d.record["ok"] = false;
                d.record["error"] = d.error;
            } else {
                d.record["ok"] = true;
            }
            history.append(d.record);
            d.record["rounds"] = r;
            setStep(s, f, d.record);
            if (d.o == Outcome::Failed && (s.repeat.until.empty() || s.older || d.final)) break;
            if (!s.repeat.until.empty() && !s.repeat.testFirst) {
                met = holds(s.repeat.until, o, problem);
                if (!problem.empty()) return Done::failed("until: " + problem, s.id);
                if (met) break;
            }
            if (s.repeat.everyMs && !opt_.test && r < (int)max) stop->sleep(s.repeat.everyMs);
            if (stop->stopped()) return stoppedAt(s.id);
        }
        d.fresh = fresh;
        if (!isRecord(d.record)) { d.record = Json::Value(Json::objectValue); d.record[kRecord] = true; d.record["value"] = Json::Value(); }
        d.record["rounds"] = r;
        d.record["history"] = history;
        if (s.repeat.until.empty() || (s.older && d.o == Outcome::Failed)) return d;
        if (met) {
            d.o = Outcome::Ok;
            d.error.clear();
            d.record["ok"] = true;
            return d;
        }
        d.error = "gave up after " + std::to_string(r) + (r == 1 ? " round" : " rounds") + ", `" + trimmed(s.repeat.until) + "` never held" +
                  (d.o == Outcome::Failed ? ". Last error: " + d.error : "");
        d.o = Outcome::Failed;
        d.step = s.id;
        return d;
    }

    Done attempts(const Step& s, const FramePtr& f, const std::string& key, const std::string& path, const StopPtr& up,
                  bool reuse, const std::string& label, std::vector<Undo>& undos) {
        for (int n = 1;; ++n) {
            const FramePtr at = s.retry.times > 0 ? overlay(f, "attempt", n) : f;
            auto stop = std::make_shared<Stop>(up);
            if (s.timeoutMs && s.verb != Verb::Ask) stop->limitTime(s.timeoutMs, "timed out after " + formatDuration((double)s.timeoutMs));
            if (s.limits.timeMs) stop->limitTime(s.limits.timeMs, "took longer than its limit of " + formatDuration((double)s.limits.timeMs));
            stop->limitUse(s.limits);
            std::vector<Undo> mine;
            const auto t0 = Clock::now();
            Done d = act(s, at, key, path, stop, reuse, label, mine);
            if (d.o == Outcome::Stopped && stop->ownStop() && !up->stopped()) {
                d.o = Outcome::Failed;
                d.error = stop->why();
                d.step = s.id;
                if (!s.isGroup()) tell({Event::Kind::Fail, key, path, &s, d.error, std::chrono::duration<double, std::milli>(Clock::now() - t0).count(), d.record});
            }
            if (d.o != Outcome::Failed) {
                if (isRecord(d.record) && n > 1) d.record["attempts"] = n;
                undos.insert(undos.end(), mine.begin(), mine.end());
                return d;
            }
            if (n > s.retry.times || d.final || up->stopped()) return d;
            if (!s.retry.when.empty()) {
                if (isRecord(d.record)) setStep(s, at, d.record);
                std::string problem;
                if (!holds(s.retry.when, at, problem)) return d;
            }
            const long long wait = (long long)((double)s.retry.waitMs * std::pow(s.retry.backoff, n - 1));
            tell({Event::Kind::Retry, key, path, &s, shorten(d.error, 200), (double)wait, {}});
            if (wait && !opt_.test) up->sleep(wait);
        }
    }

    Done act(const Step& s, const FramePtr& f, const std::string& key, const std::string& path, const StopPtr& stop,
             bool reuse, const std::string& label, std::vector<Undo>& undos) {
        if (stop->stopped()) return stoppedAt(s.id);
        if (opt_.test && mock(s)) return leaf(s, f, key, path, stop, reuse, label);
        switch (s.verb) {
            case Verb::Group: {
                if (s.each.isNull() && !s.repeat.on) tell({Event::Kind::Start, key, path, &s, label, 0, {}});
                else if (!s.each.isNull() || !s.matrix.isNull()) tell({Event::Kind::Start, key, path, &s, label, 0, {}});
                double cap = 0;
                if (s.each.isNull() && !s.atOnce.isNull()) asNumber(resolve(s.atOnce, names(f)), cap);
                Done d = block(s.body, f, key + "/", path + "/", stop, reuse, (int)cap, undos);
                if (s.older && s.body.mode == Block::Mode::Race && d.o == Outcome::Ok) {
                    Json::Value v;
                    v["winner"] = d.record["value"];
                    v["winner"]["_winner_id"] = d.record["winner"];
                    v["race_strategy"] = "first-success";
                    d.record["value"] = v;
                }
                return d;
            }
            case Verb::If: {
                tell({Event::Kind::Start, key, path, &s, label, 0, {}});
                std::string problem;
                const bool yes = holds(s.text, f, problem);
                if (!problem.empty()) return Done::failed("if: " + problem, s.id);
                return branch(yes ? s.body : s.otherwise, yes ? "then" : "else", yes ? "then" : "else", s, f, key, path, stop, reuse, undos);
            }
            case Verb::Switch: {
                tell({Event::Kind::Start, key, path, &s, label, 0, {}});
                std::vector<std::string> problems;
                const std::string v = s.older ? olderText(s.text, names(f)) : toText(plain(Expr::compile(exprText(s.text))->eval(names(f), &problems)));
                if (!problems.empty() && !s.older) return Done::failed("switch: " + problems[0], s.id);
                for (const auto& [want, b] : s.cases) {
                    for (size_t from = 0;;) {
                        const size_t bar = s.older ? std::string::npos : want.find('|', from);
                        if (looseEqual(trimmed(want.substr(from, bar == std::string::npos ? bar : bar - from)), trimmed(v)))
                            return branch(b, "case " + want, "case " + want, s, f, key, path, stop, reuse, undos);
                        if (bar == std::string::npos) break;
                        from = bar + 1;
                    }
                }
                return branch(s.otherwise, "else", "else", s, f, key, path, stop, reuse, undos);
            }
            default:
                return leaf(s, f, key, path, stop, reuse, label);
        }
    }

    Done branch(const Block& b, const std::string& took, const std::string& name, const Step& s, const FramePtr& f, const std::string& key,
                const std::string& path, const StopPtr& stop, bool reuse, std::vector<Undo>& undos) {
        Done d;
        if (b.empty()) {
            d.record = Json::Value(Json::objectValue);
            d.record[kRecord] = true;
            d.record["value"] = Json::Value();
        } else {
            d = block(b, f, key + "/" + name + "/", path + "/" + name + "/", stop, reuse, 0, undos);
        }
        if (d.o == Outcome::Ok) {
            d.record["took"] = took;
            if (s.older) d.record["value"] = Json::Value(Json::objectValue);
        }
        return d;
    }

    // ── A step that does one thing ──

    std::vector<std::string> ladder(const Step& s) {
        std::vector<std::string> out;
        for (const auto& m : s.models) {
            auto over = opt_.models.find(m);
            auto named = d_.models.find(m);
            if (over != opt_.models.end()) out.push_back(over->second);
            else if (named != d_.models.end()) out.insert(out.end(), named->second.begin(), named->second.end());
            else out.push_back(m);
        }
        return out;
    }

    Json::Value details(const Step& s, const std::string& model) {
        for (const auto& m : s.models) {
            auto it = d_.modelDetails.find(m);
            auto named = d_.models.find(m);
            if (it != d_.modelDetails.end() && named != d_.models.end() && named->second[0] == model && !opt_.models.count(m)) return it->second;
        }
        return Json::Value();
    }

    const Json::Value* mock(const Step& s) {
        return opt_.test->mock.isObject() && opt_.test->mock.isMember(s.id) ? &opt_.test->mock[s.id] : nullptr;
    }

    Done mocked(const Step& s, const Json::Value& all) {
        Json::Value v = all;
        if (v.isArray()) {
            std::lock_guard<std::mutex> g(mu_);
            const int n = mocked_[s.id]++;
            v = v.empty() ? Json::Value() : v[(Json::ArrayIndex)std::min<int>(n, (int)v.size() - 1)];
        }
        if (v.isObject() && v.isMember("fail") && v.size() == 1) return Done::failed(toText(v["fail"]), s.id);
        if (v.isObject() && v["ok"].isBool() && !v["ok"].asBool() && !(s.returns.isObject() && s.returns["properties"].isMember("ok")))
            return Done::failed(toText(v.get("error", "failed")), s.id);
        Done d;
        d.fresh = true;
        d.record = Json::Value(Json::objectValue);
        d.record[kRecord] = true;
        if (v.isString() && v.asString() == "ok") v = Json::Value();
        else if (s.returns.isObject()) {
            v = fit(v, s.returns);
            if (const auto wrong = check(v, s.returns, s.id); !wrong.empty()) return Done::failed("the mock does not fit: " + describe(wrong), s.id);
        }
        d.record["value"] = v;
        d.record["ok"] = true;
        if (v.isString()) d.record["output"] = v;
        return d;
    }

    Done leaf(const Step& s, const FramePtr& f, const std::string& key, const std::string& path, const StopPtr& stop,
              bool reuse, const std::string& label) {
        const auto t0 = Clock::now();
        const Lookup look = names(f);
        std::vector<std::string> problems;
        auto text = [&](const std::string& t) { return s.older ? olderText(t, look) : Template::compile(t)->text(look, &problems); };
        auto value = [&](const Json::Value& v) { return s.older ? olderValue(v, look) : plain(resolve(v, look, &problems)); };

        std::string sig;
        const bool outward = s.verb != Verb::Set && s.verb != Verb::Return && s.verb != Verb::Fail;
        if (outward && !opt_.test && log_) {
            sig = signature(s, f);
            auto it = prior_.find(key);
            if (reuse && it != prior_.end() && it->second["record"]["sig"] == sig) {
                Done d;
                d.record = it->second["record"];
                tell({Event::Kind::Reuse, key, path, &s, "", 0, d.record});
                return d;
            }
        }
        tell({Event::Kind::Start, key, path, &s, label, 0, {}});
        auto end = [&](Done d) {
            const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            d.fresh = true;
            if (d.o == Outcome::Returned) {
                tell({Event::Kind::Ok, key, path, &s, "", ms, d.record});
                return d;
            }
            if (!isRecord(d.record)) {
                d.record = Json::Value(Json::objectValue);
                d.record[kRecord] = true;
                d.record["value"] = Json::Value();
            }
            d.record["ms"] = (Json::Int64)ms;
            d.record["ok"] = d.o == Outcome::Ok;
            if (!sig.empty()) d.record["sig"] = sig;
            if (d.o == Outcome::Failed) {
                d.record["error"] = d.error;
                d.step = s.id;
            }
            if (d.o == Outcome::Ok) tell({Event::Kind::Ok, key, path, &s, "", ms, d.record});
            else if (d.o == Outcome::Failed) tell({Event::Kind::Fail, key, path, &s, d.error, ms, d.record});
            else if (d.o == Outcome::Stopped && !stop->ownStop()) tell({Event::Kind::Fail, key, path, &s, "stopped: " + d.error, ms, d.record});
            return d;
        };
        auto good = [&](Json::Value v) {
            Done d;
            d.record = Json::Value(Json::objectValue);
            d.record[kRecord] = true;
            d.record["value"] = std::move(v);
            return d;
        };

        if (opt_.test) {
            if (const Json::Value* m = mock(s)) return end(mocked(s, *m));
            if (outward && s.verb != Verb::Emit && s.verb != Verb::Wait) {
                Done d = Done::failed("the test has no mock for `" + s.id + "`, and it would really run", s.id);
                d.final = true;
                return end(d);
            }
        }

        switch (s.verb) {
            case Verb::Set: {
                Json::Value v = value(s.with);
                if (!problems.empty()) return end(Done::failed(problems[0], s.id));
                return end(good(v));
            }
            case Verb::Return: {
                Done d;
                d.o = Outcome::Returned;
                d.record = value(s.with);
                if (!problems.empty()) return end(Done::failed(problems[0], s.id));
                return end(d);
            }
            case Verb::Fail: {
                Done d = Done::failed(text(s.text), s.id);
                d.final = true;
                return end(d);
            }
            case Verb::Emit: {
                BusEvent e{text(s.target), d_.name, res_.id, 0, value(s.with)};
                if (!problems.empty()) return end(Done::failed(problems[0], s.id));
                if (!opt_.test) announce(e);
                Json::Value v = e.payload;
                if (s.older) { v = Json::Value(); v["event"] = e.name; v["payload"] = e.payload; }
                return end(good(v));
            }
            case Verb::Wait: return end(waitFor(s, f, stop));
            default: break;
        }

        Call c;
        c.def = &d_;
        c.step = &s;
        c.key = key;
        c.target = text(s.target);
        c.stop = stop;
        c.runId = res_.id;
        c.runDir = log_ ? log_->dir() : "";
        c.depth = opt_.depth;
        c.limits = s.limits;
        c.sandbox = s.sandbox;
        c.with = value(s.with);
        c.env = value(s.env);
        c.cwd = text(s.cwd);
        c.stdinText = text(s.stdinText);
        c.system = text(s.system);
        c.show = text(s.show);
        for (const auto& o : s.options) c.options.push_back(text(o));
        for (const auto& p : s.files)
            for (const auto& file : filesFor(text(p))) c.files.push_back(file);
        if (s.verb == Verb::Run) {
            std::string bad;
            c.text = Template::compile(s.text)->code(langOf(s.shell), look, bad, &problems);
            if (!bad.empty()) return end(Done::failed(bad, s.id));
        } else {
            c.text = text(s.text);
        }
        if (!problems.empty() && !s.older) return end(Done::failed(problems[0], s.id));
        c.session = s.session.empty() ? "" : "session:" + text(s.session);
        c.answers = opt_.answers;
        if (auto it = childRuns_.find(key); it != childRuns_.end()) c.childRun = it->second;
        c.say = [this, key, path, &s](const std::string& t) { tell({Event::Kind::Say, key, path, &s, t, 0, {}}); };

        if (opt_.onEvent)
            c.forward = [this, key, path](const Event& inner) {
                if (inner.kind == Event::Kind::Run) return;
                Event e = inner;
                e.key = key + "/" + e.key;
                e.path = path + "/" + e.path;
                std::lock_guard<std::mutex> g(tell_);
                opt_.onEvent(e);
            };

        if (s.verb == Verb::Ask) {
            sent(c, s, key, path);
            return ask(s, f, key, path, stop, c, end);
        }

        std::vector<std::string> models = ladder(s);
        for (auto& m : models) m = text(m);
        if (!problems.empty() && !s.older) return end(Done::failed(problems[0], s.id));
        if (models.empty()) models.push_back("");
        long long in = 0, out = 0;
        double cost = 0;
        Answer a;
        std::string tried;
        for (size_t m = 0; m < models.size(); ++m) {
            c.model = models[m];
            c.modelDetails = details(s, models[m]);
            const bool talks = s.verb == Verb::Agent || s.verb == Verb::Llm;
            const std::string own = key + "~" + std::to_string(m);
            if (talks && s.session.empty()) c.session = own;
            c.again.clear();
            sent(c, s, key, path);
            for (int fix = 0;; ++fix) {
                try {
                    a = host_.perform(c);
                } catch (const std::exception& e) {
                    a = Answer::fail(e.what());
                }
                in += a.tokensIn;
                out += a.tokensOut;
                cost += a.cost;
                stop->use(a.tokensIn + a.tokensOut, a.cost);
                if (!a.ok || !s.returns.isObject()) break;
                Json::Value shaped;
                std::string why;
                if (a.value.isString() ? readAnswer(a.value.asString(), s.returns, shaped, why) : shape(a.value, s.returns, shaped, why)) {
                    a.fields["output"] = a.value;
                    a.value = shaped;
                    break;
                }
                a.ok = false;
                a.error = "its answer does not have the shape it owes: " + why;
                if (!talks || fix >= s.repair || stop->stopped()) break;
                tell({Event::Kind::Note, key, path, &s, "asked to fix its answer: " + shorten(why, 160), 0, {}});
                c.again = why;
            }
            if (talks && s.session.empty()) host_.forget(own);
            if (a.ok || a.nobody || stop->stopped() || a.final) break;
            if (m + 1 < models.size())
                tell({Event::Kind::Note, key, path, &s, models[m] + " could not do it, " + models[m + 1] + " is next: " + shorten(a.error, 160), 0, {}});
        }
        Done d;
        if (a.nobody) {  // a workflow in this one waits for a person
            d.o = Outcome::Waiting;
            std::lock_guard<std::mutex> g(mu_);
            res_.waitingFor = a.error;
            res_.waitingKey = key;
            res_.waitingOptions = a.fields["options"];
        }
        d.record = a.fields.isObject() ? a.fields : Json::Value(Json::objectValue);
        d.record[kRecord] = true;
        d.record["value"] = s.older && !a.raw.isNull() ? a.raw : a.value;
        if (!a.model.empty()) d.record["model"] = a.model;
        if (in + out) {
            d.record["tokens"] = (Json::Int64)(in + out);
            d.record["cost"] = cost;
        }
        if (a.nobody) {
            tell({Event::Kind::Wait, key, path, &s, a.error, 0, a.fields});
            return d;
        }
        if (!a.ok) {
            d.o = Outcome::Failed;
            d.error = a.error.empty() ? "failed" : a.error;
            d.final = a.final;
            if (stop->stopped()) {
                d.o = Outcome::Stopped;
                d.error = stop->why();
            }
        }
        return end(d);
    }

    static bool shape(const Json::Value& v, const Json::Value& schema, Json::Value& out, std::string& why) {
        out = fit(v, schema);
        const auto wrong = check(out, schema, "");
        why = describe(wrong);
        return wrong.empty();
    }

    Done waitFor(const Step& s, const FramePtr& f, const StopPtr& stop) {
        Done d;
        d.record = Json::Value(Json::objectValue);
        d.record[kRecord] = true;
        d.record["value"] = Json::Value();
        if (s.target.empty()) {
            const std::string t = Template::compile(s.text)->text(names(f));
            const long long ms = parseDuration(t);
            if (ms < 0) return Done::failed("wait: `" + t + "` is no duration", s.id);
            if (!opt_.test) stop->sleep(ms);
            d.record["value"] = t;
        } else if (!opt_.test) {
            const std::string want = Template::compile(s.target)->text(names(f));
            long long at = busEnd();
            while (!stop->stopped()) {
                for (const auto& e : eventsSince(at)) {
                    std::string problem;
                    if (!eventMatches(want, e.name) || (!s.show.empty() && !holds(s.show, overlay(f, "trigger", e.payload), problem))) continue;
                    d.record["value"] = e.payload;
                    d.record["event"] = e.name;
                    return d;
                }
                stop->sleep(200);
            }
        }
        if (stop->stopped()) {
            d.o = Outcome::Stopped;
            d.error = stop->why();
            d.step = s.id;
        }
        return d;
    }

    template <typename End>
    Done ask(const Step& s, const FramePtr& f, const std::string& key, const std::string& path, const StopPtr& up, Call& c, End end) {
        if (c.options.empty() && !s.returns.isObject()) c.options = s.older ? std::vector<std::string>{} : std::vector<std::string>{"yes", "no"};
        auto answered = [&](const Json::Value& v, const std::string& by) {
            Done d;
            d.record = Json::Value(Json::objectValue);
            d.record[kRecord] = true;
            d.record["by"] = by;
            d.record["value"] = v;
            std::string why;
            if (const std::string bad = badChoice(s, c.options, d.record["value"]); !bad.empty()) return Done::failed(bad, s.id);
            return d;
        };
        for (const auto& k : {key, s.id, std::string()})
            if (auto it = opt_.answers.find(k); it != opt_.answers.end()) {
                Done d = answered(it->second, "you");
                if (d.o == Outcome::Ok) return end(d);
                note(d.error);  // not an answer: the question stands
                break;
            }
        auto fallback = [&]() {
            if (s.hasFallback) return end(answered(Template::compile(s.fallback)->value(names(f)), "default"));
            return end(Done::failed("nobody answered within " + formatDuration((double)s.timeoutMs), s.id));
        };
        const double before = askedAt_.count(key) ? (nowSeconds() - askedAt_[key]) * 1000 : 0;
        if (s.timeoutMs && before >= (double)s.timeoutMs) return fallback();

        auto stop = std::make_shared<Stop>(up);
        if (s.timeoutMs) stop->limitTime(s.timeoutMs - (long long)before, "nobody answered");
        c.stop = stop;
        tell({Event::Kind::Wait, key, path, &s, c.text, 0, {}});
        std::atomic<bool> over{false};
        std::thread nudge;
        if (!s.escalate.empty())
            nudge = std::thread([&] {
                const auto at = Clock::now() + std::chrono::milliseconds(s.escalateMs);
                while (!over && Clock::now() < at) std::this_thread::sleep_for(std::chrono::milliseconds(30));
                if (over) return;
                std::vector<Undo> none;
                const Done r = block(s.escalate, f, key + "/escalate/", path + "/escalate/", stop, false, 0, none);
                if (r.o == Outcome::Failed) note("`" + s.id + "`: could not escalate: " + r.error);
            });
        Answer a = host_.perform(c);
        over = true;
        if (nudge.joinable()) nudge.join();
        if (a.nobody && !(s.older && s.hasFallback)) {
            Done d;
            d.o = Outcome::Waiting;
            d.fresh = true;
            std::lock_guard<std::mutex> g(mu_);
            res_.waitingFor = c.text;
            res_.waitingKey = key;
            res_.waitingOptions = Json::Value(Json::arrayValue);
            for (const auto& o : c.options) res_.waitingOptions.append(o);
            return d;
        }
        if (a.ok) return end(answered(a.value, "you"));
        if (up->stopped()) return end(stoppedAt(s.id));
        if (stop->stopped() || a.nobody) return fallback();
        return end(Done::failed(a.error, s.id));
    }

    static std::string badChoice(const Step& s, const std::vector<std::string>& options, Json::Value& v) {
        if (s.returns.isObject()) {
            Json::Value shaped;
            std::string why;
            if (!(v.isString() ? readAnswer(v.asString(), s.returns, shaped, why) : shape(v, s.returns, shaped, why))) return why;
            v = shaped;
            return "";
        }
        if (options.empty()) return "";
        const std::string t = toText(v);
        for (const auto& o : options)
            if (looseEqual(trimmed(t), o) || ::strcasecmp(trimmed(t).c_str(), o.c_str()) == 0 || (v.isBool() && looseEqual(v, o))) {
                v = o;
                return "";
            }
        std::string all;
        for (const auto& o : options) all += (all.empty() ? "" : ", ") + o;
        return "`" + t + "` is not one of " + all;
    }

    // ── After a good end ──

    std::string keep(const Step& s, const FramePtr& f, const std::string& key, Done& d) {
        const Lookup look = names(f);
        if (!s.remember.isNull()) {
            const Json::Value v = plain(resolve(s.remember, look));
            std::lock_guard<std::mutex> g(mu_);
            for (const auto& k : v.isObject() ? v.getMemberNames() : std::vector<std::string>{}) remember_[k] = v[k];
        }
        if (opt_.test) return "";
        if (!s.write.empty()) {
            const std::string path = Template::compile(s.write)->text(look);
            Json::Value v = plain(d.record);
            if (v.isObject() && v.size() == 1) v = *v.begin();  // `set: { md: … }` writes the text
            std::error_code ec;
            if (fs::path(path).has_parent_path()) fs::create_directories(fs::path(path).parent_path(), ec);
            std::ofstream out(path, std::ios::binary);
            out << (v.isString() ? v.asString() : toJson(v, true)) << "\n";
            if (!out.flush()) return "write: could not write " + path;
            d.record["wrote"] = path;
        }
        if (log_)
            for (const auto& p : s.artifacts) {
                const std::string pattern = Template::compile(p)->text(look);
                const auto files = filesFor(pattern);
                if (files.empty()) note("`" + s.id + "`: no file matches the artifact `" + pattern + "`");
                std::string where = key;
                std::replace(where.begin(), where.end(), '/', '.');
                const fs::path to = fs::path(log_->dir()) / "files" / where;
                std::error_code ec;
                fs::create_directories(to, ec);
                for (const auto& file : files) {
                    fs::copy_file(file, to / fs::path(file).filename(), fs::copy_options::overwrite_existing, ec);
                    if (!ec) d.record["artifacts"].append((to / fs::path(file).filename()).string());
                }
            }
        return "";
    }
};

}  // namespace

RunResult runWorkflow(DefinitionPtr def, Host& host, const RunOptions& options) {
    return Run(std::move(def), host, options).go();
}

// ── Tests in a manifest ──

std::vector<TestResult> runTests(DefinitionPtr def, const std::string& only) {
    struct Nobody : Host {
        Answer perform(const Call& c) override { return Answer::fail("a test called `" + c.step->id + "` for real"); }
    } nobody;
    std::vector<TestResult> out;
    for (const auto& t : def->tests) {
        if (!only.empty() && t.name.find(only) == std::string::npos) continue;
        TestResult r;
        r.name = t.name;
        RunOptions o;
        o.input = t.input;
        o.test = &t;
        o.keep = false;
        r.run = runWorkflow(def, nobody, o);
        const auto& e = t.expect;
        auto has = [](const std::vector<std::string>& l, const std::string& s) { return std::find(l.begin(), l.end(), s) != l.end(); };
        const std::string want = e.isObject() ? e.get("status", "succeeded").asString() : "succeeded";
        if (r.run.status != want) r.why.push_back("ended as " + r.run.status + ", not " + want + (r.run.error.empty() ? "" : ": " + r.run.error));
        if (e.isObject()) {
            if (e.isMember("output")) {
                std::function<void(const Json::Value&, const Json::Value&, const std::string&)> same =
                    [&](const Json::Value& got, const Json::Value& w, const std::string& at) {
                        if (w.isObject() && got.isObject()) {
                            for (const auto& k : w.getMemberNames()) same(got[k], w[k], at + "." + k);
                        } else if (w.isArray() && got.isArray() && w.size() == got.size()) {
                            for (Json::ArrayIndex i = 0; i < w.size(); ++i) same(got[i], w[i], at + "." + std::to_string(i));
                        } else if (!looseEqual(got, w)) {
                            r.why.push_back(at + " is " + shorten(toJson(got), 80) + ", not " + shorten(toJson(w), 80));
                        }
                    };
                same(r.run.output, e["output"], "output");
            }
            for (const auto& n : e["ran"]) if (!has(r.run.ran, n.asString())) r.why.push_back("`" + n.asString() + "` did not run");
            for (const auto& n : e["skipped"]) if (has(r.run.ran, n.asString())) r.why.push_back("`" + n.asString() + "` ran");
            for (const auto& n : e["failed"]) if (!has(r.run.failed, n.asString())) r.why.push_back("`" + n.asString() + "` did not fail");
            if (e.isMember("error") && r.run.error.find(e["error"].asString()) == std::string::npos)
                r.why.push_back("the error is `" + shorten(r.run.error, 100) + "`");
            if (e.isMember("undone")) {
                std::string got, w;
                for (const auto& n : r.run.undone) got += " " + n;
                for (const auto& n : e["undone"]) w += " " + n.asString();
                if (got != w) r.why.push_back("took back" + (got.empty() ? " nothing" : got) + ", not" + w);
            }
        }
        r.passed = r.why.empty();
        out.push_back(std::move(r));
    }
    return out;
}

// ── Plan ──

static void planBlock(const Block& b, const Lookup& look, const std::string& pad, std::string& out) {
    const auto waits = waitsOf(b);
    const int n = (int)b.steps.size();
    std::vector<int> wave((size_t)n, 0);
    for (int round = 0; round < n; ++round)
        for (int i = 0; i < n; ++i)
            for (int j : waits[(size_t)i].on) wave[(size_t)i] = std::max(wave[(size_t)i], wave[(size_t)j] + 1);
    size_t wide = 0;
    for (const auto& s : b.steps) wide = std::max(wide, s.id.size());
    std::vector<int> order((size_t)n);
    for (int i = 0; i < n; ++i) order[(size_t)i] = i;
    std::stable_sort(order.begin(), order.end(), [&](int a, int c) { return wave[(size_t)a] < wave[(size_t)c]; });
    for (int i : order) {
        const Step& s = b.steps[(size_t)i];
        int together = 0;
        for (int w : wave) together += w == wave[(size_t)i];
        // What the input already decides is filled in; the rest stays as written.
        std::string what = s.subject(), shown;
        for (const auto& p : Template::compile(what)->parts()) {
            bool decided = p.expr != nullptr;
            if (p.expr) for (const auto& r : p.expr->refs()) { Json::Value v; decided = decided && look(r.name, v); }
            shown += !p.expr ? p.text : decided ? toText(plain(p.expr->eval(look))) : p.source;
        }
        out += pad + (together > 1 ? "∥ " : "· ") + s.id + std::string(wide - s.id.size() + 2, ' ') + s.kind() + "  " + shorten(shown, 90);
        std::string how;
        if (!s.when.empty()) how += "  when " + trimmed(s.when);
        if (!s.each.isNull()) how += "  each " + shorten(toText(s.each), 40);
        if (!s.matrix.isNull()) {
            size_t c = 1;
            for (const auto& l : s.matrix) c *= l.isArray() ? l.size() : 1;
            how += "  matrix of " + std::to_string(c);
        }
        if (s.repeat.on) how += "  repeat" + (s.repeat.until.empty() ? "" : " until " + trimmed(s.repeat.until)) + " (max " + toText(resolve(s.repeat.max, look)) + ")";
        if (s.retry.times) how += "  retry " + std::to_string(s.retry.times);
        if (s.timeoutMs) how += "  timeout " + formatDuration((double)s.timeoutMs);
        for (size_t m = 0; m < s.models.size(); ++m) how += (m ? " → " : "  on ") + s.models[m];
        out += how + "\n";
        for (const auto& [name, k] : blocksOf(s)) {
            if (!name.empty()) out += pad + "    " + name + ":\n";
            planBlock(*k, look, pad + (name.empty() ? "    " : "      "), out);
        }
    }
}

std::string planText(const Definition& d, const Json::Value& input) {
    const Json::Value in = d.input.isObject() ? fit(input, d.input) : input;
    const Lookup look = [&](const std::string& n, Json::Value& out) {
        if (n != "input") return false;
        out = in;
        return true;
    };
    std::string out;
    planBlock(d.steps, look, "", out);
    for (const auto& [name, b] : {std::pair<std::string, const Block*>{"catch", &d.onCatch}, {"finally", &d.onFinally}})
        if (!b->empty()) {
            out += name + ":\n";
            planBlock(*b, look, "  ", out);
        }
    return out;
}

}  // namespace leviathan::workflows
