#pragma once
// Chat-local slash command controller. Independent of src/tui and inkcell.

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "src/session/controller.hpp"
#include "src/session/manager.hpp"
#include "src/ui/chat/chat_command_catalog.hpp"
#include "src/ui/chat/chat_io.hpp"
#include "src/voice/voice.hpp"

namespace leviathan::ui::chat {

struct ChatCommandContext {
    std::string manifestPath;
    std::string harnessPath;
    std::string systemPromptPath;
    std::string personaPath;
    std::string userPath;
    std::string activeSessionId;
    int toolCount = 0;
    int feedCount = 0;
    int relicCount = 0;
    int subAgentCount = 0;
    // Settings · DEV MODE (or LEVIATHAN_DEV_MODE). Gates debug-only slash cmds.
    bool devMode = false;
};

struct ChatCommandResult {
    bool handled = false;
    bool quit = false;
    bool clearTranscript = false;
    bool toggleThoughts = false;
    bool toggleTruncate = false;
    bool toggleRaw = false;
    bool toggleTheme = false;
    bool showPrompts = false;
    bool dumpPrompts = false;
    bool exportChat = false;
    bool exportDump = false;
    bool openArtifacts = false;
    std::string artifactsArgs;
    bool switchModel = false;
    std::string modelSpec;  // "provider/model" or "model" or empty (show)
    bool listModels = false;
    std::string modelsProviderArg;  // optional provider filter for /models
    bool login = false;   // /login [provider]
    bool logout = false;  // /logout <provider>
    std::string loginArg;
    bool copyAll = false;
    bool explainSelection = false;  // /explain — stage explanation ask
    bool copyRaw = false;
    bool stopLoop = false;
    bool continueLoop = false;  // /continue — silent resume, no user text
    bool replayFirst = false;   // /replay — wipe + re-fire first user prompt
    std::string title;
    std::string themeName;
    std::vector<std::string> lines;
    std::string composerReplacement;

    // New command batch (scene executes runtime-bound parts).
    bool showContext = false;            // /context [show|dump]
    std::string contextArg;
    bool compactCommand = false;         // /compact [profile]
    std::string compactProfile;
    bool trimCommand = false;            // /trim ...
    std::string trimArg;
    bool contextPin = false;             // /pin ...
    std::string pinArg;
    bool contextUnpin = false;           // /unpin <path>
    std::string unpinArg;
    bool contextPeek = false;            // /peek <path|ctx://...>
    std::string peekArg;
    bool listRefs = false;               // /refs
    bool showCost = false;               // /cost
    bool budgetCommand = false;          // /budget [usd]
    std::string budgetArg;
    bool cwdCommand = false;             // /cwd [path]
    std::string cwdArg;
    bool attachFile = false;             // /attach <file>
    std::string attachArg;
    bool askSubmit = false;              // /ask [question]
    std::string askArg;
    bool summarizeCommand = false;       // /summarize [blocks]
    std::string summarizeArg;
    bool switchProvider = false;         // /provider <name>
    std::string providerArg;
    bool thinkingCommand = false;        // /thinking [level]
    std::string thinkingArg;
    bool maxTokensCommand = false;       // /max-tokens [n]
    std::string maxTokensArg;
    bool temperatureCommand = false;     // /temperature [x]
    std::string temperatureArg;
    bool toolsCommand = false;           // /tools ...
    std::string toolsArg;
    bool agentsCommand = false;          // /agents ...
    std::string agentsArg;
    bool workflowsCommand = false;       // /workflows ...
    std::string workflowsArg;
    bool relicsCommand = false;          // /relics ...
    std::string relicsArg;
    bool feedsCommand = false;           // /feeds ...
    std::string feedsArg;
    bool settingsCommand = false;        // /settings [section]
    std::string settingsArg;
    bool openHelp = false;               // /keys
    bool fieldCommand = false;           // /field ...
    std::string fieldArg;
    bool toggleZen = false;              // /zen
    bool openGitGraph = false;           // /git — hub git graph overlay
    bool copyCommand = false;            // /copy last|all|selection
    std::string copyMode;
    bool searchCommand = false;          // /search <query>
    std::string searchQuery;
    bool reloadCommand = false;          // /reload [manifests|ui]
    std::string reloadTarget;
    // Command batch 2 (low-risk wrappers around existing runtime powers)
    bool newSession = false;             // /new [agent]
    std::string newAgentArg;
    bool statsCommand = false;           // /stats
    bool doctorCommand = false;          // /doctor
    bool blockUndo = false;              // /undo
    bool blockRedo = false;              // /redo
    bool expandBlocks = false;           // /expand [all|none|block]
    std::string expandArg;
};

inline ChatCommandResult devDenied(const char* cmd) {
    ChatCommandResult out;
    out.handled = true;
    out.title = "dev mode";
    out.lines = {
        std::string(cmd) + " requires DEV MODE",
        "enable: Settings → DEV → DEV MODE  (or LEVIATHAN_DEV_MODE=1)",
    };
    return out;
}

inline ChatCommandResult executeChatCommand(const std::string& rawCommand,
                                            const ChatCommandContext& ctx = {}) {
    ChatCommandResult out;
    // Trim + collapse internal runs of spaces so "/help  " / "/model  x" work.
    std::string command = trimCommandText(rawCommand);
    {
        std::string collapsed;
        collapsed.reserve(command.size());
        bool sp = false;
        for (char c : command) {
            if (c == ' ' || c == '\t') {
                if (!sp) collapsed.push_back(' ');
                sp = true;
            } else {
                collapsed.push_back(c);
                sp = false;
            }
        }
        while (!collapsed.empty() && collapsed.back() == ' ') collapsed.pop_back();
        command = std::move(collapsed);
    }
    if (command.empty() || command[0] != '/') return out;
    out.handled = true;

    if (command == "/quit") {
        out.quit = true;
        return out;
    }
    if (command == "/stop") {
        out.stopLoop = true;
        out.title = "stop";
        out.lines = {"stopping agent loop"};
        return out;
    }
    if (command == "/continue") {
        out.continueLoop = true;
        out.title = "continue";
        return out;
    }
    if (command == "/clear") {
        out.clearTranscript = true;
        return out;
    }
    if (command == "/replay") {
        out.replayFirst = true;
        out.title = "replay";
        return out;
    }
    if (command == "/thoughts") {
        out.toggleThoughts = true;
        out.title = "thoughts";
        out.lines = {"thought visibility toggled"};
        return out;
    }
    if (command == "/truncate") {
        out.toggleTruncate = true;
        out.title = "truncate";
        out.lines = {"body truncation toggled"};
        return out;
    }
    if (command == "/raw") {
        out.toggleRaw = true;
        out.title = "raw";
        out.lines = {"raw stream visibility toggled"};
        return out;
    }
    if (command == "/theme" || command.rfind("/theme ", 0) == 0) {
        out.toggleTheme = true;
        out.title = "theme";
        if (command.size() > 7) {
            out.themeName = trimCommandText(command.substr(7));
            if (out.themeName != "graphite" && out.themeName != "neon") {
                out.toggleTheme = false;
                out.lines = {"expected /theme graphite or /theme neon"};
            }
        }
        return out;
    }
    // /debug <subcmd> — all dev/debug tools live under one command.
    if (command == "/debug" || command.rfind("/debug ", 0) == 0) {
        if (!ctx.devMode) return devDenied("/debug");
        std::string sub = command.size() > 6 ? trimCommandText(command.substr(6)) : std::string();
        if (sub == "export-chat") {
            out.exportChat = true;
            out.title = "debug · export-chat";
            return out;
        }
        if (sub == "export-dump") {
            out.exportDump = true;
            out.title = "debug · export-dump";
            return out;
        }
        if (sub == "prompts") {
            out.showPrompts = true;
            out.title = "debug · prompts";
            return out;
        }
        if (sub == "dump-prompt") {
            out.dumpPrompts = true;
            out.title = "debug · dump-prompt";
            return out;
        }
        if (sub == "copy-raw") {
            out.copyRaw = true;
            out.title = "debug · copy-raw";
            return out;
        }
        out.title = "debug";
        out.lines = {
            "usage: /debug <subcommand>",
            "  export-chat   write rendered chat view to /tmp",
            "  export-dump   force .leviathan/dev dump (iters/raw/history)",
            "  prompts       show captured iteration prompts",
            "  dump-prompt   write captured prompts to /tmp",
            "  copy-raw      copy raw model output (file fallback)",
        };
        return out;
    }
    // /artifacts — the artifact page (Ctrl-A). With arguments: ~/.pi/agent/bin/art.
    if (command == "/artifacts" || command.rfind("/artifacts ", 0) == 0) {
        out.openArtifacts = true;
        size_t sp = command.find(' ');
        if (sp != std::string::npos)
            out.artifactsArgs = trimCommandText(command.substr(sp + 1));
        out.title = "artifacts";
        return out;
    }
    // /model [provider/model|model] — show or hot-swap cognitive engine.
    if (command == "/model" || command.rfind("/model ", 0) == 0) {
        out.switchModel = true;
        out.title = "model";
        if (command.size() > 7)
            out.modelSpec = trimCommandText(command.substr(7));
        return out;
    }
    // /models [provider] — list providers / models.
    if (command == "/models" || command.rfind("/models ", 0) == 0) {
        out.listModels = true;
        out.title = "models";
        if (command.size() > 8)
            out.modelsProviderArg = trimCommandText(command.substr(8));
        return out;
    }
    if (command == "/login" || command.rfind("/login ", 0) == 0 || command == "/logout" ||
        command.rfind("/logout ", 0) == 0) {
        out.title = command.substr(1, command.find(' ') - 1);
        (out.title == "login" ? out.login : out.logout) = true;
        out.loginArg = trimCommandText(command.substr(1 + out.title.size()));
        return out;
    }
    if (command == "/explain" || command.rfind("/explain ", 0) == 0) {
        out.explainSelection = true;
        out.title = "explain";
        return out;
    }
    if (command == "/cp-all") {
        out.copyAll = true;
        return out;
    }
    if (command == "/new" || command.rfind("/new ", 0) == 0) {
        out.newSession = true;
        out.newAgentArg = command.size() > 4 ? trimCommandText(command.substr(4)) : "";
        out.title = "new session";
        return out;
    }
    if (command == "/stats") {
        out.statsCommand = true;
        out.title = "stats";
        return out;
    }
    if (command == "/doctor") {
        out.doctorCommand = true;
        out.title = "doctor";
        return out;
    }
    if (command == "/undo") {
        out.blockUndo = true;
        out.title = "undo";
        return out;
    }
    if (command == "/redo") {
        out.blockRedo = true;
        out.title = "redo";
        return out;
    }
    if (command == "/expand" || command.rfind("/expand ", 0) == 0) {
        out.expandBlocks = true;
        out.expandArg = command.size() > 7 ? trimCommandText(command.substr(7)) : "all";
        out.title = "expand";
        return out;
    }
    if (command == "/help") {
        out.title = "commands";
        out.lines = {
            "── core ──",
            "/help              show this list",
            "/clear             clear visible transcript",
            "/new [agent]       arm a fresh session (refuses while turn live)",
            "/stats             session + cost/token summary",
            "/doctor            self-check config/providers/manifests/harness",
            "/undo /redo        block-op undo/redo (same as u/U)",
            "/expand [all|none|block]  expand/collapse block bodies",
            "/thoughts          toggle thought rows",
            "/truncate          toggle long-body truncation (pi-like)",
            "/raw               toggle raw stream rows",
            "/explain           explain selected/last block (stages in composer)",
            "/summarize [blocks] summarize selection/last response (stages)",
            "/theme [name]      switch or select graphite / neon",
            "/manifests         inspect active harness surface",
            "/sessions          list recent sessions",
            "/cp-all            copy transcript (file fallback)",
            "/artifacts         fullscreen artifact manager (.artifacts/)",
            "/model [prov/mod]  show or switch provider/model (live)",
            "/models [prov]     list providers / default models",
            "/login [prov]      sign in with your account (grok), or show who is signed in",
            "/logout <prov>     sign out again",
            "/provider <name>   switch provider keeping current/default model",
            "/continue          resume loop silently (no user text injected)",
            "/replay            wipe session + re-run the first prompt",
            "/stop              stop agent loop mid-turn (same as Ctrl-C)",
            "/debug <sub>       dev tools (requires DEV MODE)",
            "/quit              leave chat",
            "── session / context ──",
            "/rename <name>     rename active session",
            "/describe <text>   set active session description",
            "/fork [title]      fork active session",
            "/session [show|id|copy|list|export]  active session metadata/export/yank id",
            "/tree              render session/fork/subagent tree",
            "/context [show|dump|analyze]  state, raw JSON export, or offline/Snap/LLM audit",
            "/compact [light|balanced|aggressive]  set profile + compact now",
            "/trim [on|off|filter|tokens <n>]      trim window/filter",
            "/pin [text|selection]  pin path/selection/inline text",
            "/unpin <path>      unpin context path",
            "/peek <path|ctx://...>  peek context entry",
            "/refs              scan transcript/context for refs",
            "/cost              show session cost / tokens / budget",
            "/budget [usd]      show or set money cap (0=off)",
            "/cwd [path]        show or change working directory",
            "/export [chat|dump]  export markdown or dev dump",
            "/attach <file>     stage file in composer fenced",
            "/ask [question]    ask with pending/selected block context",
            "── model / agents ──",
            "/thinking [minimal|low|medium|high|off]  reasoning level",
            "/max-tokens [n]    show or set max output tokens",
            "/temperature [x]   show or set temperature (0..2)",
            "/tools [list|run <name> [json]]  list/run tools",
            "/agents [list|launch <name>]     list/launch agents",
            "/workflows [list|run <name>]     list/run workflows",
            "/relics [list|probe <name>]      list/probe relics",
            "/feeds [list|sample <name>]      list/sample feeds",
            "── ui / util ──",
            "/settings [section]  open Settings section",
            "/keys              open help / keybind sheet",
            "/field [on|off|next|prev|shader <id|idx>|intensity <pct>|speed <permille>|interval <ms>|alpha <pct>]",
            "/zen               toggle zen mode\n"
            "/git               open git graph overlay (status/branches/commits)",
            "/copy [last|all|selection]  copy transcript text",
            "/search <query>    search transcript lines",
            "/reload [manifests|ui]  reload manifests or UI prefs",
            "/voice status|transcribe|speak  ·  STT/TTS providers",
            "/server            server REST S1 status + serve usage",
            "── keys ──",
            "Tab                complete slash/args to LCP (no cycle)",
            "Ctrl-J/K ↑/↓       traverse completion rows",
            "Ctrl-C / Ctrl-X    stop running turn",
        };
        for (const auto& dynamic : discoverDynamicChatCommands())
            out.lines.push_back(dynamic.name + "  [" + dynamic.kind + "] " + dynamic.description);
        return out;
    }
    if (command == "/manifests") {
        out.title = "active surface";
        out.lines = {
            "manifest  " + (ctx.manifestPath.empty() ? std::string("none") : ctx.manifestPath),
            "harness   " + (ctx.harnessPath.empty() ? std::string("none") : ctx.harnessPath),
            "system    " + (ctx.systemPromptPath.empty() ? std::string("none") : ctx.systemPromptPath),
            "persona   " + (ctx.personaPath.empty() ? std::string("none") : ctx.personaPath),
            "user      " + (ctx.userPath.empty() ? std::string("none") : ctx.userPath),
            "tools     " + std::to_string(ctx.toolCount),
            "feeds     " + std::to_string(ctx.feedCount),
            "relics    " + std::to_string(ctx.relicCount),
            "agents    " + std::to_string(ctx.subAgentCount),
            "dev_mode  " + std::string(ctx.devMode ? "on" : "off"),
        };
        return out;
    }
    if (command == "/sessions") {
        out.title = "sessions";
        session::SessionManager manager;
        auto sessions = manager.list();
        if (sessions.empty()) {
            out.lines = {"no saved sessions"};
        } else {
            for (size_t i = 0; i < sessions.size() && i < 20; ++i) {
                const auto& s = sessions[i];
                out.lines.push_back(s.id + "  " + s.updated + "  " +
                                    std::to_string(s.turnCount) + " turns");
            }
        }
        return out;
    }

    // ── Session / context metadata commands (stateless + SessionManager) ──
    auto matches = [&](const std::string& name, std::string* rest) -> bool {
        if (command == name) {
            if (rest) rest->clear();
            return true;
        }
        if (command.size() > name.size() && command.compare(0, name.size(), name) == 0 &&
            command[name.size()] == ' ') {
            if (rest) *rest = trimCommandText(command.substr(name.size() + 1));
            return true;
        }
        return false;
    };
    auto suffix8 = [](const std::string& id) -> std::string {
        return id.size() > 8 ? id.substr(id.size() - 8) : id;
    };

    {
        std::string arg;
        if (matches("/rename", &arg)) {
            out.title = "rename";
            if (ctx.activeSessionId.empty()) {
                out.lines = {"no active session to rename"};
                return out;
            }
            session::SessionManager manager;
            if (arg.empty()) {
                std::string cur;
                if (manager.exists(ctx.activeSessionId)) {
                    auto s = manager.load(ctx.activeSessionId);
                    auto it = s.metadata.find("name");
                    if (it != s.metadata.end()) cur = it->second;
                }
                out.lines = {std::string("current name: ") + (cur.empty() ? "(none)" : cur),
                             "usage: /rename <name>"};
                return out;
            }
            if (!manager.exists(ctx.activeSessionId)) {
                out.lines = {"active session not on disk: " + ctx.activeSessionId};
                return out;
            }
            bool ok = session::setSessionTitle(manager, ctx.activeSessionId, arg);
            out.lines = {ok ? ("renamed " + suffix8(ctx.activeSessionId) + " → " + arg)
                            : std::string("rename failed")};
            return out;
        }
        if (matches("/describe", &arg)) {
            out.title = "describe";
            if (ctx.activeSessionId.empty()) {
                out.lines = {"no active session to describe"};
                return out;
            }
            session::SessionManager manager;
            if (arg.empty()) {
                std::string cur;
                if (manager.exists(ctx.activeSessionId)) {
                    auto s = manager.load(ctx.activeSessionId);
                    auto it = s.metadata.find("description");
                    if (it != s.metadata.end()) cur = it->second;
                }
                out.lines = {std::string("current description: ") + (cur.empty() ? "(none)" : cur),
                             "usage: /describe <text>  ·  /describe clear"};
                return out;
            }
            if (!manager.exists(ctx.activeSessionId)) {
                out.lines = {"active session not on disk: " + ctx.activeSessionId};
                return out;
            }
            std::string desc = (arg == "clear") ? std::string() : arg;
            bool ok = session::setSessionDescription(manager, ctx.activeSessionId, desc);
            out.lines = {ok ? (desc.empty() ? std::string("description cleared")
                                            : ("described: " + desc))
                            : std::string("describe failed")};
            return out;
        }
        if (matches("/fork", &arg)) {
            out.title = "fork";
            if (ctx.activeSessionId.empty()) {
                out.lines = {"no active session to fork"};
                return out;
            }
            session::SessionManager manager;
            if (!manager.exists(ctx.activeSessionId)) {
                out.lines = {"active session not on disk: " + ctx.activeSessionId};
                return out;
            }
            try {
                std::string newId = session::mintSessionId();
                std::string title = arg.empty() ? ("fork of " + suffix8(ctx.activeSessionId)) : arg;
                Session fork = session::forkSession(manager, ctx.activeSessionId, newId, title);
                out.lines = {"forked " + suffix8(ctx.activeSessionId) + " → " + fork.id,
                             "title: " + title,
                             "active session unchanged — resume the fork from Sessions"};
            } catch (const std::exception& e) {
                out.lines = {std::string("fork failed: ") + e.what()};
            }
            return out;
        }
        if (matches("/session", &arg)) {
            out.title = "session";
            std::string action = arg;
            std::string rest;
            auto sp = action.find(' ');
            if (sp != std::string::npos) {
                rest = trimCommandText(action.substr(sp + 1));
                action = action.substr(0, sp);
            }
            if (action.empty()) action = "show";
            session::SessionManager manager;
            if (action == "list") {
                auto sessions = manager.list();
                if (sessions.empty()) {
                    out.lines = {"no saved sessions"};
                } else {
                    for (size_t i = 0; i < sessions.size() && i < 20; ++i) {
                        const auto& s = sessions[i];
                        std::string mark = (!ctx.activeSessionId.empty() && s.id == ctx.activeSessionId)
                                               ? "* " : "  ";
                        out.lines.push_back(mark + s.id + "  " + s.updated + "  " +
                                            std::to_string(s.turnCount) + " turns");
                    }
                }
                return out;
            }
            if (action == "export") {
                if (ctx.activeSessionId.empty()) {
                    out.lines = {"no active session to export"};
                    return out;
                }
                std::string path = "/tmp/leviathan-session-" + ctx.activeSessionId + ".json";
                bool ok = manager.exportToFile(ctx.activeSessionId, path);
                out.lines = {ok ? ("exported → " + path)
                                : ("export failed (missing/unloadable): " + ctx.activeSessionId)};
                return out;
            }
            if (action == "id") {
                if (ctx.activeSessionId.empty()) {
                    out.lines = {"no active session"};
                } else {
                    out.lines = {ctx.activeSessionId};
                }
                return out;
            }
            if (action == "copy" || action == "yank") {
                if (ctx.activeSessionId.empty()) {
                    out.lines = {"no active session"};
                    return out;
                }
                auto copied = copyText(ctx.activeSessionId, "/tmp/leviathan-yank.txt");
                out.lines = {ctx.activeSessionId,
                             copied.copied ? ("copied session id → " + copied.destination)
                                           : ("copy failed; wrote → " + copied.destination)};
                return out;
            }
            if (action == "show") {
                if (ctx.activeSessionId.empty()) {
                    out.lines = {"no active session"};
                    return out;
                }
                out.lines.push_back("id         " + ctx.activeSessionId);
                out.lines.push_back("ref        " + ctx.activeSessionId);
                auto idCopy = copyText(ctx.activeSessionId, "/tmp/leviathan-yank.txt");
                out.lines.push_back(std::string("yank       ") +
                                    (idCopy.copied ? ("copied → " + idCopy.destination)
                                                   : ("saved → " + idCopy.destination)));
                if (!manager.exists(ctx.activeSessionId)) {
                    out.lines.push_back("state      not on disk yet (armed/lazy)");
                    return out;
                }
                auto s = manager.load(ctx.activeSessionId);
                auto meta = [&](const char* k) {
                    auto it = s.metadata.find(k);
                    return it == s.metadata.end() ? std::string() : it->second;
                };
                out.lines.push_back("title      " + (meta("name").empty() ? "(none)" : meta("name")));
                out.lines.push_back("desc       " + (meta("description").empty() ? "(none)" : meta("description")));
                if (!meta("forked_from").empty())
                    out.lines.push_back("forked_from " + meta("forked_from"));
                out.lines.push_back("agent      " + s.agentName);
                out.lines.push_back("provider   " + s.provider);
                out.lines.push_back("model      " + s.model);
                out.lines.push_back("created    " + s.created);
                out.lines.push_back("updated    " + s.updated);
                out.lines.push_back("records    " + std::to_string(s.records.size()));
                out.lines.push_back("requests   " + std::to_string(s.contextFeeds.size()));
                out.lines.push_back("timeline   " + std::to_string(s.uiTimelineJson.size()) + " bytes");
                return out;
            }
            out.lines = {"usage: /session [show|list|export]"};
            return out;
        }
        if (command == "/tree") {
            out.title = "session tree";
            session::SessionManager manager;
            auto sessions = manager.list();
            if (sessions.empty()) {
                out.lines = {"no saved sessions"};
                return out;
            }
            struct NodeInfo {
                std::string id;
                std::string title;
                std::string parent;
                bool subagent = false;
                std::string subName;
            };
            std::map<std::string, NodeInfo> info;
            for (const auto& s : sessions) {
                NodeInfo n;
                n.id = s.id;
                n.title = s.title.empty() ? std::string() : s.title;
                n.subagent = s.isSubagent();
                n.subName = s.subName;
                if (n.subagent) n.parent = s.parentId;
                try {
                    if (manager.exists(s.id)) {
                        auto loaded = manager.load(s.id);
                        auto it = loaded.metadata.find("forked_from");
                        if (it != loaded.metadata.end() && !it->second.empty())
                            n.parent = it->second;
                        auto nt = loaded.metadata.find("name");
                        if (nt != loaded.metadata.end() && !nt->second.empty())
                            n.title = nt->second;
                    }
                } catch (...) {
                }
                info[s.id] = std::move(n);
            }
            std::map<std::string, std::vector<std::string>> kids;
            std::vector<std::string> roots;
            for (const auto& [id, n] : info) {
                if (!n.parent.empty() && info.count(n.parent) && n.parent != id)
                    kids[n.parent].push_back(id);
                else
                    roots.push_back(id);
            }
            std::set<std::string> visited;
            std::vector<std::string> lines;
            std::function<void(const std::string&, int)> walk = [&](const std::string& id, int depth) {
                if (!visited.insert(id).second || lines.size() >= 80) return;
                const auto& n = info[id];
                std::string line(depth * 2, ' ');
                line += (id == ctx.activeSessionId) ? "* " : "  ";
                line += suffix8(id);
                if (n.subagent) line += " [sub:" + n.subName + "]";
                if (!n.title.empty()) line += "  " + n.title;
                lines.push_back(std::move(line));
                auto it = kids.find(id);
                if (it != kids.end())
                    for (const auto& child : it->second) walk(child, depth + 1);
            };
            for (const auto& r : roots) walk(r, 0);
            // Orphan cycles (defensive): render anything not reached.
            for (const auto& [id, _] : info)
                if (!visited.count(id)) walk(id, 0);
            out.lines = lines;
            return out;
        }
    }

    // ── Commands whose runtime parts live in AgentScene (result flags) ──
    {
        std::string arg;
        if (matches("/context", &arg)) {
            out.showContext = true;
            out.contextArg = arg;
            out.title = "context";
            return out;
        }
        if (matches("/compact", &arg)) {
            out.compactCommand = true;
            out.compactProfile = arg;
            out.title = "compact";
            return out;
        }
        if (matches("/trim", &arg)) {
            out.trimCommand = true;
            out.trimArg = arg;
            out.title = "trim";
            return out;
        }
        if (matches("/pin", &arg)) {
            out.contextPin = true;
            out.pinArg = arg;
            out.title = "pin";
            return out;
        }
        if (matches("/unpin", &arg)) {
            out.contextUnpin = true;
            out.unpinArg = arg;
            out.title = "unpin";
            return out;
        }
        if (matches("/peek", &arg)) {
            out.contextPeek = true;
            out.peekArg = arg;
            out.title = "peek";
            return out;
        }
        if (matches("/refs", nullptr)) {
            out.listRefs = true;
            out.title = "refs";
            return out;
        }
        if (matches("/cost", nullptr)) {
            out.showCost = true;
            out.title = "cost";
            return out;
        }
        if (matches("/budget", &arg)) {
            out.budgetCommand = true;
            out.budgetArg = arg;
            out.title = "budget";
            return out;
        }
        if (matches("/cwd", &arg)) {
            out.cwdCommand = true;
            out.cwdArg = arg;
            out.title = "cwd";
            return out;
        }
        if (matches("/export", &arg)) {
            out.title = "export";
            std::string mode = arg.empty() ? "chat" : arg;
            if (mode == "chat") {
                out.exportChat = true;
            } else if (mode == "dump") {
                out.exportDump = true;
            } else {
                out.handled = true;
                out.title = "export";
                out.lines = {"usage: /export [chat|dump]"};
            }
            return out;
        }
        if (matches("/attach", &arg)) {
            out.attachFile = true;
            out.attachArg = arg;
            out.title = "attach";
            return out;
        }
        if (matches("/ask", &arg)) {
            out.askSubmit = true;
            out.askArg = arg;
            out.title = "ask";
            return out;
        }
        if (matches("/summarize", &arg)) {
            out.summarizeCommand = true;
            out.summarizeArg = arg;
            out.title = "summarize";
            return out;
        }
        if (matches("/provider", &arg)) {
            out.switchProvider = true;
            out.providerArg = arg;
            out.title = "provider";
            return out;
        }
        if (matches("/thinking", &arg)) {
            out.thinkingCommand = true;
            out.thinkingArg = arg;
            out.title = "thinking";
            return out;
        }
        if (matches("/max-tokens", &arg)) {
            out.maxTokensCommand = true;
            out.maxTokensArg = arg;
            out.title = "max-tokens";
            return out;
        }
        if (matches("/temperature", &arg)) {
            out.temperatureCommand = true;
            out.temperatureArg = arg;
            out.title = "temperature";
            return out;
        }
        if (matches("/tools", &arg)) {
            out.toolsCommand = true;
            out.toolsArg = arg;
            out.title = "tools";
            return out;
        }
        if (matches("/agents", &arg)) {
            out.agentsCommand = true;
            out.agentsArg = arg;
            out.title = "agents";
            return out;
        }
        if (matches("/workflows", &arg)) {
            out.workflowsCommand = true;
            out.workflowsArg = arg;
            out.title = "workflows";
            return out;
        }
        if (matches("/relics", &arg)) {
            out.relicsCommand = true;
            out.relicsArg = arg;
            out.title = "relics";
            return out;
        }
        if (matches("/feeds", &arg)) {
            out.feedsCommand = true;
            out.feedsArg = arg;
            out.title = "feeds";
            return out;
        }
        if (matches("/settings", &arg)) {
            out.settingsCommand = true;
            out.settingsArg = arg;
            out.title = "settings";
            return out;
        }
        if (command == "/keys") {
            out.openHelp = true;
            out.title = "keys";
            return out;
        }
        if (matches("/field", &arg)) {
            out.fieldCommand = true;
            out.fieldArg = arg;
            out.title = "field";
            return out;
        }
        if (command == "/zen") {
            out.toggleZen = true;
            out.title = "zen";
            return out;
        }
        if (matches("/git", &arg)) {
            out.openGitGraph = true;
            out.title = "git";
            out.lines = {"git graph · repository status, branches, commits"};
            return out;
        }
        if (matches("/copy", &arg)) {
            out.copyCommand = true;
            out.copyMode = arg.empty() ? "last" : arg;
            out.title = "copy";
            return out;
        }
        if (matches("/search", &arg)) {
            out.searchCommand = true;
            out.searchQuery = arg;
            out.title = "search";
            return out;
        }
        if (matches("/reload", &arg)) {
            out.reloadCommand = true;
            out.reloadTarget = arg.empty() ? "manifests" : arg;
            out.title = "reload";
            return out;
        }
        if (matches("/voice", &arg)) {
            // STT/TTS via the shared voice abstraction (same providers as CLI).
            std::string rest = trimCommandText(arg);
            std::string action, payload;
            auto sp = rest.find(' ');
            if (sp == std::string::npos) {
                action = rest;
            } else {
                action = rest.substr(0, sp);
                payload = trimCommandText(rest.substr(sp + 1));
            }
            if (action.empty() || action == "status" || action == "providers") {
                auto stt = voice::defaultSttOptions();
                auto tts = voice::defaultTtsOptions();
                out.title = "voice";
                out.lines = {"STT  " + stt.provider + "  ·  " + stt.model +
                                 (stt.apiKey.empty() ? "  ·  key missing" : "  ·  key set"),
                             "TTS  " + tts.provider + "  ·  " + tts.model + "  ·  " +
                                 tts.voice +
                                 (tts.apiKey.empty() ? "  ·  key missing" : "  ·  key set"),
                             "usage: /voice transcribe <audio>  ·  /voice speak <text>",
                             "env: LEVIATHAN_STT_* / LEVIATHAN_TTS_* (docs/VOICE.md)"};
                return out;
            }
            if (action == "transcribe" || action == "stt") {
                if (payload.empty()) {
                    out.title = "voice transcribe";
                    out.lines = {"usage: /voice transcribe <audio-file>"};
                    return out;
                }
                auto r = voice::transcribe(payload, {});
                out.title = "voice transcribe";
                if (!r.ok) out.lines = {"failed (" + r.provider + "): " + r.error};
                else out.lines = {r.text};
                return out;
            }
            if (action == "speak" || action == "tts") {
                if (payload.empty()) {
                    out.title = "voice speak";
                    out.lines = {"usage: /voice speak <text>"};
                    return out;
                }
                std::string outPath = "/tmp/leviathan-tts-" +
                                      std::to_string(static_cast<long long>(::getpid())) + ".mp3";
                auto r = voice::synthesize(payload, outPath, {});
                out.title = "voice speak";
                if (!r.ok) out.lines = {"failed (" + r.provider + "): " + r.error};
                else out.lines = {"wrote " + r.text};
                return out;
            }
            out.title = "voice";
            out.lines = {"unknown action", "usage: /voice [status|transcribe <audio>|speak <text>]"};
            return out;
        }
        if (matches("/server", nullptr)) {
            out.title = "server";
            out.lines = {
                "start:   leviathan serve --host 127.0.0.1 --port 8080 [--api-key tok | LEVIATHAN_SERVER_TOKEN]",
                "live:    GET /health · GET /api/v1/self · /api/v1/sessions CRUD/prompt/stream/cancel · /v1/chat/completions",
                "auth:    Bearer token or X-Api-Key (refuses non-loopback bind without token)",
                "pending: WebSocket actor transport, event seq/replay cursors, prompt queues/idempotency",
                "note:    this TUI does not start an in-process listener; use leviathan serve"};
            return out;
        }
    }

    size_t space = command.find(' ');
    std::string commandName = space == std::string::npos ? command : command.substr(0, space);
    std::string arguments = space == std::string::npos ? std::string() : trimCommandText(command.substr(space + 1));
    auto dynamicCommands = discoverDynamicChatCommands();
    if (const auto* dynamic = findDynamicChatCommand(commandName, dynamicCommands)) {
        out.title = dynamic->name;
        out.composerReplacement = expandDynamicChatCommand(*dynamic, arguments);
        return out;
    }

    out.title = "unknown command";
    out.lines = {command, "use /help for available commands"};
    return out;
}

}  // namespace leviathan::ui::chat
