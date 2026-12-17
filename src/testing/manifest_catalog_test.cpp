// Catalog discovery — hub must never return empty for a real PROD tree.
#include <iostream>
#include <string>

#include "src/manifest/agent_catalog.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/feeds/feed_engine.hpp"
#include "src/relics/docker_dispatcher.hpp"
#include <fstream>
#include <filesystem>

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

    {
        // input_schema regression guard: tools with named schema block retain
        // name/required/properties through YAML→JSON→prompt conversion.
        auto tree = leviathan::ManifestLoader::loadToolManifest("manifests/tools/tree/tool.yml");
        CHECK(tree.inputSchema.find("\"name\":\"main\"") != std::string::npos,
              "tree input_schema preserves name: main");
        CHECK(tree.inputSchema.find("\"required\":[\"path\"]") != std::string::npos,
              "tree input_schema preserves required:[path]");
        CHECK(tree.inputSchema.find("\"max_depth\"") != std::string::npos,
              "tree input_schema preserves properties");

        namespace fs = std::filesystem;
        fs::path tmp = fs::temp_directory_path() / "leviathan-schema-test";
        fs::remove_all(tmp);
        fs::create_directories(tmp);
        {
            std::ofstream f(tmp / "feed.yml");
            f << R"YAML(kind: Feed
name: schema_feed
runtime: builtin
input_schema:
  type: object
  required: [query]
  properties:
    query: {type: string}
output_schema:
  type: object
  properties:
    items: {type: array}
tools:
  - name: refresh
    description: refresh it
    input_schema:
      type: object
      properties:
        force: {type: boolean, default: false}
)YAML";
        }
        auto* fe = &leviathan::feeds::FeedEngine::instance();
        fe->loadFeedManifest((tmp / "feed.yml").string());
        CHECK(fe->feedInputSchema("schema_feed").find("\"required\":[\"query\"]") != std::string::npos,
              "feed input_schema parsed");
        CHECK(fe->feedOutputSchema("schema_feed").find("\"items\"") != std::string::npos,
              "feed output_schema parsed");
        auto ftools = fe->feedManifestTools("schema_feed");
        CHECK(!ftools.empty() && ftools[0].inputSchema.find("\"force\"") != std::string::npos,
              "feed tool input_schema parsed");
        {
            fs::path rd = tmp / "relic";
            fs::create_directories(rd);
            std::ofstream f(rd / "relic.yml");
            f << R"YAML(kind: Relic
name: schema_relic
mode: remote
summary: schema test
input_schema:
  type: object
  properties:
    target: {type: string}
output_schema:
  type: object
  properties:
    ok: {type: boolean}
endpoints: [ping, health]
)YAML";
            f.close();
            leviathan::relics::DockerRelicDef def;
            CHECK(leviathan::relics::DockerRelicDispatcher::loadDefFromDir(rd.string(), def),
                  "relic manifest loads");
            CHECK(def.inputSchema.find("\"target\"") != std::string::npos,
                  "relic input_schema parsed");
            CHECK(def.outputSchema.find("\"ok\"") != std::string::npos,
                  "relic output_schema parsed");
            CHECK(def.endpoints.size() == 2, "relic endpoints parsed");
        }
        fs::remove_all(tmp);
    }

    std::cout << passed << " passed, " << failed << " failed\n";
    std::cout << "  (debug) manifests=" << all.size() << " agents=" << agents
              << " tools=" << tools << " roots=" << roots.size() << "\n";
    return failed ? 1 : 0;
}
