#pragma once
// Background exec session registry — non-blocking child process sessions with
// bounded output buffers, stop/kill propagation, and list/status.
#include <json/json.h>

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "../../utils/process.hpp"

namespace leviathan::tools::builtins {

class BackgroundExec {
   public:
    struct Session {
        std::string id;
        std::string label;
        std::mutex mu;
        std::string stdoutText;
        std::string stderrText;
        bool done = false;
        bool cancelled = false;
        bool timedOut = false;
        int exitCode = -1;
        int termSignal = 0;
        long long elapsedMs = 0;
        std::shared_ptr<std::atomic<bool>> stop;
        std::thread worker;
        int64_t startedMs = 0;
        size_t stdoutTotal = 0;
        size_t stderrTotal = 0;
    };

    static BackgroundExec& instance() {
        static BackgroundExec mgr;
        return mgr;
    }

    std::string start(const process::Spec& baseSpec, std::string& err) {
        auto st = std::make_shared<Session>();
        st->id = "bg-" + std::to_string(++nextId_);
        st->label = baseSpec.shell ? baseSpec.command : (!baseSpec.argv.empty() ? baseSpec.argv[0] : "process");
        st->stop = std::make_shared<std::atomic<bool>>(false);
        st->startedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count();
        process::Spec spec = baseSpec;
        spec.onOutput = [st](const char* data, size_t size, bool stderrStream) {
            if (!data || size == 0) return;
            std::lock_guard<std::mutex> lk(st->mu);
            constexpr size_t kCap = 256 * 1024;
            std::string& dst = stderrStream ? st->stderrText : st->stdoutText;
            dst.append(data, size);
            if (dst.size() > kCap) dst.erase(0, dst.size() - kCap);
            if (stderrStream) st->stderrTotal += size; else st->stdoutTotal += size;
        };
        spec.shouldStop = [stop = st->stop]() { return stop->load(std::memory_order_acquire); };
        if (spec.timeoutMs <= 0) spec.timeoutMs = 24 * 60 * 60 * 1000;  // 24h safety
        st->worker = std::thread([st, spec]() {
            process::Result pr = process::run(spec);
            std::lock_guard<std::mutex> lk(st->mu);
            if (st->stdoutText.empty() && !pr.stdoutText.empty())
                st->stdoutText = std::move(pr.stdoutText);
            if (st->stderrText.empty() && !pr.stderrText.empty())
                st->stderrText = std::move(pr.stderrText);
            if (st->stdoutTotal == 0) st->stdoutTotal = pr.stdoutText.size();
            if (st->stderrTotal == 0) st->stderrTotal = pr.stderrText.size();
            st->exitCode = pr.exitCode;
            st->termSignal = pr.termSignal;
            st->cancelled = pr.cancelled;
            st->timedOut = pr.timedOut;
            st->elapsedMs = pr.elapsedMs;
            st->done = true;
        });
        {
            std::lock_guard<std::mutex> lk(mu_);
            sessions_[st->id] = st;
        }
        return st->id;
    }

    Json::Value list() const {
        Json::Value out(Json::arrayValue);
        std::lock_guard<std::mutex> lk(mu_);
        for (const auto& [id, st] : sessions_) {
            Json::Value o(Json::objectValue);
            o["session_id"] = id;
            o["command"] = st->label;
            std::lock_guard<std::mutex> slk(st->mu);
            o["running"] = !st->done;
            o["done"] = st->done;
            o["exit_code"] = st->exitCode;
            o["elapsed_ms"] = static_cast<Json::Int64>(st->elapsedMs);
            o["stdout_bytes"] = static_cast<Json::UInt64>(st->stdoutText.size());
            o["stderr_bytes"] = static_cast<Json::UInt64>(st->stderrText.size());
            out.append(o);
        }
        return out;
    }

    Json::Value output(const std::string& id, int tailLines = 0, const std::string& pattern = "") const {
        Json::Value r(Json::objectValue);
        std::shared_ptr<Session> st;
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = sessions_.find(id);
            if (it != sessions_.end()) st = it->second;
        }
        if (!st) {
            r["success"] = false;
            r["error"] = "unknown background session: " + id;
            return r;
        }
        std::lock_guard<std::mutex> slk(st->mu);
        auto filter = [&](const std::string& text) {
            if (text.empty()) return std::string();
            std::istringstream ss(text);
            std::vector<std::string> lines;
            std::string line;
            while (std::getline(ss, line)) lines.push_back(line);
            if (!pattern.empty()) {
                std::vector<std::string> hit;
                for (const auto& l : lines)
                    if (l.find(pattern) != std::string::npos) hit.push_back(l);
                lines = std::move(hit);
            }
            if (tailLines > 0 && static_cast<int>(lines.size()) > tailLines)
                lines.erase(lines.begin(), lines.end() - tailLines);
            std::ostringstream os;
            for (const auto& l : lines) os << l << "\n";
            return os.str();
        };
        std::string outText = filter(st->stdoutText);
        std::string errText = filter(st->stderrText);
        r["success"] = true;
        r["session_id"] = id;
        r["done"] = st->done;
        r["running"] = !st->done;
        r["exit_code"] = st->exitCode;
        r["cancelled"] = st->cancelled;
        r["timed_out"] = st->timedOut;
        r["elapsed_ms"] = static_cast<Json::Int64>(st->elapsedMs);
        r["stdout"] = outText;
        r["stderr"] = errText;
        r["output"] = outText + (errText.empty() ? "" : ("\n[stderr]\n" + errText));
        r["stdout_bytes"] = static_cast<Json::UInt64>(st->stdoutText.size());
        r["stderr_bytes"] = static_cast<Json::UInt64>(st->stderrText.size());
        return r;
    }

    Json::Value kill(const std::string& id, bool removeAfter = false) {
        std::shared_ptr<Session> st;
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = sessions_.find(id);
            if (it != sessions_.end()) st = it->second;
        }
        Json::Value r(Json::objectValue);
        if (!st) {
            r["success"] = false;
            r["error"] = "unknown background session: " + id;
            return r;
        }
        st->stop->store(true, std::memory_order_release);
        if (st->worker.joinable()) st->worker.join();
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (removeAfter) sessions_.erase(id);
        }
        r["success"] = true;
        r["session_id"] = id;
        r["killed"] = true;
        r["done"] = true;
        return r;
    }

    bool exists(const std::string& id) const {
        std::lock_guard<std::mutex> lk(mu_);
        return sessions_.count(id) > 0;
    }

    ~BackgroundExec() {
        std::vector<std::shared_ptr<Session>> all;
        {
            std::lock_guard<std::mutex> lk(mu_);
            for (auto& [id, st] : sessions_) all.push_back(st);
        }
        for (auto& st : all) st->stop->store(true, std::memory_order_release);
        for (auto& st : all)
            if (st->worker.joinable()) st->worker.join();
    }

   private:
    BackgroundExec() = default;
    mutable std::mutex mu_;
    std::map<std::string, std::shared_ptr<Session>> sessions_;
    int nextId_ = 0;
};

std::string execOutput(const Json::Value& p);
std::string execKill(const Json::Value& p);
std::string execSessions(const Json::Value& p);

}  // namespace leviathan::tools::builtins
