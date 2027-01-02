#pragma once
// CLI option parsing, config merge, and help for leviathan.

#include <getopt.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "src/cli/cli_types.hpp"
#include "src/providers/factory.hpp"
#include "src/cli/cli_flags.hpp"

namespace leviathan::cli {

namespace fs = std::filesystem;


static const char* VERSION = "3.1.0";
// CLI state
// ═══════════════════════════════════════════════════════════════════════
static void printHelpGeneral() {
    std::cout << R"(Usage: leviathan [global-flags] <command> [command-flags]

Global flags:
  --config <path>      Config file (default: ~/.config/leviathan/config)
  --manifest-dir <dir> Extra manifests/ root (global surface is manifests/ only)
  -m, --manifest [name|path]  Agent under manifests/agents; bare -m opens the manifest browser
  --agent [name|path]  Alias for --manifest
  --iterations <n>     Max turns before forced response (default: 20)
  --max-cost <usd>     Money cap: stop when spend reaches $ (0 = off)
  --context-mode <append|rewrite>  append keeps the prompt cache-stable;
                       rewrite rebuilds it every step (docs/CONTEXT_MODES.md)
)";
    // Provider list is generated (CLI overhaul P2) — was a hardcoded
    // string that drifted from list --providers. qa_cli.sh asserts parity.
    {
        std::cout << "  --provider <name>    LLM provider (";
        bool first = true;
        for (const auto& prov : providers::availableProviders()) {
            if (!first) std::cout << ", ";
            first = false;
            std::cout << prov;
        }
        std::cout << ")\n";
    }
    std::cout << R"(  --model <name>       Model name
  --sandbox            Enable sandbox mode (tool restrictions)
  --sandbox-ro         Read-only sandbox (no writes, restricted exec)
  --verbose, -V        Verbose: dump full prompts each iteration
  --debug              Enable debug output
  --raw                Pipe-clean output (no formatting, no banner)
  --no-tool-ansi       Strip ANSI/color escapes from tool result rendering
  --no-ansi            Strip ANSI from headless --ephemeral output (implies --no-tool-ansi)
  -c, --continue       Continue previous session
  -r, --resume         Select a session to resume
  --session <id>       Use specific session id
  --name <name>        Human-readable session label (persisted in metadata)
  --fork <id>          Copy an existing session and continue under a new id
  --show-history N     Render the last N records of the resumed session on startup
  --quiet-session      Suppress the resume banner (printed to stderr)
  --no-session         Don't load/save a session record
  --ephemeral          Exit when the agent turn finishes
  --headless           Alias of --ephemeral (stdout stream, no interactive hub)
  --tui <experimental|inkcell>
                       TUI backend (env: LEVIATHAN_TUI). Default: experimental.
                       inkcell = alias of experimental (native inkcell App).
  --dry-run            Validate config + prompt without calling LLM
  --help               Show this help

Commands:
  run                  Run agent (default if no command given)
  serve                Start HTTP server
  list                 List providers, models, tools
  config               Show, set, or init configuration
  completions <shell>  Generate shell completions (bash, zsh, fish)
  sessions [cmd]       list|show|rename|describe|fork|tree|rm|export|compactions
  manifest [cmd]       list|validate|import|export|fork|disable|enable|archive
  workflow [cmd]       list|check|plan|run|test|runs|show|diff|resume|answer
  login [provider]     Sign in with your account (grok), or show who is signed in
  logout <provider>    Sign out again
  voice [cmd]          status|transcribe <audio>|speak <text> [--out file]
  version              Show version
  help [command]       Show help for a command

Examples:
  leviathan run -p "List files"
  leviathan --provider groq run -p "Search for TODOs"
  leviathan --sandbox run -p "Run make" --harness config/harness/default.md
  leviathan serve --port 9090 --api-key my-secret
  leviathan list --providers
  leviathan list --models deepseek
  leviathan completions bash > /etc/bash_completion.d/leviathan
)";
}

static void printHelpRun() {
    std::cout << R"(Usage: leviathan run [flags]

Flags:
  -p, --prompt <text>    Seed/run this prompt (orthogonal to session/lifecycle flags).
                         With inkcell/experimental TUI: stays interactive unless --ephemeral.
                         Headless/legacy path: runs once and returns.
  -f, --file <path>      Read prompt from file
  -m, --manifest [name|path]  Agent name (catalog) or path; bare -m opens the manifest browser
  --agent [name|path]    Alias for --manifest
  --harness <size|path>  Protocol harness: small|medium|big|default or file path
  --system <path>        System prompt override
  --session <id>         Use specific session id
  -c, --continue         Continue previous session
  -r, --resume           Select a session to resume
  --no-session           Don't load/save a session record
  --ephemeral            Exit when the agent turn finishes (NOT the same as --no-session)
  --thoughts / --no-thoughts   Show/hide Thought rows (default: the setting, show)
  --truncate / --no-truncate   Cap long bodies pi-style (default: the setting, on)
  --no-tool-ansi         Strip ANSI/color escapes from tool result rendering
  --repl                 Force interactive mode even with --prompt
  --tui <legacy|inkcell|experimental>  inkcell≡experimental (native); legacy=oracle
  --tui-debug-dump <path> Auto-write TUI render/debug state
)";
}

static void printHelpServe() {
    std::cout << R"(Usage: leviathan serve [flags]

Flags:
  --host <addr>     Bind address (default: 0.0.0.0)
  --port <port>     Port (default: 8080)
  --threads <n>     Thread pool size (default: 4)
  --api-key <key>   Bearer token for auth
  --no-cors         Disable CORS
)";
}

static void printHelpList() {
    std::cout << "Usage: leviathan list [flags]\n\nFlags:\n";
    std::cout << scopeHelpText(ScopeList);
}

static void printHelpConfig() {
    std::cout << R"(Usage: leviathan config [show|init|set <key> <value>]

The same as flags:
  --show             Show current configuration
  --set key=value    Set a configuration value
  --init             Create default config file
)";
}

// ═══════════════════════════════════════════════════════════════════════
// Config file
// ═══════════════════════════════════════════════════════════════════════
static std::string defaultConfigPath() {
    const char* home = getenv("HOME");
    if (!home)
        return "";
    return std::string(home) + "/.config/leviathan/config";
}

static std::map<std::string, std::string> loadConfigFile(const std::string& path) {
    std::map<std::string, std::string> cfg;
    std::ifstream f(path);
    if (!f.good())
        return cfg;
    std::string line;
    while (std::getline(f, line)) {
        // Skip comments and blanks
        if (line.empty() || line[0] == '#')
            continue;
        auto eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        std::string key = line.substr(0, eq);
        std::string val = line.substr(eq + 1);
        // Trim
        while (!key.empty() && key.back() == ' ')
            key.pop_back();
        while (!val.empty() && val.front() == ' ')
            val.erase(0, 1);
        cfg[key] = val;
    }
    return cfg;
}

static void saveConfigFile(const std::string& path, const std::map<std::string, std::string>& cfg) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream f(path);
    f << "# Leviathan LEVIATHAN Configuration\n";
    for (auto& [k, v] : cfg) {
        f << k << "=" << v << "\n";
    }
}

static void applyConfig(CliConfig& cli, const std::map<std::string, std::string>& cfg) {
    auto get = [&](const std::string& k, const std::string& d) -> std::string {
        auto it = cfg.find(k);
        return it != cfg.end() ? it->second : d;
    };
    if (!cli.providerSet)
        cli.provider = get("provider", cli.provider);
    // Only inherit model from config when provider was ALSO inherited (not
    // explicitly set). Otherwise `--provider zen` would drag in a stale
    // `model=gpt-5.5` from the config file and 401 on a model that provider
    // can't serve. When --model is omitted, fall through to the provider's
    // own defaultModel.
    if (!cli.providerSet && !cli.modelSet)
        cli.model = get("model", cli.model);
    if (cli.systemPromptPath.empty())
        cli.systemPromptPath = get("system_prompt", cli.systemPromptPath);
    if (cli.manifestDir.empty())
        cli.manifestDir = get("manifest_dir", cli.manifestDir);
    {
        std::string extraDirs = get("manifest_dirs", "");
        const char* existing = std::getenv("LEVIATHAN_MANIFEST_DIRS");
        if (!extraDirs.empty() && (!existing || !existing[0]))
            setenv("LEVIATHAN_MANIFEST_DIRS", extraDirs.c_str(), 1);
    }
    if (cli.maxCostUsd <= 0.0) {
        std::string mc = get("max_cost", "");
        if (mc.empty()) mc = get("max_cost_usd", "");
        if (!mc.empty()) {
            try { cli.maxCostUsd = std::stod(mc); } catch (...) {}
        }
    }
    if (const std::string p = get("retry_patience", ""); !p.empty())
        retryPatienceSec() = std::max(0, std::min(3600, std::atoi(p.c_str())));
    if (cli.tuiMode.empty()) {
        const char* envTui = std::getenv("LEVIATHAN_TUI");
        cli.tuiMode = (envTui && envTui[0]) ? std::string(envTui) : get("tui", "experimental");
    }
    // Honest alias: --tui inkcell is the native inkcell App (not ReplSession).
    if (cli.tuiMode == "inkcell")
        cli.tuiMode = "experimental";
    // Legacy backend was removed; env/config values fall back softly.
    if (cli.tuiMode == "legacy") {
        std::cerr << "warning: --tui legacy was removed — using inkcell (experimental).\n";
        cli.tuiMode = "experimental";
    }
    if (cli.configPath.empty())
        cli.configPath = get("config_path", defaultConfigPath());
}

// ═══════════════════════════════════════════════════════════════════════
// Argument parsing
// ═══════════════════════════════════════════════════════════════════════
static bool isSubcommand(const std::string& t) {
    for (const char* c : {"run", "serve", "list", "config", "completions", "version", "help",
                          "sessions", "manifest", "manifests", "pkg", "voice"})
        if (t == c) return true;
    return false;
}

// getopt's optional arguments only bind as --flag=value. Write `-m NAME` and
// `--provider NAME` that way before it runs: it moves free words behind the
// flags, and a name that followed `run -m` was lost there.
static std::vector<std::string> bindSeparateValues(int argc, char* argv[]) {
    std::vector<std::string> out;
    for (int i = 0; i < argc; ++i) {
        const std::string a = argv[i];
        const char* name = a == "-m" || a == "--manifest"   ? "--manifest="
                           : a == "-P" || a == "--provider" ? "--provider="
                                                            : nullptr;
        if (a == "--") {
            out.insert(out.end(), argv + i, argv + argc);
            break;
        }
        if (i && name && i + 1 < argc && argv[i + 1][0] && argv[i + 1][0] != '-' &&
            !isSubcommand(argv[i + 1]))
            out.push_back(name + std::string(argv[++i]));
        else
            out.push_back(a);
    }
    return out;
}

static CliConfig parseArgs(int argc, char* argv[]) {
    CliConfig cli;
    // /deepsearch entry: --deepsearch[=Q] (or --deepsearch Q) launches the
    // DeepSearch orchestrator manifest. Pre-scanned out of argv so the
    // optional-argument normalization below stays untouched.
    std::vector<char*> ownedArgv;
    char** effArgv = argv;
    int effArgc = argc;
    for (int i = 1; i < argc && i <= 2; ++i) {
        std::string a = argv[i];
        std::string question;
        int consumed = 0;
        if (a == "--deepsearch") {
            consumed = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                question = argv[i + 1];
                consumed = 2;
            }
        } else if (a.rfind("--deepsearch=", 0) == 0) {
            consumed = 1;
            question = a.substr(13);
        } else {
            continue;
        }
        cli.manifestPath = "deepsearch";
        if (!question.empty()) cli.prompt = question;
        ownedArgv.push_back(argv[0]);
        for (int j = 1; j < argc; ++j) {
            if (j >= i && j < i + consumed) continue;
            ownedArgv.push_back(argv[j]);
        }
        ownedArgv.push_back(nullptr);
        effArgv = ownedArgv.data();
        effArgc = (int)ownedArgv.size() - 1;
        break;
    }
    argc = effArgc;
    argv = effArgv;

    std::vector<std::string> boundArgs;
    std::vector<char*> boundArgv;
    if (argc < 2 || std::string(argv[1]) != "list") {  // list has its own rules
        boundArgs = bindSeparateValues(argc, argv);
        for (auto& b : boundArgs) boundArgv.push_back(b.data());
        argc = (int)boundArgv.size();
        boundArgv.push_back(nullptr);
        argv = boundArgv.data();
    }

    // Long options + shorts derived from the flag registry (P7): cliFlags()
    // is the single source for names, arg kinds, scopes and return vals.
    std::vector<option> longOptsVec;
    std::string optShorts;
    buildScopeOpts(ScopeAll, longOptsVec, optShorts);
    const option* longOpts = longOptsVec.data();

    if (argc >= 2 && std::string(argv[1]) == "list") {
        cli.command = "list";
        // Registry-driven parse (CLI overhaul P3/P4): table + shorts come
        // from cliFlags() scope=List, plus the global --provider flag
        // appended (list --provider[=X] = models-for-X semantics).
        std::vector<option> table;
        std::string shorts;
        buildScopeOpts(ScopeList, table, shorts);
        if (const CliFlag* pf = findFlag(CliFlagId::Provider)) {
            option po{pf->longName, optional_argument, nullptr, pf->val};
            table.insert(table.end() - 1, po);
            shorts += "P::";
        }
        table.insert(table.end() - 1, option{"help", no_argument, nullptr, 'h'});
        shorts += "h";
        std::vector<char*> subArgv;
        subArgv.push_back(argv[0]);
        for (int i = 2; i < argc; ++i) subArgv.push_back(argv[i]);
        subArgv.push_back(nullptr);
        const int subArgc = static_cast<int>(subArgv.size()) - 1;
        optind = 1;
        bool sawBareProvider = false;
        int opt;
        while ((opt = getopt_long(subArgc, subArgv.data(), shorts.c_str(),
                                   table.data(), nullptr)) != -1) {
            if (opt == 'h')
                cli.showHelp = true;
            else if (opt == 'P' && !optarg)
                sawBareProvider = true;
            else if (const CliFlag* fl = findFlagByVal(opt))
                applyFlag(cli, fl->id, optarg);
        }
        // Preserve the old hand-parser semantics: `--models <name>` with a
        // separate token consumes it as the provider name.
        if (sawBareProvider && !cli.listModels && optind < subArgc &&
            subArgv[optind][0] != '-') {
            // `list --provider <name>`: models for that provider (legacy
            // hand-parser semantics; --provider=<name> takes the fast path).
            cli.listProviders = false;
            applyFlag(cli, CliFlagId::Provider, subArgv[optind]);
        } else if (sawBareProvider && !cli.listModels) {
            applyFlag(cli, CliFlagId::Provider, nullptr);
        }
        if (cli.listModels && cli.listModelsProvider.empty() &&
            optind < subArgc && subArgv[optind][0] != '-')
            cli.listModelsProvider = subArgv[optind];
        return cli;
    }
    int opt;
    bool sawProviderFlag = false;
    bool providerFlagHadArg = false;
    bool sawManifestFlag = false;
    bool manifestFlagHadArg = false;
    while ((opt = getopt_long(argc, argv, optShorts.c_str(), longOpts, nullptr)) !=
           -1) {
        switch (opt) {
            // Global
            case 'C':
                cli.configPath = optarg;
                break;
            case 'G':
                cli.manifestDir = optarg;
                break;
            case 'P':
                sawProviderFlag = true;
                if (optarg) {
                    providerFlagHadArg = true;
                    cli.provider = optarg;
                    cli.providerSet = true;
                } else {
                    // `--provider` with no arg: in list context, show providers.
                    // In run context, launch interactive picker.
                    if (cli.command == "list")
                        cli.listProviders = true;
                    else
                        cli.providerPickerRequested = true;
                }
                break;
            case 'M':
                cli.model = optarg;
                cli.modelSet = true;
                break;
            case 'S':
                cli.sandbox = true;
                break;
            case 'R':
                cli.sandbox = true;
                cli.sandboxReadOnly = true;
                break;
            case 'V':
                cli.verbose = true;
                break;
            case 'D':
                cli.debug = true;
                break;
            case 'X':
                cli.iterations = std::stoi(optarg);
                break;
            case 'r':
                cli.resumePicker = true;
                break;
            case 1003:
                cli.raw = true;
                break;
            case 1004:
                cli.toolAnsi = false;
                break;
            case 1005:
                cli.noAnsi = true;
                break;
            case 1002:
                if (std::strcmp(optarg, "legacy") == 0) {
                    std::cerr << "Error: --tui legacy was removed — inkcell is the only TUI "
                                 "backend (use --tui experimental or --tui inkcell)\n";
                    std::exit(1);
                }
                cli.tuiMode = optarg;
                break;
            case 1010:
                cli.sessionName = optarg;
                break;
            case 1011:
                cli.forkFrom = optarg;
                break;
            case 1012:
                cli.showHistory = std::atoi(optarg);
                if (cli.showHistory < 0)
                    cli.showHistory = 0;
                break;
            case 1013:
                cli.sessionBanner = false;
                break;
            case 1020:
                applyFlag(cli, CliFlagId::ListSessions, nullptr);
                break;
            case 'n':
                cli.dryRun = true;
                break;
            case 'h':
                cli.showHelp = true;
                break;

            // Run
            case 'p':
                cli.prompt = optarg;
                break;
            case 'f':
                cli.promptFile = optarg;
                break;
            case 'm':
                sawManifestFlag = true;
                if (optarg) {
                    manifestFlagHadArg = true;
                    cli.manifestPath = optarg;
                    cli.manifestPickerRequested = false;
                } else {
                    // bare -m / --manifest → manager; may be normalized below
                    // if a name follows as a separate argv token.
                    cli.manifestPickerRequested = true;
                }
                break;
            case 1021:
                applyFlag(cli, CliFlagId::ListAgents, nullptr);
                break;
            case 'H':
                cli.harnessPromptPath = optarg;
                break;
            case 'y':
                cli.systemPromptPath = optarg;
                break;
            case 's':
                cli.sessionId = optarg;
                break;
            case 'c':
                cli.continueSession = true;
                break;
            case 'e':
                cli.noSession = true;
                break;
            case 1035:
                cli.ephemeral = true;  // exit when turn finishes — NOT the same as --no-session
                break;
            case 1036:
                // Headless one-shot: stream to stdout, exit on turn end.
                // Keeps session unless combined with --no-session / --ephemeral alone.
                cli.ephemeral = true;
                break;
            case 'E':
                cli.replMode = true;
                break;
            case 1030:
                cli.showThoughts = true;
                break;
            case 1031:
                cli.showThoughts = false;
                break;
            case 1032:
                cli.truncateBodies = true;
                break;
            case 1033:
                cli.truncateBodies = false;
                break;

            case 1040:
                applyFlag(cli, CliFlagId::MaxCost, optarg);
                break;
            case 1041:
                applyFlag(cli, CliFlagId::ContextMode, optarg);
                break;

            // Serve
            case 'o':
                cli.serverHost = optarg;
                break;
            case 'O':
                cli.serverPort = std::stoi(optarg);
                break;
            case 'T':
                cli.serverThreads = std::stoi(optarg);
                break;
            case 'K':
                cli.serverApiKey = optarg;
                break;
            case 'N':
                cli.serverNoCors = true;
                break;

            // List
            case 'L':
                applyFlag(cli, CliFlagId::ListProviders, nullptr);
                break;
            case 'l':
                applyFlag(cli, CliFlagId::ListModels, optarg);
                break;
            case 't':
                applyFlag(cli, CliFlagId::ListTools, nullptr);
                break;

            // Config
            case 'w':
                cli.configShow = true;
                break;
            case 'W':
                cli.configSet = optarg;
                break;
            case 'I':
                cli.configInit = true;
                break;

            default:
                std::cerr << "Try 'leviathan --help'\n";
                exit(1);
        }
    }

    // GNU getopt only consumes optional option args with --opt=value. Space
    // forms (`-m default`, `--provider opencode-go`) leave names at optind.
    // Claim free tokens carefully: BOTH flags may be waiting — do NOT always
    // give the first free token to provider (bug: `-m default --provider X`
    // assigned provider=default, agent=X).
    {
        auto isFlagTok = [](const char* s) { return s && s[0] == '-'; };
        // A free token is a provider only if the factory knows it, or it is a
        // whitespace-free vendor/model route. The old hand list lacked subq
        // et al. and any token with '/' qualified, so a prompt mentioning a
        // path ("read src/x.hpp") was taken as the provider.
        auto looksLikeProvider = [](const std::string& t) {
            if (t.empty() || t.find_first_of(" \t\n") != std::string::npos) return false;
            for (const auto& p : providers::availableProviders())
                if (t == p) return true;
            return t.find('/') != std::string::npos;
        };

        // Gather contiguous free tokens at optind (until a subcommand/flag).
        std::vector<std::string> free;
        int freeStart = optind;
        while (freeStart + static_cast<int>(free.size()) < argc &&
               !isFlagTok(argv[freeStart + static_cast<int>(free.size())])) {
            std::string t = argv[freeStart + static_cast<int>(free.size())];
            if (isSubcommand(t))
                break;
            free.push_back(t);
        }

        int used = 0;
        auto takeAt = [&](size_t idx) -> std::string {
            if (idx >= free.size()) return {};
            std::string v = free[idx];
            free[idx].clear(); // mark consumed
            ++used;
            return v;
        };

        // Prefer matching shapes when both flags need a free arg.
        if (sawManifestFlag && !manifestFlagHadArg) {
            int pick = -1;
            for (size_t i = 0; i < free.size(); ++i) {
                if (free[i].empty()) continue;
                if (!looksLikeProvider(free[i])) { pick = static_cast<int>(i); break; }
            }
            if (pick < 0) {
                for (size_t i = 0; i < free.size(); ++i)
                    if (!free[i].empty()) { pick = static_cast<int>(i); break; }
            }
            if (pick >= 0) {
                cli.manifestPath = takeAt(static_cast<size_t>(pick));
                cli.manifestPickerRequested = false;
            }
        }
        if (sawProviderFlag && !providerFlagHadArg) {
            int pick = -1;
            for (size_t i = 0; i < free.size(); ++i) {
                if (free[i].empty()) continue;
                if (looksLikeProvider(free[i])) { pick = static_cast<int>(i); break; }
            }
            if (pick < 0) {
                for (size_t i = 0; i < free.size(); ++i)
                    if (!free[i].empty()) { pick = static_cast<int>(i); break; }
            }
            if (pick >= 0) {
                cli.provider = takeAt(static_cast<size_t>(pick));
                cli.providerSet = true;
                cli.providerPickerRequested = false;
            }
        }
        // Advance optind past consumed free tokens (preserve order holes).
        int advanced = 0;
        for (size_t i = 0; i < free.size(); ++i) {
            if (free[i].empty())
                ++advanced;
            else
                break; // stop at first unconsumed — left for subcommand/prompt
        }
        // If we consumed non-prefix holes, compact: only safe when all free claimed
        bool allClaimed = true;
        for (const auto& t : free)
            if (!t.empty()) allClaimed = false;
        if (allClaimed)
            optind = freeStart + static_cast<int>(free.size());
        else if (advanced > 0)
            optind = freeStart + advanced;
    }

    // Subcommand (first positional after flags)
    if (optind < argc) {
        std::string cmd = argv[optind];
        if (isSubcommand(cmd)) {
            cli.command = (cmd == "manifests" || cmd == "pkg") ? "manifest" : cmd;
            optind++;
        } else {
            // Unknown command — treat as prompt for backward compat
            // cmd is argv[optind]; join only the args after it, or a quoted
            // one-shot prompt is sent to the model twice.
            cli.prompt = cmd;
            for (int i = optind + 1; i < argc; i++) {
                if (!cli.prompt.empty())
                    cli.prompt += " ";
                cli.prompt += argv[i];
            }
        }
    }

    // `list --provider <name>` → list models for that provider.
    // GNU getopt only consumes optional option args with --provider=name, so
    // `--provider opencode-go` leaves the provider name in argv[optind].
    if (cli.command == "list" && sawProviderFlag && !cli.listModels && !cli.listProviders) {
        if (!providerFlagHadArg && optind < argc && argv[optind][0] != '-') {
            cli.listModels = true;
            cli.listModelsProvider = argv[optind];
        } else {
            cli.listProviders = true;
        }
    }

    // List --models accepts both `--models=provider` and `--models provider`.
    if (cli.command == "list" && cli.listModels && cli.listModelsProvider.empty() &&
        optind < argc) {
        cli.listModelsProvider = argv[optind];
    }

    // Completions subcommand takes shell name
    if (cli.command == "completions" && optind < argc) {
        cli.completionsShell = argv[optind];
    }

    // Manifest package manager: manifest <list|validate|import|export|disable|enable|archive> ...
    if (cli.command == "manifest") {
        if (optind < argc) cli.manifestSubcommand = argv[optind++];
        if (cli.manifestSubcommand.empty()) cli.manifestSubcommand = "list";
        if (optind < argc && std::string(argv[optind]) != "--to" &&
            std::string(argv[optind]) != "--force")
            cli.manifestTarget = argv[optind++];
        while (optind < argc) {
            std::string a = argv[optind++];
            if (a == "--force") cli.manifestFlagForce = true;
            else if (a == "--to" && optind < argc) cli.manifestTargetArg = argv[optind++];
            else if (cli.manifestTargetArg.empty()) cli.manifestTargetArg = a;
        }
    }

    // Voice subcommand: voice <transcribe <file>|speak <text>|status> [opts]
    if (cli.command == "voice") {
        if (optind < argc) cli.voiceSubcommand = argv[optind++];
        if (cli.voiceSubcommand.empty()) cli.voiceSubcommand = "status";
        while (optind < argc) {
            std::string a = argv[optind++];
            auto take = [&](std::string& dst) -> bool {
                if (optind < argc) { dst = argv[optind++]; return true; }
                return false;
            };
            if (a == "--out" || a == "-o") { take(cli.voiceOut); }
            else if (a == "--provider" || a == "-P") { take(cli.voiceProvider); }
            else if (a == "--model" || a == "-m") { take(cli.voiceModel); }
            else if (a == "--voice" || a == "-v") { take(cli.voiceVoice); }
            else {
                if (!cli.voiceTarget.empty()) cli.voiceTarget += " ";
                cli.voiceTarget += a;
            }
        }
    }

    // Help subcommand takes optional command name
    if (cli.command == "help" && optind < argc) {
        cli.helpCommand = argv[optind];
    }

    // config show | init | set <key> <value> (or set key=value)
    if (cli.command == "config" && optind < argc) {
        const std::string sub = argv[optind++];
        if (sub == "show") {
            cli.configShow = true;
        } else if (sub == "init") {
            cli.configInit = true;
        } else if (sub == "set" && optind < argc) {
            cli.configSet = argv[optind++];
            if (cli.configSet.find('=') == std::string::npos && optind < argc)
                cli.configSet += std::string("=") + argv[optind++];
        } else {
            std::cerr << "Usage: leviathan config [show|init|set <key> <value>]\n";
            exit(1);
        }
    }

    // Sessions subcommand: sessions [list|show <id>|rm <id>|export <id> <file>]
    if (cli.command == "sessions") {
        if (optind < argc) {
            std::string sub = argv[optind++];
            if (sub == "list" || sub == "ls") {
                cli.sessionsSubcommand = "list";
            } else if (sub == "show" || sub == "cat") {
                cli.sessionsSubcommand = "show";
                if (optind < argc)
                    cli.sessionsTarget = argv[optind++];
            } else if (sub == "compactions") {
                cli.sessionsSubcommand = "compactions";
                if (optind < argc)
                    cli.sessionsTarget = argv[optind++];
                if (optind < argc && std::string(argv[optind]) == "--full")
                    cli.sessionsTargetArg = argv[optind++];
            } else if (sub == "archive") {
                cli.sessionsSubcommand = "archive";
                if (optind < argc)
                    cli.sessionsTarget = argv[optind++];
            } else if (sub == "restore" || sub == "unarchive") {
                cli.sessionsSubcommand = "restore";
                if (optind < argc)
                    cli.sessionsTarget = argv[optind++];
            } else if (sub == "archived" || sub == "archive-list" || sub == "list-archived") {
                cli.sessionsSubcommand = "archived";
            } else if (sub == "rm" || sub == "remove" || sub == "delete") {
                cli.sessionsSubcommand = "rm";
                if (optind < argc)
                    cli.sessionsTarget = argv[optind++];
            } else if (sub == "export") {
                cli.sessionsSubcommand = "export";
                if (optind < argc)
                    cli.sessionsTarget = argv[optind++];
                if (optind < argc)
                    cli.sessionsTargetArg = argv[optind++];
            } else if (sub == "rename") {
                cli.sessionsSubcommand = "rename";
                if (optind < argc)
                    cli.sessionsTarget = argv[optind++];
                std::string name;
                while (optind < argc) {
                    if (!name.empty()) name += " ";
                    name += argv[optind++];
                }
                cli.sessionsTargetArg = name;
            } else if (sub == "describe" || sub == "description") {
                cli.sessionsSubcommand = "describe";
                if (optind < argc)
                    cli.sessionsTarget = argv[optind++];
                std::string desc;
                while (optind < argc) {
                    if (!desc.empty()) desc += " ";
                    desc += argv[optind++];
                }
                cli.sessionsTargetArg = desc;
            } else if (sub == "fork" || sub == "branch") {
                cli.sessionsSubcommand = "fork";
                if (optind < argc)
                    cli.sessionsTarget = argv[optind++];
                std::string title;
                while (optind < argc) {
                    if (!title.empty()) title += " ";
                    title += argv[optind++];
                }
                cli.sessionsTargetArg = title;
            } else if (sub == "tree") {
                cli.sessionsSubcommand = "tree";
            } else if (!sub.empty() && sub[0] != '-') {
                // Default: `sessions <id>` shows it
                cli.sessionsSubcommand = "show";
                cli.sessionsTarget = sub;
            } else {
                cli.sessionsSubcommand = "list";
            }
        } else {
            cli.sessionsSubcommand = "list";
        }
    }

    // Default command
    if (cli.command.empty())
        cli.command = "run";

    return cli;
}

}  // namespace leviathan::cli
