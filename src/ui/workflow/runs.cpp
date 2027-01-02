#include "runs.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <thread>

#include "src/core/workflow_host.hpp"
#include "src/workflows/library.hpp"
#include "src/workflows/runner.hpp"

namespace leviathan::ui::flow {

namespace wf = leviathan::workflows;

struct Runs::Job {
    mutable std::mutex mu;
    LiveRun now;
    std::map<std::string, std::string> said;
    std::atomic<bool> stop{false}, over{false};
    std::function<void()> hush;
    std::thread thread;
};

Runs::Runs() = default;
Runs::~Runs() { finish(); }

// Joins what is over. The caller holds mu_.
void Runs::reap() {
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        if (!(*it)->over) { ++it; continue; }
        if ((*it)->thread.joinable()) (*it)->thread.join();
        it = jobs_.erase(it);
    }
}

std::string Runs::start(Start s) {
    const auto def = wf::Library::instance().load(s.path);
    if (!def) return "cannot read " + s.path;
    if (!def->valid()) return "the file does not load";
    auto job = std::make_shared<Job>();
    job->now.path = s.path;
    job->now.name = def->name;
    job->now.since = wf::nowSeconds();
    job->hush = s.hush;
    wf::visitSteps(def->steps, [&](const wf::Step& st, const std::string&, int) { job->now.all += !st.isGroup(); });

    std::lock_guard<std::mutex> lock(mu_);
    reap();
    last_ = s.path;
    jobs_.push_back(job);
    job->thread = std::thread([this, job, def, s = std::move(s)] {
        EndedRun end;
        end.path = s.path;
        end.name = def->name;
        try {
            WorkflowHostOptions o;
            o.provider = s.provider;
            o.model = s.model;
            if (s.ask)
                o.ask = [&](const Json::Value& params) {
                    { std::lock_guard<std::mutex> l(job->mu); job->now.asks = true; }
                    const Json::Value r = s.ask(params);
                    { std::lock_guard<std::mutex> l(job->mu); job->now.asks = false; }
                    return r;
                };
            const auto host = makeWorkflowHost(def, o);
            wf::RunOptions run;
            run.input = s.input;
            run.resume = s.resume;
            run.from = s.from;
            run.answers = s.answers;
            run.cancelled = [&] { return job->stop.load(); };
            run.onEvent = [&](const wf::Event& e) {
                using K = wf::Event::Kind;
                std::lock_guard<std::mutex> l(job->mu);
                if (e.kind == K::Run) { if (!e.key.empty()) job->now.id = e.key; return; }
                if (e.kind == K::Say) {
                    auto& t = job->said[e.key];
                    t += e.text;
                    if (t.size() > 64 * 1024) t.erase(0, t.size() - 48 * 1024);
                    return;
                }
                if (!e.step || e.step->isGroup()) return;
                if (e.kind == K::Start) { job->now.step = e.step->title.empty() ? e.step->id : e.step->title; job->said.erase(e.key); }
                else if (e.kind == K::Ok || e.kind == K::Skip || e.kind == K::Reuse || e.kind == K::Fail)
                    job->now.done = std::min(job->now.all, job->now.done + 1);
            };
            const auto r = wf::runWorkflow(def, *host, run);
            end.id = r.id;
            end.status = r.status;
            end.error = r.error;
            end.ms = r.ms;
        } catch (const std::exception& e) {
            end.status = "failed";
            end.error = e.what();
        }
        { std::lock_guard<std::mutex> l(mu_); ended_.push_back(end); }
        job->over = true;
    });
    return "";
}

std::vector<LiveRun> Runs::live() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<LiveRun> out;
    for (const auto& j : jobs_) {
        if (j->over) continue;
        std::lock_guard<std::mutex> l(j->mu);
        out.push_back(j->now);
        out.back().stopping = j->stop;
    }
    return out;
}

bool Runs::any() const {
    std::lock_guard<std::mutex> lock(mu_);
    return std::any_of(jobs_.begin(), jobs_.end(), [](const auto& j) { return !j->over; });
}

bool Runs::running(const std::string& path) const {
    std::lock_guard<std::mutex> lock(mu_);
    return std::any_of(jobs_.begin(), jobs_.end(), [&](const auto& j) { return !j->over && j->now.path == path; });
}

void Runs::stop(const std::string& path) {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& j : jobs_) {
        if (j->over || !(path.empty() || j->now.path == path)) continue;
        j->stop = true;
        std::lock_guard<std::mutex> l(j->mu);
        if (j->now.asks && j->hush) j->hush();  // it waits for an answer, not for a flag
    }
}

void Runs::finish() {
    stop();
    std::vector<std::shared_ptr<Job>> all;
    { std::lock_guard<std::mutex> lock(mu_); all.swap(jobs_); }  // a thread takes mu_ on its way out
    for (const auto& j : all) if (j->thread.joinable()) j->thread.join();
}

bool Runs::said(const std::string& id, std::map<std::string, std::string>& out) const {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& j : jobs_) {
        std::lock_guard<std::mutex> l(j->mu);
        if (j->now.id != id) continue;
        if (out == j->said) return false;
        out = j->said;
        return true;
    }
    return false;
}

std::vector<EndedRun> Runs::ended() {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<EndedRun> out;
    out.swap(ended_);
    return out;
}

std::string Runs::last() const {
    std::lock_guard<std::mutex> lock(mu_);
    return last_;
}

const std::vector<wf::RunInfo>& RunIndex::of(const std::string& name) { return by_[name]; }

bool RunIndex::tick(double now) {
    if (now - read_ < 1) return false;
    read_ = now;
    struct stat st {};
    const std::string dir = wf::storeRoot() + "/runs";
    const std::string stamp = ::stat(dir.c_str(), &st) == 0 ? std::to_string(st.st_mtim.tv_sec) + "." + std::to_string(st.st_mtim.tv_nsec) : "";
    bool changed = false;
    if (stamp != stamp_) {
        stamp_ = stamp;
        by_.clear();
        for (auto& r : wf::listRuns("", 400)) by_[r.workflow].push_back(std::move(r));
        changed = true;
    }
    for (auto& [_, runs] : by_)
        for (auto& r : runs)
            if (r.status == "running" || r.status == "waiting") {
                const std::string was = r.status;
                wf::readRun(r.id, r);
                changed = changed || was != r.status;
            }
    return changed;
}

}  // namespace leviathan::ui::flow
