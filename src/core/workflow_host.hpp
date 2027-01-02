#pragma once
// What workflow steps run on: real tools, agents, models, services, feeds,
// shells and people. Built from the workflow's own `import:`, so a step does the
// same thing from the page, the command line and an agent.
#include <functional>
#include <memory>
#include <string>

#include "src/sandbox/policy.hpp"
#include "src/workflows/runner.hpp"

namespace leviathan {

class Agent;

struct WorkflowHostOptions {
    std::string provider, model;   // for steps that name none
    // The agent that called, if one did. Its sandbox holds here too, and files
    // in the older form may use what it has.
    Agent* caller = nullptr;
    sandbox::SandboxPolicy policy;
    // The ask card, or a terminal. Empty: there is no one here, and the run waits.
    std::function<Json::Value(const Json::Value& params)> ask;
};

std::unique_ptr<workflows::Host> makeWorkflowHost(workflows::DefinitionPtr def, WorkflowHostOptions options);

// A workflow by name or path, from the catalog when nothing nearer has it.
workflows::DefinitionPtr findWorkflow(const std::string& nameOrPath, const workflows::Definition* from = nullptr);

// How a workflow is offered to an agent: what it is for, what it takes, what it does.
std::string workflowCard(const workflows::Definition& d);

}  // namespace leviathan
