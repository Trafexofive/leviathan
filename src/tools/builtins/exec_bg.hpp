#pragma once
// Background exec sessions: children that outlive the tool call that started
// them, with a bounded output buffer, status and stop. All of them end with us.
#include <json/json.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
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
        // Takes the operator's secrets out of what it printed (core/secrets.hpp).
        std::function<std::string(std::string, bool)> clean;
        std::chrono::steady_clock::time_point started;
        std::atomic<bool> stop{false};
        std::thread worker;

        std::mutex mu;  // guards everything below
        std::condition_variable changed;
        std::string text;  // stdout and stderr, as they came
        size_t cut = 0;    // bytes dropped from the front of `text`
        size_t stdoutTotal = 0, stderrTotal = 0;
        bool done = false, cancelled = false, timedOut = false;
        int exitCode = -1, termSignal = 0;
        long long elapsedMs = 0;

        long long ageMs() const;
        std::string shown() const { return clean(text, !done); }  // lock held
    };

    static BackgroundExec& instance();
    Json::Value start(const process::Spec& spec);
    // The session `p` names, or null with a reason that lists the ones there are.
    std::shared_ptr<Session> find(const Json::Value& p, std::string& err) const;
    std::vector<std::shared_ptr<Session>> all() const;
    Json::Value list() const;  // one object per session, oldest first
    void forget(const std::string& id);
    ~BackgroundExec();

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
