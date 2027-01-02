#pragma once
// Typed deferred scene/app route (F6). Replaces stringly pendingRoute.

#include <string>

namespace leviathan::ui {

enum class PendingRoute {
    None = 0,
    Agent,     // open chat / agent scene
    Tool,      // dedicated tool page
    Relic,     // dedicated relic page
    Workflow,  // dedicated workflow page (canvas + run)
    Feed,      // dedicated feed page (inspect)
    Edit,      // a manifest's own text, of any kind
    Main,      // dashboard / hub
    Quit,      // app.quit
};

inline const char* pendingRouteAction(PendingRoute r) {
    switch (r) {
        case PendingRoute::Agent:
            return "scene.agent";
        case PendingRoute::Tool:
            return "scene.tool";
        case PendingRoute::Relic:
            return "scene.relic";
        case PendingRoute::Workflow:
            return "scene.workflow";
        case PendingRoute::Feed:
            return "scene.feed";
        case PendingRoute::Edit:
            return "scene.edit";
        case PendingRoute::Main:
            return "scene.main";
        case PendingRoute::Quit:
            return "app.quit";
        case PendingRoute::None:
            break;
    }
    return "";
}

inline bool pendingRoutePersistBefore(PendingRoute r) {
    return r == PendingRoute::Main || r == PendingRoute::Quit;
}

// Test/debug only.
inline const char* pendingRouteName(PendingRoute r) {
    switch (r) {
        case PendingRoute::Agent:
            return "agent";
        case PendingRoute::Tool:
            return "tool";
        case PendingRoute::Relic:
            return "relic";
        case PendingRoute::Workflow:
            return "workflow";
        case PendingRoute::Feed:
            return "feed";
        case PendingRoute::Edit:
            return "edit";
        case PendingRoute::Main:
            return "main";
        case PendingRoute::Quit:
            return "quit";
        case PendingRoute::None:
            return "";
    }
    return "";
}

inline PendingRoute pendingRouteFromName(const std::string& s) {
    if (s == "agent") return PendingRoute::Agent;
    if (s == "tool") return PendingRoute::Tool;
    if (s == "relic") return PendingRoute::Relic;
    if (s == "workflow") return PendingRoute::Workflow;
    if (s == "feed") return PendingRoute::Feed;
    if (s == "edit") return PendingRoute::Edit;
    if (s == "main") return PendingRoute::Main;
    if (s == "quit") return PendingRoute::Quit;
    return PendingRoute::None;
}

}  // namespace leviathan::ui
