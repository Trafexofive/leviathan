#pragma once
// Composer bang (!cmd / !!cmd) and @path Tab complete. Bounded process::run.

#include <algorithm>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "src/ui/chat/notification.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/utils/process.hpp"

namespace leviathan::ui::chat {

inline std::string trimTrailingWs(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' ||
                          s.back() == '\r'))
        s.pop_back();
    return s;
}

inline std::string trimSubmit(std::string s) { return trimTrailingWs(std::move(s)); }

inline bool runBangCommand(::leviathan::ui::ShellModel& model, const std::string& raw,
                           int timeoutMs = 30000) {
    std::string text = trimSubmit(raw);
    if (text.empty() || text[0] != '!') return false;
    bool insert = text.size() >= 2 && text[1] == '!';
    std::string cmd = insert ? text.substr(2) : text.substr(1);
    while (!cmd.empty() && (cmd.front() == ' ' || cmd.front() == '\t')) cmd.erase(cmd.begin());
    if (cmd.empty()) return false;

    if (model.running) {
        model.dashboard.flashNotice("shell · unavailable during a turn");
        return true;
    }
    if (!model.shellBusyCmd.empty()) {
        model.dashboard.flashNotice("shell · busy: !" + model.shellBusyCmd);
        return true;
    }
    // A command the agent ran can name a secret: filled in here as it was there.
    Json::Value env(Json::objectValue);
    std::string err, ready = cmd;
    std::function<std::string(std::string, bool)> clean = [](std::string s, bool) { return s; };
    if (model.rootAgent) {
        ready = model.rootAgent->secrets().fillShell(cmd, env, err);
        clean = model.rootAgent->secrets().cleaner();
    }
    if (!err.empty()) {
        model.dashboard.flashNotice("shell · " + err);
        return true;
    }
    model.shellBusyCmd = cmd;
    model.shellInsertMode = insert;
    // Consume the bang input immediately so the composer never keeps the
    // executed command around while the shell worker runs.
    model.composer.value.clear();
    model.composer.cursor = 0;
    model.composer.scroll_row = 0;
    model.clearTabCompletion();
    // Keep the tick loop live while the worker runs (notice TTL marks idle
    // skip); drain clears it when the Log row lands.
    model.dashboard.flashNotice("shell · running " + cmd, timeoutMs + 2000);

    // Async: process::run on a worker thread (30s cap, 10 min when a card runs it again). Drain() lands the
    // Log row (+ composer insert for !!) without freezing the TUI.
    auto job = model.shellJob = std::make_shared<SideJob>();
    job->cmd = cmd;
    std::error_code cwdError;
    std::thread([job, ready, env, clean, timeoutMs, wake = model.wakeHook, cwd = std::filesystem::current_path(cwdError).string()]() {
        process::Spec spec;
        spec.shell = true;
        spec.command = ready;
        for (const auto& k : env.getMemberNames()) spec.env[k] = env[k].asString();
        spec.cwd = cwd;
        spec.timeoutMs = timeoutMs;
        spec.maxStdout = 256 * 1024;
        spec.maxStderr = 64 * 1024;
        process::Result pr = process::run(spec);
        std::string out = pr.stdoutText;
        if (!pr.stderrText.empty()) {
            if (!out.empty() && out.back() != '\n') out += '\n';
            out += pr.stderrText;
        }
        if (pr.timedOut) {
            if (!out.empty() && out.back() != '\n') out += '\n';
            out += "[timed out " + std::to_string(timeoutMs / 1000) + "s]";
        }
        job->text = clean(std::move(out), false);
        job->ok = pr.success();
        job->ready.store(true, std::memory_order_release);
        if (wake) wake();
    }).detach();
    return true;
}

inline bool completeAtPath(::leviathan::ui::ShellModel& model, bool reverse) {
    const std::string& v = model.composer.value;
    int cur = std::max(0, std::min(model.composer.cursor, static_cast<int>(v.size())));
    int at = -1;
    for (int i = cur - 1; i >= 0; --i) {
        char c = v[static_cast<size_t>(i)];
        if (c == '@') {
            at = i;
            break;
        }
        if (c == ' ' || c == '\n' || c == '\t') break;
    }
    if (at < 0) return false;
    std::string token = v.substr(static_cast<size_t>(at + 1), static_cast<size_t>(cur - at - 1));
    if (token.find("..") != std::string::npos) return true;

    namespace fs = std::filesystem;
    fs::path prefix(token);
    fs::path dir = prefix.has_parent_path() && !prefix.parent_path().empty()
                       ? prefix.parent_path()
                       : fs::path(".");
    std::string stem = prefix.filename().string();
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) dir = ".";

    std::vector<std::string> matches;
    for (fs::directory_iterator it(dir, ec); it != fs::directory_iterator() && !ec; ++it) {
        std::string name = it->path().filename().string();
        if (name.empty() || name[0] == '.') continue;
        if (stem.empty() || name.rfind(stem, 0) == 0) {
            std::string rel = (dir == ".") ? name : (dir / name).generic_string();
            if (it->is_directory(ec)) rel += "/";
            matches.push_back(rel);
        }
        if (matches.size() > 40) break;
    }
    std::sort(matches.begin(), matches.end());
    if (matches.empty()) return true;

    std::string pick;
    if (matches.size() == 1) {
        pick = matches.front();
    } else {
        if (model.tabMatches != matches) {
            model.tabMatches = matches;
            model.tabMatchIndex = reverse ? static_cast<int>(matches.size()) - 1 : 0;
        } else if (reverse) {
            model.tabMatchIndex =
                (model.tabMatchIndex - 1 + static_cast<int>(matches.size())) %
                static_cast<int>(matches.size());
        } else {
            model.tabMatchIndex = (model.tabMatchIndex + 1) % static_cast<int>(matches.size());
        }
        if (model.tabMatchIndex < 0) model.tabMatchIndex = 0;
        pick = matches[static_cast<size_t>(model.tabMatchIndex)];
    }
    std::string out = v.substr(0, static_cast<size_t>(at + 1)) + pick;
    if (cur < static_cast<int>(v.size())) out += v.substr(static_cast<size_t>(cur));
    model.composer.value = out;
    model.composer.cursor = at + 1 + static_cast<int>(pick.size());
    return true;
}

}  // namespace leviathan::ui::chat
