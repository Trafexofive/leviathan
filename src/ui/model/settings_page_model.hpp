#pragma once
// What can be set, and where each value goes. ui/settings draws it and handles
// the keys; inkcell's own page can too (Settings, This page, Page: Classic).
// Here each row declares which ShellModel field /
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
// The section names here are the classic page's. settings::places() says where
// a row goes on the new one.

#include <cmath>
#include <cstdlib>
#include <type_traits>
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
#include "src/ui/settings/page.hpp"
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

// The cap every session shares: now, and for the next start.
inline void setSharedCap(double usd) {
    usd = std::max(0.0, usd);
    appSpend().capUsd = usd;
    writeEngineConfigKey("max_cost_all", usd > 0.0 ? fmtUsd2(usd) : std::string());
}
inline void loadSharedCap() {
    appSpend().capUsd = std::max(0.0, std::strtod(engineConfigGet("max_cost_all", "0").c_str(), nullptr));
}

inline std::string fmtTok(long long tok) {
    return std::to_string(tok) + " tok";
}

// Every row, once. P is ui/settings/page.hpp or inkcell's own page: same calls.
template <class P>
inline void declareSettings(P& p, ShellModel& m) {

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
        .desc("The colours of every page and the chat")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            theme::set(v.as_string() == "Neon" ? theme::Variant::Neon
                                               : theme::Variant::Graphite);
            save(v);  // serialize reads theme::name() live — persists the new one
        });

    p.add_bool("LOOK", "look.hub_field", "Background", gfx::fieldEnabled())
        .desc("The moving picture behind the pages")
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
        p.add_enum("LOOK", "look.shader", "Picture", shaderNames,
                   shaderNames[static_cast<size_t>(cur)])
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("What moves behind everything")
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
        p.add_enum("LOOK", "look.field_resolution", "Detail",
                   {"Full", "Half", "Quarter"},
                   m.fieldResolution == 2 ? std::string("Quarter")
                   : m.fieldResolution == 1 ? std::string("Half")
                                            : std::string("Full"))
            .bind(&m.fieldResolution)
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Half and Quarter draw it coarser, which costs less")
            .on_change([&m, applyField, save](const inkcell::YamlValue& v) {
                const std::string s = v.as_string();
                m.fieldResolution = s == "Quarter" ? 2 : s == "Half" ? 1 : 0;
                applyField();
                save(v);
            });
        p.add_enum("LOOK", "look.field_motion", "Moves",
                   {"Animated", "Static"},
                   m.fieldMotion == 1 ? std::string("Static") : std::string("Animated"))
            .bind(&m.fieldMotion)
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Static holds one picture, so an idle window draws nothing")
            .on_change([&m, applyField, save](const inkcell::YamlValue& v) {
                m.fieldMotion = v.as_string() == "Static" ? 1 : 0;
                applyField();
                save(v);
            });
        // ms/percent/permille encodings are NOT the option index — no bind
        // (a bind would push the index into the model on a YAML reload).
        p.add_enum("LOOK", "look.field_interval", "Redraw Every",
                   {"100ms", "250ms", "500ms", "1000ms"},
                   m.fieldIntervalMs <= 150 ? std::string("100ms")
                   : m.fieldIntervalMs <= 375 ? std::string("250ms")
                   : m.fieldIntervalMs <= 750 ? std::string("500ms")
                                              : std::string("1000ms"))
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("Shorter is smoother and costs more")
            .on_change([&m, applyField, save](const inkcell::YamlValue& v) {
                const std::string s = v.as_string();
                m.fieldIntervalMs = s == "100ms" ? 100 : s == "500ms" ? 500
                                    : s == "1000ms" ? 1000 : 250;
                applyField();
                save(v);
            });
        p.add_enum("LOOK", "look.field_intensity", "Brightness",
                   {"50%", "75%", "100%", "150%", "200%"},
                   m.fieldIntensityPct <= 62 ? std::string("50%")
                   : m.fieldIntensityPct <= 87 ? std::string("75%")
                   : m.fieldIntensityPct <= 125 ? std::string("100%")
                   : m.fieldIntensityPct <= 175 ? std::string("150%")
                                                : std::string("200%"))
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("How bright the background is")
            .on_change([&m, applyField, save](const inkcell::YamlValue& v) {
                const std::string s = v.as_string();
                m.fieldIntensityPct = s == "50%" ? 50 : s == "75%" ? 75
                                      : s == "150%" ? 150 : s == "200%" ? 200 : 100;
                applyField();
                save(v);
            });
        p.add_enum("LOOK", "look.field_speed", "Speed",
                   {"0.5x", "1x", "1.5x", "2x"},
                   m.fieldSpeedPermille < 750 ? std::string("0.5x")
                   : m.fieldSpeedPermille < 1250 ? std::string("1x")
                   : m.fieldSpeedPermille < 1750 ? std::string("1.5x")
                                                 : std::string("2x"))
            .enabled_if([]() { return gfx::fieldEnabled(); })
            .desc("How fast the background moves")
            .on_change([&m, applyField, save](const inkcell::YamlValue& v) {
                const std::string s = v.as_string();
                m.fieldSpeedPermille = s == "0.5x" ? 500 : s == "1.5x" ? 1500
                                       : s == "2x" ? 2000 : 1000;
                applyField();
                save(v);
            });
    }

    p.add_float("LOOK", "look.see_through", "See-Through", 0, 100, 5, 100 - gfx::fieldOverlayAlphaPct(), 0)
        .unit("%")
        .coarse(20)
        .enabled_if([]() { return gfx::fieldEnabled(); })
        .desc("How much of the moving background shows through the pages and the chat. 0 is a solid page. Quiet text gets lighter with it")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            uiPrefShadow().seeThroughPct = static_cast<int>(std::lround(v.as_float()));
            setSeeThrough(uiPrefShadow().seeThroughPct);
            save(v);
        });
    p.add_enum("LOOK", "motion.level", "Motion", {"Off", "Snappy", "Fluid"},
               motion::level() == 0 ? std::string("Off") : motion::level() == 2 ? std::string("Fluid") : std::string("Snappy"))
        .desc("How everything moves: pages, bars, sheets, switches. Snappy is quick, Fluid takes its time, Off stops all of it")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().motionLevel = s == "Off" ? 0 : s == "Fluid" ? 2 : 1;
            motion::setLevel(uiPrefShadow().motionLevel);
            save(v);
        });

    {
        const auto effect = [&](const char* key, const char* label, fx::Effect e, const char* what) {
            p.add_bool("LOOK", key, label, uiPrefShadow().effects[e])
                .desc(what)
                .enabled_if([]() { return motion::level() > 0; })
                .on_change([e, save](const inkcell::YamlValue& v) {
                    uiPrefShadow().effects[e] = fx::switches()[e] = v.as_bool();
                    save(v);
                });
        };
        effect("fx.ripples", "Ripples", fx::Ripples, "A ring runs through the background when you send, when a turn ends or fails, and when the agent asks you something");
        effect("fx.fresh_text", "Fresh Text", fx::FreshText, "The newest words of an answer glow and cool down as it writes");
        effect("fx.decoding", "Decoding Titles", fx::Decoding, "A title settles out of noise when a page or the key sheet opens");
        effect("fx.gliding_bar", "Gliding Bar", fx::GlidingBar, "The selection travels from row to row instead of jumping");
        effect("fx.fading_pages", "Fading Pages", fx::FadingPages, "A page comes up out of the background when it opens");
        effect("fx.smooth_scroll", "Smooth Scrolling", fx::SmoothScroll, "The chat slides to where you scroll");
    }

    p.add_enum("LOOK", "look.route_anim", "Opening A Page",
               {"Off", "Snappy", "Smooth"},
               m.routeAnimMs <= 0 ? std::string("Off")
               : m.routeAnimMs <= 240 ? std::string("Snappy")
                                      : std::string("Smooth"))
        .desc("How long a page takes to slide in")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.routeAnimMs = s == "Off" ? 0 : s == "Smooth" ? 320 : 160;
            save(v);
        });

    p.add_enum("LOOK", "look.home", "Home Layout", {"Bridge", "Tape", "Quiet"},
               m.dashboard.homeStyle == 1   ? std::string("Tape")
               : m.dashboard.homeStyle == 2 ? std::string("Quiet")
                                            : std::string("Bridge"))
        .desc("Bridge: everything at once. Tape: sessions on a time axis. Quiet: a clock and a prompt")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.dashboard.homeStyle = s == "Tape" ? 1 : s == "Quiet" ? 2 : 0;
            save(v);
        });

    {
        static const char* k[] = {"Big", "Small", "Off"};
        p.add_enum("LOOK", "look.home_logo", "Name On Home", {k[0], k[1], k[2]}, std::string(k[std::max(0, std::min(2, uiPrefShadow().homeLogo))]))
            .desc("Leviathan in large letters above the prompt. Off puts the clock beside the prompt and gives the rows to the rest")
            .on_change([save](const inkcell::YamlValue& v) {
                uiPrefShadow().homeLogo = v.as_string() == k[1] ? 1 : v.as_string() == k[2] ? 2 : 0;
                save(v);
            });
        auto panel = [&](const char* key, const char* label, bool UiPrefState::*field, const char* what) {
            p.add_bool("LOOK", key, label, uiPrefShadow().*field).desc(what).on_change([field, save](const inkcell::YamlValue& v) {
                uiPrefShadow().*field = v.as_bool();
                save(v);
            });
        };
        panel("look.home_repo", "Repository", &UiPrefState::homeRepo, "In a large window, Home shows the branch, what is not committed or pushed, and the last commits");
        panel("look.home_machine", "Machine", &UiPrefState::homeMachine, "In a large window, Home shows processor, memory, graphics, disk and load");
        panel("look.home_days", "Calendar", &UiPrefState::homeDays, "In a large window, Home shows how much you did each day, up to a year back");
        panel("look.home_agents", "Agents", &UiPrefState::homeAgents, "In a large window, Home shows which agents took the most turns");
    }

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
    p.add_bool("LOOK", "look.zen", "Hide The Bars", m.zenMode)
        .bind(&m.zenMode)
        .desc("The title bar and the dock stay away until you move between pages")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.zenMode = v.as_bool();
            if (m.zenMode) m.dashboard.chromeHiddenNow = true;
            else m.dashboard.bumpNavActivity();
            save(v);
        });
    p.add_bool("LOOK", "look.header", "Title Bar", m.headerVisible)
        .bind(&m.headerVisible)
        .desc("The page name, its counts and the agent, on the top row")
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
    p.add_bool("LOOK", "look.nav_pill", "Dock", m.navPillEnabled)
        .bind(&m.navPillEnabled)
        .desc("The row of pages at the bottom")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.navPillEnabled = v.as_bool();
            save(v);
        });
    p.add_enum("LOOK", "look.pill_hide", "Dock Leaves After",
               {"Never", "1s", "2s", "3s", "5s"},
               m.navPillHideMs <= 0    ? std::string("Never")
               : m.navPillHideMs <= 1500 ? std::string("1s")
               : m.navPillHideMs <= 2500 ? std::string("2s")
               : m.navPillHideMs <= 4000 ? std::string("3s")
                                         : std::string("5s"))
        .desc("With the bars hidden: how long the dock stays after you used it")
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
        .desc("Show what the model thinks before it answers")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.showThoughts = v.as_bool();
            m.markProjFull();
            m.forceFullProject_ = true;
            m.rebuildViews();
            save(v);
        });
    p.add_enum("CHAT", "chat.block_colours", "Block Colours", {"Calm", "Full"}, std::string(uiPrefShadow().calmBlocks ? "Calm" : "Full"))
        .desc("Calm keeps colour for who speaks and for what went wrong. Full gives every kind of call its own")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            uiPrefShadow().calmBlocks = chat::calmBlocks() = v.as_string() != "Full";
            ++m.transcriptVersion;
            save(v);
        });
    p.add_bool("CHAT", "chat.fold_turns", "Fold Finished Turns", m.foldTurns)
        .bind(&m.foldTurns)
        .desc("Every turn but the newest is your prompt, one line on how it went, and the answer. Enter or z on that line shows the steps; z on the prompt hides them again")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.foldTurns = v.as_bool();
            m.markProjFull();
            m.forceFullProject_ = true;
            m.transcriptWrapCache.invalidate();
            m.rebuildViews();
            save(v);
        });
    p.add_bool("CHAT", "chat.short_cards", "Short Cards", m.truncateBodies)
        .bind(&m.truncateBodies)
        .desc("Cut long tool input and output to a preview")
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
    p.add_enum("CHAT", "chat.action_body", "Tool Input", bodyModeNames(),
               bodyModeNames()[static_cast<size_t>(static_cast<int>(m.actionBodyMode))])
        .desc("How the arguments of a tool call are shown")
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
    p.add_enum("CHAT", "chat.result_body", "Tool Output", bodyModeNames(),
               bodyModeNames()[static_cast<size_t>(static_cast<int>(m.resultBodyMode))])
        .desc("How the result of a tool call is shown")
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
        .desc("Which reader turns an answer into headings, lists and tables")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            m.markdownBackend = s == "Md4c" ? 1 : s == "Plain" ? 2 : 0;
            save(v);
        });
    p.add_bool("CHAT", "chat.raw_stream", "Raw Stream", m.showRaw)
        .bind(&m.showRaw)
        .desc("Show exactly what the model sends, tags included")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.showRaw = v.as_bool();
            m.markProjFull();
            m.forceFullProject_ = true;
            m.rebuildViews();
            save(v);
        });
    p.add_bool("CHAT", "chat.field_bg", "In The Chat", m.chatFieldEnabled)
        .bind(&m.chatFieldEnabled)
        .desc("The same background behind the chat")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.chatFieldEnabled = v.as_bool();
            save(v);
        });
    // Options are index-aligned with the stored encoding (0/1/2) — bindable.
    p.add_enum("CHAT", "chat.body_view", "View",
               {"Stream", "Outline", "Inspector", "Agent"}, chat::viewName(m.chatBodyMode))
        .bind(&m.chatBodyMode)
        .desc("Stream is the normal chat. Outline is one line per step. Inspector shows a step in full beside the list. Agent is what is running and with what")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            for (int i = 0; i < 4; ++i)
                if (v.as_string() == chat::viewName(i)) m.chatBodyMode = i;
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
    p.add_bool("CHAT", "chat.footer_others", "Other Sessions", m.footerOthers)
        .desc("Say how many other sessions are running or ask you something")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.footerOthers = v.as_bool();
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
    p.add_enum("CHAT", "chat.pad_x", "Left And Right",
               {"None", "Tight", "Cozy", "Roomy", "Wide"}, [] {
                   static const char* names[] = {"None", "Tight", "Cozy", "Roomy", "Wide"};
                   int i = std::max(0, std::min(4, uiPrefShadow().chatPadX));
                   return std::string(names[i]);
               }())
        .desc("Empty columns at the sides of the chat")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            int val = s == "Tight" ? 1 : s == "Cozy" ? 2 : s == "Roomy" ? 3
                      : s == "Wide" ? 4 : 0;
            uiPrefShadow().chatPadX = val;
            persistUiPrefs();
        });
    p.add_enum("CHAT", "chat.pad_y", "Top And Bottom",
               {"None", "Tight", "Cozy", "Roomy"}, [] {
                   static const char* names[] = {"None", "Tight", "Cozy", "Roomy"};
                   int i = std::max(0, std::min(3, uiPrefShadow().chatPadY));
                   return std::string(names[i]);
               }())
        .desc("Empty rows above and below the chat")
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
        .desc("Up and Down go through prompts sent from this folder, or from everywhere")
        .on_change([](const inkcell::YamlValue& v) {
            const int scope = v.as_string() == "Global" ? 1 : 0;
            uiPrefShadow().promptHistoryScope = scope;
            chat::setPromptHistoryScope(scope);
            persistUiPrefs();
        });
    p.add_bool("CHAT", "chat.live_follow", "Follow The Answer", m.autoFollowLive)
        .bind(&m.autoFollowLive)
        .desc("Stay at the bottom while an answer comes in")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.autoFollowLive = v.as_bool();
            save(v);
        });
    p.add_enum("CHAT", "chat.streaming_mode", "While It Streams",
               {"Classic", "Progressive"},
               m.streamingMode == 0 ? std::string("Classic") : std::string("Progressive"))
        .desc("Progressive fills cards in as they arrive. Classic waits for whole events")
        .on_change([&m](const inkcell::YamlValue& v) {
            m.streamingMode = v.as_string() == "Classic" ? 0 : 1;
            persistUiPrefs();
        });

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
            .desc(std::string("Enter on ") + t.desc + ". A dot on a card lists everything it can do")
            .on_change([&m, save, type](const inkcell::YamlValue& v) {
                const auto* t = cards::typeOf(type);
                for (const auto& c : t->choices)
                    if (cards::choiceLabel(c) == v.as_string()) m.cardChoices[type] = c;
                if (m.cardChoices[type] == t->choices.front()) m.cardChoices.erase(type);
                save(v);
            });
    }

    // ═══════════════════════════════════════════════════════ PALETTE ══
    // Command palette (Ctrl-P / space space) customization. All shadow-only
    // prefs persisted to ui.json and read live by drawCmdPalette/refilter.
    p.add_enum("PALETTE", "palette.width", "Width",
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
        .desc("Of the window")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().paletteWidthPct = s == "40%" ? 40 : s == "50%" ? 50
                                            : s == "57%" ? 57 : s == "65%" ? 65
                                            : s == "75%" ? 75 : 85;
            persistUiPrefs();
        });
    p.add_enum("PALETTE", "palette.height", "Height",
               {"40%", "50%", "60%", "70%", "80%"},
               [] {
                   const int h = uiPrefShadow().paletteHeightPct;
                   if (h <= 45) return std::string("40%");
                   if (h <= 55) return std::string("50%");
                   if (h <= 65) return std::string("60%");
                   if (h <= 75) return std::string("70%");
                   return std::string("80%");
               }())
        .desc("Of the window")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().paletteHeightPct = s == "40%" ? 40 : s == "50%" ? 50
                                             : s == "60%" ? 60 : s == "70%" ? 70 : 80;
            persistUiPrefs();
        });
    p.add_enum("PALETTE", "palette.max_rows", "Most Rows",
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
        .desc("How many commands show at once")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().paletteMaxRows = s == "Auto" ? 0 : std::stoi(s);
            persistUiPrefs();
        });
    p.add_enum("PALETTE", "palette.density", "Spacing",
               {"Comfortable", "Compact"},
               uiPrefShadow().paletteDensity == 1 ? std::string("Compact")
                                                   : std::string("Comfortable"))
        .desc("Comfortable leaves air between rows, Compact fits more")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteDensity = v.as_string() == "Compact" ? 1 : 0;
            persistUiPrefs();
        });
    p.add_enum("PALETTE", "palette.match", "Match",
               {"Fuzzy", "Prefix", "Substring"},
               uiPrefShadow().paletteMatchMode == 1 ? std::string("Prefix")
               : uiPrefShadow().paletteMatchMode == 2 ? std::string("Substring")
                                                       : std::string("Fuzzy"))
        .desc("Fuzzy finds letters in order anywhere. Prefix and Substring take what you type literally")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().paletteMatchMode = s == "Prefix" ? 1 : s == "Substring" ? 2 : 0;
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.groups", "Group Titles", uiPrefShadow().paletteShowGroups)
        .bind(&uiPrefShadow().paletteShowGroups)
        .desc("Titles between the kinds of command")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteShowGroups = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.keys", "Keys", uiPrefShadow().paletteShowKeys)
        .bind(&uiPrefShadow().paletteShowKeys)
        .desc("The shortcut at the end of each row")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteShowKeys = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.hints", "What It Does", uiPrefShadow().paletteShowHints)
        .bind(&uiPrefShadow().paletteShowHints)
        .desc("A few words on commands that have no key")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteShowHints = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.detail", "Line At The Bottom", uiPrefShadow().paletteShowDetail)
        .bind(&uiPrefShadow().paletteShowDetail)
        .desc("Describes the selected command")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteShowDetail = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.history", "Last Search", uiPrefShadow().paletteShowHistory)
        .bind(&uiPrefShadow().paletteShowHistory)
        .desc("Offers the last thing you typed there")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteShowHistory = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.animate", "Opening Commands", uiPrefShadow().paletteAnimate)
        .bind(&uiPrefShadow().paletteAnimate)
        .desc("The command list slides and grows as it opens")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteAnimate = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.highlight", "Mark The Match",
               uiPrefShadow().paletteHighlight)
        .bind(&uiPrefShadow().paletteHighlight)
        .desc("Light up the letters that matched")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteHighlight = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("PALETTE", "palette.case_sensitive", "Match Case",
               uiPrefShadow().paletteCaseSensitive)
        .bind(&uiPrefShadow().paletteCaseSensitive)
        .desc("Capital letters count")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().paletteCaseSensitive = v.as_bool();
            persistUiPrefs();
        });
    p.add_enum("PALETTE", "palette.group", "Starts On",
               {"All", "NAV", "ACTION", "CHAT", "PROMPT", "SLASH", "SYSTEM"},
               [] {
                   const auto& g = uiPrefShadow().paletteGroup;
                   return g.empty() ? std::string("All") : g;
               }())
        .desc("Which kind of command it shows before you type")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().paletteGroup = s == "All" ? std::string() : s;
            persistUiPrefs();
        });
    p.add_enum("PALETTE", "palette.backdrop", "Behind It",
               {"Plasma", "Dark", "Minimal"},
               uiPrefShadow().paletteBackdrop == 1 ? std::string("Dark")
               : uiPrefShadow().paletteBackdrop == 2 ? std::string("Minimal")
                                                     : std::string("Plasma"))
        .desc("What the rest of the screen does while the list is open")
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
    p.add_info("CONTEXT", "ctx.window", "Window", [&m]() {
                   int w = providers::providerKnownContextWindow(m.agentProvider, m.agentModel);
                   return w > 0 ? std::to_string(w) + " tok" : std::string("unknown");
               })
        .desc("How much the live model can hold");
    p.add_info("CONTEXT", "ctx.prompt_est", "Prompt", [&m]() {
                   return m.rootAgent ? fmtTok(m.rootAgent->estimatedPromptTokens())
                                       : std::string("-");
               })
        .desc("Tokens the next request would send");
    p.add_info("CONTEXT", "ctx.session_tokens", "Used This Session", [&m]() {
                   if (!m.rootAgent) return std::string("-");
                   return fmtTok(m.rootAgent->sessionTotalTokens()) + " (" +
                          std::to_string(m.rootAgent->sessionCachedTokens()) +
                          " cached)";
               })
        .desc("Tokens sent and received so far");
    p.add_info("CONTEXT", "ctx.history_window", "History", [&m]() {
                   if (!m.rootAgent) return std::string("-");
                   const auto& c = m.rootAgent->config();
                   return std::to_string(c.effectiveHistoryCap()) +
                          " lines · recompute every " +
                          std::to_string(c.maxTurnsPerCycle) + " turns";
               })
        .desc("Lines of the conversation the prompt carries");
    p.add_info("CONTEXT", "ctx.compaction", "Policy", [&m]() {
                   if (!m.rootAgent) return std::string("-");
                   const auto& c = m.rootAgent->config().compaction;
                   if (!c.configured || !c.enabled)
                       return std::string("off · history window only");
                   std::string out = c.profile.empty() ? std::string("explicit policy")
                                                       : c.profile;
                   if (c.archiveEnabled) out += " · archiving";
                   return out;
               })
        .desc("What the running agent does when the context fills");
    p.add_info("CONTEXT", "ctx.rows", "Rows Kept", [&m]() {
                   return std::to_string(static_cast<int>(m.rootRows.size())) +
                          " / cap " + std::to_string(ShellModel::kRootRowCap);
               })
        .desc("Blocks the chat keeps on screen, oldest dropped first");

    // Live module toggles (modularity: operator can flip runtime modules
    // without editing the manifest; manifest/config remains persistence SoT).
    p.add_bool("CONTEXT", "ctx.trim_enabled", "Trim",
               m.rootAgent ? m.rootAgent->config().trim.enabled : false)
        .desc("Cut the oldest lines when the context fills. Until the agent restarts")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (m.rootAgent) m.rootAgent->setTrimEnabled(v.as_bool());
        });
    p.add_bool("CONTEXT", "ctx.trim_filter", "Drop Thoughts First",
               m.rootAgent ? m.rootAgent->config().trim.filterEnabled : false)
        .desc("Trim takes thoughts and old tool calls before anything else. Until the agent restarts")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (m.rootAgent) m.rootAgent->setTrimFilterEnabled(v.as_bool());
        });
    p.add_enum("CONTEXT", "ctx.trim_tail", "Lines To Keep",
               {"200", "500", "750", "1000", "1700", "2400", "4000"}, [&m]() {
                   const int cap = m.rootAgent ? m.rootAgent->config().trim.tailCap : 1700;
                   for (int v : {200, 500, 750, 1000, 1700, 2400, 4000})
                       if (cap == v) return std::to_string(v);
                   return std::string("1700");
               }())
        .desc("How many of the newest lines trim leaves. Until the agent restarts")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (!m.rootAgent) return;
            try { m.rootAgent->setTrimTailCap(std::stoi(v.as_string())); } catch (...) {}
        });
    p.add_bool("CONTEXT", "ctx.compaction_enabled", "Compaction",
               m.rootAgent ? m.rootAgent->config().compaction.enabled : false)
        .desc("Summarise old turns instead of cutting them. Until the agent restarts")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (m.rootAgent) m.rootAgent->setCompactionEnabled(v.as_bool());
        });
    p.add_enum("CONTEXT", "ctx.compaction_profile", "Profile",
               {"none", "archive_first", "light", "balanced", "aggressive"}, [&m]() {
                   if (!m.rootAgent) return std::string("none");
                   const auto& c = m.rootAgent->config().compaction;
                   if (!c.enabled) return std::string("none");
                   return c.profile.empty() ? std::string("archive_first") : c.profile;
               }())
        .desc("How hard it compacts. Until the agent restarts")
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
        p.add_enum("MODEL", "engine.provider", "Provider",
                   provList.empty() ? std::vector<std::string>{"opencode-go"} : provList,
                   m.engineProvider)
            .bind(&m.engineProvider)
            .desc("Used when a manifest names no engine")
            .on_change([&m](const inkcell::YamlValue& v) {
                m.engineProvider = v.as_string();
                writeEngineConfigKey("provider", m.engineProvider);
            });
        p.add_path("MODEL", "engine.model", "Model", m.engineModel)
            .bind(&m.engineModel)
            .desc("Used with the provider above")
            .on_change([&m](const inkcell::YamlValue& v) {
                m.engineModel = v.as_string();
                writeEngineConfigKey("model", m.engineModel);
            });
        p.add_path("MODEL", "engine.manifest_dir", "Folder", m.engineManifestDir,
                   /*is_dir=*/true)
            .bind(&m.engineManifestDir)
            .desc("Where manifests are read from")
            .on_change([&m](const inkcell::YamlValue& v) {
                m.engineManifestDir = v.as_string();
                writeEngineConfigKey("manifest_dir", m.engineManifestDir);
            });
        p.add_path("MODEL", "engine.manifest_dirs", "More Folders",
                   m.engineManifestDirs, /*is_dir=*/false)
            .bind(&m.engineManifestDirs)
            .desc("Extra manifest folders, separated by colons")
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
            .desc("A file to use instead of the built-in one")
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
        p.add_float("MODEL", "engine.max_cost", "Money Cap",
                    0.0, 50.0, 0.5, capNow, 2)
            .unit("usd")
            .coarse(5.0)
            .desc("The running agent stops here. Kept for the next ones too")
            .on_change([&m](const inkcell::YamlValue& v) {
                double usd = v.as_float();
                if (usd < 0.0) usd = 0.0;
                if (m.rootAgent) m.rootAgent->setMaxCostUsd(usd);
                writeEngineConfigKey("max_cost", usd <= 0.0 ? std::string("") : fmtUsd2(usd));
            });
        p.add_float("MODEL", "engine.max_cost_all", "Cap, All Sessions",
                    0.0, 200.0, 0.5, appSpend().capUsd, 2)
            .unit("usd")
            .coarse(5.0)
            .desc("Every session stops here, counted together since leviathan started. 0 is no cap")
            .on_change([](const inkcell::YamlValue& v) { setSharedCap(v.as_float()); });
        p.add_info("MODEL", "model.live_engine", "Engine", [&m]() {
                       return (m.agentProvider.empty() ? std::string("-")
                                                        : m.agentProvider) +
                              " · " +
                              (m.agentModel.empty() ? std::string("-") : m.agentModel);
                   })
            .desc("What the running agent is using");
        p.add_info("MODEL", "model.spend", "Spent", [&m]() {
                       if (!m.rootAgent) return std::string("-");
                       std::string out = formatUsd(m.rootAgent->sessionCostUsd());
                       if (m.rootAgent->maxCostUsd() > 0.0)
                           out += " / " + formatUsd(m.rootAgent->maxCostUsd());
                       if (m.rootAgent->budgetExceeded()) out += " · CAP HIT";
                       return out;
                   })
            .desc("This session so far");
        p.add_info("MODEL", "model.spend_all", "Spent, All Sessions", []() {
                       return formatUsd(appSpend().usd) +
                              (appSpend().capUsd > 0.0 ? " / " + formatUsd(appSpend().capUsd) : std::string()) +
                              (appSpend().reached() ? " · CAP HIT" : "");
                   })
            .desc("Since leviathan started, closed sessions and sub-agents included. A model without a known price counts as $0");
        // What the running model costs. The rows write ~/.config/leviathan/prices.
        const std::string prov = m.rootAgent ? m.rootAgent->config().provider : m.agentProvider;
        const std::string mod = m.rootAgent ? m.rootAgent->config().model : m.agentModel;
        p.add_info("MODEL", "model.price", "Price", [prov, mod]() {
                       if (mod.empty()) return std::string("no agent yet");
                       const ModelPricing now = pricingFor(prov, mod);
                       if (now.kind == PriceKind::Free) return std::string("free");
                       if (!now.known) return std::string("not known, counts as $0");
                       return formatUsd(now.inputPerM) + " in, " + formatUsd(now.outputPerM) + " out";
                   })
            .desc("Per million tokens" + (mod.empty() ? std::string() : ", for " + prov + "/" + mod));
        const ModelPricing was = pricingFor(prov, mod);
        const auto row = [&](const char* key, const char* label, double v, double UserPrice::*field, const char* desc) {
            p.add_float("MODEL", key, label, 0.0, 500.0, 0.05, v, 3)
                .unit("usd")
                .coarse(1.0)
                .desc(desc)
                .on_change([prov, mod, field](const inkcell::YamlValue& nv) {
                    if (mod.empty()) return;
                    const ModelPricing now = pricingFor(prov, mod);
                    UserPrice set{now.inputPerM, now.outputPerM, now.cachedPerM};
                    // Never given a cached price: it goes along with the input price.
                    if (field == &UserPrice::input && (!now.known || set.cached == set.input)) set.cached = nv.as_float();
                    set.*field = nv.as_float();
                    PriceBook::instance().set(prov, mod, set);
                });
        };
        row("model.price_in", "Price, Input", was.inputPerM, &UserPrice::input, "Dollars per million tokens the model reads. Kept in ~/.config/leviathan/prices");
        row("model.price_out", "Price, Output", was.outputPerM, &UserPrice::output, "Dollars per million tokens it writes. Input and output at 0 forget your price");
        row("model.price_cached", "Price, Cached", was.cachedPerM, &UserPrice::cached, "Dollars per million tokens it reads from its cache");
        p.add_float("MODEL", "engine.retry_patience", "Patience", 0.0, 600.0, 5.0, retryPatienceSec().load(), 0)
            .unit("s")
            .coarse(30.0)
            .desc("How long one request waits in all for a limited provider when no other engine is left. With a fallback at most 45 s")
            .on_change([](const inkcell::YamlValue& v) {
                const int sec = static_cast<int>(v.as_float() + .5);
                retryPatienceSec() = sec;
                writeEngineConfigKey("retry_patience", std::to_string(sec));
            });
    }

    // Live model-generation knobs (agent setters; manifest/config owns
    // durable values — same as /thinking /max-tokens /temperature).
    p.add_enum("MODEL", "model.thinking", "Thinking",
               {"off", "minimal", "low", "medium", "high"}, [&m]() {
                   if (!m.rootAgent || m.rootAgent->config().thinkingLevel.empty())
                       return std::string("off");
                   return m.rootAgent->config().thinkingLevel;
               }())
        .desc("How much the model may think. Until the agent restarts")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (m.rootAgent) m.rootAgent->setThinkingLevel(v.as_string());
        });
    p.add_enum("MODEL", "model.max_tokens", "Longest Answer",
               {"provider default", "4096", "8192", "16384", "32768", "65536", "131072"},
               [&m]() {
                   if (!m.rootAgent || m.rootAgent->config().maxTokens <= 0)
                       return std::string("provider default");
                   return std::to_string(m.rootAgent->config().maxTokens);
               }())
        .desc("In tokens. Until the agent restarts")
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
        .desc("Lower is steadier, higher is looser. Until the agent restarts")
        .on_change([&m](const inkcell::YamlValue& v) {
            if (!m.rootAgent) return;
            try { m.rootAgent->setTemperature(std::stod(v.as_string())); } catch (...) {}
        });
    // ════════════════════════════════════════════════════════ SESSION ══
    p.add_path("SESSION", "session.cwd", "Folder", m.sessionCwd)
        .bind(&m.sessionCwd)
        .desc("Where new sessions work. Empty is the folder leviathan started in")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.sessionCwd = v.as_string();
            save(v);
        });
    p.add_bool("SESSION", "session.remember_cwd", "Remember It", m.rememberLastCwd)
        .bind(&m.rememberLastCwd)
        .desc("Start in the same folder next time")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.rememberLastCwd = v.as_bool();
            save(v);
        });
    p.add_enum("SESSION", "session.scope", "Show",
               {"Project", "Global"},
               m.globalSessions ? "Global" : "Project")
        .desc("Sessions of this project, or of every project")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.globalSessions = v.as_string() == "Global";
            m.dashboard.refreshSessions(session::SessionManager(), m.globalSessions);
            save(v);
        });
    p.add_bool("SESSION", "session.warn_shared_files", "Shared Files", m.warnSharedFiles)
        .desc("Say so when two running sessions change files in the same folder")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.warnSharedFiles = v.as_bool();
            save(v);
        });
    p.add_bool("SESSION", "session.sub_agents", "Sub-Agents",
               m.dashboard.showSubSessions)
        .bind(&m.dashboard.showSubSessions)
        .desc("Nest their sessions under the one that started them")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.dashboard.showSubSessions = v.as_bool();
            m.dashboard.refreshSessions(session::SessionManager(), m.globalSessions);
            save(v);
        });
    p.add_bool("SESSION", "session.manifest_tree", "As A Tree",
               m.dashboard.manifestTree)
        .bind(&m.dashboard.manifestTree)
        .desc("Show what belongs to what on the Manifests page")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.dashboard.manifestTree = v.as_bool();
            save(v);
        });
    p.add_path("SESSION", "session.default_agent", "Default Agent", m.defaultAgentName)
        .bind(&m.defaultAgentName)
        .desc("The agent that starts when none is named")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.defaultAgentName = v.as_string();
            save(v);
        });
    p.add_enum("SESSION", "session.start_page", "Start Page",
               {"Home", "Sessions", "Manifests"},
               m.startSectionPref == 1   ? std::string("Sessions")
               : m.startSectionPref == 2 ? std::string("Manifests")
                                         : std::string("Home"))
        .desc("The page leviathan opens on")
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
    p.add_enum("OVERLAYS", "overlay.help_style", "Key Sheet",
               {"Classic", "Floating", "Fullscreen"},
               uiPrefShadow().helpStyle == 0 ? std::string("Classic")
               : uiPrefShadow().helpStyle == 2 ? std::string("Fullscreen")
                                               : std::string("Floating"))
        .desc("How the ? sheet sits on the page")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().helpStyle = s == "Classic" ? 0
                                        : s == "Fullscreen" ? 2 : 1;
            persistUiPrefs();  // shadow-only pref: plain save
        });
    p.add_enum("OVERLAYS", "overlay.anim", "Opening A Sheet",
               {"Off", "Fast", "Normal", "Slow"},
               uiPrefShadow().overlayAnimMs <= 0 ? std::string("Off")
               : uiPrefShadow().overlayAnimMs <= 150 ? std::string("Fast")
               : uiPrefShadow().overlayAnimMs <= 450 ? std::string("Normal")
                                                     : std::string("Slow"))
        .desc("How long the key sheet and other cards take to open")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            uiPrefShadow().overlayAnimMs = s == "Off" ? 0
                                            : s == "Fast" ? 120
                                            : s == "Slow" ? 600 : 300;
            persistUiPrefs();
        });
    p.add_enum("OVERLAYS", "overlay.bg_dim", "Behind It",
               {"Solid", "Dim", "Dimmer"},
               uiPrefShadow().overlayBgDim == 1 ? std::string("Dim")
               : uiPrefShadow().overlayBgDim == 2 ? std::string("Dimmer")
                                                  : std::string("Solid"))
        .desc("How far the page steps back behind a sheet")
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
    p.add_enum("STYLE", "style.page", "Page", {"New", "Classic"}, std::string(uiPrefShadow().settingsClassic ? "Classic" : "New"))
        .desc("New: this one. Classic: the page from before, with its five layouts")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().settingsClassic = v.as_string() == "Classic";
            persistUiPrefs();
        });
    p.add_enum("STYLE", "style.settings_layout", "Layout",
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
    p.add_enum("STYLE", "style.settings_toggle", "Switches",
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
    p.add_enum("STYLE", "style.settings_cycle", "Arrows",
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
    p.add_enum("STYLE", "style.settings_highlight", "Selected Row",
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
    p.add_bool("STYLE", "style.show_yaml", "Names In The File", uiPrefShadow().settingsShowYaml)
        .desc("Show what each setting is called in ui.json")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().settingsShowYaml = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("STYLE", "style.show_defaults", "Mark Changes", uiPrefShadow().settingsShowDefaults)
        .desc("A dot on what differs from a fresh install")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().settingsShowDefaults = v.as_bool();
            persistUiPrefs();
        });
    p.add_bool("STYLE", "style.show_inspector", "About The Row", uiPrefShadow().settingsShowInspector)
        .desc("What the selected setting does, with a preview where there is room")
        .on_change([](const inkcell::YamlValue& v) {
            uiPrefShadow().settingsShowInspector = v.as_bool();
            persistUiPrefs();
        });

    // ════════════════════════════════════════════════════════════ DEV ══
    p.add_bool("DEV", "dev.mode", "Dev Mode", m.uiDevMode)
        .bind(&m.uiDevMode)
        .desc("Frame times in the title bar, debug commands in the command list")
        .on_change([&m, save](const inkcell::YamlValue& v) {
            m.uiDevMode = v.as_bool();
            save(v);
        });
    p.add_path("DEV", "dev.frame_log", "Frame Log", m.devFrameLogPath)
        .bind(&m.devFrameLogPath)
        .desc("A file that gets a line for every frame. Empty is off")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            if (s.empty())
                ::unsetenv("LEVIATHAN_FRAME_LOG");
            else
                ::setenv("LEVIATHAN_FRAME_LOG", s.c_str(), 1);
        });
    p.add_path("DEV", "dev.key_log", "Key Log", m.devKeyLogPath)
        .bind(&m.devKeyLogPath)
        .desc("A file that gets every key. Empty is off")
        .on_change([](const inkcell::YamlValue& v) {
            const std::string s = v.as_string();
            if (s.empty())
                ::unsetenv("LEVIATHAN_KEYLOG");
            else
                ::setenv("LEVIATHAN_KEYLOG", s.c_str(), 1);
        });
    p.add_info("DEV", "dev.fps", "Frames", [&m]() {
                   char buf[48];
                   std::snprintf(buf, sizeof(buf), "%.1f fps · %d ms",
                                 static_cast<double>(m.devFps), m.devFrameMs);
                   return std::string(buf);
               })
        .desc("Drawn per second, and how long one takes");
    p.add_info("DEV", "dev.sub_agents", "Sub-Agents", [&m]() {
                   return m.rootAgent
                              ? std::to_string(m.rootAgent->subAgentNames().size())
                              : std::string("0");
               })
        .desc("Brought in by the running manifest");
    p.add_info("DEV", "dev.build", "Build", []() {
                   std::string b = "v3.1.0";
#ifdef LEVIATHAN_BUILD_STAMP
                   b += " · b" LEVIATHAN_BUILD_STAMP;
#endif
                   return b;
               })
        .desc("The commit this was built from");
    p.add_info("DEV", "dev.prefs_path", "Look And Behaviour", [] { return uiPrefsPath(); })
        .desc("The file these settings are kept in");
    p.add_info("DEV", "dev.config_path", "Engine", [] { return engineConfigPath(); })
        .desc("The file the Model section writes");
    p.add_info("DEV", "dev.tools", "Tools", [&m]() {
                   return std::to_string(
                       m.rootAgent ? m.rootAgent->toolNames().size() : 0);
               })
        .desc("Brought in by the running manifest");

    // ═══════════════════════════════════════════════════════ ACTIONS ══
    P* pp = &p;
    p.add_action("ACTIONS", "action.save", "Save Now", "Save",
                 [save0]() {
                     save0();
                 })
        .desc("Every change is saved as you make it. This writes the file again");
    p.add_action("ACTIONS", "action.reload", "Read Again", "Reload",
                 [&m]() {
                     m.dashboard.refreshAll(m.globalSessions);
                     m.dashboard.flashNotice("manifests + sessions reloaded");
                 })
        .desc("Manifests and sessions, from disk");
    p.add_action("ACTIONS", "action.revert", "Undo This Run", "Revert",
                 [pp, &m]() {
                     pp->reset_all_to_defaults();  // defaults = launch snapshot
                     persistUiPrefs(m);
                     m.dashboard.flashNotice("settings reverted to launch values");
                 })
        .confirm(true)
        .desc("Every value back to what it was when leviathan started");
    if constexpr (std::is_same_v<P, settings::Page>)
        p.add_action("ACTIONS", "action.defaults", "Reset All", "Reset", [pp, &m]() {
             pp->factory();
             persistUiPrefs(m);
             m.dashboard.flashNotice("look and behaviour reset, engine and folders kept");
         })
            .confirm(true)
            .desc("Every look and behaviour back to what leviathan ships with. Engine, folders and the running agent stay as they are");
}

// What leviathan ships with: the same rows, declared on state nobody touched.
inline settings::Page freshSettings() {
    const UiPrefState kept = uiPrefShadow();
    const auto variant = theme::activeVariant;
    const bool field = gfx::fieldEnabled();
    const int shader = gfx::activeFieldIndex(), alpha = gfx::fieldOverlayAlphaPct(), level = motion::level();
    uiPrefShadow() = UiPrefState{};
    theme::activeVariant = theme::Variant::Graphite;
    gfx::fieldEnabledFlag() = true;
    gfx::activeFieldIndex() = 0;
    gfx::fieldOverlayAlphaPctFlag() = 100 - UiPrefState{}.seeThroughPct;
    motion::levelFlag() = UiPrefState{}.motionLevel;
    settings::Page p;
    {
        ShellModel clean;
        applyUiPrefsToModel(clean);
        declareSettings(p, clean);
    }
    uiPrefShadow() = kept;
    gfx::setFieldResolution(kept.fieldResolution);
    gfx::setFieldStatic(kept.fieldMotion == 1);
    gfx::setFieldBucketMs(kept.fieldIntervalMs);
    gfx::setFieldIntensityPct(kept.fieldIntensityPct);
    gfx::setFieldSpeedPermille(kept.fieldSpeedPermille);
    chat::setPromptHistoryScope(kept.promptHistoryScope);
    theme::activeVariant = variant;
    gfx::fieldEnabledFlag() = field;
    gfx::activeFieldIndex() = shader;
    gfx::fieldOverlayAlphaPctFlag() = alpha;
    motion::levelFlag() = level;
    return p;
}

// Ready to draw or to take a key. T, b, H and the slash commands change values
// behind the page's back, so it reads them again each time it is opened.
inline void openSettings(ShellModel& m) {
    if (m.settingsPageReady) return;
    if (m.settingsPage.items().empty()) {
        declareSettings(m.settingsPage, m);  // in place: rows keep a pointer to their page
        m.settingsPage.arrange();
        m.settingsPage.defaultsFrom(freshSettings());
    } else {
        settings::Page now;
        declareSettings(now, m);
        m.settingsPage.readFrom(now);
    }
    if (uiPrefShadow().settingsClassic && !m.settingsClassicReady) {
        m.settingsClassicReady = true;
        m.settingsClassicPage = inkcell::widgets::SettingsPage();
        declareSettings(m.settingsClassicPage, m);
    }
    m.settingsPageReady = true;
}

}  // namespace leviathan::ui::model
