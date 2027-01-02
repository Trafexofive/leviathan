// An agent runs a workflow: the same runner as the page and the command line,
// with this agent's sandbox, model and ask card behind it.
#include "src/core/agent.hpp"
#include "src/core/workflow_host.hpp"
#include "src/workflows/library.hpp"
#include "src/workflows/value.hpp"

namespace leviathan {

Json::Value Agent::handleWorkflowDelegate(AgentContext &ctx, const std::string &name,
                                          const Json::Value &params) {
    Json::Value out;
    out["success"] = false;
    out["workflow"] = name;
    // Only what the manifest gave this agent: those are loaded with it.
    const auto def = workflows::Library::instance().loaded(name);
    if (!def) {
        out["error"] = "unknown workflow: " + name + " (not in this agent's import.workflows, or its file did not load)";
        return out;
    }
    WorkflowHostOptions o;
    o.caller = this;
    o.policy = sandboxPolicy_;
    if (askToolHandler_)
        o.ask = [this](const Json::Value &p) { return dispatchAskTool(p); };
    const auto host = makeWorkflowHost(def, o);
    workflows::RunOptions run;
    run.input = params;
    run.startedBy = "agent " + config_.name;
    run.cancelled = [this] { return !runControl_.isRunning(); };
    run.onEvent = [&](const workflows::Event &e) {
        // Keeps the chat alive while a long step works.
        if (ctx.onToken && e.kind != workflows::Event::Kind::Note) {
            std::lock_guard<std::mutex> g(delegateTokenMu_);
            ctx.onToken("", false);
        }
    };
    const auto r = workflows::runWorkflow(def, *host, run);

    out["success"] = r.ok();
    out["run"] = r.id;
    out["status"] = r.status;
    out["elapsed_ms"] = (Json::Int64)r.ms;
    if (!r.error.empty())
        out["error"] = (r.errorStep.empty() ? "" : "step " + r.errorStep + ": ") + r.error;
    if (r.status == "waiting")
        out["error"] = "waits for a person: " + r.waitingFor + " They answer with `leviathan workflow answer " + r.id + " <answer>`.";
    Json::Value said = r.output;
    if (said.isNull()) {  // no output: the steps' own answers
        said = Json::Value(Json::objectValue);
        for (const auto &k : r.steps.isObject() ? r.steps.getMemberNames() : std::vector<std::string>{})
            said[k] = workflows::plain(r.steps[k]);
    }
    out["output"] = said.isString() ? said.asString() : workflows::toJson(said, true);
    for (const auto &n : r.notes)
        out["notes"].append(n);
    return out;
}

}  // namespace leviathan
