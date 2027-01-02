// src/core/agent_tool_dispatch.cpp — tool dispatch, ask_tool, script execution
#include "src/protocol/tool_hint.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <unistd.h>

#include "../feeds/feed_engine.hpp"
#include "../tools/ask_protocol.hpp"
#include "../tools/dispatch.hpp"
#include "../utils/ansi.hpp"
#include "../utils/process.hpp"
#include "agent.hpp"
#include "dispatch.hpp"
#include "../manifest/manifest_loader.hpp"
#include "../sandbox/bwrap.hpp"

namespace leviathan {

Json::Value Agent::dispatchAskTool(const Json::Value& params) {
    const Json::Value norm = tools::normalizeAskParams(params);
    std::vector<tools::AskCard> cards;
    std::string bad;
    // A question that can't be asked goes back to the model with the reason,
    // before the operator sees half of it.
    if (!tools::parseAskCards(norm, cards, bad))
        return tools::askFailure("ask_tool: " + bad);

    auto finalize = [&](Json::Value result) -> Json::Value {
        if (!result.isObject())
            return tools::askFailure("ask_tool handler returned non-object result");
        const bool cancelled = result.get("cancelled", false).asBool();
        const bool timedOut = result.get("timed_out", false).asBool();
        const bool success = result.get("success", !cancelled && !timedOut).asBool();
        std::string err = result.get("error", "").asString();
        if (cancelled && err.empty())
            err = "The operator cancelled this question. Don't ask it again: go on without the "
                  "answer, or stop and say what you need.";
        if (timedOut)
            err = "Nobody answered in " + std::to_string(norm["timeout_sec"].asInt()) +
                  " s. Take the safest assumption, say which one you took, and don't ask again.";
        // A typed secret stops here. What goes on is a handle for it.
        for (const auto& c : cards)
            if (c.type == "secret" && result["results"].isObject() && result["results"].isMember(c.id))
                if (const std::string v = tools::askText(result["results"][c.id]); !v.empty())
                    result["results"][c.id] = secrets().keep(c.id, v);
        Json::Value out = tools::askResult(success, cancelled, timedOut, result["results"], err);
        // Partial answers count too, so the model is told what it did get.
        if (success || !out["results"].empty()) {
            out["output"] = tools::askOutput(cards, out["results"]);
            out["_card"] = tools::askTranscript(cards, out["results"]);
        }
        // The error is advice to the model. The operator knows what happened.
        if (!success) {
            const std::string what = cancelled ? "You cancelled this."
                                     : timedOut ? "No answer in " +
                                                      std::to_string(norm["timeout_sec"].asInt()) + " s."
                                                : err;
            const std::string got = out["_card"].isString() ? out["_card"].asString() : "";
            out["_card"] = what + (got.empty() ? "" : "\n" + got);
        }
        return out;
    };

    if (askToolHandler_) {
        try {
            return finalize(askToolHandler_(norm));
        } catch (const std::exception& e) {
            return tools::askFailure(std::string("ask_tool handler failed: ") + e.what());
        }
    }

    // No card to show (headless, or no bridge). The stdin fallback needs a
    // terminal with somebody at it.
    if (!::isatty(STDIN_FILENO)) {
        return tools::askFailure(
            "Nobody is here to answer: this run has no interactive terminal. Take the safest "
            "assumption and say which one you took, or stop and say what you need.");
    }

    auto fn = tools::ToolRegistry::instance().get("ask_tool");
    if (!fn)
        return tools::askFailure("ask_tool requires an interactive ask handler");
    Json::Value parsed;
    Json::CharReaderBuilder reader;
    std::string errs;
    std::istringstream ss(fn(norm));
    if (!Json::parseFromStream(reader, ss, &parsed, &errs))
        return tools::askFailure("ask_tool stdin fallback returned invalid JSON");
    return finalize(parsed);
}

static bool parsedActionIsAskTool(const protocol::ParsedAction& action) {
    return action.type == protocol::ActionType::TOOL && action.name == "ask_tool";
}

static bool isConfigStagingDir(const std::string& dir) {
    std::error_code ec;
    fs::path p = fs::weakly_canonical(dir, ec);
    if (ec)
        p = fs::path(dir);
    return p.filename() == "staging" && !p.parent_path().empty() &&
           p.parent_path().filename() == "config";
}

static std::string shellEscapeArg(const std::string& input) {
    std::string out(1, '\'');
    for (char c : input) {
        if (c == '\'')
            out += "'\\''";
        else
            out += c;
    }
    out += '\'';
    return out;
}

static std::vector<std::string> runtimeArgv(const std::string& runtime, const std::string& entrypoint,
                                            const std::string& inputFile) {
    std::string rt = runtime.empty() ? "python3" : runtime;
    if (rt == "process" || rt == "binary" || rt == "exec" || rt == "direct")
        return {entrypoint, inputFile};
    if (rt == "python")
        rt = "python3";
    return {rt, entrypoint, inputFile};
}

// What a script that failed has to say: its exit code and the end of stderr.
static std::string exitError(const process::Result& pr) {
    std::string err = pr.stderrText;
    while (!err.empty() && std::isspace(static_cast<unsigned char>(err.back())))
        err.pop_back();
    constexpr size_t kTail = 2000;
    if (err.size() > kTail)
        err = "..." + err.substr(err.size() - kTail);
    return "exit code " + std::to_string(pr.exitCode) + (err.empty() ? "" : ": " + err);
}

static Json::Value ensureToolBuilt(const tools::Tool& tool) {
    Json::Value ok;
    ok["success"] = true;
    if (tool.buildCommand().empty())
        return ok;
    if (!tool.buildOutput().empty() && fs::exists(tool.buildOutput()))
        return ok;

    // Never popen a build — an unbounded compile hangs the agent loop.
    process::Spec bspec;
    bspec.shell = true;
    bspec.command = tool.buildCommand();
    bspec.cwd = tool.buildCwd();
    bspec.timeoutMs = 120000;
    bspec.maxStdout = 256 * 1024;
    bspec.maxStderr = 256 * 1024;
    process::Result bpr = process::run(bspec);
    std::string output = bpr.stdoutText + bpr.stderrText;
    int rc = bpr.timedOut ? 124 : bpr.exitCode;
    auto elapsed = bpr.elapsedMs;
    if (rc == 0 && (tool.buildOutput().empty() || fs::exists(tool.buildOutput())))
        return ok;

    Json::Value err;
    err["success"] = false;
    err["error"] = "build failed for tool: " + tool.name();
    err["exit_code"] = rc;
    err["ms"] = (Json::Int64)elapsed;
    err["output"] = output;
    return err;
}

Json::Value Agent::executeToolByName(const std::string& name, const Json::Value& params) {
    protocol::ParsedAction act;
    act.id = "tool-scene";
    act.type = protocol::ActionType::TOOL;
    act.name = name;
    act.params = params;
    return withSecrets(act, [this](const protocol::ParsedAction& ready) { return dispatchTool(ready); });
}

Json::Value Agent::withSecrets(const protocol::ParsedAction& action,
                               const std::function<Json::Value(const protocol::ParsedAction&)>& run) {
    SecretVault& vault = secrets();
    const bool shell = action.type == protocol::ActionType::TOOL && action.name == "exec";
    const bool fetch = action.type == protocol::ActionType::TOOL && action.name == "web_fetch";
    const bool relic = action.type == protocol::ActionType::RELIC;
    const bool can = shell || fetch || relic;
    // To a child agent a handle is a word like any other: it has the same vault.
    const bool talks = action.type == protocol::ActionType::AGENT || action.name == "ask_tool";

    auto refuse = [](const std::string& why) {
        Json::Value r;
        r["success"] = false;
        r["error"] = why;
        return r;
    };
    auto find = [&](bool known) {
        const std::string n = vault.firstIn(action.params, known);
        return n.empty() ? vault.firstIn(action.content, known) : n;
    };
    const std::string used = find(true);
    if (!can && !talks && !used.empty())
        return refuse(action.name + " can't use " + SecretVault::handle(used) + ", so nothing was done. Only exec, "
                      "web_fetch and relic calls are given the value, and only while they run");
    // Sent as it stands it would be a wrong password, and a puzzle.
    if (const std::string gone = can ? find(false) : ""; !gone.empty())
        return refuse("there is no secret \"" + gone + "\" here, so nothing was done. Secrets are kept in memory only, "
                      "until the app closes or the chat is cleared. Ask for it again with a secret card whose id is " + gone);

    protocol::ParsedAction ready = action;
    std::string err;
    Json::Value env(Json::objectValue);
    if (can && !vault.empty()) {
        if (!ready.params.isObject()) ready.params = Json::Value(Json::objectValue);
        // The command, and the text of the tag when that is the command.
        auto command = [&](const std::string& s) { return vault.fillShell(s, env, err); };
        ready.content = shell ? command(action.content) : vault.fill(action.content);
        for (const auto& key : ready.params.getMemberNames()) {
            Json::Value& v = ready.params[key];
            if (shell && v.isString() && (key == "command" || key == "cmd" || key == "input")) v = command(v.asString());
            else if (fetch && v.isString() && key == "url") v = vault.fill(v.asString(), true);
            else vault.fill(v);
        }
        if (!err.empty()) return refuse(err + ". Nothing was run");
        for (const auto& k : env.getMemberNames()) ready.params["env"][k] = env[k];
        if (fetch) ready.params["_has_secret"] = !used.empty();  // see its redirects
    }
    Json::Value result = run(ready);
    if (!vault.empty()) vault.redact(result);
    return result;
}

void Agent::pushPartialToolResult(const std::string& id, const std::string& toolName,
                                  const std::string& whole) {
    const std::string text = secrets().redact(whole, true);
    ProtocolResult pr;
    pr.id = id;
    pr.ok = true;
    pr.summary = text;
    pr.toolName = toolName;
    pr.outputBytes = text.size();
    pr.partial = true;
    protocol_.mutate([&](std::vector<ProtocolEvent>& evs) {
        for (auto it = evs.rbegin(); it != evs.rend(); ++it) {
            if (it->kind == ProtocolEventKind::RESULT && it->result.partial &&
                it->result.id == id) {
                it->result.summary = text;
                it->result.outputBytes = text.size();
                return;
            }
        }
        ProtocolEvent ev;
        ev.kind = ProtocolEventKind::RESULT;
        ev.result = pr;
        evs.push_back(std::move(ev));
    });
}

Json::Value Agent::dispatchTool(const protocol::ParsedAction& action, bool streamLive,
                                const std::function<void()>& nudge) {
    protocol::ParsedAction normalized = action;
    // Generated missing-name fallback: infer a sensible tool from params
    // instead of failing with "__auto_action_N not imported". Optional
    // metadata leniency — only when the model omitted name entirely.
    if (normalized.name.rfind("__auto_action_", 0) == 0 &&
        normalized.params.isObject()) {
        const Json::Value& p = normalized.params;
        auto has = [&](const char* k) {
            return p.isMember(k) && !p[k].isNull() &&
                   (!p[k].isString() || !p[k].asString().empty());
        };
        std::string guess;
        if (has("url")) guess = "web_fetch";
        else if (has("pattern") || has("regex")) guess = "grep";
        else if (has("path") || has("file")) {
            std::string pth = p.get("path", p.get("file", "").asString()).asString();
            std::error_code ec;
            if (!pth.empty() && std::filesystem::is_directory(pth, ec)) guess = "list";
            else if (has("content")) guess = "fs_write";
            else guess = "fs_read";
        } else if (has("command") || has("cmd") || has("argv")) guess = "exec";
        else if (has("content")) guess = "fs_write";
        if (!guess.empty() && tools_.count(guess)) normalized.name = guess;
    }
    auto toolIt = tools_.find(action.name);
    if (action.type == protocol::ActionType::TOOL && toolIt != tools_.end() &&
        !action.content.empty()) {
        if (!normalized.params.isObject())
            normalized.params = Json::Value(Json::objectValue);
        std::string textParam = toolIt->second.textParam();
        if (textParam.empty() && toolIt->second.inputType() == "text")
            textParam = "input";
        if (textParam.empty() && normalized.params.empty() &&
            action.content.find_first_not_of(" \t\n\r") != std::string::npos) {
            // Easy text-only action body for builtin tools: exec accepts
            // "input" as command fallback, so <action name="exec">ls -la</action>
            // works without JSON/YAML.
            textParam = "input";
        }
        if (!textParam.empty() && !normalized.params.isMember(textParam)) {
            normalized.params[textParam] = action.content;
        }
    }

    // ── Sandbox validation (BT04, SB07) — runs FIRST so meta-tools and
    //    context_pin/peek/unpin can't bypass the policy. Guest bind paths are
    //    rewritten to host paths so process-mode binds behave like mounts.
    if (sandboxPolicy_.enabled) {
        Json::StreamWriterBuilder w;
        w["indentation"] = "";
        std::string paramsStr = Json::writeString(w, normalized.params);
        std::string blockReason = sandboxPolicy_.validate(normalized.name, paramsStr);
        if (!blockReason.empty()) {
            Json::Value err;
            err["success"] = false;
            err["error"] = blockReason;
            return err;
        }
        std::string rewritten = sandboxPolicy_.rewritePath(normalized.name, paramsStr);
        if (rewritten != paramsStr) {
            Json::CharReaderBuilder rb;
            std::string errs;
            std::unique_ptr<Json::CharReader> reader(rb.newCharReader());
            Json::Value rewrittenParams;
            if (reader->parse(rewritten.data(), rewritten.data() + rewritten.size(),
                              &rewrittenParams, &errs)) {
                normalized.params = rewrittenParams;
            }
        }
    }

    // The check above sees the first address only; web_fetch checks each redirect.
    if (normalized.name == "web_fetch" && normalized.params.isObject()) {
        normalized.params.removeMember("_allowed_hosts");
        if (sandboxPolicy_.enabled) {
            Json::Value hosts(Json::arrayValue);
            for (const auto& h : sandboxPolicy_.allowedHosts) hosts.append(h);
            if (!sandboxPolicy_.allowedApiHost.empty()) hosts.append(sandboxPolicy_.allowedApiHost);
            normalized.params["_allowed_hosts"] = hosts;
        }
    }

    // Process-mode OS confinement: wrap validated exec calls in bubblewrap
    // when usable (ro root, rw workspace/allowed/binds, private /tmp, net=none
    // unshared, die-with-parent). Falls back to policy-only if unavailable.
    if (normalized.name == "exec" && sandboxPolicy_.enabled &&
        sandboxPolicy_.allowBwrap) {
        normalized.params = sandbox::wrapExecParams(normalized.params, sandboxPolicy_);
    }

    // Manifest opt-in gate: tool implementations may exist in the backend
    // registry, but the active agent can only call tools present in tools_.
    if (normalized.type == protocol::ActionType::TOOL && !tools_.count(normalized.name) &&
        !(normalized.name == "ask_tool" && tools_.empty())) {
        Json::Value err;
        err["success"] = false;
        err["error"] = protocol::toolNotAvailableMessage(normalized.name, normalized.id,
                                                          toolNames(),
                                                          tools::ToolRegistry::instance().has(
                                                              normalized.name));
        err["hint"] = "Use an available tool name exactly. Do not invent tool names.";
        return err;
    }

    // ── Ask tool: interactive dialog bridge. Routed after sandbox validation
    //    and the manifest opt-in gate so ask_tool cannot bypass policy or be
    //    called when the active manifest did not import it (EVAL-MANIFEST-002).
    if (parsedActionIsAskTool(normalized)) {
        return dispatchAskTool(normalized.params);
    }

    // ── Meta-tools: reload manifests, toggle builtins ──
    if (normalized.name == "disable_builtin" || normalized.name == "enable_builtin") {
        return toggleBuiltin(normalized.params, normalized.name == "enable_builtin");
    }
    if (normalized.name == "reload_manifests") {
        Json::Value r;
        bool backup = normalized.params.get("backup", false).asBool();
        r["loaded"] = reloadManifests(backup);
        r["success"] = true;
        return r;
    }

    // ── Meta-tools: context management (need Agent state, can't be in registry) ──
    if (normalized.name == "context_pin") {
        return contextPin(normalized.params.get("path", "").asString(),
                          normalized.params.get("force", false).asBool());
    }
    if (normalized.name == "context_peek") {
        return contextPeek(normalized.params.get("path", "").asString(),
                           normalized.params.get("cycles", 1).asInt(),
                           normalized.params.get("force", false).asBool());
    }
    if (normalized.name == "context_unpin") {
        return contextUnpin(normalized.params.get("path", "").asString());
    }
    if (normalized.name == "context_status" || normalized.name == "context_remaining") {
        return contextStatus();
    }
    if (normalized.name == "context_compact") {
        return contextCompact(normalized.params);
    }
    if (normalized.name == "plan_todo" || normalized.name == "plan") {
        return planTodo(normalized.params);
    }
    if (normalized.name == "apply_patch" || normalized.name == "patch") {
        if (normalized.params.isObject() && !normalized.params.isMember("patch") &&
            !normalized.params.isMember("patch_text") && !action.content.empty()) {
            normalized.params["patch"] = action.content;
        }
        return applyPatch(normalized.params);
    }
    if (normalized.name == "context_yank" || normalized.name == "yank") {
        return contextYank(normalized.params);
    }
    if (normalized.name == "manifest_self" || normalized.name == "self_manifest") {
        return manifestSelf(normalized.params);
    }
    if (normalized.name == "manifest_vcs" || normalized.name == "manifest_version") {
        return manifestVcs(normalized.params);
    }
    if (normalized.name == "manifest_reload" || normalized.name == "hot_reload") {
        return manifestReload(normalized.params);
    }

    // ── Relic dispatch ──
    if (normalized.type == protocol::ActionType::RELIC) {
        return dispatch::dispatchRelic(normalized);
    }

    // Script tools (path-imported, not native)
    auto it = tools_.find(normalized.name);
    if (it != tools_.end() && it->second.isScript() && !it->second.scriptPath().empty()) {
        return executeScriptTool(it->second, normalized.params);
    }

    // Native tools: prefer the agent-local Tool if it is executable (has a
    // callback). Manifest import sometimes grants a schema-only ToolDef
    // (isNative=true, no cb) when registry lookup failed at load time — in
    // that case fall through to tools::dispatch which hits ToolRegistry
    // (registerDefaults). tools_ still gates permission above.
    auto parseToolJson = [](const std::string& raw) -> Json::Value {
        Json::Value parsed;
        Json::CharReaderBuilder reader;
        std::string errs;
        std::istringstream ss(raw);
        if (Json::parseFromStream(reader, ss, &parsed, &errs))
            return parsed;
        Json::Value fallback;
        fallback["success"] = true;
        fallback["output"] = raw;
        return fallback;
    };

    // Live tool-output streaming: every chunk updates a partial RESULT event
    // in place (same action id) so exec/list/grep/etc paint output as it runs.
    std::string partialAccum;
    tools::ToolStreamCallback streamCb;
    if (streamLive) {
        const std::string actionId = normalized.id;
        const std::string toolName = normalized.name;
        streamCb = [this, actionId, toolName, &partialAccum, nudge](
                       const std::string& chunk, bool /*stderrStream*/) {
            if (chunk.empty()) return;
            partialAccum += chunk;
            if (partialAccum.size() > 262144)  // cap live UI buffer (tail)
                partialAccum.erase(0, partialAccum.size() - 262144);
            this->pushPartialToolResult(actionId, toolName, partialAccum);
            if (nudge) nudge();
        };
    }

    if (it != tools_.end()) {
        // For natives without a local callback, do NOT call execute() — it
        // returns "No callback registered". Route through ToolRegistry.
        const tools::Tool& local = it->second;
        if (local.isNative() && !local.isValid()) {
            const tools::Tool* regTool =
                tools::ToolRegistry::instance().findTool(normalized.name);
            std::string raw = regTool ? regTool->execute(normalized.params, streamCb)
                                      : tools::dispatch(normalized.name, normalized.params);
            return parseToolJson(raw);
        }
        std::string raw = local.execute(normalized.params, streamCb);
        // Recover if local execute still reports missing callback.
        if (raw.find("No callback registered for native tool") != std::string::npos) {
            const tools::Tool* regTool =
                tools::ToolRegistry::instance().findTool(normalized.name);
            raw = regTool ? regTool->execute(normalized.params, streamCb)
                          : tools::dispatch(normalized.name, normalized.params);
        }
        return parseToolJson(raw);
    }

    // Not in tools_ map (should have been gated earlier) — last-chance registry.
    if (const tools::Tool* regTool =
            tools::ToolRegistry::instance().findTool(normalized.name)) {
        return parseToolJson(regTool->execute(normalized.params, streamCb));
    }
    if (tools::ToolRegistry::instance().has(normalized.name)) {
        return parseToolJson(tools::dispatch(normalized.name, normalized.params));
    }

    Json::Value err;
    err["success"] = false;
    // Diagnostic: catch the common type/name swap where the model emits
    //   <action type="grep" name="t5">  (type is a tool name, name is an id)
    // and guide the correct form: type="tool" name="grep".
    err["error"] = protocol::toolNotAvailableMessage(normalized.name, normalized.id,
                                                      toolNames());
    return err;
}

Json::Value Agent::executeScriptTool(const tools::Tool& tool, const Json::Value& params) {
    // Synchronous execution — blocks but returns actual output.
    // Contract for manifest script tools (tool.yml runtime + entrypoint):
    //   - params JSON on stdin (primary)
    //   - same JSON also as argv[1] file path (compat)
    //   - stdout should be a JSON object when possible
    std::string toolName = tool.name();
    Json::StreamWriterBuilder wb;
    wb["indentation"] = "";
    std::string paramsJson = Json::writeString(wb, params);
    std::string blockReason = sandboxPolicy_.validate(toolName, paramsJson);
    if (!blockReason.empty()) {
        Json::Value err;
        err["success"] = false;
        err["error"] = blockReason;
        return err;
    }

    Json::Value build = ensureToolBuilt(tool);
    if (!build.get("success", false).asBool())
        return build;

    auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path tmpFile = fs::temp_directory_path() /
                       ("leviathan-tool-" + toolName + "-" + std::to_string(now) + ".json");
    {
        std::ofstream tf(tmpFile);
        tf << paramsJson;
    }

    bool allowAnsi = true;
    auto ansiIt = env_.find("__TOOL_ANSI__");
    if (ansiIt != env_.end() && (ansiIt->second == "false" || ansiIt->second == "0" ||
                                 ansiIt->second == "no" || ansiIt->second == "never"))
        allowAnsi = false;

    // Per-tool timeout from tool.yml, else agent actionTimeoutSec.
    int timeoutSec = tool.timeoutSec() > 0 ? tool.timeoutSec() : config_.actionTimeoutSec;
    if (timeoutSec <= 0)
        timeoutSec = 30;
    if (timeoutSec > 600)
        timeoutSec = 600;
    int timeoutMs = timeoutSec * 1000;

    process::Spec spec;
    spec.shell = false;
    // argv: runtime entrypoint [paramsFile] — scripts may ignore file and use stdin.
    spec.argv = runtimeArgv(tool.scriptRuntime(), tool.scriptPath(), tmpFile.string());
    spec.stdinText = paramsJson;  // primary contract for bash tools that `cat`
    spec.timeoutMs = timeoutMs;
    spec.maxStdout = 1024 * 1024;
    spec.maxStderr = 256 * 1024;
    spec.env = allowAnsi ? std::map<std::string, std::string>{{"FORCE_COLOR", "1"},
                                                              {"CLICOLOR_FORCE", "1"},
                                                              {"TERM", "xterm-256color"}}
                         : std::map<std::string, std::string>{{"NO_COLOR", "1"}, {"TERM", "dumb"}};

    process::Result pr = process::run(spec);
    std::error_code ignored;
    fs::remove(tmpFile, ignored);

    // Prefer structured JSON from stdout (coder tools print a single object).
    {
        std::string out = pr.stdoutText;
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r'))
            out.pop_back();
        Json::Value parsed;
        Json::CharReaderBuilder reader;
        std::string errs;
        std::istringstream ss(out);
        if (!out.empty() && Json::parseFromStream(reader, ss, &parsed, &errs) &&
            parsed.isObject()) {
            if (!parsed.isMember("success"))
                parsed["success"] = pr.success() && (pr.exitCode == 0);
            if (pr.timedOut) {
                parsed["success"] = false;
                if (!parsed.isMember("error"))
                    parsed["error"] = "timed out";
            } else if (pr.exitCode != 0 && !parsed.isMember("error")) {
                parsed["error"] = exitError(pr);
            }
            parsed["_structured"] = true;  // the tool chose these fields: show them all
            parsed["exit_code"] = pr.exitCode;
            if (!parsed.isMember("ms"))  // a tool may measure something itself
                parsed["ms"] = (Json::Int64)pr.elapsedMs;
            if (pr.stdoutTruncated)
                parsed["stdout_truncated"] = true;
            if (!pr.stderrText.empty() && !parsed.isMember("stderr"))
                parsed["stderr"] = pr.stderrText;
            return parsed;
        }
    }

    Json::Value r;
    r["success"] = pr.success() && pr.exitCode == 0 && !pr.timedOut;
    r["exit"] = pr.exitCode;
    r["exit_code"] = pr.exitCode;
    r["signal"] = pr.termSignal;
    r["timed_out"] = pr.timedOut;
    r["ms"] = (Json::Int64)pr.elapsedMs;
    r["stdout"] = pr.stdoutText;
    r["stderr"] = pr.stderrText;
    r["output"] = pr.stdoutText;
    if (!pr.stderrText.empty() && pr.stdoutText.empty())
        r["output"] = pr.stderrText;
    r["stdout_truncated"] = pr.stdoutTruncated;
    r["stderr_truncated"] = pr.stderrTruncated;
    r["truncated"] = pr.stdoutTruncated || pr.stderrTruncated;
    if (pr.timedOut)
        r["error"] = "timed out";
    else if (pr.exitCode != 0)
        r["error"] = exitError(pr);
    return r;
}

}  // namespace leviathan
