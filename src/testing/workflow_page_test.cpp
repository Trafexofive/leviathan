// The workflow page, played by its keys: a form, runs in the background, an
// answer, taking a run on, comparing, and the list on the hub.
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <string>

#include "src/ui/app/model_boot.hpp"
#include "src/ui/scenes/agent_scene.hpp"
#include "src/ui/scenes/main_scene.hpp"
#include "src/ui/scenes/workflow_scene.hpp"

using namespace leviathan;
using namespace leviathan::ui;
namespace fs = std::filesystem;
using inkcell::KeyCode;

static int failures = 0, passed = 0;
static void check(bool ok, const std::string& what, const std::string& got = "") {
    ok ? ++passed : ++failures;
    if (!ok) std::cout << "  FAIL " << what << (got.empty() ? "" : "\n       got: " + got) << "\n";
}

static inkcell::KeyEvent key(KeyCode c) { return inkcell::KeyEvent(c); }
static inkcell::KeyEvent key(char c) { return inkcell::KeyEvent(KeyCode::Character, c); }

struct Desk {
    InkcellAppConfig cfg;
    AgentBridge bridge;
    std::shared_ptr<ShellModel> model = std::make_shared<ShellModel>();
    scenes::WorkflowScene scene{cfg, bridge, model};

    explicit Desk(const std::string& file) {
        model->activeWorkflowManifestPath = file;
        scene.on_enter();
    }
    flow::View& view() { return scene.page().view; }
    void press(char c) { scene.on_key(key(c)); }
    void press(KeyCode c) { scene.on_key(key(c)); }
    void type(const std::string& t) { for (const char c : t) press(c); }
    std::string screen(int w = 150, int h = 42) {
        inkcell::Surface s({w, h});
        scene.draw(s);
        std::string out;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) out += s.at({x, y}).glyph;
            out += '\n';
        }
        return out;
    }
    // Ticks like the app does, until something is true.
    template <typename F>
    bool until(F done) {
        for (int i = 0; i < 400; ++i) {
            inkcell::Tick t;
            scene.on_tick(t);
            if (done()) return true;
            ::usleep(20000);
        }
        return false;
    }
    bool ends(const std::string& how) {
        return until([&] { return !model->workflowRuns.any() && view().now.info.status == how; });
    }
};

static bool has(const std::string& all, const std::string& part) { return all.find(part) != std::string::npos; }

int main() {
    const fs::path dir = fs::temp_directory_path() / ("wf-page-" + std::to_string(::getpid()));
    fs::create_directories(dir / "manifests/workflows");
    ::setenv("LEVIATHAN_WORKFLOWS_DIR", (dir / "store").c_str(), 1);
    ::setenv("XDG_CONFIG_HOME", (dir / "config").c_str(), 1);
    const std::string file = dir / "manifests/workflows/trip.yml";
    std::ofstream(file) << R"(kind: Workflow
name: trip
summary: packs and goes
input:
  place: string
  days: integer = 3
  by: train | car = train
steps:
  pack:
    each: [socks, map]
    run: echo ${item}
  go:
    run: test -e ${input.place}
  say:
    run: echo "${input.place} for ${input.days} days by ${input.by}"
output: { line: "${say}" }
)";
    const std::string flag = dir / "there";

    {  // A form, because one input is missing
        Desk d(file);
        check(has(d.screen(), "trip") && has(d.screen(), "not run yet"), "a workflow that never ran", d.screen());
        d.press('r');
        check(d.view().form.open && d.view().form.fields.size() == 3, "r asks for the input");
        check(d.view().form.at == 0 && !d.view().form.valid(), "it starts at what is missing");
        check(has(d.screen(), "1 value is missing"), "and says so", d.screen());
        d.press(KeyCode::Enter);
        d.press(KeyCode::Enter);
        d.press(KeyCode::Enter);
        d.press(KeyCode::Enter);
        check(d.view().form.open && d.view().form.at == 0, "it does not start without it");
        d.type(flag);
        d.press(KeyCode::Tab);
        d.press(KeyCode::Backspace);
        d.type("x");
        check(!d.view().form.valid(), "a word is not a number");
        d.press(KeyCode::Backspace);
        d.type("5");
        d.press(KeyCode::Tab);
        d.press('l');
        check(d.view().form.fields[2].text == "car", "choices turn", d.view().form.fields[2].text);
        d.press(KeyCode::Enter);
        d.press(KeyCode::Enter);
        check(!d.view().form.open, "Run starts it");
        check(d.ends("failed"), "and it is shown by itself", d.view().now.info.status);
        check(d.view().selected == "go", "the step that failed is selected", d.view().selected);
        const std::string s = d.screen();
        check(has(s, "What went wrong") && has(s, "failed"), "with what went wrong", s);
        check(has(s, "2 of 2"), "the loop keeps its items when the run is over", s);

        // Take it on
        std::ofstream(flag) << "";
        d.press('R');
        check(d.ends("succeeded"), "R takes it on", d.view().now.info.error);
        check(flow::prettyValue(d.view().now.info.meta["output"]["line"]) == flag + " for 5 days by car", "with what was typed", flow::prettyValue(d.view().now.info.meta["output"]));
        check(d.view().runs.size() == 1, "as the same run");

        // Again, with the last input filled in
        d.press('r');
        check(d.view().form.valid() && d.view().form.at == 3, "the last input is filled in");
        d.press(KeyCode::Enter);
        check(d.until([&] { return d.view().runs.size() == 2 && !d.model->workflowRuns.any() && d.view().now.info.status == "succeeded"; }), "a second run");
        d.press('c');
        check(d.view().comparing && has(d.screen(), "against"), "c compares it with the one before", d.screen());
        d.press(KeyCode::Escape);
        check(!d.view().comparing && d.model->pendingRoute == PendingRoute::None, "Esc takes off one layer");
        d.press('d');
        check(has(d.screen(), "Dry run"), "d says what would happen", d.screen());
        d.press(KeyCode::Escape);

        // Every shape and size draws, and the sheet names no key twice
        for (const char* shape : {"timeline", "outline", "flow"}) {
            d.press('v');
            for (const auto& [w, h] : {std::pair<int, int>{80, 24}, {100, 30}, {150, 42}, {220, 60}})
                check(has(d.screen(w, h), "trip"), std::string(shape) + " at " + std::to_string(w));
        }
        for (const auto& clash : components::helpClashes(d.scene.helpSheet())) check(false, "one key, one meaning", clash);
        d.press('?');
        check(d.model->helpVisible && has(d.screen(), "Dry run"), "? names the keys");
        d.press(KeyCode::Escape);
        d.press(KeyCode::Escape);
        check(d.model->pendingRoute == PendingRoute::Main, "Esc goes back to the hub");
    }

    {  // Saved while it is open
        Desk d(file);
        std::ofstream(file, std::ios::app) << "nonsense: 1\n";
        check(d.until([&] { return d.view().file && !d.view().file->valid(); }), "a broken save is seen");
        d.press('r');
        check(!d.view().form.open, "and does not run");
    }

    {  // A question
        const std::string ask = dir / "manifests/workflows/asks.yml";
        std::ofstream(ask) << "kind: Workflow\nname: asks\nsteps:\n  ok: { ask: 'Go on?', options: [yes, no], timeout: 1h }\n  did: { when: ok == yes, run: echo went }\n";
        Desk d(ask);
        d.press('r');
        check(d.until([&] { return d.model->workflowRuns.live().size() == 1 && d.model->workflowRuns.live()[0].asks; }), "a question is up");
        check(d.until([&] { return d.view().now.look("ok") == flow::Look::Wait; }), "its step waits");
        d.bridge.cancelAllAsks();
        check(d.ends("waiting"), "closed without an answer, the run waits", d.view().now.info.status + " " + d.view().now.info.error);
        d.press('a');
        check(d.view().form.open && d.view().form.title == "Go on?", "a answers it later");
        d.press('1');
        d.press(KeyCode::Enter);
        check(d.ends("succeeded") && d.view().now.look("did") == flow::Look::Ok, "and it goes on", d.view().now.info.error);
    }

    {  // Two at once, and leaving the page
        const std::string slow = dir / "manifests/workflows/slow.yml";
        std::ofstream(slow) << "kind: Workflow\nname: zzslow\nsteps:\n  nap: { run: sleep 30 }\n";
        Desk d(slow);
        d.press('r');
        check(d.until([&] { return d.view().now.live(); }), "it runs");
        d.press(KeyCode::Escape);
        check(d.model->workflowRuns.any(), "leaving does not stop it");
        d.model->workflowRuns.start({dir / "manifests/workflows/asks.yml", Json::Value(Json::objectValue), "", "", {}, "", "", {}});
        check(d.model->workflowRuns.running(slow) && d.model->workflowRuns.live().size() == 2, "a second one beside it");
        d.press('x');
        check(d.ends("cancelled"), "x stops it", d.view().now.info.status);
        Desk q(dir / "manifests/workflows/asks.yml");
        q.press('r');
        check(q.until([&] { const auto l = q.model->workflowRuns.live(); return l.size() == 1 && l[0].asks && q.view().now.live(); }), "a question again");
        q.press('x');
        check(q.ends("cancelled"), "x stops one that asks", q.view().now.info.status);
    }

    {  // The hub's list
        fs::current_path(dir);
        InkcellAppConfig cfg;
        AgentBridge bridge;
        auto model = std::make_shared<ShellModel>();
        model->dashboard.manifestDir = (dir / "manifests").string();
        scenes::MainScene hub(cfg, bridge, model);
        hub.on_enter();
        model->dashboard.select(model::DashboardSection::Workflows);
        model->dashboard.refreshManifests();
        check(model->dashboard.manifests.size() >= 3, "the workflows", std::to_string(model->dashboard.manifests.size()));
        for (const char c : std::string("/zzslow")) hub.on_key(key(c));
        check(model->dashboard.manifests.size() == 1 && model->dashboard.section == model::DashboardSection::Workflows, "/ searches", std::to_string(model->dashboard.manifests.size()));
        hub.on_key(key(KeyCode::Enter));
        inkcell::Surface s({150, 42});
        hub.draw(s);
        hub.on_key(key('r'));
        check(model->pendingRoute == PendingRoute::Workflow && model->openWorkflowForm && has(model->activeWorkflowManifestPath, "slow.yml"), "r opens its page to run it", model->activeWorkflowManifestPath);
    }

    fs::remove_all(dir);
    std::cout << passed << " passed, " << failures << " failed\n";
    return failures ? 1 : 0;
}
