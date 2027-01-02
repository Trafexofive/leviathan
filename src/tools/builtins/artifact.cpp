// src/tools/builtins/artifact.cpp — project-local artifact store builtin
#include "artifact.hpp"
#include "common.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace fs = std::filesystem;

namespace leviathan::tools::builtins {

// Parallel puts to one key must not pick the same version number.
static std::mutex& storeMutex() {
    static std::mutex m;
    return m;
}

static fs::path artifactRoot(const Json::Value& p) {
    return fs::path(argStr(p, {"root"}, ".leviathan/artifacts")).lexically_normal();
}

static bool safePart(const std::string& s) {
    return !s.empty() && s[0] != '.' && s.find('/') == std::string::npos &&
           s.find('\\') == std::string::npos;
}

static bool plainChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '_' || c == '.';
}

// One folder per key, and never the same one for two keys: "a/b" is a%2Fb. A
// leading dot is escaped too, or the key ".." would be the store itself.
static std::string keyToPath(const std::string& key) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (size_t i = 0; i < key.size(); ++i) {
        const char c = key[i];
        if (plainChar(c) && !(i == 0 && c == '.')) {
            out += c;
            continue;
        }
        const auto b = static_cast<unsigned char>(c);
        out += '%';
        out += hex[b >> 4];
        out += hex[b & 15];
    }
    return out;
}

static std::string readFile(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

static bool writeAtomic(const fs::path& target, const std::string& content, std::string& err) {
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    if (ec) {
        err = "can't create " + target.parent_path().string() + ": " + ec.message();
        return false;
    }
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path tmp =
        target.parent_path() / ("." + target.filename().string() + ".tmp." + std::to_string(stamp));
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out) {
            fs::remove(tmp, ec);
            err = "can't write " + tmp.string();
            return false;
        }
    }
    fs::rename(tmp, target, ec);
    if (ec) {
        err = "can't replace " + target.string() + ": " + ec.message();
        std::error_code ignored;
        fs::remove(tmp, ignored);
        return false;
    }
    return true;
}

static int parseVersionFile(const fs::path& p) {
    const std::string name = p.filename().string();
    if (name.size() < 7 || name.size() > 15 || name[0] != 'v' || p.extension() != ".data") return 0;
    int v = 0;
    for (char c : name.substr(1, name.size() - 6)) {
        if (c < '0' || c > '9') return 0;
        v = v * 10 + (c - '0');
    }
    return v;
}

static std::vector<int> versionsIn(const fs::path& dir) {
    std::vector<int> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (const int v = parseVersionFile(it->path())) out.push_back(v);
    std::sort(out.begin(), out.end());
    return out;
}

static fs::path versionFile(const fs::path& dir, int v, const char* ext) {
    return dir / ("v" + std::to_string(v) + ext);
}

static bool loadMeta(const fs::path& path, Json::Value& meta) {
    std::ifstream f(path);
    Json::CharReaderBuilder b;
    std::string errs;
    return f && Json::parseFromStream(b, f, &meta, &errs) && meta.isObject();
}

static fs::path artifactDir(const fs::path& root, const std::string& ns, const std::string& key) {
    const fs::path dir = root / ns / keyToPath(key);
    std::error_code ec;
    if (fs::exists(dir, ec) || key[0] == '.') return dir;
    // Stores from before keys were escaped turned every odd character into "_".
    std::string old = key;
    for (char& c : old)
        if (!plainChar(c)) c = '_';
    const fs::path legacy = root / ns / old;
    const auto v = versionsIn(legacy);
    Json::Value meta;
    if (!v.empty() && loadMeta(versionFile(legacy, v.back(), ".json"), meta) &&
        askText(meta["key"]) == key)
        return legacy;
    return dir;
}

static std::string shownKey(const std::string& ns, const std::string& key) {
    return ns == "default" ? key : ns + "/" + key;
}

static std::string joinTags(const Json::Value& tags) {
    std::string out;
    for (const auto& t : tags) out += (out.empty() ? "" : ", ") + askText(t);
    return out;
}

static bool hasTag(const Json::Value& meta, const std::string& tag) {
    if (tag.empty()) return true;
    for (const auto& t : meta["tags"])
        if (askText(t) == tag) return true;
    return false;
}

struct Item {
    Json::Value meta;
    fs::path data;
    std::string key() const { return shownKey(askText(meta["namespace"]), askText(meta["key"])); }
    std::string line() const {
        const std::string tags = joinTags(meta["tags"]);
        return key() + "  v" + askText(meta["version"]) + "  " +
               humanBytes(static_cast<uint64_t>(meta["bytes"].isNumeric() ? meta["bytes"].asDouble() : 0)) +
               "  " + askText(meta["content_type"]) + (tags.empty() ? "" : "  #" + tags) + "\n";
    }
};

// Latest version of every artifact, newest first. `ns` empty means every namespace.
static std::vector<Item> collect(const fs::path& root, const std::string& ns) {
    std::vector<Item> items;
    std::error_code ec;
    std::vector<fs::path> spaces;
    if (!ns.empty()) spaces.push_back(root / ns);
    else
        for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_directory(ec)) spaces.push_back(it->path());
    for (const auto& space : spaces) {
        std::error_code se;
        for (fs::directory_iterator it(space, se), end; !se && it != end; it.increment(se)) {
            const auto v = versionsIn(it->path());
            Item item;
            if (v.empty() || !loadMeta(versionFile(it->path(), v.back(), ".json"), item.meta)) continue;
            item.data = versionFile(it->path(), v.back(), ".data");
            items.push_back(std::move(item));
        }
    }
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        const double x = a.meta["created_ms"].isNumeric() ? a.meta["created_ms"].asDouble() : 0;
        const double y = b.meta["created_ms"].isNumeric() ? b.meta["created_ms"].asDouble() : 0;
        return x != y ? x > y : a.key() < b.key();
    });
    return items;
}

// namespace + key out of the params. "notes/plan" is a key with a slash in it,
// unless only the namespace "notes" holds a "plan".
static bool target(const Json::Value& p, std::string& ns, std::string& key, std::string& err) {
    ns = argStr(p, {"namespace"}, "default");
    key = argStr(p, {"key", "name"});
    if (!safePart(ns)) err = "namespace must be one plain folder name, got \"" + ns + "\"";
    else if (key.empty()) err = "key is required";
    else if (key.size() > 200) err = "key is longer than 200 characters";
    else if (!p.isMember("namespace") && key.find('/') != std::string::npos) {
        const size_t cut = key.find('/');
        const fs::path root = artifactRoot(p);
        const std::string n = key.substr(0, cut), k = key.substr(cut + 1);
        if (safePart(n) && !k.empty() && versionsIn(artifactDir(root, ns, key)).empty() &&
            !versionsIn(artifactDir(root, n, k)).empty()) {
            ns = n;
            key = k;
        }
    }
    return err.empty();
}

static std::string notFound(const Json::Value& p, const std::string& ns, const std::string& key) {
    std::string msg = "no artifact " + shownKey(ns, key);
    const auto items = collect(artifactRoot(p), "");
    for (size_t i = 0; i < items.size() && i < 8; ++i) msg += (i ? ", " : ". There is: ") + items[i].key();
    if (items.empty()) msg += ". The store is empty";
    return msg;
}

static std::string opPut(const Json::Value& p) {
    std::string ns, key, err;
    if (!target(p, ns, key, err)) return jsonErr(err);
    const Json::Value& body = arg(p, {"content", "data", "text"});
    if (body.isNull()) return jsonErr("content is required");

    std::string content;
    if (body.isString()) content = body.asString();
    else {
        Json::StreamWriterBuilder w;
        w["indentation"] = "  ";
        w["emitUTF8"] = true;
        content = Json::writeString(w, body);
    }

    std::lock_guard<std::mutex> lock(storeMutex());
    const fs::path dir = artifactDir(artifactRoot(p), ns, key);
    const auto have = versionsIn(dir);
    const int version = have.empty() ? 1 : have.back() + 1;
    Json::Value meta;
    meta["namespace"] = ns;
    meta["key"] = key;
    meta["version"] = version;
    meta["artifact_id"] = ns + "/" + key + "@v" + std::to_string(version);
    meta["content_type"] =
        argStr(p, {"content_type"}, body.isString() ? "text/plain" : "application/json");
    meta["bytes"] = static_cast<Json::UInt64>(content.size());
    meta["tags"] = Json::Value(Json::arrayValue);
    for (const auto& t : argList(p, {"tags", "tag"})) meta["tags"].append(t);
    meta["created_ms"] = static_cast<Json::Int64>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    if (p.isMember("metadata")) meta["metadata"] = p["metadata"];

    const fs::path data = versionFile(dir, version, ".data");
    if (!writeAtomic(data, content, err) ||
        !writeAtomic(versionFile(dir, version, ".json"), jsonStr(meta), err))
        return jsonErr(err);

    Json::Value r;
    r["success"] = true;
    r["artifact"] = meta;
    r["path"] = data.string();
    r["output"] = "stored " + shownKey(ns, key) + " v" + std::to_string(version) + " (" +
                  humanBytes(content.size()) + ") in " + data.string();
    return jsonStr(r);
}

static std::string opGet(const Json::Value& p) {
    std::string ns, key, err;
    if (!target(p, ns, key, err)) return jsonErr(err);
    const fs::path dir = artifactDir(artifactRoot(p), ns, key);
    const auto have = versionsIn(dir);
    if (have.empty()) return jsonErr(notFound(p, ns, key));
    int version = argInt(p, {"version"}, 0);
    if (version <= 0) version = have.back();
    if (!std::count(have.begin(), have.end(), version)) {
        err = shownKey(ns, key) + " has no v" + std::to_string(version) + ". It has:";
        for (int v : have) err += " v" + std::to_string(v);
        return jsonErr(err);
    }
    Item item;
    loadMeta(versionFile(dir, version, ".json"), item.meta);
    std::string content = readFile(versionFile(dir, version, ".data"));
    if (looksBinary(content)) content = note("binary, " + humanBytes(content.size()) + ", not shown");
    const size_t cap = static_cast<size_t>(std::clamp(argInt(p, {"max_bytes"}, 256 * 1024), 1, 10 << 20));
    Json::Value r;
    r["success"] = true;
    r["artifact"] = item.meta;
    r["path"] = versionFile(dir, version, ".data").string();
    r["truncated"] = content.size() > cap;
    if (content.size() > cap) {
        size_t cut = cap;
        while (cut > 0 && (static_cast<unsigned char>(content[cut]) & 0xC0) == 0x80) --cut;
        const size_t all = content.size();
        content.resize(cut);
        content += "\n" + note("first " + humanBytes(cut) + " of " + humanBytes(all) +
                               ". fs_read " + r["path"].asString() + " reads on");
    }
    r["content"] = content;
    r["_card"] = item.line() + content;
    return jsonStr(r);
}

static std::string listResult(std::vector<Item> items, int limit, const std::string& none,
                              const std::function<std::string(const Item&)>& extra = {}) {
    std::string out;
    Json::Value arr(Json::arrayValue);
    const size_t total = items.size();
    for (size_t i = 0; i < total && i < static_cast<size_t>(limit); ++i) {
        arr.append(items[i].meta);
        out += items[i].line() + (extra ? extra(items[i]) : "");
    }
    if (total > arr.size())
        out += note(std::to_string(arr.size()) + " of " + std::to_string(total) + ", newest first. Raise limit for more");
    Json::Value r;
    r["success"] = true;
    r["artifacts"] = arr;
    r["count"] = arr.size();
    r["total"] = static_cast<Json::UInt64>(total);
    r["truncated"] = total > arr.size();
    r["output"] = total ? out : none;
    return jsonStr(r);
}

static std::string opList(const Json::Value& p) {
    const std::string ns = argStr(p, {"namespace"});
    if (!ns.empty() && !safePart(ns)) return jsonErr("namespace must be one plain folder name");
    const std::string prefix = argStr(p, {"prefix"});
    const auto tags = argList(p, {"tag", "tags"});
    auto items = collect(artifactRoot(p), ns);
    items.erase(std::remove_if(items.begin(), items.end(), [&](const Item& i) {
        if (i.key().rfind(prefix, 0) != 0 && askText(i.meta["key"]).rfind(prefix, 0) != 0) return true;
        return !std::all_of(tags.begin(), tags.end(), [&](const auto& t) { return hasTag(i.meta, t); });
    }), items.end());
    return listResult(std::move(items), std::clamp(argInt(p, {"limit"}, 100), 1, 1000),
                      prefix.empty() && tags.empty() ? "no artifacts yet" : "no artifacts match");
}

static std::string opSearch(const Json::Value& p) {
    const std::string query = argStr(p, {"query", "q"});
    if (query.empty()) return jsonErr("query is required");
    const std::string ns = argStr(p, {"namespace"});
    if (!ns.empty() && !safePart(ns)) return jsonErr("namespace must be one plain folder name");
    const std::string want = askLower(query);
    auto items = collect(artifactRoot(p), ns);
    auto hit = [&](const Item& i) -> std::string {
        const std::string data = readFile(i.data);
        if (!looksBinary(data)) {
            const size_t at = askLower(data).find(want);
            if (at != std::string::npos) {
                const size_t from = at ? data.rfind('\n', at - 1) : std::string::npos;
                const size_t a = from == std::string::npos ? 0 : from + 1;
                const size_t line = 1 + static_cast<size_t>(std::count(data.begin(), data.begin() + static_cast<long>(at), '\n'));
                return "  " + std::to_string(line) + ": " +
                       data.substr(a, std::min<size_t>(200, data.find('\n', at) - a)) + "\n";
            }
        }
        return askLower(i.key() + "\n" + jsonStr(i.meta)).find(want) != std::string::npos ? "  \n" : "";
    };
    items.erase(std::remove_if(items.begin(), items.end(), [&](const Item& i) { return hit(i).empty(); }),
                items.end());
    return listResult(std::move(items), std::clamp(argInt(p, {"limit"}, 50), 1, 500),
                      "nothing matches \"" + query + "\"",
                      [&](const Item& i) { const auto h = hit(i); return h == "  \n" ? "" : h; });
}

static std::string opDelete(const Json::Value& p) {
    std::string ns, key, err;
    if (!target(p, ns, key, err)) return jsonErr(err);
    std::lock_guard<std::mutex> lock(storeMutex());
    const fs::path dir = artifactDir(artifactRoot(p), ns, key);
    const auto have = versionsIn(dir);
    if (have.empty()) return jsonErr(notFound(p, ns, key));
    const int only = argInt(p, {"version"}, 0);
    int gone = 0;
    std::error_code ec, first;
    for (int v : have) {
        if (only > 0 && v != only) continue;
        fs::remove(versionFile(dir, v, ".json"), ec);
        if (fs::remove(versionFile(dir, v, ".data"), ec)) ++gone;
        if (ec && !first) first = ec;
    }
    fs::remove(dir, ec);  // only when nothing else is in it
    if (first) return jsonErr("can't delete " + shownKey(ns, key) + ": " + first.message());
    if (!gone) return jsonErr(shownKey(ns, key) + " has no v" + std::to_string(only));
    Json::Value r;
    r["success"] = true;
    r["removed"] = gone;
    r["output"] = "deleted " + shownKey(ns, key) + (only > 0 ? " v" + std::to_string(only) : "") +
                  (only > 0 || gone == 1 ? "" : ", all " + std::to_string(gone) + " versions");
    return jsonStr(r);
}

static std::string opStats(const Json::Value& p) {
    const fs::path root = artifactRoot(p);
    uint64_t bytes = 0;
    int versions = 0;
    const auto items = collect(root, "");
    for (const auto& i : items)
        for (int v : versionsIn(i.data.parent_path())) {
            std::error_code ec;
            const auto n = fs::file_size(versionFile(i.data.parent_path(), v, ".data"), ec);
            bytes += ec ? 0 : n;
            ++versions;
        }
    Json::Value r;
    r["success"] = true;
    r["root"] = root.string();
    r["artifacts"] = static_cast<Json::UInt64>(items.size());
    r["versions"] = versions;
    r["bytes"] = static_cast<Json::UInt64>(bytes);
    r["output"] = std::to_string(items.size()) + " artifacts, " + std::to_string(versions) +
                  " versions, " + humanBytes(bytes) + " in " + root.string();
    return jsonStr(r);
}

std::string artifact(const Json::Value& p) {
    std::string op = askLower(argStr(p, {"op", "operation", "action"}));
    // No op: content means put, a key alone means get.
    if (op.empty())
        op = !arg(p, {"content", "data", "text"}).isNull() ? "put"
             : !arg(p, {"key", "name"}).isNull()           ? "get" : "list";
    if (op == "put" || op == "create" || op == "store" || op == "save") return opPut(p);
    if (op == "get" || op == "read" || op == "load") return opGet(p);
    if (op == "list") return opList(p);
    if (op == "search") return opSearch(p);
    if (op == "delete" || op == "remove") return opDelete(p);
    if (op == "stats") return opStats(p);
    return jsonErr("unknown artifact op \"" + op + "\" (put, get, list, search, delete, stats)");
}

// Nothing here takes long enough to stream.
std::string artifactStreaming(const Json::Value& p,
                              const std::function<void(const std::string&, bool)>&) {
    return artifact(p);
}

}  // namespace leviathan::tools::builtins
