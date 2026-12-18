#pragma once
// Read-only git graph snapshot for the hub overlay (Ctrl-G / palette).
// Uses local git CLI; no network, bounded output, never mutates the repo.

#include <algorithm>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

#include "src/utils/process.hpp"

namespace leviathan {
namespace ui {
namespace model {

struct GitGraphInfo {
    std::vector<std::string> lines;
    bool insideRepo = false;
    std::string branch;
    int changed = 0;
};

inline std::string ggRun(const std::string& cmd, int timeoutMs = 2500) {
    process::Spec spec;
    spec.shell = true;
    spec.command = cmd;
    std::error_code ec;
    spec.cwd = std::filesystem::current_path(ec).string();
    spec.timeoutMs = timeoutMs;
    spec.maxStdout = 256 * 1024;
    spec.maxStderr = 32 * 1024;
    spec.clearEnv = false;
    auto r = process::run(spec);
    return r.stdoutText;
}

inline std::vector<std::string> ggSplitLines(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream in(s);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(line);
    }
    while (!out.empty() && out.back().empty()) out.pop_back();
    return out;
}

inline GitGraphInfo buildGitGraph() {
    GitGraphInfo info;
    auto add = [&](const std::string& s) { info.lines.push_back(s); };
    auto section = [&](const std::string& s) { add(""); add("── " + s + " ──"); };

    std::string inside =
        ggRun("git rev-parse --is-inside-work-tree 2>/dev/null");
    while (!inside.empty() && (inside.back() == '\n' || inside.back() == '\r')) inside.pop_back();
    if (inside != "true") {
        add("Not inside a git repository.");
        add("  cwd: " + std::filesystem::current_path().string());
        add("  Open the hub from a repo checkout or a registered project CWD.");
        return info;
    }
    info.insideRepo = true;
    std::string top = ggRun("git rev-parse --show-toplevel 2>/dev/null");
    while (!top.empty() && (top.back() == '\n' || top.back() == '\r')) top.pop_back();

    section("WORKING TREE");
    auto statusRaw = ggRun("git status --porcelain=v1 --branch 2>/dev/null");
    auto stLines = ggSplitLines(statusRaw);
    std::string branchLine;
    std::vector<std::string> changes;
    for (const auto& l : stLines) {
        if (l.rfind("## ", 0) == 0) branchLine = l.substr(3);
        else if (!l.empty()) changes.push_back(l);
    }
    info.branch = branchLine;
    info.changed = static_cast<int>(changes.size());
    add("  repo: " + (top.empty() ? std::string("(unknown)") : top));
    add("  branch: " + (branchLine.empty() ? std::string("(detached/unknown)") : branchLine));
    add("  changes: " + std::to_string(changes.size()) +
        (changes.empty() ? " (clean working tree)" : " file(s)"));
    for (size_t i = 0; i < changes.size() && i < 24; ++i)
        add("    " + changes[i]);
    if (changes.size() > 24) add("    … +" + std::to_string(changes.size() - 24) + " more");

    section("BRANCHES / HEAD");
    std::string headInfo = ggRun(
        "git log -1 --decorate=short --pretty=format:'%h  %ad  %an  %s' --date=relative 2>/dev/null");
    for (const auto& l : ggSplitLines(headInfo)) add("  HEAD  " + l);
    auto branches = ggSplitLines(ggRun(
        "git for-each-ref --sort=-committerdate --format='%(HEAD) %(refname:short)|%(upstream:track)|%(objectname:short)|%(subject)' refs/heads 2>/dev/null | head -20"));
    if (branches.empty()) add("  (no local branches)");
    for (const auto& b : branches) {
        std::vector<std::string> parts;
        std::string cur;
        for (char c : b) {
            if (c == '|') { parts.push_back(cur); cur.clear(); }
            else cur.push_back(c);
        }
        parts.push_back(cur);
        while (parts.size() < 4) parts.push_back("");
        std::string line = "  " + parts[0] + "  " + parts[2] + "  " + parts[3];
        if (!parts[1].empty()) line += "  " + parts[1];
        add(line);
    }

    section("RECENT GRAPH (all refs)");
    auto graph = ggSplitLines(ggRun(
        "git log --graph --oneline --decorate=short --all --date-order -n 60 2>/dev/null"));
    if (graph.empty()) add("  (no commits yet)");
    for (const auto& l : graph) add("  " + l);

    section("STASHES / REMOTES");
    auto stashes = ggSplitLines(ggRun("git stash list 2>/dev/null"));
    if (stashes.empty()) add("  stash: none");
    else for (const auto& l : stashes) add("  " + l);
    auto remotes = ggSplitLines(ggRun("git remote -v 2>/dev/null | head -8"));
    if (remotes.empty()) add("  remotes: none");
    else for (const auto& l : remotes) add("  " + l);

    section("ACTIONS");
    add("  r      refresh snapshot");
    add("  y      copy graph report");
    add("  Esc/q/Ctrl-G close");
    return info;
}
}  // namespace model
}  // namespace ui
}  // namespace leviathan
