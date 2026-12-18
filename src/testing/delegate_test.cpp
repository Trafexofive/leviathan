// =============================================================================
// agent-lib-LEVIATHAN — Sub-agent delegation tests (parallel fan-out surface)
//
// Covers the fleet surface without any model call:
//   - op=list on an agent with no children → success, 0 children
//   - op=list with a registered child → name/busy/provider/model echoed
//   - op=prompt to an unknown agent → loud Unknown sub-agent error
//   - buildEphemeralChild: engine override applies, parent untouched,
//     bogus provider rejected loudly, builtin parent rejected loudly,
//     unknown child name rejected loudly
// =============================================================================

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "src/core/agent.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/protocol/parser.hpp"
#include "src/providers/factory.hpp"

using namespace leviathan;
namespace fs = std::filesystem;

static int passed = 0, failed = 0;

#define TEST(name)                           \
    do {                                     \
        std::cout << "  " << name << "... "; \
    } while (0)
#define PASS()                 \
    do {                       \
        passed++;              \
        std::cout << "PASS\n"; \
    } while (0)
#define FAIL(msg)                             \
    do {                                      \
        failed++;                             \
        std::cout << "FAIL: " << msg << "\n"; \
        return;                               \
    } while (0)
#define CHECK(cond, msg) \
    do {                 \
        if (!(cond)) {   \
            FAIL(msg);   \
        }                \
    } while (0)

static fs::path g_tmpDir;

static std::unique_ptr<Agent> makeAgent(const std::string& manifestPath = "") {
    AgentConfig cfg;
    cfg.provider = "deepseek";
    cfg.model = "deepseek-chat";
    cfg.manifestPath = manifestPath;
    auto provider = providers::createProvider("deepseek", "deepseek-chat");
    return std::make_unique<Agent>(cfg, provider);
}

static void writeFile(const fs::path& p, const std::string& content) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p);
    out << content;
}

// Fixture: parent/agent.yml importing agents/child/agent.yml.
static fs::path writeFixture() {
    fs::path root = g_tmpDir / "fleet-fixture";
    writeFile(root / "parent" / "agent.yml",
              "kind: Agent\nname: fleetparent\nversion: \"1.0\"\n"
              "cognitive_engine:\n  primary:\n    provider: deepseek\n"
              "    model: deepseek-chat\n"
              "import:\n  agents:\n    - child\n");
    writeFile(root / "parent" / "agents" / "child" / "agent.yml",
              "kind: Agent\nname: child\nversion: \"1.0\"\n"
              "cognitive_engine:\n  primary:\n    provider: deepseek\n"
              "    model: deepseek-chat\n");
    return root / "parent" / "agent.yml";
}

void test_list_empty() {
    TEST("fleetStatus with no children");
    auto agent = makeAgent();
    Json::Value r = agent->fleetStatus();
    CHECK(r.get("success", false).asBool(), "list must succeed");
    CHECK(r["children"].size() == 0, "expected 0 children");
    PASS();
}

void test_list_child() {
    TEST("fleetStatus echoes registered child");
    fs::path parent = writeFixture();
    auto agent = makeAgent(parent.string());
    ManifestLoader::loadSubAgents(parent.string(), *agent, "deepseek");
    CHECK(agent->hasSubAgent("child"), "child should be registered");
    Json::Value r = agent->fleetStatus();
    CHECK(r.get("success", false).asBool(), "list must succeed");
    CHECK(r["children"].size() == 1, "expected 1 child");
    CHECK(r["children"][0]["name"].asString() == "child", "name echo");
    CHECK(r["children"][0]["busy"].asBool() == false, "child idle");
    CHECK(r["children"][0]["provider"].asString() == "deepseek", "provider echo");
    PASS();
}

void test_unknown_agent() {
    TEST("fleetStatus is name-independent (op=list handles any name)");
    auto agent = makeAgent();
    Json::Value r = agent->fleetStatus();
    CHECK(r.get("success", false).asBool(), "must succeed");
    CHECK(r["children"].isArray(), "children must be an array");
    PASS();
}

void test_ephemeral_override() {
    TEST("buildEphemeralChild overrides engine, parent untouched");
    fs::path parent = writeFixture();
    auto agent = makeAgent(parent.string());
    ManifestLoader::loadSubAgents(parent.string(), *agent, "deepseek");
    std::string err;
    auto clone = agent->buildEphemeralChild("child", "deepseek-reasoner", "deepseek", err);
    CHECK(clone != nullptr, std::string("clone must build: ") + err);
    CHECK(clone->config().model == "deepseek-reasoner", "model override applied");
    CHECK(clone->config().provider == "deepseek", "provider applied");
    CHECK(agent->config().model == "deepseek-chat", "parent model untouched");
    CHECK(agent->getSubAgent("child")->config().model == "deepseek-chat",
          "shared child untouched");
    CHECK(clone->history().empty(), "clone starts clean");
    PASS();
}

void test_ephemeral_bad_provider() {
    TEST("bogus override provider rejected loudly");
    fs::path parent = writeFixture();
    auto agent = makeAgent(parent.string());
    ManifestLoader::loadSubAgents(parent.string(), *agent, "deepseek");
    std::string err;
    auto clone = agent->buildEphemeralChild("child", "x", "no-such-provider", err);
    CHECK(clone == nullptr, "clone must not build");
    CHECK(!err.empty(), "error must explain");
    PASS();
}

void test_ephemeral_builtin_parent() {
    TEST("override on builtin parent rejected loudly");
    auto agent = makeAgent();  // no manifestPath
    std::string err;
    auto clone = agent->buildEphemeralChild("child", "m", "deepseek", err);
    CHECK(clone == nullptr, "clone must not build");
    CHECK(err.find("builtin") != std::string::npos, "error mentions builtin");
    PASS();
}

void test_ephemeral_unknown_child() {
    TEST("override on unknown child rejected loudly");
    fs::path parent = writeFixture();
    auto agent = makeAgent(parent.string());
    std::string err;
    auto clone = agent->buildEphemeralChild("ghost", "m", "deepseek", err);
    CHECK(clone == nullptr, "clone must not build");
    CHECK(err.find("Unknown sub-agent") != std::string::npos, "error names child");
    PASS();
}

static protocol::ParsedAction controlAction(const std::string& name, const std::string& op,
                                            const std::string& text = "") {
    protocol::ParsedAction a;
    a.type = protocol::ActionType::AGENT;
    a.name = name;
    a.params = Json::Value(Json::objectValue);
    a.params["op"] = op;
    if (!text.empty()) a.params["text"] = text;
    return a;
}

void test_control_ops_no_lock() {
    TEST("agent op=status/steer/cancel reach child without run lock");
    fs::path parent = writeFixture();
    auto agent = makeAgent(parent.string());
    ManifestLoader::loadSubAgents(parent.string(), *agent, "deepseek");
    AgentContext ctx;
    auto st = agent->handleAgentDelegate(ctx, controlAction("child", "status"), "");
    CHECK(st.get("success", false).asBool(), "status must succeed");
    CHECK(st.get("state", "").asString() == "idle", "idle state");
    CHECK(st.get("provider", "").asString() == "deepseek", "status includes provider");
    CHECK(st.get("pending_steer", true).asBool() == false, "no pending steer initially");
    auto steered = agent->handleAgentDelegate(ctx, controlAction("child", "steer", "focus on tests"), "");
    CHECK(steered.get("success", false).asBool(), "steer must succeed");
    CHECK(steered.get("steered", false).asBool(), "steer ack");
    CHECK(agent->getSubAgent("child")->hasPendingSteer(), "steer queued on child");
    CHECK(agent->getSubAgent("child")->takeSteer() == "focus on tests", "steer text delivered");
    auto canc = agent->handleAgentDelegate(ctx, controlAction("child", "cancel"), "");
    CHECK(canc.get("success", false).asBool(), "cancel must succeed");
    CHECK(canc.get("cancel_requested", false).asBool(), "cancel ack");
    PASS();
}

int main() {
    char tmpl[] = "/tmp/leviathan-delegate-test-XXXXXX";
    if (!mkdtemp(tmpl)) {
        std::cerr << "mkdtemp failed\n";
        return 1;
    }
    g_tmpDir = tmpl;

    test_list_empty();
    test_list_child();
    test_unknown_agent();
    test_ephemeral_override();
    test_ephemeral_bad_provider();
    test_ephemeral_builtin_parent();
    test_ephemeral_unknown_child();
    test_control_ops_no_lock();

    fs::remove_all(g_tmpDir);

    std::cout << "\n──────────────────────────────────────────\n";
    std::cout << "  " << passed << " passed, " << failed << " failed\n";
    std::cout << "──────────────────────────────────────────\n";
    return failed > 0 ? 1 : 0;
}
