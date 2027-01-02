#pragma once
// section_help.hpp — contextual key help, ported from the calendar's '?' card.
//
// The calendar does not show one generic key dump: its help rows are chosen per
// active view (Month / Week / Daily / Tasks ...). That is the point — help is
// only useful if it describes where the operator actually is.
//
// Leviathan covered chat with its own registry, but the hub had no help at all and
// the chat card listed unrelated commands. This builds a registry per surface
// from the keys the handlers really implement, so the card cannot drift into
// documentation of features that do not exist.

#include <string>
#include <vector>

#include "inkcell/input/command.hpp"
#include "src/ui/model/dashboard_model.hpp"

namespace leviathan::ui::model {

inline void addHelp(inkcell::CommandRegistry& reg, const char* category, const char* key,
                    const char* title, const char* description = "") {
    inkcell::Command c;
    c.id = std::string("help.") + category + "." + key + "." + title;
    c.category = category;
    c.default_key = key;
    c.title = title;
    c.description = description;
    c.visible = true;
    c.enabled = true;
    reg.add(std::move(c));
}

// Keys that work on the hub regardless of section.
inline void addHubGlobalHelp(inkcell::CommandRegistry& reg) {
    // The pill already shows every nav key; repeating them here would eat the
    // space the contextual rows need. Only keys the pill does NOT advertise.
    addHelp(reg, "GLOBAL", "Tab", "Next section", "ctrl-j / ctrl-k move the pill");
    addHelp(reg, "GLOBAL", "z", "Zen", "retract header and footer");
    addHelp(reg, "GLOBAL", "T", "Theme", "graphite / neon");
    addHelp(reg, "GLOBAL", "b", "Field", "toggle animated backdrop");
    addHelp(reg, "GLOBAL", "R", "Refresh", "re-read manifests and sessions");
    addHelp(reg, "GLOBAL", "F1", "This card", "? or Esc closes");
    addHelp(reg, "GLOBAL", "q", "Quit", "state is saved on the way out");
}

// Display name for the card title, so help announces where it is.
inline const char* sectionDisplayName(DashboardSection s) {
    switch (s) {
        case DashboardSection::Home: return "Home";
        case DashboardSection::Sessions: return "Sessions";
        case DashboardSection::Manifests: return "Manifests";
        case DashboardSection::Workflows: return "Workflows";
        case DashboardSection::Evals: return "Evals";
        case DashboardSection::Tools: return "Tools";
        case DashboardSection::Relics: return "Relics";
        case DashboardSection::Feeds: return "Feeds";
        case DashboardSection::Settings: return "Settings";
        default: return "Hub";
    }
}
// Per-section keys, mirroring what each draw/handler actually implements.
inline inkcell::CommandRegistry sectionHelpRegistry(DashboardSection section) {
    inkcell::CommandRegistry reg;
    switch (section) {
        case DashboardSection::Home:
            addHelp(reg, "THIS VIEW", "i", "Ask", "type a prompt here; Enter sends it, Esc keeps the draft");
            addHelp(reg, "THIS VIEW", "j/k", "Move", "over actions and recents");
            addHelp(reg, "THIS VIEW", "Enter", "Act", "open the focused action");
            addHelp(reg, "THIS VIEW", "n", "New session", "arm a session and open chat");
            addHelp(reg, "THIS VIEW", "c", "Open chat", "return to the live transcript");
            addHelp(reg, "THIS VIEW", "r", "Resume", "continue the latest session or workflow");
            addHelp(reg, "THIS VIEW", "x", "Stop", "cancel the live turn or running workflow");
            addHelp(reg, "THIS VIEW", "H", "Layout", "Bridge, Tape, Quiet");
            addHelp(reg, "THIS VIEW", "/", "Sessions", "jump to the session list with a filter");
            break;
        case DashboardSection::Sessions:
            addHelp(reg, "THIS VIEW", "j/k", "Move", "session rows");
            addHelp(reg, "THIS VIEW", "Enter", "Resume", "load the selected session");
            addHelp(reg, "THIS VIEW", "n", "New", "arm a new session");
            addHelp(reg, "THIS VIEW", "r", "Rename", "edit the session display name");
            addHelp(reg, "THIS VIEW", "i", "Describe", "edit the session description");
            addHelp(reg, "THIS VIEW", "f", "Fork", "copy the session and continue");
            addHelp(reg, "THIS VIEW", "t", "Tree", "fork/subagent session tree overlay (j/k select, Enter resume, y yank id)");
            addHelp(reg, "THIS VIEW", "V", "Archive", "V again: move session+state to archive (restorable, not deleted)");
            addHelp(reg, "THIS VIEW", "v", "Archived view", "toggle active/archived session list; V restores in archived view");
            addHelp(reg, "THIS VIEW", "d", "Delete", "remove the session record");
            addHelp(reg, "THIS VIEW", "e", "Export", "write the session out");
            addHelp(reg, "THIS VIEW", "y", "Yank id", "copy selected session id to clipboard/fallback file");
            addHelp(reg, "THIS VIEW", "k", "Kill live", "stop the running turn");
            addHelp(reg, "THIS VIEW", "u", "Sub-sessions", "toggle sub-agent sessions (nested under parents)");
            addHelp(reg, "THIS VIEW", "*", "Favorite", "star session (pinned first)");
            addHelp(reg, "THIS VIEW", "/", "Filter", "type to narrow the list");
            break;
        case DashboardSection::Manifests:
            addHelp(reg, "THIS VIEW", "j/k", "Move", "manifest rows");
            addHelp(reg, "THIS VIEW", "Enter", "Open", "launch agent / open page");
            addHelp(reg, "THIS VIEW", "0-9", "Facet", "filter by kind");
            addHelp(reg, "THIS VIEW", "/", "Filter", "search manifests");
            addHelp(reg, "THIS VIEW", "v", "Tree", "nested ownership view (on by default)");
            addHelp(reg, "THIS VIEW", "a", "All", "back to all manifests");
            addHelp(reg, "THIS VIEW", "R", "Reload", "re-scan manifests");
            addHelp(reg, "THIS VIEW", "e", "Export", "copy module to ./exported-manifests/");
            addHelp(reg, "THIS VIEW", "i", "Import", "copy module dir/file into primary manifests root");
            addHelp(reg, "THIS VIEW", "I", "Debug", "inspect manifest debug page (validation/module/ownership/VCS)");
            addHelp(reg, "THIS VIEW", "d", "Archive", "d then d again: move module to .trash");
            break;
        case DashboardSection::Feeds:
            addHelp(reg, "THIS VIEW", "j/k", "Move", "feed rows");
            addHelp(reg, "THIS VIEW", "Enter", "Open", "feed page (inspect/sample)");
            addHelp(reg, "THIS VIEW", "v", "Tree", "nested ownership view");
            addHelp(reg, "THIS VIEW", "a", "All", "back to all manifests");
            addHelp(reg, "THIS VIEW", "e", "Export", "copy module to ./exported-manifests/");
            addHelp(reg, "THIS VIEW", "i", "Import", "copy module dir/file into primary manifests root");
            addHelp(reg, "THIS VIEW", "I", "Debug", "inspect manifest debug page (validation/module/ownership/VCS)");
            addHelp(reg, "THIS VIEW", "d", "Archive", "d then d again: move module to .trash");
            break;
        case DashboardSection::Workflows:
            addHelp(reg, "THIS VIEW", "j/k", "Move", "workflow rows");
            addHelp(reg, "THIS VIEW", "Enter", "Open", "workflow page");
            addHelp(reg, "THIS VIEW", "r", "Run", "run / resume selected workflow in place");
            addHelp(reg, "THIS VIEW", ".", "Frame", "fit canvas to selection");
            addHelp(reg, "THIS VIEW", "Z", "Expand", "toggle expanded workflow canvas");
            addHelp(reg, "THIS VIEW", "[ / ]", "Node", "previous / next canvas node");
            addHelp(reg, "THIS VIEW", "I", "Debug", "inspect manifest debug page (validation/module/ownership/VCS)");
            break;
        case DashboardSection::Evals:
            addHelp(reg, "THIS VIEW", "j/k", "Move", "eval artifacts (cases/scenarios/results/scripts)");
            addHelp(reg, "THIS VIEW", "f", "Filter", "cycle kind filter: all/case/scenario/result/script/doc");
            addHelp(reg, "THIS VIEW", "PgUp/PgDn", "Scroll", "scroll preview pane (Home/End jump)");
            addHelp(reg, "THIS VIEW", "Enter", "Reload", "reload selected eval preview from disk");
            addHelp(reg, "THIS VIEW", "y", "Yank path", "copy selected eval path");
            addHelp(reg, "THIS VIEW", "r", "Refresh", "re-scan evals/ tree");
            break;
        case DashboardSection::Tools:
            addHelp(reg, "THIS VIEW", "j/k", "Move", "tool rows");
            addHelp(reg, "THIS VIEW", "Enter", "Open", "tool page");
            addHelp(reg, "THIS VIEW", "v", "Tree", "nested ownership view");
            addHelp(reg, "THIS VIEW", "a", "All", "back to all manifests");
            addHelp(reg, "THIS VIEW", "e", "Export", "copy module to ./exported-manifests/");
            addHelp(reg, "THIS VIEW", "i", "Import", "copy module dir/file into primary manifests root");
            addHelp(reg, "THIS VIEW", "I", "Debug", "inspect manifest debug page (validation/module/ownership/VCS)");
            addHelp(reg, "THIS VIEW", "d", "Archive", "d then d again: move module to .trash");
            break;
        case DashboardSection::Relics:
            addHelp(reg, "THIS VIEW", "j/k", "Move", "relic rows");
            addHelp(reg, "THIS VIEW", "Enter", "Open", "relic page");
            addHelp(reg, "THIS VIEW", "p", "Probe", "probe relic health");
            addHelp(reg, "THIS VIEW", "v", "Tree", "nested ownership view");
            addHelp(reg, "THIS VIEW", "a", "All", "back to all manifests");
            addHelp(reg, "THIS VIEW", "e", "Export", "copy module to ./exported-manifests/");
            addHelp(reg, "THIS VIEW", "i", "Import", "copy module dir/file into primary manifests root");
            addHelp(reg, "THIS VIEW", "I", "Debug", "inspect manifest debug page (validation/module/ownership/VCS)");
            addHelp(reg, "THIS VIEW", "d", "Archive", "d then d again: move module to .trash");
            break;
        case DashboardSection::Settings:
            addHelp(reg, "THIS VIEW", "j/k", "Sections", "walk LOOK/CHAT/CONTEXT/MODEL/SESSION/OVERLAYS/VOICE/STYLE/KEYS/DEV/ACTIONS");
            addHelp(reg, "THIS VIEW", "l/Enter", "Enter rows", "move into the value list");
            addHelp(reg, "THIS VIEW", "h", "Back", "return to the section list");
            addHelp(reg, "THIS VIEW", "/", "Search", "filter settings");
            addHelp(reg, "THIS VIEW", "Enter", "Toggle", "flip a boolean or open an enum");
            break;
        default:
            break;
    }
    addHubGlobalHelp(reg);
    return reg;
}


// Manifest kind-page / detail-scene help (Feed/Relic/Tool/Workflow don't map
// onto DashboardSection). Kept here so every view shares the same registry
// shape and the overlay gets accurate per-view keys.
inline int64_t helpOpenElapsed(int64_t openedAtMs) {
    return openedAtMs > 0 ? (DashboardState::nowMs() - openedAtMs) : int64_t{100000};
}

inline inkcell::CommandRegistry manifestSceneHelpRegistry(const std::string& kind, bool detail) {
    inkcell::CommandRegistry reg;
    auto add = [&](const char* key, const char* title, const char* desc) {
        addHelp(reg, "THIS VIEW", key, title, desc);
    };
    if (kind == "workflow") {
        if (!detail) {
            add("j/k", "Move", "workflow rows");
            add("Enter", "Open", "open workflow page");
            add("Ctrl-J/K", "Page", "cycle manifest pages");
            add("Esc/m", "Hub", "back to hub");
        } else {
            add("r", "Run", "run / resume this workflow");
            add("x", "Stop", "cancel live run");
            add("i", "Inputs", "toggle inputs panel");
            add("Enter", "Run / edit", "run or edit focused input");
            add("j/k", "Move", "fields / nodes");
            add("h/l", "Pan", "move canvas horizontally");
            add("+/-", "Zoom", "zoom canvas");
            add(".", "Frame", "fit canvas to selection");
            add("[ / ]", "Node", "previous / next canvas node");
            add("I", "Debug", "manifest debug overlay (validation/module/ownership/VCS)");
            add("E", "Edit", "the file in $EDITOR; a saved change goes live");
            add("Esc/m", "Back", "kind list / hub");
            add("Ctrl-J/K", "Page", "cycle manifest pages");
        }
    } else if (kind == "relic") {
        if (!detail) {
            add("j/k", "Move", "relic rows");
            add("Enter", "Open", "open relic page");
            add("Ctrl-J/K", "Page", "cycle manifest pages");
            add("Esc/m", "Hub", "back to hub");
        } else {
            add("j/k", "Endpoint", "select endpoint");
            add("p", "Probe", "probe selected endpoint");
            add("P", "Probe all", "probe all endpoints");
            add("Enter/r", "Refresh", "reload endpoints/health");
            add("I", "Debug", "manifest debug overlay (validation/module/ownership/VCS)");
            add("E", "Edit", "the file in $EDITOR; a saved change goes live");
            add("Esc/Backspace/m", "Back", "kind list / hub");
            add("Ctrl-J/K", "Page", "cycle manifest pages");
        }
    } else if (kind == "feed") {
        if (!detail) {
            add("j/k", "Move", "feed rows");
            add("Enter", "Open", "open feed page");
            add("Ctrl-J/K", "Page", "cycle manifest pages");
            add("Esc/m", "Hub", "back to hub");
        } else {
            add("Enter/r", "Refresh", "poll and cache latest sample");
            add("I", "Debug", "manifest debug overlay (validation/module/ownership/VCS)");
            add("E", "Edit", "the file in $EDITOR; a saved change goes live");
            add("Esc/Backspace/m", "Back", "kind list / hub");
            add("Ctrl-J/K", "Page", "cycle manifest pages");
        }
    } else if (kind == "tool") {
        if (!detail) {
            add("j/k", "Move", "tool rows");
            add("Enter", "Open", "open tool page");
            add("Ctrl-J/K", "Page", "cycle manifest pages");
            add("Esc/m", "Hub", "back to hub");
        } else {
            add("Tab", "Focus", "form ↔ output focus");
            add("j/k", "Move", "field / scroll lines");
            add("e / Enter", "Edit", "bool·enum toggle or text prompt");
            add("Space", "Toggle", "toggle focused bool / cycle enum");
            add("Enter / r", "Run", "run with current params");
            add("[ / ]", "History", "browse run history");
            add("g", "Latest", "back to latest run");
            add("o", "Load params", "load viewed run params into form");
            add("c", "Copy", "copy viewed output");
            add("d", "Desc", "toggle full description");
            add("I", "Debug", "manifest debug overlay (validation/module/ownership/VCS)");
            add("E", "Edit", "the file in $EDITOR; a saved change goes live");
            add("Esc/m", "Back", "kind list / hub");
            add("Ctrl-J/K", "Page", "cycle manifest pages");
        }
    }
    return reg;
}

}  // namespace leviathan::ui::model
