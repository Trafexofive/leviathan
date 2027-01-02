// =============================================================================
// agent-lib-LEVIATHAN — CLI Runner v3.1
// Thin entry point: parse args, apply config, dispatch to src/cli modules.
// =============================================================================

#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>

#include "src/cli/commands.hpp"
#include "src/cli/login.hpp"
#include "src/cli/options.hpp"
#include "src/cli/run.hpp"
#include "src/cli/serve.hpp"
#include "src/cli/workflow.hpp"
#include "src/utils/legacy_migration.hpp"

using namespace leviathan;
using namespace leviathan::cli;

namespace fs = std::filesystem;

// ═══════════════════════════════════════════════════════════════════════
// Signal handler
// ═══════════════════════════════════════════════════════════════════════
void signalHandler(int sig) {
    if (sig == SIGWINCH)
        return;
    // SIGTERM = external wall (`timeout`, systemd, kill) — not operator Ctrl-C.
    // SIGINT = operator interrupt at process level.
    if (sig == SIGTERM)
        leviathan::requestRunStop(leviathan::RunStopKind::ExternalSignal);
    else
        leviathan::requestRunStop(leviathan::RunStopKind::Operator);
}

// ═══════════════════════════════════════════════════════════════════════
// Command: version
// ═══════════════════════════════════════════════════════════════════════
int main(int argc, char* argv[]) {
    // Child tools that close stdin must surface EPIPE, never kill the harness.
    signal(SIGPIPE, SIG_IGN);
    leviathan::migrateLegacyEnv();
    leviathan::migrateLegacyPaths();
    // Voice subcommand is parsed standalone: its --out/--voice/--model flags
    // are local to the command surface (not global CLI getopt flags).
    if (argc >= 2 && std::string(argv[1]) == "voice") return cmdVoiceRaw(argc, argv);
    // So is workflow: its inputs are key=value words, and its flags are its own.
    if (argc >= 2)
        for (const char* name : {"workflow", "workflows", "wf"})
            if (std::string(argv[1]) == name) return cmdWorkflow(argc, argv);
    if (argc >= 2 && std::string(argv[1]) == "login") return cmdLogin(argc, argv);
    if (argc >= 2 && std::string(argv[1]) == "logout") return cmdLogout(argc, argv);
    signal(SIGINT, signalHandler);
    signal(SIGTERM, signalHandler);  // atexit still runs on default-handled SIGTERM if we catch it
    signal(SIGWINCH, signalHandler);
    // The terminal was closed: leave the way SIGTERM does, which stops the turns
    // and saves the open sessions. Under nohup it stays ignored.
    if (signal(SIGHUP, [](int) { raise(SIGTERM); }) == SIG_IGN) signal(SIGHUP, SIG_IGN);

    try {
        CliConfig cli = parseArgs(argc, argv);

        // Load config file
        if (cli.configPath.empty())
            cli.configPath = defaultConfigPath();
        auto cfg = loadConfigFile(cli.configPath);
        applyConfig(cli, cfg);

        // Dispatch
        if (cli.showHelp)
            return cmdHelp(cli);
        if (cli.command == "version")
            return cmdVersion();
        if (cli.command == "help")
            return cmdHelp(cli);
        if (cli.command == "list")
            return cmdList(cli);
        if (cli.command == "config")
            return cmdConfig(cli);
        if (cli.command == "completions")
            return cmdCompletions(cli);
        if (cli.command == "serve")
            return cmdServe(cli);
        if (cli.command == "sessions")
            return cmdSessions(cli);
        if (cli.command == "manifest")
            return cmdManifest(cli);
        if (cli.command == "voice")
            return cmdVoice(cli);

        // Default: run
        return cmdRun(cli);
    } catch (const std::exception& e) {
        // Operator-locked fail-soft entry path: a missing harness prompt or
        // a torn config file used to terminate() mid-main with a noisy
        // SIGABRT. Pretty-print the exception and exit 2 so operators can
        // see the message and continue without a core dump.
        std::cerr << "\033[31mleviathan:\033[0m " << e.what() << "\n";
        // Only nudge LEVIATHAN_HOME when the error looks path/manifest related —
        // bare std::bad_alloc / stoi noise is not fixed by env vars.
        const std::string msg = e.what();
        const bool pathish =
            msg.find("manifest") != std::string::npos ||
            msg.find("harness") != std::string::npos ||
            msg.find("LEVIATHAN_HOME") != std::string::npos ||
            msg.find("No such file") != std::string::npos ||
            msg.find("not found") != std::string::npos;
        if (pathish) {
            if (const char* hint = std::getenv("LEVIATHAN_HOME"); !hint || !*hint) {
                std::cerr << "  \033[2mhint\033[0m: configure with "
                             "`--manifest-dir /path/to/leviathan` or "
                             "`LEVIATHAN_HOME=/path/to/leviathan`.\n";
            }
        }
        return 2;
    }
}
