#pragma once
// What the workflow page shows, without the drawing: the file, its saved runs,
// one of them as it grows, what is selected and the form in front of a run.
//
// Runs are read from disk, whoever started them: the page, an agent, a shell.
// Only text that is still streaming comes from memory.
#include <json/json.h>

#include <map>
#include <string>
#include <vector>

#include "src/workflows/definition.hpp"
#include "src/workflows/store.hpp"

namespace leviathan::ui::flow {

namespace wf = leviathan::workflows;

enum class Look { Idle, Running, Ok, Fail, Skip, Wait, Undone };

struct StepState {
    std::string t;  // the last thing that happened: start, ok, fail, skip, reuse, wait, undone
    std::string verb, text, label;
    double at = 0, ms = 0;
    int tries = 0;
    Json::Value given, record;
    std::vector<std::string> notes;
    Look look() const;
};

// One saved run.
class RunView {
   public:
    void open(const std::string& id);
    bool poll();  // true when it grew
    void clear() { *this = RunView(); }

    std::string id;
    wf::RunInfo info;
    std::map<std::string, StepState> steps;                 // by key: "loop#2/tests"
    std::map<std::string, std::vector<std::string>> keys;   // by path: "loop/tests"
    std::vector<std::string> notes;
    int version = 0;

    bool live() const { return info.status == "running"; }
    std::vector<std::string> items(const std::string& path) const;  // keys, one per item or round
    const StepState* at(const std::string& path, int item = -1) const;  // -1: the latest, or the one that failed
    Look look(const std::string& path) const;
    int planned(const std::string& path) const;  // items a loop was given, 0 when it is none
    double elapsedMs() const;

   private:
    long long offset_ = 0;
    void take(const Json::Value& line);
    void closeRound(const std::string& key, const std::string& how, double at);
};

struct Field {
    std::string name, type, about, text, error;
    std::vector<std::string> choices;
    Json::Value schema;
    bool required = false;
};

struct Form {
    enum class For { Run, Answer };
    bool open = false;
    For what = For::Run;
    std::string title, show;
    std::vector<Field> fields;
    int at = 0;       // the field; fields.size() is the button
    size_t cursor = 0;
    double openedAt = 0;
    bool valid() const;
    Json::Value values() const;
    void check();
};

enum class Pane { Runs, Graph, Step };
enum class Shape { Flow, Timeline, Outline };
const char* shapeName(Shape s);

inline const char* const kIn = "$input";    // the two ends of the graph can be selected too
inline const char* const kOut = "$output";

struct View {
    std::string path;
    wf::DefinitionPtr file;   // as it is on disk now
    wf::DefinitionPtr def;    // what is drawn: the file, or what it was when the run started
    bool edited = false;      // those two differ
    std::vector<wf::RunInfo> runs;
    int run = -1;             // index in runs, -1: no run, only the file
    RunView now, before;      // `before` is set while comparing
    bool comparing = false;

    Pane pane = Pane::Graph;
    Shape shape = Shape::Flow;
    std::string selected = kIn;
    int item = -1;            // of a loop, -1: whichever matters
    int scroll = 0;
    bool whole = false;       // the inspector has the page
    bool follow = false;      // pick the next run that starts
    std::string planned;      // the dry run, shown in the inspector
    Form form;
    std::map<std::string, std::string> said;  // streaming text, by key

    void open(const std::string& workflowFile);
    bool tick(double now);    // reads what changed, a few times a second
    void pick(int index);     // a run
    void followNext();        // shows the next run as soon as it exists
    void watch();             // the run shown goes on: look at it again
    void compare();           // with the one before it
    const wf::Step* step(const std::string& path) const;
    std::vector<std::string> order() const;  // selectable paths, top to bottom
    void openRunForm(double now);
    void openAnswerForm(double now);
    // Agents, tools, relics, feeds and workflows its steps name, in order.
    std::vector<std::pair<std::string, std::string>> members() const;

   private:
    double listed_ = 0, polled_ = 0, stamped_ = 0;
    long long stamp_ = 0;
    double followFrom_ = 0;
    std::string dirStamp_;
    void reload();
    void drawn();
    friend struct ViewAccess;
};

std::string ago(double unixSeconds);
std::string spent(const wf::RunInfo& r);
std::string prettyValue(const Json::Value& v);

}  // namespace leviathan::ui::flow
