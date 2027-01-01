#pragma once
// run subcommand: agent execution (cmdRun). Picker + manifest resolution
// live in provider_picker.hpp / manifest_resolve.hpp (CLI overhaul P5).

#include <iostream>
#include <string>
#include <vector>

#include "src/cli/options.hpp"
#include "src/utils/ansi.hpp"
#include "src/cli/session.hpp"
#include "src/cli/provider_picker.hpp"
#include "src/cli/manifest_resolve.hpp"
#include "src/cli/engine_resolve.hpp"
#include "src/core/agent.hpp"
#include "src/manifest/agent_catalog.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/core/sandbox_launcher.hpp"
#include "src/providers/factory.hpp"
#include "src/sandbox/policy.hpp"
#include "src/ui/app/headless_turn.hpp"
#ifndef LEVIATHAN_NO_TUI
#include "src/ui/app/leviathan_tui_app.hpp"
#endif

namespace leviathan::cli {

// ═══════════════════════════════════════════════════════════════════════
// Command: run (agent execution)
// ═══════════════════════════════════════════════════════════════════════
static int cmdRun(CliConfig& cli) {
    // Stale-binary guard: bare CWD `sessions/` or `state/` dirs are a legacy
    // (pre home-based) artifact, not where this build reads/writes. Warn so an
    // operator isn't confused why sessions "disappear" (the binary is using
    // ~/.leviathan / $LEVIATHAN_HOME).
    {
        std::error_code ec;
        for (const char* d : {"sessions", "state"}) {
            if (fs::is_directory(d, ec)) {
                std::cerr << "\033[33mleviathan:\033[0m stale CWD " << d
                          << "/ dir present (legacy location). Sessions/state "
                             "now live under ~/.leviathan or $LEVIATHAN_HOME. Remove "
                          << d << "/ if unused.\n";
            }
        }
    }

    // Global agent / manifest selection (any-CWD catalog)
    if (!resolveCliManifest(cli))
        return cli.manifestPickerRequested ? 0 : 1;

    // Bare-launch dashboard boot is opt-in via LEVIATHAN_BOOT=hub (QA harness);
    // default named launches boot straight into the agent chat. Capture BEFORE
    // default-agent resolution fills cli.manifestPath.
    const bool bareLaunchIntent = cli.manifestPath.empty() && cli.prompt.empty() &&
                                  [] { const char* e = std::getenv("LEVIATHAN_BOOT"); return e && std::string(e) == "hub"; }();

    // Bare launch: resolve the CONFIGURED default agent manifest
    // (settings session.default_agent, env override) before builtin
    // fallback. Builtin remains the final fallback when unresolvable.
    const bool wantsResumeNow = cli.continueSession || cli.resumePicker ||
                                !cli.sessionId.empty() || !cli.forkFrom.empty();
    if (cli.manifestPath.empty() && !wantsResumeNow && !cli.providerSet &&
        !cli.providerPickerRequested) {
        std::string want;
        if (const char* env = std::getenv("LEVIATHAN_DEFAULT_AGENT"); env && env[0])
            want = env;
        if (want.empty()) {
            std::string sp;
            if (const char* xdg = std::getenv("XDG_CONFIG_HOME"))
                sp = std::string(xdg) + "/leviathan/settings.yml";
            else if (const char* home = std::getenv("HOME"))
                sp = std::string(home) + "/.config/leviathan/settings.yml";
            std::ifstream sf(sp);
            std::string line;
            while (std::getline(sf, line)) {
                const std::string key = "session.default_agent:";
                auto pos = line.find(key);
                if (pos == std::string::npos) continue;
                std::string v = line.substr(pos + key.size());
                auto b = v.find_first_not_of(" \t\"");
                auto e = v.find_last_not_of(" \t\"");
                if (b != std::string::npos) want = v.substr(b, e - b + 1);
                break;
            }
        }
        if (want.empty()) want = "default";
        if (want != "leviathant-builtin-agent") {
            std::string err;
            std::string resolved = catalog::resolveAgent(want, cli.manifestDir, &err);
            if (!resolved.empty())
                cli.manifestPath = resolved;
            else
                std::cerr << "[default-agent] could not resolve '" << want << "': " << err << " — builtin fallback\n";
        }
    }

    // ── Interactive picker ──
    // Three cases trigger the picker (only in non-REPL, no-prompt, no-manifest mode):
    //   1. `--provider` bare → pick provider then model
    //   2. `--provider openrouter` with no --model → pick model for that provider
    //   3. No --provider and no --model → pick provider then model
    bool needPicker = false;
    if (cli.prompt.empty() && cli.promptFile.empty() && !cli.replMode && cli.manifestPath.empty() &&
        !cli.manifestPickerRequested) {
        if (cli.providerPickerRequested)
            needPicker = true;  // bare --provider
        else if (cli.providerSet && !cli.modelSet && cli.model.empty())
            needPicker = true;  // --provider X but no --model
        else if (!cli.providerSet && cli.model.empty())
            needPicker = true;  // nothing specified at all
    }

    if (needPicker) {
        std::string pickedProvider, pickedModel;
        // If provider already chosen, skip provider step and go straight to models.
        if (cli.providerSet && !cli.provider.empty())
            pickedProvider = cli.provider;
        if (interactivePicker(pickedProvider, pickedModel)) {
            cli.provider = pickedProvider;
            cli.providerSet = true;
            if (!pickedModel.empty()) {
                cli.model = pickedModel;
                cli.modelSet = true;
            }
        } else {
            return 0;
        }
    }

    // Load prompt from file if specified
    if (cli.prompt.empty() && !cli.promptFile.empty()) {
        std::ifstream f(cli.promptFile);
        if (!f.good()) {
            std::cerr << "Error: cannot read " << cli.promptFile << "\n";
            return 1;
        }
        std::ostringstream ss;
        ss << f.rdbuf();
        cli.prompt = ss.str();
    }

    // Resuming should restore the runtime surface before agent construction.
    std::string activeSessionId;
    std::string forkedFrom;  // set when --fork was used, shown in banner
    bool didResume = false;  // true when -c/-r/--session/--fork resolved an existing session

    // Contradictory flags must be loud, not silently fresh.
    if (cli.noSession &&
        (cli.resumePicker || cli.continueSession || !cli.sessionId.empty() ||
         !cli.forkFrom.empty())) {
        std::cerr << "Error: --no-session cannot be combined with -c/-r/--session/--fork\n";
        return 1;
    }

    // --fork <id>: copy an existing session and continue under a fresh id.
    // Must run before the resume block so it sets cli.sessionId correctly.
    if (!cli.forkFrom.empty() && !cli.noSession) {
        session::SessionManager sm;
        if (!sm.exists(cli.forkFrom)) {
            std::cerr << "Error: --fork target session not found: " << cli.forkFrom << "\n";
            return 1;
        }
        // Deep-copy including ui_timeline (session audit S0.4).
        std::string newId = session::mintSessionId();
        Session fork = session::forkSession(sm, cli.forkFrom, newId, cli.sessionName);
        forkedFrom = cli.forkFrom;
        cli.sessionId = newId;
        cli.forkFrom.clear();
        didResume = true;  // fork is a form of resume (copied history)
        // Process-wide single id — inkcell + atexit flush see the fork.
        session::activeSession().set(newId, cli.noSession);
    }

    if (!cli.noSession && (cli.resumePicker || cli.continueSession || !cli.sessionId.empty())) {
        const bool explicitId = !cli.sessionId.empty() && !cli.continueSession && !cli.resumePicker;
        std::string resolved = resolveSessionId(cli, false);
        if (explicitId && (resolved.empty() || !session::SessionManager().exists(resolved))) {
            std::cerr << "Error: --session target not found: " << cli.sessionId << "\n";
            return 1;
        }
        // If the user cancelled -r, the picker returns "". Exit cleanly
        // instead of dropping them into a fresh session.
        if (cli.resumePicker && resolved.empty()) {
            std::cerr << "\033[2m[session] Resume cancelled.\033[0m\n";
            return 0;
        }
        // Only restore metadata if we're truly loading an existing session.
        // resolveSessionId may mint a brand-new id when nothing exists yet.
        session::SessionManager sm;
        bool existed = !resolved.empty() && sm.exists(resolved);
        if (existed) {
            applySessionMetadata(cli, resolved);
            activeSessionId = resolved;
            cli.sessionId = resolved;
            didResume = true;
        } else {
            // No prior session — the resume flags were ignored. Stay with a
            // fresh id (already set by resolveSessionId's default branch).
            activeSessionId = resolved;
            cli.sessionId = resolved;
        }
        // Single process-wide id for inkcell + atexit/SIGINT flush (F1/F19).
        if (!resolved.empty())
            session::activeSession().set(resolved, cli.noSession);
        cli.resumePicker = false;
        cli.continueSession = false;

        // Resume banner — printed once, after metadata is restored.
        if (cli.sessionBanner) {
            const char* kindStr = forkedFrom.empty() ? "Resuming" : "Forked";
            printResumeBanner(activeSessionId, kindStr, 0, forkedFrom);
        }
    }

    // Dry run: validate and exit
    if (cli.dryRun) {
        std::cout << "[dry-run] Validating configuration...\n";

        AgentConfig dryCfg;
        dryCfg.provider = cli.provider;
        dryCfg.model = cli.model;
        dryCfg.harnessPath = cli.harnessPromptPath;
        dryCfg.systemPromptPath = cli.systemPromptPath;
        dryCfg.personaPath = "manifests/persona/default.md";

        if (!cli.manifestPath.empty()) {
            std::ifstream mf(cli.manifestPath);
            if (!mf.good()) {
                std::cerr << "  ✗ Manifest not found: " << cli.manifestPath << "\n";
                return 1;
            }
            dryCfg = ManifestLoader::loadAgentConfig(cli.manifestPath);
            ManifestLoader::loadEnv(cli.manifestPath, dryCfg);
            catalog::fixDefaultPromptPaths(dryCfg, cli.manifestDir);
            {
                auto choice = resolveEngine(cli, true, didResume,
                                            dryCfg.provider, dryCfg.model);
                dryCfg.provider = choice.provider;
                dryCfg.model = choice.model;
            }
            if (!cli.harnessPromptPath.empty()) {
                std::string herr;
                std::string hp =
                    catalog::resolveHarnessPath(cli.harnessPromptPath, cli.manifestDir, &herr);
                if (hp.empty()) {
                    std::cerr << "  ✗ " << herr << "\n";
                    return 1;
                }
                dryCfg.harnessPath = hp;
            }
        } else {
            if (dryCfg.harnessPath.empty())
                dryCfg.harnessPath = "manifests/harness/default.md";
            if (!cli.harnessPromptPath.empty()) {
                std::string herr;
                std::string hp =
                    catalog::resolveHarnessPath(cli.harnessPromptPath, cli.manifestDir, &herr);
                if (hp.empty()) {
                    std::cerr << "  ✗ " << herr << "\n";
                    return 1;
                }
                dryCfg.harnessPath = hp;
            }
            if (dryCfg.systemPromptPath.empty())
                dryCfg.systemPromptPath = "manifests/system/default.md";
            catalog::fixDefaultPromptPaths(dryCfg, cli.manifestDir);
        }

        std::cout << "  provider: " << dryCfg.provider << "\n";
        std::cout << "  model:    " << dryCfg.model << "\n";

        auto provider = providers::createProvider(dryCfg.provider, dryCfg.model);
        if (!provider) {
            std::cerr << "  ✗ Invalid provider: " << dryCfg.provider << "\n";
            return 1;
        }
        std::cout << "  ✓ Provider resolved\n";

        auto requireFile = [](const std::string& label, const std::string& path) -> bool {
            if (path.empty())
                return true;
            std::ifstream f(path);
            if (!f.good()) {
                std::cerr << "  ✗ " << label << " not found: " << path << "\n";
                return false;
            }
            std::cout << "  ✓ " << label << ": " << path << "\n";
            return true;
        };
        if (!requireFile("Harness prompt", dryCfg.harnessPath) ||
            !requireFile("System prompt", dryCfg.systemPromptPath) ||
            !requireFile("Persona prompt", dryCfg.personaPath))
            return 1;
        // Optional operator context — warn only if declared but missing.
        if (!dryCfg.userPath.empty()) {
            std::ifstream uf(dryCfg.userPath);
            if (uf.good())
                std::cout << "  ✓ User context: " << dryCfg.userPath << "\n";
            else
                std::cerr << "  ⚠ User context missing: " << dryCfg.userPath << "\n";
        }

        if (!cli.manifestPath.empty()) {
            std::cout << "  ✓ Manifest: " << cli.manifestPath << "\n";
        }

        if (dryCfg.sandboxMode == "chroot")
            std::cout << "  ⚠ sandbox.chroot is policy-only (no chroot jail implemented yet)\n";
        std::cout << "  sandbox:  ";
        if (cli.sandbox || dryCfg.sandboxConfigured) {
            std::cout << (cli.sandboxReadOnly || dryCfg.sandboxReadonly ? "read-only" : "on")
                      << " mode=" << dryCfg.sandboxMode
                      << " binds=" << dryCfg.sandboxBinds.size()
                      << " files=" << dryCfg.sandboxFiles.size();
        } else {
            std::cout << "off";
        }
        std::cout << "\n";
        std::cout << "  ✓ Configuration valid. Use without --dry-run to execute.\n";
        return 0;
    }

    // ── Create agent ──
    AgentConfig acfg;
    ansi::colorEnabled() = true;

    // Resume without -m: if applySessionMetadata resolved a manifest via
    // agent_name, cli.manifestPath is set. If it only set sessionAgentName,
    // resolve once more here before falling through to builtin.
    if (cli.manifestPath.empty() && didResume && !cli.sessionAgentName.empty() &&
        cli.sessionAgentName != "leviathant-builtin-agent" &&
        cli.sessionAgentName != "leviathan") {
        std::string err;
        std::string resolved =
            catalog::resolveAgent(cli.sessionAgentName, cli.manifestDir, &err);
        if (!resolved.empty())
            cli.manifestPath = resolved;
        else
            std::cerr << "[resume] could not resolve agent '" << cli.sessionAgentName
                      << "': " << err << "\n";
    }

    if (!cli.manifestPath.empty()) {
        acfg = ManifestLoader::loadAgentConfig(cli.manifestPath);
        ManifestLoader::loadEnv(cli.manifestPath, acfg);
        catalog::fixDefaultPromptPaths(acfg, cli.manifestDir);
        // Cognitive engine priority:
        //   1) explicit CLI --provider / --model
        //   2) session file (last live engine, including /model switches)
        //   3) agent.yml cognitive_engine (keep acfg as loaded)
        //   4) config file / hardcoded — already in cli.* but must NOT beat (3)
        // Bug: didResume + cli.provider from ~/.config (opencode-go) used to
        // overwrite agent.yml free model → RegionError 403 on every -c.
        {
            auto choice = resolveEngine(cli, true, didResume,
                                        acfg.provider, acfg.model);
            acfg.provider = choice.provider;
            acfg.model = choice.model;
        }
        if (!cli.harnessPromptPath.empty()) {
            std::string herr;
            std::string hp =
                catalog::resolveHarnessPath(cli.harnessPromptPath, cli.manifestDir, &herr);
            if (hp.empty()) {
                std::cerr << "Error: " << herr << "\n";
                return 1;
            }
            acfg.harnessPath = hp;
        }

        if (acfg.sandboxMode == "docker" && !fs::exists("/.dockerenv")) {
            // Live binds come from sandbox.bind / sandbox.files on AgentConfig.
            // import.files stays prompt-only and is intentionally not mounted.
            return sandbox::launchDocker(cli.manifestPath, acfg, acfg.sandboxFiles);
        }
    } else {
        // Last-ditch resume identity: session named a real agent but path resolve
        // failed — keep the name so the header is honest, still builtin surface.
        acfg.name = !cli.sessionAgentName.empty() ? cli.sessionAgentName
                                                  : "leviathant-builtin-agent";
        if (didResume && acfg.name != "leviathant-builtin-agent") {
            std::cerr << "[resume] warning: could not resolve manifest for agent '"
                      << acfg.name << "' — running builtin surface with session history\n";
        } else if (!didResume) {
            acfg.name = "leviathant-builtin-agent";
        }
        // Builtin surface: session engine > config/cli defaults (resolver).
        {
            auto choice = resolveEngine(cli, false, didResume, "", "");
            acfg.provider = choice.provider;
            acfg.model = choice.model;
        }
        if (!cli.harnessPromptPath.empty()) {
            std::string herr;
            std::string hp =
                catalog::resolveHarnessPath(cli.harnessPromptPath, cli.manifestDir, &herr);
            if (hp.empty()) {
                std::cerr << "Error: " << herr << "\n";
                return 1;
            }
            acfg.harnessPath = hp;
        } else {
            acfg.harnessPath = "manifests/harness/default.md";
        }
        if (!cli.systemPromptPath.empty()) {
            acfg.systemPromptPath = cli.systemPromptPath;
        } else {
            acfg.systemPromptPath = "manifests/system/default.md";
        }
        acfg.personaPath = "manifests/persona/default.md";
        catalog::fixDefaultPromptPaths(acfg, cli.manifestDir);
    }

    // Note: inkcell already normalized to experimental above.
    if (cli.tuiMode == "legacy") {
        std::cerr << "Error: --tui legacy was removed — inkcell is the only TUI backend "
                     "(use --tui experimental or --tui inkcell)\n";
        return 1;
    }
    if (cli.tuiMode != "experimental") {
        std::cerr << "Error: unknown TUI backend '" << cli.tuiMode
                  << "' (expected experimental|inkcell)\n";
        return 1;
    }

#ifdef LEVIATHAN_NO_TUI
    if (!cli.ephemeral || cli.prompt.empty()) {
        std::cerr << "Error: this build has no terminal interface (inkcell was missing when it was built).\n"
                     "Use: leviathan run --ephemeral -p \"your prompt\", or leviathan serve.\n";
        return 1;
    }
#endif

    auto provider = providers::createProvider(acfg.provider, acfg.model);
    if (!provider) {
        std::cerr << "Error: unknown provider '" << acfg.provider << "'\n";
        std::cerr << "Run 'leviathan list --providers' to see available providers.\n";
        return 1;
    }
    if (cli.modelSet && !validateExplicitModel(acfg.provider, acfg.model, provider))
        return 1;

    // TUI stderr is not a side channel; provider retry logs corrupt alternate-screen rendering.
    provider->setQuietLogs(true);

    Agent agent(acfg, provider);
    if (cli.iterations > 0)
        agent.setIterationCap(cli.iterations);
    if (!cli.contextMode.empty()) {
        if (cli.contextMode != "append" && cli.contextMode != "rewrite") {
            std::cerr << "Error: --context-mode wants append or rewrite, got '" << cli.contextMode << "'\n";
            return 1;
        }
        agent.setContextRewrite(cli.contextMode == "rewrite");
    }
    if (cli.maxCostUsd > 0.0) {
        acfg.maxCostUsd = cli.maxCostUsd;
        agent.setMaxCostUsd(cli.maxCostUsd);
    }
    // Manifest runtime.{no_session,ephemeral} OR with CLI flags (orthogonal).
    if (acfg.defaultNoSession)
        cli.noSession = true;
    if (acfg.defaultEphemeral)
        cli.ephemeral = true;

    // Manifest catalog semantics: ./manifests is a lookup catalog, not an
    // implicit capability surface. Capabilities are loaded only from the active
    // manifest's explicit import: block. This prevents unrelated catalog agents
    // (e.g. orchestrator) from appearing as sub-agents of assistant.
    std::vector<ToolSchema> allSchemas;
    std::string workflowXml;

    if (!cli.manifestPath.empty()) {
        ManifestLoader::loadFeeds(cli.manifestPath, agent);
        ManifestLoader::loadRelics(cli.manifestPath, agent);
        auto schemas = ManifestLoader::loadTools(cli.manifestPath, agent);
        allSchemas.insert(allSchemas.end(), schemas.begin(), schemas.end());
        ManifestLoader::loadSubAgents(cli.manifestPath, agent, acfg.provider);
        workflowXml += ManifestLoader::loadWorkflows(cli.manifestPath);
    } else {
        // No manifest → grant the standard built-in tool set so bare `run`
        // has a working surface. Without this, <action_available> renders
        // empty and every <action type="tool"> fails with "not imported by
        // active manifest". Feeds/relics/persona/harness stay manifest-only.
        auto schemas = ManifestLoader::loadBuiltinTools(agent);
        allSchemas.insert(allSchemas.end(), schemas.begin(), schemas.end());
    }

    const auto& rc = acfg.promptBuilding.runtimeCapabilities;
    std::string schemaXml = ManifestLoader::toolSchemasToXml(allSchemas, 8, rc.inputSchemas,
                                                             rc.returnSchemas, rc.usageExamples);
    if (!schemaXml.empty())
        agent.setEnv("__TOOL_SCHEMAS__", schemaXml);
    if (!workflowXml.empty())
        agent.setEnv("__WORKFLOW_XML__", workflowXml);
    if (!cli.manifestPath.empty()) {
        std::string skillsXml = ManifestLoader::loadSkillsXml(cli.manifestPath);
        if (!skillsXml.empty())
            agent.setEnv("__SKILLS_XML__", skillsXml);
        std::string modsXml = ManifestLoader::loadPromptModulesXml(cli.manifestPath);
        if (!modsXml.empty())
            agent.setEnv("__PROMPT_MODULES_XML__", modsXml);
    }

    if (cli.debug)
        agent.setEnv("__DEBUG_MODE__", "true");
    agent.setEnv("__TOOL_ANSI__", cli.toolAnsi ? "true" : "false");
    if (cli.raw)
        agent.setRaw(true);
    if (cli.noAnsi)
        cli.toolAnsi = false;  // --no-ansi implies no ANSI in tool results too
    if (cli.verbose)
        agent.setVerbose(true);
    // Manifest runtime.dev_mode (or DEV_MODE) — auto full iteration dumps.
    // Also honor env LEVIATHAN_DEV_MODE=1 for lazy live tests without editing YAML.
    if (acfg.devMode || (std::getenv("LEVIATHAN_DEV_MODE") &&
                         std::string(std::getenv("LEVIATHAN_DEV_MODE")) != "0" &&
                         std::string(std::getenv("LEVIATHAN_DEV_MODE")) != "false")) {
        agent.setDevMode(true);
        if (!cli.raw)
            std::cerr << "[dev_mode] iteration dumps → ~/.leviathan/dev/<session>/ + CWD copies\n";
    }

    // Sandbox — manifest sandbox: is source of truth; CLI --sandbox/--sandbox-ro
    // forces enable (and optional global RO) on top.
    {
        std::string cwd = fs::current_path().string();

        // Expand sandbox.files → binds and materialize process-mode symlinks
        // so bound paths are live CRUD surfaces that reflect on the host.
        if (acfg.sandboxConfigured || !acfg.sandboxBinds.empty() || !acfg.sandboxFiles.empty()) {
            sandbox::expandFilesToBinds(acfg);
            fs::path base =
                acfg.manifestDir.empty() ? fs::current_path() : fs::path(acfg.manifestDir);
            sandbox::resolveBindHosts(acfg, base);
            if (acfg.sandboxMode == "process" || acfg.sandboxMode.empty()) {
                auto mat = sandbox::materializeProcessBinds(acfg, fs::current_path());
                if (!cli.raw) {
                    for (const auto& w : mat.warnings)
                        std::cerr << "[sandbox] warn: " << w << "\n";
                    if (!mat.created.empty())
                        std::cerr << "[sandbox] binds: " << mat.created.size()
                                  << " symlink(s) materialized\n";
                }
            }
        }

        sandbox::SandboxPolicy policy = sandbox::makePolicyFromConfig(acfg, cwd);
        // allowed_paths from manifest are often relative to the agent module;
        // resolve them against manifestDir so "./" means the agent dir.
        if (!acfg.manifestDir.empty()) {
            for (auto& p : policy.allowedPaths) {
                fs::path hp(p);
                if (hp.is_relative())
                    p = (fs::path(acfg.manifestDir) / hp).lexically_normal().string();
            }
            policy.binds = acfg.sandboxBinds;
        }
        policy = sandbox::mergeCliSandbox(policy, cli.sandbox, cli.sandboxReadOnly, cwd);
        if (policy.enabled) {
            agent.setSandboxPolicy(policy);
            if (!cli.raw) {
                if (acfg.sandboxMode == "chroot")
                    std::cerr << "[sandbox] WARNING: chroot mode is policy-only (no OS jail implemented)\n";
                std::cerr << "[sandbox] " << (policy.readOnly ? "read-only" : "enabled")
                          << " mode=" << acfg.sandboxMode << " workspace=" << cwd;
                if (!policy.binds.empty())
                    std::cerr << " binds=" << policy.binds.size();
                if (!policy.allowedCommands.empty())
                    std::cerr << " cmds=" << policy.allowedCommands.size();
                std::cerr << "\n";
            }
        }
    }

    // ── One-shot mode ──
    if (!cli.prompt.empty() && !cli.replMode) {
        std::string promptSessionId =
            cli.noSession
                ? ""
                : (activeSessionId.empty() ? resolveSessionId(cli, false) : activeSessionId);
        // Vet-fix: bare launch with no `--resume/--continue/--session`
        // and no recorded session id stays entirely empty — no
        // auto-mint, no metadata file. The Sessions hub will only see
        // previously-persisted real sessions on disk.
        // Exception: an explicit --name is operator intent to keep the
        // session — mint + persist it so named launches always land on
        // disk (test sessions stay findable in the Sessions list).
        if (promptSessionId.empty() && !cli.noSession && !cli.sessionName.empty()) {
            promptSessionId = session::mintSessionId();
            session::activeSession().set(promptSessionId, false);
        }
        if (!cli.noSession && !promptSessionId.empty())
            persistSessionMetadata(promptSessionId, cli, acfg);

        // --ephemeral -p → headless: no TUI, stream rendered blocks to stdout.
        //   --raw → raw model token stream. --no-ansi → strip escapes.
        if (cli.ephemeral) {
            const int rc =
                ui::runHeadlessOneShot(agent, cli.prompt, cli.raw, cli.noAnsi, promptSessionId);
            // A turn that ended without an answer (provider error, empty
            // stream, stall, iteration cap, cancel) must not look like success
            // to scripts and eval harnesses.
            if (rc == 0 && !agent.lastTurnFailure().empty()) {
                std::cerr << "leviathan: no final answer — " << agent.lastTurnFailure() << "\n";
                return 3;
            }
            return rc;
        }

#ifndef LEVIATHAN_NO_TUI
        // Native inkcell App (experimental; inkcell alias already normalized).
        // -p without --ephemeral seeds the interactive REPL.
        if (cli.tuiMode == "experimental") {
            ui::InkcellAppConfig icfg;
            icfg.agentName = acfg.name;
            icfg.provider = acfg.provider;
            icfg.model = acfg.model;
            icfg.manifestPath = cli.manifestPath;
            icfg.manifestDir = cli.manifestDir;
            icfg.harnessPath = acfg.harnessPath;
            icfg.systemPromptPath = acfg.systemPromptPath;
            icfg.personaPath = acfg.personaPath;
            icfg.sessionId = promptSessionId;
            icfg.bareLaunch = bareLaunchIntent;
            icfg.toolCount = static_cast<int>(allSchemas.size());
            icfg.feedCount = static_cast<int>(agent.feedNames().size());
            icfg.relicCount = static_cast<int>(agent.relicNames().size());
            icfg.subAgentCount = static_cast<int>(agent.subAgentNames().size());
            icfg.noSession = cli.noSession;
            icfg.ephemeral = cli.ephemeral;  // exit-on-done only
            icfg.showThoughts = cli.showThoughts;
            icfg.truncateBodies = cli.truncateBodies;
            icfg.initialPrompt = cli.prompt;
            return ui::runInkcellRepl(icfg, agent, promptSessionId, cli.noSession);
        }

#endif
        // Unreachable: experimental is the only backend (validated above).
        return 1;
    }

#ifndef LEVIATHAN_NO_TUI
    // ── Interactive inkcell app (product surface) ──
    // Default for --tui experimental|inkcell and for bare `leviathan`
    // (no prompt, no manifest). Dashboard when no -m; agent scene with -m.
    if (cli.tuiMode == "experimental" ||
        (cli.prompt.empty() && cli.manifestPath.empty())) {
        std::string experimentalSessionId =
            cli.noSession
                ? ""
                : (activeSessionId.empty() ? resolveSessionId(cli, false) : activeSessionId);
        // Explicit --name = intent to keep: mint so the named session lands
        // on disk and stays findable in the Sessions list.
        if (experimentalSessionId.empty() && !cli.noSession && !cli.sessionName.empty()) {
            experimentalSessionId = session::mintSessionId();
            session::activeSession().set(experimentalSessionId, false);
        }
        if (!cli.noSession && !experimentalSessionId.empty())
            persistSessionMetadata(experimentalSessionId, cli, acfg);
        ui::InkcellAppConfig icfg;
        icfg.agentName = acfg.name;
        icfg.provider = acfg.provider;
        icfg.model = acfg.model;
        icfg.manifestPath = cli.manifestPath;
        icfg.manifestDir = cli.manifestDir;
        icfg.startAtManifests = cli.manifestPickerRequested;
        icfg.bareLaunch = bareLaunchIntent;
        icfg.harnessPath = acfg.harnessPath;
        icfg.systemPromptPath = acfg.systemPromptPath;
        icfg.personaPath = acfg.personaPath;
        icfg.sessionId = experimentalSessionId;
        icfg.toolCount = static_cast<int>(allSchemas.size());
        icfg.feedCount = static_cast<int>(agent.feedNames().size());
        icfg.relicCount = static_cast<int>(agent.relicNames().size());
        icfg.subAgentCount = static_cast<int>(agent.subAgentNames().size());
        icfg.noSession = cli.noSession;
        icfg.ephemeral = cli.ephemeral;
        icfg.showThoughts = cli.showThoughts;
        icfg.truncateBodies = cli.truncateBodies;
        return ui::runInkcellRepl(icfg, agent, experimentalSessionId, cli.noSession);
    }

#endif
    // Unreachable: inkcell is the only backend; legacy was removed.
    return 1;
}

// ═══════════════════════════════════════════════════════════════════════
// main
// ═══════════════════════════════════════════════════════════════════════

}  // namespace leviathan::cli
