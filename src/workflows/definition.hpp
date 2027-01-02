#pragma once
// A workflow as it was read from its file. docs/WORKFLOWS.md is the reference.
//
// Both spellings of the file end up here: the current one, and the older list
// of `id:`/`type:` steps, which the loader rewrites (Step::older keeps its
// looser text rules).
#include <json/json.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace leviathan::workflows {

struct Step;

struct Block {
    enum class Mode { Serial, Parallel, Race };
    Mode mode = Mode::Serial;
    std::vector<Step> steps;
    bool lenient = false;  // older `parallel`: a failing branch is only noted
    bool empty() const { return steps.empty(); }
};

enum class Verb {
    Run, Tool, Agent, Llm, Ask, Workflow, Relic, Feed, Emit, Wait, Set, Group, If, Switch, Return, Fail
};
const char* verbName(Verb v);

struct Retry {
    int times = 0;  // attempts after the first
    long long waitMs = 0;
    double backoff = 1;
    std::string when;
};

struct Repeat {
    bool on = false;
    std::string until;       // empty: a fixed number of rounds
    Json::Value max = 100;   // number or expression
    long long everyMs = 0;
    bool testFirst = false;  // older `loop` looks before its first round
};

struct Cache {
    bool on = false;
    std::vector<std::string> files;
    long long forMs = 0;  // 0: no end
};

struct Limits {
    long long timeMs = 0, tokens = 0;
    double cost = 0;
    int turns = 0, atOnce = 0;
};

struct Step {
    std::string id;
    std::string title;
    int line = 0;
    bool older = false;

    Verb verb = Verb::Run;
    std::string target;   // tool, agent, relic.endpoint, feed, event, workflow
    std::string text;     // script, prompt, question, condition, message
    Json::Value with;     // params, payload, values to set or return
    Block body;           // group, then
    Block otherwise;      // else
    std::vector<std::pair<std::string, Block>> cases;

    // How it runs
    std::string shell, cwd, stdinText;
    Json::Value env;
    std::string system, session, show;
    std::vector<std::string> models, tools, files;
    bool toolsGiven = false;
    std::vector<std::string> options;
    std::string fallback;      // ask: default
    bool hasFallback = false;
    long long escalateMs = 0;
    Block escalate;
    Json::Value returns;       // schema, null when none
    int repair = 2;
    Limits limits;
    Json::Value sandbox;

    // When, how often
    std::optional<std::vector<std::string>> needs;
    std::string when;
    Json::Value each;
    std::string as = "item";
    Json::Value matrix, except;
    Json::Value atOnce;
    Repeat repeat;
    std::string accVar, accStart;  // older `reduce`

    // When it goes wrong
    Retry retry;
    long long timeoutMs = 0;
    bool goOn = false;  // on_fail: continue
    Block onCatch, onFinally, undo;

    // What is kept
    Cache cache;
    std::string lock;
    long long lockWaitMs = 0;
    std::vector<std::string> artifacts;
    std::string write;
    Json::Value remember;
    std::string alias;  // older `response_var`

    bool isGroup() const { return verb == Verb::Group || verb == Verb::If || verb == Verb::Switch; }
    bool loops() const { return !each.isNull() || !matrix.isNull() || repeat.on; }
    // What the verb works on, for a list or a node: the tool, the command's first line, the question.
    std::string subject() const;
    const char* kind() const;  // the word in the file: "run", "parallel"
};

struct Trigger {
    enum class Kind { Every, Cron, Feed, Event, Workflow, Files };
    Kind kind = Kind::Every;
    std::string what;     // cron line, feed, event pattern, workflow
    long long everyMs = 0;
    std::vector<std::string> files;
    std::string changes, when;
    Json::Value input;
    int line = 0;
};

struct Secret {
    std::string name, env, command, file;
};

struct TestCase {
    std::string name;
    Json::Value input, mock, expect, state;
    int line = 0;
};

struct Problem {
    int line = 0;
    bool fatal = true;
    std::string text;
};

struct Definition {
    std::string path;
    std::string name, version, summary, description;
    std::vector<std::string> tags;
    bool older = false;

    Json::Value input;                                   // schema
    Json::Value outputSchema;                            // types of typed outputs
    std::vector<std::pair<std::string, Json::Value>> output;
    std::vector<std::pair<std::string, Json::Value>> vars;
    std::map<std::string, int> lines;                    // of outputs and vars, for what is wrong in one
    std::map<std::string, std::vector<std::string>> models;
    std::map<std::string, Json::Value> modelDetails;     // alias -> {provider, model, temperature...}
    std::vector<Secret> secrets;
    Limits limits;
    Json::Value sandbox;
    std::string lockKey, whenBusy = "wait";              // concurrency

    std::map<std::string, std::vector<std::string>> imports;  // tools, agents, relics, feeds, workflows
    std::vector<Trigger> triggers;
    Block steps, onCatch, onFinally;
    std::vector<TestCase> tests;

    std::vector<Problem> problems;
    bool valid() const;
    std::string problemText() const;  // "file:12: ..." per line
    int stepCount() const;
};

// Every step in a block and below, parents first. `fn(step, path, depth)`.
// Paths are how runs and the page name steps: "loop/fix", "merge/undo/back".
using StepVisitor = std::function<void(const Step&, const std::string& path, int depth)>;
void visitSteps(const Block& b, const StepVisitor& fn, const std::string& under = "", int depth = 0);
void visitSteps(const Definition& d, const StepVisitor& fn);
// The groups a step holds, with the name they have in a path ("" for its body).
std::vector<std::pair<std::string, const Block*>> blocksOf(const Step& s);

using DefinitionPtr = std::shared_ptr<const Definition>;

}  // namespace leviathan::workflows
