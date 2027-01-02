#pragma once
// Settings page — model-driven binding surface for the inkcell SettingsPage.
//
// The widget owns presentation and interaction (sections, search, inline
// edit, modals, inspector); this file declares which ShellModel field /
// gfx global / config-file key each row writes to. Every row is wired to a
// real, live effect and persists through ui.json (persistUiPrefs) or the
// engine config tier (~/.config/leviathan/config) — no placeholder rows.
//
// Persistence model:
//   · Model-backed rows mutate ShellModel in on_change, then call
//     persistUiPrefs(m) so the change reaches ui.json immediately (the
//     quit-time flush is the safety net, not the only writer).
//   · Enum rows never .bind() an int whose encoding differs from the option
//     index — push_to_bound writes the INDEX, which previously risked
//     corrupting ms/percent fields on a YAML reload. Binds are only used
//     where index == stored encoding (or on bools / strings).
//
// Sections: LOOK · CHAT · PALETTE · CONTEXT · MODEL · SESSION · OVERLAYS · KEYS ·
// DEV · ACTIONS.

#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>
#include <map>
#include <fstream>
#include <filesystem>

#include "inkcell/widgets/composite/settings_page.hpp"
#include "build/build_stamp.hpp"
#include "src/core/cost.hpp"
#include "src/voice/voice.hpp"
#include "src/ui/gfx/field_raster.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/ui/model/inkcell_commands.hpp"
#include "src/manifest/agent_catalog.hpp"
#include "src/ui/model/settings_table.hpp"
#include "src/ui/model/timeline_codec.hpp"
#include "src/ui/model/ui_prefs.hpp"
#include "src/providers/factory.hpp"

namespace leviathan::ui::model {

// Separate export store for the widget (its own YAML schema). Never ui.json.
// ui_prefs stays the single source of truth; rows write through the
// ShellModel bindings. The widget YAML is a Ctrl-S export snapshot only.
inline std::string settingsWidgetPath() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0])
        return std::string(xdg) + "/leviathan/settings.yml";
    if (const char* home = std::getenv("HOME"); home && home[0])
        return std::string(home) + "/.config/leviathan/settings.yml";
    return "/tmp/leviathan-settings.yml";
}

// Engine config file (~/.config/leviathan/config, key=value) — the
// resolveEngine config tier. Settings MODEL rows read/write it directly.
// Keys consumed by applyConfig: provider, model, manifest_dir,
// system_prompt, max_cost (alias max_cost_usd), tui.
inline std::string engineConfigPath() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0])
        return std::string(xdg) + "/leviathan/config";
    if (const char* home = std::getenv("HOME"); home && home[0])
        return std::string(home) + "/.config/leviathan/config";
    return "/tmp/leviathan-config";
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
    f << "# Leviathan LEVIATHAN Configuration\n";
    for (auto& [k, v] : cfg) f << k << "=" << v << "\n";
}

inline std::vector<std::string> bodyModeNames() {
    return {"Json", "Yaml", "Raw"};
}

inline std::string fmtUsd2(double usd) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", usd < 0.0 ? 0.0 : usd);
    return buf;
}

inline std::string fmtTok(long long tok) {
    return std::to_string(tok) + " tok";
}

// initSettingsPage — one place that describes the whole settings surface.
// Called lazily on first draw/key of the Settings section.
inline void initSettingsPage(inkcell::widgets::SettingsPage& p, ShellModel& m) {
    using inkcell::widgets::SettingsPage;

    // Deliberately NOT uiPrefsPath(). Leviathan persists UI state itself in
    // ui.json (ui_prefs.hpp); a second writer on the same file is how
    // zen_mode got flipped on and the app bar vanished. The widget gets an
    // export-only store and no autosave: ui_prefs stays the source of truth.
    p.title("WORKSPACE SETTINGS").config_path(settingsWidgetPath()).auto_save(false);
    p.focus_sidebar(true);

    // Shared write-through: every row persists immediately on change.
    const auto save = [&m](const inkcell::YamlValue&) { persistUiPrefs(m); };
    const auto save0 = [&m]() { persistUiPrefs(m); };

    // ═══════════════════════════════════════════════════════════ LOOK ══
    // Theme — the product palette across the hub and chat. Applies the
    // instant the value cycles (theme::set flips the globals every draw
    // reads) and hits ui.json immediately.
    p.add_enum("LOOK", "look.theme", "Theme",
               {"Graphite", "Neon"},
               theme::activeVariant == theme::Variant::Neon ? "Neon" : "Graphite")
        .desc("Product palette across the hub and chat (T toggles it globally)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            theme::set(v.as_string() == "Neon" ? theme::Variant::Neon
                                               : theme::Variant::Graphite);
            save(v);  // serialize reads theme::name() live — persists the new one
        });

    p.add_bool("LOOK", "look.hub_field", "Hub Field", gfx::fieldEnabled())
        .desc("Animated procedural backdrop on the hub (b toggles it globally)")
        .on_change([save](const inkcell::YamlValue& v) {
            gfx::setFieldEnabled(v.as_bool());
            save(v);  // ui.json shader_enabled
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
            .desc("Procedural backdrop variant rendered behind the hub and chat")
            .on_change([save](const inkcell::YamlValue& v) {
                const std::string want = v.as_string();
                const auto& all = gfx::fieldShaders();
                for (int i = 0; i < static_cast<int>(all.size()); ++i)
                    if (want == all[static_cast<size_t>(i)].name) {
                        gfx::setFieldIndex(i);
                        break;
                    }
                save(v);  // ui.json shader id
            });
    }

    // Field quality/motion knobs — all applied to the gfx globals live and
    // persisted through the model shadow (field_* keys).
    {
        const auto applyField = [&m]() {
            gfx::setFieldResolution(m.fieldResolution);
            gfx::setFieldStatic(m.fieldMotion == 1);
            gfx::setFieldBucketMs(m.fieldIntervalMs);
            gfx::setFieldIntensityPct(m.fieldIntensityPct);
            gfx::setFieldSpeedPermille(m.fieldSpeedPermille);
        };
        // Options happen to be index-aligned with the stored encoding
        // (Full=0/Half=1/Quarter=2, Animated=0/Static=1) — safe to bind.
        p.add_enum("LOOK", "look.field_resolution", "Field Resolution",
                   {"Full", "Half", "Quarter"},
                   m.fieldResolution == 2 ? std::string("Quarter")
                   : m.fieldResolution == 1 ? std::string("Half")
                                            : std::string("Full"))
            .bind(&m.fieldResolution)
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Bake resolution for the animated field (Half/Quarter = cheaper)")
            .on_change([&m, applyField, save](const inkcell::YamlValue& v) {
                const std::string s = v.as_string();
                m.fieldResolution = s == "Quarter" ? 2 : s == "Half" ? 1 : 0;
                applyField();
                save(v);
            });
        p.add_enum("LOOK", "look.field_motion", "Field Motion",
                   {"Animated", "Static"},
                   m.fieldMotion == 1 ? std::string("Static") : std::string("Animated"))
            .bind(&m.fieldMotion)
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Static freezes the field on one frame (zero redraw tax)")
            .on_change([&m, applyField, save](const inkcell::YamlValue& v) {
                m.fieldMotion = v.as_string() == "Static" ? 1 : 0;
                applyField();
                save(v);
            });
        // ms/percent/permille encodings are NOT the option index — no bind
        // (a bind would push the index into the model on a YAML reload).
        p.add_enum("LOOK", "look.field_interval", "Field Interval",
                   {"100ms", "250ms", "500ms", "1000ms"},
                   m.fieldIntervalMs <= 150 ? std::string("100ms")
                   : m.fieldIntervalMs <= 375 ? std::string("250ms")
                   : m.fieldIntervalMs <= 750 ? std::string("500ms")
                                              : std::string("1000ms"))
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Animation bucket duration (lower = smoother, costlier)")
            .on_change([&m, applyField, save](const inkcell::YamlValue& v) {
                const std::string s = v.as_string();
                m.fieldIntervalMs = s == "100ms" ? 100 : s == "500ms" ? 500
                                    : s == "1000ms" ? 1000 : 250;
                applyField();
                save(v);
            });
        p.add_enum("LOOK", "look.field_intensity", "Field Intensity",
                   {"50%", "75%", "100%", "150%", "200%"},
                   m.fieldIntensityPct <= 62 ? std::string("50%")
                   : m.fieldIntensityPct <= 87 ? std::string("75%")
                   : m.fieldIntensityPct <= 125 ? std::string("100%")
                   : m.fieldIntensityPct <= 175 ? std::string("150%")
                                                : std::string("200%"))
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Field brightness multiplier")
            .on_change([&m, applyField, save](const inkcell::YamlValue& v) {
                const std::string s = v.as_string();
                m.fieldIntensityPct = s == "50%" ? 50 : s == "75%" ? 75
                                      : s == "150%" ? 150 : s == "200%" ? 200 : 100;
                applyField();
                save(v);
            });
        p.add_enum("LOOK", "look.field_speed", "Field Speed",
                   {"0.5x", "1x", "1.5x", "2x"},
                   m.fieldSpeedPermille < 750 ? std::string("0.5x")
                   : m.fieldSpeedPermille < 1250 ? std::string("1x")
                   : m.fieldSpeedPermille < 1750 ? std::string("1.5x")
                                                 : std::string("2x"))
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Field animation speed multiplier")
            .on_change([&m, applyField, save](const inkcell::YamlValue& v) {
                const std::string s = v.as_string();
                m.fieldSpeedPermille = s == "0.5x" ? 500 : s == "1.5x" ? 1500
                                       : s == "2x" ? 2000 : 1000;
                applyField();
                save(v);
            });
    }

    p.add_enum("LOOK", "look.route_anim", "Route Animation",
               {"Off", "Snappy", "Smooth"},
               m.routeAnimMs <= 0 ? std::string("Off")
               : m.routeAnimMs <= 240 ? std::string("Snappy")
                                      : std::string("Smooth"))
        .desc("Scene-switch entry slide duration (page cycling feel)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.routeAnimMs = s == "Off" ? 0 : s == "Smooth" ? 320 : 160;
            save(v);
        });

    p.add_enum("LOOK", "look.home", "Home Layout", {"Bridge", "Tape", "Quiet"},
               m.dashboard.homeStyle == 1   ? std::string("Tape")
               : m.dashboard.homeStyle == 2 ? std::string("Quiet")
                                            : std::string("Bridge"))
        .desc("Bridge: everything at once. Tape: sessions on a time axis. Quiet: a clock and a prompt (H cycles on Home)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.dashboard.homeStyle = s == "Tape" ? 1 : s == "Quiet" ? 2 : 0;
            save(v);
        });

    p.add_enum("LOOK", "look.idle", "Idle Screen", {"Never", "2m", "5m", "15m", "30m"},
               m.idleMinutes <= 0    ? std::string("Never")
               : m.idleMinutes <= 2  ? std::string("2m")
               : m.idleMinutes <= 5  ? std::string("5m")
               : m.idleMinutes <= 15 ? std::string("15m")
                                     : std::string("30m"))
        .desc("The hub turns into a clock after this long without a key. Any key brings it back")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.idleMinutes = s == "Never" ? 0 : std::atoi(s.c_str());
            save(v);
        });

    // Hub chrome lives with the rest of the product surface (was CHROME).
    p.add_bool("LOOK", "look.zen", "Zen Mode", m.zenMode)
        .bind(&m.zenMode)
        .desc("Hide the app bar and auto-hide the nav pill (z toggles globally)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.zenMode = v.as_bool();
            if (m.zenMode) m.dashboard.chromeHiddenNow = true;
            else m.dashboard.bumpNavActivity();
            save(v);
        });
    p.add_bool("LOOK", "look.header", "Header Bar", m.headerVisible)
        .bind(&m.headerVisible)
        .desc("Show the app bar (title + section context) at the top")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.headerVisible = v.as_bool();
            save(v);
        });
    p.add_enum("LOOK", "look.dock_style", "Dock Style", {"Line", "Pill"}, std::string(m.dockStyle == 1 ? "Pill" : "Line"))
        .desc("Line: one row with a lit chip. Pill: the boxed dock with the sliding thumb")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.dockStyle = v.as_string() == "Pill" ? 1 : 0;
            save(v);
        });
    p.add_bool("LOOK", "look.nav_pill", "Nav Pill", m.navPillEnabled)
        .bind(&m.navPillEnabled)
        .desc("Floating section dock at the bottom of the hub")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.navPillEnabled = v.as_bool();
            save(v);
        });
    p.add_enum("LOOK", "look.pill_hide", "Pill Auto-Hide",
               {"Never", "1s", "2s", "3s", "5s"},
               m.navPillHideMs <= 0    ? std::string("Never")
               : m.navPillHideMs <= 1500 ? std::string("1s")
               : m.navPillHideMs <= 2500 ? std::string("2s")
               : m.navPillHideMs <= 4000 ? std::string("3s")
                                         : std::string("5s"))
        .desc("Idle delay before the pill retracts in zen mode")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.navPillHideMs = s == "Never" ? 0
                              : s == "1s"  ? 1000
                              : s == "2s"  ? 2000
                              : s == "3s"  ? 3000
                                           : 5000;
            save(v);
        });

    // ═══════════════════════════════════════════════════════════ CHAT ══
    p.add_bool("CHAT", "chat.thoughts", "Thoughts", m.showThoughts)
        .bind(&m.showThoughts)
        .desc("Show model reasoning blocks in the transcript")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.showThoughts = v.as_bool();
            m.markProjFull();
            m.forceFullProject_ = true;
            m.rebuildViews();
            save(v);
        });
    p.add_bool("CHAT", "chat.short_cards", "Short Cards", m.truncateBodies)
        .bind(&m.truncateBodies)
        .desc("Clamp tool bodies to a preview height (Ctrl-O / /truncate)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.truncateBodies = v.as_bool();
            // Truncation changes every projected body — force the same full
            // wrap-cache rebuild the Ctrl-O toggle performs.
            m.markProjFull();
            m.forceFullProject_ = true;
            m.transcriptWrapCache.invalidate();
            ++m.transcriptVersion;
            m.rebuildViews();
            save(v);
        });
    p.add_enum("CHAT", "chat.action_body", "Action Body", bodyModeNames(),
               bodyModeNames()[static_cast<size_t>(static_cast<int>(m.actionBodyMode))])
        .desc("Rendering mode for outgoing action bodies (json · yaml · raw)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            if (s == "Yaml") m.actionBodyMode = BodyRenderMode::PrettyYaml;
            else if (s == "Raw") m.actionBodyMode = BodyRenderMode::Raw;
            else m.actionBodyMode = BodyRenderMode::PrettyJson;
            m.markProjFull();
            m.forceFullProject_ = true;
            m.rebuildViews();
            save(v);
        });
    p.add_enum("CHAT", "chat.result_body", "Result Body", bodyModeNames(),
               bodyModeNames()[static_cast<size_t>(static_cast<int>(m.resultBodyMode))])
        .desc("Rendering mode for tool result bodies (json · yaml · raw)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            if (s == "Yaml") m.resultBodyMode = BodyRenderMode::PrettyYaml;
            else if (s == "Raw") m.resultBodyMode = BodyRenderMode::Raw;
            else m.resultBodyMode = BodyRenderMode::PrettyJson;
            m.markProjFull();
            m.forceFullProject_ = true;
            m.rebuildViews();
            save(v);
        });
    p.add_enum("CHAT", "chat.markdown", "Markdown",
               {"Legacy", "Md4c", "Plain"},
               m.markdownBackend == 1 ? std::string("Md4c")
               : m.markdownBackend == 2 ? std::string("Plain")
                                       : std::string("Legacy"))
        .desc("Markdown renderer for reader/inspector (Legacy = built-in heuristic)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.markdownBackend = s == "Md4c" ? 1 : s == "Plain" ? 2 : 0;
            save(v);
        });
    p.add_bool("CHAT", "chat.raw_stream", "Raw Stream", m.showRaw)
        .bind(&m.showRaw)
        .desc("Show the undecorated model stream")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.showRaw = v.as_bool();
            m.markProjFull();
            m.forceFullProject_ = true;
            m.rebuildViews();
            save(v);
        });
    p.add_bool("CHAT", "chat.field_bg", "Chat Field Bg", m.chatFieldEnabled)
        .bind(&m.chatFieldEnabled)
        .desc("Animated backdrop inside the chat view")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.chatFieldEnabled = v.as_bool();
            save(v);
        });
    // Options are index-aligned with the stored encoding (0/1/2) — bindable.
    p.add_enum("CHAT", "chat.body_view", "Body View",
               {"Stream", "Compact", "Alt", "Agent Debug"},
               m.chatBodyMode == 1 ? std::string("Compact")
               : m.chatBodyMode == 2 ? std::string("Alt")
               : m.chatBodyMode == 3 ? std::string("Agent Debug")
                                    : std::string("Stream"))
        .bind(&m.chatBodyMode)
        .desc("Stream / Compact / Alt body inspector layout (Ctrl-O cycles)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.chatBodyMode = v.as_string() == "Compact" ? 1
                             : v.as_string() == "Alt" ? 2
                             : v.as_string() == "Agent Debug" ? 3 : 0;
            save(v);
        });
    p.add_enum("CHAT", "chat.footer_style", "Footer", {"Line", "Panel"},
               m.footerStyle == 1 ? std::string("Panel") : std::string("Line"))
        .desc("Line: one line that changes with the state, the context gauge on the prompt's edge. Panel: the three rows from before")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.footerStyle = v.as_string() == "Panel" ? 1 : 0;
            save(v);
        });
    p.add_bool("CHAT", "chat.footer_details", "Footer Details", m.footerDetails)
        .desc("Line: keep tokens, cache, limits, history and mode under it (Ctrl-F)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.footerDetails = v.as_bool();
            save(v);
        });
    p.add_enum("CHAT", "chat.footer_pane", "Panel Shows",
               {"Live", "Session", "Engine"},
               m.chatFooterPane == chat::ChatFooterPane::Session ? std::string("Session")
               : m.chatFooterPane == chat::ChatFooterPane::Engine ? std::string("Engine")
                                                                 : std::string("Live"))
        .desc("Panel footer: which page it opens on (Ctrl-F cycles)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.chatFooterPane = s == "Session" ? chat::ChatFooterPane::Session
                               : s == "Engine" ? chat::ChatFooterPane::Engine
                                               : chat::ChatFooterPane::Live;
            save(v);
        });
    // Index-aligned with the stored encoding (0/1/2) — bindable.
    p.add_enum("CHAT", "chat.footer_density", "Panel Height",
               {"Auto", "Compact", "Expanded"},
               m.footerDensity == 1 ? std::string("Compact")
               : m.footerDensity == 2 ? std::string("Expanded")
                                      : std::string("Auto"))
        .bind(&m.footerDensity)
        .desc("Panel footer: Auto 3 rows, Compact 2, Expanded 5")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.footerDensity = s == "Compact" ? 1 : s == "Expanded" ? 2 : 0;
            save(v);
        });
    p.add_enum("CHAT", "chat.pad_x", "Horizontal Padding",
               {"None", "Tight", "Cozy", "Roomy", "Wide"}, [] {
                   static const char* names[] = {"None", "Tight", "Cozy", "Roomy", "Wide"};
                   int i = std::max(0, std::min(4, uiPrefShadow().chatPadX));
                   return std::string(names[i]);
               }())
        .desc("Chat content padding left/right (field stays full-bleed; 0..4 cells)")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            int val = s == "Tight" ? 1 : s == "Cozy" ? 2 : s == "Roomy" ? 3
                      : s == "Wide" ? 4 : 0;
            uiPrefShadow().chatPadX = val;
            persistUiPrefs();
        });
    p.add_enum("CHAT", "chat.pad_y", "Vertical Padding",
               {"None", "Tight", "Cozy", "Roomy"}, [] {
                   static const char* names[] = {"None", "Tight", "Cozy", "Roomy"};
                   int i = std::max(0, std::min(3, uiPrefShadow().chatPadY));
                   return std::string(names[i]);
               }())
        .desc("Chat content padding top/bottom (field stays full-bleed; 0..3 cells)")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            int val = s == "Tight" ? 1 : s == "Cozy" ? 2 : s == "Roomy" ? 3 : 0;
            uiPrefShadow().chatPadY = val;
            persistUiPrefs();
        });
    p.add_enum("CHAT", "chat.prompt_history_scope", "Prompt History",
               {"Per-CWD", "Global"},
               uiPrefShadow().promptHistoryScope == 1 ? std::string("Global")
                                                      : std::string("Per-CWD"))
        .desc("Prompt history persistence: per working directory (default) or global")
        .on_change([](const inkcell::YamlValue& v) {
            const int scope = v.as_string() == "Global" ? 1 : 0;
            uiPrefShadow().promptHistoryScope = scope;
            chat::setPromptHistoryScope(scope);
            persistUiPrefs();
        });
    p.add_bool("CHAT", "chat.live_follow", "Live Follow", m.autoFollowLive)
        .bind(&m.autoFollowLive)
        .desc("Stick to the streaming tail while a turn is live")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.autoFollowLive = v.as_bool();
            save(v);
        });
    p.add_enum("CHAT", "chat.streaming_mode", "Streaming Mode",
               {"Classic", "Progressive"},
               m.streamingMode == 0 ? std::string("Classic") : std::string("Progressive"))
        .desc("Progressive: live partial args parsed as YAML + live tool output cards (Classic = event snapshots)")
        .on_change([&m](const inkcell::YamlValue& v) {
            m.streamingMode = v.as_string() == "Classic" ? 0 : 1;
            persistUiPrefs();
        });

    // ═══════════════════════════════════════════════════════ PALETTE ══
    // Command palette (Ctrl-P / space space) customization. All shadow-only
    // prefs persisted to ui.json and read live by drawCmdPalette/refilter.
    // ═════════════════════════════════════════════════════════ CARDS ══
    p.add_enum("CARDS", "cards.click", "Mouse Click", {"Same As Enter", "Select", "Off"},
               m.cardClick == 1 ? "Select" : m.cardClick == 2 ? "Off" : "Same As Enter")
        .desc("A click on a card. A right click always lists what the card can do")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.cardClick = s == "Select" ? 1 : s == "Off" ? 2 : 0;
            save(v);
        });
    for (const auto& t : cards::types()) {
        std::vector<std::string> labels;
        for (const auto& c : t.choices) labels.push_back(cards::choiceLabel(c));
        const auto have = m.cardChoices.find(t.id);
        const std::string type = t.id;
        p.add_enum("CARDS", "cards." + type, t.label, labels,
                   cards::choiceLabel(have == m.cardChoices.end() ? t.choices.front() : have->second))
            .desc(std::string("Enter on ") + t.desc + ". o on a card lists everything it can do")
            .on_change([&m, save, type](const inkcell::YamlValue& v) {
                const auto* t = cards::typeOf(type);
                for (const auto& c : t->choices)
                    if (cards::choiceLabel(c) == v.as_string()) m.cardChoices[type] = c;
                if (m.cardChoices[type] == t->choices.front()) m.cardChoices.erase(type);
                save(v);
            });
    }

    p.add_enum("PALETTE", "palette.width", "Palette Width",
               {"40%", "50%", "57%", "65%", "75%", "85%"},
               [] {
                   const int w = uiPrefShadow().paletteWidthPct;
                   if (w <= 44) return std::string("40%");
                   if (w <= 53) return std::string("50%");
                   if (w <= 61) return std::string("57%");
                   if (w <= 70) return std::string("65%");
                   if (w <= 80) return std::string("75%");
                   return std::string("85%");
               }())
        .desc("Modal width as % of page (clamped 40..90)")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().paletteWidthPct = s == "40%" ? 40 : s == "50%" ? 50
                                            : s == "57%" ? 57 : s == "65%" ? 65
                                            : s == "75%" ? 75 : 85;
            persistUiPrefs();
        });
    p.add_enum("PALETTE", "palette.height", "Palette Height",
               {"40%", "50%", "60%", "70%", "80%"},
               [] {
                   const int h = uiPrefShadow().paletteHeightPct;
                   if (h <= 45) return std::string("40%");
                   if (h <= 55) return std::string("50%");
                   if (h <= 65) return std::string("60%");
                   if (h <= 75) return std::string("70%");
                   return std::string("80%");
               }())
        .desc("Modal height as % of page (clamped 35..85)")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().paletteHeightPct = s == "40%" ? 40 : s == "50%" ? 50
                                             : s == "60%" ? 60 : s == "70%" ? 70 : 80;
            persistUiPrefs();
        });
    p.add_enum("PALETTE", "palette.max_rows", "Max Visible Rows",
               {"8", "12", "16", "20", "24", "Auto"},
               [] {
                   const int r = uiPrefShadow().paletteMaxRows;
                   if (r <= 0) return std::string("Auto");
                   if (r <= 10) return std::string("8");
                   if (r <= 14) return std::string("12");
                   if (r <= 18) return std::string("16");
                   if (r <= 22) return std::string("20");
                   return std::string("24");
               }())
        .desc("Cap item rows visible at once (Auto = fit box height)")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().paletteMaxRows = s == "Auto" ? 0 : std::stoi(s);
            persistUiPrefs();
        });
    p.add_enum("PALETTE", "palette.density", "Palette Density",
               {"Comfortable", "Compact"},
               uiPrefShadow().paletteDensity == 1 ? std::string("Compact")
                                                   : std::string("Comfortable"))
        .desc("Comfortable adds breathing room; Compact maximizes visible rows")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteDensity = v.as_string() == "Compact" ? 1 : 0;
            persistUiPrefs();
        });
    p.add_enum("PALETTE", "palette.match", "Match Mode",
               {"Fuzzy", "Prefix", "Substring"},
               uiPrefShadow().paletteMatchMode == 1 ? std::string("Prefix")
               : uiPrefShadow().paletteMatchMode == 2 ? std::string("Substring")
                                                       : std::string("Fuzzy"))
        .desc("Fuzzy ranks subsequence matches; Prefix/Substring are literal and calmer")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().paletteMatchMode = s == "Prefix" ? 1 : s == "Substring" ? 2 : 0;
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.groups", "Group Headers", uiPrefShadow().paletteShowGroups)
        .bind(&uiPrefShadow().paletteShowGroups)
        .desc("Show NAV/ACTION/CHAT/SLASH group dividers")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteShowGroups = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.keys", "Key Hints", uiPrefShadow().paletteShowKeys)
        .bind(&uiPrefShadow().paletteShowKeys)
        .desc("Show shortcut badges on the right of rows")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteShowKeys = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.hints", "Descriptions", uiPrefShadow().paletteShowHints)
        .bind(&uiPrefShadow().paletteShowHints)
        .desc("Fallback to command descriptions when no key hint is shown")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteShowHints = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.detail", "Detail Strip", uiPrefShadow().paletteShowDetail)
        .bind(&uiPrefShadow().paletteShowDetail)
        .desc("Bottom line describing the selected command")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteShowDetail = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.history", "History Hint", uiPrefShadow().paletteShowHistory)
        .bind(&uiPrefShadow().paletteShowHistory)
        .desc("Show last query recall hint (↑ history always works)")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteShowHistory = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.animate", "Animations", uiPrefShadow().paletteAnimate)
        .bind(&uiPrefShadow().paletteAnimate)
        .desc("Scale/slide/stagger open animation (off = instant)")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteAnimate = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.highlight", "Match Highlight",
               uiPrefShadow().paletteHighlight)
        .bind(&uiPrefShadow().paletteHighlight)
        .desc("Highlight matched query characters in command labels")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteHighlight = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.case_sensitive", "Case Sensitive",
               uiPrefShadow().paletteCaseSensitive)
        .bind(&uiPrefShadow().paletteCaseSensitive)
        .desc("Match queries with exact letter case")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteCaseSensitive = v.as_bool();
            persistUiPrefs();
        });
    p.add_enum("PALETTE", "palette.group", "Default Category",
               {"All", "NAV", "ACTION", "CHAT", "PROMPT", "SLASH", "SYSTEM"},
               [] {
                   const auto& g = uiPrefShadow().paletteGroup;
                   return g.empty() ? std::string("All") : g;
               }())
        .desc("Filter palette to one command group by default (empty query)")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().paletteGroup = s == "All" ? std::string() : s;
            persistUiPrefs();
        });
    p.add_enum("PALETTE", "palette.backdrop", "Palette Backdrop",
               {"Plasma", "Dark", "Minimal"},
               uiPrefShadow().paletteBackdrop == 1 ? std::string("Dark")
               : uiPrefShadow().paletteBackdrop == 2 ? std::string("Minimal")
                                                     : std::string("Plasma"))
        .desc("Scrim behind palette: Plasma field · Dark solid · Minimal (keep frame + veil)")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().paletteBackdrop = s == "Dark" ? 1 : s == "Minimal" ? 2 : 0;
            persistUiPrefs();
        });

    // ════════════════════════════════════════════════════════ CONTEXT ══
    // Context/economy surface. The windowing knobs themselves are
    // manifest-owned (agent.yml trim:/compaction:); these rows surface the
    // live values from the running agent so the operator can read what the
    // current economy actually is, plus the UI-side row cap.
    p.add_info("CONTEXT", "ctx.window", "Context Window", [&m]() {
                   int w = providers::providerKnownContextWindow(m.agentProvider, m.agentModel);
                   return w > 0 ? std::to_string(w) + " tok" : std::string("unknown");
               })
        .desc("Catalog context window for the live provider/model pair");
    p.add_info("CONTEXT", "ctx.prompt_est", "Prompt Estimate", [&m]() {
                   return m.rootAgent ? fmtTok(m.rootAgent->estimatedPromptTokens())
                                       : std::string("-");
               })
        .desc("Token estimate of the prompt as it would be sent now");
    p.add_info("CONTEXT", "ctx.session_tokens", "Session Tokens", [&m]() {
                   if (!m.rootAgent) return std::string("-");
                   return fmtTok(m.rootAgent->sessionTotalTokens()) + " (" +
                          std::to_string(m.rootAgent->sessionCachedTokens()) +
                          " cached)";
               })
        .desc("Metered prompt + completion tokens this session");
    p.add_info("CONTEXT", "ctx.history_window", "History Window", [&m]() {
                   if (!m.rootAgent) return std::string("-");
                   const auto& c = m.rootAgent->config();
                   return std::to_string(c.effectiveHistoryCap()) +
                          " lines · recompute every " +
                          std::to_string(c.maxTurnsPerCycle) + " turns";
               })
        .desc("Dumb tail window fed into the prompt (agent.yml history_cap)");
    p.add_info("CONTEXT", "ctx.compaction", "Compaction", [&m]() {
                   if (!m.rootAgent) return std::string("-");
                   const auto& c = m.rootAgent->config().compaction;
                   if (!c.configured || !c.enabled)
                       return std::string("off · history window only");
                   std::string out = c.profile.empty() ? std::string("explicit policy")
                                                       : c.profile;
                   if (c.archiveEnabled) out += " · archiving";
                   return out;
               })
        .desc("Compaction policy on the running agent (agent.yml compaction:)");
    p.add_info("CONTEXT", "ctx.rows", "Timeline Rows", [&m]() {
                   return std::to_string(static_cast<int>(m.rootRows.size())) +
                          " / cap " + std::to_string(ShellModel::kRootRowCap);
               })
        .desc("Rows kept in the live transcript view (oldest trimmed first)");

    // Live module toggles (modularity: operator can flip runtime modules
    // without editing the manifest; manifest/config remains persistence SoT).
    p.add_bool("CONTEXT", "ctx.trim_enabled", "Trim Enabled",
               m.rootAgent ? m.rootAgent->config().trim.enabled : false)
        .desc("Live toggle: tail window trim module on the running agent")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (m.rootAgent) m.rootAgent->setTrimEnabled(v.as_bool());
        });
    p.add_bool("CONTEXT", "ctx.trim_filter", "Trim Filter",
               m.rootAgent ? m.rootAgent->config().trim.filterEnabled : false)
        .desc("Live toggle: rule-filter trim (drops thoughts/old actions before tail)")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (m.rootAgent) m.rootAgent->setTrimFilterEnabled(v.as_bool());
        });
    p.add_enum("CONTEXT", "ctx.trim_tail", "Trim Tail Cap",
               {"200", "500", "750", "1000", "1700", "2400", "4000"}, [&m]() {
                   const int cap = m.rootAgent ? m.rootAgent->config().trim.tailCap : 1700;
                   for (int v : {200, 500, 750, 1000, 1700, 2400, 4000})
                       if (cap == v) return std::to_string(v);
                   return std::string("1700");
               }())
        .desc("Live toggle: tail lines kept by trim (agent.yml trim.tail.cap)")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (!m.rootAgent) return;
            try { m.rootAgent->setTrimTailCap(std::stoi(v.as_string())); } catch (...) {}
        });
    p.add_bool("CONTEXT", "ctx.compaction_enabled", "Compaction Enabled",
               m.rootAgent ? m.rootAgent->config().compaction.enabled : false)
        .desc("Live toggle: compaction module on the running agent")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (m.rootAgent) m.rootAgent->setCompactionEnabled(v.as_bool());
        });
    p.add_enum("CONTEXT", "ctx.compaction_profile", "Compaction Profile",
               {"none", "archive_first", "light", "balanced", "aggressive"}, [&m]() {
                   if (!m.rootAgent) return std::string("none");
                   const auto& c = m.rootAgent->config().compaction;
                   if (!c.enabled) return std::string("none");
                   return c.profile.empty() ? std::string("archive_first") : c.profile;
               }())
        .desc("Live toggle: compaction profile (none disables compaction)")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (m.rootAgent) m.rootAgent->setCompactionProfile(v.as_string());
        });

    // ══════════════════════════════════════════════════════════ MODEL ══
    // Config-file tier (~/.config/leviathan/config). Precedence
    // (resolveEngine): CLI flag > session > agent.yml > config > default.
    // These rows write the config tier — they apply when a manifest omits
    // its engine and on the builtin fallback surface.
    {
        static const std::vector<std::string> provList = providers::availableProviders();
        m.engineProvider = engineConfigGet("provider", m.engineProvider);
        m.engineModel = engineConfigGet("model", m.engineModel);
        m.engineManifestDir = engineConfigGet("manifest_dir", m.engineManifestDir);
        {
            const char* envDirs = std::getenv("LEVIATHAN_MANIFEST_DIRS");
            m.engineManifestDirs = engineConfigGet(
                "manifest_dirs", envDirs && envDirs[0] ? std::string(envDirs) : std::string());
        }
        m.engineSystemPrompt = engineConfigGet("system_prompt", m.engineSystemPrompt);
        p.add_enum("MODEL", "engine.provider", "Default Provider",
                   provList.empty() ? std::vector<std::string>{"opencode-go"} : provList,
                   m.engineProvider)
            .bind(&m.engineProvider)
            .desc("Config tier — applies when manifest omits engine (builtin fallback)")
            .on_change([&m](const inkcell::YamlValue& v) {
                m.engineProvider = v.as_string();
                writeEngineConfigKey("provider", m.engineProvider);
            });
        p.add_path("MODEL", "engine.model", "Default Model", m.engineModel)
            .bind(&m.engineModel)
            .desc("Config-tier model (only inherited with config provider)")
            .on_change([&m](const inkcell::YamlValue& v) {
                m.engineModel = v.as_string();
                writeEngineConfigKey("model", m.engineModel);
            });
        p.add_path("MODEL", "engine.manifest_dir", "Manifest Dir", m.engineManifestDir,
                   /*is_dir=*/true)
            .bind(&m.engineManifestDir)
            .desc("Manifest discovery root when --manifest-dir is absent")
            .on_change([&m](const inkcell::YamlValue& v) {
                m.engineManifestDir = v.as_string();
                writeEngineConfigKey("manifest_dir", m.engineManifestDir);
            });
        p.add_path("MODEL", "engine.manifest_dirs", "Extra Manifest Dirs",
                   m.engineManifestDirs, /*is_dir=*/false)
            .bind(&m.engineManifestDirs)
            .desc("Colon-separated extra manifests/ roots (lab, packages, overlays). Opt-in only; not auto-included")
            .on_change([&m](const inkcell::YamlValue& v) {
                m.engineManifestDirs = v.as_string();
                writeEngineConfigKey("manifest_dirs", m.engineManifestDirs);
                if (m.engineManifestDirs.empty())
                    ::unsetenv("LEVIATHAN_MANIFEST_DIRS");
                else
                    ::setenv("LEVIATHAN_MANIFEST_DIRS", m.engineManifestDirs.c_str(), 1);
                catalog::invalidateManifestCache();
                m.dashboard.refreshManifests();
            });
        p.add_path("MODEL", "engine.system_prompt", "System Prompt", m.engineSystemPrompt)
            .bind(&m.engineSystemPrompt)
            .desc("System prompt override path (config tier)")
            .on_change([&m](const inkcell::YamlValue& v) {
                m.engineSystemPrompt = v.as_string();
                writeEngineConfigKey("system_prompt", m.engineSystemPrompt);
            });
        // Money cap — the one runtime economy knob with a REAL live setter
        // (Agent::setMaxCostUsd). Persisted to the config tier (max_cost),
        // which applyConfig folds into every future launch.
        double capNow = m.rootAgent ? m.rootAgent->maxCostUsd() : 0.0;
        if (capNow <= 0.0) {
            std::string mc = engineConfigGet("max_cost", "");
            if (mc.empty()) mc = engineConfigGet("max_cost_usd", "");
            if (!mc.empty()) {
                try { capNow = std::stod(mc); } catch (...) { capNow = 0.0; }
            }
        }
        p.add_float("MODEL", "engine.max_cost", "Session Money Cap",
                    0.0, 50.0, 0.5, capNow, 2)
            .unit("usd")
            .coarse(5.0)
            .desc("0 = unlimited. Live cap on the running agent; 0/max_cost persists to the config tier")
            .on_change([&m](const inkcell::YamlValue& v) {
                double usd = v.as_float();
                if (usd < 0.0) usd = 0.0;
                if (m.rootAgent) m.rootAgent->setMaxCostUsd(usd);
                writeEngineConfigKey("max_cost", usd <= 0.0 ? std::string("") : fmtUsd2(usd));
            });
        p.add_info("MODEL", "model.live_engine", "Live Engine", [&m]() {
                       return (m.agentProvider.empty() ? std::string("-")
                                                        : m.agentProvider) +
                              " · " +
                              (m.agentModel.empty() ? std::string("-") : m.agentModel);
                   })
            .desc("Provider and model the running agent actually uses");
        p.add_info("MODEL", "model.spend", "Spend This Session", [&m]() {
                       if (!m.rootAgent) return std::string("-");
                       std::string out = formatUsd(m.rootAgent->sessionCostUsd());
                       if (m.rootAgent->maxCostUsd() > 0.0)
                           out += " / " + formatUsd(m.rootAgent->maxCostUsd());
                       if (m.rootAgent->budgetExceeded()) out += " · CAP HIT";
                       return out;
                   })
            .desc("Metered spend this session against the money cap");
    }

    // Live model-generation knobs (agent setters; manifest/config owns
    // durable values — same as /thinking /max-tokens /temperature).
    p.add_enum("MODEL", "model.thinking", "Thinking Level",
               {"off", "minimal", "low", "medium", "high"}, [&m]() {
                   if (!m.rootAgent || m.rootAgent->config().thinkingLevel.empty())
                       return std::string("off");
                   return m.rootAgent->config().thinkingLevel;
               }())
        .desc("Live reasoning-budget hint (agent.yml thinking_level; off = none)")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (m.rootAgent) m.rootAgent->setThinkingLevel(v.as_string());
        });
    p.add_enum("MODEL", "model.max_tokens", "Max Output Tokens",
               {"provider default", "4096", "8192", "16384", "32768", "65536", "131072"},
               [&m]() {
                   if (!m.rootAgent || m.rootAgent->config().maxTokens <= 0)
                       return std::string("provider default");
                   return std::to_string(m.rootAgent->config().maxTokens);
               }())
        .desc("Live max_tokens override (provider default = 0)")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (!m.rootAgent) return;
            if (v.as_string() == "provider default") { m.rootAgent->setMaxTokens(0); return; }
            try { m.rootAgent->setMaxTokens(std::stoi(v.as_string())); } catch (...) {}
        });
    p.add_enum("MODEL", "model.temperature", "Temperature",
               {"0.0", "0.2", "0.4", "0.6", "0.7", "0.8", "1.0", "1.2"}, [&m]() {
                   if (!m.rootAgent) return std::string("0.7");
                   char b[16];
                   std::snprintf(b, sizeof(b), "%.1f", m.rootAgent->config().temperature);
                   return std::string(b);
               }())
        .desc("Live sampling temperature (SubQ Savant enforces 1.0 upstream)")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (!m.rootAgent) return;
            try { m.rootAgent->setTemperature(std::stod(v.as_string())); } catch (...) {}
        });
    // ════════════════════════════════════════════════════════ SESSION ══
    p.add_path("SESSION", "session.cwd", "Working Directory", m.sessionCwd)
        .bind(&m.sessionCwd)
        .desc("Directory the agent operates in (e to edit; empty = process cwd)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.sessionCwd = v.as_string();
            save(v);
        });
    p.add_bool("SESSION", "session.remember_cwd", "Remember Cwd", m.rememberLastCwd)
        .bind(&m.rememberLastCwd)
        .desc("Reuse the previous working directory on launch (chdir at boot)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.rememberLastCwd = v.as_bool();
            save(v);
        });
    p.add_bool("SESSION", "session.keep_live", "Keep Live", m.keepLiveOnCwdChange)
        .bind(&m.keepLiveOnCwdChange)
        .desc("Keep the live turn attached when the cwd changes")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.keepLiveOnCwdChange = v.as_bool();
            save(v);
        });
    p.add_enum("SESSION", "session.scope", "Session Scope",
               {"Project", "Global"},
               m.globalSessions ? "Global" : "Project")
        .desc("Store sessions beside the project or in the global store")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.globalSessions = v.as_string() == "Global";
            m.dashboard.refreshSessions(session::SessionManager(), m.globalSessions);
            save(v);
        });
    p.add_bool("SESSION", "session.sub_agents", "Sub-Agent Sessions",
               m.dashboard.showSubSessions)
        .bind(&m.dashboard.showSubSessions)
        .desc("Nest sub-agent sessions under their parent (u on Sessions)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.dashboard.showSubSessions = v.as_bool();
            m.dashboard.refreshSessions(session::SessionManager(), m.globalSessions);
            save(v);
        });
    p.add_bool("SESSION", "session.manifest_tree", "Manifest Tree",
               m.dashboard.manifestTree)
        .bind(&m.dashboard.manifestTree)
        .desc("Nested ownership view on the Manifests page (v toggles there)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.dashboard.manifestTree = v.as_bool();
            save(v);
        });
    p.add_path("SESSION", "session.default_agent", "Default Agent", m.defaultAgentName)
        .bind(&m.defaultAgentName)
        .desc("Agent manifest used when none is named (builtin is final fallback)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.defaultAgentName = v.as_string();
            save(v);
        });
    p.add_enum("SESSION", "session.start_page", "Start Page",
               {"Home", "Sessions", "Manifests"},
               m.startSectionPref == 1   ? std::string("Sessions")
               : m.startSectionPref == 2 ? std::string("Manifests")
                                         : std::string("Home"))
        .desc("Hub section shown at launch (ui.json start_section)")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.startSectionPref = s == "Sessions" ? 1 : s == "Manifests" ? 2 : 0;
            save(v);
        });

    // ═══════════════════════════════════════════════════════ OVERLAYS ══
    // Overlay presentation prefs. Persisted to ui.json now (help_style /
    // overlay_anim_ms / overlay_bg_dim); the help/overlay renderers pick
    // them up from the ui prefs shadow as their wiring lands — ask before
    // deleting, they are the operator-requested overlay knobs.
    p.add_enum("OVERLAYS", "overlay.help_style", "Help Style",
               {"Classic", "Floating", "Fullscreen"},
               uiPrefShadow().helpStyle == 0 ? std::string("Classic")
               : uiPrefShadow().helpStyle == 2 ? std::string("Fullscreen")
                                               : std::string("Floating"))
        .desc("Help card presentation (? in any view) — stored for the overlay renderer")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().helpStyle = s == "Classic" ? 0
                                        : s == "Fullscreen" ? 2 : 1;
            persistUiPrefs();  // shadow-only pref: plain save
        });
    p.add_enum("OVERLAYS", "overlay.anim", "Overlay Animation",
               {"Off", "Fast", "Normal", "Slow"},
               uiPrefShadow().overlayAnimMs <= 0 ? std::string("Off")
               : uiPrefShadow().overlayAnimMs <= 150 ? std::string("Fast")
               : uiPrefShadow().overlayAnimMs <= 450 ? std::string("Normal")
                                                     : std::string("Slow"))
        .desc("Entrance animation for help/overlay cards — stored for the overlay renderer")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().overlayAnimMs = s == "Off" ? 0
                                            : s == "Fast" ? 120
                                            : s == "Slow" ? 600 : 300;
            persistUiPrefs();
        });
    p.add_enum("OVERLAYS", "overlay.bg_dim", "Overlay Backdrop",
               {"Solid", "Dim", "Dimmer"},
               uiPrefShadow().overlayBgDim == 1 ? std::string("Dim")
               : uiPrefShadow().overlayBgDim == 2 ? std::string("Dimmer")
                                                  : std::string("Solid"))
        .desc("Backdrop dimming behind floating cards — stored for the overlay renderer")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().overlayBgDim = s == "Dim" ? 1
                                           : s == "Dimmer" ? 2 : 0;
            persistUiPrefs();
        });

    // ══════════════════════════════════════════════════════════ VOICE ══
    // Read-only live provider status (env/config-driven; never prints keys).
    p.add_info("VOICE", "voice.stt_provider", "STT Provider", [] {
        auto o = voice::defaultSttOptions();
        return o.provider + " · " + voice::endpointLabel(o.provider, o.baseUrl) +
               " · key " + (o.apiKey.empty() ? "not set" : "set");
    }).desc("Speech-to-text backend (LEVIATHAN_STT_* / GROQ_API_KEY)");
    p.add_info("VOICE", "voice.stt_model", "STT Model", [] {
        auto o = voice::defaultSttOptions();
        return o.model.empty() ? std::string("default") : o.model;
    }).desc("STT transcription model (LEVIATHAN_STT_MODEL)");
    p.add_info("VOICE", "voice.tts_provider", "TTS Provider", [] {
        auto o = voice::defaultTtsOptions();
        return o.provider + " · " + voice::endpointLabel(o.provider, o.baseUrl) +
               " · key " + (o.apiKey.empty() ? "not set" : "set");
    }).desc("Text-to-speech backend (LEVIATHAN_TTS_* / GROQ_API_KEY / espeak-ng)");
    p.add_info("VOICE", "voice.tts_model", "TTS Model", [] {
        auto o = voice::defaultTtsOptions();
        return o.model + " · voice " + o.voice;
    }).desc("TTS model + voice (LEVIATHAN_TTS_MODEL / LEVIATHAN_TTS_VOICE)");
    p.add_info("VOICE", "voice.cli_hint", "CLI", [] {
        return std::string("leviathan voice status|transcribe <audio>|speak <text> · /voice ...");
    }).desc("See docs/VOICE.md for provider/command templates and self-hosted endpoints");

    // ══════════════════════════════════════════════════════════ STYLE ══
    // Settings page itself is a styled inkcell widget: layout strategy
    // (Auto/Sidebar/Stacked/Compact/Arcade Game-HUD), toggle/cycle glyph
    // styles, row highlight, and inspector visibility. Applied each draw
    // from uiPrefShadow() in MainScene::drawSettings.
    p.add_enum("STYLE", "style.settings_layout", "Settings Layout",
               {"Auto", "Sidebar", "Stacked", "Compact", "Arcade"},
               uiPrefShadow().settingsLayout == 1 ? std::string("Sidebar")
               : uiPrefShadow().settingsLayout == 2 ? std::string("Stacked")
               : uiPrefShadow().settingsLayout == 3 ? std::string("Compact")
               : uiPrefShadow().settingsLayout == 4 ? std::string("Arcade")
                                                    : std::string("Auto"))
        .desc("Layout strategy for this settings page — Arcade is the Game HUD tabs mode")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().settingsLayout = s == "Sidebar" ? 1
                                            : s == "Stacked" ? 2
                                            : s == "Compact" ? 3
                                            : s == "Arcade" ? 4 : 0;
            persistUiPrefs();
        });
    p.add_enum("STYLE", "style.settings_toggle", "Toggle Style",
               {"Dot", "Pill", "Switch"},
               uiPrefShadow().settingsToggle == 1 ? std::string("Pill")
               : uiPrefShadow().settingsToggle == 2 ? std::string("Switch")
                                                    : std::string("Dot"))
        .desc("Boolean indicator style")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().settingsToggle = s == "Pill" ? 1 : (s == "Switch" ? 2 : 0);
            persistUiPrefs();
        });
    p.add_enum("STYLE", "style.settings_cycle", "Cycle Glyphs",
               {"Chevrons", "Angle", "Triangles", "Brackets"},
               uiPrefShadow().settingsCycle == 1 ? std::string("Angle")
               : uiPrefShadow().settingsCycle == 2 ? std::string("Triangles")
               : uiPrefShadow().settingsCycle == 3 ? std::string("Brackets")
                                                   : std::string("Chevrons"))
        .desc("Delimiter glyphs around cyclable enum values")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().settingsCycle = s == "Angle" ? 1
                                           : s == "Triangles" ? 2
                                           : s == "Brackets" ? 3 : 0;
            persistUiPrefs();
        });
    p.add_enum("STYLE", "style.settings_highlight", "Row Highlight",
               {"Rail+Fill", "Rail only", "Minimal"},
               uiPrefShadow().settingsHighlight == 1 ? std::string("Rail only")
               : uiPrefShadow().settingsHighlight == 2 ? std::string("Minimal")
                                                       : std::string("Rail+Fill"))
        .desc("How the focused settings row is highlighted")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().settingsHighlight = s == "Rail only" ? 1 : (s == "Minimal" ? 2 : 0);
            persistUiPrefs();
        });
    p.add_bool("STYLE", "style.show_yaml", "Show YAML Keys", uiPrefShadow().settingsShowYaml)
        .desc("Reveal dotted YAML key names next to settings rows")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().settingsShowYaml = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("STYLE", "style.show_defaults", "Show Defaults", uiPrefShadow().settingsShowDefaults)
        .desc("Show default-value hints on settings rows")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().settingsShowDefaults = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("STYLE", "style.show_inspector", "Show Inspector", uiPrefShadow().settingsShowInspector)
        .desc("Show the settings value/inspector strip")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().settingsShowInspector = v.as_bool();
            persistUiPrefs();
        });

    // ═══════════════════════════════════════════════════════════ KEYS ══
    // Curated keymap groups (concise, grouped by context) — the dynamic
    // per-view `?` sheet remains the authoritative contextual help. No
    // giant generated slash-command dump here.
    p.add_info("KEYS", "keys.global", "Global",
               [] { return std::string("? help · Ctrl-P palette · Ctrl-J/K pages · Tab focus · Esc close/back · m hub · T theme"); })
        .desc("Overlays, command palette, page ring, focus and theme");
    p.add_info("KEYS", "keys.nav", "Navigation",
               [] { return std::string("j/k move · g/G ends · Enter open/act · Backspace back · / search · 0-9 kind · f facet · v tree"); })
        .desc("Lists, manifests, sessions and pages");
    p.add_info("KEYS", "keys.composer", "Chat composer",
               [] { return std::string("Enter send/run · Shift+Enter newline · Tab complete (LCP) · ↑/↓ history/menu · Ctrl-C/X stop"); })
        .desc("Prompt box editing, completion and turn control");
    p.add_info("KEYS", "keys.toggles", "Chat toggles",
               [] { return std::string("Ctrl-O view (stream/compact/alt) · Ctrl-T thoughts · Ctrl-R raw · Ctrl-F footer details · Ctrl-Z pop exchange"); })
        .desc("Per-chat presentation and history knobs");
    p.add_info("KEYS", "keys.blocks", "Block selection",
               [] { return std::string("j/k select · Enter read/drill · z collapse · y yank · p pipe · a ask · Space pick · v pick-mode · V range · P pin · e peek"); })
        .desc("Operators that act on the highlighted timeline block(s)");
    p.add_info("KEYS", "keys.sessions", "Sessions",
               [] { return std::string("n new · r rename · i describe · f fork · d,d delete · x stop turn · u subs · * favorite · / filter"); })
        .desc("Sessions page actions");
    p.add_info("KEYS", "keys.pages", "Manifest pages",
               [] { return std::string("Ctrl-J/K cycle chat→workflows→tools→relics→feeds · j/k select · Enter open · Backspace back to kind list · p probe"); })
        .desc("Per-kind manifest pages and instance navigation");
    p.add_info("KEYS", "keys.workflows", "Workflows canvas",
               [] { return std::string("r run · i inputs · [ ] node · +/- zoom · . frame · Tab canvas focus · z zoom step · x stop"); })
        .desc("Workflow page and canvas navigation");
    p.add_info("KEYS", "keys.shell", "Shell & artifacts",
               [] { return std::string("!cmd shell · !!cmd stage output · Ctrl-A artifacts (Esc closes) · /attach <file> stage file"); })
        .desc("Terminal escapes and artifact browser");
    p.add_info("KEYS", "keys.overlays", "Overlays interaction",
               [] { return std::string("Esc close/cancel · Enter confirm · ↑↓/j/k select · Tab/Shift-Tab cycle field · palette look in PALETTE"); })
        .desc("Ask cards, command palette, help and modal overlays");

    // ════════════════════════════════════════════════════════════ DEV ══
    p.add_bool("DEV", "dev.mode", "Dev Mode", m.uiDevMode)
        .bind(&m.uiDevMode)
        .desc("Frame stats in the app bar and debug commands in the palette")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.uiDevMode = v.as_bool();
            save(v);
        });
    p.add_path("DEV", "dev.frame_log", "Frame Log Path", m.devFrameLogPath)
        .bind(&m.devFrameLogPath)
        .desc("Per-frame draw log file (live setenv; empty = off)")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            if (s.empty())
                ::unsetenv("LEVIATHAN_FRAME_LOG");
            else
                ::setenv("LEVIATHAN_FRAME_LOG", s.c_str(), 1);
        });
    p.add_path("DEV", "dev.key_log", "Key Log Path", m.devKeyLogPath)
        .bind(&m.devKeyLogPath)
        .desc("Key-event trace file (live setenv; empty = off)")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            if (s.empty())
                ::unsetenv("LEVIATHAN_KEYLOG");
            else
                ::setenv("LEVIATHAN_KEYLOG", s.c_str(), 1);
        });
    p.add_info("DEV", "dev.fps", "Draw FPS", [&m]() {
                   char buf[48];
                   std::snprintf(buf, sizeof(buf), "%.1f fps · %d ms",
                                 static_cast<double>(m.devFps), m.devFrameMs);
                   return std::string(buf);
               })
        .desc("Live frame profiler (app bar shows it under Dev Mode)");
    p.add_info("DEV", "dev.sub_agents", "Sub-Agents", [&m]() {
                   return m.rootAgent
                              ? std::to_string(m.rootAgent->subAgentNames().size())
                              : std::string("0");
               })
        .desc("Sub-agents imported by the active manifest");
    p.add_info("DEV", "dev.build", "Build", []() {
                   std::string b = "v3.1.0";
#ifdef LEVIATHAN_BUILD_STAMP
                   b += " · b" LEVIATHAN_BUILD_STAMP;
#endif
                   return b;
               })
        .desc("Binary build stamp (footer shows the same commit)");
    p.add_info("DEV", "dev.prefs_path", "UI Prefs Path", [] { return uiPrefsPath(); })
        .desc("Where Leviathan persists UI state (ui.json)");
    p.add_info("DEV", "dev.config_path", "Engine Config", [] { return engineConfigPath(); })
        .desc("Config-tier file the MODEL section rows write");
    p.add_info("DEV", "dev.tools", "Loaded Tools", [&m]() {
                   return std::to_string(
                       m.rootAgent ? m.rootAgent->toolNames().size() : 0);
               })
        .desc("Tools imported by the active manifest");

    // ═══════════════════════════════════════════════════════ ACTIONS ══
    inkcell::widgets::SettingsPage* pp = &p;
    p.add_action("ACTIONS", "action.save", "Save Preferences", "Save",
                 [save0]() {
                     save0();
                 })
        .desc("Write the current UI state to ui.json now");
    p.add_action("ACTIONS", "action.reload", "Reload Manifests & Sessions", "Reload",
                 [&m]() {
                     m.dashboard.refreshAll(m.globalSessions);
                     m.dashboard.flashNotice("manifests + sessions reloaded");
                 })
        .desc("Re-scan manifests and session records in place (same as R)");
    p.add_action("ACTIONS", "action.revert", "Revert To Launch Values", "Revert",
                 [pp, &m]() {
                     pp->reset_all_to_defaults();  // defaults = launch snapshot
                     persistUiPrefs(m);
                     m.dashboard.flashNotice("settings reverted to launch values");
                 })
        .confirm(true)
        .desc("Undo every change made this session (back to boot-time values)");
}

}  // namespace leviathan::ui::model
