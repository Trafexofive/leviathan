// Background exec builtins: exec_output / exec_kill / exec_sessions.
#include "exec_bg.hpp"

#include <csignal>
#include <cstring>

#include "common.hpp"
#include "src/core/secrets.hpp"

namespace leviathan::tools::builtins {

static std::string span(long long ms) {
    const long long s = ms / 1000;
    if (s < 1) return std::to_string(ms) + " ms";
    if (s < 60) return std::to_string(s) + " s";
    if (s < 3600) return std::to_string(s / 60) + " min " + std::to_string(s % 60) + " s";
    return std::to_string(s / 3600) + " h " + std::to_string(s / 60 % 60) + " min";
}

// "running for 3 s", "exited 0 after 2 min 4 s". Session lock held.
static std::string stateLine(const BackgroundExec::Session& st) {
    if (!st.done) return "running for " + span(st.ageMs());
    const std::string after = " after " + span(st.elapsedMs);
    if (st.cancelled) return "stopped" + after;
    if (st.timedOut) return "timed out" + after;
    if (st.termSignal) return "killed by signal " + std::to_string(st.termSignal) + after;
    return "exited " + std::to_string(st.exitCode) + after;
}

static void fillState(Json::Value& r, const BackgroundExec::Session& st) {
    r["session_id"] = st.id;
    r["command"] = st.label;
    r["running"] = !st.done;
    r["done"] = st.done;
    if (st.done) r["exited_with"] = st.exitCode;
    r["cancelled"] = st.cancelled;
    r["timed_out"] = st.timedOut;
    r["elapsed_ms"] = static_cast<Json::Int64>(st.done ? st.elapsedMs : st.ageMs());
    r["stdout_bytes"] = static_cast<Json::UInt64>(st.stdoutTotal);
    r["stderr_bytes"] = static_cast<Json::UInt64>(st.stderrTotal);
}

BackgroundExec& BackgroundExec::instance() {
    static BackgroundExec mgr;
    return mgr;
}

long long BackgroundExec::Session::ageMs() const {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started)
        .count();
}

Json::Value BackgroundExec::start(const process::Spec& baseSpec) {
    auto st = std::make_shared<Session>();
    st->label = baseSpec.command;
    if (!baseSpec.shell) {
        st->label.clear();
        for (const auto& a : baseSpec.argv) st->label += (st->label.empty() ? "" : " ") + a;
    }
    SecretVault none;
    SecretVault* vault = tlsRunControl ? tlsRunControl->secrets.load(std::memory_order_acquire) : nullptr;
    st->clean = (vault ? vault : &none)->cleaner();
    st->label = st->clean(st->label, false);
    st->started = std::chrono::steady_clock::now();
    process::Spec spec = baseSpec;
    spec.onOutput = [st](const char* data, size_t size, bool stderrStream) {
        std::lock_guard<std::mutex> lk(st->mu);
        constexpr size_t kCap = 256 * 1024;
        // One buffer, in the order it was written.
        st->text.append(data, size);
        if (st->text.size() > kCap * 2) {
            size_t cut = st->text.size() - kCap;
            const size_t nl = st->text.find('\n', cut);
            if (nl != std::string::npos) cut = nl + 1;
            st->text.erase(0, cut);
            st->cut += cut;
        }
        (stderrStream ? st->stderrTotal : st->stdoutTotal) += size;
    };
    spec.maxStdout = spec.maxStderr = 4096;  // the buffer above is the one that is read
    spec.shouldStop = [st] { return st->stop.load(std::memory_order_acquire); };
    {
        std::lock_guard<std::mutex> lk(mu_);
        st->id = "bg-" + std::to_string(++nextId_);
        sessions_[st->id] = st;
    }
    st->worker = std::thread([st, spec] {
        const process::Result pr = process::run(spec);
        std::lock_guard<std::mutex> lk(st->mu);
        st->exitCode = pr.exitCode;
        st->termSignal = pr.termSignal;
        st->cancelled = pr.cancelled;
        st->timedOut = pr.timedOut;
        st->elapsedMs = pr.elapsedMs;
        st->done = true;
        st->changed.notify_all();
    });

    // A typo or a taken port dies at once. Say so now instead of "running".
    std::unique_lock<std::mutex> lk(st->mu);
    st->changed.wait_for(lk, std::chrono::milliseconds(300), [&] { return st->done; });
    Json::Value r(Json::objectValue);
    fillState(r, *st);
    r["success"] = !st->done || st->exitCode == 0;
    r["output"] = st->id + " " + stateLine(*st) + "\n" +
                  (st->done ? st->shown()
                            : "exec_output {\"session_id\": \"" + st->id + "\"} reads it, exec_kill stops it");
    if (st->done && st->exitCode != 0) r["error"] = "it ended right away: " + stateLine(*st);
    return r;
}

std::shared_ptr<BackgroundExec::Session> BackgroundExec::find(const Json::Value& p, std::string& err) const {
    std::string id = argStr(p, {"session_id", "id"});
    if (!id.empty() && id.find_first_not_of("0123456789") == std::string::npos) id = "bg-" + id;
    std::lock_guard<std::mutex> lk(mu_);
    // With one session there is no doubt which is meant.
    if (id.empty() && sessions_.size() == 1) return sessions_.begin()->second;
    auto it = sessions_.find(id);
    if (it != sessions_.end()) return it->second;
    err = id.empty() ? "session_id is required" : "no background session " + id;
    if (sessions_.empty()) err += ". None was started";
    else err += ". There is:";
    for (const auto& [name, st] : sessions_) err += " " + name;
    return nullptr;
}

std::string execOutput(const Json::Value& p) {
    std::string err;
    auto st = BackgroundExec::instance().find(p, err);
    if (!st) return jsonErr(err);
    const int tail = argInt(p, {"tail_lines", "tail"}, 0);
    const std::string pattern = argStr(p, {"pattern"});

    std::lock_guard<std::mutex> lk(st->mu);
    std::vector<std::string> lines;
    std::istringstream ss(st->shown());
    for (std::string line; std::getline(ss, line);)
        if (pattern.empty() || line.find(pattern) != std::string::npos) lines.push_back(line);
    const size_t from = tail > 0 && lines.size() > static_cast<size_t>(tail) ? lines.size() - static_cast<size_t>(tail) : 0;
    std::string body;
    if (st->cut && !from) body += note(humanBytes(st->cut) + " of older output is gone");
    for (size_t i = from; i < lines.size(); ++i) body += lines[i] + "\n";
    if (lines.empty())
        body += st->text.empty() ? "(no output yet)\n" : "(no line contains \"" + pattern + "\")\n";

    Json::Value r(Json::objectValue);
    fillState(r, *st);
    r["success"] = true;
    r["output"] = st->id + " " + stateLine(*st) + "\n" + body;
    return jsonStr(r);
}

std::string execKill(const Json::Value& p) {
    auto& mgr = BackgroundExec::instance();
    std::string err;
    auto st = mgr.find(p, err);
    if (!st) return jsonErr(err);
    bool was;
    {
        std::lock_guard<std::mutex> lk(st->mu);
        was = !st->done;
    }
    st->stop.store(true, std::memory_order_release);
    {
        std::unique_lock<std::mutex> lk(st->mu);
        st->changed.wait_for(lk, std::chrono::seconds(5), [&] { return st->done; });
    }
    Json::Value r(Json::objectValue);
    std::unique_lock<std::mutex> lk(st->mu);
    fillState(r, *st);
    r["success"] = st->done;
    r["killed"] = was && st->cancelled;
    r["output"] = st->id + (was && st->cancelled ? " stopped after " + span(st->elapsedMs)
                                                 : " had already " + stateLine(*st));
    if (!st->done) r["error"] = st->id + " doesn't stop";
    lk.unlock();
    if (argBool(p, {"remove"}, false) && r["success"].asBool()) mgr.forget(st->id);
    return jsonStr(r);
}

Json::Value BackgroundExec::list() const {
    Json::Value out(Json::arrayValue);
    for (const auto& st : all()) {
        std::lock_guard<std::mutex> lk(st->mu);
        Json::Value o(Json::objectValue);
        fillState(o, *st);
        o["exit_code"] = st->exitCode;
        o["state"] = stateLine(*st);
        out.append(o);
    }
    return out;
}

std::string execSessions(const Json::Value&) {
    Json::Value r(Json::objectValue);
    r["success"] = true;
    r["sessions"] = BackgroundExec::instance().list();
    std::string out;
    for (const auto& s : r["sessions"])
        out += s["session_id"].asString() + "  " + s["state"].asString() + "  $ " + s["command"].asString() + "\n";
    r["output"] = out.empty() ? "no background sessions" : out;
    return jsonStr(r);
}

std::vector<std::shared_ptr<BackgroundExec::Session>> BackgroundExec::all() const {
    std::vector<std::shared_ptr<Session>> out;
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& [id, st] : sessions_) out.push_back(st);
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a->started < b->started; });
    return out;
}

void BackgroundExec::forget(const std::string& id) {
    std::shared_ptr<Session> st;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = sessions_.find(id);
        if (it == sessions_.end()) return;
        st = it->second;
        sessions_.erase(it);
    }
    if (st->worker.joinable()) st->worker.join();
}

BackgroundExec::~BackgroundExec() {
    for (const auto& st : all()) st->stop.store(true, std::memory_order_release);
    for (const auto& st : all())
        if (st->worker.joinable()) st->worker.join();
}

}  // namespace leviathan::tools::builtins
