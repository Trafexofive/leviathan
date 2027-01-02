// =============================================================================
// agent-lib-LEVIATHAN — Session Manager Implementation
// =============================================================================

#include "manager.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>

#include "../utils/json_io.hpp"

namespace leviathan::session {

// ─── Helpers ──────────────────────────────────────────────────────────
static std::string nowISO() {
    std::time_t t = std::time(nullptr);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", std::gmtime(&t));
    return buf;
}

std::string SessionManager::iso8601() {
    return nowISO();
}

// Cross-process advisory lock (flock on <baseDir>/.lock): process-local mutex
// only protected same-process agents; CLI + TUI or parallel CLIs raced atomic
// temp-renames and lost updates (EVAL2-SESSION-003).
namespace {
class CrossProcessLock {
   public:
    explicit CrossProcessLock(const std::string& baseDir) {
        std::error_code ec;
        std::filesystem::create_directories(baseDir, ec);
        const std::string lockPath = baseDir + "/.lock";
        fd_ = ::open(lockPath.c_str(), O_CREAT | O_RDWR, 0666);
        if (fd_ >= 0) ::flock(fd_, LOCK_EX);
    }
    ~CrossProcessLock() {
        if (fd_ >= 0) {
            ::flock(fd_, LOCK_UN);
            ::close(fd_);
        }
    }
    CrossProcessLock(const CrossProcessLock&) = delete;
    CrossProcessLock& operator=(const CrossProcessLock&) = delete;
   private:
    int fd_ = -1;
};
}  // namespace

static const char* roleStr(SessionRecord::Role r) {
    switch (r) {
        case SessionRecord::USER:
            return "user";
        case SessionRecord::AGENT:
            return "agent";
        case SessionRecord::TOOL_CALL:
            return "tool_call";
        case SessionRecord::TOOL_RESULT:
            return "tool_result";
        case SessionRecord::SYSTEM:
            return "system";
    }
    return "system";
}

static SessionRecord::Role parseRole(const std::string& s) {
    if (s == "user")
        return SessionRecord::USER;
    if (s == "agent")
        return SessionRecord::AGENT;
    if (s == "tool_call")
        return SessionRecord::TOOL_CALL;
    if (s == "tool_result")
        return SessionRecord::TOOL_RESULT;
    return SessionRecord::SYSTEM;
}

// ─── SessionManager ───────────────────────────────────────────────────
SessionManager::SessionManager(const std::string& baseDir)
    : baseDir_(baseDir.empty() ? defaultSessionsDir() : baseDir) {
    // Ensure primary store exists so first save never fails on missing parent.
    std::error_code ec;
    std::filesystem::create_directories(baseDir_, ec);
}

std::string SessionManager::sessionPath(const std::string& id) const {
    std::string safe;
    for (char c : id) {
        if (std::isalnum((unsigned char)c) || c == '-' || c == '_')
            safe += c;
    }
    if (safe.empty())
        safe = "default";
    return baseDir_ + "/" + safe + ".json";
}

static std::string safeSessionFileName(const std::string& id) {
    std::string safe;
    for (char c : id) {
        if (std::isalnum((unsigned char)c) || c == '-' || c == '_')
            safe += c;
    }
    if (safe.empty())
        safe = "default";
    return safe + ".json";
}

static std::string archiveSessionsDir(const std::string& baseDir) {
    return (std::filesystem::path(baseDir).parent_path() / "archive" / "sessions").string();
}

static std::string archiveStateDir(const std::string& baseDir) {
    return (std::filesystem::path(baseDir).parent_path() / "archive" / "state").string();
}

static std::string safeStateStem(const std::string& id) {
    std::string safe;
    for (char c : id) {
        if (std::isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.')
            safe += c;
        else
            safe += '_';
    }
    return safe.empty() ? "default" : safe;
}

static void backupIfExists(const std::filesystem::path& p) {
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) return;
    const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
    std::filesystem::rename(p, p.string() + ".bak-" + std::to_string(stamp), ec);
}

bool SessionManager::isArchived(const std::string& id) const {
    std::lock_guard<std::recursive_mutex> lock(ioMutex());
    std::error_code ec;
    return std::filesystem::exists(
        std::filesystem::path(archiveSessionsDir(baseDir_)) / safeSessionFileName(id), ec);
}

bool SessionManager::archive(const std::string& id) const {
    CrossProcessLock xlock(baseDir_);
    std::lock_guard<std::recursive_mutex> lock(ioMutex());
    std::error_code ec;
    const std::filesystem::path src = sessionPath(id);
    if (!std::filesystem::exists(src, ec)) return false;
    const std::filesystem::path dstDir(archiveSessionsDir(baseDir_));
    std::filesystem::create_directories(dstDir, ec);
    if (ec) return false;
    const std::filesystem::path dst = dstDir / safeSessionFileName(id);
    backupIfExists(dst);
    std::filesystem::rename(src, dst, ec);
    if (ec) return false;
    // Move matching state checkpoint when present (best-effort).
    const std::filesystem::path stateSrc =
        std::filesystem::path(defaultStateDir()) / (safeStateStem(id) + ".json");
    if (std::filesystem::exists(stateSrc, ec)) {
        const std::filesystem::path stateDstDir(archiveStateDir(baseDir_));
        std::filesystem::create_directories(stateDstDir, ec);
        if (!ec) {
            const std::filesystem::path stateDst =
                stateDstDir / (safeStateStem(id) + ".json");
            backupIfExists(stateDst);
            std::filesystem::rename(stateSrc, stateDst, ec);
        }
    }
    return true;
}

bool SessionManager::restore(const std::string& id) const {
    CrossProcessLock xlock(baseDir_);
    std::lock_guard<std::recursive_mutex> lock(ioMutex());
    std::error_code ec;
    const std::filesystem::path src =
        std::filesystem::path(archiveSessionsDir(baseDir_)) / safeSessionFileName(id);
    if (!std::filesystem::exists(src, ec)) return false;
    const std::filesystem::path dst = sessionPath(id);
    if (std::filesystem::exists(dst, ec)) return false;  // never overwrite live
    std::filesystem::create_directories(std::filesystem::path(baseDir_), ec);
    std::filesystem::rename(src, dst, ec);
    if (ec) return false;
    const std::filesystem::path stateSrc =
        std::filesystem::path(archiveStateDir(baseDir_)) / (safeStateStem(id) + ".json");
    if (std::filesystem::exists(stateSrc, ec)) {
        const std::filesystem::path stateDst =
            std::filesystem::path(defaultStateDir()) / (safeStateStem(id) + ".json");
        std::filesystem::create_directories(stateDst.parent_path(), ec);
        if (!ec) {
            backupIfExists(stateDst);
            std::filesystem::rename(stateSrc, stateDst, ec);
        }
    }
    return true;
}

std::vector<SessionManager::SessionInfo> SessionManager::listArchived() const {
    SessionManager archiveMgr(archiveSessionsDir(baseDir_));
    return archiveMgr.list(false);
}

Session SessionManager::load(const std::string& id) const {
    std::lock_guard<std::recursive_mutex> lock(ioMutex());
    std::string path = sessionPath(id);
    Session s;
    s.id = id;
    // Archived sessions remain loadable for export/inspection (restore puts
    // the file back into the active store).
    if (!std::filesystem::exists(path)) {
        std::string archived = archiveSessionsDir(baseDir_) + "/" + safeSessionFileName(id);
        if (std::filesystem::exists(archived)) path = archived;
    }
    // Fallback: legacy CWD-local sessions from before the stable-root fix.
    if (!std::filesystem::exists(path)) {
        std::string legacy = cwdLegacySessionsDir();
        if (!legacy.empty() && legacy != baseDir_) {
            std::string alt = legacy + "/" + safeSessionFileName(id);
            if (std::filesystem::exists(alt))
                path = alt;
        }
    }
    if (!std::filesystem::exists(path))
        return s;
    try {
        std::ifstream f(path);
        Json::Value root;
        f >> root;
        s.id = root.get("id", id).asString();
        s.agentName = root.get("agent_name", "").asString();
        s.model = root.get("model", "").asString();
        s.provider = root.get("provider", "").asString();
        s.created = root.get("created", "").asString();
        s.updated = root.get("updated", "").asString();
        if (root.isMember("records")) {
            for (auto& rv : root["records"]) {
                SessionRecord r;
                r.role = parseRole(rv.get("role", "system").asString());
                r.content = rv.get("content", "").asString();
                r.timestamp = rv.get("timestamp", "").asString();
                r.metadata = rv.get("metadata", "").asString();
                s.records.push_back(r);
            }
        }
        if (root.isMember("metadata")) {
            for (auto& k : root["metadata"].getMemberNames())
                s.metadata[k] = root["metadata"][k].asString();
        }
        if (root.isMember("context_feeds")) {
            for (auto& v : root["context_feeds"])
                s.contextFeeds.push_back(v.asString());
        }
        if (root.isMember("rendered_history")) {
            for (auto& v : root["rendered_history"])
                s.renderedHistory.push_back(v.asString());
        }
        if (root.isMember("ui_timeline")) {
            // Accept array (preferred) or pre-stringified blob.
            if (root["ui_timeline"].isString())
                s.uiTimelineJson = root["ui_timeline"].asString();
            else {
                Json::StreamWriterBuilder w;
                w["indentation"] = "";
                s.uiTimelineJson = Json::writeString(w, root["ui_timeline"]);
            }
        }
        return s;
    } catch (...) {
        return s;
    }
}

void SessionManager::save(const Session& s, bool pretty) const {
    CrossProcessLock xlock(baseDir_);
    std::lock_guard<std::recursive_mutex> lock(ioMutex());
    std::filesystem::create_directories(baseDir_);
    Json::Value root;
    root["id"] = s.id;
    root["agent_name"] = s.agentName;
    root["model"] = s.model;
    root["provider"] = s.provider;
    root["created"] = s.created;
    root["updated"] = s.updated;
    Json::Value recs(Json::arrayValue);
    for (auto& r : s.records) {
        Json::Value rv;
        rv["role"] = roleStr(r.role);
        rv["content"] = r.content;
        rv["timestamp"] = r.timestamp;
        if (!r.metadata.empty())
            rv["metadata"] = r.metadata;
        recs.append(rv);
    }
    root["records"] = recs;
    Json::Value meta(Json::objectValue);
    for (auto& [k, v] : s.metadata)
        meta[k] = v;
    root["metadata"] = meta;
    Json::Value feeds(Json::arrayValue);
    for (auto& f : s.contextFeeds)
        feeds.append(f);
    root["context_feeds"] = feeds;
    Json::Value rh(Json::arrayValue);
    for (auto& l : s.renderedHistory)
        rh.append(l);
    root["rendered_history"] = rh;
    if (!s.uiTimelineJson.empty()) {
        Json::Value tl;
        Json::CharReaderBuilder rb;
        std::string errs;
        std::istringstream iss(s.uiTimelineJson);
        if (Json::parseFromStream(rb, iss, &tl, &errs))
            root["ui_timeline"] = tl;
        else
            root["ui_timeline"] = s.uiTimelineJson;  // raw fallback
    }
    std::string path = sessionPath(s.id);
    std::ofstream f(path + ".tmp");
    f << leviathan::json::stringify(root, pretty);
    f.close();
    std::filesystem::rename(path + ".tmp", path);
}

void SessionManager::remove(const std::string& id) const {
    CrossProcessLock xlock(baseDir_);
    std::lock_guard<std::recursive_mutex> lock(ioMutex());
    std::filesystem::remove(sessionPath(id));
}

bool SessionManager::rename(const std::string& id, const std::string& name) const {
    CrossProcessLock xlock(baseDir_);
    std::lock_guard<std::recursive_mutex> lock(ioMutex());
    std::string path = sessionPath(id);
    std::ifstream in(path);
    if (!in) return false;
    Json::Value root;
    std::string errs;
    if (!Json::parseFromStream(Json::CharReaderBuilder(), in, &root, &errs) ||
        !root.isObject())
        return false;
    if (!root["metadata"].isObject()) root["metadata"] = Json::Value(Json::objectValue);
    if (name.empty()) root["metadata"].removeMember("name");
    else root["metadata"]["name"] = name;
    std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) return false;
        Json::StreamWriterBuilder wb;
        wb["indentation"] = "  ";
        out << Json::writeString(wb, root);
        out.flush();
        if (!out) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    return !ec;
}

bool SessionManager::exists(const std::string& id) const {
    std::lock_guard<std::recursive_mutex> lock(ioMutex());
    if (std::filesystem::exists(sessionPath(id)))
        return true;
    std::string legacy = cwdLegacySessionsDir();
    if (!legacy.empty() && legacy != baseDir_) {
        std::string alt = legacy + "/" + safeSessionFileName(id);
        return std::filesystem::exists(alt);
    }
    return false;
}

Session SessionManager::create(const std::string& id, const std::string& agent,
                               const std::string& model, const std::string& provider) const {
    Session s;
    s.id = id;
    s.agentName = agent;
    s.model = model;
    s.provider = provider;
    s.created = s.updated = nowISO();
    save(s);
    return s;
}

void SessionManager::appendRecord(const std::string& id, const SessionRecord& r) const {
    Session s = load(id);
    s.records.push_back(r);
    s.updated = nowISO();
    save(s);
}

std::vector<SessionManager::SessionInfo> SessionManager::list(bool includeCwdLegacy) const {
    std::lock_guard<std::recursive_mutex> lock(ioMutex());
    std::vector<SessionInfo> result;
    std::set<std::string> seenIds;

    auto ingestDir = [&](const std::string& dir) {
        if (dir.empty() || !std::filesystem::exists(dir))
            return;
        for (auto& e : std::filesystem::directory_iterator(dir)) {
            if (!e.is_regular_file() || e.path().extension() != ".json")
                continue;
            // Vet-fix: each session writes a sibling `<id>.state.json` checkpoint
            // file. List must not double-count that as a separate session.
            {
                std::string fn = e.path().filename().string();
                const std::string suffix = ".state.json";
                if (fn.size() > suffix.size() &&
                    fn.compare(fn.size() - suffix.size(), suffix.size(), suffix) == 0)
                    continue;
            }
            try {
                std::ifstream f(e.path());
                Json::Value root;
                f >> root;
                SessionInfo info;
                info.id = root.get("id", "").asString();
                if (info.id.empty())
                    info.id = e.path().stem().string();
                if (!seenIds.insert(info.id).second)
                    continue;  // primary store wins over legacy CWD
                if (auto sm = info.id.find("__subagent__"); sm != std::string::npos) {
                    info.parentId = info.id.substr(0, sm);
                    info.subName = info.id.substr(sm + 12);  // "__subagent__" is 12 chars
                }
                info.agentName = root.get("agent_name", "").asString();
                info.model = root.get("model", "").asString();
                info.updated = root.get("updated", "").asString();
                // A turn is something you said, not a line of the record.
                for (const auto& r : root["records"])
                    info.turnCount += r.get("role", "").asString() == "user";
                info.hasUiTimeline =
                    root.isMember("ui_timeline") && !root["ui_timeline"].isNull();
                if (root.isMember("metadata") && root["metadata"].isObject() &&
                    root["metadata"].isMember("name") &&
                    root["metadata"]["name"].isString()) {
                    info.title = root["metadata"]["name"].asString();
                }
                if (root.isMember("metadata") && root["metadata"].isObject() &&
                    root["metadata"].isMember("description") &&
                    root["metadata"]["description"].isString()) {
                    info.description = root["metadata"]["description"].asString();
                }
                if (root.isMember("metadata") && root["metadata"].isObject() &&
                    root["metadata"].isMember("forked_from") &&
                    root["metadata"]["forked_from"].isString()) {
                    info.forkedFrom = root["metadata"]["forked_from"].asString();
                }
                if (info.title.empty() && root.isMember("records") &&
                    root["records"].isArray()) {
                    for (const auto& rv : root["records"]) {
                        if (rv.get("role", "").asString() == "user") {
                            std::string body = rv.get("content", "").asString();
                            auto nl = body.find('\n');
                            if (nl != std::string::npos)
                                body = body.substr(0, nl);
                            if (body.size() > 48) {
                                size_t cut = 45;
                                // UTF-8 boundary: never split a codepoint (� bug).
                                while (cut > 0 && cut < body.size() &&
                                       (static_cast<unsigned char>(body[cut]) & 0xC0) == 0x80)
                                    --cut;
                                body = body.substr(0, cut) + "...";
                            }
                            info.title = body;
                            break;
                        }
                    }
                }
                result.push_back(info);
            } catch (...) {
            }
        }
    };

    ingestDir(baseDir_);
    // Also surface leftover project-local sessions so operators don't "lose"
    // history after the stable-root fix. Primary baseDir wins on id clash.
    // Global view (includeCwdLegacy=false) is store-only: identical from any CWD.
    if (includeCwdLegacy) {
        std::string legacy = cwdLegacySessionsDir();
        if (!legacy.empty() && legacy != baseDir_)
            ingestDir(legacy);
    }
    std::sort(result.begin(), result.end(), [](auto& a, auto& b) { return a.updated > b.updated; });
    return result;
}

void SessionManager::prune(const std::string& id, size_t maxRecords) const {
    Session s = load(id);
    if (s.records.size() <= maxRecords)
        return;
    size_t remove = s.records.size() - maxRecords;
    if (!s.records.empty())
        remove = std::min(remove, s.records.size() - 1);
    s.records.erase(s.records.begin() + 1, s.records.begin() + 1 + remove);
    s.updated = nowISO();
    save(s);
}

bool SessionManager::exportToFile(const std::string& id, const std::string& path) const {
    Session s = load(id);
    if (s.records.empty() && s.id.empty())
        return false;
    Json::Value root;
    root["format"] = "leviathan-session-portable";
    root["version"] = "1.0";
    root["id"] = s.id;
    root["agent"] = s.agentName;
    root["model"] = s.model;
    root["provider"] = s.provider;
    root["created"] = s.created;
    root["updated"] = s.updated;
    Json::Value msgs(Json::arrayValue);
    for (auto& r : s.records) {
        Json::Value m;
        m["role"] = roleStr(r.role);
        m["content"] = r.content;
        if (!r.timestamp.empty())
            m["timestamp"] = r.timestamp;
        msgs.append(m);
    }
    root["messages"] = msgs;
    // Faithful backup fields (portable import ignores unknown legacy readers).
    {
        Json::Value meta(Json::objectValue);
        for (auto& [k, v] : s.metadata) meta[k] = v;
        root["metadata"] = meta;
        Json::Value recs(Json::arrayValue);
        for (auto& r : s.records) {
            Json::Value rv;
            rv["role"] = roleStr(r.role);
            rv["content"] = r.content;
            rv["timestamp"] = r.timestamp;
            if (!r.metadata.empty()) rv["metadata"] = r.metadata;
            recs.append(rv);
        }
        root["records"] = recs;
        Json::Value feeds(Json::arrayValue);
        for (auto& f : s.contextFeeds) feeds.append(f);
        root["context_feeds"] = feeds;
        Json::Value rh(Json::arrayValue);
        for (auto& l : s.renderedHistory) rh.append(l);
        root["rendered_history"] = rh;
        if (!s.uiTimelineJson.empty()) {
            Json::Value tl;
            Json::CharReaderBuilder rb;
            std::string errs;
            std::istringstream iss(s.uiTimelineJson);
            if (Json::parseFromStream(rb, iss, &tl, &errs))
                root["ui_timeline"] = tl;
        }
    }
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    std::ofstream f(path);
    f << leviathan::json::stringify(root, /*pretty=*/true);
    return true;
}

Session SessionManager::importFromFile(const std::string& path) const {
    Session s;
    if (!std::filesystem::exists(path))
        return s;
    std::ifstream f(path);
    Json::Value root;
    f >> root;
    s.id = root.get("id", "").asString();
    s.agentName = root.get("agent", root.get("agent_name", "")).asString();
    s.model = root.get("model", "").asString();
    s.provider = root.get("provider", "").asString();
    s.created = root.get("created", "").asString();
    s.updated = root.get("updated", "").asString();
    auto& msgs = root.isMember("messages") ? root["messages"] : root["records"];
    for (auto& mv : msgs) {
        SessionRecord r;
        r.role = parseRole(mv.get("role", "system").asString());
        r.content = mv.get("content", "").asString();
        r.timestamp = mv.get("timestamp", "").asString();
        r.metadata = mv.get("metadata", "").asString();
        s.records.push_back(r);
    }
    if (root.isObject() && root.isMember("metadata") && root["metadata"].isObject()) {
        for (auto& k : root["metadata"].getMemberNames())
            if (root["metadata"][k].isString())
                s.metadata[k] = root["metadata"][k].asString();
    }
    if (root.isObject() && root.isMember("context_feeds") && root["context_feeds"].isArray())
        for (auto& v : root["context_feeds"]) s.contextFeeds.push_back(v.asString());
    if (root.isObject() && root.isMember("rendered_history") && root["rendered_history"].isArray())
        for (auto& v : root["rendered_history"]) s.renderedHistory.push_back(v.asString());
    if (root.isObject() && root.isMember("ui_timeline") && !root["ui_timeline"].isNull()) {
        if (root["ui_timeline"].isString())
            s.uiTimelineJson = root["ui_timeline"].asString();
        else {
            Json::StreamWriterBuilder w;
            w["indentation"] = "";
            s.uiTimelineJson = Json::writeString(w, root["ui_timeline"]);
        }
    }
    save(s);
    return s;
}

// Legacy format
std::vector<SessionRecord> SessionManager::importLegacyHistory(const std::vector<std::string>& h) {
    std::vector<SessionRecord> recs;
    for (auto& line : h) {
        SessionRecord r;
        if (line.rfind("User:", 0) == 0) {
            r.role = SessionRecord::USER;
            r.content = line.substr(6);
        } else if (line.rfind("Agent:", 0) == 0) {
            r.role = SessionRecord::AGENT;
            r.content = line.substr(7);
        } else if (line.rfind("System (Action Result):", 0) == 0) {
            r.role = SessionRecord::TOOL_RESULT;
            r.content = line.substr(23);
        } else if (line.rfind("System:", 0) == 0) {
            r.role = SessionRecord::SYSTEM;
            r.content = line.substr(8);
        } else {
            r.role = SessionRecord::SYSTEM;
            r.content = line;
        }
        // trim
        while (!r.content.empty() && r.content[0] == ' ')
            r.content.erase(0, 1);
        recs.push_back(r);
    }
    return recs;
}

std::vector<std::string> SessionManager::exportLegacyHistory(
    const std::vector<SessionRecord>& recs) {
    std::vector<std::string> h;
    for (auto& r : recs) {
        switch (r.role) {
            case SessionRecord::USER:
                h.push_back("User: " + r.content);
                break;
            case SessionRecord::AGENT:
                h.push_back("Agent: " + r.content);
                break;
            case SessionRecord::TOOL_CALL:
                h.push_back("Tool Call: " + r.content);
                break;
            case SessionRecord::TOOL_RESULT:
                h.push_back("System (Action Result): " + r.content);
                break;
            default:
                h.push_back("System: " + r.content);
                break;
        }
    }
    return h;
}

}  // namespace leviathan::session
