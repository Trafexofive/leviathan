#pragma once
// Settings page — ported from inkcell examples/calendar (the daily-driver TUI).
//
// The calendar does not hand-roll its settings screen: it owns an
// inkcell::widgets::SettingsPage, declares bindings into its own state, and
// lets the widget handle layout variants, sections, search, inline edit,
// confirmation modals and YAML round-trip.
//
// Cortex does the same here. The widget owns presentation and interaction;
// this file only declares which ShellModel field each row writes to, so the
// settings surface stays model-driven instead of a draw function that
// re-switches on an enum forever.
//
// Rows still pending a binding are listed in kSettingsPendingRows so the
// port is honest about its own coverage instead of silently dropping them.

#include <cstdlib>
#include <string>
#include <vector>
#include <map>
#include <fstream>
#include <filesystem>

#include "inkcell/widgets/composite/settings_page.hpp"
#include "src/ui/gfx/field_raster.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/ui/model/settings_table.hpp"
#include "src/ui/model/timeline_codec.hpp"
#include "src/ui/model/ui_prefs.hpp"
#include "src/providers/factory.hpp"

namespace cortex::mk3::ui::model {

// Separate store for the widget (its own YAML schema). Never ui.json.
inline std::string settingsWidgetPath() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0])
        return std::string(xdg) + "/cortex-mk3/settings.yml";
    if (const char* home = std::getenv("HOME"); home && home[0])
        return std::string(home) + "/.config/cortex-mk3/settings.yml";
    return "/tmp/cortex-mk3-settings.yml";
}


// Engine config file (~/.config/cortex-mk3/config, key=value) — the
// resolveEngine config tier. Settings ENGINE rows read/write it directly.
inline std::string engineConfigPath() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0])
        return std::string(xdg) + "/cortex-mk3/config";
    if (const char* home = std::getenv("HOME"); home && home[0])
        return std::string(home) + "/.config/cortex-mk3/config";
    return "/tmp/cortex-mk3-config";
}

inline std::map<std::string, std::string> readEngineConfig() {
    std::map<std::string, std::string> cfg;
    std::ifstream f(engineConfigPath());
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        while (!k.empty() && k.back() == ' ') k.pop_back();
        while (!v.empty() && v.front() == ' ') v.erase(0, 1);
        cfg[k] = v;
    }
    return cfg;
}

inline std::string engineConfigGet(const std::string& key,
                                   const std::string& fallback) {
    auto cfg = readEngineConfig();
    auto it = cfg.find(key);
    return it != cfg.end() ? it->second : fallback;
}

inline void writeEngineConfigKey(const std::string& key,
                                 const std::string& value) {
    auto cfg = readEngineConfig();
    if (value.empty())
        cfg.erase(key);
    else
        cfg[key] = value;
    std::string path = engineConfigPath();
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::ofstream f(path, std::ios::trunc);
    if (!f) return;
    f << "# Cortex MK3 Configuration\n";
    for (auto& [k, v] : cfg) f << k << "=" << v << "\n";
}

inline std::vector<std::string> bodyModeNames() {
    return {"Json", "Yaml", "Raw"};
}

// initSettingsPage — one place that describes the whole settings surface.
inline void initSettingsPage(inkcell::widgets::SettingsPage& p, ShellModel& m) {
    using inkcell::widgets::SettingsPage;
    (void)sizeof(SettingsPage);

    // Deliberately NOT uiPrefsPath(). Cortex persists UI state itself in
    // ui.json (ui_prefs.hpp); letting a second writer own the same file is how
    // zen_mode got flipped on and the app bar vanished. The widget gets its own
    // store and no autosave: ui_prefs stays the single source of truth, and
    // settings write through the ShellModel bindings.
    p.title("WORKSPACE SETTINGS").config_path(settingsWidgetPath()).auto_save(false);
    p.focus_sidebar(true);

    // ── LOOK ───────────────────────────────────────────────────────────────
    p.add_bool("LOOK", "look.hub_field", "Hub Field",
               gfx::fieldEnabled())
        .desc("Animated procedural backdrop on the hub")
        .on_change([](const inkcell::YamlValue& v) {
            gfx::setFieldEnabled(v.as_bool());
        });

    p.add_enum("LOOK", "look.theme", "Theme",
               {"Graphite", "Neon"},
               theme::activeVariant == theme::Variant::Neon ? "Neon" : "Graphite")
        .desc("Product palette across the hub and chat")
        .on_change([](const inkcell::YamlValue& v) {
            theme::set(v.as_string() == "Neon" ? theme::Variant::Neon
                                              : theme::Variant::Graphite);
        });
    {
        std::vector<std::string> shaderNames;
        for (const auto& fs : gfx::fieldShaders()) shaderNames.push_back(fs.name);
        if (shaderNames.empty()) shaderNames.push_back("none");
        int cur = gfx::activeFieldIndex();
        if (cur < 0 || cur >= static_cast<int>(shaderNames.size())) cur = 0;
        p.add_enum("LOOK", "look.shader", "Field Shader", shaderNames,
                   shaderNames[static_cast<size_t>(cur)])
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Procedural backdrop rendered behind the hub and chat")
            .on_change([](const inkcell::YamlValue& v) {
                const std::string want = v.as_string();
                const auto& all = gfx::fieldShaders();
                for (int i = 0; i < static_cast<int>(all.size()); ++i)
                    if (want == all[static_cast<size_t>(i)].name) {
                        gfx::setFieldIndex(i);
                        break;
                    }
            });
    {
        auto applyField = [](ShellModel& mm) {
            gfx::setFieldResolution(mm.fieldResolution);
            gfx::setFieldStatic(mm.fieldMotion == 1);
            gfx::setFieldBucketMs(mm.fieldIntervalMs);
            gfx::setFieldIntensityPct(mm.fieldIntensityPct);
            gfx::setFieldSpeedPermille(mm.fieldSpeedPermille);
        };
        p.add_enum("LOOK", "look.field_resolution", "Field Resolution",
                   {"Full", "Half", "Quarter"},
                   m.fieldResolution == 2 ? std::string("Quarter")
                   : m.fieldResolution == 1 ? std::string("Half")
                                            : std::string("Full"))
            .bind(&m.fieldResolution)
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Bake resolution for the animated field (Half/Quarter = cheaper)")
            .on_change([&m, applyField](const inkcell::YamlValue& v) {
                const std::string s = v.as_string();
                m.fieldResolution = s == "Quarter" ? 2 : s == "Half" ? 1 : 0;
                applyField(m);
            });
        p.add_enum("LOOK", "look.field_motion", "Field Motion",
                   {"Animated", "Static"},
                   m.fieldMotion == 1 ? std::string("Static") : std::string("Animated"))
            .bind(&m.fieldMotion)
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Static freezes the field on one frame (zero redraw tax)")
            .on_change([&m, applyField](const inkcell::YamlValue& v) {
                m.fieldMotion = v.as_string() == "Static" ? 1 : 0;
                applyField(m);
            });
        p.add_enum("LOOK", "look.field_interval", "Field Interval",
                   {"100ms", "250ms", "500ms", "1000ms"},
                   m.fieldIntervalMs <= 150 ? std::string("100ms")
                   : m.fieldIntervalMs <= 375 ? std::string("250ms")
                   : m.fieldIntervalMs <= 750 ? std::string("500ms")
                                              : std::string("1000ms"))
            .bind(&m.fieldIntervalMs)
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Animation bucket duration (lower = smoother, costlier)")
            .on_change([&m, applyField](const inkcell::YamlValue& v) {
                const std::string s = v.as_string();
                m.fieldIntervalMs = s == "100ms" ? 100 : s == "500ms" ? 500
                                    : s == "1000ms" ? 1000 : 250;
                applyField(m);
            });
        p.add_enum("LOOK", "look.field_intensity", "Field Intensity",
                   {"50%", "75%", "100%", "150%", "200%"},
                   m.fieldIntensityPct <= 62 ? std::string("50%")
                   : m.fieldIntensityPct <= 87 ? std::string("75%")
                   : m.fieldIntensityPct <= 125 ? std::string("100%")
                   : m.fieldIntensityPct <= 175 ? std::string("150%")
                                                : std::string("200%"))
            .bind(&m.fieldIntensityPct)
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Field brightness multiplier")
            .on_change([&m, applyField](const inkcell::YamlValue& v) {
                const std::string s = v.as_string();
                m.fieldIntensityPct = s == "50%" ? 50 : s == "75%" ? 75
                                      : s == "150%" ? 150 : s == "200%" ? 200 : 100;
                applyField(m);
            });
        p.add_enum("LOOK", "look.field_speed", "Field Speed",
                   {"0.5x", "1x", "1.5x", "2x"},
                   m.fieldSpeedPermille < 750 ? std::string("0.5x")
                   : m.fieldSpeedPermille < 1250 ? std::string("1x")
                   : m.fieldSpeedPermille < 1750 ? std::string("1.5x")
                                                 : std::string("2x"))
            .bind(&m.fieldSpeedPermille)
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Field animation speed multiplier")
            .on_change([&m, applyField](const inkcell::YamlValue& v) {
                const std::string s = v.as_string();
                m.fieldSpeedPermille = s == "0.5x" ? 500 : s == "1.5x" ? 1500
                                       : s == "2x" ? 2000 : 1000;
                applyField(m);
            });
    }
    }

    p.add_enum("LOOK", "look.route_anim", "Route Animation",
               {"Off", "Snappy", "Smooth"},
               m.routeAnimMs <= 0 ? std::string("Off")
               : m.routeAnimMs <= 240 ? std::string("Snappy")
                                      : std::string("Smooth"))
        .bind(&m.routeAnimMs)
        .desc("Scene-switch entry slide duration (page cycling feels)")
        .on_change([&m](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.routeAnimMs = s == "Off" ? 0 : s == "Smooth" ? 320 : 160;
        });

    // ── CHAT ───────────────────────────────────────────────────────────────
    p.add_bool("CHAT", "chat.thoughts", "Thoughts", m.showThoughts)
        .bind(&m.showThoughts)
        .desc("Show model reasoning blocks in the transcript");
    p.add_bool("CHAT", "chat.short_cards", "Short Cards", m.truncateBodies)
        .bind(&m.truncateBodies)
        .desc("Clamp tool bodies to a preview height");
    p.add_enum("CHAT", "chat.action_body", "Action Body", bodyModeNames(),
               bodyModeNames()[static_cast<size_t>(static_cast<int>(m.actionBodyMode))])
        .desc("Rendering mode for outgoing action bodies")
        .on_change([&m](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            if (s == "Yaml") m.actionBodyMode = BodyRenderMode::PrettyYaml;
            else if (s == "Raw") m.actionBodyMode = BodyRenderMode::Raw;
            else m.actionBodyMode = BodyRenderMode::PrettyJson;
        });
    p.add_enum("CHAT", "chat.result_body", "Result Body", bodyModeNames(),
               bodyModeNames()[static_cast<size_t>(static_cast<int>(m.resultBodyMode))])
        .desc("Rendering mode for tool result bodies")
        .on_change([&m](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            if (s == "Yaml") m.resultBodyMode = BodyRenderMode::PrettyYaml;
            else if (s == "Raw") m.resultBodyMode = BodyRenderMode::Raw;
            else m.resultBodyMode = BodyRenderMode::PrettyJson;
        });
    p.add_enum("CHAT", "chat.markdown", "Markdown",
               {"Legacy", "Md4c", "Plain"},
               m.markdownBackend == 1 ? std::string("Md4c")
               : m.markdownBackend == 2 ? std::string("Plain")
                                       : std::string("Legacy"))
        .bind(&m.markdownBackend)
        .desc("Markdown renderer for reader/inspector (Legacy = built-in heuristic)")
        .on_change([&m](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.markdownBackend = s == "Md4c" ? 1 : s == "Plain" ? 2 : 0;
        });
    p.add_bool("CHAT", "chat.raw_stream", "Raw Stream", m.showRaw)
        .bind(&m.showRaw)
        .desc("Show the undecorated model stream");
    p.add_bool("CHAT", "chat.field_bg", "Chat Field Bg", m.chatFieldEnabled)
        .bind(&m.chatFieldEnabled)
        .desc("Animated backdrop inside the chat view");
    p.add_enum("CHAT", "chat.body_view", "Body View",
               {"Stream", "Compact", "Alt"},
               m.chatBodyMode == 1 ? std::string("Compact") : m.chatBodyMode == 2 ? std::string("Alt") : std::string("Stream"))
        .desc("Stream / Compact / Alt two-pane inspector")
        .on_change([&m](const inkcell::YamlValue& v) {
            m.chatBodyMode = v.as_string() == "Compact" ? 1 : v.as_string() == "Alt" ? 2 : 0;
        });
    p.add_enum("CHAT", "chat.footer_pane", "Footer Pane",
               {"Live", "Session", "Engine"},
               m.chatFooterPane == chat::ChatFooterPane::Session ? std::string("Session")
               : m.chatFooterPane == chat::ChatFooterPane::Engine ? std::string("Engine")
                                                                 : std::string("Live"))
        .desc("Which pane the chat footer shows by default")
        .on_change([&m](const inkcell::YamlValue& v) {
            const std::string s2 = v.as_string();
            m.chatFooterPane = s2 == "Session" ? chat::ChatFooterPane::Session
                               : s2 == "Engine" ? chat::ChatFooterPane::Engine
                                                : chat::ChatFooterPane::Live;
        });
    p.add_enum("CHAT", "chat.footer_density", "Footer Density",
               {"Auto", "Compact", "Expanded"},
               m.footerDensity == 1 ? std::string("Compact")
               : m.footerDensity == 2 ? std::string("Expanded")
                                      : std::string("Auto"))
        .bind(&m.footerDensity)
        .desc("Auto: idle 3 rows, live 4, detail panes 5 · Compact: always 3 · Expanded: always 5")
        .on_change([&m](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.footerDensity = s == "Compact" ? 1 : s == "Expanded" ? 2 : 0;
        });
    p.add_bool("CHAT", "chat.live_follow", "Live Follow", m.autoFollowLive)
        .bind(&m.autoFollowLive)
        .desc("Stick to the streaming tail while a turn is live");

    // ── CHROME ─────────────────────────────────────────────────────────────
    p.add_bool("CHROME", "chrome.zen", "Zen Mode", m.zenMode)
        .bind(&m.zenMode)
        .desc("Hide the app bar and auto-hide the nav pill");
    p.add_bool("CHROME", "chrome.header", "Header Bar", m.headerVisible)
        .bind(&m.headerVisible)
        .desc("Show the app bar (title + section context) at the top");
    p.add_bool("CHROME", "chrome.nav_pill", "Nav Pill", m.navPillEnabled)
        .bind(&m.navPillEnabled)
        .desc("Floating section dock at the bottom of the hub");
    p.add_enum("CHROME", "chrome.pill_hide", "Pill Auto-Hide",
               {"Never", "1s", "2s", "3s", "5s"},
               m.navPillHideMs <= 0    ? std::string("Never")
               : m.navPillHideMs <= 1500 ? std::string("1s")
               : m.navPillHideMs <= 2500 ? std::string("2s")
               : m.navPillHideMs <= 4000 ? std::string("3s")
                                         : std::string("5s"))
        .desc("Idle delay before the pill retracts in zen mode")
        .on_change([&m](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.navPillHideMs = s == "Never" ? 0
                              : s == "1s"  ? 1000
                              : s == "2s"  ? 2000
                              : s == "3s"  ? 3000
                                           : 5000;
        });

    // ── SESSION ────────────────────────────────────────────────────────────
    p.add_enum("CHROME", "chrome.start_page", "Start Page",
               {"Home", "Sessions", "Manifests"},
               m.startSectionPref == 1   ? std::string("Sessions")
               : m.startSectionPref == 2 ? std::string("Manifests")
                                         : std::string("Home"))
        .desc("Hub section shown at launch (ui.json start_section)")
        .on_change([&m](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.startSectionPref = s == "Sessions" ? 1 : s == "Manifests" ? 2 : 0;
        });
    p.add_bool("SESSION", "session.sub_agents", "Sub-Agents Shown",
               m.dashboard.showSubSessions)
        .desc("Nest sub-agent sessions under their parent (Sessions page)")
        .on_change([&m](const inkcell::YamlValue& v) {
            m.dashboard.showSubSessions = v.as_bool();
            m.dashboard.refreshSessions(session::SessionManager(), m.globalSessions);
        });
    p.add_path("SESSION", "session.default_agent", "Default Agent", m.defaultAgentName)
        .bind(&m.defaultAgentName)
        .desc("Agent manifest used when none is named (builtin is final fallback)")
        .on_change([&m](const inkcell::YamlValue& v) { m.defaultAgentName = v.as_string(); });
    p.add_path("SESSION", "session.cwd", "Working Directory", m.sessionCwd)
        .bind(&m.sessionCwd)
        .desc("Directory the agent operates in")
        .on_change([&m](const inkcell::YamlValue& v) { m.sessionCwd = v.as_string(); });
    p.add_enum("SESSION", "session.scope", "Session Scope",
               {"Project", "Global"},
               m.globalSessions ? "Global" : "Project")
        .desc("Store sessions beside the project or in the global store")
        .on_change([&m](const inkcell::YamlValue& v) {
            m.globalSessions = v.as_string() == "Global";
        });
    p.add_bool("SESSION", "session.remember_cwd", "Remember Cwd", m.rememberLastCwd)
        .bind(&m.rememberLastCwd)
        .desc("Reuse the previous working directory on launch");
    p.add_bool("SESSION", "session.keep_live", "Keep Live", m.keepLiveOnCwdChange)
        .bind(&m.keepLiveOnCwdChange)
        .desc("Keep the live turn attached when the cwd changes");

    // ── DEV ────────────────────────────────────────────────────────────────
    // ── ENGINE (config-file tier: ~/.config/cortex-mk3/config) ─────────
    // Precedence (resolveEngine): CLI flag > session > agent.yml > config >
    // default. These rows write the config tier — they apply when a manifest
    // omits its engine and on the builtin fallback surface.
    {
        static const std::vector<std::string> provList = providers::availableProviders();
        m.engineProvider = engineConfigGet("provider", m.engineProvider);
        m.engineModel = engineConfigGet("model", m.engineModel);
        m.engineManifestDir = engineConfigGet("manifest_dir", m.engineManifestDir);
        m.engineSystemPrompt = engineConfigGet("system_prompt", m.engineSystemPrompt);
        p.add_enum("ENGINE", "engine.provider", "Default Provider",
                   provList.empty() ? std::vector<std::string>{"opencode-go"} : provList,
                   m.engineProvider)
            .bind(&m.engineProvider)
            .desc("Config tier — applies when manifest omits engine (builtin fallback)")
            .on_change([&m](const inkcell::YamlValue& v) {
                m.engineProvider = v.as_string();
                writeEngineConfigKey("provider", m.engineProvider);
            });
        p.add_path("ENGINE", "engine.model", "Default Model", m.engineModel)
            .bind(&m.engineModel)
            .desc("Config-tier model (only inherited with config provider)")
            .on_change([&m](const inkcell::YamlValue& v) {
                m.engineModel = v.as_string();
                writeEngineConfigKey("model", m.engineModel);
            });
        p.add_path("ENGINE", "engine.manifest_dir", "Manifest Dir", m.engineManifestDir)
            .bind(&m.engineManifestDir)
            .desc("Manifest discovery root when --manifest-dir is absent")
            .on_change([&m](const inkcell::YamlValue& v) {
                m.engineManifestDir = v.as_string();
                writeEngineConfigKey("manifest_dir", m.engineManifestDir);
            });
        p.add_path("ENGINE", "engine.system_prompt", "System Prompt", m.engineSystemPrompt)
            .bind(&m.engineSystemPrompt)
            .desc("System prompt override path (config tier)")
            .on_change([&m](const inkcell::YamlValue& v) {
                m.engineSystemPrompt = v.as_string();
                writeEngineConfigKey("system_prompt", m.engineSystemPrompt);
            });
    }

    // ── INFO / ACTIONS ────────────────────────────────────────────────
    p.add_info("INFO", "info.prefs", "UI Prefs Path", [] { return uiPrefsPath(); })
        .desc("Where Cortex persists UI state");
    p.add_info("INFO", "info.build", "Build", [] {
        std::string b = "v3.1.0";
#ifdef CORTEX_BUILD_STAMP
        b += " · b" CORTEX_BUILD_STAMP;
#endif
        return b;
    })
        .desc("Binary build stamp (footer shows the same commit)");
    p.add_info("INFO", "info.tools", "Loaded Tools", [&m] {
                   return std::to_string(m.rootAgent ? m.rootAgent->toolNames().size() : 0);
               })
        .desc("Tools imported by the active manifest");
    p.add_action("ACTIONS", "action.save", "Save Preferences", "Save",
                 [&m]() { persistUiPrefs(m); })
        .desc("Write the current UI state to disk now");
    p.add_path("DEV", "dev.frame_log", "Frame Log Path", m.devFrameLogPath)
        .bind(&m.devFrameLogPath)
        .desc("Per-frame draw log file (live; empty = off)")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            if (s.empty())
                ::unsetenv("CORTEX_FRAME_LOG");
            else
                ::setenv("CORTEX_FRAME_LOG", s.c_str(), 1);
        });
    p.add_path("DEV", "dev.key_log", "Key Log Path", m.devKeyLogPath)
        .bind(&m.devKeyLogPath)
        .desc("Key-event trace file (live; empty = off)")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            if (s.empty())
                ::unsetenv("CORTEX_KEYLOG");
            else
                ::setenv("CORTEX_KEYLOG", s.c_str(), 1);
        });
    p.add_bool("DEV", "dev.mode", "Dev Mode", m.uiDevMode)
        .bind(&m.uiDevMode)
        .desc("Frame stats in the app bar and debug commands in the palette");
}

}  // namespace cortex::mk3::ui::model
