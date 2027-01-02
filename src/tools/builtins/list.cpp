// src/tools/builtins/list.cpp — list native builtin
#include "list.hpp"
#include "common.hpp"

#include <fnmatch.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

namespace leviathan::tools::builtins {

static bool typeAllowed(const fs::directory_entry& e, const std::string& type) {
    std::error_code ec;
    if (type == "file")
        return e.is_regular_file(ec);
    if (type == "dir" || type == "directory")
        return e.is_directory(ec);
    if (type == "symlink")
        return e.is_symlink(ec);
    return type == "all" || type.empty();
}

static bool nameAllowed(const fs::path& path, const std::string& pattern) {
    if (pattern.empty() || pattern == "*")
        return true;
    return fnmatch(pattern.c_str(), path.filename().string().c_str(), 0) == 0;
}

static std::string entryType(const fs::directory_entry& e) {
    std::error_code ec;
    if (e.is_directory(ec))
        return "dir";
    if (e.is_regular_file(ec))
        return "file";
    if (e.is_symlink(ec))
        return "symlink";
    return "other";
}

static Json::Value entryJson(const fs::directory_entry& e, const fs::path& root, bool relative) {
    std::error_code ec;
    Json::Value item;
    item["path"] = relative && e.path() != root ? e.path().lexically_relative(root).string() : e.path().string();
    item["name"] = e.path().filename().string();
    item["type"] = entryType(e);
    if (e.is_symlink(ec)) item["link"] = fs::read_symlink(e.path(), ec).string();
    if (e.is_regular_file(ec)) {
        const auto size = e.file_size(ec);
        if (!ec) item["size"] = static_cast<Json::UInt64>(size);
    }
    return item;
}

static void appendTextEntry(std::ostringstream& out, const Json::Value& item) {
    out << item["type"].asString();
    if (item["type"].asString().size() < 4)
        out << " ";
    out << " " << item["path"].asString();
    if (item["type"].asString() == "dir") out << "/";
    if (item.isMember("link")) out << " -> " << item["link"].asString();
    if (item.isMember("size"))
        out << "  " << item["size"].asUInt64() << "B";
    out << "\n";
}

std::string list(const Json::Value& p) {
    return listStreaming(p, {});
}

std::string listStreaming(const Json::Value& p,
                          const std::function<void(const std::string&, bool)>&) {
    const std::string path = argStr(p, {"path"}, ".");
    const std::string pattern = argStr(p, {"pattern", "glob"}, "*");
    const bool recursive = argBool(p, {"recursive"}, false);
    const bool relative = argBool(p, {"relative"}, true);
    const std::string type = askLower(argStr(p, {"type"}, "all"));
    if (type != "all" && type != "file" && type != "dir" && type != "directory" && type != "symlink")
        return jsonErr("type must be all, file, dir or symlink, got \"" + type + "\"");
    const int maxEntries = std::clamp(argInt(p, {"max_entries"}, 200), 1, 5000);

    std::error_code ec;
    const fs::path root(path);
    if (!fs::exists(root, ec)) return jsonErr(pathNotFound(path));

    Json::Value entries(Json::arrayValue);
    std::ostringstream out;
    bool truncated = false, stopped = false;
    int skippedNoise = 0, skippedLarge = 0;
    // Listing build/ itself is fine. Inside anything else it is noise.
    const bool rootIsNoise = skipDirName(root.filename().string());
    auto add = [&](const fs::directory_entry& e) {
        if (!typeAllowed(e, type) || !nameAllowed(e.path(), pattern)) return;
        if ((int)entries.size() >= maxEntries) {
            truncated = true;
            return;
        }
        Json::Value item = entryJson(e, root, relative);
        appendTextEntry(out, item);
        entries.append(item);
    };
    std::function<void(const fs::path&)> visit = [&](const fs::path& dir) {
        std::vector<fs::directory_entry> kids;
        sortedEntries(dir, kids);
        for (const auto& e : kids) {
            if (truncated || stopped) return;
            if (!runIsActive()) {
                stopped = true;
                return;
            }
            std::error_code se;
            const std::string name = e.path().filename().string();
            if (!rootIsNoise) {
                if (skipDirName(name) ||
                    (e.is_regular_file(se) && skipBinaryExt(e.path().extension().string()))) {
                    ++skippedNoise;
                    continue;
                }
                if (e.is_regular_file(se) && e.file_size(se) > 8ull * 1024 * 1024 && !se) {
                    ++skippedLarge;
                    continue;
                }
            }
            add(e);
            // A linked folder can lead back to its own parent.
            if (recursive && e.is_directory(se) && !e.is_symlink(se)) visit(e.path());
        }
    };
    if (fs::is_directory(root, ec)) visit(root);
    else add(fs::directory_entry(root));
    if (stopped) return jsonErr("stopped by the operator");

    std::string text = out.str();
    if (entries.empty())
        text = pattern == "*" && type == "all" ? "(empty folder)\n"
                                               : "(nothing matches" + (recursive ? std::string() : std::string(" here. recursive: true looks deeper")) + ")\n";
    if (truncated) text += note("first " + std::to_string(maxEntries) + " entries. Raise max_entries or narrow it with pattern");
    if (skippedNoise || skippedLarge)
        text += note("left out: " + (skippedNoise ? std::to_string(skippedNoise) + " build, cache or binary entries" : std::string()) +
                     (skippedNoise && skippedLarge ? ", " : "") +
                     (skippedLarge ? std::to_string(skippedLarge) + " files over 8 MB" : std::string()));
    Json::Value r;
    r["success"] = true;
    r["path"] = root.string();
    r["count"] = static_cast<Json::UInt64>(entries.size());
    r["truncated"] = truncated;
    r["skipped_noise"] = skippedNoise;
    r["skipped_large"] = skippedLarge;
    r["entries"] = entries;
    r["output"] = text;
    return jsonStr(r);
}

}  // namespace leviathan::tools::builtins
