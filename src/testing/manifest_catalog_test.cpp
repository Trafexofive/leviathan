// Catalog discovery — hub must never return empty for a real PROD tree.
#include <iostream>
#include <string>

#include "src/manifest/agent_catalog.hpp"

using namespace leviathan::catalog;

static int passed = 0, failed = 0;
#define CHECK(c, m)                                                            \
    do {                                                                       \
        std::cout << "  " << (m) << "... ";                                    \
        if (c) {                                                               \
            ++passed;                                                          \
            std::cout << "PASS\n";                                             \
        } else {                                                               \
            ++failed;                                                          \
            std::cout << "FAIL\n";                                             \
        }                                                                      \
    } while (0)

int main() {
    std::cout << "manifest_catalog_test\n";

    // Simulate the broken hub path: override = agent.yml file
    auto rootsFromAgent = manifestsSearchRoots("manifests/agents/default/agent.yml");
    CHECK(!rootsFromAgent.empty(), "agent.yml override walks up to a manifests root");
    bool hasAgents = false;
    for (const auto& r : rootsFromAgent) {
        if (r.first.find("/manifests") != std::string::npos) hasAgents = true;
    }
    CHECK(hasAgents, "resolved root path contains manifests");

    auto all = discoverManifests("manifests/agents/default/agent.yml");
    CHECK(all.size() >= 10, "discoverManifests returns a non-trivial PROD set");

    int agents = 0, tools = 0;
    bool hasCoderLab = false, hasDefault = false, hasBrainstormer = false, hasDeepsearch = false;
    for (const auto& e : all) {
        if (e.kind == "agent") {
            ++agents;
            if (e.name == "coder" && e.source == "lab") hasCoderLab = true;
            if (e.name == "default") hasDefault = true;
            if (e.name == "brainstormer") hasBrainstormer = true;
            if (e.name == "deepsearch") hasDeepsearch = true;
        }
        if (e.kind == "tool") ++tools;
    }
    CHECK(agents >= 5, "at least 5 agent manifests (including nested)");
    CHECK(tools >= 5, "built-in tools appear in hub");
    CHECK(hasDefault && hasBrainstormer && hasDeepsearch,
          "default + brainstormer + deepsearch present in PROD");
    CHECK(!hasCoderLab, "manifests-lab NOT auto-included by default");
    // Opt-in lab via LEVIATHAN_MANIFEST_DIRS (multi-root management).
    ::setenv("LEVIATHAN_MANIFEST_DIRS", "manifests-lab", 1);
    invalidateManifestCache();
    auto allExtra = discoverManifests("manifests/agents/default/agent.yml");
    bool coderOptIn = false;
    for (const auto& e : allExtra)
        if (e.kind == "agent" && e.name == "coder" && e.source == "extra")
            coderOptIn = true;
    CHECK(coderOptIn, "coder discovered when manifests-lab passed as extra root");
    ::unsetenv("LEVIATHAN_MANIFEST_DIRS");
    invalidateManifestCache();

    // Empty placeholder dirs must not be the only root when a real tree exists.
    auto roots = manifestsSearchRoots("");
    CHECK(!roots.empty(), "default search finds at least one root via cwd/binary");

    std::cout << passed << " passed, " << failed << " failed\n";
    std::cout << "  (debug) manifests=" << all.size() << " agents=" << agents
              << " tools=" << tools << " roots=" << roots.size() << "\n";
    return failed ? 1 : 0;
}
