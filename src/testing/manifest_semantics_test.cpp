// =============================================================================
// agent-lib-LEVIATHAN — Manifest semantics tests
//
// Verifies agent.yml is the source of truth for runtime/context/provider and
// that sub-agents keep their own cognitive_engine instead of inheriting root
// provider settings.
// =============================================================================

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "src/core/agent.hpp"
#include "src/core/agent_run_helpers.hpp"
#include "src/economy/compaction.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/core/sandbox_launcher.hpp"
#include "src/providers/factory.hpp"
#include "src/sandbox/policy.hpp"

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

static void writeFile(const fs::path& p, const std::string& s) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p);
    f << s;
}

void test_context_section_wires_to_agent_config() {
    TEST("agent.yml context section drives AgentConfig");
    fs::path root = fs::temp_directory_path() / "leviathan-manifest-semantics-context";
    fs::remove_all(root);
    writeFile(root / "agent.yml", R"YAML(kind: Agent
name: context-agent
version: "1.0"
cognitive_engine:
  primary:
    provider: openai-codex
    model: gpt-5.5
context:
  max_iterations: 3
  history_cap: 22
  action_timeout_sec: 17
)YAML");

    auto cfg = ManifestLoader::loadAgentConfig((root / "agent.yml").string());
    CHECK(cfg.iterationCap == 3, "context.max_iterations not parsed");
    CHECK(cfg.historyCap == 22, "context.history_cap not parsed");
    CHECK(cfg.actionTimeoutSec == 17, "context.action_timeout_sec not parsed");
    PASS();
}

void test_prompt_building_runtime_capabilities_parse() {
    TEST("prompt_building.runtime_capabilities parses");
    fs::path root = fs::temp_directory_path() / "leviathan-manifest-semantics-prompt-building";
    fs::remove_all(root);
    writeFile(root / "agent.yml", R"YAML(kind: Agent
name: prompt-building-agent
version: "1.0"
cognitive_engine:
  primary:
    provider: openai-codex
    model: gpt-5.5
prompt_building:
  runtime_capabilities:
    input_schemas: false
    return_schemas: disable
    usage_examples: false
)YAML");

    auto cfg = ManifestLoader::loadAgentConfig((root / "agent.yml").string());
    CHECK(!cfg.promptBuilding.runtimeCapabilities.inputSchemas, "input_schemas not parsed");
    CHECK(!cfg.promptBuilding.runtimeCapabilities.returnSchemas, "return_schemas not parsed");
    CHECK(!cfg.promptBuilding.runtimeCapabilities.usageExamples, "usage_examples not parsed");
    PASS();
}

void test_tool_schema_xml_respects_prompt_building_flags() {
    TEST("tool schema XML respects prompt_building flags");
    fs::path root = fs::temp_directory_path() / "leviathan-manifest-semantics-prompt-building-xml";
    fs::remove_all(root);
    writeFile(root / "agent.yml", R"YAML(kind: Agent
name: prompt-building-xml-agent
version: "1.0"
cognitive_engine:
  primary:
    provider: openai-codex
    model: gpt-5.5
import:
  tools:
    - context_pin
)YAML");

    auto cfg = ManifestLoader::loadAgentConfig((root / "agent.yml").string());
    auto provider = providers::createProvider(cfg.provider, cfg.model);
    CHECK(provider, "could not create provider");
    Agent agent(cfg, provider);
    auto schemas = ManifestLoader::loadTools((root / "agent.yml").string(), agent);
    CHECK(!schemas.empty(), "context_pin schema missing");
    auto xml = ManifestLoader::toolSchemasToXml(schemas, 4, true, false, false);
    CHECK(xml.find("<params>") != std::string::npos, "input params missing when included");
    CHECK(xml.find("<returns>") == std::string::npos, "return schema not disabled");
    CHECK(xml.find("<examples>") == std::string::npos, "usage examples not disabled");
    PASS();
}

void test_runtime_subagent_persistence_parses() {
    TEST("runtime.subagents.persistence parses");
    fs::path root = fs::temp_directory_path() / "leviathan-manifest-semantics-subagent-persistence";
    fs::remove_all(root);
    writeFile(root / "agent.yml", R"YAML(kind: Agent
name: persistence-agent
version: "1.0"
cognitive_engine:
  primary:
    provider: openai-codex
    model: gpt-5.5
runtime:
  subagents:
    persistence: session
)YAML");

    auto cfg = ManifestLoader::loadAgentConfig((root / "agent.yml").string());
    CHECK(cfg.subAgentPersistence == "session", "runtime.subagents.persistence not parsed");
    PASS();
}

void test_tool_implementation_input_type_parses() {
    TEST("tool implementation.input_type parses");
    fs::path root = fs::temp_directory_path() / "leviathan-manifest-semantics-tool-input-type";
    fs::remove_all(root);
    writeFile(root / "tool.yml", R"YAML(kind: Tool
name: writer
version: "1.0"
summary: "writer"
implementation:
  type: script
  runtime: python3
  entrypoint: ./src/main.py
  input_type: text
  text_param: content
)YAML");

    auto schema = ManifestLoader::loadToolManifest((root / "tool.yml").string());
    CHECK(schema.inputType == "text", "implementation.input_type not parsed");
    CHECK(schema.textParam == "content", "implementation.text_param not parsed");
    PASS();
}

void test_builtin_tool_schemas_render_for_prompt_surface() {
    TEST("builtin tool schemas load for prompt surface");
    fs::path root = fs::temp_directory_path() / "leviathan-manifest-semantics-builtin-tools";
    fs::remove_all(root);
    writeFile(root / "agent.yml", R"YAML(kind: Agent
name: builtin-schema-agent
version: "1.0"
cognitive_engine:
  primary:
    provider: openai-codex
    model: gpt-5.5
import:
  tools:
    - context_pin
    - context_peek
    - context_unpin
)YAML");

    auto cfg = ManifestLoader::loadAgentConfig((root / "agent.yml").string());
    auto provider = providers::createProvider(cfg.provider, cfg.model);
    CHECK(provider, "could not create provider");
    Agent agent(cfg, provider);
    auto schemas = ManifestLoader::loadTools((root / "agent.yml").string(), agent);
    auto xml = ManifestLoader::toolSchemasToXml(schemas, 4, /*input*/ true,
                                               /*returns*/ true, /*examples*/ true);

    CHECK(agent.hasTool("context_pin"), "context_pin not registered");
    CHECK(agent.hasTool("context_peek"), "context_peek not registered");
    CHECK(agent.hasTool("context_unpin"), "context_unpin not registered");
    CHECK(xml.find("<tool name=\"context_pin\">") != std::string::npos,
          "context_pin schema missing from XML");
    CHECK(xml.find("<params>") != std::string::npos, "context_pin params missing from XML");
    CHECK(xml.find("<returns>") != std::string::npos, "context_pin returns missing from XML");
    CHECK(xml.find("<examples>") != std::string::npos, "context_pin examples missing from XML");
    PASS();
}

void test_session_tools_do_not_autoload_without_manifest_import() {
    TEST("session tools do not autoload into fresh agent capability surface");
    fs::path root = fs::temp_directory_path() / "leviathan-manifest-semantics-session-tools";
    fs::remove_all(root);
    writeFile(root / "_session" / "tools.json", R"JSON([
  {
    "name": "stale_tool",
    "description": "must not leak",
    "scriptRuntime": "bash",
    "scriptPath": "/tmp/stale-tool.sh"
  }
])JSON");

    AgentConfig cfg;
    cfg.name = "fresh-agent";
    cfg.provider = "openai-codex";
    cfg.model = "gpt-5.5";
    cfg.manifestDir = root.string();
    auto provider = providers::createProvider(cfg.provider, cfg.model);
    CHECK(provider, "could not create provider");
    Agent agent(cfg, provider);

    CHECK(!agent.hasTool("stale_tool"), "stale _session/tools.json leaked into fresh agent");
    PASS();
}

void test_subagent_keeps_own_provider_and_model() {
    TEST("sub-agent keeps own cognitive_engine provider/model");
    fs::path root = fs::temp_directory_path() / "leviathan-manifest-semantics-subagent";
    fs::remove_all(root);
    writeFile(root / "agent.yml", R"YAML(kind: Agent
name: root-agent
version: "1.0"
cognitive_engine:
  primary:
    provider: openai-codex
    model: gpt-5.5
import:
  agents:
    - worker
)YAML");
    writeFile(root / "agents" / "worker" / "agent.yml", R"YAML(kind: Agent
name: worker
version: "1.0"
cognitive_engine:
  primary:
    provider: openrouter
    model: nex-agi/nex-n2-pro:free
)YAML");

    auto rootCfg = ManifestLoader::loadAgentConfig((root / "agent.yml").string());
    auto provider = providers::createProvider(rootCfg.provider, rootCfg.model);
    CHECK(provider, "could not create root provider");
    Agent rootAgent(rootCfg, provider);
    ManifestLoader::loadSubAgents((root / "agent.yml").string(), rootAgent, rootCfg.provider);

    CHECK(rootAgent.hasSubAgent("worker"), "worker sub-agent not loaded");
    Agent* sub = rootAgent.getSubAgent("worker");
    CHECK(sub, "getSubAgent returned null");
    CHECK(sub->config().provider == "openrouter", "sub-agent provider was overwritten by parent");
    CHECK(sub->config().model == "nex-agi/nex-n2-pro:free", "sub-agent model changed unexpectedly");
    PASS();
}

void test_global_subagent_resolution_and_prompt_metadata() {
    TEST("global sub-agent import renders metadata");
    fs::path root = fs::temp_directory_path() / "leviathan-manifest-semantics-global-subagent";
    fs::remove_all(root);
    writeFile(root / "agent.yml", R"YAML(kind: Agent
name: root-agent
version: "1.0"
cognitive_engine:
  primary:
    provider: deepseek
    model: deepseek-chat
import:
  agents: [default]
)YAML");

    auto rootCfg = ManifestLoader::loadAgentConfig((root / "agent.yml").string());
    auto provider = providers::createProvider(rootCfg.provider, rootCfg.model);
    CHECK(provider, "could not create root provider");
    Agent rootAgent(rootCfg, provider);
    ManifestLoader::loadSubAgents((root / "agent.yml").string(), rootAgent, rootCfg.provider);

    CHECK(rootAgent.hasSubAgent("default"), "global default sub-agent not loaded");
    Agent* sub = rootAgent.getSubAgent("default");
    CHECK(sub, "getSubAgent(default) returned null");
    CHECK(sub->findTool("exec") != nullptr, "global sub-agent tools were not loaded");

    std::string prompt = rootAgent.renderSystemPrompt();
    CHECK(prompt.find("<sub_agents>") != std::string::npos, "prompt missing <sub_agents>");
    CHECK(prompt.find("<sub_agent name=\"default\"") != std::string::npos,
          "prompt missing default <sub_agent>");
    size_t subStart = prompt.find("<sub_agents>");
    size_t subEnd = prompt.find("</sub_agents>");
    CHECK(subStart != std::string::npos && subEnd != std::string::npos && subEnd > subStart,
          "sub_agents block bounds invalid");
    std::string subBlock = prompt.substr(subStart, subEnd - subStart);
    // Deliberate slim-card contract: child tools stay on the child; parent gets
    // name/summary/model only, never full schemas.
    CHECK(subBlock.find("summary=") != std::string::npos,
          "sub_agent card should carry summary metadata");
    CHECK(subBlock.find("<params>") == std::string::npos,
          "sub-agent tool metadata should not include schemas");
    PASS();
}

void test_sandbox_block_parses_full_surface() {
    TEST("sandbox: block parses gates + bind + files");
    fs::path root = fs::temp_directory_path() / "leviathan-manifest-semantics-sandbox";
    fs::remove_all(root);
    writeFile(root / "agent.yml", R"YAML(kind: Agent
name: sandbox-agent
version: "1.0"
cognitive_engine:
  primary:
    provider: deepseek
    model: deepseek-chat
sandbox:
  mode: process
  image: alpine:3.19
  network: none
  readonly: false
  allowed_commands: [ls, cat, python3]
  allowed_paths: ["./", "../shared"]
  allowed_hosts: [api.github.com]
  files:
    - ./seed.txt
  bind:
    - ./ctx:/workspace/ctx
    - ./fixtures:/workspace/fixtures:ro
    - path: ./data
      to: /workspace/data
      readonly: true
)YAML");
    writeFile(root / "seed.txt", "seed\n");
    writeFile(root / "ctx" / "a.txt", "a\n");
    writeFile(root / "fixtures" / "f.txt", "f\n");
    writeFile(root / "data" / "d.txt", "d\n");

    auto cfg = ManifestLoader::loadAgentConfig((root / "agent.yml").string());
    CHECK(cfg.sandboxConfigured, "sandboxConfigured not set");
    CHECK(cfg.sandboxMode == "process", "mode not parsed");
    CHECK(cfg.sandboxImage == "alpine:3.19", "image not parsed");
    CHECK(cfg.sandboxNetwork == "none", "network not parsed");
    CHECK(cfg.sandboxCommandsSet, "commands flag not set");
    CHECK(cfg.sandboxAllowedCommands.size() == 3, "allowed_commands size");
    CHECK(cfg.sandboxPathsSet && cfg.sandboxAllowedPaths.size() == 2, "allowed_paths");
    CHECK(cfg.sandboxHostsSet && cfg.sandboxAllowedHosts.size() == 1, "allowed_hosts");
    CHECK(cfg.sandboxFiles.size() == 1, "files not parsed");
    CHECK(cfg.sandboxBinds.size() == 3, "bind entries not parsed");

    bool sawRo = false, sawCtx = false;
    for (const auto& b : cfg.sandboxBinds) {
        if (b.guest == "/workspace/fixtures" && b.readOnly)
            sawRo = true;
        if (b.guest == "/workspace/ctx" && !b.readOnly)
            sawCtx = true;
        if (b.guest == "/workspace/data")
            CHECK(b.readOnly, "map-form readonly not applied");
    }
    CHECK(sawRo, "scalar :ro bind missing");
    CHECK(sawCtx, "scalar RW bind missing");

    auto policy = sandbox::makePolicyFromConfig(cfg, "/workspace");
    CHECK(policy.enabled, "policy not enabled from config");
    CHECK(policy.validate("exec", R"({"command":"ls"})").empty(), "ls allowed");
    CHECK(!policy.validate("exec", R"({"command":"rm"})").empty(), "rm blocked");
    CHECK(policy.validate("web_fetch", R"({"url":"https://api.github.com/x"})").empty(),
          "host allow");
    CHECK(!policy.validate("web_fetch", R"({"url":"https://evil.com"})").empty(),
          "host deny");
    CHECK(!policy.validate("fs_write", R"({"path":"/workspace/fixtures/x"})").empty(),
          "RO bind write blocked");
    PASS();
}

void test_process_bind_materialize_symlinks() {
    TEST("process binds materialize as live symlinks");
    fs::path root = fs::temp_directory_path() / "leviathan-sandbox-bind-mat";
    fs::remove_all(root);
    fs::create_directories(root / "host-ctx");
    writeFile(root / "host-ctx" / "note.txt", "live\n");
    fs::path ws = root / "ws";
    fs::create_directories(ws);

    AgentConfig cfg;
    cfg.sandboxConfigured = true;
    cfg.sandboxMode = "process";
    SandboxBind b;
    b.host = (root / "host-ctx").string();
    b.guest = "/workspace/ctx";
    b.readOnly = false;
    cfg.sandboxBinds.push_back(b);

    auto mat = sandbox::materializeProcessBinds(cfg, ws);
    CHECK(mat.ok, "materialize failed");
    fs::path link = ws / "ctx";
    CHECK(fs::is_symlink(link) || fs::exists(link / "note.txt"), "symlink/ctx missing");
    // Live CRUD reflection: write via guest path, read on host
    writeFile(link / "from-agent.txt", "via-guest\n");
    CHECK(fs::exists(root / "host-ctx" / "from-agent.txt"), "write did not reflect on host");
    PASS();
}

void test_compaction_block_and_history_cap_every() {
    TEST("compaction: + max_turns_per_cycle parse and engine");
    fs::path root = fs::temp_directory_path() / "leviathan-compaction-parse";
    fs::remove_all(root);
    writeFile(root / "agent.yml", R"YAML(kind: Agent
name: compact-agent
version: "1.0"
cognitive_engine:
  primary: { provider: deepseek, model: deepseek-chat }
runtime:
  history_cap: 50
  max_turns_per_cycle: 15
compaction:
  enabled: true
  profile: balanced
  trigger:
    context_tokens: 60k
    turns: 15
  overrides:
    tags:
      thought: { keep: none }
      result: { keep_last: 20 }
  output:
    mode: summarize_rules
    archive: { enabled: true, sink: file }
)YAML");

    auto cfg = ManifestLoader::loadAgentConfig((root / "agent.yml").string());
    CHECK(cfg.historyCap == 50, "history_cap");
    CHECK(cfg.maxTurnsPerCycle == 15, "max_turns_per_cycle default/parse");
    CHECK(cfg.effectiveHistoryCap() == 50, "effectiveHistoryCap aliases history_cap");
    CHECK(cfg.compaction.configured && cfg.compaction.enabled, "compaction enabled");
    CHECK(cfg.compaction.profile == "balanced", "profile");
    CHECK(cfg.compaction.triggerContextTokens == 60000, "60k tokens parse");
    CHECK(cfg.compaction.triggerTurns == 15, "trigger turns");
    CHECK(cfg.compaction.filter.tags.count("thought"), "thought policy");
    CHECK(cfg.compaction.filter.tags["thought"].keep == "none", "thought none");
    CHECK(cfg.compaction.filter.tags["result"].keepLast == 20, "override keep_last");
    CHECK(cfg.compaction.archiveEnabled, "archive on");

    // Engine: strip thoughts + tail
    std::vector<std::string> hist;
    hist.push_back("User: hi");
    hist.push_back("Agent: <thought>secret</thought><response>ok</response>");
    hist.push_back("System: {\"success\":true,\"data\":\"x\"}");
    for (int i = 0; i < 30; ++i)
        hist.push_back("System: noise-" + std::to_string(i));
    hist.push_back("System: context_pin path=/tmp/x");  // never_drop pin

    auto cr = compaction::compactHistory(hist, cfg.compaction);
    CHECK(cr.didCompact, "should compact");
    bool pinKept = false, thoughtGone = true;
    for (const auto& l : cr.lines) {
        if (l.find("context_pin") != std::string::npos)
            pinKept = true;
        if (l.find("<thought>") != std::string::npos)
            thoughtGone = false;
    }
    CHECK(pinKept, "pin never_drop");
    CHECK(thoughtGone, "thoughts stripped");
    CHECK(!cr.note.empty(), "summarize_rules note");

    // history window every_turns: freeze between recomputes
    int applied = -1000000;
    size_t frozen = 0;
    size_t s1 = compaction::resolveHistoryWindowStart(100, 40, 15, 1, applied, frozen);
    CHECK(s1 == 60, "first clamp to size-cap");
    size_t s2 = compaction::resolveHistoryWindowStart(105, 40, 15, 5, applied, frozen);
    CHECK(s2 == s1 || s2 <= 65, "frozen window before 15 turns");
    size_t s3 = compaction::resolveHistoryWindowStart(120, 40, 15, 20, applied, frozen);
    CHECK(s3 == 80, "reclamp after 15 user turns");
    PASS();
}

void test_import_files_remain_prompt_only() {
    TEST("import.files still loads as prompt modules (not sandbox binds)");
    fs::path root = fs::temp_directory_path() / "leviathan-import-files-prompt";
    fs::remove_all(root);
    writeFile(root / "agent.yml", R"YAML(kind: Agent
name: import-files-agent
version: "1.0"
cognitive_engine:
  primary: { provider: deepseek, model: deepseek-chat }
import:
  files:
    - ./extra.md
)YAML");
    writeFile(root / "extra.md", "# Extra contract\nDo the thing.\n");

    auto cfg = ManifestLoader::loadAgentConfig((root / "agent.yml").string());
    CHECK(cfg.sandboxFiles.empty(), "import.files must not populate sandboxFiles");
    CHECK(cfg.sandboxBinds.empty(), "import.files must not populate sandboxBinds");
    auto xml = ManifestLoader::loadPromptModulesXml((root / "agent.yml").string());
    CHECK(xml.find("<module") != std::string::npos, "prompt module missing");
    CHECK(xml.find("Extra contract") != std::string::npos || xml.find("Do the thing") != std::string::npos,
          "module body missing");
    PASS();
}

void test_trim_peer_of_compaction() {
    TEST("trim: is a peer of compaction: and owns the tail");
    fs::path root = fs::temp_directory_path() / "leviathan-trim-peer";
    fs::remove_all(root);
    writeFile(root / "agent.yml", R"YAML(kind: Agent
name: trim-peer
version: "1.0"
cognitive_engine:
  primary: { provider: opencode-go, model: deepseek-v4-flash }
runtime:
  history_cap: 40
  trim:
    enabled: true
    tail:
      cap: 800
      every_turns: 8
    trigger:
      context_tokens: 72k
      turns: 8
    policy:
      tags:
        thought: { keep: none }
        result: { keep: tail, keep_last: 8, truncate_chars: 600 }
  compaction:
    enabled: false
    profile: light
)YAML");
    auto cfg = ManifestLoader::loadAgentConfig((root / "agent.yml").string());
    CHECK(cfg.trim.configured && cfg.trim.enabled, "trim configured");
    CHECK(cfg.trim.filterEnabled, "trim filter on when policy present");
    CHECK(cfg.trim.tailCap == 800, "trim.tail.cap");
    CHECK(cfg.effectiveHistoryCap() == 800, "effectiveHistoryCap from trim.tail");
    CHECK(cfg.effectiveTailEveryTurns() == 8, "effectiveTailEveryTurns");
    CHECK(cfg.trim.filter.tags.count("thought") && cfg.trim.filter.tags["thought"].keep == "none",
          "trim thought drop");
    CHECK(!cfg.compaction.enabled, "compaction stays off");
    CompactionConfig tc = compactionConfigFromTrim(cfg.trim);
    CHECK(tc.outputMode == "summarize_rules", "trim never LLM");
    CHECK(!tc.archiveEnabled, "trim no archive");
    PASS();
}

void test_coder_trim_and_compaction_window() {
    TEST("stage/coder trim filter + 500k window parse");
    auto cfg = ManifestLoader::loadAgentConfig("manifests-lab/agents/coder/agent.yml");
    CHECK(cfg.trim.configured && cfg.trim.filterEnabled, "coder trim filter on");
    CHECK(cfg.trim.tailCap == 2400, "coder trim.tail.cap");
    CHECK(cfg.trim.modelContextTokens == 500000 || cfg.compaction.modelContextTokens == 500000,
          "coder window 500k");
    CHECK(cfg.compaction.enabled, "coder compaction on");
    CHECK(cfg.compaction.triggerContextTokens == 50000, "coder compact arm 50k");
    PASS();
}

void test_alt_tier_and_per_tier_retry_policy() {
    TEST("cognitive_engine alt tier + per-tier retry overrides");
    fs::path root = fs::temp_directory_path() / "leviathan-manifest-semantics-alt";
    fs::remove_all(root);
    writeFile(root / "agent.yml", R"YAML(kind: Agent
name: alt-agent
version: "3.0"
cognitive_engine:
  primary:
    provider: subq
    model: subq-savant-1.4
    parameters:
      temperature: 1.0
      max_tokens: 65536
    thinking: true
    thinking_level: minimal
    retry:
      empty_response_max_retries: 2
      empty_response_initial_backoff_ms: 400
      empty_response_max_backoff_ms: 1600
      empty_response_backoff_multiplier: 1.5
      retry_on_finish_reason_length: false
      provider_max_retries: 1
      provider_initial_backoff_ms: 250
  alt:
    provider: opencode-go
    model: subq-savant-1.4-free
    parameters:
      temperature: 0.9
      max_tokens: 32768
    thinking: true
    thinking_level: minimal
    retry:
      max_retries: 4
      initial_backoff_ms: 300
      provider_max_retries: 2
      provider_max_backoff_ms: 500
  fallback:
    provider: opencode-go
    model: iceman-contributor-free
    parameters:
      temperature: 0.35
      max_tokens: 16384
    retry:
      empty_response_max_retries: 0
      provider_max_retries: 0
runtime:
  retry:
    provider_max_retries: 5
    provider_initial_backoff_ms: 900
)YAML");
    auto cfg = ManifestLoader::loadAgentConfig((root / "agent.yml").string());
    CHECK(cfg.provider == "subq" && cfg.model == "subq-savant-1.4", "primary provider");
    CHECK(cfg.providerMaxRetries == 5 && cfg.providerInitialBackoffMs == 900,
          "global provider retry defaults");
    CHECK(cfg.altTier.provider == "opencode-go" &&
              cfg.altTier.model == "subq-savant-1.4-free",
          "alt tier provider/model");
    CHECK(cfg.altTier.hasTemperature && cfg.altTier.temperature == 0.9,
          "alt temperature");
    CHECK(cfg.altTier.hasMaxTokens && cfg.altTier.maxTokens == 32768,
          "alt max_tokens");
    CHECK(cfg.altTier.hasThinking && cfg.altTier.thinking &&
              cfg.altTier.thinkingLevel == "minimal",
          "alt thinking flags");
    CHECK(cfg.fallbackTier.provider == "opencode-go" &&
              cfg.fallbackTier.model == "iceman-contributor-free",
          "fallback tier provider/model");
    CHECK(cfg.fallbackTier.hasTemperature && cfg.fallbackTier.temperature == 0.35 &&
              cfg.fallbackTier.maxTokens == 16384,
          "fallback sampling params");
    auto rp = effectiveRetry(cfg, cfg.primaryRetry);
    CHECK(rp.maxRetries == 2 && rp.initialBackoffMs == 400 &&
              rp.maxBackoffMs == 1600 && rp.multiplier == 1.5,
          "primary retry override layered on global");
    CHECK(!rp.retryOnLength, "primary retry_on_length false override");
    CHECK(rp.providerMaxRetries == 1 &&
              rp.providerInitialBackoffMs == 250 &&
              rp.providerMaxBackoffMs == 120000, "primary provider retry override");
    auto ra = effectiveRetry(cfg, cfg.altTier.retry);
    CHECK(ra.maxRetries == 4 && ra.initialBackoffMs == 300,
          "alt retry override aliases");
    CHECK(ra.providerMaxRetries == 2 && ra.providerMaxBackoffMs == 500 &&
              ra.providerInitialBackoffMs == 900,
          "alt provider retry fallback to global initial");
    auto rf = effectiveRetry(cfg, cfg.fallbackTier.retry);
    CHECK(rf.maxRetries == 0 && rf.providerMaxRetries == 0,
          "fallback retry override zero");
    PASS();
}

void test_bare_names_resolve_from_the_shared_manifests() {
    TEST("bare feed, relic, skill, workflow and tool names resolve to shared manifests");
    fs::path root = fs::temp_directory_path() / "leviathan-bare-names" / "manifests";
    fs::remove_all(root.parent_path());
    writeFile(root / "feeds/shared_feed/feed.yml", "kind: Feed\nname: shared_feed\nruntime: bash\nentrypoint: ./f.sh\n");
    writeFile(root / "feeds/shared_feed/f.sh", "echo '{\"a\": 1}'\n");
    writeFile(root / "relics/shared_relic/relic.yml", "kind: Relic\nname: shared_relic\nmode: managed\nport: 1\nsummary: box\nendpoints:\n  put: { description: keeps }\n");
    writeFile(root / "skills/shared_skill/SKILL.md", "---\nname: shared_skill\n---\n" + std::string(1500, 'x') + "é");
    writeFile(root / "workflows/shared_flow.yml", "kind: Workflow\nname: shared_flow\nsteps:\n  - id: a\n    type: return\n    value: 1\n");
    writeFile(root / "tools/shared_tool/tool.yml", "kind: Tool\nname: shared_tool\nimplementation:\n  runtime: binary\n  entrypoint: ./out\n  build: { command: make, output: ./out }\n");
    fs::path agentYml = root / "agents/a/agent.yml";
    writeFile(agentYml, "kind: Agent\nname: a\nimport:\n  tools: [shared_tool]\n  feeds: [shared_feed, no_feed]\n"
                        "  relics: [shared_relic]\n  skills: [shared_skill]\n  workflows: [shared_flow]\n");
    AgentConfig cfg = ManifestLoader::loadAgentConfig(agentYml.string());
    Agent agent(cfg, providers::createProvider("llamacpp", "local"));
    std::ostringstream said;
    auto* old = std::cerr.rdbuf(said.rdbuf());
    ManifestLoader::loadFeeds(agentYml.string(), agent);
    ManifestLoader::loadRelics(agentYml.string(), agent);
    auto schemas = ManifestLoader::loadTools(agentYml.string(), agent);
    std::string skills = ManifestLoader::loadSkillsXml(agentYml.string());
    std::string flows = ManifestLoader::loadWorkflows(agentYml.string());
    std::cerr.rdbuf(old);
    CHECK(feeds::FeedEngine::instance().has("shared_feed"), "feed");
    CHECK(relics::Reliquary::instance().has("shared_relic"), "relic");
    CHECK(skills.find("bytes; the rest is in " + (root / "skills/shared_skill/SKILL.md").string()) != std::string::npos, "skill, and where its rest is");
    CHECK(flows.find("shared_flow") != std::string::npos, "workflow");
    CHECK(schemas.size() == 1 && schemas[0].buildCommand == "make", "tool");
    CHECK(said.str().find("feed no_feed: no such feed") != std::string::npos, "a name that resolves to nothing is reported: " + said.str());
    fs::remove_all(root.parent_path());
    PASS();
}

void test_result_tag_keeps_what_the_tool_said() {
    TEST("result tag: errors and every field of a script tool's object");
    Json::Value r;
    r["success"] = true;
    r["_structured"] = true;
    r["tree"] = "a\nb";
    r["truncated"] = true;
    CHECK(buildResultTag("t", r).find(">a\nb\n{\"truncated\":true}</result>") != std::string::npos, buildResultTag("t", r));
    Json::Value f;
    f["success"] = false;
    f["_structured"] = true;
    f["error"] = "2 errors";
    f["signal"] = "SIGSEGV";
    CHECK(buildResultTag("t", f).find(">error: 2 errors\n{\"signal\":\"SIGSEGV\"}</result>") != std::string::npos, buildResultTag("t", f));
    Json::Value n;  // built in C++: bookkeeping stays out
    n["success"] = true;
    n["content"] = "text";
    n["bytes_total"] = 4;
    CHECK(buildResultTag("t", n).find(">text</result>") != std::string::npos, buildResultTag("t", n));
    Json::Value e;
    e["success"] = false;
    e["output"] = "half";
    e["error"] = "timed out";
    CHECK(buildResultTag("t", e).find(">error: timed out\nhalf</result>") != std::string::npos, buildResultTag("t", e));
    PASS();
}

int main() {
    std::cout.setf(std::ios::unitbuf);
    std::cout << "\n╔══════════════════════════════════════════╗\n";
    std::cout << "║   LEVIATHAN Manifest Semantics Tests           ║\n";
    std::cout << "╚══════════════════════════════════════════╝\n\n";

    test_context_section_wires_to_agent_config();
    test_prompt_building_runtime_capabilities_parse();
    test_tool_schema_xml_respects_prompt_building_flags();
    test_runtime_subagent_persistence_parses();
    test_tool_implementation_input_type_parses();
    test_builtin_tool_schemas_render_for_prompt_surface();
    test_session_tools_do_not_autoload_without_manifest_import();
    test_subagent_keeps_own_provider_and_model();
    test_global_subagent_resolution_and_prompt_metadata();
    test_sandbox_block_parses_full_surface();
    test_process_bind_materialize_symlinks();
    test_import_files_remain_prompt_only();
    test_compaction_block_and_history_cap_every();
    test_trim_peer_of_compaction();
    test_coder_trim_and_compaction_window();
    test_alt_tier_and_per_tier_retry_policy();
    test_bare_names_resolve_from_the_shared_manifests();
    test_result_tag_keeps_what_the_tool_said();

    std::cout << "\n──────────────────────────────────────────\n";
    std::cout << "  " << passed << " passed, " << failed << " failed\n";
    std::cout << "──────────────────────────────────────────\n";
    return failed > 0 ? 1 : 0;
}
