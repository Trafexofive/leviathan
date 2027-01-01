// =============================================================================
// agent-lib-LEVIATHAN — Workflow engine execution tests
//
// Verifies workflow manifests are not just prompt metadata: YAML-loaded
// workflows execute through WorkflowRuntime callbacks, resolve ${input.*} and
// ${step.*} variables, and honor on_error policy.
// =============================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "src/workflows/workflow_engine.hpp"

using namespace leviathan::workflows;
namespace fs = std::filesystem;

static int passed = 0, failed = 0;

#define TEST(name)                           \
    do {                                     \
        std::cout << "  " << name << "... "; \
    } while (0)
#define PASS()                 \
    do {                       \
        passed++;              \
        std::cout << "PASS\n"; \
    } while (0)
#define FAIL(msg)                             \
    do {                                      \
        failed++;                             \
        std::cout << "FAIL: " << msg << "\n"; \
        return;                               \
    } while (0)
#define CHECK(cond, msg) \
    do {                 \
        if (!(cond)) {   \
            FAIL(msg);   \
        }                \
    } while (0)

static void writeFile(const fs::path& p, const std::string& s) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p);
    f << s;
}

static fs::path fixturePath(const std::string& name) {
    fs::path root = fs::temp_directory_path() / "leviathan-workflow-engine-tests";
    fs::create_directories(root);
    return root / name;
}

struct ToolCall {
    std::string name;
    Json::Value params;
};

void test_yaml_workflow_executes_tool_steps_with_variable_resolution() {
    TEST("YAML workflow executes tool steps with input and step variables");

    fs::path wfPath = fixturePath("variable-resolution.yml");
    writeFile(wfPath, R"YAML(kind: Workflow
version: "1.0"
name: variable-resolution
summary: "exercise input and step interpolation"
steps:
  - id: echo_target
    type: tool
    tool: exec
    params:
      command: "echo ${input.target}"
  - id: consume_previous
    type: tool
    tool: exec
    params:
      command: "printf ${echo_target.output}"
)YAML");

    WorkflowEngine engine;
    auto& workflow = engine.load(wfPath.string());
    CHECK(workflow.isValid(), "workflow did not load");
    CHECK(workflow.name() == "variable-resolution", "workflow name not parsed");
    CHECK(workflow.steps().size() == 2, "workflow steps not parsed");

    std::vector<ToolCall> calls;
    WorkflowRuntime rt;
    rt.executeTool = [&](const std::string& name, const Json::Value& params) -> Json::Value {
        calls.push_back({name, params});
        Json::Value r;
        r["success"] = true;
        r["output"] = params.get("command", "").asString();
        return r;
    };

    Json::Value input;
    input["target"] = "src/core/agent.cpp";
    auto result = engine.execute(workflow, rt, input);

    CHECK(result.success, "workflow execution failed: " + result.error);
    CHECK(calls.size() == 2, "expected two tool calls");
    CHECK(calls[0].name == "exec", "first tool name wrong");
    CHECK(calls[0].params["command"].asString() == "echo src/core/agent.cpp",
          "input variable was not resolved");
    CHECK(calls[1].params["command"].asString() == "printf echo src/core/agent.cpp",
          "step output variable was not resolved");
    CHECK(result.stepIds.size() == 2, "step ids not recorded");
    CHECK(result.outputs.count("consume_previous") == 1, "final step output missing");

    PASS();
}

void test_on_error_skip_continues_after_failed_step() {
    TEST("on_error skip records diagnostic and continues");

    fs::path wfPath = fixturePath("skip-error.yml");
    writeFile(wfPath, R"YAML(kind: Workflow
version: "1.0"
name: skip-error
steps:
  - id: optional_step
    type: tool
    tool: optional
    on_error: skip
    params:
      command: "fail me"
  - id: required_step
    type: tool
    tool: required
    params:
      command: "still runs"
)YAML");

    WorkflowEngine engine;
    auto& workflow = engine.load(wfPath.string());
    CHECK(workflow.isValid(), "workflow did not load");

    std::vector<std::string> calls;
    WorkflowRuntime rt;
    rt.executeTool = [&](const std::string& name, const Json::Value&) -> Json::Value {
        calls.push_back(name);
        Json::Value r;
        if (name == "optional") {
            r["success"] = false;
            r["error"] = "optional failed";
        } else {
            r["success"] = true;
            r["output"] = "ok";
        }
        return r;
    };

    auto result = engine.execute(workflow, rt);

    CHECK(result.success, "skip failure should not fail workflow");
    CHECK(calls.size() == 2, "workflow did not continue after skipped failure");
    CHECK(result.diagnostics.size() == 1, "skip failure diagnostic missing");
    CHECK(result.diagnostics[0].find("optional failed") != std::string::npos,
          "skip diagnostic does not include tool error");
    CHECK(result.outputs.count("required_step") == 1, "required step output missing");

    PASS();
}

void test_on_error_abort_stops_after_failed_step() {
    TEST("on_error abort fails workflow and stops");

    fs::path wfPath = fixturePath("abort-error.yml");
    writeFile(wfPath, R"YAML(kind: Workflow
version: "1.0"
name: abort-error
steps:
  - id: required_step
    type: tool
    tool: required
    on_error: abort
    params:
      command: "fail me"
  - id: never_runs
    type: tool
    tool: later
    params:
      command: "must not run"
)YAML");

    WorkflowEngine engine;
    auto& workflow = engine.load(wfPath.string());
    CHECK(workflow.isValid(), "workflow did not load");

    std::vector<std::string> calls;
    WorkflowRuntime rt;
    rt.executeTool = [&](const std::string& name, const Json::Value&) -> Json::Value {
        calls.push_back(name);
        Json::Value r;
        r["success"] = false;
        r["error"] = "required failed";
        return r;
    };

    auto result = engine.execute(workflow, rt);

    CHECK(!result.success, "abort failure should fail workflow");
    CHECK(result.error == "required failed", "workflow error should preserve tool error");
    CHECK(calls.size() == 1, "workflow did not stop after abort failure");
    CHECK(result.outputs.count("never_runs") == 0, "aborted step output should be absent");

    PASS();
}

void test_agent_step_propagates_modifiers_to_callback() {
    TEST("agent step passes ephemeral + dump_context to callback");

    fs::path wfPath = fixturePath("agent-modifiers.yml");
    writeFile(wfPath, R"YAML(kind: Workflow
version: "1.0"
name: agent-modifiers
steps:
  - id: think
    type: agent
    agent: planner
    params:
      instruction: "outline a plan"
      ephemeral: true
      dump_context: true
  - id: follow_up
    type: agent
    agent: planner
    params:
      instruction: "execute the plan"
)YAML");

    WorkflowEngine engine;
    auto& workflow = engine.load(wfPath.string());
    CHECK(workflow.isValid(), "agent-modifiers workflow did not load");

    std::vector<WorkflowAgentInvocation> invocations;
    WorkflowRuntime rt;
    rt.executeAgent = [&](const WorkflowAgentInvocation& inv) -> Json::Value {
        invocations.push_back(inv);
        Json::Value r;
        r["success"] = true;
        r["output"] = "ok:" + inv.instruction;
        if (inv.dumpContext)
            r["trace"] = "trace-for:" + inv.name;
        return r;
    };

    auto result = engine.execute(workflow, rt);
    CHECK(result.success, "agent-modifiers workflow did not succeed");
    CHECK(invocations.size() == 2, "expected two agent invocations");

    // First step: ephemeral + dump_context true, instruction carried.
    CHECK(invocations[0].name == "planner", "first invocation name");
    CHECK(invocations[0].instruction == "outline a plan",
          "first invocation instruction");
    CHECK(invocations[0].ephemeral == true,
          "first invocation ephemeral not propagated");
    CHECK(invocations[0].dumpContext == true,
          "first invocation dump_context not propagated");

    // Second step: defaults — both modifiers false.
    CHECK(invocations[1].name == "planner", "second invocation name");
    CHECK(invocations[1].instruction == "execute the plan",
          "second invocation instruction");
    CHECK(invocations[1].ephemeral == false,
          "second invocation should default ephemeral to false");
    CHECK(invocations[1].dumpContext == false,
          "second invocation should default dump_context to false");

    // First step's output should include the trace the callback returned
    // when dump_context was honored.
    auto& thinkOut = result.outputs["think"];
    CHECK(thinkOut.isMember("trace"),
          "first agent step should expose trace when dump_context=true");
    CHECK(thinkOut["trace"].asString() == "trace-for:planner",
          "first agent step trace content");

    PASS();
}

void test_parallel_step_resolves_symbols_isolated_per_task() {
    TEST("parallel step resolves symbols safely (no shared-map data race)");

    fs::path wfPath = fixturePath("parallel-symbols.yml");
    writeFile(wfPath, R"YAML(kind: Workflow
version: "1.0"
name: parallel-symbols
steps:
  - id: race
    type: parallel
    steps:
      - id: a
        type: tool
        tool: echo
        params:
          message: "from ${input.name}"
      - id: b
        type: tool
        tool: echo
        params:
          message: "from ${input.name}"
      - id: c
        type: tool
        tool: echo
        params:
          message: "from ${input.name}"
)YAML");

    WorkflowEngine engine;
    auto& workflow = engine.load(wfPath.string());
    CHECK(workflow.isValid(), "parallel-symbols workflow did not load");

    std::atomic<int> inFlight{0};
    std::atomic<int> maxInFlight{0};
    std::vector<std::string> messages;
    std::mutex m;
    WorkflowRuntime rt;
    rt.executeTool = [&](const std::string& name, const Json::Value& params) -> Json::Value {
        if (name == "echo") {
            int now = ++inFlight;
            int prev = maxInFlight.load();
            while (now > prev && !maxInFlight.compare_exchange_weak(prev, now)) {
            }
            // Hold the slot briefly so the other tasks can pile up.
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            inFlight--;
            std::lock_guard<std::mutex> lk(m);
            messages.push_back(params["message"].asString());
            Json::Value r;
            r["success"] = true;
            r["output"] = "ok";
            return r;
        }
        Json::Value r;
        r["success"] = false;
        r["error"] = "unknown tool";
        return r;
    };

    Json::Value input;
    input["name"] = "race-target";
    auto result = engine.execute(workflow, rt, input);
    CHECK(result.success, "parallel-symbols workflow did not succeed");
    CHECK(messages.size() == 3, "expected three parallel tool calls");
    CHECK(maxInFlight.load() >= 2,
          "expected at least 2 parallel tasks in-flight simultaneously");
    for (const auto& m : messages)
        CHECK(m == "from race-target",
              "parallel task should resolve input.name from snapshot");

    PASS();
}

void test_progress_callback_and_smoke_test_yml() {
    TEST("progress callback fires and smoke-test.yml runs end-to-end");

    fs::path smoke = fs::path("manifests/workflows/smoke-test.yml");
    CHECK(fs::exists(smoke), "smoke-test.yml missing from CWD");

    WorkflowEngine engine;
    auto& wf = engine.load(smoke.string());
    CHECK(wf.isValid(), "smoke-test failed to load");
    CHECK(wf.steps().size() >= 4, "smoke-test should have multiple top-level steps");

    std::vector<std::string> enters;
    std::vector<std::string> exits;
    WorkflowRuntime rt;
    rt.onProgress = [&](const StepProgress& p) {
        if (p.phase == StepProgress::Phase::Enter)
            enters.push_back(p.id);
        else
            exits.push_back(p.id + ":" + std::to_string(static_cast<int>(p.phase)));
    };
    rt.executeTool = [](const std::string& name, const Json::Value&) -> Json::Value {
        Json::Value r;
        r["success"] = false;
        r["error"] = "missing " + name;
        return r;
    };
    rt.executeEmit = [](const std::string&, const Json::Value&) {};
    rt.executeCheckpoint = [](const std::string&, const Json::Value&) {};

    Json::Value input;
    input["target"] = "unit";
    input["environment"] = "staging";
    auto result = engine.execute(wf, rt, input);
    CHECK(result.success, "smoke-test should succeed via try_catch: " + result.error);
    CHECK(!enters.empty(), "progress Enter events missing");
    CHECK(!exits.empty(), "progress exit events missing");
    CHECK(std::find(enters.begin(), enters.end(), "announce") != enters.end(),
          "announce step should enter");
    CHECK(result.outputs.count("done") == 1 || result.stepIds.back() == "done",
          "return step should complete");

    PASS();
}

// Runs a workflow with one tool, `say`, that answers with its own params.
static WorkflowResult play(const std::string& steps, const Json::Value& input = Json::Value(),
                           std::vector<Json::Value>* seen = nullptr) {
    static int n = 0;
    const std::string name = "play-" + std::to_string(++n);
    const fs::path path = fixturePath(name + ".yml");
    writeFile(path, "kind: Workflow\nname: " + name + "\n" + steps);
    WorkflowEngine engine;
    WorkflowRuntime rt;
    rt.executeTool = [&](const std::string&, const Json::Value& params) -> Json::Value {
        if (seen) seen->push_back(params);
        Json::Value r = params;
        if (!r.isMember("success")) r["success"] = true;
        return r;
    };
    return engine.execute(engine.load(path.string()), rt, input);
}

void test_script_blocks_types_and_defaults_reach_the_tool() {
    TEST("block scalars, typed params, schema defaults and nested references");
    std::vector<Json::Value> seen;
    auto r = play(R"YAML(input_schema:
  type: object
  properties:
    dir: { type: string, default: src }
    depth: { type: integer, default: 2 }
steps:
  - id: first-step
    type: tool
    tool: say
    params:
      command: |
        # kept
        if [ -d '${input.dir}' ]; then

          ls ${HOME} ${nope.x}
        fi
      depth: "${input.depth}"
      nested: { list: [a, { b: "${input.dir}" }] }
  - id: second
    type: tool
    tool: say
    params: { picked: "${first-step.nested.list.1.b}", whole: "${first-step.nested}" }
)YAML", Json::Value(), &seen);
    CHECK(r.success, r.error);
    CHECK(seen[0]["command"].asString() == "# kept\nif [ -d 'src' ]; then\n\n  ls ${HOME} null\nfi", "script lost its shape");
    CHECK(seen[0]["depth"] == Json::Value(2), "a lone reference lost its type");
    CHECK(seen[1]["picked"].asString() == "src", "a.b.0.c reference");
    CHECK(seen[1]["whole"].isObject(), "an object reference became text");
    PASS();
}

void test_conditions() {
    TEST("conditions compare values and cannot be rewritten by one");
    Json::Value in;
    in["n"] = 9; in["s"] = "a == b"; in["off"] = false; in["name"] = "prod";
    const struct { const char* cond; bool want; } cases[] = {
        {"${input.n} == 9", true}, {"${input.n} < 10", true}, {"${input.n} > 10", false},
        {"${input.n} >= 9 && ${input.name} == prod", true}, {"${input.n} < 1 || ${input.name} == 'prod'", true},
        {"${input.off}", false}, {"!${input.off}", true}, {"${input.off} == false", true},
        {"input.name == prod", true}, {"${input.missing}", false}, {"${input.missing} == ''", true},
        {"${input.s} == 'a == b'", true}, {"0 == 0", true}, {"'x' != 'x'", false},
    };
    for (const auto& c : cases) {
        auto r = play(std::string("steps:\n  - id: c\n    type: condition\n    condition: \"") + c.cond +
                          "\"\n    then:\n      - id: yes\n        type: return\n        value: true\n", in);
        CHECK(r.success && (r.outputs.count("yes") == 1) == c.want, c.cond);
    }
    PASS();
}

void test_return_ends_the_run_and_keeps_values() {
    TEST("return ends the run from inside a branch and keeps types and quotes");
    Json::Value in;
    in["text"] = "say \"hi\"\n";
    auto r = play(R"YAML(steps:
  - id: c
    type: condition
    condition: "1 == 1"
    then:
      - id: out
        type: return
        value: { text: "${input.text}", list: [1, "${input.text}"], ok: true }
  - id: never
    type: tool
    tool: say
)YAML", in);
    CHECK(r.success && !r.outputs.count("never"), "a step ran after return");
    CHECK(r.returned["text"] == in["text"] && r.returned["list"][1] == in["text"], "value was mangled");
    CHECK(r.returned["ok"] == Json::Value(true), "type was lost");
    PASS();
}

void test_failed_step_is_readable() {
    TEST("what a failed step said stays readable");
    auto r = play(R"YAML(steps:
  - id: build
    type: tool
    tool: say
    on_error: skip
    params: { success: false, error: "no", errors: [x] }
  - id: done
    type: return
    value: "${build.errors}"
)YAML");
    CHECK(r.success && r.returned.isArray() && r.returned[0].asString() == "x", "failed step lost its answer");
    PASS();
}

void test_map_reduce_loop_bodies() {
    TEST("map and reduce run the whole body; a loop that never ends says so");
    auto r = play(R"YAML(steps:
  - id: each
    type: map
    over: [1, 2]
    as: n
    steps:
      - { id: one, type: tool, tool: say, params: { v: "${n}" } }
      - { id: two, type: tool, tool: say, params: { v: "${one.v}0" } }
  - id: last
    type: reduce
    over: "${each}"
    as: e
    steps:
      - { id: keep, type: tool, tool: say, params: { v: "${acc.v}${e.v}" } }
)YAML");
    CHECK(r.success, r.error);
    CHECK(r.outputs["each"].size() == 2 && r.outputs["each"][1]["v"].asString() == "20", "map ran one step only");
    CHECK(r.outputs["last"]["v"].asString() == "null1020", "reduce");
    auto loop = play("steps:\n  - id: l\n    type: loop\n    condition: \"1 == 2\"\n    max_iterations: 3\n"
                     "    body:\n      - { id: x, type: tool, tool: say }\n");
    CHECK(!loop.success && loop.error.find("after 3 rounds") != std::string::npos, "silent loop limit: " + loop.error);
    PASS();
}

int main() {
    std::cout.setf(std::ios::unitbuf);
    std::cout << "\n╔══════════════════════════════════════════╗\n";
    std::cout << "║   LEVIATHAN Workflow Engine Tests             ║\n";
    std::cout << "╚══════════════════════════════════════════╝\n\n";

    test_yaml_workflow_executes_tool_steps_with_variable_resolution();
    test_on_error_skip_continues_after_failed_step();
    test_on_error_abort_stops_after_failed_step();
    test_agent_step_propagates_modifiers_to_callback();
    test_parallel_step_resolves_symbols_isolated_per_task();
    test_progress_callback_and_smoke_test_yml();
    test_script_blocks_types_and_defaults_reach_the_tool();
    test_conditions();
    test_return_ends_the_run_and_keeps_values();
    test_failed_step_is_readable();
    test_map_reduce_loop_bodies();

    std::cout << "\n──────────────────────────────────────────\n";
    std::cout << "  " << passed << " passed, " << failed << " failed\n";
    std::cout << "──────────────────────────────────────────\n";
    return failed > 0 ? 1 : 0;
}
