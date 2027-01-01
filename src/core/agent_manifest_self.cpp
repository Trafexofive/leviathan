// Self-manifest CRUD + local version control (snapshots/blobs/restore) +
// hot reload. Scope is strictly the active agent's own module directory.
#include "agent.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

#include "../manifest/agent_catalog.hpp"
#include "agent_harness.hpp"
#include "../manifest/manifest_loader.hpp"
#include "../manifest/mini_yaml.hpp"
#include "../providers/generic_openai.hpp"

namespace leviathan {

namespace {
namespace fs = std::filesystem;

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string idStamp() {
    static std::atomic<int> counter{0};
    return std::to_string(nowMs()) + "-" + std::to_string(counter.fetch_add(1));
}

bool isUnder(const fs::path& root, const fs::path& p) {
    std::string r = root.string();
    std::string q = p.string();
    if (q == r) return true;
    if (q.size() <= r.size()) return false;
    return q.compare(0, r.size(), r) == 0 && q[r.size()] == '/';
}

fs::path moduleRootOf(const AgentConfig& cfg, std::string& err) {
    if (cfg.manifestPath.empty()) {
        err = "no active manifest module (config.manifestPath is empty)";
        return {};
    }
    std::error_code ec;
    fs::path mp = fs::weakly_canonical(fs::path(cfg.manifestPath), ec);
    if (ec || !fs::is_regular_file(mp, ec)) {
        err = "active manifest not found: " + cfg.manifestPath;
        return {};
    }
    return mp.parent_path();
}

bool resolveInside(const fs::path& root, const std::string& rel, fs::path& out,
                   std::string& err, bool allowEmpty = false) {
    if (rel.empty()) {
        if (allowEmpty) { out = root; return true; }
        err = "path is required";
        return false;
    }
    fs::path rp(rel);
    if (rp.is_absolute()) {
        err = "path must be relative to the manifest module";
        return false;
    }
    // Reject traversal segments up front (also covers non-existent paths).
    for (const auto& part : rp) {
        if (part == "..") {
            err = "path traversal (..) is not allowed";
            return false;
        }
    }
    std::error_code ec;
    fs::path cand = (root / rp).lexically_normal();
    fs::path checkParent = fs::exists(cand, ec) ? cand : cand.parent_path();
    while (!fs::exists(checkParent, ec) && checkParent.has_parent_path() &&
           checkParent != checkParent.parent_path())
        checkParent = checkParent.parent_path();
    fs::path canonParent = fs::weakly_canonical(checkParent, ec);
    if (ec) {
        err = "cannot resolve path: " + rel;
        return false;
    }
    fs::path finalPath;
    if (fs::exists(cand, ec)) {
        finalPath = fs::weakly_canonical(cand, ec);
        if (ec) finalPath = cand;
    } else {
        // canonicalize existing parent then append the remaining segments
        fs::path canonCand = fs::weakly_canonical(cand, ec);
        finalPath = ec ? cand : canonCand;
    }
    if (!isUnder(root, finalPath) || !isUnder(root, canonParent)) {
        err = "path escapes the manifest module: " + rel;
        return false;
    }
    out = finalPath;
    return true;
}

std::string readFileAll(const fs::path& p, size_t maxBytes = 4 * 1024 * 1024) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (s.size() > maxBytes) s.resize(maxBytes);
    return s;
}

bool writeFileAtomic(const fs::path& target, const std::string& content, std::string& err) {
    std::error_code ec;
    if (target.has_parent_path()) fs::create_directories(target.parent_path(), ec);
    const std::string tmp = target.string() + ".tmp-leviathan-" + std::to_string(nowMs());
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            err = "cannot write temp file for " + target.string();
            return false;
        }
        out << content;
        if (!out.good()) {
            err = "write failed for " + target.string();
            return false;
        }
    }
    fs::rename(tmp, target, ec);
    if (ec) {
        fs::remove(tmp, ec);
        err = "rename failed: " + ec.message();
        return false;
    }
    return true;
}

bool strictAgentRoot(const std::string& content, std::string& err) {
    auto root = ManifestYaml::parse(content);
    std::string kind = ManifestYaml::get(root, "kind");
    if (!kind.empty() && kind != "Agent") {
        err = "invalid agent.yml: kind must be Agent (got " + kind + ")";
        return false;
    }
    std::string nm = ManifestYaml::get(root, "name");
    if (nm.empty() || nm.find_first_of("[{]") != std::string::npos ||
        nm.find_first_of("]}") != std::string::npos || nm == "~" || nm == "null") {
        err = "invalid agent.yml: missing or malformed name";
        return false;
    }
    return true;
}

bool validateYamlFile(const fs::path& path, const std::string& content, std::string& err) {
    const std::string name = path.filename().string();
    const bool yml = (name.size() >= 4 && name.substr(name.size() - 4) == ".yml") ||
                     (name.size() >= 5 && name.substr(name.size() - 5) == ".yaml");
    if (!yml) return true;
    auto root = ManifestYaml::parse(content);
    std::string kind = ManifestYaml::get(root, "kind");
    if (name == "agent.yml" || kind == "Agent") {
        if (!strictAgentRoot(content, err)) return false;
    }
    if (name == "agent.yml") {
        std::error_code dec;
        fs::create_directories(path.parent_path(), dec);
        const std::string tmp = path.string() + ".validate-" + std::to_string(nowMs()) + ".yml";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) { err = "cannot write validation temp"; return false; }
            out << content;
        }
        try {
            auto cfg = ManifestLoader::loadAgentConfig(tmp);
            if (cfg.name.empty()) {
                std::error_code ec; fs::remove(tmp, ec);
                err = "invalid agent.yml: empty agent name";
                return false;
            }
        } catch (const std::exception& e) {
            std::error_code ec; fs::remove(tmp, ec);
            err = std::string("invalid agent.yml: ") + e.what();
            return false;
        }
        std::error_code ec; fs::remove(tmp, ec);
        return true;
    }
    if (kind == "Tool" || name == "tool.yml") {
        std::error_code dec;
        fs::create_directories(path.parent_path(), dec);
        const std::string tmp = path.string() + ".validate-" + std::to_string(nowMs()) + ".yml";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) { err = "cannot write validation temp"; return false; }
            out << content;
        }
        try {
            auto schema = ManifestLoader::loadToolManifest(tmp);
            if (schema.name.empty()) {
                std::error_code ec; fs::remove(tmp, ec);
                err = "invalid tool.yml: missing tool name";
                return false;
            }
        } catch (const std::exception& e) {
            std::error_code ec; fs::remove(tmp, ec);
            err = std::string("invalid tool.yml: ") + e.what();
            return false;
        }
        std::error_code ec; fs::remove(tmp, ec);
        return true;
    }
    if (kind == "Agent" && ManifestYaml::get(root, "name").empty()) {
        err = "invalid Agent manifest: missing name";
        return false;
    }
    return true;
}

struct VcsFile {
    std::string path;
    bool existed = false;
};

// Per-mutation blob entry (files copied before write/delete/patch).
bool vcsRecord(const fs::path& module, const std::string& action, const std::string& reason,
               const std::vector<std::string>& rels, std::string& entryId, std::string& err) {
    entryId = idStamp();
    fs::path entryDir = module / ".manifest-vcs" / "entries" / entryId;
    std::error_code ec;
    fs::create_directories(entryDir / "blobs", ec);
    Json::Value meta(Json::objectValue);
    meta["id"] = entryId;
    meta["action"] = action;
    meta["reason"] = reason;
    meta["timestamp_ms"] = static_cast<Json::Int64>(nowMs());
    Json::Value files(Json::arrayValue);
    for (const auto& rel : rels) {
        fs::path src = module / rel;
        VcsFile f;
        f.path = rel;
        f.existed = fs::is_regular_file(src, ec);
        if (f.existed) {
            fs::path dst = entryDir / "blobs" / rel;
            fs::create_directories(dst.parent_path(), ec);
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                err = "vcs backup failed for " + rel + ": " + ec.message();
                return false;
            }
        }
        Json::Value jf(Json::objectValue);
        jf["path"] = rel;
        jf["existed"] = f.existed;
        files.append(jf);
    }
    meta["files"] = files;
    {
        std::ofstream out(entryDir / "meta.json", std::ios::binary | std::ios::trunc);
        if (!out) {
            err = "cannot write vcs metadata";
            return false;
        }
        Json::StreamWriterBuilder w;
        w["indentation"] = "  ";
        out << Json::writeString(w, meta);
    }
    return true;
}

bool vcsSnapshot(const fs::path& module, const std::string& label, std::string& snapId,
                 int& fileCount, std::string& err) {
    snapId = idStamp();
    fs::path snapDir = module / ".manifest-vcs" / "snapshots" / snapId;
    fs::path dataDir = snapDir / "files";
    std::error_code ec;
    fs::create_directories(dataDir, ec);
    Json::Value files(Json::arrayValue);
    fileCount = 0;
    static const std::set<std::string> skipDirs = {".manifest-vcs", ".trash", ".git",
                                                   "__pycache__", "node_modules"};
    for (auto it = fs::recursive_directory_iterator(
             module, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        if (it->is_directory()) {
            if (skipDirs.count(it->path().filename().string()))
                it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file()) continue;
        std::string rel = fs::relative(it->path(), module, ec).generic_string();
        if (rel.empty() || rel.find(".manifest-vcs/") == 0 || rel.find(".trash/") == 0)
            continue;
        std::string bn = it->path().filename().string();
        if (bn.rfind(".bak-", 0) != std::string::npos ||
            bn.find(".tmp-leviathan-") != std::string::npos ||
            bn.find(".validate-") != std::string::npos)
            continue;
        fs::path dst = dataDir / rel;
        fs::create_directories(dst.parent_path(), ec);
        fs::copy_file(it->path(), dst, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            err = "snapshot failed copying " + rel + ": " + ec.message();
            return false;
        }
        files.append(rel);
        ++fileCount;
    }
    Json::Value meta(Json::objectValue);
    meta["id"] = snapId;
    meta["label"] = label;
    meta["timestamp_ms"] = static_cast<Json::Int64>(nowMs());
    meta["files"] = files;
    std::ofstream out(snapDir / "meta.json", std::ios::binary | std::ios::trunc);
    if (!out) { err = "cannot write snapshot metadata"; return false; }
    Json::StreamWriterBuilder w;
    w["indentation"] = "  ";
    out << Json::writeString(w, meta);
    return true;
}

Json::Value readJsonFile(const fs::path& p) {
    Json::Value v;
    std::ifstream in(p);
    if (!in) return v;
    Json::CharReaderBuilder rb;
    std::string errs;
    Json::parseFromStream(rb, in, &v, &errs);
    return v;
}

}  // namespace

// ── manifest_self: CRUD own module ──────────────────────────────────────────
Json::Value Agent::manifestSelf(const Json::Value& params) {
    Json::Value r(Json::objectValue);
    r["success"] = false;
    std::string err;
    fs::path module = moduleRootOf(config_, err);
    if (module.empty()) { r["error"] = err; return r; }
    std::string action = params.get("action", params.get("op", "").asString()).asString();
    if (action.empty()) action = params.isMember("content") ? "write" : "read";
    if (action == "list" || action == "ls") {
        Json::Value files(Json::arrayValue);
        std::error_code ec;
        bool recursive = params.get("recursive", true).asBool();
        auto scan = [&](auto&& self, const fs::path& dir) -> void {
            for (auto it = (recursive ? fs::directory_iterator(dir, ec)
                                      : fs::directory_iterator(dir, ec));
                 it != fs::directory_iterator(); it.increment(ec)) {
                if (ec) break;
                std::string bn = it->path().filename().string();
                if (bn == ".manifest-vcs" || bn == ".trash") continue;
                if (it->is_directory()) {
                    if (recursive) self(self, it->path());
                    continue;
                }
                if (!it->is_regular_file()) continue;
                std::string rel = fs::relative(it->path(), module, ec).generic_string();
                Json::Value j(Json::objectValue);
                j["path"] = rel;
                j["bytes"] = static_cast<Json::UInt64>(fs::file_size(it->path(), ec));
                files.append(j);
            }
        };
        scan(scan, module);
        r["success"] = true;
        r["module"] = module.string();
        r["manifest"] = config_.manifestPath;
        r["files"] = files;
        r["count"] = static_cast<int>(files.size());
        return r;
    }
    std::string rel = params.get("path", params.get("file", "").asString()).asString();
    fs::path target;
    if (action == "validate") {
        // Validate one file or the whole module's yml files.
        if (!rel.empty()) {
            if (!resolveInside(module, rel, target, err)) { r["error"] = err; return r; }
            std::error_code ec;
            if (!fs::is_regular_file(target, ec)) { r["error"] = "file not found: " + rel; return r; }
            std::string content = readFileAll(target);
            if (!validateYamlFile(target, content, err)) { r["error"] = err; return r; }
            r["success"] = true; r["validated"] = rel; return r;
        }
        Json::Value okFiles(Json::arrayValue), bad(Json::arrayValue);
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(
                 module, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) break;
            if (it->is_directory()) {
                std::string bn = it->path().filename().string();
                if (bn == ".manifest-vcs" || bn == ".trash") it.disable_recursion_pending();
                continue;
            }
            if (!it->is_regular_file()) continue;
            auto ext = it->path().extension().string();
            if (ext != ".yml" && ext != ".yaml") continue;
            std::string relp = fs::relative(it->path(), module, ec).generic_string();
            std::string verr;
            if (validateYamlFile(it->path(), readFileAll(it->path()), verr))
                okFiles.append(relp);
            else {
                Json::Value b(Json::objectValue);
                b["path"] = relp; b["error"] = verr; bad.append(b);
            }
        }
        r["success"] = bad.empty();
        r["valid"] = okFiles;
        r["invalid"] = bad;
        if (!bad.empty()) r["error"] = "module has invalid yaml manifests";
        return r;
    }
    if (!resolveInside(module, rel, target, err, action == "list")) {
        r["error"] = err;
        return r;
    }
    if (action == "read" || action == "get") {
        std::error_code ec;
        if (!fs::is_regular_file(target, ec)) { r["error"] = "file not found: " + rel; return r; }
        std::string content = readFileAll(target);
        int start = params.get("start", 0).asInt();
        int end = params.get("end", 0).asInt();
        if (start > 0 || end > 0) {
            std::istringstream is(content);
            std::ostringstream os;
            std::string line; int n = 0;
            while (std::getline(is, line)) {
                ++n;
                if (start > 0 && n < start) continue;
                if (end > 0 && n > end) break;
                os << line << "\n";
            }
            content = os.str();
        }
        r["success"] = true;
        r["path"] = rel;
        r["bytes"] = static_cast<Json::UInt64>(content.size());
        r["content"] = content;
        return r;
    }
    if (action == "write" || action == "create" || action == "update") {
        if (!params.isMember("content")) { r["error"] = "content is required for write"; return r; }
        std::string content = params["content"].isString()
                                  ? params["content"].asString()
                                  : Json::writeString(Json::StreamWriterBuilder(), params["content"]);
        if (content.size() > 4 * 1024 * 1024) { r["error"] = "file too large (>4MB)"; return r; }
        bool createOnly = action == "create" || params.get("create_only", false).asBool();
        std::error_code ec;
        bool exists = fs::is_regular_file(target, ec);
        if (createOnly && exists) { r["error"] = "file exists (create_only): " + rel; return r; }
        if (action == "update" && !exists) { r["error"] = "file not found (update): " + rel; return r; }
        if (!validateYamlFile(target, content, err)) { r["error"] = err; return r; }
        bool dry = params.get("dry_run", false).asBool();
        if (dry) {
            r["success"] = true; r["dry_run"] = true; r["path"] = rel;
            r["bytes_before"] = static_cast<Json::UInt64>(exists ? fs::file_size(target, ec) : 0);
            r["bytes_after"] = static_cast<Json::UInt64>(content.size());
            return r;
        }
        std::string entry, backupDir;
        std::string reason = params.get("reason", action).asString();
        if (!vcsRecord(module, action, reason, {rel}, entry, err)) { r["error"] = err; return r; }
        if (!writeFileAtomic(target, content, err)) { r["error"] = err; return r; }
        (void)validateYamlFile(target, content, err);  // already validated before write
        r["success"] = true;
        r["path"] = rel;
        r["bytes"] = static_cast<Json::UInt64>(content.size());
        r["vcs_entry"] = entry;
        r["action"] = exists ? "updated" : "created";
        return r;
    }
    if (action == "delete" || action == "archive") {
        std::error_code ec;
        if (!fs::is_regular_file(target, ec)) { r["error"] = "file not found: " + rel; return r; }
        std::string canonRel = fs::relative(target, module, ec).generic_string();
        if (canonRel == "agent.yml" || target == fs::path(config_.manifestPath)) {
            r["error"] = "refusing to delete the active agent.yml (edit it instead; backups live in .manifest-vcs)";
            return r;
        }
        std::string entry;
        if (!vcsRecord(module, "delete", params.get("reason", "delete").asString(), {canonRel}, entry, err)) {
            r["error"] = err; return r;
        }
        fs::path trash = module / ".trash" / (std::to_string(nowMs())) / canonRel;
        fs::create_directories(trash.parent_path(), ec);
        fs::rename(target, trash, ec);
        if (ec) { r["error"] = "archive failed: " + ec.message(); return r; }
        r["success"] = true;
        r["path"] = canonRel;
        r["archived_to"] = fs::relative(trash, module, ec).generic_string();
        r["vcs_entry"] = entry;
        return r;
    }
    if (action == "patch" || action == "apply_patch") {
        std::string patch = params.get("patch", params.get("patch_text", params.get("input", "").asString()).asString()).asString();
        if (patch.empty()) { r["error"] = "patch text is required"; return r; }
        // Rewrite relative file paths in patch to module-absolute + verify scope.
        std::vector<std::string> touched;
        std::istringstream is(patch);
        std::ostringstream rewritten;
        std::string line;
        std::regex hdr(R"(^\*\*\* (Add|Update|Delete) File: (.*)$)");
        while (std::getline(is, line)) {
            std::smatch m;
            if (std::regex_match(line, m, hdr)) {
                std::string fp = m[2].str();
                fs::path abs;
                if (!resolveInside(module, fp, abs, err)) { r["error"] = err; return r; }
                std::error_code ec;
                std::string crel = fs::relative(abs, module, ec).generic_string();
                touched.push_back(crel);
                rewritten << "*** " << m[1].str() << " File: " << abs.string() << "\n";
            } else {
                rewritten << line << "\n";
            }
        }
        if (touched.empty()) { r["error"] = "no file operations in patch"; return r; }
        bool dry = params.get("dry_run", false).asBool();
        if (dry) {
            Json::Value pp(Json::objectValue);
            pp["patch"] = rewritten.str();
            pp["dry_run"] = true;
            auto res = applyPatch(pp);
            if (res.get("success", false).asBool()) {
                res["vcs_preview_paths"] = Json::arrayValue;
                for (const auto& t : touched) res["vcs_preview_paths"].append(t);
            }
            return res;
        }
        std::string entry;
        if (!vcsRecord(module, "patch", params.get("reason", "patch").asString(), touched, entry, err)) {
            r["error"] = err; return r;
        }
        Json::Value pp(Json::objectValue);
        pp["patch"] = rewritten.str();
        auto res = applyPatch(pp);
        if (!res.get("success", false).asBool()) {
            // rollback from the vcs entry
            for (const auto& t : touched) {
                fs::path backup = module / ".manifest-vcs" / "entries" / entry / "blobs" / t;
                std::error_code ec;
                if (fs::is_regular_file(backup, ec))
                    fs::copy_file(backup, module / t, fs::copy_options::overwrite_existing, ec);
                else
                    fs::remove(module / t, ec);
            }
            r["error"] = res.get("error", "patch failed").asString();
            r["rolled_back"] = true;
            return r;
        }
        res["vcs_entry"] = entry;
        return res;
    }
    r["error"] = "unknown manifest_self action: " + action +
                 " (list|read|write|create|update|delete|patch|validate)";
    return r;
}

// ── manifest_vcs: local versioning + disaster recovery ──────────────────────
Json::Value Agent::manifestVcs(const Json::Value& params) {
    Json::Value r(Json::objectValue);
    r["success"] = false;
    std::string err;
    fs::path module = moduleRootOf(config_, err);
    if (module.empty()) { r["error"] = err; return r; }
    std::string action = params.get("action", params.get("op", "status").asString()).asString();
    if (action == "checkpoint" || action == "snapshot" || action == "save") {
        std::string id; int count = 0;
        if (!vcsSnapshot(module, params.get("label", "manual").asString(), id, count, err)) {
            r["error"] = err; return r;
        }
        r["success"] = true;
        r["id"] = id;
        r["files"] = count;
        r["path"] = fs::relative(module / ".manifest-vcs" / "snapshots" / id, module).generic_string();
        return r;
    }
    if (action == "log" || action == "history") {
        Json::Value snaps(Json::arrayValue), entries(Json::arrayValue);
        std::error_code ec;
        auto snapRoot = module / ".manifest-vcs" / "snapshots";
        if (fs::is_directory(snapRoot, ec)) {
            for (auto& ent : fs::directory_iterator(snapRoot, ec)) {
                if (!ent.is_directory()) continue;
                auto meta = readJsonFile(ent.path() / "meta.json");
                if (!meta.isObject()) continue;
                Json::Value j(Json::objectValue);
                j["id"] = meta.get("id", ent.path().filename().string()).asString();
                j["kind"] = "snapshot";
                j["label"] = meta.get("label", "").asString();
                j["timestamp_ms"] = meta.get("timestamp_ms", 0);
                j["files"] = meta.get("files", Json::Value(Json::arrayValue)).size();
                snaps.append(j);
            }
        }
        auto entryRoot = module / ".manifest-vcs" / "entries";
        if (fs::is_directory(entryRoot, ec)) {
            for (auto& ent : fs::directory_iterator(entryRoot, ec)) {
                if (!ent.is_directory()) continue;
                auto meta = readJsonFile(ent.path() / "meta.json");
                if (!meta.isObject()) continue;
                Json::Value j(Json::objectValue);
                j["id"] = meta.get("id", ent.path().filename().string()).asString();
                j["kind"] = meta.get("action", "entry").asString();
                j["reason"] = meta.get("reason", "").asString();
                j["timestamp_ms"] = meta.get("timestamp_ms", 0);
                j["files"] = meta.get("files", Json::Value(Json::arrayValue));
                entries.append(j);
            }
        }
        auto sortByTs = [](Json::Value& arr) {
            std::vector<Json::Value> v;
            for (const auto& x : arr) v.push_back(x);
            std::sort(v.begin(), v.end(), [](const Json::Value& a, const Json::Value& b) {
                return a.get("timestamp_ms", 0).asInt64() > b.get("timestamp_ms", 0).asInt64();
            });
            arr = Json::Value(Json::arrayValue);
            for (const auto& x : v) arr.append(x);
        };
        sortByTs(snaps);
        sortByTs(entries);
        r["success"] = true;
        r["module"] = module.string();
        r["snapshots"] = snaps;
        r["entries"] = entries;
        return r;
    }
    if (action == "status") {
        std::error_code ec;
        int snapCount = 0, entryCount = 0, files = 0;
        auto snapRoot = module / ".manifest-vcs" / "snapshots";
        if (fs::is_directory(snapRoot, ec))
            for (auto& ent : fs::directory_iterator(snapRoot, ec))
                if (ent.is_directory()) ++snapCount;
        auto entryRoot = module / ".manifest-vcs" / "entries";
        if (fs::is_directory(entryRoot, ec))
            for (auto& ent : fs::directory_iterator(entryRoot, ec))
                if (ent.is_directory()) ++entryCount;
        for (auto it = fs::recursive_directory_iterator(
                 module, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) break;
            if (it->is_directory()) {
                std::string bn = it->path().filename().string();
                if (bn == ".manifest-vcs" || bn == ".trash") it.disable_recursion_pending();
                continue;
            }
            if (it->is_regular_file()) ++files;
        }
        r["success"] = true;
        r["module"] = module.string();
        r["manifest"] = config_.manifestPath;
        r["files"] = files;
        r["snapshots"] = snapCount;
        r["entries"] = entryCount;
        r["vcs_dir"] = (module / ".manifest-vcs").string();
        return r;
    }
    if (action == "restore" || action == "rollback") {
        std::string id = params.get("id", params.get("snapshot", "").asString()).asString();
        if (id.empty()) { r["error"] = "id is required for restore"; return r; }
        // Reject path-ish ids.
        if (id.find('/') != std::string::npos || id.find("..") != std::string::npos) {
            r["error"] = "invalid id";
            return r;
        }
        std::error_code ec;
        fs::path snapData = module / ".manifest-vcs" / "snapshots" / id / "files";
        fs::path entryDir = module / ".manifest-vcs" / "entries" / id;
        if (fs::is_directory(snapData, ec)) {
            // Auto-checkpoint current module before destructive restore.
            std::string preId; int preCount = 0;
            if (!vcsSnapshot(module, "pre-restore-" + id, preId, preCount, err)) {
                r["error"] = err; return r;
            }
            auto meta = readJsonFile(module / ".manifest-vcs" / "snapshots" / id / "meta.json");
            std::set<std::string> keep;
            if (meta.isObject() && meta["files"].isArray())
                for (const auto& f : meta["files"]) keep.insert(f.asString());
            // Move files not in snapshot to .trash pre-restore.
            for (auto it = fs::recursive_directory_iterator(
                     module, fs::directory_options::skip_permission_denied, ec);
                 it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (ec) break;
                if (it->is_directory()) {
                    std::string bn = it->path().filename().string();
                    if (bn == ".manifest-vcs" || bn == ".trash") it.disable_recursion_pending();
                    continue;
                }
                if (!it->is_regular_file()) continue;
                std::string rel = fs::relative(it->path(), module, ec).generic_string();
                if (rel.find(".manifest-vcs/") == 0 || rel.find(".trash/") == 0) continue;
                if (!keep.count(rel)) {
                    fs::path dst = module / ".trash" / ("pre-restore-" + preId) / rel;
                    fs::create_directories(dst.parent_path(), ec);
                    fs::rename(it->path(), dst, ec);
                }
            }
            int restored = 0;
            for (auto it = fs::recursive_directory_iterator(
                     snapData, fs::directory_options::skip_permission_denied, ec);
                 it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (!it->is_regular_file()) continue;
                std::string rel = fs::relative(it->path(), snapData, ec).generic_string();
                fs::path dst = module / rel;
                fs::create_directories(dst.parent_path(), ec);
                fs::copy_file(it->path(), dst, fs::copy_options::overwrite_existing, ec);
                if (!ec) ++restored;
            }
            r["success"] = true;
            r["restored_from"] = id;
            r["restored_files"] = restored;
            r["pre_restore_checkpoint"] = preId;
            return r;
        }
        // Per-mutation entry restore.
        auto meta = readJsonFile(entryDir / "meta.json");
        if (!meta.isObject()) { r["error"] = "unknown snapshot/entry id: " + id; return r; }
        std::string preId; int preCount = 0;
        vcsSnapshot(module, "pre-restore-" + id, preId, preCount, err);
        int restored = 0;
        for (const auto& f : meta["files"]) {
            std::string rel = f.get("path", "").asString();
            fs::path abs;
            if (!resolveInside(module, rel, abs, err)) continue;
            fs::path backup = entryDir / "blobs" / rel;
            if (f.get("existed", false).asBool() && fs::is_regular_file(backup, ec)) {
                fs::create_directories(abs.parent_path(), ec);
                fs::copy_file(backup, abs, fs::copy_options::overwrite_existing, ec);
                if (!ec) ++restored;
            } else if (!f.get("existed", true).asBool()) {
                // Was newly created; move away safely.
                if (fs::exists(abs, ec)) {
                    fs::path dst = module / ".trash" / ("pre-restore-" + preId) / rel;
                    fs::create_directories(dst.parent_path(), ec);
                    fs::rename(abs, dst, ec);
                }
                ++restored;
            }
        }
        r["success"] = true;
        r["restored_from"] = id;
        r["restored_files"] = restored;
        r["pre_restore_checkpoint"] = preId;
        return r;
    }
    r["error"] = "unknown manifest_vcs action: " + action +
                 " (status|checkpoint|log|restore)";
    return r;
}

// ── manifest_reload: validate + hot-reload active manifest ──────────────────
Json::Value Agent::manifestReload(const Json::Value& params) {
    Json::Value r(Json::objectValue);
    r["success"] = false;
    if (config_.manifestPath.empty()) {
        r["error"] = "no active manifest path";
        return r;
    }
    AgentConfig fresh;
    try {
        std::string raw = readFileAll(config_.manifestPath);
        std::string verr;
        if (!strictAgentRoot(raw, verr)) {
            r["error"] = "validation failed; previous live state kept: " + verr;
            return r;
        }
        fresh = ManifestLoader::loadAgentConfig(config_.manifestPath);
        if (fresh.name.empty()) {
            r["error"] = "validation failed; previous live state kept: empty agent name";
            return r;
        }
    } catch (const std::exception& e) {
        // Keep previous live config/tools untouched on failure.
        r["error"] = std::string("validation failed; previous live state kept: ") + e.what();
        return r;
    }
    AgentConfig old = config_;
    // Preserve process-level paths / env not owned by yaml edits.
    fresh.manifestPath = old.manifestPath;
    if (fresh.manifestDir.empty()) fresh.manifestDir = old.manifestDir;
    fresh.environment = old.environment;
    if (params.get("backup", false).asBool()) {
        std::string err;
        fs::path module = moduleRootOf(old, err);
        if (!module.empty()) {
            std::string id; int count = 0;
            vcsSnapshot(module, "pre-reload", id, count, err);
            if (!err.empty()) r["backup_warning"] = err;
            else r["backup_id"] = id;
        }
    }
    // Load prompts first.
    std::string newSystem = old.systemPromptText;
    if (!fresh.systemPromptText.empty()) newSystem = fresh.systemPromptText;
    else if (!fresh.systemPromptPath.empty()) {
        std::ifstream f(fresh.systemPromptPath);
        if (f) {
            std::ostringstream ss; ss << f.rdbuf(); newSystem = ss.str();
        }
    }
    std::string newPersona = personaText_;
    if (!fresh.personaPath.empty()) {
        std::ifstream f(fresh.personaPath);
        if (f) { std::ostringstream ss; ss << f.rdbuf(); newPersona = ss.str(); }
    }
    std::string newUser = userText_;
    if (!fresh.userPath.empty()) {
        std::ifstream f(fresh.userPath);
        if (f) { std::ostringstream ss; ss << f.rdbuf(); newUser = ss.str(); }
    }
    std::string newHarness = harnessText_;
    {
        std::vector<std::string> looked;
        std::string resolved = findHarnessPath(fresh.harnessPath, looked);
        if (!resolved.empty()) {
            std::ifstream hf(resolved);
            if (hf) {
                std::ostringstream oss;
                std::string line;
                while (std::getline(hf, line)) oss << "    " << line << "\n";
                newHarness = oss.str();
                fresh.harnessPath = resolved;
            }
        } else {
            r["error"] = "validation failed: harness prompt not found";
            return r;
        }
    }
    // Swap config + prompts.
    config_ = fresh;
    if (fresh.systemPromptText.empty()) systemPrompt_ = newSystem;
    systemPrompt_ = newSystem;
    personaText_ = newPersona;
    userText_ = newUser;
    harnessText_ = newHarness;

    // Reload provider settings (model/temperature/tokens) when provider same;
    // provider class swap needs new backend instance.
    std::string provWarn;
    if (old.provider != config_.provider && provider_) {
        try {
            auto np = providers::createProvider(config_.provider, config_.model);
            if (np) {
                provider_ = np;
                if (!lastCacheKey_.empty()) provider_->setPromptCacheKey(lastCacheKey_);
            }
        } catch (const std::exception& e) {
            provWarn = std::string("provider swap failed, kept old provider: ") + e.what();
            config_.provider = old.provider;
            config_.model = old.model;
        }
    }
    if (provider_) {
        provider_->setModel(config_.model);
        provider_->setTemperature(config_.temperature);
        provider_->setMaxTokens(config_.maxTokens > 0 ? config_.maxTokens
                                                      : provider_->getMaxTokens());
        provider_->setTopP(config_.topP);
        applyProviderRetryPolicy(config_.primaryRetry);
    }

    // Reload tools from scratch (capabilities stay manifest-owned).
    auto oldTools = tools_;
    auto oldFeeds = feeds_;
    int toolsCount = 0;
    bool oldReloadAvailable = tools_.count("manifest_reload") > 0;
    try {
        tools_.clear();
        auto schemas = ManifestLoader::loadTools(config_.manifestPath, *this);
        toolsCount = static_cast<int>(schemas.size());
        dropFeeds();
        ManifestLoader::loadFeeds(config_.manifestPath, *this);
        ManifestLoader::loadRelics(config_.manifestPath, *this);
        ManifestLoader::loadSubAgents(config_.manifestPath, *this, config_.provider);
    } catch (const std::exception& e) {
        // Roll back config/prompts/tools on reload error.
        config_ = old;
        systemPrompt_ = old.systemPromptText;
        tools_ = oldTools;
        feeds_ = oldFeeds;
        r["error"] = std::string("reload failed; previous state kept: ") + e.what();
        return r;
    }
    (void)oldReloadAvailable;
    catalog::invalidateManifestCache();
    r["success"] = true;
    r["manifest"] = config_.manifestPath;
    r["provider"] = config_.provider;
    r["model"] = config_.model;
    r["tools"] = toolsCount;
    r["tool_names"] = Json::Value(Json::arrayValue);
    for (const auto& kv : tools_) r["tool_names"].append(kv.first);
    r["subagents"] = static_cast<int>(subAgents_.size());
    r["thinking_level"] = config_.thinkingLevel;
    r["iteration_cap"] = config_.iterationCap;
    r["runtime_mode"] = config_.runtimeMode;
    if (!provWarn.empty()) r["warning"] = provWarn;
    r["reloaded"] = Json::arrayValue;
    for (const char* s : {"config", "prompts", "tools", "feeds", "relics", "subagents"})
        r["reloaded"].append(s);
    return r;
}

}  // namespace leviathan
