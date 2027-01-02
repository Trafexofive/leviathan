#pragma once
// The running agent follows its manifests (src/core/agent_live.cpp). This is the
// interface's half: look while nothing runs, and say what happened.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "src/core/agent.hpp"
#include "src/manifest/agent_catalog.hpp"
#include "src/ui/chat/notification.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/ui/model/session_host.hpp"

namespace leviathan::ui {

// `silent`: it changes what the pages show, and nobody has to hear of it.
inline bool tellManifestNews(ShellModel& m, Agent& agent, SessionState* of, bool front, bool silent) {
    Agent::ManifestNews news;
    if (!agent.takeManifestNews(news)) return false;
    using Poll = Agent::ManifestPoll;
    const std::string id = "manifest:" + agent.name();
    if (news.state == Poll::Same) {  // the broken edit was taken back
        m.notificationStack.dismissId(id);
        return true;
    }
    const bool ok = news.state == Poll::Applied;
    if (!silent) {
        const std::string line = news.line();
        chat::Notification n;
        n.id = id;
        n.source = (front && of ? "" : agent.name() + " ") + (ok ? "live now" : "not live");
        n.severity = ok ? "info" : "error";
        n.title = line.empty() ? std::string("reloaded") : line;
        n.lifetimeMs = ok ? 6000 : 0;  // a broken one stays until it is mended
        n.own = !ok || m.running;
        m.notificationStack.push(n);
        // In the chat that row is enough.
        if (!n.own || m.activePage != "Chat") m.dashboard.flashNotice(n.source + " · " + n.title);
    }
    if (!ok) return true;
    if (of) {
        of->agentModel = agent.config().model;
        of->agentProvider = agent.config().provider;
    }
    m.dashboard.refreshManifests();
    if (front) m.buildManifestPages();  // what the agent owns may be other things now
    return true;
}

// Once per tick, for the agent of every open session. During a run an agent
// looks for itself, and this only tells. True when the screen has something new
// to show.
inline bool followManifests(ShellModel& m) {
    if (!m.rootAgent) return false;
    const int64_t now = model::DashboardState::nowMs();
    if (now - m.manifestLookedAtMs < 250) return false;
    m.manifestLookedAtMs = now;
    const auto open = m.live ? m.live->agents() : std::vector<OpenAgent>{{m.rootAgent, &m, true}};
    std::error_code ec;
    const auto here = std::filesystem::current_path(ec);
    bool news = false;
    for (const auto& o : open) {
        // Bare names are looked up from the directory that a session works in.
        const bool away = !o.front && !o.state->cwd.empty() && here != o.state->cwd;
        if (away) std::filesystem::current_path(o.state->cwd, ec);
        o.agent->pollManifest();
        o.agent->pollSubAgents();
        if (away) std::filesystem::current_path(here, ec);
        // Several sessions of one agent follow one file: said once, for the one in front.
        const bool same = !o.front && o.agent->config().manifestPath == m.rootAgent->config().manifestPath;
        news = tellManifestNews(m, *o.agent, o.state, o.front, same) || news;
        for (const auto& name : o.agent->subAgentNames())
            if (Agent* child = o.agent->getSubAgent(name)) news = tellManifestNews(m, *child, nullptr, o.front, same) || news;
    }
    // A notice that runs out has to leave the screen too.
    const auto shown = m.notificationStack.size();
    m.notificationStack.tick();
    return news || m.notificationStack.size() != shown;
}

}  // namespace leviathan::ui
