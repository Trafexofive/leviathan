// Multi-file atomic-ish apply_patch (Codex/OpenCode patch format).
#include "agent.hpp"
#include "file_trail.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace leviathan {

namespace {
namespace fs = std::filesystem;

std::vector<std::string> splitKeep(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream ss(s);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(line);
    }
    return out;
}

std::string joinLines(const std::vector<std::string>& lines, bool trailingNewline) {
    std::ostringstream os;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) os << '\n';
        os << lines[i];
    }
    if (trailingNewline) os << '\n';
    return os.str();
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

struct FilePatch {
    std::string action;  // add | update | delete
    std::string path;
    std::string moveTo;
    std::vector<std::string> body;  // lines after header
};

struct Hunk {
    std::vector<std::string> oldLines;
    std::vector<std::string> newLines;
};

bool parsePatch(const std::string& text, std::vector<FilePatch>& out, std::string& err) {
    std::vector<std::string> lines = splitKeep(text);
    size_t i = 0;
    auto startsWith = [](const std::string& s, const std::string& p) {
        return s.rfind(p, 0) == 0;
    };
    // Accept optional *** Begin Patch/*** End Patch markers.
    while (i < lines.size() && trim(lines[i]).empty()) ++i;
    if (i < lines.size() && trim(lines[i]) == "*** Begin Patch") ++i;
    FilePatch* cur = nullptr;
    for (; i < lines.size(); ++i) {
        const std::string line = lines[i];
        const std::string t = trim(line);
        if (t == "*** End Patch") break;
        if (startsWith(line, "*** Add File: ")) {
            out.push_back({"add", trim(line.substr(14)), {}, {}});
            cur = &out.back();
            continue;
        }
        if (startsWith(line, "*** Update File: ")) {
            out.push_back({"update", trim(line.substr(17)), {}, {}});
            cur = &out.back();
            continue;
        }
        if (startsWith(line, "*** Delete File: ")) {
            out.push_back({"delete", trim(line.substr(17)), {}, {}});
            cur = &out.back();
            continue;
        }
        if (startsWith(line, "*** Move to: ") && cur) {
            cur->moveTo = trim(line.substr(13));
            continue;
        }
        if (startsWith(line, "*** ")) {
            err = "unknown patch directive: " + t;
            return false;
        }
        if (!cur) {
            if (trim(line).empty()) continue;
            err = "patch content before any file header: " + t;
            return false;
        }
        cur->body.push_back(line);
    }
    if (out.empty()) {
        err = "no file operations found in patch";
        return false;
    }
    return true;
}

bool parseHunks(const std::vector<std::string>& body, std::vector<Hunk>& hunks,
                std::string& err) {
    Hunk cur;
    bool inHunk = false;
    auto flush = [&]() {
        if (inHunk && (!cur.oldLines.empty() || !cur.newLines.empty()))
            hunks.push_back(cur);
        cur = Hunk{};
    };
    for (const auto& line : body) {
        if (line.rfind("@@", 0) == 0) {
            flush();
            inHunk = true;
            continue;
        }
        if (line.rfind("\\ No newline", 0) == 0) continue;
        if (line.empty()) {
            // Blank context line in hunk
            if (inHunk) {
                cur.oldLines.push_back("");
                cur.newLines.push_back("");
            }
            continue;
        }
        char c = line[0];
        std::string rest = line.substr(1);
        if (c == ' ') {
            cur.oldLines.push_back(rest);
            cur.newLines.push_back(rest);
            inHunk = true;
        } else if (c == '-') {
            cur.oldLines.push_back(rest);
            inHunk = true;
        } else if (c == '+') {
            cur.newLines.push_back(rest);
            inHunk = true;
        } else {
            // Raw line in update body: treat as context if already in hunk.
            if (!inHunk) {
                err = "unexpected line in update: " + line;
                return false;
            }
            cur.oldLines.push_back(line);
            cur.newLines.push_back(line);
        }
    }
    flush();
    return true;
}

bool applyHunksToLines(std::vector<std::string>& lines,
                       const std::vector<Hunk>& hunks, const std::string& path,
                       std::string& err) {
    size_t cursor = 0;
    int hunkNo = 0;
    for (const auto& h : hunks) {
        ++hunkNo;
        if (h.oldLines.empty()) {
            // Pure insertion at cursor (end if cursor beyond)
            size_t at = std::min(cursor, lines.size());
            lines.insert(lines.begin() + static_cast<long>(at), h.newLines.begin(),
                         h.newLines.end());
            cursor = at + h.newLines.size();
            continue;
        }
        size_t found = std::string::npos;
        for (size_t start = cursor; start + h.oldLines.size() <= lines.size(); ++start) {
            bool match = true;
            for (size_t k = 0; k < h.oldLines.size(); ++k) {
                if (lines[start + k] != h.oldLines[k]) { match = false; break; }
            }
            if (match) { found = start; break; }
        }
        if (found == std::string::npos) {
            err = path + ": hunk " + std::to_string(hunkNo) + " context not found";
            return false;
        }
        lines.erase(lines.begin() + static_cast<long>(found),
                    lines.begin() + static_cast<long>(found + h.oldLines.size()));
        lines.insert(lines.begin() + static_cast<long>(found), h.newLines.begin(),
                     h.newLines.end());
        cursor = found + h.newLines.size();
    }
    return true;
}

}  // namespace

Json::Value Agent::applyPatch(const Json::Value& params) {
    Json::Value r(Json::objectValue);
    std::string text = params.get("patch", params.get("patch_text", "").asString()).asString();
    if (text.empty()) {
        // Raw action body arrives as `input` via the generic text fallback.
        text = params.get("input", "").asString();
    }
    if (text.empty()) {
        r["success"] = false;
        r["error"] = "patch (or patch_text) is required";
        return r;
    }
    bool dryRun = params.get("dry_run", false).asBool();
    std::vector<FilePatch> patches;
    std::string err;
    if (!parsePatch(text, patches, err)) {
        r["success"] = false;
        r["error"] = err;
        return r;
    }
    struct Prepared {
        std::string path;
        std::string action;
        std::string moveTo;
        bool existed = false;
        std::string before;
        std::string after;
    };
    std::vector<Prepared> prepared;
    std::error_code ec;
    for (const auto& fp : patches) {
        Prepared p;
        p.path = fp.path;
        p.action = fp.action;
        p.moveTo = fp.moveTo;
        fs::path target(fp.path);
        if (target.empty()) {
            r["success"] = false;
            r["error"] = "empty path in patch";
            return r;
        }
        if (sandboxPolicy_.enabled) {
            if (sandboxPolicy_.readOnly) {
                r["success"] = false;
                r["error"] = "sandbox: apply_patch blocked (read-only mode)";
                return r;
            }
            Json::Value probe(Json::objectValue);
            probe["path"] = fp.path;
            Json::StreamWriterBuilder cw;
            cw["indentation"] = "";
            std::string pj = Json::writeString(cw, probe);
            std::string block = sandboxPolicy_.validate("fs_write", pj);
            if (!block.empty()) {
                r["success"] = false;
                r["error"] = block;
                return r;
            }
            std::string rewritten = sandboxPolicy_.rewritePath("fs_write", pj);
            if (rewritten != pj) {
                Json::Value rp;
                Json::CharReaderBuilder rb;
                std::string e2;
                std::istringstream ss(rewritten);
                if (Json::parseFromStream(rb, ss, &rp, &e2) && rp.isMember("path"))
                    p.path = rp["path"].asString();
            }
        }
        if (!fp.moveTo.empty() && sandboxPolicy_.enabled) {
            Json::Value probe(Json::objectValue);
            probe["path"] = fp.moveTo;
            Json::StreamWriterBuilder cw;
            cw["indentation"] = "";
            std::string pj = Json::writeString(cw, probe);
            std::string block = sandboxPolicy_.validate("fs_write", pj);
            if (!block.empty()) {
                r["success"] = false;
                r["error"] = "sandbox: patch move blocked: " + block;
                return r;
            }
            std::string rewritten = sandboxPolicy_.rewritePath("fs_write", pj);
            if (rewritten != pj) {
                Json::Value rp;
                Json::CharReaderBuilder rb;
                std::string e2;
                std::istringstream ss(rewritten);
                if (Json::parseFromStream(rb, ss, &rp, &e2) && rp.isMember("path"))
                    p.moveTo = rp["path"].asString();
            }
        }
        p.existed = fs::exists(p.path, ec);
        if (fp.action == "add") {
            if (p.existed) {
                r["success"] = false;
                r["error"] = p.path + ": file already exists (Add File)";
                return r;
            }
            std::vector<std::string> lines;
            for (const auto& l : fp.body) {
                if (!l.empty() && l[0] == '+') lines.push_back(l.substr(1));
                else if (l.empty()) lines.push_back("");
                else lines.push_back(l);
            }
            p.after = joinLines(lines, true);
        } else if (fp.action == "delete") {
            if (!p.existed) {
                r["success"] = false;
                r["error"] = p.path + ": file not found (Delete File)";
                return r;
            }
            std::ifstream in(p.path, std::ios::binary);
            p.before.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            p.after.clear();
        } else if (fp.action == "update") {
            if (!p.existed) {
                r["success"] = false;
                r["error"] = p.path + ": file not found (Update File)";
                return r;
            }
            std::ifstream in(p.path, std::ios::binary);
            p.before.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            bool trailing = !p.before.empty() && p.before.back() == '\n';
            std::vector<std::string> lines = splitKeep(p.before);
            std::vector<Hunk> hunks;
            if (!parseHunks(fp.body, hunks, err)) {
                r["success"] = false;
                r["error"] = p.path + ": " + err;
                return r;
            }
            if (!applyHunksToLines(lines, hunks, p.path, err)) {
                r["success"] = false;
                r["error"] = err;
                return r;
            }
            p.after = joinLines(lines, trailing);
        }
        prepared.push_back(std::move(p));
    }
    if (dryRun) {
        r["success"] = true;
        r["dry_run"] = true;
        Json::Value files(Json::arrayValue);
        for (const auto& p : prepared) {
            Json::Value f(Json::objectValue);
            f["path"] = p.path;
            f["action"] = p.action;
            f["changed"] = p.before != p.after;
            f["bytes_before"] = static_cast<Json::UInt64>(p.before.size());
            f["bytes_after"] = static_cast<Json::UInt64>(p.after.size());
            files.append(f);
        }
        r["files"] = files;
        return r;
    }
    // Write all temp files first, then rename; deletes/moves last.
    struct TempWrite { std::string target; std::string tmp; };
    std::vector<TempWrite> temps;
    auto cleanup = [&]() {
        std::error_code ig;
        for (const auto& t : temps) fs::remove(t.tmp, ig);
    };
    for (const auto& p : prepared) {
        if (p.action == "delete" || p.after == p.before) continue;
        fs::path tp(p.path);
        fs::path parent = tp.has_parent_path() ? tp.parent_path() : fs::path(".");
        fs::create_directories(parent, ec);
        if (ec) {
            cleanup();
            r["success"] = false;
            r["error"] = "cannot create parent dir: " + parent.string() + " — " + ec.message();
            return r;
        }
        std::string tmp = (parent / ("." + tp.filename().string() + ".patch.tmp." +
                                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
                              .string();
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << p.after;
        out.close();
        if (!out) {
            cleanup();
            r["success"] = false;
            r["error"] = "failed to write temp for " + p.path;
            return r;
        }
        temps.push_back({p.path, tmp});
    }
    size_t ti = 0;
    for (const auto& p : prepared) {
        if (p.action == "delete") {
            fs::remove(p.path, ec);
            if (ec) {
                cleanup();
                r["success"] = false;
                r["error"] = "delete failed: " + p.path + " — " + ec.message();
                return r;
            }
            continue;
        }
        if (p.after == p.before) continue;
        fs::rename(temps[ti].tmp, p.path, ec);
        ++ti;
        if (ec) {
            cleanup();
            r["success"] = false;
            r["error"] = "rename failed: " + p.path + " — " + ec.message();
            return r;
        }
        if (!p.moveTo.empty() && p.moveTo != p.path) {
            fs::create_directories(fs::path(p.moveTo).parent_path(), ec);
            fs::rename(p.path, p.moveTo, ec);
            if (ec) {
                r["success"] = false;
                r["error"] = "move failed: " + p.path + " → " + p.moveTo + " — " + ec.message();
                return r;
            }
        }
    }
    r["success"] = true;
    Json::Value files(Json::arrayValue);
    for (const auto& p : prepared) {
        Json::Value f(Json::objectValue);
        f["path"] = p.moveTo.empty() ? p.path : p.moveTo;
        f["action"] = p.action;
        f["changed"] = p.before != p.after;
        f["bytes"] = static_cast<Json::UInt64>(p.after.size());
        files.append(f);
        if (p.before != p.after || p.action == "delete") noteFileWritten(p.path);
        if (!p.moveTo.empty() && p.moveTo != p.path) noteFileWritten(p.moveTo);
    }
    r["files"] = files;
    return r;
}

}  // namespace leviathan
