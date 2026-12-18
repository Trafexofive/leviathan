#pragma once
// Shared action: open the hub manifest-debug overlay for a specific manifest
// file (used by dedicated Tool/Relic/Feed/Workflow pages via `I`).

#include <filesystem>
#include <string>

#include "src/manifest/agent_catalog.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/ui/model/manifest_debug_model.hpp"

namespace leviathan::ui::scenes {

inline bool openManifestDebugForPath(ShellModel* model, const std::string& path,
                                     const std::string& fallbackKind = "") {
    if (!model || path.empty()) return false;
    const auto& all = catalog::discoverManifestsCached(model->dashboard.manifestDir);
    const std::string want = catalog::absPath(path);
    const catalog::ManifestEntry* hit = nullptr;
    for (const auto& e : all) {
        if (catalog::absPath(e.path) == want) {
            hit = &e;
            break;
        }
    }
    catalog::ManifestEntry synth;
    if (!hit) {
        synth.path = path;
        synth.kind = fallbackKind.empty() ? "manifest" : fallbackKind;
        synth.name = std::filesystem::path(path).parent_path().filename().string();
        if (synth.name.empty()) synth.name = std::filesystem::path(path).stem().string();
        hit = &synth;
    }
    auto info = model::buildManifestDebug(*hit, all, &model->dashboard.relicHealth);
    model->manifestDebugOpen = true;
    model->manifestDebugScroll = 0;
    model->manifestDebugMaxScroll = 0;
    model->manifestDebugFlash = "opened from " + std::string(hit->kind) + " page";
    model->manifestDebugTitle = "MANIFEST DEBUG · " + info.kind + " · " + info.name;
    model->manifestDebugPath = info.path;
    model->manifestDebugLines = std::move(info.lines);
    model->requestRoute(PendingRoute::Main);
    return true;
}

}  // namespace leviathan::ui::scenes
