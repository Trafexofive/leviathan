#pragma once
// Provider/model precedence resolver (CLI overhaul P6).
//
// Single documented order (highest first):
//   explicit CLI flag > session metadata > agent.yml > config file > default
//
// The config-file tier is folded into CliConfig by applyConfig (options.hpp)
// BEFORE this runs: cli.provider/cli.model may carry config values with
// providerSet/modelSet == false. Manifest branch: config must NOT beat
// agent.yml (the historical -c RegionError bug). Builtin branch has no
// agent.yml, so config applies there.
//
// Pure function of CliConfig + loaded agent.yml engine — unit-tested in
// src/testing/cli_precedence_test.cpp (make test-cli-precedence).

#include <string>

#include "src/cli/cli_types.hpp"

namespace cortex::mk3::cli {

enum class EngineSource { AgentYml, Session, CliFlag, ConfigOrDefault };

struct EngineChoice {
    std::string provider;
    std::string model;
    EngineSource providerSource = EngineSource::ConfigOrDefault;
    EngineSource modelSource = EngineSource::ConfigOrDefault;
};

inline EngineChoice resolveEngine(const CliConfig& cli, bool hasManifest,
                                  bool didResume,
                                  const std::string& agentProvider,
                                  const std::string& agentModel) {
    EngineChoice out;
    if (hasManifest) {
        // Manifest: CLI flag / session beat agent.yml; config does not.
        if (cli.providerSet) {
            out.provider = cli.provider;
            out.providerSource = EngineSource::CliFlag;
        } else if (cli.providerFromSession) {
            out.provider = cli.provider;
            out.providerSource = EngineSource::Session;
        } else {
            out.provider = agentProvider;
            out.providerSource = EngineSource::AgentYml;
        }
        if (cli.modelSet) {
            out.model = cli.model;
            out.modelSource = EngineSource::CliFlag;
        } else if (cli.modelFromSession) {
            out.model = cli.model;
            out.modelSource = EngineSource::Session;
        } else {
            out.model = agentModel;
            out.modelSource = EngineSource::AgentYml;
        }
        return out;
    }
    // Builtin surface: session > CLI flag > config/cli.defaults.
    if (cli.providerFromSession) {
        out.provider = cli.provider;
        out.providerSource = EngineSource::Session;
    } else if (cli.providerSet) {
        out.provider = cli.provider;
        out.providerSource = EngineSource::CliFlag;
    } else if (!cli.provider.empty()) {
        // Config-file value or hardcoded default (applyConfig ran earlier).
        out.provider = cli.provider;
        out.providerSource = EngineSource::ConfigOrDefault;
    } else {
        out.provider = agentProvider;
        out.providerSource = EngineSource::AgentYml;
    }
    if (cli.modelSet) {
        out.model = cli.model;
        out.modelSource = EngineSource::CliFlag;
    } else if (cli.modelFromSession) {
        out.model = cli.model;
        out.modelSource = EngineSource::Session;
    } else if (!didResume) {
        // Cold builtin launch may take the config model; a resume without a
        // session model keeps the provider default instead.
        out.model = cli.model;
        out.modelSource = EngineSource::ConfigOrDefault;
    } else {
        out.model = agentModel;
        out.modelSource = EngineSource::AgentYml;
    }
    return out;
}

}  // namespace cortex::mk3::cli
