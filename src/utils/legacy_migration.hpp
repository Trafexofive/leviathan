#pragma once
// One-time path migration from the pre-LEVIATHAN names (cortex-mk3 / .cortex).
// Renames legacy dirs atomically on first boot; never deletes data. If the new
// path already exists the legacy copy is left untouched (user can archive).
#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace leviathan {

inline void migrateLegacyPaths() {
    namespace fs = std::filesystem;
    auto moveIfMissing = [](const fs::path& oldp, const fs::path& newp) {
        if (oldp.empty() || newp.empty()) return;
        std::error_code ec;
        if (!fs::exists(oldp, ec)) return;
        std::error_code ec2;
        if (fs::exists(newp, ec2)) return;
        std::error_code mk;
        if (!newp.parent_path().empty()) fs::create_directories(newp.parent_path(), mk);
        std::error_code mv;
        fs::rename(oldp, newp, mv);
        if (mv) {
            std::error_code cp;
            fs::copy(oldp, newp,
                     fs::copy_options::recursive | fs::copy_options::skip_existing, cp);
        }
    };
    const char* home = std::getenv("HOME");
    if (home && home[0]) {
        const fs::path H(home);
        const char* xdgCfg = std::getenv("XDG_CONFIG_HOME");
        const fs::path cfgBase =
            (xdgCfg && xdgCfg[0]) ? fs::path(xdgCfg) : (H / ".config");
        moveIfMissing(cfgBase / "cortex-mk3", cfgBase / "leviathan");
        const char* xdgData = std::getenv("XDG_DATA_HOME");
        const fs::path dataBase =
            (xdgData && xdgData[0]) ? fs::path(xdgData) : (H / ".local" / "share");
        moveIfMissing(H / ".cortex", H / ".leviathan");
        moveIfMissing(dataBase / "cortex", dataBase / "leviathan");
        moveIfMissing(H / ".local/share/applications/cortex-mk3.desktop",
                      H / ".local/share/applications/leviathan.desktop");
    }
    // LEVIATHAN_HOME (or legacy CORTEX_HOME mirrored into it) points at a
    // workspace root whose data dir was <root>/.cortex before the rename.
    if (const char* lh = std::getenv("LEVIATHAN_HOME"); lh && lh[0]) {
        const fs::path L(lh);
        moveIfMissing(L / ".cortex", L / ".leviathan");
    }
    std::error_code ec;
    auto cwd = fs::current_path(ec);
    if (!ec) moveIfMissing(cwd / ".cortex", cwd / ".leviathan");
}


// Legacy env compatibility: old shell exports (CORTEX_HOME, CORTEX_DEV_MODE,
// ...) keep working by mirroring into LEVIATHAN_* when the new name is unset.
inline void migrateLegacyEnv() {
    static const char* kNames[] = {
        "LEVIATHAN_HOME", "LEVIATHAN_DEV_MODE", "LEVIATHAN_BOOT", "LEVIATHAN_FRAME_LOG",
        "LEVIATHAN_FRAME_LOG_MS", "LEVIATHAN_PROBE_US", "LEVIATHAN_DUMP_CELLS",
        "LEVIATHAN_TOOL_FULL", "LEVIATHAN_MANIFESTS", "LEVIATHAN_DEBUG_COMPACT",
        "LEVIATHAN_DEBUG_COMPACT_FILE", "LEVIATHAN_DEV_CWD_COPIES",
        "LEVIATHAN_SESSIONS_DIR", "LEVIATHAN_STATE_DIR", "LEVIATHAN_SERVER_TOKEN",
        "LEVIATHAN_KEYLOG", "LEVIATHAN_TUI_DEBUG_DUMP", "LEVIATHAN_DEFAULT_AGENT",
        "LEVIATHAN_NET_POLICY_FILE", "LEVIATHAN_TUI", "LEVIATHAN_TUI_SNAPSHOT",
        "LEVIATHAN_TUI_THEME", "LEVIATHAN_WORKFLOW_FULL", "LEVIATHAN_MANIFESTS",
        nullptr};
    for (int i = 0; kNames[i]; ++i) {
        const char* cur = std::getenv(kNames[i]);
        if (cur && cur[0]) continue;
        std::string old = std::string("CORTEX_") + (kNames[i] + 10);  // skip "LEVIATHAN_"
        const char* v = std::getenv(old.c_str());
        if (v && v[0]) {
            // The pre-release repo (`agent-lib-cpp`) is dead; never let a
            // stale CORTEX_HOME point the active binary at its old manifests.
            const std::string s(v);
            if (s.find("agent-lib-cpp") != std::string::npos) continue;
            setenv(kNames[i], v, 0);
        }
    }
}

}  // namespace leviathan
