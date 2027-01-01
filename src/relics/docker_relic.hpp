#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — DockerManagedRelic: a Relic backed by a Docker-managed
// HTTP-fronted service.
//
// A DockerManagedRelic wraps a DockerRelicDef (loaded from relic.yml) and
// implements the Relic interface. handle() routes requests to the backing
// service via the shared HTTP helper, and ensureContainerUp() lazily
// starts the container if it isn't already running.
//
// This is the bridge that lets the unified Reliquary dispatch to
// Docker-managed services without any per-relic coupling in the
// dispatch path.
// =============================================================================

#include <json/json.h>

#include <memory>
#include <string>
#include <vector>

#include "docker_dispatcher.hpp"
#include "relic.hpp"

namespace leviathan::relics {

class DockerManagedRelic : public Relic {
   public:
    // Build a DockerManagedRelic from an already-parsed DockerRelicDef.
    // The def is copied so the dispatcher can keep its own copy too.
    explicit DockerManagedRelic(DockerRelicDef def) : def_(std::move(def)) {}

    const std::string& name() const override {
        return def_.name;
    }

    std::string description() const override {
        return def_.summary;
    }

    std::vector<std::string> endpoints() const override {
        std::vector<std::string> names;
        for (const auto& e : def_.endpoints)
            names.push_back(e.name);
        return names;
    }
    std::string endpointHelp(const std::string& name) const override {
        for (const auto& e : def_.endpoints)
            if (e.name == name)
                return e.description;
        return {};
    }
    std::string inputSchema() const override { return def_.inputSchema; }
    std::string outputSchema() const override { return def_.outputSchema; }
    std::string inputType() const override {
        return def_.inputType.empty() ? std::string("json") : def_.inputType;
    }
    std::string textParam() const override { return def_.textParam; }

    bool isHealthy() const override { return DockerRelicDispatcher::healthy(def_); }

    // Managed: start the container if it is down, then call the endpoint.
    // Remote: the endpoint, or its declared path, is a full URL.
    RelicResult handle(const std::string& endpoint, const Json::Value& params) override {
        const auto r = DockerRelicDispatcher::call(def_, endpoint, params);
        if (!r.success)
            return RelicResult::fail(r.error);
        Json::Value parsed;
        Json::CharReaderBuilder rb;
        rb["failIfExtra"] = true;  // several JSON lines are text, not the first line
        std::string errs;
        std::istringstream ss(r.data);
        if (Json::parseFromStream(rb, ss, &parsed, &errs))
            return RelicResult::ok(parsed);
        return RelicResult::ok(Json::Value(r.data));
    }

   private:
    DockerRelicDef def_;
};

// Build a DockerManagedRelic from a directory containing relic.yml. Returns
// nullptr if the manifest is missing or invalid.
inline std::shared_ptr<Relic> loadDockerRelicFromDir(const std::string& relicDir) {
    DockerRelicDef def;
    if (!DockerRelicDispatcher::loadDefFromDir(relicDir, def))
        return nullptr;
    return std::make_shared<DockerManagedRelic>(std::move(def));
}

}  // namespace leviathan::relics