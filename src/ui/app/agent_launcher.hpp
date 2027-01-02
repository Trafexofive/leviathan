#pragma once
// Live-agent hot-swap: external ref from main(), replaceable by an owned Agent
// built from a selected manifest (hub launch). buildAgentFromManifest wires a
// manifest end-to-end (provider, feeds, relics, tools, subagents, prompt env).

#include <exception>
#include <memory>
#include <string>
#include <utility>

#include "src/core/agent.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/providers/factory.hpp"
#include "src/ui/bridge/agent_bridge.hpp"

namespace leviathan::ui {

struct LiveAgentSlot {
    Agent *external = nullptr;
    std::unique_ptr<Agent> owned;
    Agent &get() {
        return owned ? *owned : *external;
    }
    Agent *ptr() {
        return owned ? owned.get() : external;
    }
};

inline std::unique_ptr<Agent>
buildAgentFromManifest(const std::string &manifestPath, AgentBridge &bridge,
                       std::string &err) {
    try {
        auto acfg = ManifestLoader::loadAgentConfig(manifestPath);
        ManifestLoader::loadEnv(manifestPath, acfg);
        if (acfg.name.empty()) {
            err = "manifest has no name: " + manifestPath;
            return nullptr;
        }
        auto provider = providers::createProvider(acfg.provider, acfg.model);
        if (!provider) {
            err = "provider unavailable: " + acfg.provider + "/" + acfg.model;
            return nullptr;
        }
        auto agent = std::make_unique<Agent>(acfg, provider);
        // Honor runtime.dev_mode + LEVIATHAN_DEV_MODE for hub-launched agents too.
        if (acfg.devMode ||
            (std::getenv("LEVIATHAN_DEV_MODE") &&
             std::string(std::getenv("LEVIATHAN_DEV_MODE")) != "0" &&
             std::string(std::getenv("LEVIATHAN_DEV_MODE")) != "false")) {
            agent->setDevMode(true);
        }
        ManifestLoader::wire(manifestPath, *agent);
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
