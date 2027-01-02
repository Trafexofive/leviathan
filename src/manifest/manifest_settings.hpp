#pragma once
// Every setting a manifest can hold, by kind: how the runtime reads it, and what
// it does in a few words. One table for the check (manifest_check.hpp) and for
// the editor, which offers what is not set yet.
//
// A path is the keys joined with dots, `[]` for the items of a list. The tiers of
// an engine (alt, fallback) are written once, as primary.

#include <map>
#include <set>
#include <string>
#include <vector>

namespace leviathan {

struct ManifestSetting {
    enum class Is { Text, Whole, Number, Flag, Word, Block };
    const char* path;
    Is is;
    const char* about;
    std::vector<std::string> words = {};  // for Word, in the order to step through
    const char* start = "";               // what it gets when the editor adds it
};

inline const std::vector<ManifestSetting>& manifestSettings(const std::string& kind) {
    using Is = ManifestSetting::Is;
    static const std::vector<std::string> thinking = {"none", "minimal", "low", "medium", "high"};
    static const std::map<std::string, std::vector<ManifestSetting>> all = {
        {"agent",
         {
             {"name", Is::Text, "what it is called everywhere"},
             {"summary", Is::Text, "one line, shown in lists and to a parent agent"},
             {"cognitive_engine", Is::Block, "which model thinks"},
             {"cognitive_engine.primary.provider", Is::Text, "who serves the model; leviathan list --providers", {}, "nvidia"},
             {"cognitive_engine.primary.model", Is::Text, "the model's name at that provider", {}, "model"},
             {"cognitive_engine.primary.parameters.temperature", Is::Number, "0 always picks the likeliest word, 2 is wild", {}, "0.7"},
             {"cognitive_engine.primary.parameters.max_tokens", Is::Whole, "longest answer in one step; unset leaves it to the provider", {}, "4096"},
             {"cognitive_engine.primary.parameters.top_p", Is::Number, "share of likely words to pick from", {}, "0.95"},
             {"cognitive_engine.primary.parameters.top_k", Is::Whole, "number of likely words to pick from", {}, "40"},
             {"cognitive_engine.primary.parameters.presence_penalty", Is::Number, "above 0 pushes to new subjects", {}, "0"},
             {"cognitive_engine.primary.parameters.frequency_penalty", Is::Number, "above 0 pushes against repeating words", {}, "0"},
             {"cognitive_engine.primary.thinking_level", Is::Word, "how long it may think first, where the model can", thinking, "low"},
             {"cognitive_engine.thinking_level", Is::Word, "the same, for every tier", thinking, "low"},
             {"cognitive_engine.thinking", Is::Flag, "true: a written thought before every action", {}, "true"},
             {"context", Is::Block, "the prompts, as files next to this one"},
             {"context.harness", Is::Text, "how it is told to call tools", {}, "../../harness/default.md"},
             {"context.system", Is::Text, "what it is and how it works", {}, "./system.md"},
             {"context.persona", Is::Text, "who it is", {}, "../../persona/default.md"},
             {"context.user", Is::Text, "what it should know about you", {}, "./USER.md"},
             {"runtime", Is::Block, "how a run goes"},
             {"runtime.max_iterations", Is::Whole, "steps before it has to answer", {}, "40"},
             {"runtime.max_cost_usd", Is::Number, "money for one session; 0 is no limit", {}, "1"},
             {"runtime.max_cost", Is::Number, "the older name of max_cost_usd"},
             {"runtime.history_cap", Is::Whole, "messages it keeps in view", {}, "40"},
             {"runtime.max_turns_per_cycle", Is::Whole, "your messages between two trims of the history", {}, "15"},
             {"runtime.action_timeout_sec", Is::Whole, "seconds a step waits for its actions", {}, "30"},
             {"runtime.action_timeout", Is::Whole, "the older name of action_timeout_sec"},
             {"runtime.mode", Is::Word, "autonomous goes on until the mission is done", {"normal", "autonomous", "auto"}, "normal"},
             {"runtime.runtime_mode", Is::Word, "the older name of mode", {"normal", "autonomous", "auto"}},
             {"runtime.completion_policy", Is::Word, "an answer without its tag: ask again, take it, or refuse it", {"recover", "promote", "strict"}, "promote"},
             {"runtime.on_bare_output", Is::Word, "the older name of completion_policy", {"recover", "promote", "strict"}},
             {"runtime.bare_promote_after", Is::Whole, "tries before such an answer is taken", {}, "2"},
             {"runtime.no_session", Is::Flag, "true: nothing of it is saved", {}, "true"},
             {"runtime.ephemeral", Is::Flag, "true: the app ends with the run", {}, "true"},
             {"runtime.dev_mode", Is::Flag, "true: every prompt is written to ~/.leviathan/dev", {}, "true"},
             {"runtime.throttling.stall_timeout_sec", Is::Whole, "seconds of silence before a stream is given up", {}, "45"},
             {"runtime.subagents.persistence", Is::Text, "where a sub-agent's history lives", {}, "memory"},
             {"runtime.prompt_building.runtime_capabilities.input_schemas", Is::Flag, "true: the full schema of every tool in the prompt", {}, "true"},
             {"runtime.prompt_building.runtime_capabilities.return_schemas", Is::Flag, "true: what a tool answers, too", {}, "true"},
             {"runtime.prompt_building.runtime_capabilities.usage_examples", Is::Flag, "true: an example call for every tool", {}, "true"},
             {"runtime.context.mode", Is::Word, "rewrite rebuilds the prompt each step, for local models", {"append", "rewrite"}, "append"},
             {"runtime.compaction", Is::Block, "what happens when the history gets long"},
             {"runtime.compaction.enabled", Is::Flag, "false: it is never shortened", {}, "true"},
             {"runtime.compaction.profile", Is::Word, "how much is kept", {"none", "trim", "light", "balanced", "aggressive", "archive_first"}, "balanced"},
             {"runtime.compaction.trigger.context_tokens", Is::Text, "length that sets it off, like 60000 or 60k", {}, "60k"},
             {"runtime.compaction.trigger.context_pct", Is::Number, "or the share of the model's window, 0 to 1", {}, "0.7"},
             {"runtime.compaction.trigger.mid_turn", Is::Flag, "true: between steps too, not only between your messages", {}, "true"},
             {"runtime.compaction.cooldown.min_turns", Is::Whole, "your messages before it may happen again", {}, "4"},
             {"runtime.compaction.cooldown.min_seconds", Is::Whole, "seconds before it may happen again", {}, "60"},
             {"runtime.trim.enabled", Is::Flag, "drops old tool output without a model", {}, "true"},
             {"import", Is::Block, "all that it may use"},
             {"import.tools", Is::Block, "a name, or a path to a tool.yml"},
             {"import.feeds", Is::Block, "a name, or { use: watch, with: {…}, every: 5 }"},
             {"import.relics", Is::Block, "a name, or a path to a relic.yml"},
             {"import.agents", Is::Block, "agents it can hand work to"},
             {"import.workflows", Is::Block, "workflows it can start"},
             {"import.skills", Is::Block, "short know-how, put in its prompt"},
             {"import.files", Is::Block, "files, put in its prompt"},
             {"import.env", Is::Block, "NAME=value for its tools"},
             {"sandbox", Is::Block, "what it may touch; read when the agent starts"},
             {"sandbox.mode", Is::Word, "where its tools run", {"process", "docker", "chroot"}, "process"},
             {"sandbox.network", Is::Text, "none, out or full"},
             {"sandbox.readonly", Is::Flag, "true: it writes nothing"},
         }},
        {"tool",
         {
             {"name", Is::Text, "what the model calls"},
             {"summary", Is::Text, "one line for lists"},
             {"description", Is::Text, "what the model reads before it calls"},
             {"implementation", Is::Block, "the program behind it"},
             {"implementation.runtime", Is::Text, "what runs it: bash, python3, builtin", {}, "python3"},
             {"implementation.entrypoint", Is::Text, "the script, from this folder", {}, "./src/main.py"},
             {"implementation.timeout", Is::Whole, "seconds it may take", {}, "60"},
             {"implementation.timeout_sec", Is::Whole, "the same as timeout"},
             {"implementation.input_type", Is::Word, "text: the action's body goes in as it is", {"json", "text"}, "json"},
             {"implementation.text_param", Is::Text, "the parameter that gets that body", {}, "input"},
             {"implementation.build.command", Is::Text, "runs once before the first call", {}, "make"},
             {"implementation.build.output", Is::Text, "the file that shows it is built"},
             {"implementation.build.cwd", Is::Text, "where the build runs"},
             {"runtime", Is::Text, "the same as implementation.runtime"},
             {"entrypoint", Is::Text, "the same as implementation.entrypoint"},
             {"timeout", Is::Whole, "seconds it may take"},
             {"timeout_sec", Is::Whole, "the same as timeout"},
             {"input_type", Is::Word, "text: the action's body goes in as it is", {"json", "text"}},
             {"input_schema", Is::Block, "the parameters, as a JSON schema"},
             {"output_schema", Is::Block, "what it answers"},
             {"examples", Is::Block, "calls that work; the first one fills the form on its page"},
         }},
        {"feed",
         {
             {"name", Is::Text, "what an agent imports"},
             {"summary", Is::Text, "one line for lists"},
             {"runtime", Is::Text, "what runs it: bash, python3, builtin", {}, "bash"},
             {"entrypoint", Is::Text, "the script; what it prints goes in the prompt", {}, "./feed.sh"},
             {"interval_secs", Is::Whole, "seconds an answer stays good; 0 asks every step", {}, "30"},
             {"allow_empty", Is::Flag, "true: printing nothing is no error", {}, "true"},
             {"input_type", Is::Word, "text or JSON for its tools", {"json", "text"}},
             {"input_schema", Is::Block, "what an import may set with `with:`"},
             {"output_schema", Is::Block, "what it answers"},
             {"tools", Is::Block, "what the model can call on it"},
             {"build.command", Is::Text, "runs once before the first read"},
         }},
        {"relic",
         {
             {"name", Is::Text, "what an agent imports"},
             {"summary", Is::Text, "one line for lists"},
             {"mode", Is::Word, "managed starts its container, remote only calls it", {"managed", "remote"}, "managed"},
             {"base_url", Is::Text, "where it answers", {}, "http://127.0.0.1:8080"},
             {"port", Is::Whole, "the port on this machine", {}, "8080"},
             {"health_path", Is::Text, "asked to see whether it is up", {}, "/health"},
             {"start_timeout", Is::Whole, "seconds it gets to come up", {}, "60"},
             {"compose_file", Is::Text, "how its container starts", {}, "docker-compose.yml"},
             {"project_name", Is::Text, "its name in docker compose"},
             {"env_file", Is::Text, "variables for its container", {}, ".env"},
             {"headers", Is::Block, "sent with every call; ${NAME} reads a variable"},
             {"endpoints", Is::Block, "what the model can call on it"},
         }},
        {"workflow",
         {
             {"name", Is::Text, "what an agent or you start"},
             {"summary", Is::Text, "one line for lists"},
             {"steps", Is::Block, "what happens, in order"},
             {"input_schema", Is::Block, "what it is started with"},
             {"output_schema", Is::Block, "what comes out"},
             {"import", Is::Block, "what its steps use"},
         }},
    };
    static const std::vector<ManifestSetting> none;
    const auto it = all.find(kind);
    return it == all.end() ? none : it->second;
}

// The setting a path names, or null. Every tier of an engine reads the same way.
inline const ManifestSetting* manifestSetting(const std::string& kind, std::string path) {
    for (const char* tier : {"cognitive_engine.alt", "cognitive_engine.fallback"})
        if (path.rfind(tier, 0) == 0) path = "cognitive_engine.primary" + path.substr(std::string(tier).size());
    for (const auto& s : manifestSettings(kind))
        if (path == s.path) return &s;
    return nullptr;
}

}  // namespace leviathan
