// src/tools/builtins/common.hpp — shared helpers for native builtin tools
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "../../core/types.hpp"
#include "../../core/run_control.hpp"
#include "../../utils/process.hpp"
#include "../ask_protocol.hpp"

namespace leviathan::tools::builtins {

inline std::string jsonStr(const Json::Value& v) {
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    return Json::writeString(w, v);
}

inline std::string jsonErr(const std::string& msg) {
    return jsonStr(ToolResult::fail(msg).toJson());
}

inline std::string jsonOk(const Json::Value& data) {
    Json::Value r;
    r["success"] = true;
    r["result"] = data;
    return jsonStr(r);
}

// ── arguments ────────────────────────────────────────────────────────
// Models send "30" for 30 and "true" for true. Take what the value plainly
// means; jsoncpp's asInt()/asBool() would throw instead. The first key that is
// present wins, so aliases go after the real name.

inline const Json::Value& arg(const Json::Value& p, std::initializer_list<const char*> keys) {
    static const Json::Value none;
    if (p.isObject())
        for (const char* k : keys)
            if (p.isMember(k) && !p[k].isNull()) return p[k];
    return none;
}

inline std::string argStr(const Json::Value& p, std::initializer_list<const char*> keys,
                          const std::string& def = "") {
    const Json::Value& v = arg(p, keys);
    return v.isNull() ? def : askText(v);
}

inline int argInt(const Json::Value& p, std::initializer_list<const char*> keys, int def) {
    double n = 0;
    if (!askNumber(arg(p, keys), n)) return def;
    return static_cast<int>(std::max(-2147483648.0, std::min(2147483647.0, n)));
}

inline bool argBool(const Json::Value& p, std::initializer_list<const char*> keys, bool def) {
    return askFlag(arg(p, keys), def);
}

// A list, or the one string a model sends in its place ("cpp, hpp").
inline std::vector<std::string> argList(const Json::Value& p, std::initializer_list<const char*> keys) {
    std::vector<std::string> out;
    const Json::Value& v = arg(p, keys);
    if (v.isArray()) {
        for (const auto& x : v) out.push_back(askText(x));
    } else if (!v.isNull()) {
        std::string part;
        int brace = 0;  // the comma in "*.{h,cpp}" separates nothing
        for (char c : askText(v) + ",") {
            brace += c == '{' ? 1 : c == '}' ? -1 : 0;
            if (c != ',' || brace > 0) {
                part += c;
                continue;
            }
            if (!askTrim(part).empty()) out.push_back(askTrim(part));
            part.clear();
        }
        if (!askTrim(part).empty()) out.push_back(askTrim(part));
    }
    return out;
}

// ── text for the model ───────────────────────────────────────────────

inline std::string humanBytes(uint64_t n) {
    if (n < 1024) return std::to_string(n) + " B";
    const char* unit[] = {"KB", "MB", "GB"};
    double v = static_cast<double>(n) / 1024;
    int u = 0;
    while (v >= 1024 && u < 2) {
        v /= 1024;
        ++u;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), v < 10 ? "%.1f %s" : "%.0f %s", v, unit[u]);
    return buf;
}

// Bytes that are no text at all. The same test git uses.
inline bool looksBinary(const std::string& s) {
    return s.substr(0, 8000).find('\0') != std::string::npos;
}

// The model reads the text and nothing else of a result, so what was left out,
// and how to get it, has to be in there.
inline std::string note(const std::string& s) { return "[" + s + "]\n"; }

// "path not found", with the nearest names beside it.
inline std::string pathNotFound(const std::string& path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path p(path);
    std::string msg = "path not found: " + path;
    fs::path dir = p.has_parent_path() ? p.parent_path() : fs::path(".");
    if (!fs::is_directory(dir, ec)) {
        while (dir.has_parent_path() && dir != dir.parent_path() && !fs::exists(dir, ec))
            dir = dir.parent_path();
        if (!fs::exists(dir, ec)) dir = ".";
        return msg + " (the folder isn't there either; " + dir.string() + " is the last part that exists)";
    }
    const std::string want = askLower(p.filename().string());
    std::vector<std::pair<size_t, std::string>> near;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string(), low = askLower(name);
        // Edit distance, good enough for a typo or a wrong extension.
        std::vector<size_t> row(low.size() + 1);
        for (size_t j = 0; j <= low.size(); ++j) row[j] = j;
        for (size_t i = 1; i <= want.size(); ++i) {
            size_t diag = row[0];
            row[0] = i;
            for (size_t j = 1; j <= low.size(); ++j) {
                const size_t keep = diag + (want[i - 1] == low[j - 1] ? 0 : 1);
                diag = row[j];
                row[j] = std::min({row[j] + 1, row[j - 1] + 1, keep});
            }
        }
        const size_t d = row[low.size()];
        const bool stem = !want.empty() && fs::path(low).stem() == fs::path(want).stem();
        if (stem || d <= std::max<size_t>(2, want.size() / 4)) near.emplace_back(stem ? 0 : d, name);
    }
    std::sort(near.begin(), near.end());
    for (size_t i = 0; i < near.size() && i < 3; ++i)
        msg += (i ? ", " : ". Close: ") + (p.has_parent_path() ? (p.parent_path() / near[i].second).string()
                                                                : near[i].second);
    if (near.empty()) {
        std::error_code ce;
        msg += " (looked from " + fs::current_path(ce).string() + ")";
    }
    return msg;
}

// A folder's entries, folders first, by name, so two runs say the same thing.
inline bool sortedEntries(const std::filesystem::path& dir,
                          std::vector<std::filesystem::directory_entry>& out) {
    namespace fs = std::filesystem;
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec))
        out.push_back(*it);
    std::sort(out.begin(), out.end(), [](const fs::directory_entry& a, const fs::directory_entry& b) {
        std::error_code e1, e2;
        const bool ad = a.is_directory(e1), bd = b.is_directory(e2);
        if (ad != bd) return ad;
        return a.path().filename().string() < b.path().filename().string();
    });
    return !ec;
}

inline std::string shellEscape(const std::string& input) {
    std::string out(1, '\x27');
    for (char c : input) {
        if (c == '\x27') {
            out += "'\\";
            out += '\x27';
            out += '\x27';
        } else {
            out += c;
        }
    }
    out += '\x27';
    return out;
}

// Dir names list/tree/grep/squeezer never descend into (and list never shows
// as children of a parent). Operator listing `build/` itself still works —
// skip applies to *children* named these, not the requested root.
inline bool skipDirName(const std::string& name) {
    static const char* kSkip[] = {
        ".git",       "build",      "Build",     "cmake-build-debug",
        "cmake-build-release", "node_modules", ".cache", ".leviathan",
        ".artifacts", "sessions",    "state",
        "__pycache__", ".tox",      "target",      "dist",
        ".venv",      "venv",       ".mypy_cache", ".pytest_cache",
        nullptr};
    for (int i = 0; kSkip[i]; ++i)
        if (name == kSkip[i]) return true;
    return false;
}

inline bool skipBinaryExt(const std::string& extRaw) {
    std::string ext = extRaw;
    for (char& c : ext)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const char* kBin[] = {
        ".o", ".a", ".so", ".dylib", ".dll", ".exe", ".bin",
        nullptr};
    for (int i = 0; kBin[i]; ++i)
        if (ext == kBin[i]) return true;
    return false;
}

inline int runCmd(const std::string& cmd, std::string& output, int timeoutSec = 30) {
    process::Spec spec;
    spec.shell = true;
    spec.command = cmd;
    spec.timeoutMs = std::max(1, timeoutSec) * 1000;
    spec.maxStdout = 512 * 1024;
    spec.maxStderr = 256 * 1024;
    spec.shouldStop = []() { return !runIsActive(); };
    process::Result pr = process::run(spec);
    output = pr.stdoutText + pr.stderrText;
    if (pr.timedOut)
        return 124;
    return pr.exitCode;
}

}  // namespace leviathan::tools::builtins
