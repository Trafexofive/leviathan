#pragma once
// A definition in the shape the current workflow page draws. Nothing runs here:
// the runner is runner.hpp. This goes when the page does.
#include <map>
#include <string>

#include "library.hpp"
#include "workflow.hpp"

namespace leviathan::workflows {

class WorkflowEngine {
   public:
    static WorkflowEngine& instance() {
        static WorkflowEngine e;
        return e;
    }

    Workflow& load(const std::string& path) {
        const auto d = Library::instance().load(path);
        auto& slot = views_[path];
        if (!d) {
            static Workflow none;
            return none;
        }
        if (slot.from != d) {
            slot.from = d;
            slot.view = Workflow(view(*d));
        }
        return slot.view;
    }
    Workflow& reload(const std::string& path) { return load(path); }

    static WorkflowManifest view(const Definition& d) {
        WorkflowManifest m;
        m.name = d.name;
        m.version = d.version;
        m.summary = d.summary;
        m.description = d.description;
        m.tags = d.tags;
        m.inputSchema = d.input;
        m.steps = steps(d.steps);
        return m;
    }

   private:
    struct Slot {
        DefinitionPtr from;
        Workflow view;
    };
    std::map<std::string, Slot> views_;

    static std::vector<WorkflowStep> steps(const Block& b) {
        std::vector<WorkflowStep> out;
        for (const auto& s : b.steps) out.push_back(step(s));
        return out;
    }

    static WorkflowStep step(const Step& s) {
        WorkflowStep o;
        o.id = s.id;
        o.name = s.title;
        o.params = s.with;
        switch (s.verb) {
            case Verb::Tool: o.type = "tool"; o.tool = s.target; break;
            case Verb::Run: o.type = "tool"; o.tool = "exec"; break;
            case Verb::Agent: o.type = "agent"; o.agent = s.target; break;
            case Verb::Llm: o.type = "agent"; o.agent = "llm"; break;
            case Verb::Ask: o.type = "human"; o.prompt = s.text; break;
            case Verb::Workflow: o.type = "workflow"; o.workflow = s.target; break;
            case Verb::Relic:
                o.type = "relic";
                o.relic = s.target.substr(0, s.target.find('.'));
                o.action = s.target.substr(std::min(s.target.size(), s.target.find('.') + 1));
                break;
            case Verb::Feed: o.type = "feed"; o.feed = s.target; break;
            case Verb::Emit: o.type = "emit"; o.emitEvent = s.target; break;
            case Verb::Return: o.type = "return"; break;
            case Verb::If: o.type = "condition"; o.condition = s.text; o.thenSteps = steps(s.body); o.elseSteps = steps(s.otherwise); break;
            case Verb::Switch:
                o.type = "switch";
                o.switchOn = s.text;
                for (const auto& [v, b] : s.cases) o.switchCases.push_back({v, steps(b)});
                o.switchDefault = steps(s.otherwise);
                break;
            case Verb::Group:
                if (s.repeat.on) { o.type = "loop"; o.condition = s.repeat.until; o.body = steps(s.body); break; }
                if (!s.each.isNull() || !s.matrix.isNull()) { o.type = "map"; o.steps = steps(s.body); break; }
                if (!s.onCatch.empty() || !s.onFinally.empty()) {
                    o.type = "try_catch";
                    o.tryBody = steps(s.body);
                    o.catchBody = steps(s.onCatch);
                    o.finallyBody = steps(s.onFinally);
                    break;
                }
                o.type = s.body.mode == Block::Mode::Race ? "parallel_race" : s.body.mode == Block::Mode::Parallel ? "parallel" : "loop";
                o.steps = steps(s.body);
                if (o.type == "loop") o.body = o.steps;
                break;
            default: o.type = "checkpoint"; break;
        }
        return o;
    }
};

}  // namespace leviathan::workflows
