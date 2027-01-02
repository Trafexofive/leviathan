#pragma once
// Runs a workflow for the page, through the runner agents and the command line
// use. Only the drawing differs: events become the hub's step states.

#include <string>

#include <json/json.h>

#include "src/core/workflow_host.hpp"
#include "src/ui/bridge/agent_bridge.hpp"
#include "src/ui/model/workflow_run_model.hpp"
#include "src/workflows/runner.hpp"
#include "src/workflows/value.hpp"
#include "src/workflows/workflow_engine.hpp"

namespace leviathan::ui::model {

inline workflows::WorkflowResult runWorkflowOnHub(const std::string& path, WorkflowRunHub& hub,
                                                  AgentBridge* bridge = nullptr,
                                                  const Json::Value& userInputs = Json::Value(),
                                                  const std::string& provider = "",
                                                  const std::string& model = "") {
    workflows::WorkflowResult out;
    const auto def = workflows::Library::instance().load(path);
    if (!def || !def->valid()) {
        out.error = def ? def->problemText() : "cannot read " + path;
        hub.fail(out.error);
        return out;
    }
    out.workflowName = def->name;
    hub.prepare(workflows::WorkflowEngine::view(*def), path);

    WorkflowHostOptions o;
    o.provider = provider;
    o.model = model;
    if (bridge)
        o.ask = [&](const Json::Value& params) {
            hub.markHitl("ask", params["title"].asString());
            const Json::Value r = bridge->requestAsk(params);
            hub.markRunning();
            return r;
        };
    const auto host = makeWorkflowHost(def, o);

    workflows::RunOptions run;
    // What was typed, and nothing made up: a missing input is said, not filled.
    for (const auto& k : userInputs.isObject() ? userInputs.getMemberNames() : std::vector<std::string>{})
        if (!userInputs[k].isString() || !userInputs[k].asString().empty())
            run.input[k] = userInputs[k];
    run.cancelled = [&] { return hub.cancelRequested(); };
    run.onEvent = [&](const workflows::Event& e) {
        using Kind = workflows::Event::Kind;
        if (e.kind == Kind::Note) return hub.note("note", e.text);
        if (!e.step) return;
        workflows::StepProgress p;
        p.id = e.step->id;
        p.type = workflows::verbName(e.step->verb);
        p.elapsedMs = e.ms;
        p.error = e.text;
        if (e.kind == Kind::Start) p.phase = workflows::StepProgress::Phase::Enter;
        else if (e.kind == Kind::Ok || e.kind == Kind::Reuse) p.phase = workflows::StepProgress::Phase::Ok;
        else if (e.kind == Kind::Fail) p.phase = workflows::StepProgress::Phase::Fail;
        else if (e.kind == Kind::Skip) p.phase = workflows::StepProgress::Phase::Skip;
        else return;
        hub.onProgress(p);
    };
    hub.markRunning();
    const auto r = workflows::runWorkflow(def, *host, run);

    out.success = r.ok();
    out.elapsedMs = r.ms;
    out.error = r.status == "cancelled" ? "cancelled" : r.error;
    for (const auto& k : r.steps.isObject() ? r.steps.getMemberNames() : std::vector<std::string>{}) {
        out.stepIds.push_back(k);
        out.outputs[k] = workflows::plain(r.steps[k]);
    }
    hub.finish(out);
    return out;
}

inline bool workflowRunnablePath(const std::string& path, const std::string& name) {
    if (path.empty()) return false;
    if (name == "workflow_spec" || name == "spec") return false;
    if (name.size() >= 5 && name.compare(name.size() - 5, 5, "_spec") == 0) return false;
    return true;
}

}  // namespace leviathan::ui::model
