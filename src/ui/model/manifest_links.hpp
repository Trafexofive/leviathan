#pragma once
// What a manifest names: the file behind a line, what it owns, and what could
// still go there. For the editor; nothing here changes anything.

#include <algorithm>
#include <filesystem>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "src/manifest/agent_catalog.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/ui/model/manifest_doc.hpp"

namespace leviathan::ui::model {

// "import.tools" → "tool"; "" for anything else.
inline std::string importKind(const std::string& path) {
    for (const char* k : {"tool", "feed", "relic", "agent", "workflow", "skill"}) {
        const std::string at = std::string("import.") + k + "s";
        if (path == at || path.rfind(at + "[]", 0) == 0) return k;
    }
    return {};
}

// Where a module that is named in an import lives. Empty when it has no file.
inline std::string moduleFile(const std::string& from, const std::string& kind, std::string name) {
    namespace fs = std::filesystem;
    const std::string file = kind == "skill" ? "SKILL.md" : kind + ".yml";
    std::error_code ec;
    if (ManifestLoader::isPathImport(name)) {
        const auto p = ManifestLoader::importedFile(from, name, file.c_str());
        return fs::is_regular_file(p, ec) ? p : std::string();
    }
    name = ManifestLoader::stripBuiltinPrefix(name);
    if (kind == "tool") return ManifestLoader::builtinToolPath(name, from);
    if (kind == "workflow") {
        const auto p = catalog::findShared("workflows/" + name + ".yml", from);
        if (!p.empty()) return p;
    }
    return catalog::findShared(kind + "s/" + name + "/" + file, from);
}

// The file that line i is about, or nothing.
inline std::string linkAt(const ManifestDoc& d, int i) {
    namespace fs = std::filesystem;
    if (i < 0 || i >= d.size()) return {};
    const auto& l = d.at(i);
    if (l.blank || l.comment || l.text) return {};
    std::string v = d.value(i);
    if (v.size() > 1 && (v[0] == '"' || v[0] == '\'')) v = v.substr(1, v.size() - 2);
    if (v.empty()) return {};
    if (const auto kind = importKind(l.path); !kind.empty() && l.item) {
        if (v[0] == '{') {  // { use: watch, as: log }
            const auto root = ManifestYaml::parse("x: " + v);
            if (!root.children.empty()) v = ManifestYaml::get(root.children[0], "use", ManifestYaml::get(root.children[0], "name"));
        }
        return v.empty() || v[0] == '[' ? std::string() : moduleFile(d.path(), kind, v);
    }
    // Anything that is the name of a file from here: a prompt, a script.
    if (v.find('/') == std::string::npos && v.find('.') == std::string::npos) return {};
    if (v.find(' ') != std::string::npos || v.find("://") != std::string::npos) return {};
    const fs::path p = fs::path(v).is_absolute() ? fs::path(v) : fs::path(d.path()).parent_path() / v;
    std::error_code ec;
    return fs::is_regular_file(p, ec) ? p.lexically_normal().string() : std::string();
}

struct ManifestChild {
    std::string kind, name, path;
};

// A manifest and the manifests under it, itself first.
inline std::vector<ManifestChild> ownedManifests(const std::string& path) {
    std::vector<ManifestChild> out;
    std::set<std::string> seen;
    auto add = [&](const std::string& kind, const std::string& name, const std::string& file) {
        std::error_code ec;
        const auto real = std::filesystem::weakly_canonical(file, ec).string();
        if (std::filesystem::path(file).extension() == ".yml" && seen.insert(real).second) out.push_back({kind, name, file});
    };
    ManifestDoc d;
    d.open(path);
    add(d.kind(), d.name(), path);
    if (d.kind() == "agent")
        for (const auto& m : ManifestLoader::scan(path).modules)
            if (!m.path.empty()) add(m.kind, m.name, m.path);
    return out;
}

// Something that `add` can put in.
struct ManifestOffer {
    std::string label;  // what is shown and searched
    std::string about;
    std::string path;   // the setting, or the list that gets the item
    std::string value;
    std::string kind;   // of a module; empty for a setting
};

// The modules of a kind that this agent does not import yet, by their names.
inline void offerModules(const ManifestDoc& d, const std::string& kind, const std::string& manifestDir,
                         std::vector<ManifestOffer>& out) {
    namespace fs = std::filesystem;
    const std::string list = "import." + kind + "s";
    std::set<std::string> have = {catalog::absPath(d.path())};
    for (int i = 0; i < d.size(); ++i)
        if (d.at(i).path.rfind(list, 0) == 0) {
            auto v = d.value(i);
            for (char& c : v)
                if (c == '[' || c == ']' || c == ',') c = ' ';
            std::istringstream words(v);  // `[exec, grep]` holds several
            for (std::string w; words >> w;) {
                have.insert(w);
                if (const auto f = moduleFile(d.path(), kind, w); !f.empty()) have.insert(catalog::absPath(f));
            }
            if (const auto f = linkAt(d, i); !f.empty()) have.insert(catalog::absPath(f));
        }
    const size_t from = out.size();
    for (const auto& e : catalog::discoverManifestsCached(manifestDir)) {
        if (e.kind != kind || have.count(catalog::absPath(e.path)) || have.count(e.name)) continue;
        std::string name = e.name;
        if (catalog::absPath(moduleFile(d.path(), kind, name)) != catalog::absPath(e.path)) {
            std::error_code ec;
            const auto rel = fs::relative(e.path, fs::path(d.path()).parent_path(), ec).string();
            name = ec || rel.empty() ? e.path : rel[0] == '.' ? rel : "./" + rel;
        }
        out.push_back({e.name, e.summary, list, name, kind});
    }
    std::stable_sort(out.begin() + static_cast<std::ptrdiff_t>(from), out.end(), [](const auto& a, const auto& b) { return a.label < b.label; });
}

// All that could still go into this manifest, what fits the marked line first.
inline std::vector<ManifestOffer> offersAt(const ManifestDoc& d, int line, const std::string& manifestDir) {
    std::vector<ManifestOffer> out;
    const std::string at = line >= 0 && line < d.size() ? d.at(line).path : std::string();
    const auto here = importKind(at);
    if (!here.empty()) offerModules(d, here, manifestDir, out);
    std::string block = at;
    if (line >= 0 && line < d.size() && (!d.value(line).empty() || d.blockEnd(line) == line + 1)) {
        const auto dot = at.rfind('.');
        block = dot == std::string::npos ? "" : at.substr(0, dot);
    }
    for (bool near : {true, false}) {
        for (const auto& s : manifestSettings(d.kind())) {
            const std::string path = s.path;
            const bool fits = block.empty() ? path.find('.') == std::string::npos : path.rfind(block + ".", 0) == 0;
            if (fits != near || s.is == ManifestSetting::Is::Block || d.find(path) >= 0) continue;
            if (std::string(s.about).find("older name") != std::string::npos || std::string(s.about).rfind("the same as", 0) == 0) continue;
            out.push_back({path, s.about, path, s.start, ""});
        }
        if (near && d.kind() == "agent")
            for (const char* kind : {"tool", "feed", "relic", "workflow", "agent", "skill"})
                if (here != kind) offerModules(d, kind, manifestDir, out);
    }
    return out;
}

}  // namespace leviathan::ui::model
