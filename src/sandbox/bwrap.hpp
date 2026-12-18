#pragma once
// Process-mode OS confinement via bubblewrap (best-effort, opt-in by policy).
//
// Manifest `sandbox.mode: process` guardrails remain the primary policy; when
// bwrap is installed and user namespaces work, `exec` subprocesses additionally
// run inside a ro-root mount namespace with rw workspace/allowed paths, private
// /tmp, no-network when policy.network == "none", and die-with-parent. If bwrap
// is unavailable/unusable we fall back to policy-only (never break exec).

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "src/sandbox/policy.hpp"

namespace leviathan {
namespace sandbox {

inline bool bwrapUsable() {
    static int cached = -1;
    if (cached >= 0) return cached == 1;
    int rc = std::system("bwrap --ro-bind / / -- true >/dev/null 2>&1");
    cached = (rc == 0) ? 1 : 0;
    return cached == 1;
}

inline std::string bwrapQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

inline bool bwrapPathUnder(const std::string& path, const std::string& root) {
    if (path.empty() || root.empty()) return false;
    if (path == root) return true;
    if (path.size() <= root.size()) return false;
    if (path.compare(0, root.size(), root) != 0) return false;
    return path[root.size()] == '/';
}

// Wrap an already sandbox-validated exec params object so every command/argv
// runs confined. Preserves cwd/stdin/env/timeout/background fields.
inline Json::Value wrapExecParams(const Json::Value& params, const SandboxPolicy& p) {
    if (!params.isObject() || !p.enabled || !p.allowBwrap || !bwrapUsable())
        return params;

    namespace fs = std::filesystem;
    std::error_code ec;
    auto norm = [&](const std::string& pth) {
        fs::path q = fs::weakly_canonical(fs::path(pth), ec);
        return ec ? fs::path(pth).lexically_normal().string() : q.string();
    };

    std::vector<std::string> pre = {"bwrap", "--die-with-parent", "--unshare-pid",
                                    "--ro-bind", "/", "/"};
    // Private /tmp FIRST: workspace/allowed paths may live under /tmp; binding
    // them after the tmpfs keeps them visible and writable.
    pre.push_back("--dev");
    pre.push_back("/dev");
    pre.push_back("--tmpfs");
    pre.push_back("/tmp");
    if (!p.workspace.empty()) {
        const std::string ws = norm(p.workspace);
        if (fs::exists(ws, ec))
            pre.push_back(p.readOnly ? "--ro-bind" : "--bind"), pre.push_back(ws),
                pre.push_back(ws);
    }
    for (const auto& ap : p.allowedPaths) {
        if (ap.empty()) continue;
        const std::string h = norm(ap);
        if (!fs::exists(h, ec)) continue;
        if (!p.workspace.empty() && bwrapPathUnder(h, norm(p.workspace))) continue;
        pre.push_back(p.readOnly ? "--ro-bind" : "--bind");
        pre.push_back(h);
        pre.push_back(h);
    }
    for (const auto& b : p.binds) {
        if (b.host.empty()) continue;
        const std::string h = norm(b.host);
        if (!fs::exists(h, ec)) continue;
        pre.push_back((p.readOnly || b.readOnly) ? "--ro-bind" : "--bind");
        pre.push_back(h);
        pre.push_back(h);
    }
    if (p.network == "none") pre.push_back("--unshare-net");
    pre.push_back("--");

    Json::Value out = params;
    const bool hasArgv = params.isMember("argv") && params["argv"].isArray() &&
                         !params["argv"].empty();
    const bool shell = params.get("shell", !hasArgv).asBool();
    if (hasArgv && !shell) {
        Json::Value arr(Json::arrayValue);
        for (const auto& a : pre) arr.append(a);
        for (const auto& a : params["argv"]) arr.append(a);
        out["argv"] = arr;
        out["shell"] = false;
        out.removeMember("command");
        out.removeMember("cmd");
        out.removeMember("input");
    } else {
        std::string cmd;
        if (params.isMember("command")) cmd = params["command"].asString();
        else if (params.isMember("cmd")) cmd = params["cmd"].asString();
        else if (params.isMember("input")) cmd = params["input"].asString();
        std::string full;
        for (const auto& a : pre) {
            if (!full.empty()) full += ' ';
            full += bwrapQuote(a);
        }
        full += " /bin/sh -c " + bwrapQuote(cmd);
        out["command"] = full;
        out["shell"] = true;
        out.removeMember("argv");
        out.removeMember("cmd");
        out.removeMember("input");
    }
    return out;
}

}  // namespace sandbox
}  // namespace leviathan
