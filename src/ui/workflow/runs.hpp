#pragma once
// Workflows this window started. Each runs on its own thread, so several go at
// once and none cares which page is open. What they do is read from disk like
// any other run; only text that is still arriving is kept here.
#include <json/json.h>

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "src/workflows/store.hpp"

namespace leviathan::ui::flow {

struct Start {
    std::string path;
    Json::Value input;
    std::string resume, from;                    // a run to take on, and where
    std::map<std::string, Json::Value> answers;  // to what that run asked
    std::string provider, model;                 // for steps that name none
    std::function<Json::Value(const Json::Value&)> ask;
    std::function<void()> hush;                  // takes its question down
};

struct LiveRun {
    std::string path, name, id, step;
    double since = 0;
    int done = 0, all = 0;
    bool asks = false, stopping = false;
};

struct EndedRun {
    std::string path, name, id, status, error;
    double ms = 0;
};

class Runs {
   public:
    Runs();
    ~Runs();
    std::string start(Start s);  // why it cannot, or nothing
    std::vector<LiveRun> live() const;
    bool any() const;
    bool running(const std::string& path) const;
    void stop(const std::string& path = "");  // "": all of them
    void finish();                            // stops all and waits for them
    bool said(const std::string& id, std::map<std::string, std::string>& out) const;
    std::vector<EndedRun> ended();            // since the last time it was asked
    std::string last() const;                 // the file that was started last

   private:
    struct Job;
    mutable std::mutex mu_;
    std::vector<std::shared_ptr<Job>> jobs_;
    std::vector<EndedRun> ended_;
    std::string last_;
    void reap();
};

// Saved runs of every workflow, for lists. Reads the disk at most once a second.
class RunIndex {
   public:
    const std::vector<workflows::RunInfo>& of(const std::string& name);
    bool tick(double now);  // true when something changed

   private:
    double read_ = -10;
    std::string stamp_;
    std::map<std::string, std::vector<workflows::RunInfo>> by_;
};

}  // namespace leviathan::ui::flow
