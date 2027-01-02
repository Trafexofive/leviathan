#pragma once
// Dynamic prompt/skill command discovery for chat. No dependency on src/tui.

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "src/manifest/mini_yaml.hpp"

namespace leviathan::ui::chat {

struct DynamicChatCommand {
    std::string name;
    std::string description;
    std::string argumentHint;
    std::string body;
    std::string path;
    std::string kind;                       // skill | prompt | command
    std::vector<std::string> args;          // declared arg names (command manifests)
};

// One row in the stacked slash-completion dropdown.
struct ChatCompletionItem {
    std::string value;        // text inserted into the composer
    std::string description;  // shown to the right
    std::string kind;         // cmd | skill | prompt | arg | history
};

inline std::string trimCommandText(std::string value) {
    size_t first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    size_t last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

inline DynamicChatCommand parseDynamicCommandFile(const std::filesystem::path& path,
                                                   const std::string& fallbackName,
                                                   const std::string& kind) {
    DynamicChatCommand out;
    out.name = "/" + fallbackName;
    out.path = path.string();
    out.kind = kind;
    std::ifstream in(path);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    out.body = text;
    if (text.rfind("---", 0) != 0) return out;
    size_t end = text.find("\n---", 3);
    if (end == std::string::npos) return out;
    std::istringstream front(text.substr(4, end - 4));
    std::string line;
    while (std::getline(front, line)) {
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = trimCommandText(line.substr(0, colon));
        std::string value = trimCommandText(line.substr(colon + 1));
        if (key == "name" && !value.empty()) {
            // Strip leading / and any prior :suffix — we re-apply kind suffix below.
            std::string n = value;
            if (!n.empty() && n[0] == '/') n = n.substr(1);
            auto colon = n.find(':');
            if (colon != std::string::npos) n = n.substr(0, colon);
            out.name = "/" + n;
        } else if (key == "description") out.description = value;
        else if (key == "argument-hint") out.argumentHint = value;
    }
    out.body = trimCommandText(text.substr(end + 5));
    // Canonical suffixes so tab-complete distinguishes skills vs prompts.
    if (out.kind == "skill" && out.name.find(":skill") == std::string::npos)
        out.name += ":skill";
    else if (out.kind == "prompt" && out.name.find(":prompt") == std::string::npos)
        out.name += ":prompt";
    return out;
}

// ── Command manifests (manifests/commands/**/command.yml) ──────────────
// Declarative prompt/macro commands. Schema:
//   kind: command
//   name: deploy            (defaults to parent directory / file stem)
//   description: one line
//   argument_hint: <env> [tag]   (argument-hint accepted too)
//   args: [env, tag]             (arguments accepted too)
//   prompt: |                    (body accepted too)
//     Deploy ${env} with tag ${tag}. Raw: $ARGUMENTS
// Placeholders: $ARGUMENTS/${ARGUMENTS}/{{args}}, ${1}..${N}, ${argname}.
inline std::vector<std::string> extractCommandArgNames(const ManifestYaml::Node& root) {
    std::vector<std::string> out;
    const ManifestYaml::Node* node = ManifestYaml::find(root, "args");
    if (!node) node = ManifestYaml::find(root, "arguments");
    if (!node) return out;
    for (const auto& c : node->children) {
        std::string name;
        if (!c.key.empty() && c.key != "name" && c.key != "-") name = c.key;
        else name = c.value;
        name = trimCommandText(name);
        // Strip a trailing "description" suffix in `- name: foo` already
        // handled by the key/value split above; ignore empties.
        if (!name.empty()) out.push_back(name);
    }
    return out;
}

inline DynamicChatCommand parseCommandManifestFile(const std::filesystem::path& path,
                                                   const std::string& fallbackName) {
    DynamicChatCommand out;
    out.path = path.string();
    out.kind = "command";
    std::ifstream in(path);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.empty()) return out;
    auto root = ManifestYaml::parse(text);
    std::string kind = ManifestYaml::get(root, "kind");
    for (char& c : kind) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (!kind.empty() && kind != "command") return out;
    std::string name = ManifestYaml::get(root, "name");
    if (name.empty()) name = fallbackName;
    if (!name.empty() && name[0] == '/') name = name.substr(1);
    if (name.empty()) return out;
    out.name = "/" + name;
    out.description = ManifestYaml::get(root, "description");
    if (out.description.empty()) out.description = ManifestYaml::get(root, "summary");
    out.argumentHint = ManifestYaml::get(root, "argument_hint");
    if (out.argumentHint.empty()) out.argumentHint = ManifestYaml::get(root, "argument-hint");
    out.args = extractCommandArgNames(root);
    out.body = ManifestYaml::get(root, "prompt");
    if (out.body.empty()) out.body = ManifestYaml::get(root, "body");
    if (out.body.empty()) out.body = ManifestYaml::get(root, "template");
    if (out.body.empty()) return out;  // no executable body → ignore
    out.body = trimCommandText(out.body);
    return out;
}

inline std::vector<DynamicChatCommand> discoverDynamicChatCommands(
    const std::filesystem::path& manifestRoot = "manifests") {
    std::vector<DynamicChatCommand> out;
    auto prompts = manifestRoot / "prompts";
    if (std::filesystem::exists(prompts)) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(prompts)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".md" ||
                entry.path().filename() == "README.md") continue;
            auto cmd = parseDynamicCommandFile(entry.path(), entry.path().stem().string(), "prompt");
            if (cmd.name.find(":prompt") == std::string::npos) cmd.name += ":prompt";
            out.push_back(std::move(cmd));
        }
    }
    auto skills = manifestRoot / "skills";
    if (std::filesystem::exists(skills)) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(skills)) {
            if (!entry.is_regular_file() || entry.path().filename() != "SKILL.md") continue;
            auto cmd = parseDynamicCommandFile(entry.path(),
                                              entry.path().parent_path().filename().string(), "skill");
            if (cmd.name.find(":skill") == std::string::npos) cmd.name += ":skill";
            out.push_back(std::move(cmd));
        }
    }
    auto commands = manifestRoot / "commands";
    if (std::filesystem::exists(commands)) {
        std::error_code ec;
        for (std::filesystem::recursive_directory_iterator it(
                 commands, std::filesystem::directory_options::skip_permission_denied, ec),
             end;
             !ec && it != end; it.increment(ec)) {
            if (it->is_directory(ec)) {
                const std::string d = it->path().filename().string();
                if (!d.empty() && (d[0] == '.' || d == "archive" || d == "versions" ||
                                   d == "node_modules"))
                    it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file(ec)) continue;
            const auto ext = it->path().extension().string();
            if (ext != ".yml" && ext != ".yaml") continue;
            const auto fname = it->path().filename().string();
            if (fname == "README.yml" || fname == "README.yaml") continue;
            std::string fallback =
                (fname == "command.yml" || fname == "command.yaml")
                    ? it->path().parent_path().filename().string()
                    : it->path().stem().string();
            auto cmd = parseCommandManifestFile(it->path(), fallback);
            if (cmd.name.empty() || cmd.body.empty()) continue;
            out.push_back(std::move(cmd));
        }
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    return out;
}

// Split a command argument string into positional tokens. Quotes group words
// (single/double) and backslash escapes the next char inside quotes or out.
inline std::vector<std::string> splitCommandArguments(const std::string& raw) {
    std::vector<std::string> out;
    std::string cur;
    bool inSingle = false, inDouble = false;
    for (size_t i = 0; i < raw.size(); ++i) {
        char c = raw[i];
        if (c == '\\' && i + 1 < raw.size()) {
            cur += raw[++i];
            continue;
        }
        if (!inDouble && c == '\'') {
            inSingle = !inSingle;
            continue;
        }
        if (!inSingle && c == '"') {
            inDouble = !inDouble;
            continue;
        }
        if (!inSingle && !inDouble && std::isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) {
                out.push_back(cur);
                cur.clear();
            }
            continue;
        }
        cur += c;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

inline const DynamicChatCommand* findDynamicChatCommand(
    const std::string& name, const std::vector<DynamicChatCommand>& commands) {
    // Exact first, then bare name match against /foo:skill or /foo:prompt.
    for (const auto& command : commands)
        if (command.name == name) return &command;
    std::string bare = name;
    auto colon = bare.find(':');
    if (colon != std::string::npos) bare = bare.substr(0, colon);
    for (const auto& command : commands) {
        std::string cn = command.name;
        auto c2 = cn.find(':');
        if (c2 != std::string::npos) cn = cn.substr(0, c2);
        if (cn == bare || cn == name) return &command;
    }
    return nullptr;
}

inline std::string expandDynamicChatCommand(const DynamicChatCommand& command,
                                            const std::string& arguments) {
    std::string body = command.body;
    bool replaced = false;
    auto replaceAll = [&](const std::string& marker, const std::string& value) {
        if (marker.empty()) return;
        size_t pos = 0;
        while ((pos = body.find(marker, pos)) != std::string::npos) {
            body.replace(pos, marker.size(), value);
            pos += value.size();
            replaced = true;
        }
    };
    for (const std::string marker : {"$ARGUMENTS", "${ARGUMENTS}", "{{args}}"})
        replaceAll(marker, arguments);
    const auto tokens = splitCommandArguments(arguments);
    // Positional: ${1}..${N}.
    for (size_t i = 0; i < tokens.size() && i < 32; ++i) {
        const std::string n = std::to_string(i + 1);
        replaceAll("${" + n + "}", tokens[i]);
    }
    // Named: ${argname} in declared args order.
    for (size_t i = 0; i < command.args.size(); ++i) {
        const std::string& name = command.args[i];
        if (name.empty()) continue;
        replaceAll("${" + name + "}", i < tokens.size() ? tokens[i] : std::string());
    }
    if (!arguments.empty() && !replaced) body += "\n\nUser arguments: " + arguments;
    return body;
}

// ────────────────────────────────────────────────────────────────────────
// Composer command batching — /skill:x /prompt:y <user text> in one prompt.
//
// Lets the operator load several skills/prompts into a single submit, each
// tag applying the trailing user text as its $ARGUMENTS, then threads a
// plain instruction alongside. This is the prompt-box generalization of the
// single /foo:skill flow: a batch of command tags + one user ask.
// ────────────────────────────────────────────────────────────────────────
struct ComposerBatchToken {
    const DynamicChatCommand* command = nullptr;  // resolved (null if unknown)
    std::string name;       // e.g. "/manifest:skill" (as typed / canonical)
    std::string kind;       // "skill" | "prompt"
    std::string arguments;  // text that followed this tag (trimmed)
    std::string expanded;   // command.body with $ARGUMENTS substituted
    bool resolved = false;
};

struct ComposerBatch {
    std::vector<ComposerBatchToken> commands;  // in input order
    std::string plainText;   // non-tag user text (the core instruction)
    bool anyCommand = false;
    bool allResolved = true;

    bool empty() const { return commands.empty() && plainText.empty(); }
};

// True if `tok` looks like a /name:kind command tag (e.g. "/manifest:skill",
// "/review:prompt", "/bare" — bare /x matches any kind).
inline bool looksLikeCommandTag(const std::string& tok) {
    if (tok.size() < 2 || tok[0] != '/') return false;
    if (tok.find(' ') != std::string::npos) return false;
    // A /-prefixed token with no whitespace is a command candidate. Allow
    // '/name:skill' and bare '/name' (resolved to whichever kind exists).
    return true;
}

// Parse a composer input into a batch of command tags + trailing plain text.
// Each '/name:kind' (or bare '/name') token captures the text up to the next
// tag as its arguments. The remaining non-tag text becomes plainText.
inline ComposerBatch parseComposerBatch(
    const std::string& input,
    const std::vector<DynamicChatCommand>& commands) {
    ComposerBatch batch;
    if (trimCommandText(input).empty()) return batch;

    auto resolve = [&](const std::string& tag) -> const DynamicChatCommand* {
        size_t colon = tag.find(':');
        if (colon == std::string::npos)
            return findDynamicChatCommand(tag, commands);
        std::string left = tag.substr(1, colon - 1);  // before ':' (after '/')
        std::string right = tag.substr(colon + 1);   // after ':'
        // User writes /kind:name (e.g. /skill:manifest); canonical is /name:kind
        // (e.g. /manifest:skill). Try both orientations.
        if (const auto* c = findDynamicChatCommand("/" + right + ":" + left, commands))
            return c;   // /kind:name → /name:kind
        if (const auto* c = findDynamicChatCommand("/" + left + ":" + right, commands))
            return c;   // canonical /name:kind direct
        if (const auto* c = findDynamicChatCommand("/" + right, commands))
            return c;   // bare /name fallback
        return nullptr;
    };

    // Tokenize: split on whitespace but keep /...:kind tags as atomic tokens;
    // everything between tags belongs to the preceding tag's args, unless no
    // tag has started yet (then it's leading plain text).
    std::string currentPlain;
    ComposerBatchToken* cur = nullptr;

    std::istringstream ss(input);
    std::string tok;
    std::vector<std::string> tokens;
    while (ss >> tok) tokens.push_back(tok);

    for (size_t i = 0; i < tokens.size(); ++i) {
        const std::string& tok = tokens[i];
        if (looksLikeCommandTag(tok)) {
            ComposerBatchToken t;
            t.name = tok;
            size_t colon = tok.find(':');
            t.kind = colon == std::string::npos ? "" : tok.substr(colon + 1);
            // Resolve across both /kind:name and /name:kind orientations.
            if (const auto* c = resolve(tok)) {
                t.command = c;
                t.resolved = true;
                t.kind = c->kind;
                t.name = c->name;  // canonical
            }
            if (t.kind.empty() && t.command) t.kind = t.command->kind;
            if (!t.resolved) batch.allResolved = false;
            batch.anyCommand = true;
            batch.commands.push_back(std::move(t));
            cur = &batch.commands.back();
        } else {
            // Free text between two tags → that tag's inline args. Free text
            // after the LAST tag → the primary plain ask (threaded last), not
            // swallowed by the preceding command. A single lone tag keeps its
            // trailing text as $ARGUMENTS for backward compatibility.
            const bool afterLastTag = !batch.commands.empty();
            const bool moreTagsAhead =
                [&]() {
                    for (size_t j = i + 1; j < tokens.size(); ++j)
                        if (looksLikeCommandTag(tokens[j])) return true;
                    return false;
                }();
            if (afterLastTag && !moreTagsAhead && batch.commands.size() > 1) {
                if (!currentPlain.empty()) currentPlain += ' ';
                currentPlain += tok;
            } else if (cur) {
                if (!cur->arguments.empty()) cur->arguments += ' ';
                cur->arguments += tok;
            } else {
                if (!currentPlain.empty()) currentPlain += ' ';
                currentPlain += tok;
            }
        }
    }
    for (auto& t : batch.commands)
        if (t.resolved && t.command)
            t.expanded = expandDynamicChatCommand(*t.command, trimCommandText(t.arguments));
    batch.plainText = trimCommandText(currentPlain);
    return batch;
}

// Compose the batch into a single agent-facing prompt: command bodies first
// (each expanded with its args), then the plain user instruction.
inline std::string composeBatchPrompt(const ComposerBatch& batch) {
    std::ostringstream out;
    for (const auto& t : batch.commands) {
        if (!t.expanded.empty()) {
            if (out.tellp() > 0) out << "\n\n";
            out << t.expanded;
        }
    }
    std::string plain = trimCommandText(batch.plainText);
    if (!plain.empty()) {
        if (out.tellp() > 0) out << "\n\n";
        out << plain;
    }
    return out.str();
}

inline const std::map<std::string, std::string>& builtinChatCommandDescriptions() {
    static const std::map<std::string, std::string> m = {
        // Core / transcript
        {"/help", "show command list"},
        {"/new", "arm a fresh session (optional agent)"},
        {"/stats", "session/cost/token summary"},
        {"/doctor", "config/providers/manifests/harness self-check"},
        {"/undo", "undo last block operator edit"},
        {"/redo", "redo last undone block edit"},
        {"/expand", "expand/collapse block bodies (all|none|block)"},
        {"/clear", "clear visible transcript"},
        {"/thoughts", "toggle thought rows"},
        {"/truncate", "toggle long-body truncation"},
        {"/raw", "toggle raw stream rows"},
        {"/theme", "switch theme: graphite | neon"},
        {"/manifests", "inspect active harness surface"},
        {"/sessions", "list recent sessions"},
        {"/cp-all", "copy transcript"},
        {"/artifacts", "artifacts of this project; with arguments, your art manager"},
        {"/model", "show or switch model (provider/model)"},
        {"/models", "list providers/models (optional provider arg)"},
        {"/login", "sign in with your account: /login grok; alone it shows who is signed in"},
        {"/logout", "sign out again: /logout grok"},
        {"/provider", "switch provider keeping current/default model"},
        {"/continue", "continue last session"},
        {"/replay", "replay first prompt"},
        {"/explain", "explain selected / last block"},
        {"/stop", "stop live turn"},
        {"/quit", "quit"},
        {"/debug", "dev tools: export-chat|export-dump|prompts|dump-prompt|copy-raw"},
        // Session / context
        {"/rename", "rename active session (metadata.name)"},
        {"/describe", "set active session description"},
        {"/fork", "fork active session with optional title"},
        {"/session", "show | id | copy | list | export active session"},
        {"/tree", "render session/fork/subagent tree"},
        {"/context", "show context state | dump raw context JSON for analysis"},
        {"/compact", "set compaction profile + trigger compact (light|balanced|aggressive)"},
        {"/trim", "trim window/filter: on | off | filter | tokens <n>"},
        {"/pin", "pin a path or selected/inline text into context"},
        {"/unpin", "unpin a context path (file or ctx://)"},
        {"/peek", "peek a path or ctx:// address into context"},
        {"/refs", "scan transcript/context for ctx:// and pinned refs"},
        {"/cost", "show session cost / tokens / budget"},
        {"/budget", "show or set session money cap (usd, 0=off)"},
        {"/cwd", "show or change working directory"},
        {"/export", "export chat markdown or dev dump (chat|dump)"},
        {"/attach", "stage a file into composer as a fenced block"},
        {"/ask", "ask with pending/selected block context (submits)"},
        {"/summarize", "summarize selection/last response (stages in composer)"},
        // Model / agents
        {"/thinking", "show or set thinking level (minimal|low|medium|high|off)"},
        {"/max-tokens", "show or set max output tokens"},
        {"/temperature", "show or set sampling temperature (0..2)"},
        {"/tools", "list tools or run <name> [json-params]"},
        {"/agents", "list sub-agents or launch <name>"},
        {"/workflows", "list workflows or run <name>"},
        {"/relics", "list relics or probe <name>"},
        {"/feeds", "list feeds or sample <name>"},
        // UI / util
        {"/settings", "open Settings (optional section: LOOK|CHAT|...)"},
        {"/keys", "open help / keybind sheet"},
        {"/field", "field backdrop: on|off|next|prev|shader|intensity|speed|interval|alpha"},
        {"/zen", "toggle zen mode"},
        {"/git", "open git graph overlay (status/branches/commits)"},
        {"/copy", "copy last | all | selection"},
        {"/search", "search transcript lines"},
        {"/reload", "reload manifests (or ui prefs)"},
        {"/voice", "voice status | transcribe <audio> | speak <text>"},
        {"/server", "server REST S1 status + serve usage"},
    };
    return m;
}

// userFacing: omit debug cmds unless Settings · DEV MODE (or LEVIATHAN_DEV_MODE).
inline std::vector<ChatCompletionItem> completeChatCommandItems(const std::string& prefix,
                                                                bool devMode = false) {
    (void)devMode;
    static const std::vector<std::string> builtins = {
        "/help", "/clear", "/new", "/stats", "/doctor", "/undo", "/redo", "/expand",
        "/thoughts", "/truncate", "/raw", "/theme",
        "/manifests", "/sessions", "/cp-all", "/artifacts", "/model", "/models",
        "/login", "/logout",
        "/continue", "/replay", "/explain", "/stop", "/quit", "/debug",
        "/rename", "/describe", "/fork", "/session", "/tree", "/context",
        "/compact", "/trim", "/pin", "/unpin", "/peek", "/refs", "/cost",
        "/budget", "/cwd", "/export", "/attach", "/ask", "/summarize",
        "/provider", "/thinking", "/max-tokens", "/temperature", "/tools",
        "/agents", "/workflows", "/relics", "/feeds",
        "/settings", "/keys", "/field", "/zen", "/git", "/copy", "/search",
        "/reload", "/voice", "/server",
    };
    std::string p = prefix;
    if (p.empty()) p = "/";
    const auto& desc = builtinChatCommandDescriptions();
    std::vector<ChatCompletionItem> out;
    for (const auto& name : builtins) {
        if (name.rfind(p, 0) != 0) continue;
        auto it = desc.find(name);
        out.push_back({name, it == desc.end() ? std::string() : it->second, "cmd"});
    }
    for (const auto& command : discoverDynamicChatCommands()) {
        if (command.name.rfind(p, 0) != 0) continue;
        std::string d = command.description;
        if (!command.argumentHint.empty())
            d += (d.empty() ? "args: " : " · args: ") + command.argumentHint;
        out.push_back({command.name, d, command.kind.empty() ? "prompt" : command.kind});
    }
    std::sort(out.begin(), out.end(), [](const ChatCompletionItem& a,
                                         const ChatCompletionItem& b) {
        return a.value < b.value;
    });
    out.erase(std::unique(out.begin(), out.end(),
                          [](const ChatCompletionItem& a, const ChatCompletionItem& b) {
                              return a.value == b.value;
                          }),
              out.end());
    return out;
}

// Command-token completion values (compat wrapper for tests/callers).
inline std::vector<std::string> completeChatCommand(const std::string& prefix,
                                                    bool devMode = false) {
    std::vector<std::string> out;
    for (const auto& it : completeChatCommandItems(prefix, devMode))
        out.push_back(it.value);
    return out;
}

// Argument completion (structured): prior invocations of the same /command
// from prompt history (most-recent first, deduped) plus rich suggestions
// (value = arg token, description/kind carried through).
inline std::vector<ChatCompletionItem> completeChatArgItems(
    const std::string& commandToken, const std::string& argPrefix,
    const std::vector<std::string>& history,
    const std::vector<ChatCompletionItem>& suggestions) {
    std::vector<ChatCompletionItem> out;
    if (commandToken.empty() || commandToken[0] != '/') return out;
    std::set<std::string> seen;
    auto push = [&](const ChatCompletionItem& it) {
        if (it.value.empty() || !seen.insert(it.value).second) return;
        if (out.size() < 16) out.push_back(it);
    };
    for (auto it = history.rbegin(); it != history.rend(); ++it) {
        const std::string& line = *it;
        if (line.size() <= commandToken.size()) continue;
        if (line.compare(0, commandToken.size(), commandToken) != 0) continue;
        if (line[commandToken.size()] != ' ' && line[commandToken.size()] != '\t') continue;
        std::string args = trimCommandText(line.substr(commandToken.size() + 1));
        if (args.empty()) continue;
        if (!argPrefix.empty() && args.rfind(argPrefix, 0) != 0) continue;
        push({line, "history · " + args, "history"});
    }
    for (const auto& s : suggestions) {
        if (s.value.empty()) continue;
        if (!argPrefix.empty() && s.value.rfind(argPrefix, 0) != 0) continue;
        std::string desc = s.description.empty() ? s.value : s.description;
        std::string kind = s.kind.empty() ? "arg" : s.kind;
        push({commandToken + " " + s.value, desc, kind});
    }
    return out;
}

// String-suggestion compatibility overload.
inline std::vector<ChatCompletionItem> completeChatArgItems(
    const std::string& commandToken, const std::string& argPrefix,
    const std::vector<std::string>& history,
    const std::vector<std::string>& extraSuggestions = {}) {
    std::vector<ChatCompletionItem> rich;
    rich.reserve(extraSuggestions.size());
    for (const auto& s : extraSuggestions) rich.push_back({s, s, "arg"});
    return completeChatArgItems(commandToken, argPrefix, history, rich);
}

// Longest common prefix of matches — bash/readline first-tab behavior.
inline std::string commonPrefixOf(const std::vector<std::string>& items) {
    if (items.empty()) return {};
    std::string prefix = items.front();
    for (size_t i = 1; i < items.size(); ++i) {
        size_t n = 0;
        while (n < prefix.size() && n < items[i].size() && prefix[n] == items[i][n]) ++n;
        prefix.resize(n);
        if (prefix.empty()) break;
    }
    return prefix;
}

}  // namespace leviathan::ui::chat
