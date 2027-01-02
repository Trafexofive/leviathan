#pragma once
// Runs on disk, and the few things runs share: remembered values, cached
// answers, locks and events.
//
//   ~/.leviathan/workflows/
//     runs/<id>/run.json      what it was given, how it ended
//     runs/<id>/steps.jsonl   one line per thing that happened, answers included
//     runs/<id>/files/        artifacts
//     state/<workflow>.json   `remember:`
//     cache/<hash>.json       `cache:`
//     locks/<name>            `lock:`, `concurrency:`
//     events.jsonl            `emit:`
#include <json/json.h>

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace leviathan::workflows {

std::string storeRoot();
std::string isoTime(double unixSeconds);
double nowSeconds();

// Writes go through the mask: a secret's value never reaches the disk.
class RunLog {
   public:
    static std::shared_ptr<RunLog> create(const std::string& workflow);
    static std::shared_ptr<RunLog> open(const std::string& id);

    const std::string& id() const { return id_; }
    const std::string& dir() const { return dir_; }
    void mask(const std::string& secret);
    std::string masked(std::string text) const;
    void meta(const Json::Value& v);   // run.json, replaced in one move
    void line(const Json::Value& v);   // steps.jsonl

   private:
    std::string id_, dir_;
    mutable std::mutex mu_;
    std::vector<std::string> secrets_;
};

struct RunInfo {
    std::string id, workflow, path, status, error, startedBy, parent;
    double started = 0, ms = 0;
    long long tokens = 0;
    double cost = 0;
    Json::Value meta;
};
// When a process began, as the kernel counts it: with its pid, a name nothing
// else gets. 0 when it is gone, a zombie nobody has collected included.
long long processBirth(int pid);
// Newest first. `status` of a run whose process is gone reads as "cut off".
std::vector<RunInfo> listRuns(const std::string& workflow = "", size_t limit = 100);
bool readRun(const std::string& id, RunInfo& out);
std::vector<Json::Value> readLines(const std::string& id);
// "last", a prefix, or a whole id.
std::string resolveRunId(const std::string& given, const std::string& workflow = "");
void pruneRuns(size_t keep = 500);
// Asks a run in any process to stop. It looks for this a few times a second.
void requestStop(const std::string& id);
// Stops what scripts of these steps left running when the run itself was killed.
int stopLeftovers(const std::string& run, const std::vector<std::string>& keys);

Json::Value loadState(const std::string& workflow);
void saveState(const std::string& workflow, const Json::Value& add);

bool loadCache(const std::string& key, long long maxAgeMs, Json::Value& out);
void saveCache(const std::string& key, const Json::Value& v);

// Held until destroyed, across processes. `wait` is asked between tries.
class Lock {
   public:
    ~Lock();
    static std::unique_ptr<Lock> take(const std::string& name, const std::function<bool()>& keepWaiting);

   private:
    int fd_ = -1;
};

struct BusEvent {
    std::string name, workflow, run;
    double at = 0;
    Json::Value payload;
};
void announce(const BusEvent& e);
// Events after `offset`, which moves on. Start with busEnd() for new ones only.
std::vector<BusEvent> eventsSince(long long& offset);
long long busEnd();
bool eventMatches(const std::string& pattern, const std::string& name);  // `deploy.*`

bool writePrivate(const std::string& path, const std::string& text);

}  // namespace leviathan::workflows
