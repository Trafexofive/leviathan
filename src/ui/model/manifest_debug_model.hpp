#pragma once
// Shared manifest debug snapshot (read-only, no side effects).
// Builds section lines for a single manifest entry from its file, module
// directory, ownership tree, validation checks and local manifest VCS counts.

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "src/manifest/agent_catalog.hpp"
#include "src/manifest/mini_yaml.hpp"

namespace leviathan {
namespace ui {
namespace model {

struct ManifestDebugInfo {
    std::string kind;
    std::string name;
    std::string path;
    std::string moduleDir;
    std::vector<std::string> lines;
    int warnings = 0;
    int errors = 0;
};

inline std::string mdLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline bool mdFileExists(const std::string& p) {
    std::error_code ec;
    return std::filesystem::is_regular_file(std::filesystem::path(p), ec);
}

inline bool mdHasField(const ManifestYaml::Node& root, const std::string& key) {
    return ManifestYaml::find(root, key) != nullptr;
}

inline ManifestDebugInfo buildManifestDebug(
    const catalog::ManifestEntry& m,
    const std::vector<catalog::ManifestEntry>& all,
    const std::map<std::string, bool>* relicHealth = nullptr) {
    namespace fs = std::filesystem;
    ManifestDebugInfo d;
    d.kind = m.kind;
    d.name = m.name;
    d.path = m.path;
    std::error_code ec;
    fs::path mp(m.path);
    d.moduleDir = fs::is_regular_file(mp, ec) ? mp.parent_path().string() : mp.string();

    auto add = [&](const std::string& s) { d.lines.push_back(s); };
    auto section = [&](const std::string& s) { add(""); add("── " + s + " ──"); };
    auto row = [&](const std::string& k, const std::string& v) {
        if (v.empty()) return;
        add("  " + k + ": " + v);
    };
    auto check = [&](bool ok, const std::string& text, bool warnOnly = false) {
        if (ok) add("  ✓ " + text);
        else if (warnOnly) { add("  ⚠ " + text); ++d.warnings; }
        else { add("  ✗ " + text); ++d.errors; }
    };

    section("IDENTITY");
    row("kind", m.kind);
    row("name", m.name);
    row("version", m.version.empty() ? "—" : m.version);
    row("category", m.category.empty() ? "—" : m.category);
    row("summary", m.summary.empty() ? "—" : m.summary);
    row("source", (m.source.empty() ? std::string("—") : m.source) +
                      (m.builtin ? " · builtin" : "") +
                      (m.nested ? " · nested" : "") +
                      (m.launchable ? " · launchable" : ""));
    row("root", m.manifestsRoot.empty() ? "—" : m.manifestsRoot);
    row("relPath", m.relPath.empty() ? "—" : m.relPath);
    row("path", m.path);

    section("VALIDATION");
    bool fileOk = mdFileExists(m.path);
    check(fileOk, fileOk ? "manifest file readable" : "manifest file missing: " + m.path);
    ManifestYaml::Node root;
    bool parsed = false;
    size_t bytes = 0;
    int fileLines = 0;
    if (fileOk) {
        std::ifstream in(m.path, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        std::string text = ss.str();
        bytes = text.size();
        if (!text.empty()) ++fileLines;
        for (char c : text) if (c == '\n') ++fileLines;
        check(bytes > 0, "non-empty manifest (" + std::to_string(bytes) + "B, " +
                             std::to_string(fileLines) + " lines)",
              true);
        root = ManifestYaml::parse(text);
        parsed = !root.children.empty();
        check(parsed, "YAML parsed with " + std::to_string(root.children.size()) + " top-level keys",
              true);
    }
    if (parsed) {
        std::string kindField = ManifestYaml::get(root, "kind");
        if (!kindField.empty())
            check(mdLower(kindField) == mdLower(m.kind),
                  "kind field matches (" + kindField + ")", true);
        else
            check(false, "kind field absent (entry inferred as " + m.kind + ")", true);
        std::string nameField = ManifestYaml::get(root, "name");
        if (!nameField.empty())
            check(nameField == m.name, "name field matches (" + nameField + ")", true);
        std::string lk = mdLower(m.kind);
        if (lk == "tool" || lk == "feed" || lk == "relic")
            check(mdHasField(root, "input_schema"), "input_schema present", true);
        if (lk == "tool") {
            check(mdHasField(root, "entrypoint") || mdHasField(root, "script") ||
                      mdHasField(root, "runtime") || mdHasField(root, "command") ||
                      mdHasField(root, "impl") || mdHasField(root, "implementation"),
                  "tool execution/impl field present (entrypoint/script/runtime/command)",
                  true);
        } else if (lk == "workflow") {
            check(mdHasField(root, "steps") || mdHasField(root, "workflow") ||
                      mdHasField(root, "run") || mdHasField(root, "parallel") ||
                      mdHasField(root, "actions"),
                  "workflow steps/actions field present", true);
        } else if (lk == "feed") {
            check(mdHasField(root, "source") || mdHasField(root, "kind_source") ||
                      mdHasField(root, "interval") || mdHasField(root, "cron") ||
                      mdHasField(root, "extractor") || mdHasField(root, "fetch") ||
                      mdHasField(root, "command") || mdHasField(root, "url"),
                  "feed source/cadence field present", true);
        } else if (lk == "agent") {
            check(mdHasField(root, "cognitive_engine") || mdHasField(root, "engine"),
                  "cognitive_engine present", true);
        }
        add("  keys: " + std::to_string(root.children.size()) + " top-level");
    }

    section("MODULE");
    row("module", d.moduleDir);
    if (!d.moduleDir.empty() && fs::is_directory(d.moduleDir, ec)) {
        int files = 0, subdirs = 0;
        uintmax_t totalBytes = 0;
        std::vector<std::string> top;
        for (auto& ent : fs::directory_iterator(d.moduleDir, ec)) {
            std::string fn = ent.path().filename().string();
            if (fn == ".manifest-vcs" || fn == ".trash") continue;
            if (ent.is_directory(ec)) {
                ++subdirs;
                top.push_back(fn + "/");
            } else if (ent.is_regular_file(ec)) {
                top.push_back(fn);
            }
        }
        for (auto it = fs::recursive_directory_iterator(d.moduleDir,
                                                        fs::directory_options::skip_permission_denied,
                                                        ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) break;
            std::string fn = it->path().filename().string();
            if (it->is_directory(ec)) {
                if (fn == ".manifest-vcs" || fn == ".trash") it.disable_recursion_pending();
                continue;
            }
            if (it->is_regular_file(ec)) {
                ++files;
                totalBytes += it->file_size(ec);
            }
        }
        std::sort(top.begin(), top.end());
        row("files", std::to_string(files) + " files · " +
                         std::to_string(static_cast<unsigned long long>(totalBytes)) + "B · " +
                         std::to_string(subdirs) + " subdirs");
        std::string listing;
        for (size_t i = 0; i < top.size() && i < 12; ++i) {
            if (i) listing += "  ";
            listing += top[i];
        }
        if (top.size() > 12) listing += "  …";
        row("contents", listing);
    } else {
        row("module", "(not a directory module)");
    }

    section("DETAILS");
    row("runtime", m.runtime);
    row("entrypoint", m.entrypoint);
    row("provider", m.provider);
    row("model", m.model);
    if (!m.endpoints.empty()) {
        add("  endpoints (" + std::to_string(m.endpoints.size()) + "):");
        for (size_t i = 0; i < m.endpoints.size() && i < 12; ++i)
            add("    · " + m.endpoints[i]);
        if (m.endpoints.size() > 12) add("    … +" + std::to_string(m.endpoints.size() - 12));
    }
    if (relicHealth && !m.name.empty() && relicHealth->count(m.name)) {
        bool up = relicHealth->at(m.name);
        add(std::string("  health: ") + (up ? "✓ reachable" : "✗ unreachable"));
    }
    if (m.tags.empty()) row("tags", "—");
    else {
        std::string tags;
        for (size_t i = 0; i < m.tags.size(); ++i) {
            if (i) tags += " ";
            tags += "#" + m.tags[i];
        }
        row("tags", tags);
    }
    for (size_t i = 0; i < m.extraMeta.size() && i < 16; ++i) row("meta", m.extraMeta[i]);
    row("description", m.description.empty() ? "—" : m.description);

    section("OWNERSHIP / IMPORTS");
    row("owner", m.ownerName.empty() ? "standalone"
                                     : (m.ownerName + (m.ownerPath.empty() ? "" : " · " + m.ownerPath)));
    int children = 0;
    std::map<std::string, int> byKind;
    for (const auto& e : all) {
        if (e.path == m.path) continue;
        bool owned = (!m.path.empty() && e.ownerPath == m.path);
        if (!owned && !d.moduleDir.empty() && !e.path.empty()) {
            std::string ep = e.path;
            owned = ep.size() > d.moduleDir.size() &&
                    ep.compare(0, d.moduleDir.size(), d.moduleDir) == 0 &&
                    ep[d.moduleDir.size()] == '/';
        }
        if (!owned) continue;
        ++children;
        byKind[e.kind]++;
    }
    if (children == 0) row("children", "none");
    else {
        std::string bits;
        for (const auto& kv : byKind) {
            if (!bits.empty()) bits += " · ";
            bits += kv.first + "×" + std::to_string(kv.second);
        }
        row("children", std::to_string(children) + " (" + bits + ")");
    }

    section("LOCAL VCS");
    if (!d.moduleDir.empty()) {
        fs::path vcs = fs::path(d.moduleDir) / ".manifest-vcs";
        if (fs::is_directory(vcs, ec)) {
            int snaps = 0, entries = 0;
            fs::path sr = vcs / "snapshots", er = vcs / "entries";
            if (fs::is_directory(sr, ec))
                for (auto& x : fs::directory_iterator(sr, ec))
                    if (x.is_directory()) ++snaps;
            if (fs::is_directory(er, ec))
                for (auto& x : fs::directory_iterator(er, ec))
                    if (x.is_directory()) ++entries;
            row("snapshots", std::to_string(snaps));
            row("entries", std::to_string(entries));
            row("path", vcs.string());
        } else {
            row("status", "no local .manifest-vcs yet (manifest_vcs checkpoint creates)");
        }
    }

    section("ACTIONS");
    add("  Enter  open dedicated " + std::string(m.kind.empty() ? "manifest" : m.kind) + " page");
    add("  e      export module");
    add("  d,d    archive module → .trash (recoverable)");
    add("  v      toggle tree view");
    add("  y      yank this manifest path");
    add("  Esc    close debug (or I)");

    add("");
    add("checks: " + std::to_string(d.errors) + " errors · " +
        std::to_string(d.warnings) + " warnings");
    return d;
}

}  // namespace model
}  // namespace ui
}  // namespace leviathan
