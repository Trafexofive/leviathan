#pragma once
// The running agent follows its manifests (src/core/agent_live.cpp). This is the
// interface's half: look while nothing runs, and say what happened.

#include <cstdint>
#include <string>

#include "src/core/agent.hpp"
#include "src/manifest/agent_catalog.hpp"
#include "src/ui/chat/notification.hpp"
#include "src/ui/model/inkcell_app_model.hpp"

namespace leviathan::ui {

inline bool tellManifestNews(ShellModel& m, Agent& agent, bool root) {
    const auto news = agent.manifestNews();
    auto& seen = m.manifestNewsSeen[agent.name()];
    if (news.seq == seen) return false;
    seen = news.seq;
    using Poll = Agent::ManifestPoll;
    const std::string id = "manifest:" + agent.name();
    if (news.state == Poll::Same) {  // the broken edit was taken back
        m.notificationStack.dismissId(id);
        return true;
    }
    const bool ok = news.state == Poll::Applied;
    const std::string line = news.line();
    chat::Notification n;
    n.id = id;
    n.source = (root ? "" : agent.name() + " ") + (ok ? "live now" : "not live");
    n.severity = ok ? "info" : "error";
    n.title = line.empty() ? std::string("reloaded") : line;
    n.lifetimeMs = ok ? 6000 : 0;  // a broken one stays until it is mended
    m.notificationStack.push(n);
    // In the chat a broken one has its own row, above the composer.
    if (ok || m.activePage != "Chat") m.dashboard.flashNotice(n.source + " · " + n.title);
    if (!ok) return true;
    if (root) {
        m.agentModel = agent.config().model;
        m.agentProvider = agent.config().provider;
    }
    m.dashboard.refreshManifests();
    if (root) m.buildManifestPages();  // what the agent owns may be other things now
    return true;
}

// Once per tick. During a run the agent looks for itself, and this only tells.
// True when the screen has something new to show.
inline bool followManifests(ShellModel& m) {
    if (!m.rootAgent) return false;
    const int64_t now = model::DashboardState::nowMs();
    if (now - m.manifestLookedAtMs < 250) return false;
    m.manifestLookedAtMs = now;
    m.rootAgent->pollManifest();
    m.rootAgent->pollSubAgents();
    bool news = tellManifestNews(m, *m.rootAgent, true);
    for (const auto& name : m.rootAgent->subAgentNames())
        if (Agent* child = m.rootAgent->getSubAgent(name)) news = tellManifestNews(m, *child, false) || news;
    // A notice that runs out has to leave the screen too.
    const auto shown = m.notificationStack.size();
    m.notificationStack.tick();
    return news || m.notificationStack.size() != shown;
}

}  // namespace leviathan::ui
