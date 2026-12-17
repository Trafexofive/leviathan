#pragma once
// Bare -m / --manifest resolution for the run command.
// Extracted from run.hpp (CLI overhaul P5); behavior unchanged.

#include <iostream>
#include <string>
#include <unistd.h>

#include "src/cli/cli_types.hpp"
#include "src/manifest/agent_catalog.hpp"

namespace leviathan::cli {

// ═══════════════════════════════════════════════════════════════════════
// Bare -m / --manifest: defer to the inkcell app's manifest browser
// (hub launch) in interactive mode; keep the listing fallback non-TTY.
// ═══════════════════════════════════════════════════════════════════════
static bool resolveCliManifest(CliConfig& cli) {
    if (cli.manifestPickerRequested && cli.manifestPath.empty()) {
        if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
            auto agents = catalog::discoverAgents(cli.manifestDir);
            if (agents.empty()) {
                std::cerr << "No agents found under manifests/agents.\n\nmanifests/ roots:\n";
                for (const auto& [root, source] : catalog::manifestsSearchRoots(cli.manifestDir))
                    std::cerr << "  [" << source << "] " << root << "\n";
                std::cerr << "\nInstall:\n"
                             "  $LEVIATHAN_HOME/manifests/agents/<name>/agent.yml\n"
                             "  ~/.config/leviathan/manifests/agents/<name>/agent.yml\n"
                             "List: leviathan list --agents\n";
            } else {
                std::cerr << "Agents (" << agents.size()
                          << ") under manifests/ — re-run with -m <name> or a TTY:\n\n";
                for (size_t i = 0; i < agents.size(); ++i) {
                    for (const auto& line : catalog::formatOwnershipTree(agents[i], false))
                        std::cerr << line << "\n";
                    if (i + 1 < agents.size())
                        std::cerr << "\n";
                }
            }
            return false;
        }
        if (!cli.prompt.empty() && !cli.replMode) {
            std::cerr << "Error: bare -m opens the manifest browser (interactive TUI). "
                         "Use `-m <name>` with -p.\n";
            return false;
        }
        return true;  // interactive app launches at the manifests surface
    }
    if (cli.manifestPath.empty())
        return true;

    std::string err;
    std::string resolved =
        catalog::resolveAgent(cli.manifestPath, cli.manifestDir, &err);
    if (resolved.empty()) {
        std::cerr << "Error: " << err << "\n";
        return false;
    }
    if (resolved != cli.manifestPath)
        std::cerr << "\033[2m[manifest]\033[0m " << cli.manifestPath << " → " << resolved << "\n";
    cli.manifestPath = resolved;
    return true;
}

}  // namespace leviathan::cli
