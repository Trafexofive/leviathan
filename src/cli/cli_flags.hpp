#pragma once
// CLI flag registry — single source of truth (CLI overhaul P3/P7).
//
// From cliFlags() we derive: getopt_long tables (list branch + main parse),
// generated list help, applyFlag field mapping, and (qa_cli.sh) the help
// drift gate. Adding a flag = one table row + one switch arm in applyFlag.
//
// `val` preserves the historical getopt return values (short char or magic
// number) so the main parse switch in options.hpp needed no churn during
// migration. P/m/tui keep bespoke case bodies in options.hpp (picker,
// manifest-browser, legacy rejection) — their applyFlag arms exist for the
// list-scope path and documentation parity.

#include <getopt.h>

#include <cstdint>
#include <string>
#include <vector>

#include "src/cli/cli_types.hpp"

namespace leviathan::cli {

enum class CliFlagId : int {
    // List scope (P3)
    ListProviders = 2001,
    ListModels = 2002,
    ListTools = 2003,
    ListAgents = 2004,
    ListSessions = 2005,
    Provider = 2006,  // shared: list --provider[=X] means models-for-X
    // Global / Run / Serve / Config scopes (P7)
    Config = 3001,
    ManifestDir = 3002,
    Iterations = 3003,
    Model = 3004,
    Sandbox = 3005,
    SandboxRo = 3006,
    Verbose = 3007,
    Debug = 3008,
    Raw = 3009,
    NoToolAnsi = 3010,
    NoAnsi = 3011,
    Tui = 3012,
    DryRun = 3013,
    Help = 3014,
    Prompt = 3015,
    PromptFile = 3016,
    Manifest = 3017,
    Harness = 3018,
    System = 3019,
    Session = 3020,
    Continue = 3021,
    Resume = 3022,
    Name = 3023,
    Fork = 3024,
    ShowHistory = 3025,
    QuietSession = 3026,
    NoSession = 3027,
    Ephemeral = 3028,
    Headless = 3029,
    Repl = 3030,
    Thoughts = 3031,
    NoThoughts = 3032,
    Truncate = 3033,
    NoTruncate = 3034,
    Host = 3035,
    Port = 3036,
    Threads = 3037,
    ApiKey = 3038,
    NoCors = 3039,
    ConfigShow = 3040,
    ConfigSet = 3041,
    ConfigInit = 3042,
    MaxCost = 3043,
    ContextMode = 3046,
    ListManifests = 3044,
    ListKind = 3045,
};

enum CliScope : uint8_t {
    ScopeGlobal = 1 << 0,
    ScopeRun = 1 << 1,
    ScopeServe = 1 << 2,
    ScopeList = 1 << 3,
    ScopeConfig = 1 << 4,
    ScopeAll = 0x1F,
};

enum class CliArgKind { None, Required, Optional };

struct CliFlag {
    CliFlagId id;
    const char* longName;
    char shortOpt;  // 0 = long-only
    int val;        // historical getopt return (char or magic number)
    CliArgKind arg;
    const char* metavar;
    const char* description;
    uint8_t scope;
};

inline const std::vector<CliFlag>& cliFlags() {
    static const std::vector<CliFlag> flags = {
        // List (P3 — scopes drive list help generation)
        {CliFlagId::ListProviders, "providers", 'L', 'L', CliArgKind::None, "", "List available providers", ScopeList},
        {CliFlagId::ListModels, "models", 'l', 'l', CliArgKind::Optional, "[name]", "List models for a provider (or all)", ScopeList},
        {CliFlagId::ListTools, "tools", 't', 't', CliArgKind::None, "", "List available tools", ScopeList},
        {CliFlagId::ListAgents, "agents", 0, 1021, CliArgKind::None, "", "List agents under manifests/ with ownership trees", ScopeList},
        {CliFlagId::ListSessions, "sessions", 0, 1020, CliArgKind::None, "", "List sessions", ScopeList},
        {CliFlagId::ListManifests, "manifests", 0, 1022, CliArgKind::None, "", "List all manifests (kinds, origin, path)", ScopeList},
        {CliFlagId::ListKind, "kind", 0, 1023, CliArgKind::Required, "<kind>", "List manifests of one kind (workflow/relic/feed/prompt/...)", ScopeList},
        {CliFlagId::Provider, "provider", 'P', 'P', CliArgKind::Optional, "[name]", "LLM provider (bare, in list context: list providers)", ScopeGlobal},
        // Global
        {CliFlagId::Config, "config", 'C', 'C', CliArgKind::Required, "<path>", "Config file (default: ~/.config/leviathan/config)", ScopeGlobal},
        {CliFlagId::ManifestDir, "manifest-dir", 'G', 'G', CliArgKind::Required, "<dir>", "Extra manifests/ root (global surface is manifests/ only)", ScopeGlobal},
        {CliFlagId::Iterations, "iterations", 'X', 'X', CliArgKind::Required, "<n>", "Max turns before forced response (default: 20)", ScopeGlobal},
        {CliFlagId::MaxCost, "max-cost", 0, 1040, CliArgKind::Required, "<usd>", "Money cap: stop turn when spend reaches $ (0 = off)", ScopeGlobal},
        {CliFlagId::ContextMode, "context-mode", 0, 1041, CliArgKind::Required, "<append|rewrite>", "append: cache-stable transcript; rewrite: prompt rebuilt each step (local models)", ScopeGlobal},
        {CliFlagId::Model, "model", 'M', 'M', CliArgKind::Required, "<name>", "Model name", ScopeGlobal},
        {CliFlagId::Sandbox, "sandbox", 'S', 'S', CliArgKind::None, "", "Enable sandbox mode (tool restrictions)", ScopeGlobal},
        {CliFlagId::SandboxRo, "sandbox-ro", 'R', 'R', CliArgKind::None, "", "Read-only sandbox (no writes, restricted exec)", ScopeGlobal},
        {CliFlagId::Verbose, "verbose", 'V', 'V', CliArgKind::None, "", "Verbose: dump full prompts each iteration", ScopeGlobal},
        {CliFlagId::Debug, "debug", 'D', 'D', CliArgKind::None, "", "Enable debug output", ScopeGlobal},
        {CliFlagId::Raw, "raw", 0, 1003, CliArgKind::None, "", "Pipe-clean output (no formatting, no banner)", ScopeGlobal},
        {CliFlagId::NoToolAnsi, "no-tool-ansi", 0, 1004, CliArgKind::None, "", "Strip ANSI/color escapes from tool result rendering", ScopeGlobal},
        {CliFlagId::NoAnsi, "no-ansi", 0, 1005, CliArgKind::None, "", "Strip ANSI from headless --ephemeral output (implies --no-tool-ansi)", ScopeGlobal},
        {CliFlagId::Tui, "tui", 0, 1002, CliArgKind::Required, "<experimental|inkcell>", "TUI backend (env: LEVIATHAN_TUI)", ScopeGlobal},
        {CliFlagId::DryRun, "dry-run", 'n', 'n', CliArgKind::None, "", "Validate config + prompt without calling LLM", ScopeGlobal},
        {CliFlagId::Help, "help", 'h', 'h', CliArgKind::None, "", "Show this help", ScopeGlobal},
        // Run
        {CliFlagId::Prompt, "prompt", 'p', 'p', CliArgKind::Required, "<text>", "Prompt text", ScopeRun},
        {CliFlagId::PromptFile, "file", 'f', 'f', CliArgKind::Required, "<path>", "Read prompt from file", ScopeRun},
        {CliFlagId::Manifest, "manifest", 'm', 'm', CliArgKind::Optional, "[name|path]", "Agent under manifests/agents; bare -m opens the manifest browser", ScopeRun},
        {CliFlagId::Manifest, "agent", 0, 'm', CliArgKind::Optional, "[name|path]", "Alias for --manifest", ScopeRun},
        {CliFlagId::Harness, "harness", 'H', 'H', CliArgKind::Required, "<path>", "Harness prompt path", ScopeRun},
        {CliFlagId::System, "system", 'y', 'y', CliArgKind::Required, "<path>", "System prompt path", ScopeRun},
        {CliFlagId::Session, "session", 's', 's', CliArgKind::Required, "<id>", "Use specific session id", ScopeRun},
        {CliFlagId::Continue, "continue", 'c', 'c', CliArgKind::None, "", "Continue previous session", ScopeRun},
        {CliFlagId::Resume, "resume", 'r', 'r', CliArgKind::None, "", "Select a session to resume", ScopeRun},
        {CliFlagId::Name, "name", 0, 1010, CliArgKind::Required, "<name>", "Human-readable session label (persisted in metadata)", ScopeRun},
        {CliFlagId::Fork, "fork", 0, 1011, CliArgKind::Required, "<id>", "Copy an existing session and continue under a new id", ScopeRun},
        {CliFlagId::ShowHistory, "show-history", 0, 1012, CliArgKind::Required, "<n>", "Render the last N records of the resumed session on startup", ScopeRun},
        {CliFlagId::QuietSession, "quiet-session", 0, 1013, CliArgKind::None, "", "Suppress the resume banner (printed to stderr)", ScopeRun},
        {CliFlagId::NoSession, "no-session", 'e', 'e', CliArgKind::None, "", "Don't load/save a session record", ScopeRun},
        {CliFlagId::Ephemeral, "ephemeral", 0, 1035, CliArgKind::None, "", "Exit when the agent turn finishes", ScopeRun},
        {CliFlagId::Headless, "headless", 0, 1036, CliArgKind::None, "", "Alias of --ephemeral (stdout stream, no interactive hub)", ScopeRun},
        {CliFlagId::Repl, "repl", 'E', 'E', CliArgKind::None, "", "REPL mode", ScopeRun},
        {CliFlagId::Thoughts, "thoughts", 0, 1030, CliArgKind::None, "", "Show thought rows", ScopeRun},
        {CliFlagId::NoThoughts, "no-thoughts", 0, 1031, CliArgKind::None, "", "Hide thought rows", ScopeRun},
        {CliFlagId::Truncate, "truncate", 0, 1032, CliArgKind::None, "", "Truncate bodies in chat", ScopeRun},
        {CliFlagId::NoTruncate, "no-truncate", 0, 1033, CliArgKind::None, "", "Full bodies (no truncation)", ScopeRun},
        // Serve
        {CliFlagId::Host, "host", 'o', 'o', CliArgKind::Required, "<addr>", "Server bind address", ScopeServe},
        {CliFlagId::Port, "port", 'O', 'O', CliArgKind::Required, "<n>", "Server port", ScopeServe},
        {CliFlagId::Threads, "threads", 'T', 'T', CliArgKind::Required, "<n>", "Server worker threads", ScopeServe},
        {CliFlagId::ApiKey, "api-key", 'K', 'K', CliArgKind::Required, "<key>", "Server API key", ScopeServe},
        {CliFlagId::NoCors, "no-cors", 'N', 'N', CliArgKind::None, "", "Disable CORS", ScopeServe},
        // Config
        {CliFlagId::ConfigShow, "show", 'w', 'w', CliArgKind::None, "", "Show current configuration", ScopeConfig},
        {CliFlagId::ConfigSet, "set", 'W', 'W', CliArgKind::Required, "key=value", "Set a configuration value", ScopeConfig},
        {CliFlagId::ConfigInit, "init", 'I', 'I', CliArgKind::None, "", "Create default config file", ScopeConfig},
    };
    return flags;
}
// One switch arm per flag: the ONLY place flag->field mapping lives
// (list path + documentation parity; main switch keeps bespoke bodies for
// P/m/tui). Mirrors options.hpp case semantics exactly.
inline void applyFlag(CliConfig& cli, CliFlagId id, const char* optarg) {
    switch (id) {
        case CliFlagId::ListProviders: cli.listProviders = true; break;
        case CliFlagId::ListModels:
            cli.listModels = true;
            if (optarg) cli.listModelsProvider = optarg;
            break;
        case CliFlagId::ListTools: cli.listTools = true; break;
        case CliFlagId::ListAgents: cli.listAgents = true; break;
        case CliFlagId::ListManifests: cli.listManifests = true; break;
        case CliFlagId::ListKind:
            if (optarg) cli.listKind = optarg;
            cli.listManifests = true;
            break;
        case CliFlagId::ListSessions: cli.listSessionsFlag = true; break;
        case CliFlagId::Provider:
            if (optarg) {
                cli.provider = optarg;
                cli.providerSet = true;
                cli.listModels = true;
                cli.listModelsProvider = cli.provider;
            } else {
                cli.listProviders = true;
            }
            break;
        case CliFlagId::Config: cli.configPath = optarg; break;
        case CliFlagId::ManifestDir: cli.manifestDir = optarg; break;
        case CliFlagId::Iterations: cli.iterations = std::stoi(optarg); break;
        case CliFlagId::MaxCost: cli.maxCostUsd = std::stod(optarg); break;
        case CliFlagId::ContextMode: cli.contextMode = optarg; break;
        case CliFlagId::Model: cli.model = optarg; cli.modelSet = true; break;
        case CliFlagId::Sandbox: cli.sandbox = true; break;
        case CliFlagId::SandboxRo: cli.sandbox = true; cli.sandboxReadOnly = true; break;
        case CliFlagId::Verbose: cli.verbose = true; break;
        case CliFlagId::Debug: cli.debug = true; break;
        case CliFlagId::Raw: cli.raw = true; break;
        case CliFlagId::NoToolAnsi: cli.toolAnsi = false; break;
        case CliFlagId::NoAnsi: cli.noAnsi = true; break;
        case CliFlagId::Tui: cli.tuiMode = optarg; break;
        case CliFlagId::DryRun: cli.dryRun = true; break;
        case CliFlagId::Help: cli.showHelp = true; break;
        case CliFlagId::Prompt: cli.prompt = optarg; break;
        case CliFlagId::PromptFile: cli.promptFile = optarg; break;
        case CliFlagId::Manifest:
            if (optarg) { cli.manifestPath = optarg; cli.manifestPickerRequested = false; }
            else cli.manifestPickerRequested = true;
            break;
        case CliFlagId::Harness: cli.harnessPromptPath = optarg; break;
        case CliFlagId::System: cli.systemPromptPath = optarg; break;
        case CliFlagId::Session: cli.sessionId = optarg; break;
        case CliFlagId::Continue: cli.continueSession = true; break;
        case CliFlagId::Resume: cli.resumePicker = true; break;
        case CliFlagId::Name: cli.sessionName = optarg; break;
        case CliFlagId::Fork: cli.forkFrom = optarg; break;
        case CliFlagId::ShowHistory:
            cli.showHistory = std::atoi(optarg);
            if (cli.showHistory < 0) cli.showHistory = 0;
            break;
        case CliFlagId::QuietSession: cli.sessionBanner = false; break;
        case CliFlagId::NoSession: cli.noSession = true; break;
        case CliFlagId::Ephemeral: cli.ephemeral = true; break;
        case CliFlagId::Headless: cli.ephemeral = true; break;
        case CliFlagId::Repl: cli.replMode = true; break;
        case CliFlagId::Thoughts: cli.showThoughts = true; break;
        case CliFlagId::NoThoughts: cli.showThoughts = false; break;
        case CliFlagId::Truncate: cli.truncateBodies = true; break;
        case CliFlagId::NoTruncate: cli.truncateBodies = false; break;
        case CliFlagId::Host: cli.serverHost = optarg; break;
        case CliFlagId::Port: cli.serverPort = std::stoi(optarg); break;
        case CliFlagId::Threads: cli.serverThreads = std::stoi(optarg); break;
        case CliFlagId::ApiKey: cli.serverApiKey = optarg; break;
        case CliFlagId::NoCors: cli.serverNoCors = true; break;
        case CliFlagId::ConfigShow: cli.configShow = true; break;
        case CliFlagId::ConfigSet: cli.configSet = optarg; break;
        case CliFlagId::ConfigInit: cli.configInit = true; break;
    }
}

inline const CliFlag* findFlagByVal(int val) {
    for (const auto& f : cliFlags())
        if (f.val == val) return &f;
    return nullptr;
}

inline const CliFlag* findFlag(CliFlagId id) {
    for (const auto& f : cliFlags())
        if (f.id == id) return &f;
    return nullptr;
}

// Build getopt_long table + short-opt string for a scope bitmask.
// Short chars deduped (manifest/agent alias shares 'm').
inline void buildScopeOpts(uint8_t scope, std::vector<option>& table,
                           std::string& shorts) {
    table.clear();
    shorts.clear();
    for (const auto& f : cliFlags()) {
        if (!(f.scope & scope)) continue;
        option o{f.longName,
                 f.arg == CliArgKind::Required ? required_argument
                 : f.arg == CliArgKind::Optional ? optional_argument
                                                 : no_argument,
                 nullptr, f.val};
        table.push_back(o);
        if (f.shortOpt && shorts.find(f.shortOpt) == std::string::npos) {
            shorts += f.shortOpt;
            if (f.arg == CliArgKind::Required) shorts += ':';
            else if (f.arg == CliArgKind::Optional) shorts += "::";
        }
    }
    table.push_back(option{nullptr, 0, nullptr, 0});
}

// Generated help body for one scope: "  --name <meta>   desc" lines.
inline std::string scopeHelpText(uint8_t scope) {
    int widest = 0;
    for (const auto& f : cliFlags()) {
        if (!(f.scope & scope)) continue;
        int w = 2 + static_cast<int>(std::string(f.longName).size()) +
                (f.metavar[0] ? 1 + static_cast<int>(std::string(f.metavar).size()) : 0);
        widest = std::max(widest, w);
    }
    std::string out;
    for (const auto& f : cliFlags()) {
        if (!(f.scope & scope)) continue;
        std::string lhs = std::string("  --") + f.longName +
                          (f.metavar[0] ? std::string(" ") + f.metavar : "");
        out += lhs;
        out.append(static_cast<size_t>(widest) + 4 - static_cast<int>(lhs.size()), ' ');
        out += f.description;
        out += '\n';
    }
    return out;
}

}  // namespace leviathan::cli
