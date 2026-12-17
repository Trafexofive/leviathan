#pragma once
// Persistent chat prompt history.
//
// Format: one prompt per line, with backslash escapes so multi-line prompts
// (Shift+Enter) round-trip through save→load. Backward compatible with the
// legacy one-prompt-per-line files (they contain no escape sequences, so
// unescape is a no-op on old entries).

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace leviathan::ui::chat {

// Per-workspace history (operator nitpick 2026-12-15): the prompt box
// recalls what was typed HERE, not prompts from unrelated project dirs.
// Storage: <config>/leviathan/history/<slug>-<hash>.txt, keyed by the
// canonical launch CWD. The legacy single ~/.leviathan_history stays as a
// read-only seed fallback on first run in a workspace (saves go to the
// per-workspace file, so entries stop cross-pollinating after migration).
inline std::string promptHistoryDir() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0])
        return std::string(xdg) + "/leviathan/history";
    const char* home = std::getenv("HOME");
    return home ? std::string(home) + "/.config/leviathan/history"
                : "/tmp/leviathan-history";
}

inline std::string legacyPromptHistoryPath() {
    const char* home = std::getenv("HOME");
    return home ? std::string(home) + "/.leviathan_history" : "/tmp/.leviathan_history";
}

inline std::string promptHistorySlug(const std::string& cwd) {
    std::string slug;
    for (char c : cwd) {
        unsigned char u = static_cast<unsigned char>(c);
        slug += (std::isalnum(u) || c == '.' || c == '_' || c == '-') ? c : '-';
    }
    while (slug.size() > 1 && slug.front() == '-') slug.erase(slug.begin());
    if (slug.size() > 48) slug = slug.substr(slug.size() - 48);
    if (slug.empty()) slug = "root";
    uint32_t h = 2166136261u;
    for (unsigned char u : cwd) {
        h ^= u;
        h *= 16777619u;
    }
    char buf[16];
    std::snprintf(buf, sizeof(buf), "-%08x", h);
    return slug + buf;
}

inline std::string promptHistoryPathForCwd(const std::string& cwd) {
    std::error_code ec;
    auto canon = std::filesystem::canonical(cwd, ec);
    std::string key = ec ? cwd : canon.string();
    return promptHistoryDir() + "/" + promptHistorySlug(key) + ".txt";
}

inline std::string currentWorkingDir() {
    std::error_code ec;
    auto p = std::filesystem::current_path(ec);
    return ec ? std::string(".") : p.string();
}

// History scope: 0 = per-CWD (default), 1 = global shared across workspaces.
// (A recursive mode — walk parent projects' CWD history — is documented but
// intentionally not implemented yet per operator steer.)
inline int& promptHistoryScopeFlag() {
    static int scope = 0;
    return scope;
}
inline int promptHistoryScope() { return promptHistoryScopeFlag(); }
inline void setPromptHistoryScope(int scope) {
    promptHistoryScopeFlag() = (scope == 1) ? 1 : 0;
}

inline std::string promptHistoryGlobalPath() {
    return promptHistoryDir() + "/global.txt";
}

inline std::string defaultPromptHistoryPath() {
    if (promptHistoryScopeFlag() == 1) return promptHistoryGlobalPath();
    return promptHistoryPathForCwd(currentWorkingDir());
}

inline std::string escapePromptLine(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out += c;
        }
    }
    return out;
}

inline std::string unescapePromptLine(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char n = s[i + 1];
            switch (n) {
                case 'n': out += '\n'; ++i; break;
                case 'r': out += '\r'; ++i; break;
                case 't': out += '\t'; ++i; break;
                case '\\': out += '\\'; ++i; break;
                default: out += s[i]; break;  // lone backslash — keep literal
            }
        } else {
            out += s[i];
        }
    }
    return out;
}

inline std::vector<std::string> loadPromptHistory(const std::string& path = defaultPromptHistoryPath()) {
    std::vector<std::string> history;
    std::ifstream in(path);
    if (!in && path == defaultPromptHistoryPath()) {
        // First run in this workspace: seed from the legacy global file.
        in.open(legacyPromptHistoryPath());
    }
    std::string line;
    while (std::getline(in, line)) {
        std::string entry = unescapePromptLine(line);
        if (!entry.empty() && (history.empty() || history.back() != entry))
            history.push_back(std::move(entry));
    }
    return history;
}

inline bool savePromptHistory(const std::vector<std::string>& history,
                              const std::string& path = defaultPromptHistoryPath(),
                              size_t maxEntries = 500) {
    std::error_code ec;
    auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    std::ofstream out(path + ".tmp", std::ios::trunc);
    if (!out) return false;
    size_t start = history.size() > maxEntries ? history.size() - maxEntries : 0;
    for (size_t i = start; i < history.size(); ++i) {
        std::string line = escapePromptLine(history[i]);
        if (!line.empty()) out << line << '\n';
    }
    out.close();
    if (!out) return false;
    std::filesystem::rename(path + ".tmp", path, ec);
    return !ec;
}

}  // namespace leviathan::ui::chat
