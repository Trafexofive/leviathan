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

// What the agent of `in`, or one of its sub-agents, has to say about its files.
// A broken one is said in its own session, and in front when that is somebody
// else's. `twin`: the agent in front follows the same file and says the rest.
inline bool tellManifestNews(ShellModel& m, Agent& agent, const OpenAgent& in, bool twin,
                             const std::vector<OpenAgent>& open) {
    Agent::ManifestNews news;
    if (!agent.takeManifestNews(news)) return false;
    using Poll = Agent::ManifestPoll;
    const bool own = &agent == in.agent;
    const bool ok = news.state == Poll::Applied;
    const std::string id = "manifest:" + agent.name();
    const std::string idAway = id + " elsewhere";  // the same, said in a session that is not its own
    if (news.state != Poll::Refused) {
        in.state->notificationStack.dismissId(id);
        // A twin may be an edit behind, so it clears only what it said itself.
        if (!twin)
            for (const auto& o : open) o.state->notificationStack.dismissId(idAway);
    }
    if (news.state == Poll::Same) return true;  // the broken edit was taken back

    const std::string line = news.line();
    const auto say = [&](SessionState& where, bool named) {
        chat::Notification n;
        n.id = &where == in.state ? id : idAway;
        n.source = (named ? agent.name() + " " : "") + (ok ? "live now" : "not live");
        n.severity = ok ? "info" : "error";
        n.title = line.empty() ? std::string("reloaded") : line;
        n.lifetimeMs = ok ? 6000 : 0;  // a broken one stays until it is mended
        n.own = !ok || where.running;
        // In the chat that row is enough.
        if (&where == &m && (!n.own || m.activePage != "Chat")) m.dashboard.flashNotice(n.source + " · " + n.title);
        where.notificationStack.push(std::move(n));
    };
    if (!ok && !in.front) say(*in.state, !own);
    if (!twin) say(m, !own || !in.front);
    if (!ok) return true;
    if (own) {
        in.state->agentModel = agent.config().model;
        in.state->agentProvider = agent.config().provider;
    }
    m.dashboard.refreshManifests();
    if (in.front) m.buildManifestPages();  // what the agent owns may be other things now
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
        const bool twin = !o.front && o.agent->config().manifestPath == m.rootAgent->config().manifestPath;
        news = tellManifestNews(m, *o.agent, o, twin, open) || news;
        for (const auto& name : o.agent->subAgentNames())
            if (Agent* child = o.agent->getSubAgent(name)) news = tellManifestNews(m, *child, o, twin, open) || news;
    }
    // A notice that runs out has to leave the screen too.
    const auto shown = m.notificationStack.size();
    m.notificationStack.tick();
    return news || m.notificationStack.size() != shown;
}

}  // namespace leviathan::ui
