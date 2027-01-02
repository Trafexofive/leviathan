#include <algorithm>
#include <chrono>
#include <filesystem>
#include <future>
#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "src/ui/chat/chat_commands.hpp"
#include "src/ui/chat/prompt_history.hpp"
#include "src/ui/model/protocol_event_diff.hpp"
#include "src/ui/model/adapters/agent_tree.hpp"
#include "src/ui/model/adapters/protocol_to_timeline.hpp"
#include "src/ui/model/command_model.hpp"
#include "src/ui/model/dashboard_controller.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/ui/model/navigation_model.hpp"
#include "src/ui/model/workflow_run_model.hpp"
#include "src/ui/model/workflow_runner.hpp"
#include "src/ui/model/manifest_debug_model.hpp"
#include "src/ui/model/git_graph_model.hpp"
#include "src/ui/manifest_yaml_edit.hpp"
#include "src/workflows/workflow.hpp"

using namespace leviathan;
using namespace leviathan::ui;
using namespace leviathan::ui::model;

// Minimal provider stub for nesting tests — returns a fixed response so a
// child Agent's prompt() populates its protocolEvents with real content.
namespace {
class NestNoopProvider : public ILlmProvider {
   public:
    explicit NestNoopProvider(std::string resp = "<response final=\"true\">ok</response>")
        : resp_(std::move(resp)) {}
    std::string generate(const ChatMessages&) override { return resp_; }
    void generateStream(const ChatMessages&, StreamCallback cb) override { cb(resp_, true); }
    void setModel(const std::string&) override {}
    void setTemperature(double) override {}
    void setMaxTokens(int) override {}
    void setTopP(double) override {}
    std::string getModel() const override { return "noop"; }
    double getTemperature() const override { return 0.7; }
    int getMaxTokens() const override { return 65536; }
    std::vector<ModelInfo> listModels() override { return {}; }
    std::string providerName() const override { return "noop"; }
    // Report anyContent=true so the agent loop accepts the stream and
    // doesn't retry (the default lastStreamStats() returns anyContent=false,
    // which made runLoop clear protocolEvents_ and bail with 'stopped
    // without emitting').
    StreamStats lastStreamStats() const override {
        StreamStats s;
        s.anyContent = true;
        return s;
    }
   private:
    std::string resp_;
};
}  // namespace

namespace {
int failures = 0;

void check(bool cond, const std::string& name) {
    if (cond) {
        std::cout << "  " << name << "... PASS\n";
    } else {
        std::cout << "  " << name << "... FAIL\n";
        ++failures;
    }
}

ProtocolEvent actionEvent(std::string type, std::string name, std::string id, std::string body = "") {
    ProtocolEvent ev;
    ev.kind = ProtocolEventKind::ACTION;
    ev.action.type = std::move(type);
    ev.action.name = std::move(name);
    ev.action.id = std::move(id);
    ev.action.body = std::move(body);
    return ev;
}

ProtocolEvent resultEvent(std::string id, bool ok, std::string summary, std::string toolName = "") {
    ProtocolEvent ev;
    ev.kind = ProtocolEventKind::RESULT;
    ev.result.id = std::move(id);
    ev.result.ok = ok;
    ev.result.summary = std::move(summary);
    ev.result.toolName = std::move(toolName);
    ev.result.elapsedMs = 12;
    ev.result.outputBytes = ev.result.summary.size();
    return ev;
}

ProtocolEvent responseEvent(std::string text) {
    ProtocolEvent ev;
    ev.kind = ProtocolEventKind::RESPONSE;
    ev.text = std::move(text);
    return ev;
}

ProtocolEvent thoughtEvent(std::string text) {
    ProtocolEvent ev;
    ev.kind = ProtocolEventKind::THOUGHT;
    ev.text = std::move(text);
    return ev;
}

void test_tool_action_result() {
    std::vector<ProtocolEvent> events = {
        actionEvent("tool", "fs_read", "a1", "{path:'x'}"),
        resultEvent("a1", true, "read 42 bytes", "fs_read"),
        responseEvent("done"),
    };
    auto blocks = protocolEventsToTimeline(events);
    check(blocks.size() == 3, "tool action/result/response count");
    check(blocks[0].kind == BlockKind::Action && blocks[0].status == BlockStatus::Pending,
          "tool action becomes pending action block");
    check(!blocks[0].drillable, "tool action is not drillable");
    check(blocks[1].kind == BlockKind::Result && blocks[1].status == BlockStatus::Ok,
          "ok result becomes ok result block");
    check(blocks[1].metadata["elapsed_ms"] == "12", "result metadata includes elapsed ms");
}

void test_agent_drillability() {
    ProtocolTimelineOptions opts;
    opts.childAgentNames = {"reader"};
    std::vector<ProtocolEvent> events = {
        actionEvent("agent", "reader", "r1", "Inspect files"),
        resultEvent("r1", true, "reader summary", "reader"),
    };
    auto blocks = protocolEventsToTimeline(events, opts);
    check(blocks.size() == 2, "agent action/result count");
    check(blocks[0].drillable && blocks[0].related.available, "agent action drills when child exists");
    check(blocks[0].related.agentPath.size() == 1 && blocks[0].related.agentPath[0] == "reader",
          "agent action related path points to child");
    check(blocks[1].drillable && blocks[1].actionName == "reader",
          "agent result inherits drill target from matching action");
}

void test_missing_child_not_drillable() {
    ProtocolTimelineOptions opts;
    opts.childAgentNames = {"tester"};
    std::vector<ProtocolEvent> events = {actionEvent("agent", "reader", "r1", "Inspect files")};
    auto blocks = protocolEventsToTimeline(events, opts);
    check(blocks.size() == 1, "missing child action count");
    check(!blocks[0].drillable && !blocks[0].related.available,
          "agent action is not drillable when child missing");
}

void test_thought_toggle_and_path_prefix() {
    ProtocolTimelineOptions opts;
    opts.path.parts = {"reader", "grep"};
    opts.showThoughts = false;
    std::vector<ProtocolEvent> events = {thoughtEvent("hidden"), responseEvent("visible")};
    auto hidden = protocolEventsToTimeline(events, opts);
    check(hidden.size() == 1 && hidden[0].kind == BlockKind::Response,
          "thoughts hidden by default option");
    opts.showThoughts = true;
    auto shown = protocolEventsToTimeline(events, opts);
    check(shown.size() == 2 && shown[0].kind == BlockKind::Thought,
          "thoughts visible when enabled");
    check(shown[0].stableId.find("root/reader/grep:thought:") == 0,
          "nested stable id includes agent path");
}

void test_generic_path_exists() {
    auto exists = [](const AgentPath& parent, const std::string& child) {
        if (parent.parts.empty()) return child == "reader" || child == "tester";
        if (parent.parts.size() == 1 && parent.parts[0] == "reader") return child == "grep";
        return false;
    };
    AgentPath ok;
    ok.parts = {"reader", "grep"};
    AgentPath bad;
    bad.parts = {"reader", "missing"};
    check(pathExists(ok, exists), "generic nested path exists");
    check(!pathExists(bad, exists), "generic missing nested path fails");
}

const CommandSpec* findCommand(const std::vector<CommandSpec>& commands, const std::string& id) {
    for (const auto& c : commands)
        if (c.id == id) return &c;
    return nullptr;
}

void test_command_inventory_agent_history() {
    UiContext ctx;
    ctx.view = AppView::AgentHistory;
    ctx.focus = FocusPane::Composer;
    ctx.provider.configured = true;
    ctx.hasSelection = true;
    ctx.selectedHasDetail = true;
    ctx.selectedDrillable = true;
    auto commands = commandsForContext(ctx);
    auto* send = findCommand(commands, "run.send_prompt");
    auto* drill = findCommand(commands, "agent.drill");
    auto* copy = findCommand(commands, "copy.selected");
    check(send && send->enabled, "send prompt enabled when composer focused and provider configured");
    check(drill && drill->enabled, "drill command enabled for drillable selection");
    check(copy && copy->enabled, "copy command enabled for selected block");
}

void test_command_inventory_disabled_reasons() {
    UiContext ctx;
    ctx.view = AppView::AgentHistory;
    ctx.focus = FocusPane::Composer;
    ctx.provider.configured = false;
    auto commands = commandsForContext(ctx);
    auto* send = findCommand(commands, "run.send_prompt");
    auto* detail = findCommand(commands, "detail.open");
    check(send && !send->enabled && send->disabledReason == "provider not configured",
          "send prompt disabled with provider reason");
    check(detail && !detail->enabled && detail->disabledReason == "no block selected",
          "detail disabled with selection reason");
}

void test_context_status_line() {
    UiContext ctx;
    ctx.provider.provider = "openai-codex";
    ctx.provider.model = "gpt-5.5";
    ctx.run.lifecycle = RunLifecycle::RunningTools;
    ctx.run.pendingOps = 2;
    ctx.session.id = "abcdef123456";
    ctx.session.staleReplay = true;
    std::string status = globalStatusLine(ctx);
    check(status.find("openai-codex/gpt-5.5") != std::string::npos,
          "status includes provider/model");
    check(status.find("running tools") != std::string::npos,
          "status includes lifecycle");
    check(status.find("pending 2") != std::string::npos,
          "status includes pending ops");
    check(status.find("stale replay") != std::string::npos,
          "status includes stale replay marker");
}

void test_navigation_stack_agent_drill() {
    NavigationState nav;
    replaceRoot(nav, makeEntry(AppView::AgentHistory, FocusPane::Composer));
    check(atRootAgent(nav), "navigation root starts at root agent");
    check(pushAgentChild(nav, "reader", "r1"), "push child agent succeeds");
    check(!atRootAgent(nav), "navigation child is not root");
    check(currentBreadcrumb(nav, "root") == "root / reader", "breadcrumb includes child agent");
    check(pushAgentChild(nav, "grep"), "push sub-child agent succeeds");
    check(currentBreadcrumb(nav, "root") == "root / reader / grep", "breadcrumb includes sub-child");
    check(popView(nav), "pop sub-child succeeds");
    check(currentBreadcrumb(nav, "root") == "root / reader", "pop restores parent breadcrumb");
    check(popView(nav), "pop child succeeds");
    check(atRootAgent(nav), "pop restores root agent");
    check(!popView(nav), "cannot pop root view");
}

int countRows(const ShellModel& model, TimelineKind kind) {
    int count = 0;
    for (const auto& row : model.rootRows)
        if (row.kind == kind) ++count;
    return count;
}

void test_workflow_run_hub_transitions() {
    using namespace model;
    WorkflowRunHub hub;

    workflows::WorkflowManifest mf;
    mf.name = "smoke-test";
    mf.version = "2.0";
    mf.summary = "unit";
    workflows::WorkflowStep a;
    a.id = "announce";
    a.type = "emit";
    a.emitEvent = "smoke.started";
    workflows::WorkflowStep b;
    b.id = "done";
    b.type = "return";
    mf.steps = {a, b};

    hub.prepare(mf, "manifests/workflows/smoke-test.yml");
    auto s0 = hub.snapshot();
    check(s0.status == RunStatus::Starting && s0.steps.size() == 2 && s0.live,
          "workflow hub prepare seeds steps and starting status");

    workflows::StepProgress enter;
    enter.id = "announce";
    enter.type = "emit";
    enter.phase = workflows::StepProgress::Phase::Enter;
    hub.onProgress(enter);
    hub.markRunning();
    auto s1 = hub.snapshot();
    check(s1.status == RunStatus::Running && s1.currentIdx == 0 &&
              s1.steps[0].status == StepStatus::Running,
          "workflow hub enter marks running step");

    workflows::StepProgress ok;
    ok.id = "announce";
    ok.type = "emit";
    ok.phase = workflows::StepProgress::Phase::Ok;
    ok.elapsedMs = 1.5;
    hub.onProgress(ok);

    workflows::WorkflowResult result;
    result.success = true;
    result.workflowName = "smoke-test";
    result.elapsedMs = 12.0;
    result.stepMetrics.push_back({"announce", "emit", 1.5, true});
    result.stepMetrics.push_back({"done", "return", 0.2, true});
    hub.finish(result);
    auto s2 = hub.snapshot();
    check(s2.status == RunStatus::Succeeded && !s2.live && s2.steps[0].status == StepStatus::Ok,
          "workflow hub finish succeeds and clears live");

    Json::Value schema;
    schema["type"] = "object";
    schema["properties"]["target"]["type"] = "string";
    schema["properties"]["environment"]["type"] = "string";
    schema["properties"]["environment"]["default"] = "staging";
    auto input = defaultInputFromSchema(schema);
    check(input.isMember("target") && input["environment"].asString() == "staging",
          "defaultInputFromSchema fills required defaults");

    check(workflowRunnablePath("manifests/workflows/smoke-test.yml", "smoke-test"),
          "smoke-test is runnable");
    check(!workflowRunnablePath("manifests/workflows/workflow_spec.yml", "workflow_spec"),
          "workflow_spec is not runnable");
}

void test_xml_action_rendering() {
    std::string b = "<command>find /home -name x</command><cwd>/tmp</cwd>"
                    "<recursive>true</recursive>";
    auto y = ui::formatActionBodyYaml(b);
    check(y.find("command: find /home -name x") != std::string::npos,
          "YAML formatter converts <command> body");
    check(y.find("<command>") == std::string::npos,
          "YAML formatter never leaks raw command tags");
    auto p = ui::formatActionBodyForChat(b, ui::BodyRenderMode::PrettyJson);
    check(p.find("cwd: /tmp") != std::string::npos && p.find("<cwd>") == std::string::npos,
          "PrettyJson mode renders XML params as clean YAML");
    auto partial = ui::formatActionBodyForChat("<command>ls -la", ui::BodyRenderMode::PrettyYaml);
    check(partial.find("command: ls -la") != std::string::npos &&
              partial.find("<command>") == std::string::npos,
          "streaming partial XML tag renders clean");
    auto chips = ui::actionBodyMetaChips(b);
    check(chips.find("find /home -name x") != std::string::npos,
          "XML body chips include command");
    // Progressive streaming: partial JSON args parse into clean YAML-ish lines.
    std::string partialJson = "{\"command\":\"make -j4\",\"cwd\":\"/tmp";
    auto prog = ui::formatActionBodyForChat(partialJson, ui::BodyRenderMode::PrettyYaml,
                                            /*progressivePartial=*/true);
    check(prog.find("command: make -j4") != std::string::npos &&
              prog.find("cwd:") != std::string::npos && prog.find("\n") != std::string::npos,
          "progressive partial JSON args render as YAML-ish lines");
    check(prog.find("{\"command\"") == std::string::npos,
          "progressive partial JSON does not leak raw JSON fragment");
    std::string fullYaml = ui::formatActionBodyYaml(
        "{\"command\":\"sleep 1\\nmake -j4\",\"timeout_ms\":5000}");
    check(fullYaml.find("command: |") != std::string::npos &&
              fullYaml.find("make -j4") != std::string::npos &&
              fullYaml.find("\\n") == std::string::npos,
          "multi-line YAML args use block literal");
    auto classic = ui::formatActionBodyForChat(partialJson, ui::BodyRenderMode::PrettyYaml,
                                               /*progressivePartial=*/false);
    check(classic.find("{\"command\"") != std::string::npos,
          "classic mode preserves raw partial body behavior");
    // Partial action/result headers carry live/streaming indicators.
    ShellModel sm;
    ProtocolEvent pa;
    pa.kind = ProtocolEventKind::ACTION;
    pa.action.type = "tool";
    pa.action.name = "exec";
    pa.action.id = "live1";
    pa.action.body = partialJson;
    pa.action.partial = true;
    sm.apply(UiEvent::protocolEvent(pa, 1));
    ProtocolEvent pr;
    pr.kind = ProtocolEventKind::RESULT;
    pr.result.id = "live1";
    pr.result.toolName = "exec";
    pr.result.summary = "line one\nline two";
    pr.result.partial = true;
    sm.apply(UiEvent::protocolEvent(pr, 2));
    sm.rebuildViews();
    bool sawStreamingHeader = false, sawLiveHeader = false;
    for (const auto& l : sm.transcriptView.lines) {
        if (l.find("exec") != std::string::npos && l.find("streaming") != std::string::npos)
            sawStreamingHeader = true;
        if (l.find("live") != std::string::npos && l.find("exec") != std::string::npos)
            sawLiveHeader = true;
    }
    check(sawStreamingHeader, "partial action header shows streaming");
    check(sawLiveHeader, "partial result header shows live");
}

void test_chat_input_and_block_visual_fixes() {
    {
        ShellModel m;
        m.running = true;
        m.promptHistory = {"first prompt", "second prompt"};
        m.promptHistoryIndex = 2;
        check(m.historyPrevious(), "historyPrevious works while turn is running");
        check(m.composer.value == "second prompt", "history cycles to previous prompt while running");
        check(m.historyNext(), "historyNext works while turn is running");
        check(m.composer.value.empty(), "historyNext past newest restores the (empty) draft");
    }
    {
        ShellModel m;
        m.running = true;
        m.composer.value = "follow-up while live";
        m.composer.cursor = static_cast<int>(m.composer.value.size());
        bool ok = m.submitComposer();
        check(ok, "submit while running accepted as queued follow-up");
        bool sawUser = false;
        for (const auto& r : m.rootRows)
            if (r.kind == TimelineKind::User && r.body == "follow-up while live") sawUser = true;
        check(sawUser, "queued follow-up renders as YOU row (not swallowed)");
        check(!m.promptHistory.empty() && m.promptHistory.back() == "follow-up while live",
              "queued follow-up is recorded in prompt history");
        check(m.historyPrevious() && m.composer.value == "follow-up while live",
              "Up while running recalls the follow-up just queued");
    }
    {
        ShellModel m;
        m.running = true;
        m.status = "running";
        UiEvent st = UiEvent::status("[RETRY] primary · stream stall");
        m.apply(st);
        check(m.running, "non-running status event does not demote live turn to idle");
    }
    {
        ShellModel m;
        for (const auto& t : {"t1", "t2"}) {
            TimelineRow r;
            r.kind = TimelineKind::Thought;
            r.title = "thought";
            r.body = t;
            r.ok = true;
            m.rootRows.push_back(r);
        }
        TimelineRow act;
        act.kind = TimelineKind::Action;
        act.title = "exec";
        act.body = "{\"command\":\"ls\"}";
        act.actionName = "exec";
        act.actionId = "a1";
        m.rootRows.push_back(act);
        m.rebuildViews();
        m.timelineFocus = true;
        m.selectedBlock = 0;
        bool collapsed = m.toggleCollapseAllOfSelectedKind();
        check(collapsed && m.rootRows[0].collapsed && m.rootRows[1].collapsed &&
                  !m.rootRows[2].collapsed,
              "Z collapses all blocks of same kind only");
        bool expanded = m.toggleCollapseAllOfSelectedKind();
        check(!expanded && !m.rootRows[0].collapsed && !m.rootRows[1].collapsed,
              "Z toggles back to expand all same kind");
        m.toggleCollapseAllOfSelectedKind();
        check(m.rootRows[0].collapsed && m.rootRows[1].collapsed, "Z collapses before undo");
        check(m.undoBlockOp() && !m.rootRows[0].collapsed && !m.rootRows[1].collapsed,
              "u undoes Z collapse-all");
    }
    {
        ShellModel m;
        for (int i = 0; i < 4; ++i) {
            TimelineRow r;
            r.kind = TimelineKind::Response;
            r.title = "response";
            r.body = "block " + std::to_string(i);
            r.ok = true;
            m.rootRows.push_back(r);
        }
        m.rebuildViews();
        m.timelineFocus = true;
        m.selectedBlock = 1;
        bool ok = m.deleteSelectedBlocksOp();
        check(ok && m.rootRows.size() == 3, "delete middle block succeeds");
        check(m.selectedBlock == 1, "delete keeps selection at nearest block down (not top)");
    }
    {
        ShellModel m;
        for (int i = 0; i < 3; ++i) {
            TimelineRow r;
            r.kind = TimelineKind::Response;
            r.title = "response";
            r.body = "b" + std::to_string(i);
            r.ok = true;
            m.rootRows.push_back(r);
        }
        m.rebuildViews();
        m.timelineFocus = true;
        m.selectedBlock = 0;
        m.blockVisualMode = ShellModel::BlockVisualMode::Range;
        m.blockVisualAnchor = 0;
        m.selectDelta(2);
        check(m.selectedBlocks.size() == 3, "V visual range selects anchor..cursor");
        m.markProjFull();
        m.rebuildViews();
        int pickedMarkers = 0;
        for (const auto& l : m.transcriptView.lines)
            if (l.rfind("▌ ", 0) == 0) ++pickedMarkers;
        check(pickedMarkers >= 2, "visual range paints selection markers on blocks");
    }
}

void test_evals_model() {
    model::DashboardState d;
    d.refreshEvals();
    check(!d.evals.empty(), "refreshEvals discovers evals/ artifacts");
    bool sawCase = false, sawScript = false;
    for (const auto& e : d.evals) {
        if (e.kind == "case" && e.id == "plain_reply") sawCase = true;
        if (e.kind == "script" && e.relPath == "contextmax_efficiency.py") sawScript = true;
    }
    check(sawCase, "evals cases.json entries parsed");
    check(sawScript, "eval scripts discovered");
    d.evalIndex = 0;
    for (int i = 0; i < static_cast<int>(d.evals.size()); ++i) {
        if (d.evals[static_cast<size_t>(i)].kind == "case" &&
            d.evals[static_cast<size_t>(i)].id == "plain_reply") {
            d.evalIndex = i;
            d.loadEvalPreview();
            break;
        }
    }
    check(d.evalPreview.find("prompt: Reply with exactly: OK") != std::string::npos,
          "case preview renders prompt/expect/forbid fields");
    int before = d.evalIndex;
    d.moveEval(1);
    check(d.evalIndex == before + 1 || d.evals.size() <= 1, "eval selection moves");
    check(!d.evalPreview.empty(), "selected eval preview loaded");
    d.setEvalFilter("script");
    check(d.selectedEval() && d.selectedEval()->kind == "script",
          "eval filter selects matching kind");
    check(d.visibleEvalCount() == 3, "eval filter count for scripts");
    for (int i = 0; i < 10; ++i) {
        d.moveEval(1);
        if (!d.selectedEval() || d.selectedEval()->kind != "script") break;
    }
    check(d.selectedEval() && d.selectedEval()->kind == "script",
          "moveEval stays within filtered kind");
    d.cycleEvalFilter();
    d.cycleEvalFilter();
    check(d.evalFilter.empty(), "f cycles filter back to all");
    d.scrollEvalPreview(16);
    check(d.evalPreviewScroll == 16, "eval preview scroll accumulates");
    d.moveEval(-1);
    check(d.evalPreviewScroll == 0, "selection change resets preview scroll");
}

void test_dashboard_model() {
    model::DashboardState dashboard;
    // Pill: Manifests · Tools · Relics · Feeds · Home · Sessions · Workflows · Evals · Settings
    check(model::pillSlotOf(model::DashboardSection::Home) == 4, "Home is visual center of pill");
    check(model::pillSlotOf(model::DashboardSection::Feeds) == 3,
          "Feeds sits left of Home in the pill");
    dashboard.select(model::DashboardSection::Home);
    check(dashboard.navigationIndex == 4 && dashboard.section == model::DashboardSection::Home,
          "select Home lands on pill slot 4");
    dashboard.moveNavigation(1);
    check(dashboard.section == model::DashboardSection::Sessions && dashboard.navigationIndex == 5,
          "h/l from Home walks to Sessions");
    dashboard.select(model::DashboardSection::Settings);
    dashboard.moveNavigation(1);
    check(dashboard.section == model::DashboardSection::Manifests && dashboard.navigationIndex == 0,
          "wrap past Settings lands Manifests (left of pill)");
    dashboard.moveNavigation(-1);
    check(dashboard.section == model::DashboardSection::Settings,
          "wrap backward from Manifests lands Settings");

    session::SessionManager::SessionInfo first;
    first.id = "first";
    session::SessionManager::SessionInfo second;
    second.id = "second";
    dashboard.sessions = {first, second};
    dashboard.moveSession(1);
    check(dashboard.selectedSession() && dashboard.selectedSession()->id == "second",
          "dashboard session selection moves to next record");
    dashboard.moveSession(20);
    check(dashboard.sessionIndex == 1, "dashboard session selection clamps safely");

    check(model::relativeTimeAgo("") == "—", "relativeTimeAgo empty → em dash");
    check(model::relativeTimeAgo("junk") == "junk", "relativeTimeAgo garbage passthrough");

    dashboard.homeCursor = 0;
    dashboard.sessions = {first, second};
    dashboard.moveHome(1);
    check(dashboard.homeCursor == 1, "Home cursor walks actions first");
    dashboard.moveHome(20);
    int maxHome = model::DashboardState::kHomeActionN + 2 - 1;
    check(dashboard.homeCursor == maxHome, "Home cursor clamps to actions+recent");
    dashboard.moveHome(-20);
    check(dashboard.homeCursor == 0, "Home cursor wraps/clamps to 0");
}

void test_dashboard_session_controller() {
    std::string base = "/tmp/leviathan-dashboard-sessions-" + std::to_string(::getpid());
    session::SessionManager sessions(base);
    Session existing = sessions.create("resume-me", "coder", "gpt-5.5", "openai-codex");
    existing.records.push_back({SessionRecord::USER, "hello", "", ""});
    existing.records.push_back({SessionRecord::AGENT, "hi", "", ""});
    sessions.save(existing);

    model::DashboardState dashboard;
    // Explicit temp store — global scope so foreign ids are visible
    // (per-project filtering is the default-store view policy).
    dashboard.refreshSessions(sessions, true);
    bool loadedAgent = false;
    auto resumed = model::resumeDashboardSession(
        dashboard, sessions, [&](const std::string& id) { loadedAgent = id == "resume-me"; });
    check(resumed.ok && resumed.sessionId == "resume-me" && resumed.records.size() == 2 && loadedAgent,
          "dashboard controller resumes selected structured session");

    bool clearedAgent = false;
    auto created = model::createDashboardSession(
        dashboard, sessions, "coder", "gpt-5.5", "openai-codex",
        [&] { clearedAgent = true; }, "new-session");
    // Vet-fix: vet-fix: end-of-life tests must follow the new semantics —
    // createDashboardSession now ARMS the session id (sets agent.sessionId)
    // but does NOT write the file. The file is persisted by Agent::saveSession
    // only when the run produced real content. So the file should NOT exist
    // yet, unless something else has gated-persisted.
    check(created.ok && created.sessionId == "new-session" && clearedAgent &&
              !sessions.exists("new-session"),
          "dashboard controller arms session id without writing empty file");
    // If we now persist through the manager, the file appears.
    sessions.save(sessions.load("new-session"));
    check(sessions.exists("new-session"),
          "dashboard controller lets the manager persist on demand");
    std::filesystem::remove_all(base);
}

void test_chat_persistence() {
    std::string path = "/tmp/leviathan-chat-history-test-" + std::to_string(::getpid());
    std::vector<std::string> saved = {"first", "second", "second", "third"};
    check(chat::savePromptHistory(saved, path, 3), "prompt history saves atomically");
    auto loaded = chat::loadPromptHistory(path);
    check(loaded.size() == 2 && loaded[0] == "second" && loaded[1] == "third",
          "prompt history loads bounded deduplicated entries");
    std::filesystem::remove(path);

    std::vector<SessionRecord> records;
    records.push_back({SessionRecord::USER, "hello", "", ""});
    records.push_back({SessionRecord::AGENT, "hi", "", ""});
    records.push_back({SessionRecord::TOOL_CALL, "read x", "", ""});
    records.push_back({SessionRecord::TOOL_RESULT, "x contents", "", ""});
    ShellModel model;
    model.loadSessionRecords(records);
    check(model.rootRows.size() == 4, "session replay loads every structured record");
    check(model.rootRows[0].kind == TimelineKind::User &&
              model.rootRows[1].kind == TimelineKind::Response &&
              model.rootRows[2].kind == TimelineKind::Action &&
              model.rootRows[3].kind == TimelineKind::Result,
          "session replay maps record roles to chat rows");
}


void test_slash_tab_completion_lcp_and_stop_command() {
    auto matches = chat::completeChatCommand("/st");
    bool hasStop = false;
    for (const auto& m : matches)
        if (m == "/stop") hasStop = true;
    check(hasStop, "tab candidates include /stop");
    auto lcp = chat::commonPrefixOf(matches);
    check(lcp.rfind("/st", 0) == 0, "common prefix keeps /st stem");

    auto se = chat::completeChatCommand("/se");
    bool hasSessions = false;
    for (const auto& m : se)
        if (m == "/sessions") hasSessions = true;
    check(hasSessions, "tab candidates include /sessions for /se prefix");

    auto only = chat::completeChatCommand("/truncate");
    check(only.size() == 1 && only[0] == "/truncate", "/truncate is completable");

    auto stop = chat::executeChatCommand("/stop");
    check(stop.handled && stop.stopLoop, "/stop sets stopLoop");
    auto goneAlias = chat::executeChatCommand("/cont");
    check(goneAlias.title == "unknown command", "alias slop removed (/cont unknown)");

    auto newCmd = chat::executeChatCommand("/new default");
    check(newCmd.newSession && newCmd.newAgentArg == "default", "/new parses optional agent");
    check(chat::executeChatCommand("/stats").statsCommand, "/stats classifies");
    check(chat::executeChatCommand("/doctor").doctorCommand, "/doctor classifies");
    check(chat::executeChatCommand("/undo").blockUndo, "/undo classifies");
    check(chat::executeChatCommand("/redo").blockRedo, "/redo classifies");
    auto expCmd = chat::executeChatCommand("/expand none");
    check(expCmd.expandBlocks && expCmd.expandArg == "none", "/expand parses arg");
}

// ── Composer command batching ──────────────────────────────────────────
// Hermetic: build synthetic skills/prompts, then verify parse/compose.
static chat::DynamicChatCommand makeDynamic(const std::string& name,
                                            const std::string& kind,
                                            const std::string& body) {
    chat::DynamicChatCommand c;
    c.name = "/" + name + ":" + kind;
    c.kind = kind;
    c.body = body;
    return c;
}

void test_composer_batch_parse_and_compose() {
    using chat::DynamicChatCommand;
    std::vector<DynamicChatCommand> cmds;
    cmds.push_back(makeDynamic("manifest", "skill",
                               "MANIFEST-SKILL-BODY\n$ARGUMENTS"));
    cmds.push_back(makeDynamic("review", "prompt",
                               "REVIEW-PROMPT-BODY\nargs={{args}}"));

    // User writes /kind:name (e.g. /skill:manifest); canonical is /name:kind.
    auto b1 = chat::parseComposerBatch("/skill:manifest /prompt:review audit this repo", cmds);
    check(b1.anyCommand && b1.commands.size() == 2, "batch sees 2 tags");
    check(b1.allResolved, "both tags resolved across /kind:name orientation");
    check(b1.commands[0].kind == "skill" && b1.commands[1].kind == "prompt",
          "tag kinds resolved from canonical");
    check(b1.commands[0].name == "/manifest:skill" &&
          b1.commands[1].name == "/review:prompt",
          "tags canonicalized to /name:kind");
    // Trailing text after the last tag (multi-tag) becomes the plain ask.
    check(b1.plainText == "audit this repo", "trailing text threads as plain ask");
    check(b1.commands[0].expanded.find("MANIFEST-SKILL-BODY") != std::string::npos,
          "skill body expanded");
    check(b1.commands[1].expanded.find("REVIEW-PROMPT-BODY") != std::string::npos,
          "prompt body expanded");

    // A single tag keeps trailing text as its $ARGUMENTS (backward compatible).
    auto b2 = chat::parseComposerBatch("/skill:manifest  \n focus the engine", cmds);
    check(b2.commands.size() == 1, "single skill tag");
    check(b2.plainText.empty(), "single tag: no plain ask split");
    check(b2.commands[0].expanded.find("focus the engine") != std::string::npos,
          "single-tag trailing text is its args");

    // Unknown tag flagged unresolved but doesn't crash.
    auto b3 = chat::parseComposerBatch("/skill:nope hi", cmds);
    check(b3.anyCommand && b3.commands.size() == 1, "unknown tag still a command");
    check(!b3.allResolved, "unknown tag marks allResolved false");
    check(!b3.commands[0].resolved, "the unknown command is unresolved");

    // composeBatchPrompt joins bodies in order, then the plain ask.
    std::string prompt = chat::composeBatchPrompt(b1);
    check(prompt.find("MANIFEST-SKILL-BODY") < prompt.find("REVIEW-PROMPT-BODY"),
          "compose keeps command order");
    check(prompt.find("audit this repo") != std::string::npos,
          "compose includes the plain ask");
    check(prompt.find("REVIEW-PROMPT-BODY") < prompt.find("audit this repo"),
          "plain ask composed after command bodies");

    // Empty input → empty batch.
    auto b0 = chat::parseComposerBatch("   ", cmds);
    check(b0.empty(), "whitespace-only input yields empty batch");

    // Canonical /name:kind also parses.
    auto b4 = chat::parseComposerBatch("/manifest:skill /review:prompt go", cmds);
    check(b4.commands.size() == 2 && b4.allResolved,
          "canonical /name:kind parses too");
    check(b4.plainText == "go", "canonical form threads plain ask");
}

void test_chat_ask_dialog_channel() {
    Json::Value params;
    params["chainTitle"] = "Choose target";
    Json::Value card;
    card["id"] = "target";
    card["type"] = "choice";
    card["title"] = "Target";
    card["options"].append("reader");
    card["options"].append("tester");
    params["cards"].append(card);

    AgentBridge bridge;
    auto future = std::async(std::launch::async, [&] { return bridge.requestAsk(params); });
    for (int i = 0; i < 100 && !bridge.askPending(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    auto events = bridge.drain();
    check(events.size() == 1 && events[0].kind == UiEventKind::AskDialog,
          "ask channel publishes dialog event");

    ShellModel model;
    model.apply(events[0]);
    check(model.askActive && model.askDialog.current() &&
              model.askDialog.current()->type == "choice",
          "ask dialog event activates parsed card state");
    chat::advanceDialog(model.askDialog, "reader");
    bridge.completeAsk(model.askDialog.results);
    Json::Value result = future.get();
    check(result["success"].asBool() && result["results"]["target"].asString() == "reader",
          "ask channel returns card result to worker");

    Json::Value numberParams;
    Json::Value numberCard;
    numberCard["id"] = "count";
    numberCard["type"] = "number";
    numberCard["numberMin"] = 2;
    numberCard["numberMax"] = 4;
    numberParams["cards"].append(numberCard);
    auto numberState = chat::parseDialogState(numberParams);
    check(!chat::handleDialogLine(numberState, "1") && !numberState.error.empty(),
          "ask number card enforces lower bound");
    check(chat::handleDialogLine(numberState, "3") && numberState.results["count"].asInt() == 3,
          "ask number card accepts valid value");

    Json::Value confirmParams;
    Json::Value confirmCard;
    confirmCard["id"] = "danger";
    confirmCard["type"] = "type_confirm";
    confirmCard["confirmWord"] = "DELETE";
    confirmParams["cards"].append(confirmCard);
    auto confirmState = chat::parseDialogState(confirmParams);
    check(!chat::handleDialogLine(confirmState, "delete"), "type-confirm rejects wrong case/value");
    check(chat::handleDialogLine(confirmState, "DELETE"), "type-confirm accepts exact word");

    // Notes-only dialog: drain/settleAsk must complete the bridge without keys.
    Json::Value notesParams;
    Json::Value noteCard;
    noteCard["id"] = "n1";
    noteCard["type"] = "note";
    noteCard["title"] = "FYI";
    notesParams["cards"].append(noteCard);
    AgentBridge notesBridge;
    auto notesFuture =
        std::async(std::launch::async, [&] { return notesBridge.requestAsk(notesParams); });
    for (int i = 0; i < 100 && !notesBridge.askPending(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ShellModel notesModel;
    notesModel.drain(notesBridge);
    Json::Value notesResult = notesFuture.get();
    check(notesResult["success"].asBool() && !notesBridge.askPending(),
          "model drain settleAsk completes notes-only ask_tool");

    // Worker timeout must time out with canonical shape AND publish a result
    // event so the TUI drops the stale overlay instead of showing it forever.
    Json::Value timeoutParams;
    timeoutParams["timeout_sec"] = 1;
    timeoutParams["title"] = "Wait";
    Json::Value timeoutCards(Json::arrayValue);
    Json::Value timeoutCard;
    timeoutCard["id"] = "q";
    timeoutCard["type"] = "text";
    timeoutCard["title"] = "Answer?";
    timeoutCards.append(timeoutCard);
    timeoutParams["cards"] = timeoutCards;
    AgentBridge timeoutBridge;
    auto timeoutFuture = std::async(std::launch::async,
                                    [&] { return timeoutBridge.requestAsk(timeoutParams); });
    for (int i = 0; i < 100 && !timeoutBridge.askPending(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ShellModel timeoutModel;
    auto timeoutEvents = timeoutBridge.drain();
    for (const auto& ev : timeoutEvents) timeoutModel.apply(ev);
    check(timeoutModel.askActive, "timeout test opens ask overlay");
    Json::Value timeoutResult = timeoutFuture.get();
    check(timeoutResult["timed_out"].asBool() && !timeoutResult["success"].asBool() &&
              !timeoutResult["cancelled"].asBool() && timeoutResult.isMember("error"),
          "ask timeout returns timed_out shape");
    auto closeEvents = timeoutBridge.drain();
    for (const auto& ev : closeEvents) timeoutModel.apply(ev);
    check(!timeoutModel.askActive && timeoutModel.askDialog.timed_out,
          "ask timeout event drops overlay and marks DialogState.timed_out");
}

void test_ask_s5_card_types_and_empty_optional() {
    auto parseOne = [](const Json::Value& card) {
        Json::Value params;
        params["cards"].append(card);
        return chat::parseDialogState(params);
    };
    {
        Json::Value c;
        c["id"] = "tags"; c["type"] = "multi_choice"; c["title"] = "Tags";
        c["options"].append("a"); c["options"].append("b"); c["options"].append("c");
        c["minSelect"] = 1; c["maxSelect"] = 2;
        auto st = parseOne(c);
        check(chat::handleDialogLine(st, "1,3") && st.completed &&
                  st.results["tags"].isArray() && st.results["tags"].size() == 2 &&
                  st.results["tags"][0].asString() == "a" &&
                  st.results["tags"][1].asString() == "c",
              "ask multi_choice accepts within min/max selection");
        auto st2 = parseOne(c);
        check(!chat::handleDialogLine(st2, "1,2,3") && !st2.error.empty(),
              "ask multi_choice rejects over maxSelect");
    }
    {
        Json::Value c;
        c["id"] = "order"; c["type"] = "ranker"; c["title"] = "Rank";
        c["options"].append("x"); c["options"].append("y"); c["options"].append("z");
        auto st = parseOne(c);
        check(chat::handleDialogLine(st, "3,1,2") && st.completed &&
                  st.results["order"].isArray() &&
                  st.results["order"][0].asString() == "z" &&
                  st.results["order"][2].asString() == "y",
              "ask ranker preserves chosen order");
    }
    {
        Json::Value c;
        c["id"] = "kv"; c["type"] = "key_value"; c["title"] = "Vars";
        auto st = parseOne(c);
        check(chat::handleDialogLine(st, "a=1, b=two") && st.completed &&
                  st.results["kv"]["a"].asString() == "1" &&
                  st.results["kv"]["b"].asString() == "two",
              "ask key_value parses key=value pairs");
    }
    {
        Json::Value c;
        c["id"] = "opt"; c["type"] = "text"; c["title"] = "Optional"; c["required"] = false;
        auto st = parseOne(c);
        check(chat::handleDialogLine(st, "") && st.completed &&
                  st.results["opt"].asString().empty(),
              "ask optional text accepts empty string");
        Json::Value res = leviathan::tools::askResult(true, false, false, st.results);
        check(res["success"].asBool() && res["count"].asInt() == 1 &&
                  res["answered"][0].asString() == "opt",
              "ask optional empty answer still counts as answered key");
        c["required"] = true;
        auto req = parseOne(c);
        check(!chat::handleDialogLine(req, "") && !req.error.empty(),
              "ask required text rejects empty answer");
    }
    {
        Json::Value c;
        c["id"] = "pw"; c["type"] = "secret"; c["title"] = "Token";
        auto st = parseOne(c);
        check(chat::handleDialogLine(st, "s3cret") && st.completed &&
                  st.results["pw"].asString() == "s3cret",
              "ask secret captures masked input value");
    }
}

void test_classic_vs_progressive_streaming() {
    auto makeAction = [](bool partial) {
        ProtocolEvent pe;
        pe.kind = ProtocolEventKind::ACTION;
        pe.action.type = "tool";
        pe.action.name = "grep";
        pe.action.id = "a1";
        pe.action.mode = "sync";
        pe.action.body = "{\"pattern\":\"x\"}";
        pe.action.partial = partial;
        return pe;
    };
    auto makeResult = [](bool partial) {
        ProtocolEvent pe;
        pe.kind = ProtocolEventKind::RESULT;
        pe.result.id = "a1";
        pe.result.ok = true;
        pe.result.toolName = "grep";
        pe.result.summary = partial ? "live partial" : "final output";
        pe.result.partial = partial;
        return pe;
    };
    auto countKind = [](const ShellModel& m, TimelineKind k) {
        int n = 0;
        for (const auto& r : m.rootRows) if (r.kind == k) ++n;
        return n;
    };
    {
        ShellModel m;
        m.streamingMode = 0;  // classic snapshot mode
        m.apply(UiEvent::protocolEvent(makeAction(true), 0));
        check(countKind(m, TimelineKind::Action) == 0,
              "classic mode suppresses partial action row");
        m.apply(UiEvent::protocolEvent(makeAction(false), 0));
        check(countKind(m, TimelineKind::Action) == 1,
              "classic mode shows action once closed");
        m.apply(UiEvent::protocolEvent(makeResult(true), 1));
        check(countKind(m, TimelineKind::Result) == 0,
              "classic mode suppresses partial result row");
        m.apply(UiEvent::protocolEvent(makeResult(false), 1));
        check(countKind(m, TimelineKind::Result) == 1,
              "classic mode shows result once final");
    }
    {
        ShellModel m;
        m.streamingMode = 1;  // progressive live mode
        m.apply(UiEvent::protocolEvent(makeAction(true), 0));
        m.apply(UiEvent::protocolEvent(makeResult(true), 1));
        check(countKind(m, TimelineKind::Action) == 1 &&
                  countKind(m, TimelineKind::Result) == 1,
              "progressive mode shows partial action + partial result live");
    }
    {
        ProtocolEvent a = makeAction(false);
        ProtocolEvent b = a;
        b.action.body = a.action.body;  // same-size body mutation check
        b.action.body[0] = ' ';
        check(!sameProtocolEvent(a, b),
              "same-size action body rewrite is dirty (no append-only assumption)");
        ProtocolEvent t1;
        t1.kind = ProtocolEventKind::THOUGHT;
        t1.text = std::string(120, 'a');
        ProtocolEvent t2 = t1;
        t2.text[60] = 'b';
        check(!sameProtocolEvent(t1, t2), "same-size thought rewrite is dirty");
    }
}

void test_chat_commands() {
    auto help = chat::executeChatCommand("/help");
    check(help.handled && help.title == "commands" && help.lines.size() >= 6,
          "chat help command renders command catalog");

    chat::ChatCommandContext ctx;
    ctx.manifestPath = "manifests/agents/coder/agent.yml";
    ctx.toolCount = 3;
    ctx.subAgentCount = 2;
    auto manifests = chat::executeChatCommand("/manifests", ctx);
    check(manifests.handled && manifests.title == "active surface",
          "chat manifests command is handled locally");
    bool hasTools = false;
    for (const auto& line : manifests.lines)
        if (line == "tools     3") hasTools = true;
    check(hasTools, "chat manifests command reports active counts");

    check(chat::executeChatCommand("/clear").clearTranscript, "chat clear command classified");
    check(chat::executeChatCommand("/thoughts").toggleThoughts, "chat thoughts command classified");
    check(chat::executeChatCommand("/raw").toggleRaw, "chat raw command classified");
    check(chat::executeChatCommand("/theme").toggleTheme, "chat theme command classified");
    auto neonTheme = chat::executeChatCommand("/theme neon");
    check(neonTheme.toggleTheme && neonTheme.themeName == "neon", "chat theme accepts explicit neon selection");
    auto badTheme = chat::executeChatCommand("/theme radioactive");
    check(!badTheme.toggleTheme && !badTheme.lines.empty(), "chat theme rejects unknown palette");
    chat::ChatCommandContext dev;
    dev.devMode = true;
    check(chat::executeChatCommand("/debug prompts", dev).showPrompts, "/debug prompts classified");
    check(chat::executeChatCommand("/debug dump-prompt", dev).dumpPrompts, "/debug dump-prompt classified");
    check(chat::executeChatCommand("/cp-all").copyAll, "chat copy-all command classified");
    check(chat::executeChatCommand("/debug copy-raw", dev).copyRaw, "/debug copy-raw classified");
    check(!chat::executeChatCommand("/debug prompts").showPrompts, "/debug denied without dev mode");
    check(chat::executeChatCommand("/quit").quit, "chat quit command classified");
    auto dynamic = chat::discoverDynamicChatCommands();
    check(!dynamic.empty(), "dynamic prompt/skill catalog is discovered");
    auto debugger = chat::completeChatCommand("/debug");
    bool hasDebugger = false;
    for (const auto& name : debugger)
        if (name.rfind("/debugger", 0) == 0) hasDebugger = true;
    check(hasDebugger, "dynamic command participates in completion");
    auto expanded = chat::executeChatCommand("/debugger parser crash");
    check(expanded.handled && !expanded.composerReplacement.empty() &&
              expanded.composerReplacement.find("parser crash") != std::string::npos,
          "dynamic command expands arguments into composer text");

    auto unknown = chat::executeChatCommand("/nope");
    check(unknown.handled && unknown.title == "unknown command",
          "unknown slash command is not sent to model");
    {
        chat::ChatCommandContext sctx;
        sctx.activeSessionId = "substrate-1234567890-0001";
        auto sid = chat::executeChatCommand("/session id", sctx);
        check(sid.lines.size() == 1 && sid.lines[0] == sctx.activeSessionId,
              "/session id prints bare active session id");
        auto scopy = chat::executeChatCommand("/session copy", sctx);
        check(!scopy.lines.empty() && scopy.lines[0] == sctx.activeSessionId,
              "/session copy prints and copies active session id");
        auto sshow = chat::executeChatCommand("/session", sctx);
        bool hasId = false, hasYank = false;
        for (const auto& l : sshow.lines) {
            if (l.find(sctx.activeSessionId) != std::string::npos) hasId = true;
            if (l.rfind("yank", 0) == 0) hasYank = true;
        }
        check(hasId && hasYank, "/session show includes id + yank line");
    }

}

void test_chat_prompt_history() {
    ShellModel model;
    model.composer.value = "first prompt";
    model.composer.cursor = static_cast<int>(model.composer.value.size());
    check(model.submitComposer(), "first prompt submits");
    model.composer.value = "second prompt";
    model.composer.cursor = static_cast<int>(model.composer.value.size());
    check(model.submitComposer(), "second prompt submits");

    model.composer.value = "draft";
    model.composer.cursor = 5;
    check(model.historyPrevious() && model.composer.value == "second prompt",
          "history up recalls latest prompt");
    check(model.historyPrevious() && model.composer.value == "first prompt",
          "history up recalls older prompt");
    check(model.historyNext() && model.composer.value == "second prompt",
          "history down moves toward latest prompt");
    check(model.historyNext() && model.composer.value == "draft",
          "history down restores draft");
}

void test_chat_protocol_reducer_updates_in_place() {
    ShellModel model;
    model.apply(UiEvent::status("agent running"));
    check(model.rootRows.empty(), "status stays out of transcript");

    model.apply(UiEvent::token("raw bytes"));
    check(countRows(model, TimelineKind::Stream) == 0, "FULL mode stream stays out of transcript");

    ProtocolEvent action = actionEvent("agent", "reader", "ping_reader", "ping");
    model.apply(UiEvent::protocolEvent(action, 0));
    model.apply(UiEvent::protocolEvent(action, 0));
    check(countRows(model, TimelineKind::Action) == 1 && model.actionCount == 1,
          "duplicate action update does not append");
    check(model.pendingOps == 1, "action remains pending");

    ProtocolEvent progress = resultEvent("ping_reader", true, "reader is running…", "reader");
    progress.result.elapsedMs = 0;
    model.apply(UiEvent::protocolEvent(progress, 1));
    check(countRows(model, TimelineKind::Result) == 0 && model.resultCount == 0,
          "progress placeholder is not a completed result row");

    ProtocolEvent result = resultEvent("ping_reader", true, "reader available", "reader");
    model.apply(UiEvent::protocolEvent(result, 1));
    check(countRows(model, TimelineKind::Result) == 1 && model.resultCount == 1,
          "final result replaces placeholder slot");
    check(model.pendingOps == 0, "final result clears pending action");

    model.apply(UiEvent::protocolEvent(responseEvent("I"), 2));
    model.apply(UiEvent::protocolEvent(responseEvent("I pinged reader."), 2));
    check(countRows(model, TimelineKind::Response) == 1,
          "partial response updates one transcript row");
    check(model.rootRows.back().body == "I pinged reader.", "response row contains latest text");
    model.rebuildViews();
    bool hasAgentLabel = false;
    bool hasLeviathanLabel = false;
    for (const auto& line : model.transcriptView.lines) {
        if (line.find("reader") != std::string::npos && line.find("AGENT  ") == std::string::npos &&
            line.find("TOOL  ") == std::string::npos)
            hasAgentLabel = true;
        if (line.find("LEVIATHAN") != std::string::npos) hasLeviathanLabel = true;
    }
    check(hasAgentLabel && hasLeviathanLabel, "transcript uses semantic agent/assistant labels without type prefixes");

    UiEvent done;
    done.kind = UiEventKind::TurnDone;
    done.text = "I pinged reader.";
    model.apply(done);
    check(countRows(model, TimelineKind::Final) == 0,
          "turn done does not duplicate an existing response");

    model.apply(UiEvent::status("agent running"));
    check(model.actionCount == 0 && model.resultCount == 0 && model.pendingOps == 0,
          "new turn resets per-turn action metrics");
    check(model.tokenBytes == 0 && model.raw.empty(), "new turn resets stream metrics");

    UiEvent cancelled;
    cancelled.kind = UiEventKind::TurnDone;
    cancelled.text = "[cancelled]";
    model.apply(cancelled);
    check(model.status == "cancelled" && !model.running, "cancelled turn has truthful terminal state");
}

void test_chat_turn_start_timestamp_lifecycle() {
    // turnStartMs is captured on the false->true running transition (status
    // event) and cleared on turn end (TurnDone, Error) so the dashboard live
    // metrics line shows a fresh elapsed each turn and "—" when idle.
    ShellModel model;
    check(model.turnStartMs == 0, "turn start timestamp is zero when idle");

    model.apply(UiEvent::status("agent running"));
    check(model.running && model.turnStartMs > 0,
          "turn start timestamp is captured when a turn starts");

    int64_t firstStart = model.turnStartMs;
    UiEvent done;
    done.kind = UiEventKind::TurnDone;
    done.text = "ok";
    model.apply(done);
    check(!model.running && model.turnStartMs == 0,
          "turn start timestamp is cleared when the turn completes");

    model.apply(UiEvent::status("agent running"));
    check(model.turnStartMs > 0 && model.turnStartMs >= firstStart,
          "subsequent turn captures a fresh (non-decreasing) timestamp");
}

void test_chat_last_turn_summary_lifecycle() {
    // lastTurnElapsedMs is captured at turn end (TurnDone/Error) and persists
    // so the dashboard "last" line can show the previous turn's outcome and
    // duration after running flips back to false. The stored timestamps use
    // millisecond resolution, so back-to-back apply() calls within the same
    // millisecond legitimately produce a 0-ms difference; the sleeps below
    // guarantee a measurable elapsed so the assertions are meaningful.
    ShellModel model;
    check(model.lastTurnElapsedMs == 0, "last turn elapsed is zero before any turn");

    model.apply(UiEvent::status("agent running"));
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
    UiEvent done;
    done.kind = UiEventKind::TurnDone;
    done.text = "ok";
    model.apply(done);
    check(model.lastTurnElapsedMs >= 3,
          "last turn elapsed captures real elapsed time on TurnDone");
    check(!model.running && model.turnStartMs == 0,
          "turn end clears running and turnStartMs after capturing last");
    int64_t captured = model.lastTurnElapsedMs;

    model.apply(UiEvent::status("agent running"));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    done.text = "second";
    model.apply(done);
    check(model.lastTurnElapsedMs >= 5 && model.lastTurnElapsedMs >= captured,
          "subsequent turn updates last turn elapsed with fresh value");

    ShellModel err;
    err.apply(UiEvent::status("agent running"));
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    UiEvent errEvt;
    errEvt.kind = UiEventKind::Error;
    errEvt.text = "boom";
    err.apply(errEvt);
    check(err.lastTurnElapsedMs >= 2 && !err.running,
          "error path captures last turn elapsed and clears running");
}

void test_chat_last_response_body() {
    // The dashboard preview line reads the most recent Response row's body.
    // The helper returns empty when no Response row exists, and the latest
    // body when one does. Action/result rows do not count.
    ShellModel model;
    check(model.lastResponseBody().empty(),
          "last response body is empty with no timeline rows");

    ProtocolEvent action = actionEvent("agent", "reader", "ping_reader", "ping");
    model.apply(UiEvent::protocolEvent(action, 0));
    ProtocolEvent result = resultEvent("ping_reader", true, "ok", "reader");
    model.apply(UiEvent::protocolEvent(result, 1));
    check(model.lastResponseBody().empty(),
          "last response body is empty when only action/result rows exist");

    model.apply(UiEvent::protocolEvent(responseEvent("streaming partial"), 2));
    check(model.lastResponseBody() == "streaming partial",
          "last response body returns the Response row body");

    // A later response event (updated text) replaces the body; the helper
    // returns the latest.
    model.apply(UiEvent::protocolEvent(responseEvent("streaming final answer"), 2));
    check(model.lastResponseBody() == "streaming final answer",
          "last response body returns the most recent response text");
}

void test_chat_thought_rows_visible_by_default() {
    // Thinking tokens (real test-time-compute and harness-time <thought>/
    // <think>/<thinking> aliases) must stream visibly into the transcript
    // by default. The operator can hide them with the 't' toggle later.
    // This pins: (a) showThoughts default = true, (b) a THOUGHT protocol
    // event produces a Thought timeline row (not skipped), (c) the row's
    // body carries the thought text so it renders in the chat.
    ShellModel model;
    check(model.showThoughts == true,
          "showThoughts defaults to true (thoughts stream by default)");

    // Apply a THOUGHT protocol event and assert the timeline keeps it.
    model.apply(UiEvent::protocolEvent(thoughtEvent("reasoning across the thinking tag"), 0));
    bool found = false;
    for (const auto& r : model.rootRows) {
        if (r.kind == TimelineKind::Thought &&
            r.body.find("reasoning across the thinking tag") != std::string::npos) {
            found = true;
            break;
        }
    }
    check(found,
          "thought protocol event produces a Thought timeline row visible by default");
}




void test_subagent_history_continues_across_prompts() {
    // Non-ephemeral sub-agent: two parent prompts must share one history.
    // Drilldown (rowsFromAgent) must show BOTH parent missions + responses.
    AgentConfig rootCfg;
    rootCfg.name = "coder";
    rootCfg.provider = "noop";
    rootCfg.model = "noop";
    auto root = std::make_unique<Agent>(rootCfg, std::make_shared<NestNoopProvider>());

    AgentConfig childCfg;
    childCfg.name = "reader";
    childCfg.provider = "noop";
    childCfg.model = "noop";
    // Second prompt returns different text so we can see both in history.
    auto child = std::make_unique<Agent>(
        childCfg, std::make_shared<NestNoopProvider>(
                      "<response final=\"true\">ack-one</response>"));
    Agent* childRaw = child.get();
    root->addSubAgent(std::move(child));

    setenv("HOME", "/tmp", 1);
    childRaw->prompt("ping one", [](const std::string&, bool) {}, "", false,
                     PromptSource::ParentAgent, "coder");
    // Swap provider response for second call by prompting again — NestNoopProvider
    // is fixed-string; history still records both Parent lines + Agent outputs.
    childRaw->prompt("list tools", [](const std::string&, bool) {}, "", false,
                     PromptSource::ParentAgent, "coder");

    check(childRaw->history().size() >= 2,
          "child history has both parent turns (and agent outputs when present)");
    bool sawPing = false, sawTools = false;
    for (const auto& h : childRaw->history()) {
        if (h.find("ping one") != std::string::npos) sawPing = true;
        if (h.find("list tools") != std::string::npos) sawTools = true;
    }
    check(sawPing, "history retains first parent mission");
    check(sawTools, "history retains second parent mission");

    auto rows = rowsFromAgent(childRaw);
    bool rowPing = false, rowTools = false;
    for (const auto& r : rows) {
        if (r.body.find("ping one") != std::string::npos) rowPing = true;
        if (r.body.find("list tools") != std::string::npos) rowTools = true;
    }
    check(rowPing, "rowsFromAgent shows first parent mission");
    check(rowTools, "rowsFromAgent shows second parent mission");
}

void test_chat_multi_turn_does_not_clobber() {
    // Second turn must APPEND protocol rows, never overwrite the first turn.
    // Regression for the "overrides from the top" contiguity bug: REPL may
    // pre-set running=true before status("agent running"), so the mapping
    // epoch must still reset on every running status.
    ShellModel model;
    model.agentName = "coder";

    // Turn 1 user + response
    model.pushRow({TimelineKind::User, "you", "first question", true});
    model.running = true;  // simulate REPL pre-set before status
    {
        UiEvent st;
        st.kind = UiEventKind::Status;
        st.text = "agent running";
        model.apply(st);
    }
    {
        UiEvent pe;
        pe.kind = UiEventKind::Protocol;
        pe.protocolIndex = 0;
        pe.protocol.kind = ProtocolEventKind::THOUGHT;
        pe.protocol.text = "thinking about first";
        model.apply(pe);
    }
    {
        UiEvent pe;
        pe.kind = UiEventKind::Protocol;
        pe.protocolIndex = 1;
        pe.protocol.kind = ProtocolEventKind::RESPONSE;
        pe.protocol.text = "answer one";
        model.apply(pe);
    }
    {
        UiEvent td;
        td.kind = UiEventKind::TurnDone;
        td.text = "answer one";
        model.apply(td);
    }

    // Turn 2 — running already true again (REPL pattern)
    model.pushRow({TimelineKind::User, "you", "second question", true});
    model.running = true;
    {
        UiEvent st;
        st.kind = UiEventKind::Status;
        st.text = "agent running";
        model.apply(st);
    }
    {
        UiEvent pe;
        pe.kind = UiEventKind::Protocol;
        pe.protocolIndex = 0;  // agent cleared protocolEvents — index restarts
        pe.protocol.kind = ProtocolEventKind::THOUGHT;
        pe.protocol.text = "thinking about second";
        model.apply(pe);
    }
    {
        UiEvent pe;
        pe.kind = UiEventKind::Protocol;
        pe.protocolIndex = 1;
        pe.protocol.kind = ProtocolEventKind::RESPONSE;
        pe.protocol.text = "answer two";
        model.apply(pe);
    }

    bool hasFirst = false, hasSecond = false, hasAns1 = false, hasAns2 = false;
    bool clobbered = false;
    for (const auto& l : model.transcriptView.lines) {
        if (l.find("first question") != std::string::npos) hasFirst = true;
        if (l.find("second question") != std::string::npos) hasSecond = true;
        if (l.find("answer one") != std::string::npos) hasAns1 = true;
        if (l.find("answer two") != std::string::npos) hasAns2 = true;
        if (l.find("thinking about first") != std::string::npos &&
            l.find("thinking about second") != std::string::npos)
            clobbered = true;  // same line somehow
    }
    // Count thought bodies
    int thoughtFirst = 0, thoughtSecond = 0;
    for (const auto& l : model.transcriptView.lines) {
        if (l.find("thinking about first") != std::string::npos) ++thoughtFirst;
        if (l.find("thinking about second") != std::string::npos) ++thoughtSecond;
    }
    check(hasFirst, "multi-turn keeps first user message");
    check(hasSecond, "multi-turn keeps second user message");
    check(hasAns1, "multi-turn keeps first answer");
    check(hasAns2, "multi-turn keeps second answer");
    check(thoughtFirst >= 1, "first turn thought still present");
    check(thoughtSecond >= 1, "second turn thought present");
    check(!clobbered, "thoughts not merged onto one line");
}

void test_chat_empty_thoughts_not_rendered() {
    ShellModel model;
    model.showThoughts = true;
    TimelineRow empty;
    empty.kind = TimelineKind::Thought;
    empty.title = "thought";
    empty.body = "   \n\t";
    TimelineRow real;
    real.kind = TimelineKind::Thought;
    real.title = "thought";
    real.body = "actual reasoning";
    model.rootRows.push_back(std::move(empty));
    model.rootRows.push_back(std::move(real));
    model.rebuildViews();
    int thoughtHeaders = 0;
    bool hasReal = false;
    for (const auto& l : model.transcriptView.lines) {
        std::string trimmed = l;
        trimmed.erase(0, trimmed.find_first_not_of(' '));
        if (trimmed.rfind("…", 0) == 0) ++thoughtHeaders;
        if (l.find("actual reasoning") != std::string::npos) hasReal = true;
    }
    check(thoughtHeaders == 1, "empty/whitespace thought rows are not rendered");
    check(hasReal, "non-empty thought body still renders");
}

void test_chat_subagent_result_shows_final_no_auto_enter() {
    // Sub-agent RESULT in the parent transcript shows the child's final
    // response text as the body. No nested child blocks. No auto-enter —
    // ↳ Enter is manual only.
    AgentConfig rootCfg;
    rootCfg.name = "coder";
    rootCfg.provider = "noop";
    rootCfg.model = "noop";
    auto rootAgent = std::make_unique<Agent>(rootCfg, std::make_shared<NestNoopProvider>());

    AgentConfig childCfg;
    childCfg.name = "reader";
    childCfg.provider = "noop";
    childCfg.model = "noop";
    auto childAgent = std::make_unique<Agent>(childCfg,
        std::make_shared<NestNoopProvider>("<response final=\"true\">reader-ok</response>"));
    Agent* childRaw = childAgent.get();
    rootAgent->addSubAgent(std::move(childAgent));

    setenv("HOME", "/tmp", 1);
    childRaw->prompt("ping", [](const std::string&, bool) {}, "", true);
    check(childRaw->responseOutput().find("reader-ok") != std::string::npos,
          "child responseOutput holds final text");

    ShellModel model;
    model.agentName = "coder";
    model.setRootAgent(rootAgent.get());
    check(model.atRoot(), "starts at root — no auto-enter");

    // Simulate RESULT protocol event with empty/placeholder summary — the
    // model should fill body from the child's responseOutput.
    UiEvent ev;
    ev.kind = UiEventKind::Protocol;
    ev.protocolIndex = 0;
    ev.protocol.kind = ProtocolEventKind::RESULT;
    ev.protocol.result.id = "ping_reader";
    ev.protocol.result.ok = true;
    ev.protocol.result.summary = "reader";  // placeholder = action name
    ev.protocol.result.toolName = "reader";
    ev.protocol.result.elapsedMs = 12.0;
    model.apply(ev);

    check(model.atRoot(), "RESULT does not auto-enter child chat");

    bool headerFound = false;
    bool finalShown = false;
    for (const auto& l : model.transcriptView.lines) {
        if (l.find("✓") != std::string::npos && l.find("reader") != std::string::npos)
            headerFound = true;
        if (l.find("┌") != std::string::npos && l.find("reader") != std::string::npos)
            finalShown = true;
        if (l.find("reader-ok") != std::string::npos)
            finalShown = true;  // done well paints final reply
    }
    check(headerFound, "RESULT header present in parent");
    check(finalShown, "RESULT well shows final reply (not empty act0)");

    // Manual drill still works.
    check(model.enterSubAgent("reader"), "manual enterSubAgent works");
    check(!model.atRoot(), "manual drill leaves root");
    check(model.goBack(), "goBack returns to parent");
    check(model.atRoot(), "back at root after goBack");
}


void test_cancel_keeps_user_prompt() {
    ShellModel model;
    model.composer.value = "do the thing";
    model.composer.cursor = static_cast<int>(model.composer.value.size());
    check(model.submitComposer(), "submit arms turn");
    bool hasYou = false;
    for (const auto& r : model.rootRows)
        if (r.kind == TimelineKind::User && r.body.find("do the thing") != std::string::npos)
            hasYou = true;
    check(hasYou, "YOU row present immediately after submit");

    model.apply(UiEvent::status("agent running"));
    hasYou = false;
    for (const auto& r : model.rootRows)
        if (r.kind == TimelineKind::User && r.body.find("do the thing") != std::string::npos)
            hasYou = true;
    check(hasYou, "YOU row survives agent-running status");

    UiEvent cancelled;
    cancelled.kind = UiEventKind::TurnDone;
    cancelled.text = "[cancelled]";
    model.apply(cancelled);
    hasYou = false;
    for (const auto& r : model.rootRows)
        if (r.kind == TimelineKind::User && r.body.find("do the thing") != std::string::npos)
            hasYou = true;
    check(hasYou, "YOU row survives cancel TurnDone");
    check(model.status == "cancelled" && !model.running, "cancel terminal state");
}

void test_sanitize_blocks_binary_and_cleans_response() {
    // Binary blob (ELF-ish NUL + high non-UTF8 density) must collapse.
    std::string bin;
    bin.push_back('\x7f');
    bin.append("ELF");
    for (int i = 0; i < 200; ++i) bin.push_back(static_cast<char>(i % 32));
    for (int i = 0; i < 200; ++i) bin.push_back(static_cast<char>(0x80 + (i % 40)));
    std::string cleaned = sanitizeForDisplay(bin);
    check(cleaned.find("binary/non-text") != std::string::npos,
          "sanitize collapses binary/non-text payload");
    check(cleaned.find("ELF") == std::string::npos || cleaned.find("binary") != std::string::npos,
          "sanitize does not paint raw ELF bytes as body");

    // Invalid UTF-8 sequence replaced, not passed through as garbage cells.
    std::string badUtf8 = "ok ";
    badUtf8.push_back(static_cast<char>(0xFF));
    badUtf8.push_back(static_cast<char>(0xFE));
    badUtf8.append(" end");
    std::string u = sanitizeForDisplay(badUtf8);
    check(u.find("ok") != std::string::npos && u.find("end") != std::string::npos,
          "sanitize keeps surrounding text around bad UTF-8");
    // Must not contain the raw 0xFF byte.
    bool hasRaw = false;
    for (unsigned char c : u)
        if (c == 0xFF || c == 0xFE) hasRaw = true;
    check(!hasRaw, "sanitize strips invalid high bytes");

    // Streaming upsert path sanitizes Response bodies (the live bug path).
    ShellModel model;
    ProtocolEvent pe;
    pe.kind = ProtocolEventKind::RESPONSE;
    pe.text = bin;
    AgentBridge bridge;
    bridge.publish(UiEvent::protocolEvent(std::move(pe), 0));
    model.drain(bridge);
    bool blocked = false;
    for (const auto& r : model.rootRows) {
        if (r.kind == TimelineKind::Response || r.kind == TimelineKind::Final) {
            blocked = r.body.find("binary/non-text") != std::string::npos ||
                      r.body.find("not shown") != std::string::npos;
            // Also accept if body is short marker-like and has no NULs.
            if (!blocked) {
                bool nul = false;
                for (unsigned char c : r.body)
                    if (c == 0) nul = true;
                blocked = !nul && r.body.size() < bin.size();
            }
        }
    }
    check(blocked, "upsertProtocolRow sanitizes binary Response body");
}
}  // namespace

void test_block_operators_ops() {
    std::vector<SessionRecord> records;
    records.push_back({SessionRecord::USER, "first", "", ""});
    records.push_back({SessionRecord::AGENT, "second", "", ""});
    records.push_back({SessionRecord::USER, "third", "", ""});
    records.push_back({SessionRecord::AGENT, "fourth", "", ""});
    ShellModel model;
    model.loadSessionRecords(records);
    check(model.rootRows.size() == 4, "block ops fixture rows loaded");
    if (model.rootRows.size() != 4) return;
    model.selectedBlock = 1;
    model.blockVisualMode = ShellModel::BlockVisualMode::Range;
    model.blockVisualAnchor = 1;
    model.selectedBlock = 2;
    model.applyBlockVisualAfterMove();
    check(model.selectedBlocks.size() == 2, "range selection captures two blocks");
    check(model.deleteSelectedBlocksOp(), "delete selected blocks operation runs");
    check(model.rootRows.size() == 2, "delete removes selected rows");
    check(model.undoBlockOp(), "undo delete restores rows");
    check(model.rootRows.size() == 4, "undo restores row count");
    check(model.redoBlockOp(), "redo delete re-applies");
    check(model.rootRows.size() == 2, "redo removes rows again");
    check(model.undoBlockOp(), "second undo restores again");
    model.selectedBlock = 0;
    model.selectedBlocks.clear();
    check(model.moveSelectedBlocksOp(1), "move selected block down");
    check(model.rootRows.size() == 4 && model.rootRows[0].title == "second" ||
              model.rootRows[0].body == "second",
          "move swaps adjacent block down");
    check(model.undoBlockOp(), "undo move restores order");
    model.selectedBlocks.insert(0);
    model.selectedBlocks.insert(1);
    std::string refs = model.selectedBlocksRefs();
    check(!refs.empty() && refs.find("\n") != std::string::npos,
          "selectedBlocksRefs emits per-block stable refs");
    // clear/new session must not resurrect old rows/history via undo.
    model.selectedBlock = 0;
    model.selectedBlocks.clear();
    check(model.moveSelectedBlocksOp(1), "pre-clear edit recorded");
    model.clearTranscript();
    check(model.rootRows.empty(), "clearTranscript empties rows");
    check(!model.undoBlockOp() && model.rootRows.empty(),
          "undo after clearTranscript is a no-op (no cross-session resurrection)");
}

void test_persist_manifest_scalar() {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / ("lev_manifest_edit_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    fs::path f = dir / "agent.yml";
    {
        std::ofstream out(f);
        out << "kind: Agent\nname: testagent\ncognitive_engine:\n  primary:\n    provider: opencode-go\n    model: x\n    thinking_level: minimal # keep comment\n";
    }
    std::string err = leviathan::ui::persistManifestScalar(
        f.string(), {"cognitive_engine", "primary", "thinking_level"}, "high");
    check(err.empty(), "persistManifestScalar writes valid agent manifest");
    auto cfg = leviathan::ManifestLoader::loadAgentConfig(f.string());
    check(cfg.thinkingLevel == "high", "persisted thinking_level reloads via ManifestLoader");
    std::ifstream in(f);
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    check(s.find("keep comment") != std::string::npos, "manifest write preserves trailing comment");
    fs::remove_all(dir);
}

void test_manifest_import_ownership_tree() {
    DashboardState dash;
    dash.refreshManifests();
    bool foundDiscover = false, treeOwned = false;
    for (const auto& m : dash.manifests) {
        if (m.name == "context_discover" && m.ownerName == "default" && m.depth >= 1)
            foundDiscover = true;
        if (m.name == "tree" && m.ownerName == "default" && m.depth >= 1)
            treeOwned = true;
    }
    check(foundDiscover, "manifests tree shows default's imported manifests-lab context_discover");
    check(treeOwned, "manifests tree nests default's external tool imports");
}

void test_manifest_debug_model() {
    catalog::ManifestEntry e;
    e.kind = "tool";
    e.name = "tree";
    e.path = "manifests/tools/tree/tool.yml";
    e.relPath = "tools/tree/tool.yml";
    e.manifestsRoot = "manifests";
    e.summary = "Tree view";
    e.tags = {"tree", "read"};
    e.version = "1.0";
    if (!std::filesystem::exists(e.path)) return;
    catalog::ManifestEntry child;
    child.kind = "prompt";
    child.name = "child";
    child.path = "manifests/tools/tree/prompts/x.yml";
    child.ownerPath = e.path;
    auto info = model::buildManifestDebug(e, {e, child}, nullptr);
    auto joined = [&] {
        std::string s;
        for (auto& l : info.lines) s += l + "\n";
        return s;
    }();
    check(joined.find("── IDENTITY ──") != std::string::npos, "debug model identity section");
    check(joined.find("── VALIDATION ──") != std::string::npos, "debug model validation section");
    check(joined.find("✓ manifest file readable") != std::string::npos,
          "debug model validates readable manifest");
    check(joined.find("── MODULE ──") != std::string::npos &&
              joined.find("files:") != std::string::npos,
          "debug model summarizes module files");
    check(joined.find("children: 1 (prompt×1)") != std::string::npos,
          "debug model lists owned children by kind");
    check(joined.find("── LOCAL VCS ──") != std::string::npos, "debug model vcs section");
    check(info.kind == "tool" && info.name == "tree", "debug model identity fields");
}

void test_git_graph_model() {
    auto g = model::buildGitGraph();
    auto joined = [&] {
        std::string s;
        for (auto& l : g.lines) s += l + "\n";
        return s;
    }();
    check(!g.lines.empty(), "git graph model returns lines");
    check(joined.find("WORKING TREE") != std::string::npos, "git graph has working tree section");
    check(joined.find("RECENT GRAPH") != std::string::npos, "git graph has recent graph section");
    check(joined.find("ACTIONS") == std::string::npos, "git view carries no key legend");
}

void test_tool_card_projection() {
    ShellModel model;
    AgentBridge bridge;
    model.truncateBodies = true;
    size_t seq = 0;
    auto pub = [&](ProtocolEvent pe) { bridge.publish(UiEvent::protocolEvent(std::move(pe), seq++)); };
    pub(actionEvent("tool", "exec", "x1", "{\"command\":\"printf red\"}"));
    pub(resultEvent("x1", true, "\x1b[31mred\x1b[0m line\r\n\tindented " +
                                    std::string(300, 'x')));
    model.drain(bridge);
    std::string all;
    for (const auto& l : model.transcriptView.lines) all += l + "\n";
    check(all.find('\x1b') == std::string::npos && all.find("[31m") == std::string::npos,
          "ANSI escapes never reach chat lines");
    check(all.find("red line") != std::string::npos, "ANSI-stripped text intact");
    check(all.find('\t') == std::string::npos && all.find('\r') == std::string::npos,
          "tabs/CR normalized");
    check(all.find(std::string(120, 'x')) == std::string::npos &&
              all.find("xxx\xE2\x80\xA6xxx") != std::string::npos,
          "300-col token is middle-ellipsized");
    int resIdx = -1;
    for (size_t i = 0; i < model.transcriptView.lines.size(); ++i)
        if (model.transcriptView.lines[i].find("\xE2\x9C\x93") != std::string::npos) resIdx = int(i);
    check(resIdx > 0 && !model.transcriptView.lines[size_t(resIdx) - 1].empty(),
          "result header directly follows its action (one card)");
    check(all.find("TOOL") == std::string::npos && all.find("RESULT") == std::string::npos &&
              all.find("ACTION") == std::string::npos,
          "no TOOL/RESULT/ACTION word prefixes");
}

void test_shown_thought_never_flips_to_noise() {
    ShellModel model;
    model.showThoughts = true;
    AgentBridge bridge;
    size_t seq = 0;
    auto pub = [&](std::string text) {
        bridge.publish(UiEvent::protocolEvent(thoughtEvent(std::move(text)), 0));
        (void)seq;
        model.drain(bridge);
    };
    std::string prose = "I should compare the two configs before editing anything, ";
    pub(prose);
    std::string grown = prose;
    for (int i = 0; i < 40; ++i) grown += "read_file_tool_max_entries_path_glob_fs_read ";
    pub(grown);
    grown += " and finally the tail-marker sentence.";
    pub(grown);
    bool shown = false;
    for (const auto& r : model.rootRows)
        if (r.kind == TimelineKind::Thought && r.body.find("tail-marker") != std::string::npos)
            shown = true;
    check(shown, "a thought that began as prose keeps streaming when identifiers pile up (no freeze)");
}

void test_thought_header_is_a_real_header() {
    ShellModel model;
    model.showThoughts = true;
    model.agentName = "scribe";
    AgentBridge bridge;
    bridge.publish(UiEvent::protocolEvent(thoughtEvent("check the config then edit it"), 0));
    model.drain(bridge);
    std::string head;
    for (const auto& l : model.transcriptView.lines)
        if (l.find("\xE2\x80\xA6  thinking") != std::string::npos) head = l;
    check(!head.empty(), "thought header starts with glyph + 'thinking'");
    check(head.find("scribe") != std::string::npos, "thought header names the agent");
    check(head.find("6 words") != std::string::npos, "thought header counts words");
    check(head.find("\xE2\x96\xBE") != std::string::npos, "thought header shows expanded state");
    check(head.find("ms") != std::string::npos || head.find("s  ") != std::string::npos,
          "thought header shows elapsed");
}

void test_yaml_args_do_not_double_backslashes() {
    const std::string body = "{\"command\":\"printf '\\\\033[31mred\\\\033[0m'\",\"cwd\":\"/tmp\"}";
    const std::string y = formatActionBodyYaml(body);
    check(y.find("\\\\") == std::string::npos, "YAML args show \\033 once, not doubled");
    check(y.find("command: printf '\\033[31mred") != std::string::npos,
          "command value shown verbatim, unquoted when unambiguous");
}

// An answer names the engine that wrote it, whatever is configured when the
// session is opened again.
void test_answers_keep_their_engine() {
    AgentBridge bridge;
    ShellModel m;
    m.agentName = "a";
    m.agentProvider = "llamacpp";
    m.agentModel = "small";
    m.drain(bridge);
    m.appendRoot({TimelineKind::Response, "response", "one", true});
    m.running = true;
    m.upsertProtocol(0, {TimelineKind::Status, "fallback", "[FALLBACK] primary x/y failed (HTTP 500): switched engine to nvidia/big for this turn", true});
    m.drain(bridge);
    m.upsertProtocol(1, {TimelineKind::Response, "response", "two", true});
    check(m.rootRows[0].engine == "llamacpp/small" && m.rootRows[2].engine == "nvidia/big", "an answer is signed by who wrote it");
    std::deque<TimelineRow> kept;
    for (auto& r : deserializeTimeline(serializeTimeline({m.rootRows.begin(), m.rootRows.end()}))) kept.push_back(r);
    check(kept.size() == 2 && kept[0].engine == "llamacpp/small" && kept[1].engine == "nvidia/big", "and stays signed in the file");
    kept[0].engine.clear();  // saved before engines were kept
    ShellModel later;
    later.agentName = "a";
    later.agentProvider = "subq";
    later.agentModel = "other";
    later.rootRows.assign(kept.begin(), kept.end());
    later.markProjFull();
    later.rebuildViews();
    std::string all;
    for (const auto& l : later.transcriptView.lines) all += l + "\n";
    check(all.find("subq/other") == std::string::npos && all.find("nvidia/big") != std::string::npos,
          "opened under another engine, it does not borrow that name");
}

void test_recovery_notes_fold() {
    TimelineStore store;
    auto note = [](const char* body) { return TimelineRow{TimelineKind::Status, "status", body, true}; };
    TimelineRow answer{TimelineKind::Response, "response", "half an ans", true};
    store.upsertProtocol(0, answer);
    store.upsertProtocol(1, note("[AUTO-RETRY] provider error — continuing mission · HTTP 401 — Invalid API key"));
    store.upsertProtocol(2, note("[AUTO_CONTINUE] provider failure (transport) — mission continues: HTTP 401 — Invalid API key"));
    store.upsertProtocol(3, note("[AUTO-RETRY] empty response — continuing autonomous mission"));
    check(store.rootRows.size() == 2, "recovery notes share one block");
    check(store.rootRows[0].body == "half an ans", "what was streamed before the failure stays");
    const std::string& b = store.rootRows[1].body;
    check(b.rfind("No usable answer, 2 tries. HTTP 401, Invalid API key\n", 0) == 0, "the block says what is wrong: " + b.substr(0, 60));
    check(b.find("[AUTO_CONTINUE]") != std::string::npos, "every step is kept inside it");
    store.upsertProtocol(2, note("[AUTO_CONTINUE] again"));
    check(store.rootRows.size() == 2 && store.rootRows[1].body.find("No usable") == 0, "a repeated event does not undo the fold");
    store.upsertProtocol(4, note("[ALT] Repeated stalls (3): switched engine to a/b for the rest of this turn."));
    check(store.rootRows[1].body.rfind("Now on a/b after 2 tries", 0) == 0, "a switch is what the line says next");
    store.upsertProtocol(8, note("[PRIMARY] alt a/b exhausted retries. rotated to c/d within the ring. reason: CURL error: Failure when receiving data from the peer"));
    store.upsertProtocol(9, note("[FAILOVER_RING_RESET] no next tier available"));
    check(store.rootRows.size() == 2 && store.rootRows[1].body.rfind("Now on c/d after 2 tries. Failure when receiving", 0) == 0,
          "the whole ring stays one block");
    TimelineRow call{TimelineKind::Action, "grep", "{}", true};
    store.upsertProtocol(5, call);
    store.upsertProtocol(6, note("[AUTO-RETRY] x"));
    check(store.rootRows.size() == 4, "a new stretch after real work is its own block");
}

int main() {
    std::cout << "UI model tests\n";
    test_recovery_notes_fold();
    test_answers_keep_their_engine();
    test_tool_action_result();
    test_tool_card_projection();
    test_shown_thought_never_flips_to_noise();
    test_yaml_args_do_not_double_backslashes();
    test_thought_header_is_a_real_header();
    test_manifest_import_ownership_tree();
    test_persist_manifest_scalar();
    test_agent_drillability();
    test_missing_child_not_drillable();
    test_thought_toggle_and_path_prefix();
    test_generic_path_exists();
    test_command_inventory_agent_history();
    test_command_inventory_disabled_reasons();
    test_context_status_line();
    test_navigation_stack_agent_drill();
    test_workflow_run_hub_transitions();
    test_xml_action_rendering();
    test_evals_model();
    test_chat_input_and_block_visual_fixes();
    test_dashboard_model();
    test_manifest_debug_model();
    test_git_graph_model();
    test_dashboard_session_controller();
    test_chat_persistence();
    test_slash_tab_completion_lcp_and_stop_command();
    test_composer_batch_parse_and_compose();
    test_chat_ask_dialog_channel();
    test_chat_commands();
    test_ask_s5_card_types_and_empty_optional();
    test_classic_vs_progressive_streaming();
    test_chat_prompt_history();
    test_chat_protocol_reducer_updates_in_place();
    test_chat_turn_start_timestamp_lifecycle();
    test_chat_last_turn_summary_lifecycle();
    test_chat_last_response_body();
    test_chat_thought_rows_visible_by_default();
    test_subagent_history_continues_across_prompts();
    test_chat_multi_turn_does_not_clobber();
    test_chat_empty_thoughts_not_rendered();
    test_chat_subagent_result_shows_final_no_auto_enter();
    test_cancel_keeps_user_prompt();
    test_block_operators_ops();
    test_sanitize_blocks_binary_and_cleans_response();
    std::cout << "\n" << (failures == 0 ? "all passed" : "failures: " + std::to_string(failures)) << "\n";
    return failures == 0 ? 0 : 1;
}
