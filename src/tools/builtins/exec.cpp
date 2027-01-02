// src/tools/builtins/exec.cpp — production-grade exec native builtin
#include "exec.hpp"
#include "common.hpp"
#include "exec_bg.hpp"
#include "src/core/run_control.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <map>
#include <vector>

#include "../../utils/process.hpp"

namespace fs = std::filesystem;

namespace leviathan::tools::builtins {

static std::map<std::string, std::string> parseEnv(const Json::Value& p) {
    std::map<std::string, std::string> env;
    if (!p.isMember("env") || !p["env"].isObject())
        return env;
    for (const auto& k : p["env"].getMemberNames())
        env[k] = askText(p["env"][k]);
    return env;
}

static std::string seconds(long ms) {
    return ms % 1000 ? askText(Json::Value(static_cast<double>(ms) / 1000)) : std::to_string(ms / 1000);
}

static Json::Value processResultJson(const process::Result& cap, int timeoutMs) {
    Json::Value r;
    r["success"] = cap.success();
    r["exit_code"] = cap.exitCode;
    r["signal"] = cap.termSignal;
    r["timed_out"] = cap.timedOut;
    r["elapsed_ms"] = static_cast<Json::Int64>(cap.elapsedMs);
    r["stdout_truncated"] = cap.stdoutTruncated;
    r["stderr_truncated"] = cap.stderrTruncated;
    r["truncated"] = cap.stdoutTruncated || cap.stderrTruncated;
    r["stdout_bytes"] = static_cast<Json::UInt64>(cap.stdoutText.size());
    r["stderr_bytes"] = static_cast<Json::UInt64>(cap.stderrText.size());
    r["bytes"] = static_cast<Json::UInt64>(cap.stdoutText.size() + cap.stderrText.size());
    r["stdout"] = cap.stdoutText;
    r["stderr"] = cap.stderrText;
    std::string out = cap.stdoutText;
    if (!out.empty() && out.back() != '\n' && !cap.stderrText.empty()) out += "\n";
    r["output"] = out + cap.stderrText;
    if (cap.cancelled)
        r["error"] = "stopped by the operator";
    else if (cap.timedOut)
        r["error"] = "timed out after " + seconds(timeoutMs) +
                     " s and was killed. Raise timeout (up to 600), or start it with background: true";
    else if (cap.termSignal)
        r["error"] = "killed by signal " + std::to_string(cap.termSignal) + " (" +
                     strsignal(cap.termSignal) + ")";
    else if (cap.exitCode != 0)
        r["error"] = "exit code " + std::to_string(cap.exitCode);
    if (cap.cancelled) r["success"] = false;
    // Silence reads as a broken tool to a model.
    if (out.empty() && cap.stderrText.empty() && cap.success() && !cap.cancelled)
        r["output"] = "(no output)";
    return r;
}

std::string exec(const Json::Value& p) {
    return execStreaming(p, {});
}

std::string execStreaming(const Json::Value& p,
                          const std::function<void(const std::string&, bool)>& stream) {
    process::Spec spec;
    // A list only: the sandbox checks argv[0] of a list, so nothing else may run.
    if (p["argv"].isArray())
        for (const auto& v : p["argv"]) spec.argv.push_back(askText(v));
    const bool hasArgv = !spec.argv.empty();
    spec.command = argStr(p, {"command", "cmd", "input"});
    spec.shell = argBool(p, {"shell"}, !hasArgv);
    if (spec.shell && spec.command.empty())
        return jsonErr(hasArgv ? "shell: true runs command, and there is only argv. Drop shell or send command"
                               : "command is required");
    if (!spec.shell && spec.argv.empty())
        return jsonErr("shell: false runs argv, and there is none. Drop shell or send argv");

    spec.cwd = argStr(p, {"cwd", "workdir"});
    if (!spec.cwd.empty()) {
        std::error_code ec;
        if (!fs::exists(spec.cwd, ec))
            return jsonErr("cwd: " + pathNotFound(spec.cwd));
        if (!fs::is_directory(spec.cwd, ec))
            return jsonErr("cwd is not a folder: " + spec.cwd);
    }
    spec.stdinText = argStr(p, {"stdin"});
    spec.env = parseEnv(p);
    spec.clearEnv = argBool(p, {"clear_env"}, false);
    const bool background = argBool(p, {"background"}, false);
    const bool limited = !arg(p, {"timeout", "timeout_ms"}).isNull();
    // Builds and tests need minutes.
    spec.timeoutMs = argInt(p, {"timeout_ms"}, std::clamp(argInt(p, {"timeout"}, 300), 0, 86400) * 1000);
    // A server started in the background runs until it is stopped.
    spec.timeoutMs = background ? (limited ? std::max(1, spec.timeoutMs) : 0)
                                : std::clamp(spec.timeoutMs, 1, 600000);
    const int maxBytes = std::clamp(argInt(p, {"max_bytes"}, 512 * 1024), 1, 10 * 1024 * 1024);
    spec.maxStdout = static_cast<size_t>(std::clamp(argInt(p, {"max_stdout"}, maxBytes), 1, 10 * 1024 * 1024));
    spec.maxStderr = static_cast<size_t>(std::clamp(argInt(p, {"max_stderr"}, maxBytes), 1, 10 * 1024 * 1024));
    if (stream) {
        spec.onOutput = [&](const char* data, size_t size, bool stderrStream) {
            if (size > 0)
                stream(std::string(data, size), stderrStream);
        };
    }

    if (background) return jsonStr(BackgroundExec::instance().start(spec));
    spec.shouldStop = []() { return !runIsActive(); };
    return jsonStr(processResultJson(process::run(spec), spec.timeoutMs));
}

}  // namespace leviathan::tools::builtins
