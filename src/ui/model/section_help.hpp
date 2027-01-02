#pragma once
// Keys of the module pages (tool, relic, feed, workflow) for the "?" sheet. The
// hub and the chat build theirs beside their key handlers: scenes/hub_help.hpp
// and AgentScene::helpSheet().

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
