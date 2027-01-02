#pragma once
// Persist hub/chat UI prefs.
// Path: $XDG_CONFIG_HOME/leviathan/ui.json  or  ~/.config/leviathan/ui.json

#include <cstdlib>
#include <initializer_list>
#include <map>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "src/ui/chat/chat_blocks.hpp"
#include "src/ui/chat/chat_footer.hpp"
#include "src/ui/chat/prompt_history.hpp"
#include "src/ui/gfx/field_raster.hpp"
#include "src/ui/model/card_actions.hpp"
#include "src/ui/model/timeline_codec.hpp"
#include "src/ui/theme/leviathan_theme.hpp"
#include "src/ui/theme/fx.hpp"
#include "src/ui/theme/motion.hpp"

namespace leviathan::ui {

// Chat-side prefs live on ShellModel — keep a shadow copy so load works
// before the model exists, then apply.
// Camera snapshot for one workflow manifest (see UiPrefState::wfCams).
struct WfCamPref {
    std::string path;
    int zoomX100 = 100;  // zoom * 100
    int x = 0;
    int y = 0;
    int focus = 0;
};

// One number for how much of the background comes through, and for how light
// quiet text has to be to stay readable on it.
inline void setSeeThrough(int pct) {
    pct = std::max(0, std::min(100, pct));
    gfx::setFieldOverlayAlphaPct(100 - pct);
    theme::airFlag() = std::max(0.f, static_cast<float>(pct - 20) / 80.f);
}

inline constexpr const char* kFxKeys[] = {"fx_ripples", "fx_fresh_text", "fx_decoding", "fx_gliding_bar", "fx_smooth_scroll", "fx_fading_pages"};

struct UiPrefState {
    bool showThoughts = true;
    // Default OFF — short cards opt-in (Settings · SHORT CARDS).
    bool calmBlocks = true;      // tool cards in grey, colour for speakers and failures
    bool foldTurns = true;       // finished turns in one line each
    bool truncateBodies = true;  // what a first start has always shown
    bool showRaw = false;
    // Action/result body paint: "json" | "yaml" | "raw"
    std::string inputBodyFmt = "json";
    std::string outputBodyFmt = "json";
    // 0=live 1=session 2=engine
    int chatFooterPane = 0;
    int footerStyle = 0;
    bool footerDetails = false;
    bool footerOthers = true;
    bool warnSharedFiles = true;
    int footerDensity = 0;  // 0 auto · 1 compact · 2 expanded
    int markdownBackend = 0;  // 0 legacy · 1 md4c · 2 plain
    int streamingMode = 1;    // 0 classic · 1 progressive streaming (default)
    int chatBodyMode = 0;  // 0 stream 1 outline 2 inspector 3 agent
    // Chat-side field underlay. Inherits shared gfx::activeFieldIndex; this
    // is the on/off gate for the chat surface specifically.
    bool chatFieldEnabled = true;
    // Field quality/motion (Settings · LOOK). Applied to gfx globals on load.
    int fieldResolution = 0;      // 0 full · 1 half · 2 quarter
    int fieldMotion = 0;          // 0 animated · 1 static
    int fieldIntervalMs = 100;
    int fieldIntensityPct = 100;
    int fieldSpeedPermille = 1000;
    int seeThroughPct = 20;       // how much of the field shows through the page
    int motionLevel = 1;          // 0 off · 1 snappy · 2 fluid (theme/motion.hpp)
    bool effects[6] = {true, true, true, true, true, true};  // fx::Effect, in order (theme/fx.hpp)
    int routeAnimMs = 160;  // scene-switch entry animation (0 = off)
    // Stick transcript to live edge while the agent streams.
    bool autoFollowLive = true;
    // Hub chrome: zen hides the floating nav pill until nav keys are used.
    bool zenMode = false;
    int idleMinutes = 0;  // 0 = never
    bool showHeader = true;
    int startSection = -1;
    // Master switch — off removes the pill entirely (stage fills the bottom).
    bool navPillEnabled = true;
    int dockStyle = 0;  // 0 line · 1 boxed pill
    int homeStyle = 0;  // 0 Bridge · 1 Tape · 2 Quiet
    int homeLogo = 0;   // 0 big · 1 small · 2 off
    bool homeRepo = true, homeMachine = true, homeDays = true, homeAgents = true;  // panels in big windows
    // How long the pill stays visible after nav activity in zen mode (ms).
    // 0 = never auto-hide (always up while enabled).
    int navPillHideMs = 3000;
    // Default CWD applied on session create/resume. Empty = process startup CWD.
    // Inline edit via Settings · CWD (e to edit, ←→ to cycle HOME/process CWD).
    std::string sessionCwd;
    // When ON, the persisted sessionCwd is honored at app launch (the process
    // chdirs to it before the hub renders). When OFF (default), the launch
    // dir is used regardless of what was persisted — the CWD setting is
    // treated as a per-session hint, not a sticky cross-launch state.
    bool rememberLastCwd = false;
    // When ON, CWD change skips killing the live session. When OFF
    // (default), CWD change tears down the live session and its file.
    // When OFF (default), the Sessions page / resume lists only sessions
    // minted under the current CWD (per-project view). When ON, all
    // sessions across projects are shown (recent-select + resume).
    bool globalSessions = false;
    // Operator dev mode (Settings toggle). Gates debug slash commands
    // (/export-dump, /dump-prompt, /prompts) and does not require agent.yml
    // runtime.dev_mode or LEVIATHAN_DEV_MODE env.
    bool uiDevMode = false;
    // Per-workflow canvas camera memory (bounded, most-recent-first). Lets the
    // Workflow page reopen at the zoom/pan you left it at — no more resetting
    // to the overview every time you jump in and out.
    std::vector<WfCamPref> wfCams;
    // Sessions page memory, so reopening the app lands where you left it.
    // Keyed by id (ordering is live-first and shifts between launches).
    std::string cursorSessionId;
    std::string sessionFilter;
    std::vector<std::string> favoriteSessionIds;  // starred sessions (pinned first)
    bool showSubSessions = true;
    bool manifestTree = true;
    std::string manifestFilter;       // Manifests page kind filter (persisted)
    std::string manifestTagFilter;    // Manifests page tag/category filter
    std::string manifestSelectedPath; // Manifests selection restored by path
    // ── Overlay prefs (Settings · OVERLAYS) ─────────────────────────────
    // Stored now, consumed by the overlay renderers as their wiring lands
    // (help card style / entrance anim / backdrop dim). Kept in the shadow
    // so they round-trip ui.json regardless of the model surface.
    int helpStyle = 1;        // 0 classic · 1 floating · 2 fullscreen
    int overlayAnimMs = 300;  // 0 = off (no entrance animation)
    int overlayBgDim = 0;     // 0 solid · 1 dim · 2 dimmer (backdrop behind cards)
    // Chat content padding around transcript/prompt/footer (field remains full-bleed).
    int chatPadX = 0;         // 0..4 cells each side
    int chatPadY = 0;         // 0..3 cells top/bottom
    // Prompt history persistence scope: 0 per-CWD · 1 global.
    int promptHistoryScope = 0;
    // Settings page presentation styles (Settings · STYLE) — applied every
    // draw via SettingsPage::style_mut().
    bool settingsClassic = false;  // inkcell's own page instead of ui/settings
    int settingsLayout = 0;   // 0 Auto · 1 Sidebar · 2 Stacked · 3 Compact · 4 Arcade
    int settingsToggle = 0;   // 0 Dot · 1 Pill · 2 Switch
    int settingsCycle = 0;    // 0 Chevrons · 1 Angle · 2 Triangles · 3 Brackets
    int settingsHighlight = 0; // 0 Rail+Fill · 1 RailOnly · 2 Minimal
    bool settingsShowYaml = true;
    bool settingsShowDefaults = true;
    bool settingsShowInspector = true;
    // ── Command palette (Ctrl-P) customization ──────────────────────────
    int paletteWidthPct = 57;   // 40..90% of page width
    int paletteHeightPct = 60;  // 35..85% of page height
    int paletteMaxRows = 16;    // 6..30 visible item rows (0 = auto/no cap)
    int paletteDensity = 0;     // 0 comfortable · 1 compact
    int paletteMatchMode = 0;   // 0 fuzzy · 1 prefix · 2 substring
    bool paletteShowGroups = true;
    bool paletteShowKeys = true;
    bool paletteShowHints = true;
    bool paletteShowDetail = true;
    bool paletteShowHistory = true;
    bool paletteAnimate = true;
    bool paletteHighlight = true;     // highlight matched chars in labels
    bool paletteCaseSensitive = false;
    int paletteBackdrop = 0;          // 0 plasma · 1 dark · 2 minimal
    std::map<std::string, std::string> cardChoices;  // Settings > CARDS, only what he changed
    int cardClick = 0;
    std::string paletteGroup;         // "" = all; NAV/ACTION/CHAT/PROMPT/SLASH/SYSTEM
};

// Expand ~ to $HOME on the given path. Empty / already-absolute / no-~
// returned unchanged. Invalid $HOME → path returned unchanged.
inline std::string expandHome(const std::string& path) {
    if (path.empty() || path[0] != '~') return path;
    const char* home = std::getenv("HOME");
    if (!home || !home[0]) return path;
    if (path.size() == 1) return std::string(home);
    if (path[1] == '/') return std::string(home) + path.substr(1);
    return path;
}

// Launch-time CWD policy. Reads shadow prefs (already loaded), normalizes the
// model's sessionCwd, and chdirs the process if rememberLastCwd is on.
// Called once after applyUiPrefsToModel in the boot sequence.
inline UiPrefState& uiPrefShadow();  // forward decl (defined below)
template <typename Model>
inline void applyLaunchCwd(Model& model) {
    const auto& s = uiPrefShadow();
    if (s.rememberLastCwd && !model.sessionCwd.empty()) {
        std::string target = expandHome(model.sessionCwd);
        if (!target.empty() && ::chdir(target.c_str()) == 0) {
            char buf[1024] = {0};
            if (::getcwd(buf, sizeof(buf) - 1)) {
                // Re-resolve in case chdir normalized a relative path.
                model.sessionCwd = buf;
            }
        }
    } else {
        // rememberLastCwd off: drop the persisted value so the Settings row
        // and Main/Sessions pages match the live process CWD (launch dir).
        model.sessionCwd.clear();
    }
}

inline UiPrefState& uiPrefShadow() {
    // Heap-allocated on purpose: its destructor is never invoked at process
    // exit, so the atexit prefs flush (which reads this live, incl. the
    // wfCams vector) never touches already-destroyed members.
    static UiPrefState* s = new UiPrefState();
    return *s;
}

// Remember a workflow camera in the in-memory table (cheap; called per draw).
inline void wfCamRemember(const std::string& path, float zoom, float x, float y, int focus) {
    if (path.empty()) return;
    auto& v = uiPrefShadow().wfCams;
    auto it = std::find_if(v.begin(), v.end(),
                           [&](const WfCamPref& c) { return c.path == path; });
    WfCamPref c;
    c.path = path;
    c.zoomX100 = static_cast<int>(zoom * 100.f + 0.5f);
    c.x = static_cast<int>(x);
    c.y = static_cast<int>(y);
    c.focus = focus;
    if (it != v.end()) {
        *it = c;
        std::rotate(v.begin(), it, it + 1);  // most-recent-first
    } else {
        v.insert(v.begin(), c);
        if (v.size() > 16) v.resize(16);
    }
}

// Look up a remembered camera for a workflow path (nullptr if never visited).
inline const WfCamPref* wfCamFind(const std::string& path) {
    if (path.empty()) return nullptr;
    for (const auto& c : uiPrefShadow().wfCams)
        if (c.path == path) return &c;
    return nullptr;
}

inline std::string uiPrefsPath() {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0])
        return std::string(xdg) + "/leviathan/ui.json";
    const char* home = std::getenv("HOME");
    if (home && home[0]) return std::string(home) + "/.config/leviathan/ui.json";
    return "/tmp/leviathan-ui.json";
}

inline void ensureParentDir(const std::string& path) {
    auto slash = path.find_last_of('/');
    if (slash == std::string::npos || slash == 0) return;
    std::string dir = path.substr(0, slash);
    std::string acc;
    for (size_t i = 0; i < dir.size(); ++i) {
        char c = dir[i];
        acc.push_back(c);
        if (c == '/' && acc.size() > 1) ::mkdir(acc.c_str(), 0755);
    }
    if (!acc.empty() && acc.back() != '/') ::mkdir(acc.c_str(), 0755);
}

inline std::string jsonGetString(const std::string& body, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    size_t k = body.find(pat);
    if (k == std::string::npos) return {};
    size_t colon = body.find(':', k + pat.size());
    if (colon == std::string::npos) return {};
    size_t q1 = body.find('"', colon + 1);
    if (q1 == std::string::npos) return {};
    size_t q2 = body.find('"', q1 + 1);
    if (q2 == std::string::npos) return {};
    return body.substr(q1 + 1, q2 - q1 - 1);
}

inline bool jsonGetBool(const std::string& body, const std::string& key, bool fallback) {
    std::string pat = "\"" + key + "\"";
    size_t k = body.find(pat);
    if (k == std::string::npos) return fallback;
    size_t colon = body.find(':', k + pat.size());
    if (colon == std::string::npos) return fallback;
    size_t t = body.find_first_not_of(" \t\r\n", colon + 1);
    if (t == std::string::npos) return fallback;
    if (body.compare(t, 4, "true") == 0) return true;
    if (body.compare(t, 5, "false") == 0) return false;
    return fallback;
}

inline int jsonGetInt(const std::string& body, const std::string& key, int fallback) {
    std::string pat = "\"" + key + "\"";
    size_t k = body.find(pat);
    if (k == std::string::npos) return fallback;
    size_t colon = body.find(':', k + pat.size());
    if (colon == std::string::npos) return fallback;
    size_t t = body.find_first_not_of(" \t\r\n", colon + 1);
    if (t == std::string::npos) return fallback;
    try {
        size_t end = 0;
        int v = std::stoi(body.substr(t), &end);
        (void)end;
        return v;
    } catch (...) {
        return fallback;
    }
}

inline void saveUiPrefs();  // fwd (defined below)
inline std::string& cachedUiThemeName();
inline std::string& cachedUiShaderId();
inline std::string serializeUiPrefs(const std::string&, const std::string&);
inline void writeUiPrefsFile(const std::string&);

// Flush UI prefs on process exit (normal return or SIGINT) so the workflow
// camera memory survives. Registered once per process, idemPOTENT.
inline void installUiPrefsFlush() {
    static std::once_flag once;
    std::call_once(once, []() {
        // At exit the gfx/anim statics may already be torn down, so build from
        // the cached names + the (heap, never-destroyed) prefs shadow only.
        std::atexit([]() {
            writeUiPrefsFile(serializeUiPrefs(cachedUiThemeName(), cachedUiShaderId()));
        });
    });
}

inline void loadUiPrefs() {
    installUiPrefsFlush();  // ensure prefs (incl. workflow cams) flush on exit
    std::ifstream in(uiPrefsPath());
    if (!in) return;
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string body = ss.str();
    if (body.empty()) return;

    std::string th = jsonGetString(body, "theme");
    if (th == "neon") theme::set(theme::Variant::Neon);
    else if (th == "graphite") theme::set(theme::Variant::Graphite);

    gfx::setFieldEnabled(jsonGetBool(body, "shader_enabled", true));
    std::string sh = jsonGetString(body, "shader");
    if (!sh.empty()) {
        const auto& all = gfx::fieldShaders();
        for (int i = 0; i < static_cast<int>(all.size()); ++i) {
            if (sh == all[static_cast<size_t>(i)].id) {
                gfx::setFieldIndex(i);
                break;
            }
        }
    }

    auto& shad = uiPrefShadow();
    shad.showThoughts = jsonGetBool(body, "show_thoughts", true);
    chat::calmBlocks() = shad.calmBlocks = jsonGetBool(body, "calm_blocks", true);
    shad.foldTurns = jsonGetBool(body, "fold_turns", true);
    shad.truncateBodies = jsonGetBool(body, "truncate_bodies", true);
    shad.showRaw = jsonGetBool(body, "show_raw", false);
    shad.cardClick = std::max(0, std::min(2, jsonGetInt(body, "card_click", 0)));
    for (const auto& t : cards::types()) {
        const std::string id = jsonGetString(body, std::string("card_") + t.id);
        if (std::find(t.choices.begin(), t.choices.end(), id) != t.choices.end()) shad.cardChoices[t.id] = id;
    }
    {
        std::string in = jsonGetString(body, "input_body_fmt");
        if (in.empty()) in = jsonGetString(body, "action_body_mode");
        if (!in.empty()) shad.inputBodyFmt = in;
        std::string out = jsonGetString(body, "output_body_fmt");
        if (!out.empty()) shad.outputBodyFmt = out;
        shad.chatFooterPane = jsonGetInt(body, "chat_footer_pane", 0);
        shad.footerStyle = std::max(0, std::min(1, jsonGetInt(body, "footer_style", 0)));
        shad.footerDetails = jsonGetInt(body, "footer_details", 0) != 0;
        shad.footerOthers = jsonGetBool(body, "footer_others", true);
        shad.warnSharedFiles = jsonGetBool(body, "warn_shared_files", true);
        shad.footerDensity = std::max(0, std::min(2, jsonGetInt(body, "footer_density", 0)));
    shad.markdownBackend = std::max(0, std::min(2, jsonGetInt(body, "markdown_backend", 0)));
        shad.streamingMode = std::max(0, std::min(1, jsonGetInt(body, "streaming_mode", 1)));
        shad.chatBodyMode = jsonGetInt(body, "chat_body_mode", 0);
    }
    shad.chatFieldEnabled = jsonGetBool(body, "chat_field_enabled", true);
    shad.fieldResolution = std::max(0, std::min(2, jsonGetInt(body, "field_resolution", 0)));
    shad.fieldMotion = std::max(0, std::min(1, jsonGetInt(body, "field_motion", 0)));
    // LOOK field knobs are enum-backed in Settings. Old/out-of-enum values
    // (0% intensity, 16ms interval, 100 permille speed) displayed as the
    // nearest label while applying the raw number — an enabled field that
    // painted black-on-black and felt broken. Snap into the real enum domain
    // on load so state and display agree; legacy minima restore to defaults.
    auto snapEnum = [](int raw, std::initializer_list<int> vals) {
        int best = *vals.begin();
        int bestD = std::abs(raw - best);
        for (int v : vals) {
            int d = std::abs(raw - v);
            if (d < bestD) { best = v; bestD = d; }
        }
        return best;
    };
    {
        int iv = jsonGetInt(body, "field_interval_ms", 100);
        if (iv < 100) iv = 100;  // legacy sub-100ms values were invalid
        shad.fieldIntervalMs = snapEnum(iv, {100, 250, 500, 1000});
        int inten = jsonGetInt(body, "field_intensity_pct", 100);
        if (inten <= 0) inten = 100;       // legacy 0 = invisible-by-accident
        else if (inten > 200) inten = 200;
        shad.fieldIntensityPct = snapEnum(inten, {50, 75, 100, 150, 200});
        int sp = jsonGetInt(body, "field_speed_permille", 1000);
        if (sp < 500) sp = 1000;           // legacy sub-0.5x values were invalid
        else if (sp > 2000) sp = 2000;
        shad.fieldSpeedPermille = snapEnum(sp, {500, 1000, 1500, 2000});
    }
    shad.routeAnimMs = std::max(0, std::min(1000, jsonGetInt(body, "route_anim_ms", 160)));
    shad.autoFollowLive = jsonGetBool(body, "auto_follow_live", true);
    shad.zenMode = jsonGetBool(body, "zen_mode", false);
    shad.idleMinutes = std::max(0, std::min(120, jsonGetInt(body, "idle_minutes", 0)));
    shad.showHeader = jsonGetBool(body, "show_header", true);
    shad.startSection = jsonGetInt(body, "start_section", -1);
    shad.navPillEnabled = jsonGetBool(body, "nav_pill_enabled", true);
    shad.dockStyle = std::max(0, std::min(1, jsonGetInt(body, "dock_style", 0)));
    shad.homeLogo = std::max(0, std::min(2, jsonGetInt(body, "home_logo", 0)));
    shad.homeRepo = jsonGetBool(body, "home_repo", true);
    shad.homeMachine = jsonGetBool(body, "home_machine", true);
    shad.homeDays = jsonGetBool(body, "home_days", true);
    shad.homeAgents = jsonGetBool(body, "home_agents", true);
    shad.homeStyle = std::max(0, std::min(2, jsonGetInt(body, "home_style", 0)));
    shad.navPillHideMs = jsonGetInt(body, "nav_pill_hide_ms", 3000);
    // Clamp known carousel values.
    if (shad.navPillHideMs < 0) shad.navPillHideMs = 0;
    if (shad.navPillHideMs > 60000) shad.navPillHideMs = 60000;
    shad.sessionCwd = jsonGetString(body, "session_cwd");
    shad.rememberLastCwd = jsonGetBool(body, "remember_last_cwd", false);
    shad.globalSessions = jsonGetBool(body, "global_sessions", false);
    shad.uiDevMode = jsonGetBool(body, "ui_dev_mode", false);
    shad.paletteWidthPct = std::max(40, std::min(90, jsonGetInt(body, "palette_width_pct", 57)));
    shad.paletteHeightPct = std::max(35, std::min(85, jsonGetInt(body, "palette_height_pct", 60)));
    shad.paletteMaxRows = std::max(0, std::min(30, jsonGetInt(body, "palette_max_rows", 16)));
    shad.paletteDensity = std::max(0, std::min(1, jsonGetInt(body, "palette_density", 0)));
    shad.paletteMatchMode = std::max(0, std::min(2, jsonGetInt(body, "palette_match_mode", 0)));
    shad.paletteShowGroups = jsonGetBool(body, "palette_show_groups", true);
    shad.paletteShowKeys = jsonGetBool(body, "palette_show_keys", true);
    shad.paletteShowHints = jsonGetBool(body, "palette_show_hints", true);
    shad.paletteShowDetail = jsonGetBool(body, "palette_show_detail", true);
    shad.paletteShowHistory = jsonGetBool(body, "palette_show_history", true);
    shad.paletteAnimate = jsonGetBool(body, "palette_animate", true);
    shad.paletteHighlight = jsonGetBool(body, "palette_highlight", true);
    shad.paletteCaseSensitive = jsonGetBool(body, "palette_case_sensitive", false);
    shad.paletteBackdrop = std::max(0, std::min(2, jsonGetInt(body, "palette_backdrop", 0)));
    shad.paletteGroup = jsonGetString(body, "palette_group");
    if (shad.paletteGroup != "NAV" && shad.paletteGroup != "ACTION" &&
        shad.paletteGroup != "CHAT" && shad.paletteGroup != "PROMPT" &&
        shad.paletteGroup != "SLASH" && shad.paletteGroup != "SYSTEM")
        shad.paletteGroup.clear();
    shad.cursorSessionId = jsonGetString(body, "cursor_session_id");
    shad.sessionFilter = jsonGetString(body, "session_filter");
    shad.showSubSessions = jsonGetBool(body, "show_sub_sessions", true);
    shad.manifestTree = jsonGetBool(body, "manifest_tree", true);
    shad.manifestFilter = jsonGetString(body, "manifest_filter");
    shad.manifestTagFilter = jsonGetString(body, "manifest_tag_filter");
    shad.manifestSelectedPath = jsonGetString(body, "manifest_selected_path");
    shad.helpStyle = std::max(0, std::min(2, jsonGetInt(body, "help_style", 1)));
    shad.overlayAnimMs = std::max(0, std::min(2000, jsonGetInt(body, "overlay_anim_ms", 300)));
    shad.overlayBgDim = std::max(0, std::min(2, jsonGetInt(body, "overlay_bg_dim", 0)));
    shad.chatPadX = std::max(0, std::min(4, jsonGetInt(body, "chat_pad_x", 0)));
    shad.chatPadY = std::max(0, std::min(3, jsonGetInt(body, "chat_pad_y", 0)));
    shad.promptHistoryScope =
        jsonGetInt(body, "prompt_history_scope", 0) == 1 ? 1 : 0;
    chat::setPromptHistoryScope(shad.promptHistoryScope);
    shad.settingsClassic = jsonGetBool(body, "settings_classic", false);
    shad.seeThroughPct = std::max(0, std::min(100, jsonGetInt(body, "see_through_pct", 20)));
    setSeeThrough(shad.seeThroughPct);
    shad.motionLevel = std::max(0, std::min(2, jsonGetInt(body, "motion_level", 1)));
    motion::setLevel(shad.motionLevel);
    for (int i = 0; i < fx::EffectCount; ++i) fx::switches()[i] = shad.effects[i] = jsonGetBool(body, kFxKeys[i], true);
    shad.settingsLayout = std::max(0, std::min(4, jsonGetInt(body, "settings_layout", 0)));
    shad.settingsToggle = std::max(0, std::min(2, jsonGetInt(body, "settings_toggle_style", 0)));
    shad.settingsCycle = std::max(0, std::min(3, jsonGetInt(body, "settings_cycle_style", 0)));
    shad.settingsHighlight = std::max(0, std::min(2, jsonGetInt(body, "settings_highlight", 0)));
    shad.settingsShowYaml = jsonGetBool(body, "settings_show_yaml", true);
    shad.settingsShowDefaults = jsonGetBool(body, "settings_show_defaults", true);
    shad.settingsShowInspector = jsonGetBool(body, "settings_show_inspector", true);
    {
        shad.favoriteSessionIds.clear();
        std::string raw = jsonGetString(body, "favorite_sessions");
        size_t f0 = 0;
        while (f0 <= raw.size()) {
            size_t f1 = raw.find('\x1f', f0);
            if (f1 == std::string::npos) f1 = raw.size();
            std::string id = raw.substr(f0, f1 - f0);
            if (!id.empty()) shad.favoriteSessionIds.push_back(id);
            if (f1 == raw.size()) break;
            f0 = f1 + 1;
        }
    }
    // wf_cams: entries split by 0x1e, fields by 0x1f (control chars never
    // appear in manifest paths). path|zoomX100|x|y|focus.
    {
        shad.wfCams.clear();
        std::string raw = jsonGetString(body, "wf_cams");
        size_t e0 = 0;
        while (e0 <= raw.size()) {
            size_t e1 = raw.find('\x1e', e0);
            if (e1 == std::string::npos) e1 = raw.size();
            std::string entry = raw.substr(e0, e1 - e0);
            if (!entry.empty()) {
                size_t f0 = 0;
                std::vector<std::string> fields;
                while (f0 <= entry.size()) {
                    size_t f1 = entry.find('\x1f', f0);
                    if (f1 == std::string::npos) f1 = entry.size();
                    fields.push_back(entry.substr(f0, f1 - f0));
                    if (f1 == entry.size()) break;
                    f0 = f1 + 1;
                }
                if (fields.size() >= 5) {
                    try {
                        WfCamPref c;
                        c.path = fields[0];
                        c.zoomX100 = std::stoi(fields[1]);
                        c.x = std::stoi(fields[2]);
                        c.y = std::stoi(fields[3]);
                        c.focus = std::stoi(fields[4]);
                        if (shad.wfCams.size() < 16) shad.wfCams.push_back(c);
                    } catch (...) {}
                }
            }
            if (e1 == raw.size()) break;
            e0 = e1 + 1;
        }
    }
}

// Apply shadow → live model (call after model construct / load).
template <typename Model>
inline void applyUiPrefsToModel(Model& model) {
    const auto& s = uiPrefShadow();
    model.showThoughts = s.showThoughts;
    model.cardChoices = s.cardChoices;
    model.cardClick = s.cardClick;
    model.truncateBodies = s.truncateBodies;
    model.foldTurns = s.foldTurns;
    model.showRaw = s.showRaw;
    model.actionBodyMode = bodyRenderModeFromName(s.inputBodyFmt);
    model.resultBodyMode = bodyRenderModeFromName(s.outputBodyFmt);
    {
        int p = s.chatFooterPane;
        if (p < 0) p = 0;
        if (p > 2) p = 2;
        model.chatFooterPane = static_cast<chat::ChatFooterPane>(p);
    model.footerStyle = s.footerStyle;
    model.footerDetails = s.footerDetails;
    model.footerOthers = s.footerOthers;
    model.warnSharedFiles = s.warnSharedFiles;
    model.footerDensity = s.footerDensity;
    model.markdownBackend = s.markdownBackend;
    model.streamingMode = s.streamingMode;
    }
    {
        model.chatBodyMode = std::max(0, std::min(3, s.chatBodyMode));
    }
    model.chatFieldEnabled = s.chatFieldEnabled;
    model.fieldResolution = s.fieldResolution;
    model.fieldMotion = s.fieldMotion;
    model.fieldIntervalMs = s.fieldIntervalMs;
    model.fieldIntensityPct = s.fieldIntensityPct;
    model.fieldSpeedPermille = s.fieldSpeedPermille;
    gfx::setFieldResolution(s.fieldResolution);
    gfx::setFieldStatic(s.fieldMotion == 1);
    gfx::setFieldBucketMs(s.fieldIntervalMs);
    gfx::setFieldIntensityPct(s.fieldIntensityPct);
    gfx::setFieldSpeedPermille(s.fieldSpeedPermille);
    chat::setPromptHistoryScope(s.promptHistoryScope);
    model.routeAnimMs = s.routeAnimMs;
    model.autoFollowLive = s.autoFollowLive;
    model.zenMode = s.zenMode;
    model.idleMinutes = s.idleMinutes;
    model.headerVisible = s.showHeader;
    model.startSectionPref = s.startSection;
    model.navPillEnabled = s.navPillEnabled;
    model.dockStyle = s.dockStyle;
    model.dashboard.homeStyle = s.homeStyle;
    model.navPillHideMs = s.navPillHideMs;
    model.sessionCwd = s.sessionCwd;
    model.rememberLastCwd = s.rememberLastCwd;
    model.globalSessions = s.globalSessions;
    model.uiDevMode = s.uiDevMode;
    // Restore the Sessions page position and filter. The list is refreshed
    // after this runs, so resolve the remembered id here and let the first
    // refreshSessions() land on it.
    model.dashboard.pendingSessionCursorId = s.cursorSessionId;
    if (!s.sessionFilter.empty()) model.dashboard.searchQuery = s.sessionFilter;
    model.dashboard.showSubSessions = s.showSubSessions;
    model.dashboard.manifestTree = s.manifestTree;
    model.dashboard.manifestsFilterMemo = s.manifestFilter;
    model.dashboard.manifestsTagMemo = s.manifestTagFilter;
    model.dashboard.manifestsPathMemo = s.manifestSelectedPath;
    model.dashboard.manifestsMemoInit = true;
    model.dashboard.manifestFilter = s.manifestFilter;
    model.dashboard.tagFilter = s.manifestTagFilter;
    if (!s.manifestSelectedPath.empty())
        model.dashboard.pendingManifestPath = s.manifestSelectedPath;
    model.dashboard.favoriteSessionIds.insert(s.favoriteSessionIds.begin(), s.favoriteSessionIds.end());
}

template <typename Model>
inline void captureUiPrefsFromModel(const Model& model) {
    auto& s = uiPrefShadow();
    s.showThoughts = model.showThoughts;
    s.cardChoices = model.cardChoices;
    s.cardClick = model.cardClick;
    s.truncateBodies = model.truncateBodies;
    s.foldTurns = model.foldTurns;
    s.showRaw = model.showRaw;
    s.inputBodyFmt = bodyRenderModeName(model.actionBodyMode);
    s.outputBodyFmt = bodyRenderModeName(model.resultBodyMode);
    s.chatFooterPane = static_cast<int>(model.chatFooterPane);
    s.footerStyle = model.footerStyle;
    s.footerDetails = model.footerDetails;
    s.footerOthers = model.footerOthers;
    s.warnSharedFiles = model.warnSharedFiles;
    s.footerDensity = model.footerDensity;
    s.markdownBackend = model.markdownBackend;
    s.streamingMode = model.streamingMode;
    s.chatBodyMode = model.chatBodyMode;
    s.chatFieldEnabled = model.chatFieldEnabled;
    s.fieldResolution = model.fieldResolution;
    s.fieldMotion = model.fieldMotion;
    s.fieldIntervalMs = model.fieldIntervalMs;
    s.fieldIntensityPct = model.fieldIntensityPct;
    s.fieldSpeedPermille = model.fieldSpeedPermille;
    s.routeAnimMs = model.routeAnimMs;
    s.autoFollowLive = model.autoFollowLive;
    s.zenMode = model.zenMode;
    s.idleMinutes = model.idleMinutes;
    s.showHeader = model.headerVisible;
    s.startSection = model.startSectionPref;
    s.navPillEnabled = model.navPillEnabled;
    s.dockStyle = model.dockStyle;
    s.homeStyle = model.dashboard.homeStyle;
    s.navPillHideMs = model.navPillHideMs;
    s.sessionCwd = model.sessionCwd;
    s.rememberLastCwd = model.rememberLastCwd;
    s.globalSessions = model.globalSessions;
    s.uiDevMode = model.uiDevMode;
    // Remember where the operator was, by id. Guard the index: the list can
    // shrink between a keystroke and a save.
    {
        const auto& dash = model.dashboard;
        if (dash.sessionIndex >= 0 &&
            dash.sessionIndex < static_cast<int>(dash.sessions.size()))
            s.cursorSessionId = dash.sessions[static_cast<size_t>(dash.sessionIndex)].id;
        s.sessionFilter = dash.searchQuery;
        s.favoriteSessionIds.assign(dash.favoriteSessionIds.begin(), dash.favoriteSessionIds.end());
        s.showSubSessions = dash.showSubSessions;
        s.manifestTree = dash.manifestTree;
        if (dash.isManifestsSection()) {
            s.manifestFilter = dash.manifestFilter;
            s.manifestTagFilter = dash.tagFilter;
            if (const auto* sm = dash.selectedManifest())
                s.manifestSelectedPath = sm->path;
        } else if (dash.manifestsMemoInit) {
            s.manifestFilter = dash.manifestsFilterMemo;
            s.manifestTagFilter = dash.manifestsTagMemo;
            s.manifestSelectedPath = dash.manifestsPathMemo;
        }
    }
}

// Cached copies of the name-y gfx values, snapshotted during normal saves so
// the atexit writer never touches a torn-down gfx/field static at process end.
inline std::string& cachedUiThemeName() { static std::string s; return s; }
inline std::string& cachedUiShaderId() { static std::string s; return s; }
inline void refreshCachedUiNames() {
    // Snapshot gfx/theme names while their statics are alive (normal saves),
    // so the atexit writer can rebuild prefs without touching them.
    cachedUiThemeName() = theme::name();
    cachedUiShaderId() = gfx::activeFieldId();
}

inline std::string serializeUiPrefs(const std::string& themeName,
                                    const std::string& shaderId) {
    const auto& s = uiPrefShadow();
    // Proper JSON via jsoncpp writer — hand-rolled string concatenation
    // let control bytes (\x1e/\x1f wf_cams separators) corrupt the file
    // into invalid JSON other tools reject.
    Json::Value root(Json::objectValue);
    root["ui_schema_version"] = 1;
    root["theme"] = themeName;
    root["shader"] = shaderId;
    root["shader_enabled"] = gfx::fieldEnabled();
    root["show_thoughts"] = s.showThoughts;
    root["truncate_bodies"] = s.truncateBodies;
    root["calm_blocks"] = s.calmBlocks;
    root["fold_turns"] = s.foldTurns;
    root["show_raw"] = s.showRaw;
    root["card_click"] = s.cardClick;
    for (const auto& [type, id] : s.cardChoices) root["card_" + type] = id;
    root["input_body_fmt"] = s.inputBodyFmt;
    root["output_body_fmt"] = s.outputBodyFmt;
    root["chat_footer_pane"] = s.chatFooterPane;
    root["footer_style"] = s.footerStyle;
    root["footer_details"] = s.footerDetails ? 1 : 0;
    root["footer_others"] = s.footerOthers;
    root["warn_shared_files"] = s.warnSharedFiles;
    root["footer_density"] = s.footerDensity;
    root["markdown_backend"] = s.markdownBackend;
    root["streaming_mode"] = s.streamingMode;
    root["chat_body_mode"] = s.chatBodyMode;
    root["chat_field_enabled"] = s.chatFieldEnabled;
    root["field_resolution"] = s.fieldResolution;
    root["field_motion"] = s.fieldMotion;
    root["field_interval_ms"] = s.fieldIntervalMs;
    root["field_intensity_pct"] = s.fieldIntensityPct;
    root["field_speed_permille"] = s.fieldSpeedPermille;
    root["route_anim_ms"] = s.routeAnimMs;
    root["auto_follow_live"] = s.autoFollowLive;
    root["zen_mode"] = s.zenMode;
    root["idle_minutes"] = s.idleMinutes;
    root["show_header"] = s.showHeader;
    root["start_section"] = s.startSection;
    root["nav_pill_enabled"] = s.navPillEnabled;
    root["dock_style"] = s.dockStyle;
    root["home_style"] = s.homeStyle;
    root["home_logo"] = s.homeLogo;
    root["home_repo"] = s.homeRepo;
    root["home_machine"] = s.homeMachine;
    root["home_days"] = s.homeDays;
    root["home_agents"] = s.homeAgents;
    root["nav_pill_hide_ms"] = s.navPillHideMs;
    root["session_cwd"] = s.sessionCwd;
    root["remember_last_cwd"] = s.rememberLastCwd;
    root["global_sessions"] = s.globalSessions;
    root["ui_dev_mode"] = s.uiDevMode;
    root["cursor_session_id"] = s.cursorSessionId;
    root["session_filter"] = s.sessionFilter;
    root["show_sub_sessions"] = s.showSubSessions;
    root["manifest_tree"] = s.manifestTree;
    root["manifest_filter"] = s.manifestFilter;
    root["manifest_tag_filter"] = s.manifestTagFilter;
    root["manifest_selected_path"] = s.manifestSelectedPath;
    root["help_style"] = s.helpStyle;
    root["overlay_anim_ms"] = s.overlayAnimMs;
    root["overlay_bg_dim"] = s.overlayBgDim;
    root["chat_pad_x"] = s.chatPadX;
    root["chat_pad_y"] = s.chatPadY;
    root["prompt_history_scope"] = s.promptHistoryScope;
    root["settings_classic"] = s.settingsClassic;
    root["see_through_pct"] = s.seeThroughPct;
    root["motion_level"] = s.motionLevel;
    for (int i = 0; i < fx::EffectCount; ++i) root[kFxKeys[i]] = s.effects[i];
    root["settings_layout"] = s.settingsLayout;
    root["settings_toggle_style"] = s.settingsToggle;
    root["settings_cycle_style"] = s.settingsCycle;
    root["settings_highlight"] = s.settingsHighlight;
    root["settings_show_yaml"] = s.settingsShowYaml;
    root["settings_show_defaults"] = s.settingsShowDefaults;
    root["settings_show_inspector"] = s.settingsShowInspector;
    root["palette_width_pct"] = s.paletteWidthPct;
    root["palette_height_pct"] = s.paletteHeightPct;
    root["palette_max_rows"] = s.paletteMaxRows;
    root["palette_density"] = s.paletteDensity;
    root["palette_match_mode"] = s.paletteMatchMode;
    root["palette_show_groups"] = s.paletteShowGroups;
    root["palette_show_keys"] = s.paletteShowKeys;
    root["palette_show_hints"] = s.paletteShowHints;
    root["palette_show_detail"] = s.paletteShowDetail;
    root["palette_show_history"] = s.paletteShowHistory;
    root["palette_animate"] = s.paletteAnimate;
    root["palette_highlight"] = s.paletteHighlight;
    root["palette_case_sensitive"] = s.paletteCaseSensitive;
    root["palette_backdrop"] = s.paletteBackdrop;
    root["palette_group"] = s.paletteGroup;
    {
        std::string joined;
        for (size_t i = 0; i < s.favoriteSessionIds.size(); ++i) {
            if (i) joined += '\x1f';
            joined += s.favoriteSessionIds[i];
        }
        root["favorite_sessions"] = joined;
    }
    std::string wf;
    for (size_t i = 0; i < s.wfCams.size(); ++i) {
        const auto& c = s.wfCams[i];
        if (i) wf += '\x1e';
        wf += c.path + '\x1f' + std::to_string(c.zoomX100) + '\x1f' +
              std::to_string(c.x) + '\x1f' + std::to_string(c.y) + '\x1f' +
              std::to_string(c.focus);
    }
    root["wf_cams"] = wf;
    Json::StreamWriterBuilder wb;
    wb["indentation"] = "  ";
    return Json::writeString(wb, root);
}

// Normal save: call gfx/theme (statics alive here), cache names, write.
inline void writeUiPrefsFile(const std::string& body) {
    std::string path = uiPrefsPath();
    ensureParentDir(path);
    // Atomic replace: write tmp beside target then rename — crash mid-write
    // must not leave a half JSON that loads as empty defaults forever.
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) return;
        out << body;
        out.flush();
        if (!out) {
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
            return;
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        // Cross-device rename fallback
        std::filesystem::copy_file(
            tmp, path,
            std::filesystem::copy_options::overwrite_existing, ec);
        std::filesystem::remove(tmp, ec);
    }
}

inline void saveUiPrefs() {
    refreshCachedUiNames();
    writeUiPrefsFile(serializeUiPrefs(theme::name(), gfx::activeFieldId()));
}

inline void persistUiPrefs() { saveUiPrefs(); }

template <typename Model>
inline void persistUiPrefs(const Model& model) {
    captureUiPrefsFromModel(model);
    saveUiPrefs();
}

}  // namespace leviathan::ui
