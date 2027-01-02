#pragma once
// CLI types — extracted from options.hpp (CLI overhaul P1).
// Behavior-neutral move; field grouping lands with the P3 registry.

#include <optional>
#include <string>

namespace leviathan::cli {

struct CliConfig {
    // Subcommand
    std::string command;  // "run", "serve", "list", "config", "completions", "version", "help"

    // Provider
    std::string provider = "openai-codex";
    std::string model;  // empty → provider's defaultModel is used
    bool providerSet = false;   // explicit CLI --provider
    bool modelSet = false;      // explicit CLI --model
    // Set by applySessionMetadata when session file carried engine fields.
    // Distinguishes session restore from config-file defaults (config must NOT
    // beat agent.yml or session on -c).
    bool providerFromSession = false;
    bool modelFromSession = false;
    bool providerPickerRequested = false;  // --provider with no arg, no model

    // Run mode
    std::string prompt;
    std::string promptFile;
    std::string manifestPath;
    std::string manifestDir;
    // Filled by applySessionMetadata on resume — agent name from the session
    // file when manifest_path was missing (used for resolve + banner).
    std::string sessionAgentName;
    bool manifestPickerRequested = false;  // bare -m / --manifest → manager
    bool listAgents = false;               // list --agents
    bool listManifests = false;            // list --manifests (all kinds + origin)
    std::string listKind;                  // list --kind <kind> filter
    int iterations = 0;
    std::string contextMode;  // --context-mode append|rewrite ("" = manifest)
    double maxCostUsd = 0.0;  // --max-cost <usd> (0 = unlimited)
    std::string sessionId;
    bool continueSession = false;
    bool resumePicker = false;
    std::string systemPromptPath;
    std::string harnessPromptPath;
    std::string personaPath;
    // Session + lifecycle flags are ORTHOGONAL and stackable:
    //   --no-session  → do not load/save a session record
    //   --ephemeral   → exit when the current agent turn finishes
    //   -p / --prompt → seed/run this prompt (does not imply either above)
    bool noSession = false;
    bool ephemeral = false;
    // Chat render modifiers (orthogonal to -p / session / lifecycle).
    std::optional<bool> showThoughts;    // --thoughts, --no-thoughts; unset: the setting
    std::optional<bool> truncateBodies;  // --truncate, --no-truncate; unset: the setting
    bool raw = false;
    bool toolAnsi = true;
    bool noAnsi = false;  // --no-ansi: strip escapes from headless output (implies --no-tool-ansi)
    bool replMode = false;
    std::string tuiMode;  // experimental (alias: inkcell); default: experimental (LEVIATHAN_TUI / config)
    std::string sessionName;    // --name <name>: human-readable session label
    std::string forkFrom;       // --fork <id>: copy an existing session and continue
    int showHistory = -1;       // --show-history N: render last N records on startup.
                                //   -1 (default) = auto: 5 on resume, 0 otherwise.
                                //    0 disables; positive overrides.
    bool sessionBanner = true;  // print resume banner (suppress with --quiet-session)

    // Debug
    bool debug = false;
    bool verbose = false;

    // Sandbox
    bool sandbox = false;
    bool sandboxReadOnly = false;

    // Server
    std::string serverHost = "0.0.0.0";
    int serverPort = 8080;
    int serverThreads = 4;
    std::string serverApiKey;
    bool serverNoCors = false;

    // Config
    std::string configPath;
    bool configShow = false;
    std::string configSet;
    bool configInit = false;

    // List
    bool listProviders = false;
    bool listModels = false;
    std::string listModelsProvider;
    bool listTools = false;
    bool listSessionsFlag = false;  // list --sessions

    // Completions
    std::string completionsShell;

    // Sessions subcommand
    std::string sessionsSubcommand;  // "list" | "show" | "rm" | "export" | ""
    std::string sessionsTarget;      // session id (or file path for export/import)
    std::string sessionsTargetArg;   // extra arg (e.g. export file path)
    // Manifest package management subcommand
    std::string manifestSubcommand;  // list | validate | import | export | disable | enable | archive
    std::string manifestTarget;      // manifest name/path or import source
    std::string manifestTargetArg;   // destination / target root
    bool manifestFlagForce = false;  // --force/--to parsed below
    // Voice subcommand (STT/TTS abstraction)
    std::string voiceSubcommand;  // transcribe | speak | status
    std::string voiceTarget;      // audio path or text
    std::string voiceOut;         // optional output file for speak
    std::string voiceProvider, voiceModel, voiceVoice;

    // Dry run
    bool dryRun = false;

    // Help
    bool showHelp = false;
    std::string helpCommand;
};

}  // namespace leviathan::cli
