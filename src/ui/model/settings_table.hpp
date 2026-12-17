#pragma once
// Legacy settings-cabinet table — REPLACED by the inkcell SettingsPage.
//
// The settings surface is now the inkcell::widgets::SettingsPage widget,
// declared model-driven in settings_page_model.hpp (LOOK · CHAT · CONTEXT ·
// MODEL · SESSION · OVERLAYS · KEYS · DEV · ACTIONS). The old hand-rolled
// cabinet rows here were rendered by nothing (the widget port slurped the
// draw path, which is how the Theme switcher "disappeared" — it only lived
// in this table). The file survives solely for the settingsFocus compat
// call sites in hub code; do not add new rows to it.
//
// dash.settingsFocus is a vestigial row index into the old cabinet; the
// widget owns its own cursor. Kept as-is because hub_keys.hpp (owned by
// the main agent) still assigns it on entering the Settings section.

namespace leviathan::ui::model {

// First focusable row of the retired cabinet (index after the LOOK head).
// Kept so `dash.settingsFocus = settingsFirstFocus()` stays meaningful:
// it is the "first setting" sentinel the hub expects.
inline int settingsFirstFocus() { return 1; }

}  // namespace leviathan::ui::model
