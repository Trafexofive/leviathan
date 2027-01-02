#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — Reliquary: unified relic registry
//
// A Reliquary is a single dispatch surface for all relic backends:
//   - In-process relics (C++ Relic subclasses, e.g. session journal)
//   - Docker-managed relics (HTTP-fronted services with lifecycle)
//   - Remote relics (HTTP-only, no lifecycle)
//
// The agent's dispatch path talks only to Reliquary. Adding a new relic
// backend means implementing the Relic interface and registering an
// instance — nothing else changes in the agent.
// =============================================================================

#include <json/json.h>

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

#include "docker_dispatcher.hpp"
#include "docker_relic.hpp"
#include "relic.hpp"

namespace leviathan::relics {

// ── Reliquary — singleton registry of all Relic instances ──
class Reliquary {
   public:
    static Reliquary& instance() {
        static Reliquary r;
        return r;
    }

    // Register a relic instance. If a relic with the same name is already
    // registered, the new instance is ignored (dedup) and false is returned.
    bool registerRelic(RelicPtr relic) {
        if (!relic || relic->name().empty())
            return false;
        std::unique_lock<std::shared_mutex> lock(mu_);
        for (const auto& r : relics_)
            if (r->name() == relic->name())
                return false;
        relics_.push_back(std::move(relic));
        return true;
    }

    // Find a relic by name. Returns nullptr if not found.
    Relic* find(const std::string& name) const {
        std::shared_lock<std::shared_mutex> lock(mu_);
        for (const auto& r : relics_) {
            if (r->name() == name)
                return r.get();
        }
        return nullptr;
    }

    bool has(const std::string& name) const {
        return find(name) != nullptr;
    }

    // Dispatch to a relic by name. Returns the same RelicResult the
    // underlying handle() returned. If the relic is unknown, returns
    // a fail("unknown relic") result.
    RelicResult dispatch(const std::string& name, const std::string& endpoint,
                         const Json::Value& params) const {
        Relic* r = find(name);
        if (!r)
            return RelicResult::fail("Unknown relic: " + name);
        return r->handle(endpoint, params);
    }

    // List all registered relic names.
    std::vector<std::string> names() const {
        std::shared_lock<std::shared_mutex> lock(mu_);
        std::vector<std::string> out;
        out.reserve(relics_.size());
        for (const auto& r : relics_)
            out.push_back(r->name());
        return out;
    }

    // Health check across all registered relics.
    std::map<std::string, bool> healthCheckAll() const {
        std::map<std::string, bool> status;
        std::vector<RelicPtr> all;  // a health check can take seconds: don't hold the lock
        {
            std::shared_lock<std::shared_mutex> lock(mu_);
            all = relics_;
        }
        for (const auto& r : all)
            status[r->name()] = r->isHealthy();
        return status;
    }

    // Test-only: clear all registered relics.
    void clear() {
        std::unique_lock<std::shared_mutex> lock(mu_);
        relics_.clear();
    }

    // Register the relic whose relic.yml is in this directory. Returns its name,
    // or "" when the manifest does not load. Importing one twice is fine.
    std::string loadDockerRelic(const std::string& relicDir) {
        DockerRelicDef def;
        if (!DockerRelicDispatcher::loadDefFromDir(relicDir, def))
            return {};
        const std::string name = def.name;
        if (!has(name))
            registerRelic(std::make_shared<DockerManagedRelic>(std::move(def)));
        return name;
    }

    // The relic.yml in this directory changed: the relic of its name answers the
    // new way from the next call on. A call under way ends on the old one, which
    // is why that one is kept.
    std::string reloadDockerRelic(const std::string& relicDir) {
        DockerRelicDef def;
        if (!DockerRelicDispatcher::loadDefFromDir(relicDir, def))
            return {};
        const std::string name = def.name;
        auto fresh = std::make_shared<DockerManagedRelic>(std::move(def));
        {
            std::unique_lock<std::shared_mutex> lock(mu_);
            for (auto& r : relics_)
                if (r->name() == name) {
                    retired_.push_back(std::move(r));
                    r = std::move(fresh);
                    return name;
                }
        }
        registerRelic(std::move(fresh));
        return name;
    }

    // Load all Docker-managed relics from a directory tree. Each
    // subdirectory of relicsRoot must contain a relic.yml. The directory
    // is parsed via DockerRelicDispatcher::loadDefFromDir and the result
    // is registered as a DockerManagedRelic (a Relic subclass).
    //
    // Returns the number of relics successfully registered. Subdirs that
    // don't contain a valid relic.yml are silently skipped (consistent
    // with the legacy DockerRelicDispatcher::loadAllFrom behavior).
    size_t loadDockerRelicsFrom(const std::string& relicsRoot) {
        namespace fs = std::filesystem;
        size_t registered = 0;
        if (!fs::exists(relicsRoot))
            return 0;
        for (auto& entry : fs::directory_iterator(relicsRoot)) {
            if (!entry.is_directory())
                continue;
            if (!loadDockerRelic(entry.path().string()).empty())
                registered++;
        }
        return registered;
    }

   private:
    Reliquary() = default;
    mutable std::shared_mutex mu_;  // agents are built while others run
    std::vector<RelicPtr> relics_;
    std::vector<RelicPtr> retired_;
};

}  // namespace leviathan::relics