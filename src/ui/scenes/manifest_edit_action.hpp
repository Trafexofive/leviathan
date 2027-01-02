#pragma once
// Open a manifest in the operator's own editor, at a line. The running agent
// follows the file, so saving there is all it takes to change it.

#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <set>
#include <sstream>
#include <string>

#include "src/manifest/agent_catalog.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/ui/model/inkcell_app_model.hpp"

namespace leviathan::ui::scenes {

inline std::string shellQuoted(const std::string& s) {
    std::string out = "'";
    for (char c : s) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}

// $VISUAL, $EDITOR, or the first of the usual ones that is installed.
inline std::string operatorsEditor() {
    for (const char* var : {"VISUAL", "EDITOR"})
        if (const char* e = std::getenv(var); e && *e) return e;
    const char* path = std::getenv("PATH");
    for (const char* name : {"nvim", "vim", "vi", "nano"}) {
        std::istringstream dirs(path ? path : "/usr/bin:/bin");
        for (std::string d; std::getline(dirs, d, ':');)
            if (::access((d + "/" + name).c_str(), X_OK) == 0) return name;
    }
    return {};
}

inline std::string editorCommand(const std::string& editor, const std::string& path, int line) {
    // `nvim -f` is an editor with a flag; only the program's name tells how it
    // takes a line.
    const std::string name = std::filesystem::path(editor.substr(0, editor.find(' '))).filename().string();
    static const std::set<std::string> plus = {"vi", "vim", "nvim", "nano", "micro", "emacs", "emacsclient", "kak", "joe", "ne"};
    if (line > 0 && plus.count(name)) return editor + " +" + std::to_string(line) + " " + shellQuoted(path);
    if (line > 0 && (name == "hx" || name == "helix")) return editor + " " + shellQuoted(path + ":" + std::to_string(line));
    return editor + " " + shellQuoted(path);
}

inline bool openInEditor(ShellModel& m, const std::string& path, int line = 0) {
    std::error_code ec;
    if (path.empty() || !std::filesystem::is_regular_file(path, ec)) {
        m.dashboard.flashNotice("nothing to edit here");
        return true;
    }
    const std::string editor = operatorsEditor();
    if (editor.empty() || !m.suspendTui || !m.resumeTui) {
        m.dashboard.flashNotice(editor.empty() ? "set $EDITOR to edit this" : "this view cannot open an editor");
        return true;
    }
    m.suspendTui();
    const int rc = std::system(editorCommand(editor, path, line).c_str());
    m.resumeTui();
    m.fullFrameRequested = true;
    m.manifestLookedAtMs = 0;  // look at it now
    catalog::invalidateManifestCache();
    if (rc != 0) m.dashboard.flashNotice(editor + " ended with an error");
    return true;
}

// Open `path` on the page that edits manifests (manifest_edit_scene.hpp). The way
// back leads to the page it was opened from. What is no manifest goes to $EDITOR.
inline bool editManifest(ShellModel& m, const std::string& path, int line = 0) {
    std::error_code ec;
    if (path.empty() || !std::filesystem::is_regular_file(path, ec)) {
        m.dashboard.flashNotice("nothing to edit here");
        return true;
    }
    if (std::filesystem::path(path).extension() != ".yml") return openInEditor(m, path, line);
    auto& e = m.manifestEdit;
    e.path = path;
    e.line = line;
    e.trail.clear();
    const auto& p = m.activePage;
    e.back = p == "Chat" ? PendingRoute::Agent : p == "Tool" ? PendingRoute::Tool : p == "Relic" ? PendingRoute::Relic
           : p == "Feed" ? PendingRoute::Feed : p == "Workflow" ? PendingRoute::Workflow : PendingRoute::Main;
    e.backToKindItem = m.detailFromKindList;
    m.requestRoute(PendingRoute::Edit);
    return true;
}

// The file behind a name that an agent imports; its own manifest without one.
inline std::string ownManifest(const Agent* agent, const std::string& name) {
    if (!agent || agent->config().manifestPath.empty()) return {};
    const auto& c = agent->config();
    if (name.empty() || name == c.name) return c.manifestPath;
    if (name == "system") return c.systemPromptPath;
    if (name == "harness") return c.harnessPath;
    if (name == "persona") return c.personaPath;
    if (name == "user") return c.userPath;
    for (const auto& m : ManifestLoader::scan(c.manifestPath).modules) {
        const std::filesystem::path p(m.path);
        if (!m.path.empty() && (m.name == name || p.stem() == name || p.parent_path().filename() == name)) return m.path;
    }
    return {};
}

}  // namespace leviathan::ui::scenes
