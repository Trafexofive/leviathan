#pragma once
// Runs a definition. One runner for the page, agents, the command line, the
// watcher and the tests in a manifest; what differs is the Host behind it.
#include <json/json.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "definition.hpp"
#include "store.hpp"

namespace leviathan::workflows {

// Why work has to stop. One chain from a step up to the run: a timeout, a spent
// budget, a sibling that failed and a person pressing stop are the same thing
// to the work below.
class Stop {
   public:
    explicit Stop(std::shared_ptr<Stop> up = nullptr) : up_(std::move(up)) {}
    void trip(const std::string& why);
    void limitTime(long long ms, const std::string& why);
    // Ends here: a cleanup step is not stopped by what it cleans up after.
    void shield() { up_ = nullptr; }

    bool stopped() const;        // here or above
    bool ownStop() const;        // here
    std::string why() const;
    void sleep(long long ms) const;  // wakes early when stopped

    // What the work below has used, against this level's limits.
    void limitUse(const Limits& l) { limits_ = l; }
    void use(long long tokens, double cost);
    long long tokens() const { return tokens_; }
    double cost() const { return cost_; }
    // The tightest thing left on the way up; 0 when there is no limit.
    long long tokensLeft() const;
    long long msLeft() const;

   private:
    std::shared_ptr<Stop> up_;
    mutable std::mutex mu_;
    std::atomic<bool> tripped_{false};
    std::string why_;
    std::chrono::steady_clock::time_point deadline_{};
    std::string lateWhy_;
    Limits limits_;
    std::atomic<long long> tokens_{0};
    double cost_ = 0;
};
using StopPtr = std::shared_ptr<Stop>;

struct Event;

// A step ready to be done: every reference is filled in.
struct Call {
    const Definition* def = nullptr;
    const Step* step = nullptr;
    std::string key;           // "loop#2/fix": where in this run
    std::string target, text;  // the tool, the prompt, the script
    Json::Value with, env;
    std::string cwd, stdinText, system, show;
    std::vector<std::string> options, files;
    std::string model;         // "provider/model" or empty for the default
    Json::Value modelDetails;
    std::string session;       // conversation to go on with; never empty for a model
    std::string again;         // not empty: the last answer did not fit, and why
    Json::Value sandbox;
    Limits limits;             // what is left for this step
    std::string runId, runDir;
    std::string childRun;      // workflow: the run to take on, when it waits for a person
    std::map<std::string, Json::Value> answers;
    int depth = 0;             // workflows inside workflows
    StopPtr stop;
    std::function<void(const std::string&)> say;  // text as it arrives
    std::function<void(const Event&)> forward;     // what happens in a workflow inside this one
};

struct Answer {
    bool ok = false;
    std::string error;
    Json::Value value;    // what `${step}` stands for
    Json::Value fields;   // read as `${step.code}`
    Json::Value raw;      // what an older file reads, when that differs
    std::string model;
    long long tokensIn = 0, tokensOut = 0;
    double cost = 0;
    bool nobody = false;  // ask: there is no one here to answer
    bool final = false;   // trying again cannot help

    static Answer fail(const std::string& why) { Answer a; a.error = why; return a; }
    static Answer good(Json::Value v) { Answer a; a.ok = true; a.value = std::move(v); return a; }
};

// Does the work of the steps that reach outside.
class Host {
   public:
    virtual ~Host() = default;
    virtual Answer perform(const Call& c) = 0;
    // The steps that use this conversation are over.
    virtual void forget(const std::string& session) { (void)session; }
    // Names this host cannot serve, one line each, before anything runs.
    virtual std::vector<std::string> missing(const Definition&) { return {}; }
};

struct Event {
    enum class Kind { Start, Sent, Say, Round, Retry, Ok, Fail, Skip, Reuse, Wait, Undone, Note, Run };
    Kind kind = Kind::Start;
    std::string key;    // "read[3]", "loop#2/tests"
    std::string path;   // "loop/tests": the step as the file has it
    const Step* step = nullptr;
    std::string text;   // streamed text, an error, a note, the item of a loop
    double ms = 0;
    Json::Value record;  // the answer; for Sent, what the step was given
};
const char* kindName(Event::Kind k);

struct RunOptions {
    Json::Value input;
    std::string startedBy = "you";
    Json::Value trigger;
    std::map<std::string, std::string> models;   // alias -> replacement, for this run
    std::map<std::string, Json::Value> answers;  // ask step -> what a person said
    std::string resume;                          // run to take on
    std::string from;                            // do this step and what follows again
    std::function<void(const Event&)> onEvent;
    std::function<bool()> cancelled;
    bool keep = true;                            // save the run
    int depth = 0;
    StopPtr under;                               // limits of the run that started this one
    // A test: answers instead of work.
    const TestCase* test = nullptr;
};

struct RunResult {
    std::string id, workflow;
    std::string status;   // succeeded, failed, cancelled, waiting
    std::string error, errorStep;
    Json::Value input, output;
    Json::Value steps;    // name -> what it answered
    std::vector<std::string> ran, skipped, undone, failed;  // step names
    std::vector<std::string> notes;
    std::string waitingFor, waitingKey;
    Json::Value waitingOptions;
    double ms = 0;
    long long tokens = 0;
    double cost = 0;

    bool ok() const { return status == "succeeded"; }
    Json::Value toJson() const;
};

RunResult runWorkflow(DefinitionPtr def, Host& host, const RunOptions& options);

// Runs the tests written in a manifest. Nothing outside is called.
struct TestResult {
    std::string name;
    bool passed = false;
    std::vector<std::string> why;
    RunResult run;
};
std::vector<TestResult> runTests(DefinitionPtr def, const std::string& only = "");

// What a run would do, as text: steps in waves, conditions and values that are
// known from the input.
std::string planText(const Definition& d, const Json::Value& input);

}  // namespace leviathan::workflows
