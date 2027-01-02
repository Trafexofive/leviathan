// src/tools/builtins/fs_write.cpp — fs_write native builtin
#include "fs_write.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "common.hpp"
#include "line_diff.hpp"
#include "src/core/file_trail.hpp"

namespace fs = std::filesystem;

namespace leviathan::tools::builtins {

namespace {

std::string counted(size_t n, const char* what) {
    return std::to_string(n) + " " + what + (n == 1 ? "" : "s");
}

std::string squash(const std::string& s) {
    std::string out;
    for (char c : s)
        if (!std::isspace(static_cast<unsigned char>(c))) out += c;
    return out;
}

// Why an exact match failed, from the file itself: the lines that say the same
// apart from spacing, or else the closest to the first line asked for.
std::string notFoundHint(const std::string& text, const std::string& want) {
    const auto lines = linesOf(text), old = linesOf(want);
    std::vector<std::string> flat;
    for (const auto& l : old)
        if (!squash(l).empty()) flat.push_back(squash(l));
    if (flat.empty()) return "";
    auto show = [&](size_t i, size_t n) {
        std::string out;
        for (size_t k = i; k < lines.size() && k < i + n; ++k) out += "\n" + std::to_string(k + 1) + " | " + lines[k];
        return out;
    };
    for (size_t i = 0; i < lines.size(); ++i) {
        size_t k = 0, at = i;
        for (; at < lines.size() && k < flat.size(); ++at) {
            const std::string s = squash(lines[at]);
            if (s.empty() && k) continue;
            if (s != flat[k]) break;
            ++k;
        }
        if (k == flat.size())
            return ". Lines " + std::to_string(i + 1) + " to " + std::to_string(at) +
                   " differ only in spacing or blank lines. Copy them exactly:" + show(i, std::min<size_t>(at - i, 12));
    }
    for (size_t i = 0; i < lines.size(); ++i)
        if (squash(lines[i]).find(flat[0]) != std::string::npos)
            return ". Its first line is at line " + std::to_string(i + 1) + ", and what follows differs:" +
                   show(i, std::min<size_t>(old.size(), 12));
    return ". Nothing in the file has its first line. Read the file again before editing";
}

// Same folder, then rename: a reader sees the old file or the new one, never half.
std::string replaceFile(const fs::path& target, const std::string& text) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path tmp = (target.has_parent_path() ? target.parent_path() : fs::path(".")) /
                         ("." + target.filename().string() + ".tmp." + std::to_string(stamp));
    std::error_code ec;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return "can't write in " + tmp.parent_path().string() + ": " + std::strerror(errno);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) {
            const std::string why = std::strerror(errno);
            fs::remove(tmp, ec);
            return "can't write " + target.string() + ": " + why;
        }
    }
    struct stat was;
    if (::stat(target.c_str(), &was) == 0) {
        // A script stays executable, and root editing a user's file leaves it theirs.
        if (::chown(tmp.c_str(), was.st_uid, was.st_gid) != 0) errno = 0;
        ::chmod(tmp.c_str(), was.st_mode & 07777);
    }
    fs::rename(tmp, target, ec);
    if (!ec) {
        noteFileWritten(target.string());
        return {};
    }
    std::error_code ignored;
    fs::remove(tmp, ignored);
    return "can't replace " + target.string() + ": " + ec.message();
}

struct Edit {
    std::string after;
    std::string did;  // "replaced 2 matches"
    std::string err;
};

Edit edit(const Json::Value& p, const std::string& op, const std::string& before, const std::string& content) {
    Edit e;
    if (op == "write") e.after = content, e.did = "wrote " + counted(linesOf(content).size(), "line");
    else if (op == "append") {
        e.after = before + content;
        e.did = "added " + counted(linesOf(content).size(), "line") + " at the end";
    } else if (op == "prepend") {
        e.after = content + before;
        e.did = "added " + counted(linesOf(content).size(), "line") + " at the top";
    } else if (op == "replace_text") {
        const std::string old = argStr(p, {"old_text", "old_string", "old"});
        if (old.empty()) e.err = "old_text is required for replace_text";
        else if (old == content) e.err = "old_text and new_text are the same";
        if (!e.err.empty()) return e;
        std::vector<size_t> hits;
        for (size_t at = before.find(old); at != std::string::npos; at = before.find(old, at + old.size()))
            hits.push_back(at);
        if (hits.empty()) {
            e.err = "old_text isn't in the file" + notFoundHint(before, old);
            return e;
        }
        if (hits.size() > 1 && !argBool(p, {"all", "replace_all"}, false)) {
            e.err = "old_text is in the file " + std::to_string(hits.size()) + " times, at lines";
            for (size_t i = 0; i < hits.size() && i < 10; ++i)
                e.err += (i ? ", " : " ") +
                         std::to_string(1 + std::count(before.begin(), before.begin() + static_cast<long>(hits[i]), '\n'));
            e.err += ". Add a line around it to make it unique, or set all: true";
            return e;
        }
        size_t pos = 0;
        for (size_t at : hits) {
            e.after += before.substr(pos, at - pos) + content;
            pos = at + old.size();
        }
        e.after += before.substr(pos);
        e.did = "replaced " + (hits.size() == 1 ? std::string("1 match") : std::to_string(hits.size()) + " matches");
    } else {
        auto lines = linesOf(before);
        const auto add = linesOf(content);
        const long total = static_cast<long>(lines.size());
        const long from = argInt(p, {"start_line", "line"}, 0), to = argInt(p, {"end_line"}, static_cast<int>(from));
        const bool insert = op == "insert_before" || op == "insert_after";
        if (from < 1 && !(op == "insert_after" && arg(p, {"start_line", "line"}).isNumeric() && from == 0)) {
            e.err = op + (insert ? " needs line" : " needs start_line") + ", counted from 1";
        } else if (insert ? from > total + (op == "insert_before") : to > total || to < from) {
            e.err = insert ? "line " + std::to_string(from) + " is past the end: the file has " + counted(lines.size(), "line")
                    : to < from ? "end_line " + std::to_string(to) + " is before start_line " + std::to_string(from)
                                : "lines " + std::to_string(from) + " to " + std::to_string(to) +
                                      " go past the end: the file has " + counted(lines.size(), "line");
        }
        if (!e.err.empty()) return e;
        auto at = lines.begin() + (op == "insert_after" ? from : from - 1);
        if (!insert) at = lines.erase(at, lines.begin() + to);
        if (op != "delete_range") lines.insert(at, add.begin(), add.end());
        for (const auto& l : lines) e.after += l + "\n";
        // The last line keeps the newline it had, or didn't have.
        if (!before.empty() && before.back() != '\n' && !e.after.empty()) e.after.pop_back();
        e.did = insert ? "added " + counted(add.size(), "line")
                       : (op == "delete_range" ? "deleted " : "replaced ") +
                             (from == to ? "line " + std::to_string(from)
                                         : "lines " + std::to_string(from) + " to " + std::to_string(to));
    }
    return e;
}

}  // namespace

std::string fs_write(const Json::Value& p) {
    const std::string raw = argStr(p, {"path", "file", "file_path"});
    if (raw.empty()) return jsonErr("path is required");
    const Json::Value& given = arg(p, {"content", "new_text", "new_string"});
    const bool hasOld = !arg(p, {"old_text", "old_string", "old"}).isNull();
    std::string op = askLower(argStr(p, {"op", "operation", "action"}));
    // No op: old_text can only mean replace_text.
    if (op.empty()) op = argBool(p, {"append"}, false) ? "append" : hasOld ? "replace_text" : "write";
    static const char* kOps[] = {"write", "append", "prepend", "replace_text", "replace_range",
                                 "delete_range", "insert_before", "insert_after"};
    if (std::none_of(std::begin(kOps), std::end(kOps), [&](const char* o) { return op == o; }))
        return jsonErr("unknown op \"" + op + "\" (write, append, prepend, replace_text, replace_range, "
                       "delete_range, insert_before, insert_after)");
    // Forgotten content is a mistake, not a wish for an empty file.
    if (given.isNull() && op != "delete_range")
        return jsonErr(op == "replace_text" ? "new_text is required (\"\" deletes old_text)"
                                            : "content is required (\"\" makes an empty file)");
    // JSON for a .json file, say. Written the way a person would.
    std::string content;
    if (given.isObject() || given.isArray()) {
        Json::StreamWriterBuilder w;
        w["indentation"] = "  ";
        w["emitUTF8"] = true;
        content = Json::writeString(w, given) + "\n";
    } else content = askText(given);

    std::error_code ec;
    fs::path target(raw);
    // Write through a symlink, so it stays one.
    if (fs::is_symlink(target, ec)) {
        const fs::path real = fs::weakly_canonical(target, ec);
        if (!ec && !real.empty()) target = real;
    }
    const bool exists = fs::exists(target, ec);
    if (exists && fs::is_directory(target, ec)) return jsonErr(raw + " is a folder");
    const bool makes = op == "write" || op == "append" || op == "prepend";
    if (!exists && !argBool(p, {"create"}, makes))
        return jsonErr(makes ? raw + " doesn't exist, and create is false" : pathNotFound(raw));

    std::string before;
    if (exists) {
        std::ifstream in(target, std::ios::binary);
        if (!in) return jsonErr("can't read " + raw + ": " + std::strerror(errno));
        before.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const Edit e = edit(p, op, before, content);
    if (!e.err.empty()) return jsonErr(raw + ": " + e.err);

    const bool changed = !exists || e.after != before;
    if (changed) {
        if (target.has_parent_path()) {
            fs::create_directories(target.parent_path(), ec);
            if (ec) return jsonErr("can't create " + target.parent_path().string() + ": " + ec.message());
        }
        const std::string err = replaceFile(target, e.after);
        if (!err.empty()) return jsonErr(err);
    }

    LineDiff d;
    if (changed && !looksBinary(before) && !looksBinary(e.after)) d = lineDiff(before, e.after);
    const std::string counts = d.added || d.removed
                                   ? " (+" + std::to_string(d.added) + " -" + std::to_string(d.removed) + ")" : "";
    const std::string head = !changed ? raw + " already says that, nothing changed"
                             : !exists ? "created " + raw + ", " + counted(linesOf(e.after).size(), "line") + ", " + humanBytes(e.after.size())
                                       : e.did + " in " + raw + counts;
    Json::Value r;
    r["success"] = true;
    r["path"] = raw;
    r["op"] = op;
    r["changed"] = changed;
    r["created"] = !exists;
    r["bytes_written"] = static_cast<Json::UInt64>(changed ? e.after.size() : 0);
    r["diff"] = d.text;
    // The model wrote the new text itself. For an edit it needs to see where that
    // landed; a whole new file would only be read back to it.
    const bool partial = exists && changed && op != "write";
    r["output"] = head + "\n" + (partial && d.added + d.removed <= 60 ? d.text : "");
    r["_card"] = head + "\n" + d.text;
    return jsonStr(r);
}

std::string fsWriteStreaming(const Json::Value& p, const std::function<void(const std::string&, bool)>&) {
    return fs_write(p);
}

}  // namespace leviathan::tools::builtins
