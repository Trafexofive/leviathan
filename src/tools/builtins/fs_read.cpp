// src/tools/builtins/fs_read.cpp — fs_read native builtin
#include "fs_read.hpp"

#include <fnmatch.h>

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "common.hpp"

namespace fs = std::filesystem;

namespace leviathan::tools::builtins {

namespace {

// What one call hands over at most. The rest is an offset away.
constexpr size_t kReadCap = 256 * 1024;

struct Slice {
    std::string text;       // what the model gets, notes included
    size_t lines = 0;       // in the file
    size_t emitted = 0;
    bool truncated = false;
};

std::string slurp(const fs::path& path, std::string& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = "can't read " + path.string() + ": " + std::strerror(errno);
        return {};
    }
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

// Lines `from`..`from + limit - 1` (1-based, limit 0: all) within `cap` bytes.
Slice slice(const std::string& s, size_t from, size_t limit, bool numbers, size_t cap) {
    Slice out;
    std::vector<size_t> starts;
    for (size_t i = 0; i < s.size(); i = std::min(s.find('\n', i), s.size() - 1) + 1) starts.push_back(i);
    out.lines = starts.size();
    const size_t width = std::to_string(out.lines).size();
    size_t no = from;
    for (; no <= out.lines && (!limit || no < from + limit); ++no) {
        const size_t a = starts[no - 1];
        std::string line = s.substr(a, (no < out.lines ? starts[no] : s.size()) - a);
        while (!line.empty() && line.back() == '\n') line.pop_back();
        std::string mark;
        if (numbers) {
            mark = std::to_string(no);
            mark = std::string(width - mark.size(), ' ') + mark + " | ";
        }
        if (out.text.size() + mark.size() + line.size() + 1 > cap) {
            if (out.emitted) break;
            // One line larger than the cap: show its start, or nothing ever comes.
            size_t cut = cap;
            while (cut > 0 && cut < line.size() && (static_cast<unsigned char>(line[cut]) & 0xC0) == 0x80) --cut;
            const size_t all = line.size();
            line.resize(std::min(cut, line.size()));
            line += "\n" + note("line " + std::to_string(no) + " is " + humanBytes(all) + ", this is its start");
            out.text += mark + line;
            ++out.emitted;
            ++no;
            out.truncated = true;
            break;
        }
        out.text += mark + line + "\n";
        ++out.emitted;
    }
    if (no <= out.lines) {
        out.truncated = true;
        out.text += note("lines " + std::to_string(from) + " to " + std::to_string(no - 1) + " of " +
                         std::to_string(out.lines) + ". offset: " + std::to_string(no) + " reads on");
    }
    return out;
}

std::string readFileResult(const fs::path& path, const Json::Value& p) {
    std::string err;
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (!ec && size > 512u << 20)
        return jsonErr(path.string() + " is " + humanBytes(size) + ". Use exec with head, tail or sed on it");
    const std::string s = slurp(path, err);
    if (!err.empty()) return jsonErr(err);
    if (looksBinary(s))
        return jsonErr(path.string() + " is binary (" + humanBytes(s.size()) +
                       "). Use exec with file, strings or xxd to look at it");

    int from = argInt(p, {"offset", "start_line"}, 1);
    int limit = argInt(p, {"limit"}, 0);
    // start_line with end_line, the way fs_write names a range.
    const int end = argInt(p, {"end_line"}, 0);
    if (end > 0 && limit <= 0) limit = std::max(1, end - std::max(1, from) + 1);
    const size_t cap = static_cast<size_t>(std::clamp(argInt(p, {"max_bytes"}, static_cast<int>(kReadCap)), 1, 10 << 20));
    const bool numbers = argBool(p, {"line_numbers"}, true);

    const size_t total = static_cast<size_t>(std::count(s.begin(), s.end(), '\n')) + (!s.empty() && s.back() != '\n');
    if (from < 0) from = static_cast<int>(std::max<long>(1, static_cast<long>(total) + from + 1));  // -20: the last 20
    from = std::max(1, from);
    if (!s.empty() && static_cast<size_t>(from) > total)
        return jsonErr("offset " + std::to_string(from) + " is past the end: " + path.string() + " has " +
                       std::to_string(total) + (total == 1 ? " line" : " lines"));
    Slice cut = slice(s, static_cast<size_t>(from), static_cast<size_t>(std::max(0, limit)), numbers, cap);
    if (s.empty()) cut.text = note("empty file");

    Json::Value r;
    r["success"] = true;
    r["kind"] = "file";
    r["path"] = path.string();
    r["content"] = cut.text;
    r["line_numbers"] = numbers;
    r["lines"] = static_cast<Json::UInt64>(total);
    r["start_line"] = from;
    r["lines_emitted"] = static_cast<Json::UInt64>(cut.emitted);
    r["truncated"] = cut.truncated;
    return jsonStr(r);
}

std::string entryLine(const fs::directory_entry& e, const fs::path& root) {
    std::error_code ec;
    const std::string shown = e.path().lexically_relative(root).string();
    if (e.is_directory(ec)) return "dir  " + shown + "/\n";
    if (e.is_regular_file(ec)) {
        const auto size = e.file_size(ec);
        return "file " + shown + (ec ? "" : "  " + std::to_string(size) + "B") + "\n";
    }
    return "other " + shown + "\n";
}

std::string readDirectoryResult(const fs::path& root, const Json::Value& p) {
    const bool recursive = argBool(p, {"recursive"}, false);
    const bool include = argBool(p, {"include_content"}, false);
    const bool numbers = argBool(p, {"line_numbers"}, true);
    const std::string glob = argStr(p, {"pattern", "glob"}, "*");
    const int maxEntries = std::clamp(argInt(p, {"max_entries"}, 200), 1, 20000);
    const int maxFiles = std::clamp(argInt(p, {"max_files"}, 25), 1, 1000);
    const int perFile = std::max(1, argInt(p, {"per_file_limit"}, 120));

    std::string tree, contents;
    Json::Value files(Json::arrayValue);
    int entries = 0, read = 0, skippedFiles = 0, noise = 0;
    bool cut = false, stopped = false;
    const bool rootIsNoise = skipDirName(root.filename().string());
    std::function<void(const fs::path&)> visit = [&](const fs::path& dir) {
        std::vector<fs::directory_entry> kids;
        sortedEntries(dir, kids);
        for (const auto& e : kids) {
            if (stopped || cut) return;
            if (!runIsActive()) {
                stopped = true;
                return;
            }
            std::error_code ec;
            const std::string name = e.path().filename().string();
            const bool folder = e.is_directory(ec);
            if (folder && !rootIsNoise && recursive && skipDirName(name)) {
                ++noise;
                continue;
            }
            const bool wanted = folder || glob == "*" || fnmatch(glob.c_str(), name.c_str(), 0) == 0;
            if (wanted) {
                if (entries >= maxEntries) {
                    cut = true;
                    return;
                }
                tree += entryLine(e, root);
                ++entries;
            }
            if (folder && recursive && !e.is_symlink(ec)) visit(e.path());
            if (!include || !wanted || folder || !e.is_regular_file(ec)) continue;
            if (read >= maxFiles || contents.size() >= kReadCap) {
                ++skippedFiles;
                continue;
            }
            std::string err;
            const auto size = e.file_size(ec);
            if (ec || size > 4u << 20 || skipBinaryExt(e.path().extension().string())) continue;
            const std::string s = slurp(e.path(), err);
            if (!err.empty() || looksBinary(s)) continue;
            const Slice part = slice(s, 1, static_cast<size_t>(perFile), numbers, kReadCap / 4);
            contents += "\n--- " + e.path().string() + " ---\n" + (s.empty() ? note("empty file") : part.text);
            Json::Value item;
            item["path"] = e.path().string();
            item["lines"] = static_cast<Json::UInt64>(part.lines);
            item["lines_emitted"] = static_cast<Json::UInt64>(part.emitted);
            item["truncated"] = part.truncated;
            item["content"] = part.text;
            files.append(item);
            ++read;
        }
    };
    visit(root);
    if (stopped) return jsonErr("stopped by the operator");

    std::string text = tree;
    if (!entries) text += note(glob == "*" ? "empty folder" : "nothing here matches " + glob);
    if (cut) text += note("first " + std::to_string(maxEntries) + " entries. Raise max_entries or narrow path");
    if (noise) text += note(std::to_string(noise) + (noise == 1 ? " build or cache folder" : " build and cache folders") + " left out");
    text += contents;
    if (skippedFiles)
        text += "\n" + note(std::to_string(skippedFiles) + " more files not shown. Raise max_files or narrow pattern");

    Json::Value r;
    r["success"] = true;
    r["kind"] = "directory";
    r["path"] = root.string();
    r["content"] = text;
    r["tree"] = tree;
    r["files"] = files;
    r["entries"] = entries;
    r["files_read"] = read;
    r["truncated"] = cut || skippedFiles > 0;
    return jsonStr(r);
}

}  // namespace

std::string fs_read(const Json::Value& p) {
    const std::string raw = argStr(p, {"path", "file", "file_path"});
    if (raw.empty()) return jsonErr("path is required");
    const fs::path path(raw);
    std::error_code ec;
    if (!fs::exists(path, ec))
        return jsonErr(ec && ec != std::errc::no_such_file_or_directory ? raw + ": " + ec.message()
                                                                        : pathNotFound(raw));
    if (fs::is_directory(path, ec)) return readDirectoryResult(path, p);
    if (fs::is_regular_file(path, ec)) return readFileResult(path, p);
    return jsonErr(raw + " is a device, pipe or socket, not a file");
}

// A read is over before a card could be drawn from a stream of it.
std::string fsReadStreaming(const Json::Value& p, const std::function<void(const std::string&, bool)>&) {
    return fs_read(p);
}

}  // namespace leviathan::tools::builtins
