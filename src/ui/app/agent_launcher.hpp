#pragma once
// Builds an agent for a session opened in the app: a manifest wired end to end
// (provider, feeds, relics, tools, sub-agents, prompt env, sandbox).

#include <exception>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "src/core/agent.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/providers/factory.hpp"
#include "src/sandbox/agent_policy.hpp"
#include "src/ui/bridge/agent_bridge.hpp"

namespace leviathan::ui {

// `like` is the config of an agent already running this manifest: its model and
// the knobs changed since (temperature, cost cap, ...) carry over. An empty
// manifest path is the built-in agent, which only exists as a copy.
inline std::unique_ptr<Agent>
buildAgentFromManifest(const std::string &manifestPath, AgentBridge &bridge,
                       std::string &err, const AgentConfig *like = nullptr,
                       sandbox::CliSandbox cliSandbox = {}) {
    try {
        if (manifestPath.empty() && !like) {
            err = "no manifest to launch";
            return nullptr;
        }
        AgentConfig acfg = like ? *like : ManifestLoader::loadAgentConfig(manifestPath);
        if (!like) ManifestLoader::loadEnv(manifestPath, acfg);
        if (acfg.name.empty()) {
            err = "manifest has no name: " + manifestPath;
            return nullptr;
        }
        auto provider = providers::createProvider(acfg.provider, acfg.model);
        if (!provider) {
            err = "provider unavailable: " + acfg.provider + "/" + acfg.model;
            return nullptr;
        }
        provider->setQuietLogs(true);
        auto agent = std::make_unique<Agent>(acfg, provider);
        // Honor runtime.dev_mode + LEVIATHAN_DEV_MODE for hub-launched agents too.
        if (acfg.devMode ||
            (std::getenv("LEVIATHAN_DEV_MODE") &&
             std::string(std::getenv("LEVIATHAN_DEV_MODE")) != "0" &&
             std::string(std::getenv("LEVIATHAN_DEV_MODE")) != "false")) {
            agent->setDevMode(true);
        }
        std::vector<ToolSchema> schemas;
        std::string workflowXml;
        if (manifestPath.empty()) {
            schemas = ManifestLoader::loadBuiltinTools(*agent);
        } else {
            ManifestLoader::loadFeeds(manifestPath, *agent);
            ManifestLoader::loadRelics(manifestPath, *agent);
            schemas = ManifestLoader::loadTools(manifestPath, *agent);
            ManifestLoader::loadSubAgents(manifestPath, *agent, acfg.provider);
            workflowXml = ManifestLoader::loadWorkflows(manifestPath);
        }
        // Same schema inject path as main.cpp CLI — hub launch used to skip
        // this and fall back to desc-only stubs (or nothing useful).
        const auto &rc = acfg.promptBuilding.runtimeCapabilities;
        std::string schemaXml = ManifestLoader::toolSchemasToXml(
            schemas, 8, rc.inputSchemas, rc.returnSchemas, rc.usageExamples);
        if (!schemaXml.empty())
            agent->setEnv("__TOOL_SCHEMAS__", schemaXml);
        if (!workflowXml.empty())
            agent->setEnv("__WORKFLOW_XML__", workflowXml);
        if (!manifestPath.empty()) {
            std::string skillsXml = ManifestLoader::loadSkillsXml(manifestPath);
            if (!skillsXml.empty())
                agent->setEnv("__SKILLS_XML__", skillsXml);
            std::string modsXml =
                ManifestLoader::loadPromptModulesXml(manifestPath);
            if (!modsXml.empty())
                agent->setEnv("__PROMPT_MODULES_XML__", modsXml);
        }
        std::vector<std::string> notes;
        sandbox::applyToAgent(*agent, acfg, cliSandbox, notes);
        agent->setAskToolHandler([&bridge](const Json::Value &params) {
            return bridge.requestAsk(params);
        });
        return agent;
    } catch (const std::exception &e) {
        err = e.what();
        return nullptr;
    }
}
} // namespace leviathan::ui
