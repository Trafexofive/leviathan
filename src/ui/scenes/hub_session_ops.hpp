#pragma once
// Hub session/workflow/tool/relic actions — out-of-line MainScene methods.

#include <chrono>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <json/json.h>

#include "src/manifest/agent_catalog.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/providers/factory.hpp"
#include "src/tools/dispatch.hpp"

namespace leviathan::ui::scenes {

// Smoke-test defaults for the registered builtin tools. We don't try to be
// clever — just enough params that each builtin can execute and return a
// real result. Script-based tools (registered via tool.yml at agent boot)
// aren't covered here; they'd need their manifest loaded.
inline Json::Value defaultParamsForTool(const std::string& name) {
    Json::Value p(Json::objectValue);
    if (name == "exec") p["command"] = "echo hub-tool-smoke";
    else if (name == "list") p["path"] = ".";
    else if (name == "grep") { p["pattern"] = "README"; p["path"] = "."; }
    else if (name == "fs_read") p["path"] = "README.md";
    else if (name == "fs_write") {
        p["path"] = "/tmp/leviathan-hub-tool-smoke.txt";
        p["content"] = "hub smoke test";
    }
    else if (name == "json") p["data"] = std::string("{\"k\":\"v\"}");
    else if (name == "web_fetch") p["url"] = "http://example.com/";
    else if (name == "sleep") p["ms"] = 1;
    else if (name == "artifact") {
        p["name"] = "hub-smoke";
        p["content"] = std::string("smoke");
    }
    else if (name == "ask_tool") {
        p["title"] = "smoke test";
        Json::Value card;
        card["id"] = "response";
        card["type"] = "text";
        card["title"] = "smoke";
        card["defaultValue"] = "ok";
        p["cards"] = Json::Value(Json::arrayValue);
        p["cards"].append(card);
    }
    return p;
}

// Parse endpoints from a relic.yml — minimal line scanner, no full YAML.
// Looks for `  - name: <endpoint>` lines; everything else is ignored.
inline std::vector<std::string> parseRelicEndpoints(const std::string& path) {
    std::vector<std::string> eps;
    std::ifstream f(path);
    if (!f) return eps;
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string yaml = ss.str();
    std::istringstream iss(yaml);
    std::string line;
    while (std::getline(iss, line)) {
        auto pos = line.find("- name:");
        if (pos == std::string::npos) continue;
        std::string ep = line.substr(pos + 7);
        size_t a = ep.find_first_not_of(" \t");
        size_t b = ep.find_last_not_of(" \t\r\n");
        if (a == std::string::npos || b == std::string::npos) continue;
        eps.push_back(ep.substr(a, b - a + 1));
    }
    return eps;
}

inline void MainScene::activate() {
    auto& dash = model_->dashboard;
    if (dash.section == model::DashboardSection::Sessions) {
        resumeSelectedSession();
        return;
    }
    if (dash.section == model::DashboardSection::Home) {
        const int c = dash.homeCursor;
        if (c == 1) {
            createSession();
            return;
        }
        if (c == 2) {
            dash.select(model::DashboardSection::Sessions);
            return;
        }
        if (c == 3) {
            dash.select(model::DashboardSection::Manifests);
            return;
        }
        if (c >= model::DashboardState::kHomeActionN) {
            int r = c - model::DashboardState::kHomeActionN;
            // Shared ordering with the Home recents panel (live, starred, disk).
            const auto recentIdx = homeui::recentIdx(dash, model_->activeSessionId);
            if (r >= 0 && r < static_cast<int>(recentIdx.size())) {
                dash.sessionIndex = recentIdx[static_cast<size_t>(r)];
                resumeSelectedSession();
                return;
            }
        }
        model_->requestRoute(PendingRoute::Agent);
        return;
    }
    if (dash.section == model::DashboardSection::Manifests) {
        const auto* m = dash.selectedManifest();
        if (!m) {
            dash.flashNotice("no selection");
            return;
        }
        if (m->kind == "agent" && m->launchable) {
            // Real launch — REPL tick hot-swaps Agent then opens chat.
            dash.yankBuffer = "leviathan -m " + m->path + " --tui experimental";
            model_->pendingLaunchManifest = m->path;
            dash.flashNotice("launching " + m->name + "…");
            model_->launchError.clear();
            return;
        }
        if (m->kind == "workflow") {
            // Full workflow page (canvas + run), mirroring the tool page.
            model_->activeWorkflowManifestPath = m->path;
            model_->activeWorkflowName = m->name;
            model_->requestRoute(PendingRoute::Workflow);
            dash.flashNotice("workflow · " + m->name);
            return;
        }
        if (m->kind == "tool") {
            model_->activeToolManifestPath = m->path;
            model_->activeToolName = m->name;
            model_->requestRoute(PendingRoute::Tool);
            dash.flashNotice("tool · " + m->name);
            return;
        }
        if (m->kind == "relic") {
            model_->activeRelicManifestPath = m->path;
            model_->activeRelicName = m->name;
            // Seed endpoint inventory for the page + card cache.
            queueRelicRun(*m);
            model_->requestRoute(PendingRoute::Relic);
            dash.flashNotice("relic · " + m->name);
            return;
        }
        dash.flashNotice(m->kind + " · " + m->category + " · inspect only");
        return;
    }
    if (dash.section == model::DashboardSection::Tools) {
        const auto* m = dash.selectedManifest();
        if (m && m->kind == "tool") {
            model_->activeToolManifestPath = m->path;
            model_->activeToolName = m->name;
            model_->requestRoute(PendingRoute::Tool);
            dash.flashNotice("tool · " + m->name);
            return;
        }
        dash.flashNotice("no tool selected");
        return;
    }
    if (dash.section == model::DashboardSection::Relics) {
        const auto* m = dash.selectedManifest();
        if (m && m->kind == "relic") {
            model_->activeRelicManifestPath = m->path;
            model_->activeRelicName = m->name;
            queueRelicRun(*m);
            model_->requestRoute(PendingRoute::Relic);
            dash.flashNotice("relic · " + m->name);
            return;
        }
        dash.flashNotice("no relic selected");
        return;
    }
    if (dash.section == model::DashboardSection::Feeds) {
        const auto* m = dash.selectedManifest();
        if (m && m->kind == "feed") {
            model_->activeFeedManifestPath = m->path;
            model_->pageKindList = false;
            model_->requestRoute(PendingRoute::Feed);
            dash.flashNotice("feed · " + m->name);
            return;
        }
        dash.flashNotice("no feed selected");
        return;
    }
    if (dash.section == model::DashboardSection::Workflows) {
        // Enter opens the full workflow page (run stays inside the page via ↵/r).
        auto all = catalog::discoverManifests(dash.manifestDir);
        std::vector<catalog::ManifestEntry> wfs;
        for (const auto& e : all)
            if (e.kind == "workflow") wfs.push_back(e);
        if (wfs.empty())
            for (const auto& m : dash.manifests)
                if (m.kind == "workflow") wfs.push_back(m);
        if (wfs.empty()) {
            dash.flashNotice("no workflow selected");
            return;
        }
        const auto* cur = dash.selectedManifest();
        int sel = 0;
        for (int i = 0; i < (int)wfs.size(); ++i)
            if (cur && wfs[(size_t)i].path == cur->path) {
                sel = i;
                break;
            }
        sel = std::max(0, std::min(sel, (int)wfs.size() - 1));
        const auto& m = wfs[(size_t)sel];
        model_->activeWorkflowManifestPath = m.path;
        model_->activeWorkflowName = m.name;
        model_->requestRoute(PendingRoute::Workflow);
        dash.flashNotice("workflow · " + m.name);
        return;
    }
}

// Run a tool with smoke-test defaults; record outcome in dashboard state.
// Synchronous (tools fire-and-forget; no need for a worker thread for
// quick builtins). For long-running tools the caller can re-press Enter.
inline void MainScene::queueToolRun(const catalog::ManifestEntry& m) {
    auto& dash = model_->dashboard;
    const std::string name = m.name;
    Json::Value params = defaultParamsForTool(name);
    auto t0 = std::chrono::steady_clock::now();
    std::string raw;
    try {
        tools::registerDefaults();
        raw = tools::dispatch(name, params);
    } catch (const std::exception& e) {
        raw = std::string("{\"success\":false,\"error\":\"") + e.what() + "\"}";
    }
    auto t1 = std::chrono::steady_clock::now();
    int64_t elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();

    auto& r = dash.toolRun;
    r.toolName = name;
    r.elapsedMs = elapsed;
    Json::Value parsed;
    Json::CharReaderBuilder rb;
    std::string errs;
    std::istringstream ss(raw);
    if (Json::parseFromStream(rb, ss, &parsed, &errs) && parsed.isObject()) {
        r.success = parsed.get("success", false).asBool();
        r.output = parsed.get("output", "").asString();
        r.error = parsed.get("error", "").asString();
        if (r.output.empty()) r.output = raw;  // surface non-output JSON
    } else {
        r.success = false;
        r.output = raw;
        r.error = "non-json response";
    }
    dash.flashNotice(name + (r.success ? " ok" : " fail") + " · " +
                     std::to_string(elapsed) + "ms");
}

// List endpoints from relic.yml; mark relic as healthy when endpoints parse.
// Actual endpoint invocation (HTTP/managed Docker) lands in a follow-up
// slice — for now the detail panel shows the endpoint inventory so the
// operator can see what the relic exposes.
inline void MainScene::queueRelicRun(const catalog::ManifestEntry& m) {
    auto& dash = model_->dashboard;
    auto& r = dash.relicRun;
    r.relicName = m.name;
    r.endpoints = parseRelicEndpoints(m.path);
    r.endpoint = r.endpoints.empty() ? std::string() : r.endpoints.front();
    r.healthy = !r.endpoints.empty();
    r.output = std::to_string(r.endpoints.size()) + " endpoint(s) parsed";
    dash.flashNotice(m.name + (r.healthy ? " · " + std::to_string(r.endpoints.size()) + " endpoints"
                                         : " · no endpoints"));
}

inline bool MainScene::workflowSelectionActive() const {
    const auto* m = model_->dashboard.selectedManifest();
    return m && m->kind == "workflow" &&
           model::workflowRunnablePath(m->path, m->name);
}

// Infinite canvas stage: header + graph void + optional live strip.
inline void MainScene::queueWorkflowRun(const catalog::ManifestEntry& m) {
    auto& dash = model_->dashboard;
    if (!model::workflowRunnablePath(m.path, m.name)) {
        dash.flashNotice("workflow spec · not runnable");
        return;
    }
    if (model_->workflowRun.isLive()) {
        dash.flashNotice("workflow already running · Esc/x stop");
        return;
    }
    dash.yankBuffer = "workflow run " + m.path;
    model_->pendingRunWorkflow = m.path;
    dash.wfCanvasFocus = true;
    dash.flashNotice("running " + m.name + "…");
}

inline void MainScene::resumeLastWorkflow() {
    auto& dash = model_->dashboard;
    auto snap = model_->workflowRun.snapshot();
    std::string path = snap.path;
    if (path.empty()) {
        const auto* m = dash.selectedManifest();
        if (m && m->kind == "workflow") path = m->path;
    }
    if (path.empty()) {
        dash.flashNotice("no workflow to resume");
        return;
    }
    if (model_->workflowRun.isLive()) {
        dash.flashNotice("already running");
        return;
    }
    model_->pendingRunWorkflow = path;
    dash.wfCanvasFocus = true;
    dash.flashNotice("re-running " + (snap.name.empty() ? path : snap.name) + "…");
}

// The agent.yml a saved session wants, or "" when its agent has none.
inline std::string MainScene::sessionManifest(const Session& full) const {
    auto it = full.metadata.find("manifest_path");
    if (it != full.metadata.end() && !it->second.empty()) return it->second;
    if (isPlaceholderAgentName(full.agentName)) return {};
    std::string err;
    std::string found = catalog::resolveAgent(full.agentName, "", &err);
    if (found.empty()) {
        // config/agents (hub launchable) is not always on catalog roots.
        namespace fs = std::filesystem;
        fs::path cfg = fs::current_path() / "config" / "agents" / full.agentName / "agent.yml";
        std::error_code ec;
        if (fs::is_regular_file(cfg, ec)) found = fs::absolute(cfg).string();
    }
    return found;
}

// Clear the way for the selected session: false when there is nothing more to
// do, because it was open already or can't be opened.
inline bool MainScene::makeWayForSelected() {
    auto& dash = model_->dashboard;
    const auto* sel = dash.selectedSession();
    if (!sel) {
        dash.flashNotice("no session selected");
        return false;
    }
    if (!model_->live) {
        if (!agentBusy()) return true;
        if (!model_->activeSessionId.empty() && sel->id == model_->activeSessionId) {
            model_->requestRoute(PendingRoute::Agent);
            return false;
        }
        dash.flashNotice("live turn on " + suffix(model_->activeSessionId) +
                         " — stop (x) before resuming another session");
        return false;
    }
    if (model_->live->show(sel->id)) {
        model_->requestRoute(PendingRoute::Agent);
        return false;
    }
    // A sub-agent's record belongs to its parent while that one is open: a
    // second agent on the same file would write over it.
    if (!sel->parentId.empty() && model_->live->state(sel->parentId) != LiveState::None) {
        const std::string name = sel->subName;
        model_->live->show(sel->parentId);
        if (!name.empty()) model_->enterSubAgent(name);
        model_->requestRoute(PendingRoute::Agent);
        return false;
    }
    std::string err;
    try {
        const Session full = session::SessionManager().load(sel->id);
        const std::string manifest = sessionManifest(full);
        if (manifest.empty() && !isPlaceholderAgentName(full.agentName) && full.agentName != model_->agentName)
            err = "no manifest for agent " + full.agentName;
        else if (full.id.empty())
            err = "session not found";
        else if (model_->live->fresh(manifest, err))
            return true;
    } catch (const std::exception& e) {
        err = e.what();
    }
    dash.flashNotice("not opened: " + err);
    return false;
}

inline void MainScene::resumeSelectedSession() {
    if (!model_->rootAgent) {
        model_->dashboard.flashNotice("agent runtime unavailable");
        return;
    }
    if (!makeWayForSelected()) return;
    model_->drain(bridge());  // the last turn's ending belongs to the session it ran in
    // Apply session CWD on resume — operator can change CWD setting, hit
    // resume, and tools in the resumed session inherit the new process CWD.
    std::string cwd = applySessionCwd();
    if (!model_->sessionCwd.empty()) {
        if (cwd.empty()) {
            model_->dashboard.flashNotice(
                "cwd · invalid path, resumed in process CWD");
        } else {
            model_->dashboard.flashNotice("cwd · " + cwd);
        }
    }
    session::SessionManager sessions;
    auto result = model::resumeDashboardSession(
        model_->dashboard, sessions,
        [&](const std::string& id) {
            model_->rootAgent->loadSession(id);
            // Subagent history lives in the state checkpoint, not session.records.
            // Without this, ↳ enter after hub resume shows empty nested chats.
            model_->rootAgent->loadStateCheckpoint(id);
        });
    if (!result.ok) {
        model_->dashboard.flashNotice(result.notice);
        return;
    }
    // loadSession may have repaired records:[] from the state
    // checkpoint into agent.history_ + re-saved the session file.
    // Prefer re-reading the session so the chat UI gets the same
    // rows the agent will use for the next turn.
    std::vector<SessionRecord> records = std::move(result.records);
    if (records.empty() && sessions.exists(result.sessionId)) {
        try {
            records = sessions.load(result.sessionId).records;
        } catch (...) {
        }
    }
    // Prefer full session (ui_timeline) so resume matches live chat.
    Session full;
    try {
        if (sessions.exists(result.sessionId))
            full = sessions.load(result.sessionId);
    } catch (...) {
    }
    if (full.records.empty() && !records.empty()) full.records = records;
    if (full.records.empty() && model_->rootAgent) {
        const auto lines = model_->rootAgent->historySnapshot();
        for (const auto& h : *lines) {
            SessionRecord rec;
            if (h.rfind("User: ", 0) == 0) {
                rec.role = SessionRecord::USER;
                rec.content = h.substr(6);
            } else if (h.rfind("Agent: ", 0) == 0) {
                rec.role = SessionRecord::AGENT;
                rec.content = h.substr(7);
            } else if (h.rfind("System: ", 0) == 0) {
                rec.role = SessionRecord::SYSTEM;
                rec.content = h.substr(8);
            } else {
                continue;
            }
            full.records.push_back(std::move(rec));
        }
    }
    model_->loadSessionUi(full);
    // Prefer session identity (agent/provider/model). If the session points at a
    // different manifest than the live agent, hot-swap so hub resume matches -c.
    {
        const std::string wantManifest = sessionManifest(full);
        const bool livePlaceholder =
            isPlaceholderAgentName(model_->agentName) ||
            model_->activeManifestPath.empty();
        const bool identityMismatch =
            (!wantManifest.empty() && wantManifest != model_->activeManifestPath) ||
            (!isPlaceholderAgentName(full.agentName) &&
             full.agentName != model_->agentName);
        // With LiveSessions the right agent is in place already.
        if (!model_->live && (identityMismatch || (livePlaceholder && !wantManifest.empty()))) {
            // Full rebuild via repl tick so tools/prompts match the session agent.
            if (wantManifest.empty()) {
                model_->dashboard.flashNotice(
                    "resume failed — no manifest for agent " + full.agentName);
                return;
            }
            if (model_->running) {
                model_->dashboard.flashNotice(
                    "live turn — stop before resume onto another agent");
                return;
            }
            model_->pendingResumeSessionId = result.sessionId;
            model_->pendingLaunchManifest = wantManifest;
            model_->agentName = full.agentName.empty() ? model_->agentName : full.agentName;
            model_->agentProvider = full.provider;
            model_->agentModel = full.model;
            model_->dashboard.flashNotice("resuming · " + full.agentName);
            return;  // repl builds agent then loads session
        }
        if (!full.agentName.empty()) model_->agentName = full.agentName;
        if (!full.model.empty()) model_->agentModel = full.model;
        if (!full.provider.empty()) model_->agentProvider = full.provider;
        // Same-manifest resume: apply session engine onto the live agent.
        if (model_->rootAgent) {
            const auto& c = model_->rootAgent->config();
            if (model_->agentName.empty() && !c.name.empty()) model_->agentName = c.name;
            if (model_->agentModel.empty() && !c.model.empty()) model_->agentModel = c.model;
            if (model_->agentProvider.empty() && !c.provider.empty())
                model_->agentProvider = c.provider;
            if (!full.provider.empty() && !full.model.empty() &&
                (c.provider != full.provider || c.model != full.model)) {
                auto p = providers::createProvider(full.provider, full.model);
                if (p) {
                    p->setQuietLogs(true);
                    model_->rootAgent->setProvider(p, full.provider, full.model);
                }
            }
        }
    }
    model_->reannotateDrillable();
    model_->activeSessionId = result.sessionId;
    model_->requestRoute(PendingRoute::Agent);
}

inline void MainScene::createSession() {
    if (!model_->rootAgent) {
        model_->dashboard.flashNotice("agent runtime unavailable");
        return;
    }
    // A session of its own, with its own agent: the one that is open stays open,
    // and goes on if it was running.
    if (model_->live) {
        std::string err;
        if (!model_->live->fresh("", err)) {
            model_->dashboard.flashNotice("no new session: " + err);
            return;
        }
    } else if (agentBusy()) {
        model_->dashboard.flashNotice("live turn on " + suffix(model_->activeSessionId) +
                                      " — stop (x / Ctrl-C) before creating a new session");
        return;
    }
    model_->drain(bridge());  // the last turn's ending belongs to the session it ran in
    // Apply session CWD before the session is born — every tool it spawns
    // (exec, fs_*, etc.) inherits the new process CWD.
    std::string cwd = applySessionCwd();
    if (!model_->sessionCwd.empty()) {
        if (cwd.empty()) {
            model_->dashboard.flashNotice(
                "cwd · invalid path, session created in " + std::string("process CWD"));
        } else {
            model_->dashboard.flashNotice("cwd · " + cwd);
        }
    }
    session::SessionManager sessions;
    auto result = model::createDashboardSession(
        model_->dashboard, sessions, model_->rootAgent->name(),
        nonempty(model_->agentModel, cfg_.model),
        nonempty(model_->agentProvider, cfg_.provider),
        [&] { model_->rootAgent->clearHistory(); });
    if (!result.ok) {
        model_->dashboard.flashNotice(result.notice);
        return;
    }
    model_->clearTranscript();
    model_->activeSessionId = result.sessionId;
    model_->dashboard.armedSessionId = result.sessionId;
    model_->dashboard.armedAgent = model_->rootAgent->name();
    model_->dashboard.armedModel = nonempty(model_->agentModel, cfg_.model);
    model_->dashboard.refreshSessions(session::SessionManager(), model_->globalSessions);
    model_->requestRoute(PendingRoute::Agent);
}

// Send what was typed on Home. Idle: a new session, and the chat opens on it.
// Mid-turn: it steers the running turn, same as typing it in the chat. Shell
// escapes and slash commands belong to the chat, so they open there unsent.
inline void MainScene::submitHomePrompt() {
    std::string& text = model_->composer.value;
    const size_t a = text.find_first_not_of(" \n\t");
    if (a == std::string::npos) return;
    if (!model_->running) {
        const std::string keep = std::exchange(text, {});  // it goes along, not stays behind
        createSession();  // arms the session and routes to the chat
        text = keep;
        if (model_->pendingRoute != PendingRoute::Agent) return;  // refused
        model_->composer.cursor = static_cast<int>(keep.size());
    } else {
        model_->requestRoute(PendingRoute::Agent);
    }
    // Whoever typed here keeps typing there.
    model_->timelineFocus = false;
    model_->composer.focused = true;
    if (text[text.find_first_not_of(" \n\t")] != '/' && text[text.find_first_not_of(" \n\t")] != '!')
        model_->submitComposer();
}

// x: end the selected session's turn and keep the session. Deleting is d d,
// nothing else.
inline void MainScene::stopSelectedTurn() {
    auto& dash = model_->dashboard;
    const auto* sel = dash.selectedSession();
    const LiveState state = sel ? model_->liveState(sel->id) : LiveState::None;
    if (!isBusy(state)) {
        dash.flashNotice(sel ? "that session isn't running" : "no session selected");
        return;
    }
    if (model_->live) {
        model_->live->stop(sel->id);
    } else {
        bridge().cancelAllAsks();
        if (model_->rootAgent) model_->rootAgent->requestStop(RunStopKind::Operator);
        model_->status = "cancelling";
    }
    dash.flashNotice("stopping the turn, the session stays");
}

// d d on the session that is open: drop its file and its transcript. Never
// under a running turn: the worker saves when it ends and would bring the file
// back, so that one is stopped first.
inline void MainScene::deleteOpenSession() {
    const std::string id = model_->activeSessionId;
    const auto* sel = model_->dashboard.selectedSession();
    const std::string name = sel ? sessionLabel(*sel) : suffix(id);
    if (agentBusy()) {
        model_->dashboard.flashNotice("not deleted, it is still running. x stops it");
        return;
    }
    try {
        model_->drain(bridge());
        // Flush the coalesced ui_timeline write before the remove, or it can
        // put the file back.
        session::AsyncUiTimelineWriter::instance().flush();
        session::SessionManager sessions;
        sessions.remove(id);
        model_->activeSessionId.clear();
        session::activeSession().clear();
        model_->pendingSubmit.clear();
        if (model_->rootAgent) model_->rootAgent->clearHistory();
        model_->clearTranscript();
        model_->status = "ready";
        model_->dashboard.refreshSessions(sessions);
        model_->dashboard.flashNotice("deleted " + name);
    } catch (const std::exception& e) {
        model_->dashboard.flashNotice(std::string("delete failed: ") + e.what());
    }
}

inline void MainScene::forkSelectedSession() {
    const auto* sel = model_->dashboard.selectedSession();
    if (!sel) {
        model_->dashboard.flashNotice("no session selected");
        return;
    }
    try {
        session::SessionManager sessions;
        if (!sessions.exists(sel->id)) {
            model_->dashboard.flashNotice("session missing on disk");
            return;
        }
        std::string newId = session::mintSessionId();
        std::string title = sel->title.empty() ? ("fork of " + suffix(sel->id))
                                              : (sel->title + " (fork)");
        Session fork = session::forkSession(sessions, sel->id, newId, title);
        model_->dashboard.refreshSessions(sessions);
        // Select the new fork.
        for (int i = 0; i < static_cast<int>(model_->dashboard.sessions.size()); ++i) {
            if (model_->dashboard.sessions[static_cast<size_t>(i)].id == fork.id) {
                model_->dashboard.sessionIndex = i;
                break;
            }
        }
        model_->dashboard.flashNotice("forked " + suffix(sel->id) + " → " + suffix(fork.id) +
            (fork.uiTimelineJson.empty() ? " (records only)" : " (ui timeline)"));
    } catch (const std::exception& e) {
        model_->dashboard.flashNotice(std::string("fork failed: ") + e.what());
    }
}

inline void MainScene::retitleSelectedSession() {
    const auto* sel = model_->dashboard.selectedSession();
    if (!sel) {
        model_->dashboard.flashNotice("no session selected");
        return;
    }
    try {
        session::SessionManager sessions;
        Session s = sessions.load(sel->id);
        if (s.id.empty()) {
            model_->dashboard.flashNotice("session missing on disk");
            return;
        }
        // Prefer first user record as title; if already titled, clear (toggle).
        std::string next;
        if (sel->title.empty() || sel->title == suffix(sel->id)) {
            for (const auto& rec : s.records) {
                if (rec.role == SessionRecord::USER && !rec.content.empty()) {
                    next = rec.content;
                    auto nl = next.find('\n');
                    if (nl != std::string::npos) next = next.substr(0, nl);
                    if (next.size() > 48) next = next.substr(0, 45) + "...";
                    break;
                }
            }
            if (next.empty()) next = "session " + suffix(sel->id);
        } else {
            next.clear();  // clear custom title → fall back to prompt/id
        }
        if (!session::setSessionTitle(sessions, sel->id, next)) {
            model_->dashboard.flashNotice("title update failed");
            return;
        }
        model_->dashboard.refreshSessions(sessions);
        model_->dashboard.flashNotice(next.empty() ? ("cleared title on " + suffix(sel->id))
                         : ("titled " + suffix(sel->id) + " → " + next));
    } catch (const std::exception& e) {
        model_->dashboard.flashNotice(std::string("title failed: ") + e.what());
    }
}

inline void MainScene::exportSelectedSession() {
    // Vet-fix smarter export: portable .json via SessionManager::exportToFile
    // rather than dumping raw. Path is well-known: /tmp/leviathan-session-<id>.json.
    // Falls back to a notice if anything stalls so the operator can recover.
    const auto* sel = model_->dashboard.selectedSession();
    if (!sel) {
        model_->dashboard.flashNotice("no session selected");
        return;
    }
    try {
        session::SessionManager sessions;
        std::string path = "/tmp/leviathan-session-" + sel->id + ".json";
        if (sessions.exportToFile(sel->id, path)) {
            model_->dashboard.flashNotice("exported → " + path);
        } else {
            model_->dashboard.flashNotice("export failed (empty/loadable?): " + sel->id);
        }
    } catch (const std::exception& e) {
        model_->dashboard.flashNotice(std::string("export error: ") + e.what());
    }
}

inline void MainScene::archiveSelectedSession() {
    const auto* sel = model_->dashboard.selectedSession();
    if (!sel) {
        model_->dashboard.flashNotice("no session selected");
        return;
    }
    const std::string id = sel->id;
    if (model_->dashboard.showArchivedSessions) {
        model_->dashboard.flashNotice("already in archived view");
        return;
    }
    if (id == model_->dashboard.armedSessionId) {
        model_->dashboard.armedSessionId.clear();
        session::SessionManager sessions;
        model_->dashboard.refreshSessions(sessions, model_->globalSessions);
        model_->dashboard.flashNotice("discarded armed session " + id);
        return;
    }
    const bool liveActive = (model_->activeSessionId == id);
    if (isBusy(model_->liveState(id))) {
        model_->dashboard.flashNotice("not archived, it is still running. x stops it");
        return;
    }
    if (!liveActive && model_->live) model_->live->drop(id);
    try {
        session::AsyncUiTimelineWriter::instance().flush();
        session::SessionManager sessions;
        const bool ok = sessions.archive(id);
        if (!ok) {
            model_->dashboard.flashNotice("archive failed: " + id + " (not found)");
            return;
        }
        if (liveActive) {
            model_->activeSessionId.clear();
            session::activeSession().clear();
            model_->pendingSubmit.clear();
            if (model_->rootAgent) model_->rootAgent->clearHistory();
            model_->clearTranscript();
        }
        const std::string keep =
            model_->dashboard.selectedSession() ? model_->dashboard.selectedSession()->id
                                                : std::string();
        model_->dashboard.pendingSessionCursorId = keep;
        model_->dashboard.refreshSessions(sessions, model_->globalSessions);
        model_->dashboard.flashNotice("archived " + id + " · restorable in archived view (v)");
    } catch (const std::exception& e) {
        model_->dashboard.flashNotice(std::string("archive failed: ") + e.what());
    }
}

inline void MainScene::restoreSelectedSession() {
    const auto* sel = model_->dashboard.selectedSession();
    if (!sel) {
        model_->dashboard.flashNotice("no archived session selected");
        return;
    }
    try {
        session::SessionManager sessions;
        const std::string id = sel->id;
        if (!sessions.restore(id)) {
            model_->dashboard.flashNotice(
                "restore failed: " + id + " (active copy exists or archive missing)");
            return;
        }
        model_->dashboard.refreshSessions(sessions, model_->globalSessions);
        model_->dashboard.flashNotice("restored " + id + " to active sessions");
    } catch (const std::exception& e) {
        model_->dashboard.flashNotice(std::string("restore failed: ") + e.what());
    }
}

inline void MainScene::deleteSelectedSession() {
    const auto* sel = model_->dashboard.selectedSession();
    if (!sel) {
        model_->dashboard.flashNotice("no session selected");
        return;
    }
    std::string id = sel->id;
    if (model_->activeSessionId == id) {
        deleteOpenSession();
        return;
    }
    const std::string name = sessionLabel(*sel);
    if (isBusy(model_->liveState(id))) {
        model_->dashboard.flashNotice("not deleted, it is still running. x stops it");
        return;
    }
    if (model_->live && model_->live->state(id) != LiveState::None) {
        model_->live->drop(id);
        session::AsyncUiTimelineWriter::instance().flush();
    }
    // Lazy-armed session (not on disk yet): just discard the arm.
    if (model_->dashboard.armedSessionId == id) {
        model_->dashboard.armedSessionId.clear();
        session::SessionManager sessions;
        model_->dashboard.refreshSessions(sessions);
        model_->dashboard.flashNotice("discarded armed session " + suffix(id));
        return;
    }
    try {
        session::SessionManager sessions;
        sessions.remove(id);
        // Clamp selector if we just shrank the list.
        model_->dashboard.sessionIndex =
            std::max(0, std::min(model_->dashboard.sessionIndex,
                                 static_cast<int>(model_->dashboard.sessions.size()) - 1));
        model_->dashboard.refreshSessions(sessions);
        model_->dashboard.flashNotice("deleted " + name);
    } catch (const std::exception& e) {
        model_->dashboard.flashNotice(std::string("delete failed: ") + e.what());
    }
}



inline std::string manifestModulePathFor(const catalog::ManifestEntry& e) {
    namespace fs = std::filesystem;
    fs::path p(e.path);
    const std::string fn = p.filename().string();
    if (fn == "agent.yml" || fn == "agent.yaml" || fn == "tool.yml" || fn == "tool.yaml" ||
        fn == "feed.yml" || fn == "feed.yaml" || fn == "relic.yml" || fn == "relic.yaml" ||
        fn == "workflow.yml" || fn == "workflow.yaml" || fn == "command.yml" ||
        fn == "command.yaml" || fn == "SKILL.md")
        return p.parent_path().string();
    return p.string();
}

inline void MainScene::exportSelectedManifest() {
    namespace fs = std::filesystem;
    const auto* sel = model_->dashboard.selectedManifest();
    if (!sel) {
        model_->dashboard.flashNotice("no manifest selected");
        return;
    }
    std::error_code ec;
    const fs::path src(manifestModulePathFor(*sel));
    if (!fs::exists(src, ec)) {
        model_->dashboard.flashNotice("export failed — module path missing");
        return;
    }
    fs::path base = fs::current_path(ec) / "exported-manifests" /
                    fs::path(src).filename();
    fs::path dest = base;
    int n = 1;
    while (fs::exists(dest, ec)) dest = base.string() + "-" + std::to_string(n++);
    fs::create_directories(dest.parent_path(), ec);
    if (fs::is_directory(src, ec))
        fs::copy(src, dest, fs::copy_options::recursive, ec);
    else
        fs::copy_file(src, dest, ec);
    if (ec) {
        model_->dashboard.flashNotice("export failed: " + ec.message());
        return;
    }
    model_->dashboard.flashNotice("exported " + sel->kind + ":" + sel->name + " → " +
                                  dest.string());
}

inline void MainScene::archiveSelectedManifest() {
    namespace fs = std::filesystem;
    const auto* sel = model_->dashboard.selectedManifest();
    if (!sel) {
        model_->dashboard.flashNotice("no manifest selected");
        return;
    }
    std::error_code ec;
    const fs::path src(manifestModulePathFor(*sel));
    const fs::path root(sel->manifestsRoot);
    if (root.empty() || !fs::exists(src, ec) || src.string().rfind(root.string(), 0) != 0) {
        model_->dashboard.flashNotice("archive refused — not in a writable manifests root");
        return;
    }
    fs::path trashDir = root / ".trash";
    fs::path dest = trashDir / src.filename();
    int n = 1;
    while (fs::exists(dest, ec))
        dest = trashDir / (src.filename().string() + "-" + std::to_string(n++));
    fs::create_directories(trashDir, ec);
    fs::rename(src, dest, ec);
    if (ec) {
        model_->dashboard.flashNotice("archive failed: " + ec.message());
        return;
    }
    // Copy identity BEFORE refresh — sel points into dash.manifests and is
    // invalidated by refreshManifests (dangling pointer crashed the hub).
    const std::string kind = sel->kind;
    const std::string name = sel->name;
    catalog::invalidateManifestCache();
    model_->dashboard.pendingManifestArchivePath.clear();
    model_->dashboard.refreshManifests();
    model_->dashboard.flashNotice("archived " + kind + ":" + name +
                                  " → .trash (recoverable)");
}


inline void MainScene::importManifestFromPath(const std::string& source) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path src = source;
    if (src.string().rfind("~/", 0) == 0)
        src = fs::path(catalog::expandHome(src.string()));
    if (!fs::exists(src, ec)) {
        model_->dashboard.flashNotice("import failed — path not found: " + source);
        return;
    }
    fs::path manifestFile = src;
    if (fs::is_directory(src, ec)) {
        manifestFile.clear();
        for (const char* fn : {"agent.yml", "agent.yaml", "tool.yml", "tool.yaml",
                               "feed.yml", "feed.yaml", "relic.yml", "relic.yaml",
                               "workflow.yml", "workflow.yaml", "command.yml",
                               "command.yaml", "SKILL.md"}) {
            if (fs::exists(src / fn, ec)) {
                manifestFile = src / fn;
                break;
            }
        }
        if (manifestFile.empty()) {
            model_->dashboard.flashNotice("import failed — no manifest file in directory");
            return;
        }
    }
    const std::string kind = ManifestLoader::detectKind(manifestFile.string());
    if (kind.empty()) {
        model_->dashboard.flashNotice("import failed — cannot detect manifest kind");
        return;
    }
    std::string subdir = "other";
    if (kind == "agent") subdir = "agents";
    else if (kind == "tool") subdir = "tools";
    else if (kind == "feed") subdir = "feeds";
    else if (kind == "relic") subdir = "relics";
    else if (kind == "workflow") subdir = "workflows";
    else if (kind == "command") subdir = "commands";
    else if (kind == "skill") subdir = "skills";
    else if (kind == "prompt") subdir = "prompts";
    else if (kind == "harness") subdir = "harness";
    std::string targetRoot;
    auto roots = catalog::manifestsSearchRoots("");
    if (!roots.empty()) targetRoot = roots.front().first;
    if (targetRoot.empty()) targetRoot = (fs::current_path(ec) / "manifests").string();
    fs::path dest;
    const std::string fn = manifestFile.filename().string();
    const bool standardFile =
        fn == "agent.yml" || fn == "agent.yaml" || fn == "tool.yml" || fn == "tool.yaml" ||
        fn == "feed.yml" || fn == "feed.yaml" || fn == "relic.yml" || fn == "relic.yaml" ||
        fn == "workflow.yml" || fn == "workflow.yaml" || fn == "command.yml" ||
        fn == "command.yaml" || fn == "SKILL.md";
    if (fs::is_directory(src, ec)) {
        std::string mod = src.filename().string();
        fs::path base = fs::path(targetRoot) / subdir / mod;
        dest = base;
        int n = 2;
        while (fs::exists(dest, ec)) dest = base.string() + "-imported" + (n > 2 ? "-" + std::to_string(n) : "");
        fs::create_directories(dest.parent_path(), ec);
        fs::copy(src, dest, fs::copy_options::recursive, ec);
    } else if (standardFile) {
        std::string mod = src.parent_path().filename().string();
        fs::path base = fs::path(targetRoot) / subdir / mod;
        dest = base / fn;
        int n = 2;
        while (fs::exists(dest, ec)) {
            fs::path b2 = base;
            b2 += "-imported" + (n > 2 ? "-" + std::to_string(n) : "");
            dest = b2 / fn;
            ++n;
        }
        fs::create_directories(dest.parent_path(), ec);
        fs::copy_file(src, dest, fs::copy_options::overwrite_existing, ec);
    } else {
        fs::path base = fs::path(targetRoot) / subdir / src.filename();
        dest = base;
        int n = 2;
        while (fs::exists(dest, ec)) dest = base.string() + "-imported" + (n > 2 ? "-" + std::to_string(n) : "");
        fs::create_directories(dest.parent_path(), ec);
        fs::copy_file(src, dest, fs::copy_options::overwrite_existing, ec);
    }
    if (ec) {
        model_->dashboard.flashNotice("import failed: " + ec.message());
        return;
    }
    catalog::invalidateManifestCache();
    model_->dashboard.refreshManifests();
    model_->dashboard.flashNotice("imported " + kind + " module → " + dest.string());
}

}  // namespace leviathan::ui::scenes
