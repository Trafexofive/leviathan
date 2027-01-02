#pragma once
// Non-run CLI commands: version, help, list, sessions, config, completions.

#include <cctype>
#include <iostream>
#include <string>
#include <vector>

#include "src/cli/options.hpp"
#include "src/cli/session.hpp"
#include "src/manifest/agent_catalog.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/voice/voice.hpp"
#include "src/providers/factory.hpp"
#include "src/session/manager.hpp"
#include "src/session/controller.hpp"
#include "src/economy/compaction.hpp"
#include <filesystem>
#include <fstream>
#include <optional>
#include "build/build_stamp.hpp"

namespace leviathan::cli {

static int cmdVersion() {
    std::cout << "leviathan v" << VERSION << "\n"
              << "  Build: " << __DATE__ << " " << __TIME__ << "\n"
#ifdef LEVIATHAN_BUILD_STAMP
              << "  Commit: " << LEVIATHAN_BUILD_STAMP << "\n"
#endif
              << "  Standard: C++17\n"
              << "  Protocol: LEVIATHAN Agent Protocol v3\n";
    return 0;
}

// ═══════════════════════════════════════════════════════════════════════
// Command: help
// ═══════════════════════════════════════════════════════════════════════
static int cmdHelp(const CliConfig& cli) {
    if (cli.helpCommand.empty()) {
        printHelpGeneral();
    } else if (cli.helpCommand == "run") {
        printHelpRun();
    } else if (cli.helpCommand == "serve") {
        printHelpServe();
    } else if (cli.helpCommand == "list") {
        printHelpList();
    } else if (cli.helpCommand == "config") {
        printHelpConfig();
    } else {
        std::cout << "Unknown command: " << cli.helpCommand << "\n";
        printHelpGeneral();
    }
    return 0;
}

// ═══════════════════════════════════════════════════════════════════════
// Command: sessions
// ═══════════════════════════════════════════════════════════════════════

// ═══════════════════════════════════════════════════════════════════════
// Command: list
// ═══════════════════════════════════════════════════════════════════════
static int cmdList(const CliConfig& cli);
static int cmdSessions(const CliConfig& cli);
static int cmdManifest(const CliConfig& cli);
static int cmdVoice(const CliConfig& cli);
static int cmdVoiceRaw(int argc, char** argv);

static int cmdList(const CliConfig& cli) {
    if (cli.listProviders) {
        std::cout << "Available providers:\n\n";
        // Pull from the factory so the list stays in sync with availableProviders().
        static const std::vector<std::pair<std::string, std::string>> providerInfo = {
            {"deepseek", "DeepSeek API        (DEEPSEEK_API_KEY)"},
            {"openrouter", "OpenRouter          (OPENROUTER_API_KEY)"},
            {"xai", "xAI / Grok         (XAI_API_KEY, XAI_AUTH_TOKEN, or ~/.grok/auth.json)"},
            {"openai-codex", "OpenAI Codex        (OPENAI_API_KEY or ~/.codex/auth.json)"},
            {"groq", "Groq                (GROQ_API_KEY)"},
            {"zen", "OpenCode Zen        (free tier)"},
            {"opencode-go", "OpenCode Go         (OPENCODE_API_KEY, $10/mo)"},
            {"opencode", "OpenCode (alias→zen)"},
            {"together", "Together AI         (TOGETHER_API_KEY)"},
            {"fireworks", "Fireworks AI        (FIREWORKS_API_KEY)"},
            {"sambanova", "SambaNova"},
            {"cerebras", "Cerebras"},
            {"hyperbolic", "Hyperbolic"},
            {"llm7", "LLM7"},
            {"nvidia", "NVIDIA"},
            {"ollama", "Ollama (local, http://localhost:11434)"},
            {"llamacpp", "llama.cpp (local, http://localhost:8080)"},
            {"subq", "SubQ Savant 4M / Snap (SUBQ_API_KEY)"},
            {"anthropic", "Anthropic Claude    (pi OAuth subscription or ANTHROPIC_API_KEY)"},
            {"claude", "Claude (alias→anthropic)"},
            {"gemini", "Google Gemini AI Studio (GEMINI_API_KEY; daily quota)"},
            {"google", "Google (alias→gemini)"},
        };
        // Only show providers the factory actually knows about.
        auto avail = providers::availableProviders();
        for (const auto& [name, desc] : providerInfo) {
            if (std::find(avail.begin(), avail.end(), name) != avail.end()) {
                std::cout << "  " << name;
                for (size_t i = name.size(); i < 14; ++i)
                    std::cout << ' ';
                std::cout << desc << "\n";
            }
        }
        return 0;
    }

    if (cli.listModels) {
        auto formatContextWindow = [](int tokens) -> std::string {
            if (tokens <= 0)
                return "0";
            if (tokens >= 1000000)
                return std::to_string(tokens / 1000000) + "M";
            return std::to_string(tokens / 1000) + "K";
        };

        auto printModels = [&](const std::string& p) -> bool {
            auto provider = providers::createProvider(p, "");
            if (!provider) {
                std::cerr << "Unknown provider: " << p << "\n";
                return false;
            }

            auto models = provider->listModels();
            if (p == "openrouter") {
                std::vector<ILlmProvider::ModelInfo> freeOnly;
                for (auto& m : models)
                    if (m.isFree)
                        freeOnly.push_back(m);
                models = std::move(freeOnly);
            }

            std::cout << "Models for " << p << ":\n";
            for (auto& m : models) {
                std::cout << "  " << m.id;
                if (!m.name.empty() && m.name != m.id)
                    std::cout << " (" << m.name << ")";
                if (m.isFree)
                    std::cout << " [free]";
                std::cout << " — " << formatContextWindow(m.contextWindow) << " ctx\n";
            }
            if (models.empty()) {
                std::string fallback = providers::defaultProviderModel(p);
                if (!fallback.empty()) {
                    std::cout << "  " << fallback << " (default)\n";
                    if (p == "openrouter")
                        std::cout << "  (OpenRouter listing is filtered to free models; specify "
                                     "paid model IDs in manifests.)\n";
                } else {
                    std::cout << "  (model listing not supported by this provider)\n";
                }
            }
            return true;
        };

        if (!cli.listModelsProvider.empty()) {
            return printModels(cli.listModelsProvider) ? 0 : 1;
        }

        std::cout << "Models for all providers. Use `--models <provider>` to filter.\n\n";
        for (const auto& p : {"deepseek", "openrouter", "xai", "openai-codex", "groq", "zen",
                              "together", "fireworks"}) {
            if (!printModels(p))
                return 1;
            std::cout << "\n";
        }
        return 0;
    }

    if (cli.listTools) {
        std::cout << "Built-in tools:\n\n";
        std::cout << "  exec          Run a shell command\n";
        std::cout << "  list          List directory contents\n";
        std::cout << "  grep          Search files for a pattern\n";
        std::cout << "  context_pin   Pin file to context\n";
        std::cout << "  context_peek  Read file ephemerally\n";
        std::cout << "  context_unpin Remove pinned file\n";
        std::cout << "  ask_tool      Interactive dialog (ask user)\n";
        return 0;
    }

    if (cli.listSessionsFlag) {
        return cmdSessions(cli);
    }

    if (cli.listManifests) {
        auto entries = catalog::discoverManifests(cli.manifestDir);
        if (!cli.listKind.empty()) {
            std::string want = cli.listKind;
            for (char& c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            std::vector<catalog::ManifestEntry> filtered;
            for (const auto& e : entries)
                if (e.kind == want) filtered.push_back(e);
            entries = std::move(filtered);
        }
        if (entries.empty()) {
            std::cout << "(no manifests discovered";
            if (!cli.listKind.empty()) std::cout << " for kind '" << cli.listKind << "'";
            std::cout << ")\n";
            return 0;
        }
        std::cout << "\033[1mKIND       NAME                 SOURCE      ORIGIN/REL\033[0m\n";
        for (const auto& e : entries) {
            std::string rootName = e.manifestsRoot.empty()
                                       ? std::string()
                                       : std::filesystem::path(e.manifestsRoot).filename().string();
            std::cout << std::left << std::setw(11) << e.kind << std::setw(21) << e.name
                      << std::setw(12) << e.source << rootName << "/" << e.relPath << "\n";
        }
        std::cout << "\n" << entries.size() << " manifests\n";
        return 0;
    }

    if (cli.listAgents) {
        auto agents = catalog::discoverAgents(cli.manifestDir);
        if (agents.empty()) {
            std::cout << "No agents found under manifests/agents.\n";
            std::cout << "Global surface is manifests/ only. Search roots:\n";
            for (const auto& [root, source] : catalog::manifestsSearchRoots(cli.manifestDir))
                std::cout << "  [" << source << "] " << root << "\n";
            std::cout << "\nInstall:\n"
                         "  $LEVIATHAN_HOME/manifests/agents/<name>/agent.yml\n"
                         "  ~/.config/leviathan/manifests/agents/<name>/agent.yml\n"
                         "  <repo>/manifests/agents/<name>/agent.yml\n";
            return 0;
        }
        bool color = isatty(STDOUT_FILENO);
        std::cout << "Agents in manifests/ (" << agents.size() << ")\n";
        std::cout << "Legend: ✓ path ok  ·  ◆ builtin  ·  ✗ missing\n\n";
        for (size_t i = 0; i < agents.size(); ++i) {
            for (const auto& line : catalog::formatOwnershipTree(agents[i], color))
                std::cout << line << "\n";
            if (i + 1 < agents.size())
                std::cout << "\n";
        }
        return 0;
    }

    // Default: show providers (most useful; use --models/--tools for the rest)
    CliConfig showProviders = cli;
    showProviders.listProviders = true;
    return cmdList(showProviders);
}

// ═══════════════════════════════════════════════════════════════════════
// Command: sessions — list/show/rm/export
// ═══════════════════════════════════════════════════════════════════════
static int cmdSessions(const CliConfig& cli) {
    session::SessionManager sm;

    auto printTable = [](const std::vector<session::SessionManager::SessionInfo>& sessions) {
        if (sessions.empty()) {
            std::cout << "(no sessions found — run leviathan to create one)\n";
            return;
        }
        // Compute column widths.
        size_t idW = 2, agentW = 4, modelW = 5, updatedW = 7;
        for (const auto& s : sessions) {
            idW = std::max(idW, s.id.size());
            agentW = std::max(agentW, s.agentName.size());
            modelW = std::max(modelW, s.model.size());
            updatedW = std::max(updatedW, s.updated.size());
        }
        std::cout << "\033[1m" << std::left << std::setw((int)idW + 2) << "ID"
                  << std::setw((int)agentW + 2) << "AGENT" << std::setw((int)modelW + 2) << "MODEL"
                  << std::setw((int)updatedW + 2) << "UPDATED" << std::right << std::setw(7)
                  << "TURNS" << "\033[0m\n";
        for (const auto& s : sessions) {
            std::cout << std::left << std::setw((int)idW + 2) << s.id << std::setw((int)agentW + 2)
                      << s.agentName << std::setw((int)modelW + 2) << s.model
                      << std::setw((int)updatedW + 2) << s.updated << std::right << std::setw(7)
                      << s.turnCount << "\n";
        }
        std::cout << "\n"
                  << "Resume latest:  leviathan --continue\n"
                  << "Pick one:       leviathan --resume\n"
                  << "By id:          leviathan --session <id>\n"
                  << "Fork:           leviathan --fork <id>\n";
    };

    if (cli.sessionsSubcommand == "archived") {
        auto archived = sm.listArchived();
        printTable(archived);
        return 0;
    }
    if (cli.sessionsSubcommand == "archive") {
        if (cli.sessionsTarget.empty()) {
            std::cerr << "Usage: leviathan sessions archive <id>\n";
            return 1;
        }
        if (!sm.exists(cli.sessionsTarget)) {
            std::cerr << "Session not found (or already archived): " << cli.sessionsTarget << "\n";
            return 1;
        }
        if (!sm.archive(cli.sessionsTarget)) {
            std::cerr << "Archive failed: " << cli.sessionsTarget << "\n";
            return 1;
        }
        std::cout << "Archived session " << cli.sessionsTarget
                  << " (restorable with: leviathan sessions restore " << cli.sessionsTarget << ")\n";
        return 0;
    }
    if (cli.sessionsSubcommand == "restore") {
        if (cli.sessionsTarget.empty()) {
            std::cerr << "Usage: leviathan sessions restore <id>\n";
            return 1;
        }
        if (!sm.isArchived(cli.sessionsTarget)) {
            std::cerr << "Not in archive: " << cli.sessionsTarget << "\n";
            return 1;
        }
        if (!sm.restore(cli.sessionsTarget)) {
            std::cerr << "Restore failed (active copy may already exist): "
                      << cli.sessionsTarget << "\n";
            return 1;
        }
        std::cout << "Restored session " << cli.sessionsTarget << " to active store\n";
        return 0;
    }
    if (cli.sessionsSubcommand == "list" || cli.sessionsSubcommand.empty()) {
        printTable(sortedSessions());
        return 0;
    }

    if (cli.sessionsSubcommand == "show") {
        if (cli.sessionsTarget.empty()) {
            std::cerr << "Usage: leviathan sessions show <id>\n";
            return 1;
        }
        if (!sm.exists(cli.sessionsTarget)) {
            std::cerr << "Session not found: " << cli.sessionsTarget << "\n";
            return 1;
        }
        Session s = sm.load(cli.sessionsTarget);
        std::cout << "\033[1mSession:\033[0m " << s.id << "\n";
        if (s.metadata.count("name"))
            std::cout << "\033[1mName:\033[0m    " << s.metadata.at("name") << "\n";
        std::cout << "\033[1mAgent:\033[0m   " << s.agentName << "\n";
        std::cout << "\033[1mModel:\033[0m   " << s.provider << "/" << s.model << "\n";
        std::cout << "\033[1mCreated:\033[0m " << s.created << "\n";
        std::cout << "\033[1mUpdated:\033[0m " << s.updated << "\n";
        std::cout << "\033[1mRecords:\033[0m " << s.records.size() << "\n";
        std::cout << "\033[1mFeeds:\033[0m   " << s.contextFeeds.size() << "\n";
        if (s.metadata.count("manifest_path"))
            std::cout << "\033[1mManifest:\033[0m " << s.metadata.at("manifest_path") << "\n";
        if (s.metadata.count("description"))
            std::cout << "\033[1mDescription:\033[0m " << s.metadata.at("description") << "\n";
        if (s.metadata.count("forked_from"))
            std::cout << "\033[1mForked from:\033[0m " << s.metadata.at("forked_from") << "\n";
        std::cout << "\n\033[2m─── records ───\033[0m\n";
        size_t n = 0;
        for (const auto& r : s.records) {
            std::string role;
            switch (r.role) {
                case SessionRecord::USER:
                    role = "user";
                    break;
                case SessionRecord::AGENT:
                    role = "agent";
                    break;
                case SessionRecord::TOOL_CALL:
                    role = "tool";
                    break;
                case SessionRecord::TOOL_RESULT:
                    role = "result";
                    break;
                default:
                    role = "system";
                    break;
            }
            std::string content = r.content;
            // Strip a single trailing newline for readability.
            if (!content.empty() && content.back() == '\n')
                content.pop_back();
            // Truncate long content.
            if (content.size() > 200)
                content = content.substr(0, 197) + "...";
            std::cout << "[" << n++ << "] " << role << ": " << content << "\n";
        }
        return 0;
    }

    if (cli.sessionsSubcommand == "compactions") {
        // D3.2: per-compaction records + rebuild diff summary (text view).
        if (cli.sessionsTarget.empty()) {
            std::cerr << "Usage: leviathan sessions compactions <id> [--full]\n";
            return 1;
        }
        if (!sm.exists(cli.sessionsTarget)) {
            std::cerr << "Session not found: " << cli.sessionsTarget << "\n";
            return 1;
        }
        namespace fs = std::filesystem;
        const fs::path dir = fs::path(".leviathan") / "compact" / cli.sessionsTarget;
        std::vector<std::string> recordLines;
        for (const char* fname : {"records.jsonl", "index.jsonl"}) {
            std::ifstream in(dir / fname);
            std::string line;
            while (std::getline(in, line))
                if (!line.empty()) recordLines.push_back(line);
        }
        if (recordLines.empty()) {
            std::cout << "(no compaction records for " << cli.sessionsTarget << ")\n";
            return 0;
        }
        auto numAfter = [](const std::string& js, const char* key, int& out) {
            const size_t p = js.find(key);
            if (p == std::string::npos) return false;
            try { out = std::stoi(js.substr(p + std::string(key).size())); }
            catch (...) { return false; }
            return true;
        };
        std::cout << "Compactions: " << cli.sessionsTarget << "\n";
        for (const auto& line : recordLines) {
            int turn = -1, droppedN = 0, keptN = 0, tb = 0, ta = 0;
            numAfter(line, "\"turn\":", turn);
            numAfter(line, "\"dropped\":", droppedN);
            numAfter(line, "\"kept\":", keptN);
            numAfter(line, "\"tokens_before\":", tb);
            numAfter(line, "\"tokens_after\":", ta);
            std::cout << "  t" << turn << " dropped=" << droppedN
                      << " kept=" << keptN << " tok " << tb << "->" << ta << "\n";
        }
        Session s = sm.load(cli.sessionsTarget);
        std::vector<std::string> retained;
        for (const auto& rec : s.records) {
            const char* pfx = rec.role == SessionRecord::USER    ? "User: "
                              : rec.role == SessionRecord::AGENT ? "Agent: "
                                                                   : "System: ";
            retained.push_back(pfx + rec.content);
        }
        std::string addr;
        if (auto ap = recordLines.back().find("\"address\""); ap != std::string::npos) {
            size_t colon = recordLines.back().find(':', ap + 9);
            if (colon != std::string::npos) {
                size_t q = recordLines.back().find('"', colon + 1);
                if (q != std::string::npos) {
                    size_t ae = recordLines.back().find('"', q + 1);
                    if (ae != std::string::npos)
                        addr = recordLines.back().substr(q + 1, ae - q - 1);
                }
            }
        }
        std::optional<std::string> body;
        if (!addr.empty()) {
            body = compaction::readCtxAddress(addr, ".leviathan/compact");
            if (!body) {
                const fs::path dataRoot = session::leviathanDataRoot() / "compact";
                body = compaction::readCtxAddress(addr, dataRoot.string());
            }
        }
        if (body) {
            auto rebuilt = compaction::rebuildHistory(*body, retained);
            std::cout << "rebuild: " << rebuilt.size() << " lines (" << retained.size()
                      << " retained + archived drops at original positions; elided lines stay elided)\n";
            if (cli.sessionsTargetArg == "--full") {
                for (size_t i = 0; i < rebuilt.size(); ++i)
                    std::cout << "  " << i << ": " << rebuilt[i] << "\n";
            }
        } else {
            std::cout << "rebuild: archive body unavailable for latest record\n";
        }
        return 0;
    }

    if (cli.sessionsSubcommand == "rename") {
        if (cli.sessionsTarget.empty() || cli.sessionsTargetArg.empty()) {
            std::cerr << "Usage: leviathan sessions rename <id> <name>\n";
            return 1;
        }
        if (!sm.exists(cli.sessionsTarget)) {
            std::cerr << "Session not found: " << cli.sessionsTarget << "\n";
            return 1;
        }
        if (!session::setSessionTitle(sm, cli.sessionsTarget, cli.sessionsTargetArg)) {
            std::cerr << "Rename failed\n";
            return 1;
        }
        std::cout << "Renamed " << cli.sessionsTarget << " → " << cli.sessionsTargetArg << "\n";
        return 0;
    }

    if (cli.sessionsSubcommand == "describe") {
        if (cli.sessionsTarget.empty()) {
            std::cerr << "Usage: leviathan sessions describe <id> <text|clear>\n";
            return 1;
        }
        if (!sm.exists(cli.sessionsTarget)) {
            std::cerr << "Session not found: " << cli.sessionsTarget << "\n";
            return 1;
        }
        std::string desc = cli.sessionsTargetArg;
        if (desc == "clear" || desc == "--clear") desc.clear();
        if (!session::setSessionDescription(sm, cli.sessionsTarget, desc)) {
            std::cerr << "Describe failed\n";
            return 1;
        }
        std::cout << (desc.empty() ? "Cleared description for " : "Described ")
                  << cli.sessionsTarget << (desc.empty() ? "\n" : " → " + desc + "\n");
        return 0;
    }

    if (cli.sessionsSubcommand == "fork") {
        if (cli.sessionsTarget.empty()) {
            std::cerr << "Usage: leviathan sessions fork <id> [title]\n";
            return 1;
        }
        if (!sm.exists(cli.sessionsTarget)) {
            std::cerr << "Session not found: " << cli.sessionsTarget << "\n";
            return 1;
        }
        try {
            std::string newId = session::mintSessionId();
            std::string title = cli.sessionsTargetArg.empty()
                                    ? ("fork of " + cli.sessionsTarget)
                                    : cli.sessionsTargetArg;
            Session fork = session::forkSession(sm, cli.sessionsTarget, newId, title);
            std::cout << "Forked " << cli.sessionsTarget << " → " << fork.id
                      << "  (" << title << ")\n";
            return 0;
        } catch (const std::exception& e) {
            std::cerr << "Fork failed: " << e.what() << "\n";
            return 1;
        }
    }

    if (cli.sessionsSubcommand == "tree") {
        auto sessions = sm.list();
        if (sessions.empty()) {
            std::cout << "(no sessions found — run leviathan to create one)\n";
            return 0;
        }
        struct Node {
            std::string id, title, parent, subName;
            bool sub = false;
        };
        std::map<std::string, Node> nodes;
        for (const auto& s : sessions) {
            Node n;
            n.id = s.id;
            n.title = s.title;
            n.sub = s.isSubagent();
            n.subName = s.subName;
            if (n.sub) n.parent = s.parentId;
            try {
                if (sm.exists(s.id)) {
                    auto loaded = sm.load(s.id);
                    auto it = loaded.metadata.find("forked_from");
                    if (it != loaded.metadata.end() && !it->second.empty()) n.parent = it->second;
                    auto nt = loaded.metadata.find("name");
                    if (nt != loaded.metadata.end() && !nt->second.empty()) n.title = nt->second;
                }
            } catch (...) {
            }
            nodes[s.id] = std::move(n);
        }
        std::map<std::string, std::vector<std::string>> kids;
        std::vector<std::string> roots;
        for (const auto& [id, n] : nodes) {
            if (!n.parent.empty() && nodes.count(n.parent) && n.parent != id)
                kids[n.parent].push_back(id);
            else
                roots.push_back(id);
        }
        auto shortId = [](const std::string& id) {
            return id.size() > 16 ? "…" + id.substr(id.size() - 15) : id;
        };
        std::set<std::string> seen;
        std::function<void(const std::string&, int)> walk = [&](const std::string& id, int depth) {
            if (!seen.insert(id).second) return;
            const auto& n = nodes[id];
            std::cout << std::string(static_cast<size_t>(depth) * 2, ' ')
                      << (depth == 0 ? "▸ " : "↳ ") << shortId(id);
            if (n.sub) std::cout << " [sub:" << n.subName << "]";
            if (!n.title.empty()) std::cout << "  " << n.title;
            std::cout << "\n";
            auto it = kids.find(id);
            if (it != kids.end())
                for (const auto& child : it->second) walk(child, depth + 1);
        };
        for (const auto& r : roots) walk(r, 0);
        for (const auto& [id, _] : nodes)
            if (!seen.count(id)) walk(id, 0);
        return 0;
    }

    if (cli.sessionsSubcommand == "rm") {
        if (cli.sessionsTarget.empty()) {
            std::cerr << "Usage: leviathan sessions rm <id>\n";
            return 1;
        }
        if (!sm.exists(cli.sessionsTarget)) {
            std::cerr << "Session not found: " << cli.sessionsTarget << "\n";
            return 1;
        }
        sm.remove(cli.sessionsTarget);
        // Also clear the state checkpoint if present (stable root + legacy CWD).
        std::error_code ec;
        fs::path statePath =
            fs::path(session::defaultStateDir()) / (cli.sessionsTarget + ".json");
        fs::remove(statePath, ec);
        fs::path legacyState =
            fs::current_path() / ".leviathan" / "state" / (cli.sessionsTarget + ".json");
        fs::remove(legacyState, ec);
        std::cout << "Removed session " << cli.sessionsTarget << "\n";
        return 0;
    }

    if (cli.sessionsSubcommand == "export") {
        if (cli.sessionsTarget.empty()) {
            std::cerr << "Usage: leviathan sessions export <id> <file>\n";
            return 1;
        }
        std::string outPath = cli.sessionsTargetArg.empty()
                                  ? (cli.sessionsTarget + ".portable.json")
                                  : cli.sessionsTargetArg;
        if (sm.exportToFile(cli.sessionsTarget, outPath)) {
            std::cout << "Exported " << cli.sessionsTarget << " to " << outPath << "\n";
            return 0;
        }
        std::cerr << "Export failed: session empty or not found\n";
        return 1;
    }

    std::cerr << "Unknown sessions subcommand: " << cli.sessionsSubcommand << "\n"
              << "Try: leviathan sessions [list|archived|archive <id>|restore <id>|show <id>|rename <id> <name>|describe <id> <text>|fork <id> [title]|tree|rm <id>|export <id> <file>|compactions <id>]\n";
    return 1;
}

// ═══════════════════════════════════════════════════════════════════════
// Command: config
// ═══════════════════════════════════════════════════════════════════════
static int cmdConfig(CliConfig& cli) {
    std::string path = cli.configPath.empty() ? defaultConfigPath() : cli.configPath;

    if (cli.configInit) {
        std::map<std::string, std::string> defaults = {
            {"provider", "subq"},
            {"model", "subq-savant-1.4"},
        };
        saveConfigFile(path, defaults);
        std::cout << "Created config: " << path << "\n";
        return 0;
    }

    auto cfg = loadConfigFile(path);

    if (cli.configShow) {
        if (cfg.empty()) {
            std::cout << "No config found at " << path << "\n";
            std::cout << "Run 'leviathan config --init' to create one.\n";
        } else {
            std::cout << "Configuration (" << path << "):\n";
            for (auto& [k, v] : cfg) {
                std::cout << "  " << k << " = " << v << "\n";
            }
        }
        return 0;
    }

    if (!cli.configSet.empty()) {
        auto eq = cli.configSet.find('=');
        if (eq == std::string::npos) {
            std::cerr << "Usage: --set key=value\n";
            return 1;
        }
        std::string key = cli.configSet.substr(0, eq);
        std::string val = cli.configSet.substr(eq + 1);
        cfg[key] = val;
        saveConfigFile(path, cfg);
        std::cout << "Set " << key << " = " << val << " in " << path << "\n";
        return 0;
    }

    // Default: show config
    if (cfg.empty()) {
        std::cout << "No config found at " << path << "\n";
        std::cout << "Run 'leviathan config --init' to create one.\n";
    } else {
        std::cout << "Configuration (" << path << "):\n";
        for (auto& [k, v] : cfg) {
            std::cout << "  " << k << " = " << v << "\n";
        }
    }
    return 0;
}

// ═══════════════════════════════════════════════════════════════════════
// Command: completions
// ═══════════════════════════════════════════════════════════════════════
static int cmdCompletions(const CliConfig& cli) {
    std::string shell = cli.completionsShell;

    // Flag words from the registry (P8): one source drives tables, help,
    // and completions. Dedupe longs (manifest/agent alias).
    auto flagWords = [](uint8_t mask) {
        std::string out;
        for (const auto& f : cliFlags()) {
            if (!(f.scope & mask)) continue;
            std::string w = std::string("--") + f.longName;
            if (out.find(w) == std::string::npos) {
                if (!out.empty()) out += " ";
                out += w;
            }
            if (f.shortOpt) {
                std::string s = std::string("-") + f.shortOpt;
                if (out.find(s) == std::string::npos) {
                    if (!out.empty()) out += " ";
                    out += s;
                }
            }
        }
        return out;
    };
    const std::string globalW = flagWords(ScopeGlobal);
    const std::string runW = flagWords(ScopeGlobal | ScopeRun);
    const std::string serveW = flagWords(ScopeGlobal | ScopeServe);
    const std::string listW = flagWords(ScopeList | ScopeGlobal);
    const std::string configW = flagWords(ScopeGlobal | ScopeConfig);

    if (shell == "bash") {
        std::cout << "# leviathan bash completion (generated from cli_flags.hpp)\n"
                  << "_leviathan() {\n"
                  << "    local cur prev words cword\n"
                  << "    _init_completion || return\n"
                  << "    case ${words[1]} in\n"
                  << "        run) COMPREPLY=($(compgen -W \"" << runW << "\" -- \"$cur\")) ;;\n"
                  << "        serve) COMPREPLY=($(compgen -W \"" << serveW << "\" -- \"$cur\")) ;;\n"
                  << "        list) COMPREPLY=($(compgen -W \"" << listW << "\" -- \"$cur\")) ;;\n"
                  << "        config) COMPREPLY=($(compgen -W \"" << configW << "\" -- \"$cur\")) ;;\n"
                  << "        completions) COMPREPLY=($(compgen -W \"bash zsh fish\" -- \"$cur\")) ;;\n"
                  << "        help) COMPREPLY=($(compgen -W \"run serve list config\" -- \"$cur\")) ;;\n"
                  << "        *) COMPREPLY=($(compgen -W \"run serve list login logout config completions version help " << globalW << "\" -- \"$cur\")) ;;\n"
                  << "    esac\n"
                  << "}\n"
                  << "complete -F _leviathan leviathan\n";
    } else if (shell == "zsh") {
        std::cout << "#compdef leviathan (generated from cli_flags.hpp)\n"
                  << "_leviathan() {\n"
                  << "    local -a commands\n"
                  << "    commands=(\n"
                  << "        'run:Run agent'\n"
                  << "        'serve:Start HTTP server'\n"
                  << "        'list:List resources'\n"
                  << "        'config:Manage configuration'\n"
                  << "        'login:Sign in with your account'\n"
                  << "        'logout:Sign out again'\n"
                  << "        'completions:Generate shell completions'\n"
                  << "        'version:Show version'\n"
                  << "        'help:Show help'\n"
                  << "    )\n"
                  << "    _arguments -C '1:command:_describe command commands' \n"
                  << "        '*:: :->args'\n"
                  << "    case $state in\n"
                  << "        args)\n"
                  << "            case $words[1] in\n";
        auto zflags = [&](const char* cmd, uint8_t mask) {
            std::cout << "                " << cmd << ") _arguments";
            for (const auto& f : cliFlags()) {
                if (!(f.scope & mask)) continue;
                std::string desc = f.description;
                for (auto& ch : desc) if (ch == '\'') ch = ' ';
                std::cout << " '--" << f.longName << "[" << desc << "]"
                          << (f.arg == CliArgKind::None ? "" : ":arg:") << "'";
            }
            std::cout << " ;;\n";
        };
        zflags("run", ScopeGlobal | ScopeRun);
        zflags("serve", ScopeGlobal | ScopeServe);
        zflags("list", ScopeList | ScopeGlobal);
        zflags("config", ScopeGlobal | ScopeConfig);
        std::cout << "            esac\n"
                  << "            ;;\n"
                  << "    esac\n"
                  << "}\n"
                  << "compdef _leviathan leviathan\n";
    } else if (shell == "fish") {
        std::cout << "# leviathan fish completion (generated from cli_flags.hpp)\n"
                  << "complete -c leviathan -f\n"
                  << "complete -c leviathan -a \"run serve list login logout config completions version help\"\n";
        auto fishFlags = [&](const char* cond, uint8_t mask) {
            for (const auto& f : cliFlags()) {
                if (!(f.scope & mask)) continue;
                std::string desc = f.description;
                for (auto& ch : desc) if (ch == '"' || ch == '\\') ch = ' ';
                std::cout << "complete -c leviathan -l " << f.longName;
                if (f.shortOpt) std::cout << " -s " << f.shortOpt;
                if (f.arg != CliArgKind::None) std::cout << " -r";
                std::cout << " -d \"" << desc << "\"";
                if (cond[0]) std::cout << " -n \"__fish_seen_subcommand_from " << cond << "\"";
                std::cout << "\n";
            }
        };
        fishFlags("", ScopeGlobal);
        fishFlags("run", ScopeRun);
        fishFlags("serve", ScopeServe);
        fishFlags("list", ScopeList);
        fishFlags("config", ScopeConfig);
        std::cout << "complete -c leviathan -n \"__fish_seen_subcommand_from completions\" -a \"bash zsh fish\"\n"
                  << "complete -c leviathan -n \"__fish_seen_subcommand_from help\" -a \"run serve list config\"\n";
    } else {
        std::cerr << "Unknown shell: " << shell << ". Use bash, zsh, or fish.\n";
        return 1;
    }
    return 0;
}



// ═══════════════════════════════════════════════════════════════════════
// Command: manifest — manifest module package management (CLI registry)
// ═══════════════════════════════════════════════════════════════════════
static std::string manifestKindSubdir(const std::string& kind) {
    if (kind == "agent") return "agents";
    if (kind == "tool") return "tools";
    if (kind == "feed") return "feeds";
    if (kind == "relic") return "relics";
    if (kind == "workflow") return "workflows";
    if (kind == "command") return "commands";
    if (kind == "skill") return "skills";
    if (kind == "prompt") return "prompts";
    if (kind == "harness") return "harness";
    if (kind == "system") return "system";
    if (kind == "persona") return "persona";
    return "other";
}

static const catalog::ManifestEntry* findManifestEntry(const std::string& key) {
    static std::vector<catalog::ManifestEntry> entries;
    entries = catalog::discoverManifests("");
    for (const auto& e : entries) {
        if (key == e.name || key == e.path || key == e.relPath ||
            (e.kind + ":" + e.name) == key)
            return &e;
    }
    return nullptr;
}

static std::string manifestModuleDir(const catalog::ManifestEntry& e) {
    namespace fs = std::filesystem;
    fs::path p(e.path);
    std::string fn = p.filename().string();
    // Standard module layout: <kind>/<name>/<file>.yml — parent dir is module.
    if (fn == "agent.yml" || fn == "agent.yaml" || fn == "tool.yml" || fn == "tool.yaml" ||
        fn == "feed.yml" || fn == "feed.yaml" || fn == "relic.yml" || fn == "relic.yaml" ||
        fn == "workflow.yml" || fn == "workflow.yaml" || fn == "command.yml" ||
        fn == "command.yaml" || fn == "SKILL.md")
        return p.parent_path().string();
    // Loose file (e.g. commands/foo.yml, workflows/foo.yml): module is the file.
    return p.string();
}

static bool copyModulePath(const std::string& src, const std::string& dst) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path s(src), d(dst);
    fs::create_directories(d.parent_path(), ec);
    if (fs::is_directory(s, ec)) {
        fs::copy(s, d, fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
        return !ec;
    }
    return fs::copy_file(s, d, fs::copy_options::overwrite_existing, ec);
}

static int cmdManifest(const CliConfig& cli) {
    namespace fs = std::filesystem;
    const std::string& sub = cli.manifestSubcommand;
    if (sub == "list" || sub == "ls") {
        auto entries = catalog::discoverManifests("");
        if (entries.empty()) {
            std::cout << "(no manifests discovered)\n";
            return 0;
        }
        std::cout << "\033[1mKIND       NAME                 SOURCE      ROOT/REL\033[0m\n";
        std::map<std::string, int> counts;
        for (const auto& e : entries) {
            counts[e.kind]++;
            std::string rootName =
                e.manifestsRoot.empty() ? std::string()
                                        : fs::path(e.manifestsRoot).filename().string();
            std::cout << std::left << std::setw(11) << e.kind << std::setw(21) << e.name
                      << std::setw(12) << e.source << rootName << "/" << e.relPath << "\n";
        }
        std::cout << "\n" << entries.size() << " manifests:";
        for (const auto& [k, c] : counts) std::cout << " " << k << "=" << c;
        std::cout << "\n";
        return 0;
    }

    if (sub == "roots") {
        auto roots = catalog::manifestsSearchRoots(cli.manifestDir);
        std::cout << "\033[1mSOURCE       ROOT\033[0m\n";
        for (const auto& [root, source] : roots)
            std::cout << std::left << std::setw(13) << source << root << "\n";
        std::cout << "\nAdd roots with --manifest-dir <a:b> or LEVIATHAN_MANIFEST_DIRS / Settings · Extra Manifest Dirs\n";
        return 0;
    }

    if (sub == "validate") {
        if (cli.manifestTarget.empty()) {
            std::cerr << "Usage: leviathan manifest validate <path|name>\n";
            return 1;
        }
        std::string path = cli.manifestTarget;
        if (!fs::exists(path)) {
            const auto* e = findManifestEntry(path);
            if (!e) {
                std::cerr << "Manifest not found: " << path << "\n";
                return 1;
            }
            path = e->path;
        }
        std::string kind = ManifestLoader::detectKind(path);
        if (kind.empty()) {
            std::cerr << "✗ cannot determine manifest kind: " << path << "\n";
            return 1;
        }
        int warnings = 0;
        try {
            if (kind == "agent") {
                AgentConfig c = ManifestLoader::loadAgentConfig(path);
                if (c.name.empty()) { std::cerr << "⚠ missing name\n"; warnings++; }
                if (c.provider.empty() || c.model.empty()) {
                    std::cerr << "⚠ missing cognitive_engine provider/model\n"; warnings++;
                }
            } else if (kind == "tool") {
                auto t = ManifestLoader::loadToolManifest(path);
                if (t.name.empty()) { std::cerr << "⚠ missing tool name\n"; warnings++; }
            }
        } catch (const std::exception& e) {
            std::cerr << "✗ invalid " << kind << " manifest: " << e.what() << "\n";
            return 1;
        }
        std::cout << "✓ valid " << kind << " manifest: " << path;
        if (warnings) std::cout << "  (" << warnings << " warning(s))";
        std::cout << "\n";
        return 0;
    }

    if (sub == "import" || sub == "add") {
        if (cli.manifestTarget.empty()) {
            std::cerr << "Usage: leviathan manifest import <path> [--to <manifests-root>] [--force]\n";
            return 1;
        }
        fs::path src = cli.manifestTarget;
        std::error_code ec;
        if (!fs::exists(src, ec)) {
            std::cerr << "Import source not found: " << cli.manifestTarget << "\n";
            return 1;
        }
        std::string kind;
        fs::path moduleSrc;
        if (fs::is_directory(src, ec)) {
            // Directory module: locate manifest file inside.
            for (const char* fn : {"agent.yml", "tool.yml", "feed.yml", "relic.yml",
                                   "workflow.yml", "command.yml", "SKILL.md"}) {
                if (fs::exists(src / fn, ec)) {
                    kind = ManifestLoader::detectKind((src / fn).string());
                    break;
                }
            }
            moduleSrc = src;
        } else {
            kind = ManifestLoader::detectKind(src.string());
            moduleSrc = src;
        }
        if (kind.empty()) {
            std::cerr << "Cannot detect manifest kind for: " << src.string() << "\n";
            return 1;
        }
        fs::path targetRoot = cli.manifestTargetArg.empty()
                                  ? fs::path()
                                  : fs::path(catalog::expandHome(cli.manifestTargetArg));
        if (targetRoot.empty()) {
            auto roots = catalog::manifestsSearchRoots("");
            if (roots.empty()) {
                std::cerr << "No manifests root available — pass --to <root>\n";
                return 1;
            }
            targetRoot = roots.front().first;
        }
        std::string subdir = manifestKindSubdir(kind);
        std::string modName = moduleSrc.filename().string();
        if (fs::is_regular_file(moduleSrc, ec)) {
            std::string stem = moduleSrc.stem().string();
            if (stem == "agent" || stem == "tool" || stem == "feed" || stem == "relic" ||
                stem == "workflow" || stem == "command")
                stem = moduleSrc.parent_path().filename().string();
            modName = stem;
        }
        fs::path destDir = targetRoot / subdir;
        fs::path dest = fs::is_directory(moduleSrc, ec) ? (destDir / modName)
                                                         : (destDir / modName / moduleSrc.filename().string());
        if (fs::exists(dest, ec) && !cli.manifestFlagForce) {
            std::cerr << "Destination exists (pass --force to overwrite): " << dest.string() << "\n";
            return 1;
        }
        if (!copyModulePath(moduleSrc.string(), dest.string())) {
            std::cerr << "Import failed: " << dest.string() << "\n";
            return 1;
        }
        // Provenance sidecar (package metadata; warnings never block).
        {
            std::ofstream pf(destDir / modName / "package.yml");
            if (pf) pf << "name: " << modName << "\nkind: " << kind
                       << "\nimported_from: " << src.string() << "\n";
        }
        catalog::invalidateManifestCache();
        std::cout << "Imported " << kind << " module → " << dest.string() << "\n";
        return 0;
    }

    if (sub == "export" || sub == "fork") {
        if (cli.manifestTarget.empty() || cli.manifestTargetArg.empty()) {
            std::cerr << "Usage: leviathan manifest " << sub
                      << " <name|path|kind:name> <destination>\n";
            return 1;
        }
        const auto* e = findManifestEntry(cli.manifestTarget);
        if (!e) {
            std::cerr << "Manifest not found: " << cli.manifestTarget << "\n";
            return 1;
        }
        std::string src = manifestModuleDir(*e);
        fs::path dest = cli.manifestTargetArg;
        std::error_code ec;
        if (fs::is_directory(dest, ec) || cli.manifestTargetArg.back() == '/')
            dest /= fs::path(src).filename();
        if (!copyModulePath(src, dest.string())) {
            std::cerr << "Export failed → " << dest.string() << "\n";
            return 1;
        }
        std::cout << "Exported " << e->kind << ":" << e->name << " → " << dest.string()
                  << "\n";
        return 0;
    }

    if (sub == "disable" || sub == "enable") {
        if (cli.manifestTarget.empty()) {
            std::cerr << "Usage: leviathan manifest " << sub << " <name|path>\n";
            return 1;
        }
        const auto* e = findManifestEntry(cli.manifestTarget);
        if (!e) {
            std::cerr << "Manifest not found: " << cli.manifestTarget << "\n";
            return 1;
        }
        std::string file = e->path;
        std::error_code ec;
        const std::string suf = ".disabled";
        if (sub == "disable") {
            if (file.size() < suf.size() || file.compare(file.size() - suf.size(), suf.size(), suf) != 0) {
                if (fs::exists(file + suf, ec)) {
                    std::cerr << "Target already exists: " << file + suf << "\n";
                    return 1;
                }
                fs::rename(file, file + suf, ec);
                if (ec) { std::cerr << "Disable failed: " << ec.message() << "\n"; return 1; }
            }
            std::cout << "Disabled " << e->kind << ":" << e->name << " → " << file + suf << "\n";
        } else {
            if (file.size() > suf.size() && file.compare(file.size() - suf.size(), suf.size(), suf) == 0) {
                std::string base = file.substr(0, file.size() - suf.size());
                fs::rename(file, base, ec);
                if (ec) { std::cerr << "Enable failed: " << ec.message() << "\n"; return 1; }
                std::cout << "Enabled → " << base << "\n";
            } else {
                std::cout << "Already enabled: " << file << "\n";
            }
        }
        catalog::invalidateManifestCache();
        return 0;
    }

    if (sub == "archive" || sub == "remove" || sub == "rm") {
        if (cli.manifestTarget.empty()) {
            std::cerr << "Usage: leviathan manifest archive <name|path>\n";
            return 1;
        }
        const auto* e = findManifestEntry(cli.manifestTarget);
        if (!e) {
            std::cerr << "Manifest not found: " << cli.manifestTarget << "\n";
            return 1;
        }
        fs::path src = manifestModuleDir(*e);
        fs::path trash = fs::path(e->manifestsRoot) / ".trash" /
                         fs::path(src).filename().string();
        std::error_code ec;
        int n = 1;
        while (fs::exists(trash, ec)) {
            trash = fs::path(e->manifestsRoot) / ".trash" /
                    (fs::path(src).filename().string() + "-" + std::to_string(n++));
        }
        fs::create_directories(trash.parent_path(), ec);
        fs::rename(src, trash, ec);
        if (ec) { std::cerr << "Archive failed: " << ec.message() << "\n"; return 1; }
        catalog::invalidateManifestCache();
        std::cout << "Archived " << e->kind << ":" << e->name << " → " << trash.string()
                  << "  (never hard-deleted)\n";
        return 0;
    }

    std::cerr << "Unknown manifest subcommand: " << sub << "\n"
              << "Try: leviathan manifest [list|validate <path>|import <path> [--to root]|"
                 "export <name> <dest>|disable <name>|enable <name>|archive <name>]\n";
    return 1;
}


// ═══════════════════════════════════════════════════════════════════════
// Command: voice — STT/TTS provider abstraction CLI
// ═══════════════════════════════════════════════════════════════════════
static int cmdVoice(const CliConfig& cli) {
    const std::string& sub = cli.voiceSubcommand;
    if (sub == "status" || sub == "providers") {
        auto stt = voice::defaultSttOptions();
        auto tts = voice::defaultTtsOptions();
        std::cout << "\033[1mVoice providers\033[0m\n";
        std::cout << "  STT  " << stt.provider << "  ·  base "
                  << voice::endpointLabel(stt.provider, stt.baseUrl)
                  << "  ·  model " << stt.model << "  ·  key "
                  << (stt.apiKey.empty() ? "not set" : "set") << "\n";
        std::cout << "  TTS  " << tts.provider << "  ·  base "
                  << voice::endpointLabel(tts.provider, tts.baseUrl)
                  << "  ·  model " << tts.model << "  ·  voice " << tts.voice << "  ·  key "
                  << (tts.apiKey.empty() ? "not set" : "set") << "\n";
        std::cout << "  env: LEVIATHAN_STT_PROVIDER/BASE_URL/API_KEY/MODEL/CMD · "
                     "LEVIATHAN_TTS_PROVIDER/BASE_URL/API_KEY/MODEL/VOICE/CMD\n";
        return 0;
    }
    if (sub == "transcribe" || sub == "stt") {
        if (cli.voiceTarget.empty()) {
            std::cerr << "Usage: leviathan voice transcribe <audio-file> [--provider openai|command] "
                         "[--model m]\n";
            return 1;
        }
        voice::SttOptions opts;
        opts.provider = cli.voiceProvider;
        opts.model = cli.voiceModel;
        auto r = voice::transcribe(cli.voiceTarget, opts);
        if (!r.ok) {
            std::cerr << "transcribe failed (" << r.provider << "): " << r.error << "\n";
            return 1;
        }
        std::cout << r.text << "\n";
        return 0;
    }
    if (sub == "speak" || sub == "tts") {
        if (cli.voiceTarget.empty()) {
            std::cerr << "Usage: leviathan voice speak <text> [--out file.mp3] [--provider openai|command|espeak] "
                         "[--voice v] [--model m]\n";
            return 1;
        }
        voice::TtsOptions opts;
        opts.provider = cli.voiceProvider;
        opts.model = cli.voiceModel;
        opts.voice = cli.voiceVoice;
        std::string out = cli.voiceOut;
        if (out.empty()) out = "/tmp/leviathan-tts-" + std::to_string(::getpid()) + ".mp3";
        auto r = voice::synthesize(cli.voiceTarget, out, opts);
        if (!r.ok) {
            std::cerr << "speak failed (" << r.provider << "): " << r.error << "\n";
            return 1;
        }
        std::cout << r.text << "\n";
        return 0;
    }
    std::cerr << "Unknown voice subcommand: " << sub << "\n"
              << "Try: leviathan voice [status|transcribe <file>|speak <text>] [--provider p] [--model m] [--voice v] [--out file]\n";
    return 1;
}


static int cmdVoiceRaw(int argc, char** argv) {
    CliConfig cli;
    int i = 2;
    if (i < argc) cli.voiceSubcommand = argv[i++];
    if (cli.voiceSubcommand.empty() || cli.voiceSubcommand == "-h" ||
        cli.voiceSubcommand == "--help") {
        std::cout << "leviathan voice [status|transcribe <file>|speak <text>]\n"
                     "  transcribe <audio>  STT via openai-compatible endpoint or local command\n"
                     "  speak <text>        TTS via openai-compatible endpoint, command, or espeak-ng\n"
                     "  options: --provider p  --model m  --voice v  --out file\n";
        if (cli.voiceSubcommand == "-h" || cli.voiceSubcommand == "--help") return 0;
        cli.voiceSubcommand = "status";
    }
    while (i < argc) {
        std::string a = argv[i++];
        auto take = [&](std::string& dst) {
            if (i < argc) dst = argv[i++];
        };
        if (a == "--out" || a == "-o") take(cli.voiceOut);
        else if (a == "--provider" || a == "-P") take(cli.voiceProvider);
        else if (a == "--model" || a == "-m") take(cli.voiceModel);
        else if (a == "--voice" || a == "-v") take(cli.voiceVoice);
        else if (a == "--help" || a == "-h") {
            std::cout << "leviathan voice [status|transcribe <file>|speak <text>] "
                         "[--provider p] [--model m] [--voice v] [--out file]\n";
            return 0;
        } else {
            if (!cli.voiceTarget.empty()) cli.voiceTarget += " ";
            cli.voiceTarget += a;
        }
    }
    return cmdVoice(cli);
}

}  // namespace leviathan::cli
