#pragma once
// The sandbox an agent runs in: its manifest's sandbox: block, with --sandbox /
// --sandbox-ro on top. One path for the command line and for agents launched
// from the app.

#include <filesystem>
#include <string>
#include <vector>

#include "src/core/agent.hpp"
#include "src/core/sandbox_launcher.hpp"
#include "src/sandbox/policy.hpp"

namespace leviathan::sandbox {

struct CliSandbox {
    bool on = false;
    bool readOnly = false;
};

// Expands sandbox.files into binds on `cfg`, links them into the working
// directory (process mode) and sets the policy on the agent. Notes are for the
// operator, one line each.
inline SandboxPolicy applyToAgent(Agent& agent, AgentConfig& cfg, CliSandbox cli,
                                  std::vector<std::string>& notes) {
    const std::string cwd = fs::current_path().string();
    if (cfg.sandboxConfigured || !cfg.sandboxBinds.empty() || !cfg.sandboxFiles.empty()) {
        expandFilesToBinds(cfg);
        resolveBindHosts(cfg, cfg.manifestDir.empty() ? fs::current_path() : fs::path(cfg.manifestDir));
        if (cfg.sandboxMode == "process" || cfg.sandboxMode.empty()) {
            const auto made = materializeProcessBinds(cfg, fs::current_path());
            for (const auto& w : made.warnings) notes.push_back("[sandbox] warn: " + w);
            if (!made.created.empty())
                notes.push_back("[sandbox] binds: " + std::to_string(made.created.size()) +
                                " symlink(s) materialized");
        }
    }
    SandboxPolicy policy = makePolicyFromConfig(cfg, cwd);
    // allowed_paths are often relative to the agent module: "./" is its folder.
    if (!cfg.manifestDir.empty()) {
        for (auto& p : policy.allowedPaths)
            if (fs::path(p).is_relative())
                p = (fs::path(cfg.manifestDir) / p).lexically_normal().string();
        policy.binds = cfg.sandboxBinds;
    }
    policy = mergeCliSandbox(policy, cli.on, cli.readOnly, cwd);
    if (!policy.enabled) return policy;
    agent.setSandboxPolicy(policy);
    if (cfg.sandboxMode == "chroot")
        notes.push_back("[sandbox] WARNING: chroot mode is policy-only (no OS jail implemented)");
    std::string line = std::string("[sandbox] ") + (policy.readOnly ? "read-only" : "enabled") +
                       " mode=" + cfg.sandboxMode + " workspace=" + cwd;
    if (!policy.binds.empty()) line += " binds=" + std::to_string(policy.binds.size());
    if (!policy.allowedCommands.empty()) line += " cmds=" + std::to_string(policy.allowedCommands.size());
    notes.push_back(line);
    return policy;
}

}  // namespace leviathan::sandbox
