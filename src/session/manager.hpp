#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — Session Manager
// JSON session files under a STABLE data root (not CWD):
//   $LEVIATHAN_SESSIONS_DIR
//   else $LEVIATHAN_HOME/.leviathan/sessions
//   else $XDG_DATA_HOME/leviathan/sessions
//   else ~/.leviathan/sessions
// LEVIATHAN_HOME is a *parent* root (like $HOME): data lands under
// $LEVIATHAN_HOME/.leviathan — never bare $LEVIATHAN_HOME/sessions, which polluted
// working trees when LEVIATHAN_HOME pointed at a repo.
// Process-local write lock serializes load-merge-save across Agent / UI / atexit.
// =============================================================================

#include <json/json.h>

#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "../core/types.hpp"

namespace leviathan::session {

// Recursive: Agent::saveSession may load() then save() under the same call stack.
inline std::recursive_mutex& ioMutex() {
    static std::recursive_mutex m;
    return m;
}

// Stable leviathan data root — never CWD (CWD changes break sessions across repos).
inline std::filesystem::path leviathanDataRoot() {
    // LEVIATHAN_HOME is the parent of .leviathan (same shape as ~/.leviathan). Bare
    // $LEVIATHAN_HOME/sessions + /state leaked into repos when LEVIATHAN_HOME was
    // set to a project dir — always append the .leviathan subdir.
    if (const char* ch = std::getenv("LEVIATHAN_HOME"); ch && ch[0])
        return std::filesystem::path(ch) / ".leviathan";
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && xdg[0])
        return std::filesystem::path(xdg) / "leviathan";
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home && home[0] ? home : ".") / ".leviathan";
}

inline std::string defaultSessionsDir() {
    if (const char* e = std::getenv("LEVIATHAN_SESSIONS_DIR"); e && e[0])
        return std::string(e);
    return (leviathanDataRoot() / "sessions").string();
}

inline std::string defaultStateDir() {
    if (const char* e = std::getenv("LEVIATHAN_STATE_DIR"); e && e[0])
        return std::string(e);
    return (leviathanDataRoot() / "state").string();
}

// Legacy project-local store (pre-fix). Read fallback only.
inline std::string cwdLegacySessionsDir() {
    std::error_code ec;
    auto p = std::filesystem::current_path(ec) / ".leviathan" / "sessions";
    if (ec)
        return {};
    return p.string();
}

class SessionManager {
   public:
    explicit SessionManager(const std::string& baseDir = "");

    Session load(const std::string& id) const;
    // pretty=false → compact JSON (faster long-session commits).
    void save(const Session& s, bool pretty = false) const;
    void remove(const std::string& id) const;
    // Archive instead of hard delete: moves session JSON + state checkpoint
    // under <data>/archive/{sessions,state}/; hidden from default list.
    bool archive(const std::string& id) const;
    bool restore(const std::string& id) const;
    bool isArchived(const std::string& id) const;
    // Operator rename: sets metadata.name in the session file (atomic).
    bool rename(const std::string& id, const std::string& name) const;
    bool exists(const std::string& id) const;

    struct SessionInfo {
        std::string id;
        std::string agentName;  // runtime agent identity
        std::string title;      // operator display name (metadata.name) or first-prompt snippet
        std::string description; // operator description (metadata.description), optional
        std::string model;
        std::string updated;
        size_t turnCount = 0;
        bool hasUiTimeline = false;
        // Sub-agent sessions are stored as <parentId>__subagent__<subName>.
        // parentId/subName stay empty for root sessions.
        std::string parentId;
        std::string subName;
        std::string forkedFrom;  // fork/branch parent session id (metadata)
        bool isSubagent() const { return !parentId.empty(); }
        bool isFork() const { return !isSubagent() && !forkedFrom.empty(); }
    };
    std::vector<SessionInfo> list(bool includeCwdLegacy = true) const;
    std::vector<SessionInfo> listArchived() const;

    Session create(const std::string& id, const std::string& agent, const std::string& model,
                   const std::string& provider) const;
    void appendRecord(const std::string& id, const SessionRecord& r) const;
    void prune(const std::string& id, size_t maxRecords = 100) const;

    bool exportToFile(const std::string& id, const std::string& path) const;
    Session importFromFile(const std::string& path) const;

    static std::vector<SessionRecord> importLegacyHistory(const std::vector<std::string>& h);
    static std::vector<std::string> exportLegacyHistory(const std::vector<SessionRecord>& recs);
    static std::string iso8601();

    const std::string& baseDir() const {
        return baseDir_;
    }

   private:
    std::string baseDir_;
    std::string sessionPath(const std::string& id) const;
};

}  // namespace leviathan::session
