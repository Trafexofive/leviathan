// src/tools/builtins/grep.cpp — grep native builtin
#include "grep.hpp"

#include <fnmatch.h>

#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <regex>

#include "common.hpp"

namespace fs = std::filesystem;

namespace leviathan::tools::builtins {

namespace {

// std::regex recurses once per character: a minified file's one long line
// overflows the stack and takes the process with it. Past this length a line
// is searched in overlapping windows.
constexpr size_t kWindow = 4000, kOverlap = 400;
// What is shown of one line, around the match.
constexpr size_t kShown = 300;

struct Search {
    std::string literal;  // searched for directly when set
    std::regex re;
    bool isRegex = false;
    bool anyCase = false;

    // Position of the match in the line, or npos.
    size_t find(const std::string& line) const {
        if (!isRegex) return (anyCase ? askLower(line) : line).find(literal);
        std::smatch m;
        if (line.size() <= kWindow) return std::regex_search(line, m, re) ? static_cast<size_t>(m.position(0)) : std::string::npos;
        for (size_t at = 0; at < line.size(); at += kWindow - kOverlap) {
            const std::string part = line.substr(at, kWindow);
            auto flags = std::regex_constants::match_default;
            if (at) flags |= std::regex_constants::match_not_bol;
            if (at + kWindow < line.size()) flags |= std::regex_constants::match_not_eol;
            if (std::regex_search(part, m, re, flags)) return at + static_cast<size_t>(m.position(0));
            if (at + kWindow >= line.size()) break;
        }
        return std::string::npos;
    }
};

bool inner(const std::string& s, size_t i) { return i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80; }

std::string shownLine(const std::string& line, size_t at) {
    if (line.size() <= kShown) return line;
    size_t a = at == std::string::npos || at < kShown / 3 ? 0 : at - kShown / 3;
    size_t b = std::min(line.size(), a + kShown);
    while (inner(line, a)) ++a;
    while (inner(line, b)) ++b;
    return (a ? "..." : "") + line.substr(a, b - a) + (b < line.size() ? "..." : "");
}

bool skipExt(const fs::path& file) {
    const std::string ext = askLower(file.extension().string());
    if (skipBinaryExt(ext)) return true;
    for (const char* e : {".png", ".jpg", ".jpeg", ".gif", ".webp", ".ico", ".zip", ".gz", ".tgz", ".xz", ".zst",
                          ".7z", ".rar", ".pdf", ".wasm", ".pyc", ".class", ".jar", ".db", ".sqlite", ".woff",
                          ".woff2", ".ttf", ".mp3", ".mp4", ".wav", ".ogg"})
        if (ext == e) return true;
    return false;
}

}  // namespace

std::string grep(const Json::Value& p) {
    std::string pattern = argStr(p, {"pattern", "query", "regex"});
    if (pattern.empty()) return jsonErr("pattern is required");
    const std::string path = argStr(p, {"path"}, ".");
    // "*.cpp, *.hpp", ["*.cpp", "*.hpp"] and "src/**/*.cpp" all say which files.
    std::vector<std::string> globs = argList(p, {"glob", "pattern_glob", "include"});
    for (size_t i = 0; i < globs.size(); ++i) {
        const size_t a = globs[i].find('{'), b = globs[i].find('}');
        if (a == std::string::npos || b == std::string::npos || b < a) continue;
        std::istringstream ss(globs[i].substr(a + 1, b - a - 1));
        const std::string head = globs[i].substr(0, a), tail = globs[i].substr(b + 1);
        globs.erase(globs.begin() + static_cast<long>(i));
        for (std::string part; std::getline(ss, part, ',');) globs.insert(globs.begin() + static_cast<long>(i++), head + part + tail);
        --i;
    }
    const int context = std::clamp(argInt(p, {"context"}, 0), 0, 20);
    const int maxMatches = std::clamp(argInt(p, {"max_matches"}, 100), 1, 5000);
    const int maxFiles = std::clamp(argInt(p, {"max_files"}, 20000), 1, 200000);

    Search what;
    what.anyCase = argBool(p, {"ignore_case", "case_insensitive"}, false);
    what.isRegex = !argBool(p, {"literal"}, false);
    if (what.isRegex && pattern.rfind("(?i)", 0) == 0) {  // the PCRE way to say it
        what.anyCase = true;
        pattern = pattern.substr(4);
    }
    // Nothing special in it: a plain search is the same and far faster.
    if (pattern.find_first_of("\\^$.|?*+()[]{}") == std::string::npos) what.isRegex = false;
    if (what.isRegex) {
        try {
            what.re = std::regex(pattern, what.anyCase ? std::regex::ECMAScript | std::regex::icase | std::regex::optimize
                                                       : std::regex::ECMAScript | std::regex::optimize);
        } catch (const std::regex_error& e) {
            return jsonErr("the pattern is no valid regex: " + std::string(e.what()) +
                           ". Escape special characters, or set literal: true to search for it as it is");
        }
    } else what.literal = what.anyCase ? askLower(pattern) : pattern;

    std::error_code ec;
    const fs::path root(path);
    if (!fs::exists(root, ec)) return jsonErr(pathNotFound(path));

    std::string text;
    Json::Value items(Json::arrayValue);
    int matches = 0, searched = 0, hitFiles = 0;
    bool full = false, capped = false, stopped = false;
    auto put = [&](const fs::path& f, int no, const std::string& line, bool isContext) {
        const char* sep = isContext ? "-" : ":";
        text += f.string() + sep + std::to_string(no) + sep + line + "\n";
        Json::Value m;
        m["path"] = f.string();
        m["line"] = no;
        m["text"] = line;
        m["context"] = isContext;
        items.append(m);
    };
    auto scan = [&](const fs::path& f) {
        std::ifstream in(f, std::ios::binary);
        if (!in) return;
        char probe[4096];
        in.read(probe, sizeof(probe));
        if (std::string(probe, static_cast<size_t>(in.gcount())).find('\0') != std::string::npos) return;
        in.clear();
        in.seekg(0);
        ++searched;
        std::deque<std::pair<int, std::string>> before;
        int after = 0, no = 0, last = 0;
        bool any = false;
        for (std::string line; std::getline(in, line);) {
            ++no;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t at = full ? std::string::npos : what.find(line);
            if (at != std::string::npos) {
                if (matches >= maxMatches) {
                    full = true;
                    return;
                }
                const int first = before.empty() ? no : before.front().first;
                if (context && !text.empty() && (!any || first > last + 1)) text += "--\n";
                for (const auto& [n, l] : before) put(f, n, shownLine(l, 0), true);
                before.clear();
                put(f, no, shownLine(line, at), false);
                if (!any) ++hitFiles;
                any = true;
                last = no;
                ++matches;
                after = context;
            } else if (after > 0) {
                put(f, no, shownLine(line, 0), true);
                last = no;
                --after;
            } else if (context) {
                before.emplace_back(no, line);
                if (static_cast<int>(before.size()) > context) before.pop_front();
            }
        }
    };
    auto wanted = [&](const fs::path& f) {
        if (globs.empty()) return true;
        const std::string name = f.filename().string(), rel = f.lexically_relative(root).string();
        for (std::string g : globs) {
            if (g.rfind("./", 0) == 0) g = g.substr(2);
            if (g.rfind("**/", 0) == 0) g = g.substr(3);
            if (fnmatch(g.c_str(), name.c_str(), 0) == 0 || fnmatch(g.c_str(), rel.c_str(), 0) == 0) return true;
        }
        return false;
    };
    const bool rootIsNoise = skipDirName(root.filename().string());
    std::function<void(const fs::path&)> visit = [&](const fs::path& dir) {
        std::vector<fs::directory_entry> kids;
        sortedEntries(dir, kids);
        for (const auto& e : kids) {
            if (!runIsActive()) stopped = true;
            if (stopped || full || capped) return;
            std::error_code se;
            if (e.is_directory(se)) {
                if (!e.is_symlink(se) && (rootIsNoise || !skipDirName(e.path().filename().string()))) visit(e.path());
            } else if (e.is_regular_file(se) && wanted(e.path()) && !skipExt(e.path()) && e.file_size(se) <= 8u << 20) {
                if (searched >= maxFiles) capped = true;
                else scan(e.path());
            }
        }
    };
    if (fs::is_directory(root, ec)) visit(root);
    else if (fs::is_regular_file(root, ec)) scan(root);
    else return jsonErr(path + " is a device, pipe or socket");
    if (stopped) return jsonErr("stopped by the operator");

    const std::string files = std::to_string(searched) + (searched == 1 ? " file" : " files");
    std::string out;
    if (!matches) {
        out = "no match for " + pattern + " in " + files;
        if (!searched && !globs.empty()) out += ". No file fits the glob";
        else if (!what.anyCase && askLower(pattern) != pattern) out += ". ignore_case: true is wider";
        out += "\n";
    } else {
        out = std::to_string(matches) + (matches == 1 ? " match in " : " matches in ") + std::to_string(hitFiles) + " of " + files + "\n" + text;
    }
    if (full) out += note("stopped at " + std::to_string(maxMatches) + " matches, there are more. Narrow path or glob, or raise max_matches");
    if (capped) out += note("stopped after " + files + ". Narrow path or glob, or raise max_files");

    Json::Value r;
    r["success"] = true;
    r["path"] = root.string();
    r["pattern"] = pattern;
    r["matches"] = matches;
    r["files_opened"] = searched;
    r["files_matched"] = hitFiles;
    r["truncated"] = full || capped;
    r["items"] = items;
    r["output"] = out;
    return jsonStr(r);
}

std::string grepStreaming(const Json::Value& p, const std::function<void(const std::string&, bool)>&) {
    return grep(p);
}

}  // namespace leviathan::tools::builtins
