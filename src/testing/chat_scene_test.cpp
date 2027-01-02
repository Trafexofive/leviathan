#include <chrono>
#include <future>
#include <iostream>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <unistd.h>
#include <memory>
#include <string>
#include <thread>

#include "src/ui/app/model_boot.hpp"
#include "src/ui/scenes/agent_scene.hpp"
#include "src/ui/scenes/main_scene.hpp"

#include <vector>

using namespace leviathan;
using namespace leviathan::ui;

namespace {
int failures = 0;

void check(bool condition, const std::string& name) {
    std::cout << "  " << name << "... " << (condition ? "PASS" : "FAIL") << "\n";
    if (!condition) ++failures;
}

inkcell::KeyEvent key(inkcell::KeyCode code, char ch = 0) {
    inkcell::KeyEvent event;
    event.code = code;
    event.ch = ch;
    return event;
}

void type(scenes::AgentScene& scene, const std::string& text) {
    for (char ch : text) scene.on_key(key(inkcell::KeyCode::Character, ch));
}

std::string surfaceText(const inkcell::Surface& surface) {
    std::string out;
    for (int y = 0; y < surface.height(); ++y) {
        for (int x = 0; x < surface.width(); ++x) out += surface.at({x, y}).glyph;
        out += '\n';
    }
    return out;
}

void test_dashboard_scene() {
    InkcellAppConfig cfg;
    cfg.provider = "openai-codex";
    cfg.model = "gpt-5.5";
    cfg.agentName = "builtin";
    cfg.toolCount = 3;
    AgentBridge bridge;
    auto model = std::make_shared<ShellModel>();
    scenes::MainScene scene(cfg, bridge, model);
    scene.on_enter();
    for (const inkcell::Size size : {inkcell::Size{80, 24}, inkcell::Size{120, 34}, inkcell::Size{160, 44}}) {
        inkcell::Surface surface(size);
        scene.draw(surface);
        std::string rendered = surfaceText(surface);
        const bool pixelMark = size.h >= 38 && size.w >= 60;
        check(pixelMark || rendered.find("LEVIATHAN") != std::string::npos,
              "dashboard renders header at " + std::to_string(size.w) + "x" + std::to_string(size.h));
        // Narrow widths compact the dock; require the hub identity + at least
        // one full pill label that survives 80-col.
        check(rendered.find("Home") != std::string::npos ||
                  rendered.find("Sessions") != std::string::npos ||
                  rendered.find("Settings") != std::string::npos,
              "dashboard renders a hub pill at " + std::to_string(size.w) + "x" +
                  std::to_string(size.h));
        // The four primary actions, and the prompt above them.
        check(rendered.find("Open") != std::string::npos && rendered.find("New") != std::string::npos &&
                  rendered.find("Manifests") != std::string::npos && rendered.find("Ask ") != std::string::npos,
              "home surfaces its prompt and actions at " + std::to_string(size.w) + "x" + std::to_string(size.h));
    }

    scene.on_key(key(inkcell::KeyCode::Character, 's'));
    check(model->dashboard.section == model::DashboardSection::Sessions &&
              model->dashboard.focus == model::DashboardFocus::Content,
          "dashboard sessions shortcut focuses session inventory");

    // Enter on launchable agent queues hot-swap launch (not a dead notice).
    model->dashboard.select(model::DashboardSection::Manifests);
    model->dashboard.refreshManifests();
    bool queued = false;
    for (int i = 0; i < static_cast<int>(model->dashboard.manifests.size()); ++i) {
        model->dashboard.manifestIndex = i;
        const auto* m = model->dashboard.selectedManifest();
        if (!m || m->kind != "agent" || !m->launchable) continue;
        scene.on_key(key(inkcell::KeyCode::Enter));
        queued = !model->pendingLaunchManifest.empty() &&
                 model->pendingLaunchManifest == m->path;
        check(queued, "enter on agent queues pendingLaunchManifest");
        model->pendingLaunchManifest.clear();
        break;
    }
    check(!model->dashboard.manifests.empty(), "manifests available for launch test");

    // Enter on the Workflows pill opens the workflow page (run is ↵/r inside).
    model->dashboard.select(model::DashboardSection::Workflows);
    model->dashboard.refreshManifests();
    bool wfOpened = false;
    scene.on_key(key(inkcell::KeyCode::Enter));
    wfOpened = model->pendingRoute == PendingRoute::Workflow &&
               !model->activeWorkflowManifestPath.empty();
    check(wfOpened, "enter on workflow opens workflow page");
    check(!model->activeWorkflowName.empty(), "workflow page has a selected name");
    model->clearRoute();
    scene.on_key(key(inkcell::KeyCode::Character, 'c'));
    check(model->pendingRoute == PendingRoute::Agent, "dashboard chat shortcut requests chat route");
    model->clearRoute();
    scene.on_key(key(inkcell::KeyCode::Character, 'q'));
    check(model->pendingRoute == PendingRoute::Quit, "dashboard quit shortcut requests app exit");
}

// Leaving the chat before the first token used to drop "live": the hub believed
// no turn was running, so another session could take the agent mid-turn.
void test_turn_stays_live_on_the_hub() {
    InkcellAppConfig cfg;
    AgentBridge bridge;
    auto model = std::make_shared<ShellModel>();
    scenes::MainScene scene(cfg, bridge, model);
    model->running = true;
    bridge.setTurnActive(true);
    scene.on_enter();
    check(model->running, "a turn with no token yet stays live on the hub");
    bridge.setTurnActive(false);
    scene.on_enter();
    check(!model->running, "a turn whose worker is gone does not");
}

// "?" is the only place keys are named, so it has to open everywhere, say what
// it is about, and let the next key through.
void test_key_sheet() {
    InkcellAppConfig cfg;
    AgentBridge bridge;
    auto model = std::make_shared<ShellModel>();
    scenes::MainScene scene(cfg, bridge, model);
    scene.on_enter();
    auto& dash = model->dashboard;
    using S = model::DashboardSection;
    const inkcell::Size size{160, 50};
    auto screen = [&] {
        inkcell::Surface surface(size);
        model->helpOpenedAtMs = 0;  // settled, no entrance
        scene.draw(surface);
        return surfaceText(surface);
    };
    for (const S at : {S::Home, S::Sessions, S::Manifests, S::Tools, S::Relics, S::Feeds, S::Workflows, S::Evals, S::Settings}) {
        dash.select(at);
        const std::string name = model::sectionDisplayName(at);
        const std::string page = screen();
        check(page.find("? keys") == std::string::npos && page.find("Anywhere") == std::string::npos, name + " page has no key legend");
        scene.on_key(key(inkcell::KeyCode::Character, '?'));
        check(model->helpVisible && screen().find("Anywhere") != std::string::npos, "? opens on " + name);
        scene.on_key(key(inkcell::KeyCode::Character, 'j'));
        check(model->helpVisible, "j scrolls the sheet on " + name);
        scene.on_key(key(inkcell::KeyCode::Escape));
        check(!model->helpVisible, "Esc closes it on " + name);
    }
    // One key, one promise: no sheet may list a key twice for two things.
    auto single = [&](const components::HelpSheet& sheet, const std::string& at) {
        for (const auto& bad : components::helpClashes(sheet)) check(false, at + " sheet, " + bad);
        check(!sheet.groups.empty(), at + " sheet has keys");
    };
    check(components::helpClashes(components::HelpSheet{}.key("e", "Export").key("a / e", "Evals")).size() == 1, "a clash is found");
    session::SessionManager::SessionInfo row;
    row.id = "leviathan-1";
    row.title = "one";
    dash.sessions = {row};
    dash.sessionIndex = 0;
    for (const S at : {S::Home, S::Sessions, S::Workflows, S::Evals, S::Settings}) {
        dash.section = at;
        single(scene.helpSheet(), model::sectionDisplayName(at));
    }
    for (const S at : {S::Manifests, S::Tools, S::Relics, S::Feeds, S::Workflows})
        for (const char* kind : {"agent", "tool", "relic", "feed", "workflow", "skill"}) {
            dash.section = at;
            catalog::ManifestEntry m;
            m.name = "one";
            m.kind = kind;
            m.launchable = true;
            dash.manifests = {m};
            dash.manifestIndex = 0;
            single(scene.helpSheet(), std::string(model::sectionDisplayName(at)) + ", " + kind);
        }
    // The dock must not offer a letter the page has taken.
    dash.section = S::Sessions;
    dash.navigationIndex = 5;
    check(screen().find("e Evals") == std::string::npos && screen().find("w Workflows") != std::string::npos,
          "the dock drops letters Sessions uses itself");
    dash.notice = "delete failed: read-only";
    check(screen().find("delete failed: read-only") != std::string::npos, "a message shows in the bar");
    dash.notice.clear();
    check(screen().find("1 session ") != std::string::npos && screen().find("sub-agents") != std::string::npos,
          "the Sessions bar counts and says where sub-agents are");
    dash.refreshAll();

    dash.select(S::Home);
    scene.on_key(key(inkcell::KeyCode::Character, '?'));
    scene.on_key(key(inkcell::KeyCode::Character, 's'));
    check(!model->helpVisible && dash.section == S::Sessions, "a listed key closes the sheet and acts");

    dash.select(S::Home);
    model->composer.value.clear();
    scene.on_key(key(inkcell::KeyCode::Character, 'i'));
    scene.on_key(key(inkcell::KeyCode::Character, '?'));
    check(!model->helpVisible && model->composer.value == "?", "? is a letter in the prompt");
    inkcell::KeyEvent f1;
    f1.code = inkcell::KeyCode::Function;
    f1.function = 1;
    scene.on_key(f1);
    check(model->helpVisible && screen().find("Send") != std::string::npos, "F1 opens the prompt's sheet while typing");
    scene.on_key(f1);
    scene.on_key(key(inkcell::KeyCode::Escape));
    model->composer.value.clear();

    model->manifestDebugOpen = true;
    scene.on_key(key(inkcell::KeyCode::Character, '?'));
    check(model->helpVisible && screen().find("Manifest check") != std::string::npos, "? opens over a sub view");
    scene.on_key(key(inkcell::KeyCode::Escape));
    check(model->manifestDebugOpen, "closing the sheet leaves the sub view open");
}

void test_chat_key_sheets() {
    AgentBridge bridge;
    auto model = std::make_shared<ShellModel>();
    scenes::AgentScene scene({}, bridge, model);
    scene.on_enter();
    auto single = [&](const std::string& at) {
        for (const auto& bad : components::helpClashes(scene.helpSheet())) check(false, at + " sheet, " + bad);
        check(!scene.helpSheet().groups.empty(), at + " sheet has keys");
    };
    for (const bool running : {false, true}) {
        model->running = running;
        model->focusComposer();
        single("prompt");
        model->focusTimeline();
        for (int view = 0; view < 4; ++view) {
            model->chatBodyMode = view;
            single("view " + std::to_string(view));
        }
        model->chatBodyMode = 0;
    }
    model->running = false;
    for (const auto kind : {TimelineKind::User, TimelineKind::Action, TimelineKind::Result, TimelineKind::Response}) {
        TimelineRow row;
        row.kind = kind;
        row.body = "x";
        model->rootRows = {row};
        model->markProjFull();
        model->rebuildViews();
        model->selectedBlock = 0;
        model->focusTimeline();
        single("block");
    }
    // Every kind of card, worked and failed: its own actions on top, no key twice.
    const std::pair<const char*, const char*> calls[] = {
        {"exec", R"({"command":"make"})"}, {"exec", R"({"command":"x","background":true})"},
        {"fs_read", R"({"path":"Makefile","offset":2,"limit":1})"}, {"fs_write", R"({"path":"Makefile","old_text":"a","new_text":"b"})"},
        {"grep", R"({"pattern":"x"})"}, {"tree", "{}"}, {"web_fetch", R"({"url":"https://example.com"})"},
        {"artifact", R"({"key":"plan"})"}, {"ask_tool", R"({"title":"Go?"})"}, {"other", "{}"}};
    for (const auto& [tool, args] : calls)
        for (const bool ok : {true, false}) {
            TimelineRow call, result;
            call.kind = TimelineKind::Action;
            result.kind = TimelineKind::Result;
            call.actionName = result.actionName = tool;
            call.actionType = result.actionType = "tool";
            call.actionId = result.actionId = "1";
            call.body = args;
            result.body = "1ms · 2B\nok";
            result.ok = ok;
            model->rootRows = {call, result};
            model->markProjFull();
            model->rebuildViews();
            model->selectedBlock = 1;
            model->focusTimeline();
            const std::string at = std::string(tool) + (ok ? "" : ", failed");
            single(at);
            const auto sheet = scene.helpSheet();
            check(sheet.title == tool && sheet.groups[0].rows.size() > 1 && sheet.groups[0].rows[0].key == "Enter",
                  at + " sheet starts with what the card does");
        }
    model->selectedBlock = 0;
    scene.on_key(key(inkcell::KeyCode::Character, ' '));
    check(model->selectedBlocks.size() == 1, "Space picks the block");
    scene.on_key(key(inkcell::KeyCode::Character, 'j'));
    scene.on_key(key(inkcell::KeyCode::Character, ' '));
    check(model->selectedBlocks.size() == 2, "Space picks another one");
    scene.on_key(key(inkcell::KeyCode::Character, ' '));
    check(model->cmdPalette.open && model->selectedBlocks.size() == 1, "Space twice is the palette and takes the pick back");
    model->cmdPalette.open = false;
    model->closeModalFocus("palette");
    model->selectedBlocks.clear();
    // Typing right after Esc is a message: no letter of these has a job on a block.
    for (const std::string word : {"ok", "explain", "Please", "X is", "older", "Export", "what", "can", "nice"}) {
        model->composer.value.clear();
        model->composer.cursor = 0;
        model->focusTimeline();
        for (const char c : word) scene.on_key(key(inkcell::KeyCode::Character, c));
        check(model->composer.value == word && !model->cardMenu.open, word + " typed on a block is a message");
    }
    model->composer.value.clear();
    model->focusTimeline();
    scene.on_key(key(inkcell::KeyCode::Character, '.'));
    check(model->cardMenu.open, "a dot opens the card's menu");
    scene.on_key(key(inkcell::KeyCode::Escape));
    model->cmdPalette.requestClose();
    model->cmdPalette = {};
    for (const char* type : {"choice", "multi_choice", "ranker", "confirm", "type_confirm", "text", "textarea", "number", "kv", "secret"}) {
        Json::Value p, c;
        c["id"] = "q";
        c["type"] = type;
        c["title"] = "Which?";
        c["confirmWord"] = "GO";
        c["defaultValue"] = std::string(type) == "number" ? "4" : "one";
        for (const char* o : {"one", "two"}) c["options"].append(o);
        p["cards"].append(c);
        p["cards"].append(c);
        p["cards"][1]["id"] = "q2";
        const auto sheet = chat::askHelp(chat::parseDialogState(p));
        for (const auto& bad : components::helpClashes(sheet)) check(false, std::string(type) + " question sheet, " + bad);
        check(!sheet.groups.empty(), std::string(type) + " question sheet has keys");
    }
    model->blockReader.open = true;
    single("reader");
    model->blockReader.open = false;
    model->artifactBrowser.open = true;
    single("artifacts");
    model->artifactBrowser.open = false;
    model->contextCanvas.open = true;
    single("context map");
}

void test_ask_choice_roundtrip() {
    InkcellAppConfig cfg;
    AgentBridge bridge;
    auto model = std::make_shared<ShellModel>();
    scenes::AgentScene scene(cfg, bridge, model);
    scene.on_enter();

    Json::Value params;
    params["chainTitle"] = "Pick worker";
    Json::Value card;
    card["id"] = "worker";
    card["type"] = "choice";
    card["title"] = "Worker";
    card["options"].append("reader");
    card["options"].append("tester");
    params["cards"].append(card);

    auto future = std::async(std::launch::async, [&] { return bridge.requestAsk(params); });
    for (int i = 0; i < 100 && !bridge.askPending(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    scene.update({}, {});
    check(model->askActive, "scene activates ask overlay from worker request");
    scene.on_key(key(inkcell::KeyCode::ArrowDown));
    scene.on_key(key(inkcell::KeyCode::Enter));
    scene.update({}, {});
    // Must not hang — the scene has to completeAsk the bridge.
    Json::Value result = future.get();
    check(result["success"].asBool() && result["results"]["worker"].asString() == "tester",
          "scene returns selected ask choice to worker");
    check(!model->askActive && !bridge.askPending(),
          "ask overlay clears and bridge ask is no longer pending");
}

void test_ask_notes_only_auto_completes() {
    // Dialog with only note/info cards must not block the worker forever.
    InkcellAppConfig cfg;
    AgentBridge bridge;
    auto model = std::make_shared<ShellModel>();
    scenes::AgentScene scene(cfg, bridge, model);
    scene.on_enter();

    Json::Value params;
    params["chainTitle"] = "Notice";
    Json::Value note;
    note["id"] = "n1";
    note["type"] = "note";
    note["title"] = "Heads up";
    note["message"] = "No input required";
    params["cards"].append(note);

    auto future = std::async(std::launch::async, [&] { return bridge.requestAsk(params); });
    for (int i = 0; i < 100 && !bridge.askPending(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    scene.update({}, {});  // drain + settleAsk
    Json::Value result = future.get();
    check(result["success"].asBool(), "notes-only ask auto-completes successfully");
    check(!bridge.askPending(), "notes-only ask leaves bridge idle");
}

void test_slash_and_completion() {
    InkcellAppConfig cfg;
    AgentBridge bridge;
    auto model = std::make_shared<ShellModel>();
    scenes::AgentScene scene(cfg, bridge, model);
    scene.on_enter();

    type(scene, "/help");
    scene.on_key(key(inkcell::KeyCode::Enter));
    check(!model->rootRows.empty() && model->rootRows.back().title == "commands",
          "slash help is intercepted locally");
    check(model->pendingSubmit.empty(), "slash help is not sent to agent");

    model->composer.value.clear();
    model->composer.cursor = 0;
    type(scene, "/debugg");
    scene.on_key(key(inkcell::KeyCode::Tab));
    check(model->composer.value.rfind("/debugger", 0) == 0,
          "Tab completes dynamic prompt command");
    scene.on_key(key(inkcell::KeyCode::Enter));
    check(!model->composer.value.empty() && model->composer.value.find("debug") != std::string::npos,
          "dynamic command expands into reviewed composer text");
    check(model->pendingSubmit.empty(), "dynamic expansion is not auto-submitted");

    scene.on_key(key(inkcell::KeyCode::Escape));
    scene.on_key(key(inkcell::KeyCode::Character, '?'));
    check(model->helpVisible, "question mark opens help from transcript focus");
    scene.on_key(key(inkcell::KeyCode::Escape));
    check(!model->helpVisible, "Escape closes help overlay");
    theme::set(theme::Variant::Graphite);
    scene.on_key(key(inkcell::KeyCode::Character, 'T'));
    check(theme::activeVariant == theme::Variant::Neon, "uppercase T switches theme in transcript focus");
    theme::set(theme::Variant::Graphite);
    scene.on_key(key(inkcell::KeyCode::Character, 'm'));
    check(model->pendingRoute == PendingRoute::Main, "chat transcript shortcut requests dashboard route");
    model->clearRoute();
}

void test_ctrl_c_state() {
    InkcellAppConfig cfg;
    AgentBridge bridge;
    auto model = std::make_shared<ShellModel>();
    scenes::AgentScene scene(cfg, bridge, model);
    // 1st Ctrl-C while running → cancel (pi UX), not quit.
    model->running = true;
    clearRunStop();
    scene.on_key(key(inkcell::KeyCode::CtrlC));
    check(!runIsActive() && model->status.find("cancelling") == 0,
          "Ctrl-C requests active turn cancellation");
    check(model->pendingRoute != PendingRoute::Quit, "1st Ctrl-C while running does not quit");
    // 2nd Ctrl-C when idle → quit.
    model->running = false;
    model->askActive = false;
    model->status = "idle";
    clearRunStop();
    model->clearRoute();
    scene.on_key(key(inkcell::KeyCode::CtrlC));
    check(model->pendingRoute == PendingRoute::Quit, "2nd Ctrl-C when idle requests quit");
    clearRunStop();
}

void test_esc_never_routes_main_or_quit() {
    InkcellAppConfig cfg;
    AgentBridge bridge;
    auto model = std::make_shared<ShellModel>();
    scenes::AgentScene scene(cfg, bridge, model);
    model->composer.focused = true;
    model->timelineFocus = false;
    scene.on_key(key(inkcell::KeyCode::Escape));
    check(model->timelineFocus && !model->composer.focused,
          "Esc from composer focuses timeline");
    check(model->pendingRoute == PendingRoute::None, "Esc does not route to main");
    check(model->pendingRoute != PendingRoute::Quit, "Esc does not quit");
    scene.on_key(key(inkcell::KeyCode::Escape));
    check(model->composer.focused && !model->timelineFocus,
          "Esc from timeline returns to composer");
    check(model->pendingRoute == PendingRoute::None, "Esc still does not route to main");
}
void test_chat_scroll_keys() {
    // Regression for the "no way to actually scroll the history" complaint.
    // PageUp/PageDown/Home/End scroll from the COMPOSER (peek at history while
    // typing); in TIMELINE focus ArrowUp/Down scroll line-by-line (the prior
    // binding jumped between block markers and never free-scrolled).
    InkcellAppConfig cfg;
    AgentBridge bridge;
    auto model = std::make_shared<ShellModel>();
    scenes::AgentScene scene(cfg, bridge, model);
    scene.on_enter();
    model->composer.focused = true;
    model->timelineFocus = false;

    std::vector<std::string> lines;
    for (int i = 0; i < 200; ++i) lines.push_back("line " + std::to_string(i));
    model->transcriptView.viewport_h = 10;
    model->transcriptView.set_lines(lines);
    check(model->transcriptView.stick_bottom, "long transcript sticks to bottom by default");
    int bottom = model->transcriptView.offset;
    check(bottom == 190, "stick-to-bottom offset is lines - viewport (190)");

    // PageUp from the COMPOSER scrolls up without leaving the composer.
    scene.on_key(key(inkcell::KeyCode::PageUp));
    check(model->transcriptView.offset < bottom && !model->transcriptView.stick_bottom,
          "PageUp scrolls transcript up from the composer and un-sticks");
    check(model->composer.focused, "PageUp keeps the composer focused");

    // PageDown scrolls back down to the bottom and re-sticks.
    scene.on_key(key(inkcell::KeyCode::PageDown));
    check(model->transcriptView.offset == bottom && model->transcriptView.stick_bottom,
          "PageDown returns to the bottom and re-sticks");

    // Home/End are composer line motions while focused; transcript jumps live
    // on timeline focus (tested below). PageUp already un-stuck; re-stick first.
    scene.on_key(key(inkcell::KeyCode::PageDown));
    check(model->transcriptView.stick_bottom && model->transcriptView.offset == bottom,
          "PageDown re-sticks to the bottom");

    // In TIMELINE focus: ArrowUp/Down scroll line-by-line. Esc enters timeline
    // focus but focusTimeline() rebuilds the view from the model transcript
    // (empty here), so re-seed the transcript before scrolling — none of the
    // scroll keys rebuild, so the seeded lines stay for the scroll assertions.
    scene.on_key(key(inkcell::KeyCode::Escape));  // composer -> timeline
    check(!model->composer.focused, "Esc leaves the composer for timeline focus");
    model->transcriptView.viewport_h = 10;
    model->transcriptView.set_lines(lines);
    scene.on_key(key(inkcell::KeyCode::Home));   // start from the top
    check(model->transcriptView.offset == 0, "Home in timeline jumps to top");
    scene.on_key(key(inkcell::KeyCode::ArrowDown));
    check(model->transcriptView.offset == 1, "ArrowDown scrolls one line in timeline focus");
    scene.on_key(key(inkcell::KeyCode::ArrowDown));
    check(model->transcriptView.offset == 2, "ArrowDown scrolls one line again");
    scene.on_key(key(inkcell::KeyCode::ArrowUp));
    check(model->transcriptView.offset == 1, "ArrowUp scrolls one line back");
}
// Settings: every row has a place, says what it does, can be changed, put back
// and found, and the page draws at any size.
void test_settings_page() {
    namespace st = leviathan::ui::settings;
    const auto dir = std::filesystem::temp_directory_path() / ("lev-settings-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    const char* had = std::getenv("XDG_CONFIG_HOME");
    const std::string before = had ? had : "";
    setenv("XDG_CONFIG_HOME", dir.c_str(), 1);

    InkcellAppConfig cfg;
    AgentBridge bridge;
    auto model = std::make_shared<ShellModel>();
    // As main() starts it: no ui.json, no flags.
    uiPrefShadow() = UiPrefState{};
    initializeChatModel(model, cfg);
    check(model->truncateBodies && model->showThoughts, "a first start shows thoughts and short cards");
    scenes::MainScene scene(cfg, bridge, model);
    scene.on_enter();
    model->dashboard.select(model::DashboardSection::Settings);
    model::openSettings(*model);
    auto& page = model->settingsPage;
    using K = inkcell::KeyCode;
    auto press = [&](char c) { scene.on_key(key(K::Character, c)); };

    std::set<std::string> placed;
    for (const auto& kv : st::places()) placed.insert(kv.first);
    for (const auto& it : page.items()) {
        check(placed.count(it.key) == 1, it.key + " has a place on the page");
        check(!it.description.empty(), it.key + " says what it does");
        placed.erase(it.key);
    }
    for (const auto& k : placed) check(false, k + " has a place but no row");
    check(page.changedIn("") == 0, "a fresh install has nothing marked as changed, not " + std::to_string(page.changedIn("")));

    // Every row that can be changed changes, and r puts it back.
    std::set<std::string> dull;
    for (const auto& sec : page.sections()) {
        page.openSection(sec);
        const int n = static_cast<int>(page.rows().size());
        for (int i = 0; i < n; ++i) {
            const auto* it = page.selected();
            for (const auto& bad : components::helpClashes(scene.helpSheet())) check(false, it->key + " sheet, " + bad);
            if (st::Page::hasDefault(*it) && it->is_enabled() && it->kind != st::Kind::Path && it->key != "style.page") {
                const auto was = it->value;
                press(it->kind == st::Kind::Bool && it->value.as_bool() ? 'h' : 'l');
                check(!page.selected()->value.equals(was), it->key + " changes");
                press('r');
                check(page.selected()->value.equals(was), it->key + " goes back");
            }
            press('j');
        }
    }
    check(page.changedIn("") == 0, "and nothing is left changed");

    // A long list tries values as it moves; Esc takes them back, Enter keeps them.
    page.openSection("Background");
    press('j');
    check(page.selected()->key == "look.shader", "the picture is the second row");
    const int shader = gfx::activeFieldIndex();
    scene.on_key(key(K::Enter));
    press('j');
    press('j');
    check(gfx::activeFieldIndex() == shader + 2, "the list shows a value live");
    scene.on_key(key(K::Escape));
    check(gfx::activeFieldIndex() == shader && page.mode() == st::Mode::Browse, "Esc puts it back");

    // See-through reaches the compositor and the file.
    press('j');
    check(page.selected()->key == "look.see_through", "see-through is under it");
    for (int i = 0; i < 4; ++i) press('l');
    check(gfx::fieldOverlayAlphaPct() == 60 && uiPrefShadow().seeThroughPct == 40, "see-through applies");
    std::ifstream f(dir / "leviathan" / "ui.json");
    const std::string saved((std::istreambuf_iterator<char>(f)), {});
    check(saved.find("\"see_through_pct\"") != std::string::npos && saved.find("40") != std::string::npos, "and is saved");
    press('r');

    // Keys that change a value behind the page's back show up on it.
    page.openSection("Look");
    const auto theme = page.selected()->value;
    press('T');
    model::openSettings(*model);
    check(!page.selected()->value.equals(theme), "T shows on the Theme row");
    press('T');

    press('/');
    for (const char c : std::string("gauge")) press(c);
    check(page.searching() && page.rows().size() == 1 && page.selected()->key == "chat.footer_style", "search reads the words about a row");
    press('q');
    check(model->pendingRoute != PendingRoute::Quit && page.query() == "gaugeq", "letters stay in the search");
    scene.on_key(key(K::Escape));
    check(!page.searching(), "Esc leaves the search");
    check(page.openSection("palette") && page.section() == "Commands" && page.openSection("DEV"), "the old section names still open");
    check(!page.openSection("nope"), "an unknown one does not");

    for (const auto& [w, h] : std::vector<std::pair<int, int>>{{24, 8}, {40, 12}, {60, 20}, {80, 24}, {100, 30}, {140, 42}, {200, 60}, {320, 100}})
        for (const auto& sec : page.sections()) {
            page.openSection(sec);
            for (int i = 0; i < static_cast<int>(page.rows().size()); ++i) {
                inkcell::Surface surface({w, h});
                scene.draw(surface);
                const auto text = surfaceText(surface);
                if (w >= 60 && text.find(page.selected()->label) == std::string::npos)
                    check(false, page.selected()->key + " is on screen at " + std::to_string(w) + "x" + std::to_string(h));
                press('j');
            }
        }

    page.openSection("This page");
    check(page.selected()->key == "style.page", "the classic page is one choice away");
    press('l');
    inkcell::Surface classic({140, 42});
    scene.draw(classic);
    check(uiPrefShadow().settingsClassic && surfaceText(classic).find("OVERLAYS") != std::string::npos, "and still draws");
    uiPrefShadow().settingsClassic = false;

    // What was saved holds at the next start, and a flag beats it for one run.
    model->truncateBodies = false;
    persistUiPrefs(*model);
    auto again = std::make_shared<ShellModel>();
    initializeChatModel(again, cfg);
    check(!again->truncateBodies, "Short Cards off survives a restart");
    cfg.truncateBodies = true;
    initializeChatModel(again, cfg);
    check(again->truncateBodies, "--truncate beats the setting");
    uiPrefShadow() = UiPrefState{};

    if (had) setenv("XDG_CONFIG_HOME", before.c_str(), 1);
    else unsetenv("XDG_CONFIG_HOME");
    std::filesystem::remove_all(dir);
}

}  // namespace

void test_agent_debug_cycle() {
    InkcellAppConfig cfg;
    AgentBridge bridge;
    auto model = std::make_shared<ShellModel>();
    scenes::AgentScene scene(cfg, bridge, model);
    scene.on_enter();
    model->chatBodyMode = 0;
    const int expect[] = {1, 2, 3, 0};
    for (int e : expect) {
        inkcell::KeyEvent ev;
        ev.code = inkcell::KeyCode::Character;
        ev.ch = 'o';
        ev.modifiers = inkcell::ModCtrl;
        scene.on_key(ev);
        check(model->chatBodyMode == e,
              "Ctrl-O cycles body view to mode " + std::to_string(e));
    }
    // Inspector: the pages scroll the text, j and k go from step to step.
    model->chatBodyMode = 2;
    model->inspectScroll = 0;
    model->inspectMaxScroll = 40;
    scene.on_key(key(inkcell::KeyCode::PageDown));
    check(model->inspectScroll == 8, "PageDown scrolls the inspector's text");
    scene.on_key(key(inkcell::KeyCode::PageUp));
    check(model->inspectScroll == 0, "PageUp scrolls it back");
    for (const auto k : {TimelineKind::User, TimelineKind::Action, TimelineKind::Result, TimelineKind::Response}) {
        TimelineRow row;
        row.kind = k;
        row.body = k == TimelineKind::Action ? "{\"command\":\"ls\"}" : "text";
        if (k == TimelineKind::Action || k == TimelineKind::Result) row.actionType = "tool", row.actionName = "exec", row.actionId = "e";
        model->rootRows.push_back(row);
    }
    model->markProjFull();
    model->rebuildViews();
    model->focusTimeline();
    for (const int view : {1, 2}) {
        model->chatBodyMode = view;
        model->selectedBlock = 0;
        std::vector<int> path;
        for (int i = 0; i < 3; ++i) scene.on_key(key(inkcell::KeyCode::Character, 'j')), path.push_back(model->selectedRowIndex());
        check(path == std::vector<int>({1, 3, 3}), "j takes a call and its result as one step, view " + std::to_string(view));
        scene.on_key(key(inkcell::KeyCode::Character, 'k'));
        check(model->selectedRowIndex() == 1, "k goes back a step");
    }
    scene.on_key(key(inkcell::KeyCode::Character, 'f'));
    check(model->stepFilter == chat::OnlyFailed, "f starts with the failures");
    for (int i = 0; i < 6; ++i) scene.on_key(key(inkcell::KeyCode::Character, 'f'));
    check(model->stepFilter == 0, "and back to everything");

    model->chatBodyMode = 3;
    inkcell::Surface s({120, 34});
    scene.draw(s);
    check(surfaceText(s).find("No agent is loaded") != std::string::npos, "the agent view draws without an agent");
}

// A finished turn is one line; the newest one shows its steps.
void test_finished_turns_fold() {
    auto model = std::make_shared<ShellModel>();
    model->agentName = "default";
    model->foldTurns = true;
    auto add = [&](TimelineKind k, const std::string& body, const std::string& tool = "", bool ok = true) {
        TimelineRow r;
        r.kind = k, r.body = body, r.actionName = tool, r.ok = ok;
        if (!tool.empty()) r.actionId = "a" + std::to_string(model->rootRows.size() / 2), r.actionType = "tool";
        model->appendRoot(std::move(r));
    };
    auto turn = [&](const std::string& n, bool answer = true) {
        add(TimelineKind::User, "ask " + n);
        add(TimelineKind::Thought, "think " + n);
        add(TimelineKind::Action, "{\"path\":\"f" + n + "\"}", "fs_write");
        add(TimelineKind::Result, "3ms\nwrote " + n, "fs_write");
        add(TimelineKind::Action, "{\"command\":\"c" + n + "\"}", "exec");
        add(TimelineKind::Result, "9ms\nbroke " + n, "exec", false);
        if (answer) add(TimelineKind::Final, "answer " + n);
        else add(TimelineKind::Error, "lost " + n);
    };
    auto text = [&] {
        std::string out;
        for (const auto& l : model->transcriptView.lines) out += l + "\n";
        return out;
    };
    auto has = [&](const char* w) { return text().find(w) != std::string::npos; };
    turn("one");
    model->rebuildViews();
    check(has("wrote one") && !has("\u25b8  2 calls"), "the newest turn shows its steps");
    turn("two", false);
    turn("three");
    model->rebuildViews();
    check(has("ask one") && has("answer one") && !has("wrote one"), "an older turn keeps the prompt and the answer");
    check(has("\u25b8  2 calls  \u00b7  1 failed  \u00b7  1 edit"), "and says how it went");
    check(has("lost two") && !has("wrote two"), "a turn that failed keeps what it ended on");
    check(has("wrote three"), "the newest is open");

    AgentBridge bridge;
    scenes::AgentScene scene({}, bridge, model);
    scene.on_enter();
    model->focusTimeline();
    model->selectEdge(false);
    scene.on_key(key(inkcell::KeyCode::Character, 'j'));
    check(model->foldHiding(model->selectedRowIndex()) == 0, "the line is a block of its own");
    check(model->blockOpTargetRowIndices().size() == 5, "picking it picks its steps");
    const size_t closed = model->blockRowIndex.size();
    scene.on_key(key(inkcell::KeyCode::Enter));
    check(has("wrote one") && !has("wrote two") && model->blockRowIndex.size() == closed + 4, "Enter shows that turn's steps, and no other's");
    check(model->selectedRowIndex() == 1, "and lands on the first");
    scene.on_key(key(inkcell::KeyCode::Character, 'k'));
    scene.on_key(key(inkcell::KeyCode::Character, 'z'));
    check(!has("wrote one") && model->selectedRowIndex() == 0, "z on the prompt hides them");
    model->selectRow(3);
    check(has("wrote one") && model->selectedRowIndex() == 3, "going to a hidden step opens its turn");

    // Following a live turn lands on the last block, folds or not.
    model->running = true;
    model->transcriptView.stick_bottom = true;
    add(TimelineKind::User, "ask four");
    add(TimelineKind::Thought, "think four");
    model->followLiveEdgeIfLocked();
    model->rebuildViews();
    check(model->selectedBlock == static_cast<int>(model->blockRowIndex.size()) - 1, "the live edge is the last block");
    check(!has("wrote three"), "a new prompt folds the turn before it");

    model->foldTurns = false;
    model->markProjFull();
    model->rebuildViews();
    check(has("wrote one") && has("wrote two") && has("wrote three"), "off: every step of every turn");
}

int main() {
    std::cout << "Chat/dashboard scene integration tests\n";
    test_dashboard_scene();
    test_turn_stays_live_on_the_hub();
    test_key_sheet();
    test_chat_key_sheets();
    test_settings_page();
    test_ask_choice_roundtrip();
    test_ask_notes_only_auto_completes();
    test_slash_and_completion();
    test_ctrl_c_state();
    test_esc_never_routes_main_or_quit();
    test_chat_scroll_keys();
    test_agent_debug_cycle();
    test_finished_turns_fold();
    std::cout << "\n" << (failures == 0 ? "all passed" : "failures: " + std::to_string(failures)) << "\n";
    return failures == 0 ? 0 : 1;
}
