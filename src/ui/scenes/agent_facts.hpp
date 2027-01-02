#pragma once
// What the Agent view (Ctrl-O) shows, read from the running agent.
//
// While a turn runs, its thread changes the history, the plan and the notes
// that contextStatus() reads. So those come from the last time the agent was
// idle, and what moves during a turn comes from atomics and the chat's own rows.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "src/core/agent.hpp"
#include "src/ui/chat/agent_state.hpp"
#include "src/ui/chat/outline.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/ui/scenes/chat_metrics.hpp"

namespace leviathan::ui::scenes {

inline std::string shortCount(long long n) {
    char b[24];
    if (n < 1000) return std::to_string(n);
    std::snprintf(b, sizeof b, n < 10000 ? "%.1fk" : n < 1000000 ? "%.0fk" : "%.1fM", n < 1000000 ? n / 1e3 : n / 1e6);
    return b;
}

inline std::vector<chat::FactGroup> agentFacts(Agent& ag, const ShellModel& m, Json::Value& kept, bool running, int knownWindow) {
    const AgentConfig& c = ag.config();
    if (!running || kept.isNull()) kept = running ? Json::Value(Json::objectValue) : ag.contextStatus();
    const Json::Value& cs = kept;
    auto num = [&](const char* k) { return cs.isMember(k) && cs[k].isNumeric() ? static_cast<long long>(cs[k].asDouble()) : 0ll; };
    auto secs = [](int s) { return s > 0 ? std::to_string(s) + "s" : std::string("no limit"); };
    auto tier = [](const std::string& p, const std::string& mo) { return p.empty() ? std::string("none") : mo.empty() ? p : p + "/" + mo; };
    auto spaced = [](std::string s) { std::replace(s.begin(), s.end(), '_', ' '); return s; };
    auto money = [](double d) {
        char b[32];
        std::snprintf(b, sizeof b, d != 0 && d < .01 ? "$%.4f" : "$%.2f", d);
        return std::string(b);
    };
    std::vector<chat::FactGroup> out;
    auto group = [&](const std::string& t) -> chat::FactGroup& { out.push_back({t, {}, -1.f, {}}); return out.back(); };

    {
        auto& g = group(m.agentName.empty() ? "Agent" : m.agentName);
        g.facts = {{"State", running ? "running" : m.failed ? "the last turn failed" : "idle"}};
        if (!m.atRoot()) g.facts.push_back({"Looking at", m.agentPath.back()});
        const int step = ag.liveIteration() > 0 ? ag.liveIteration() : static_cast<int>(num("iteration"));
        g.facts.push_back({"Step", std::to_string(step) + " of " + std::to_string(c.iterationCap)});
        g.facts.push_back({"Mode", c.runtimeMode + (c.completionPolicy.empty() ? "" : ", ends on " + c.completionPolicy)});
        const double cost = running ? 0 : ag.sessionCostUsd();
        if (!running) g.facts.push_back({"Spent", money(cost) + (c.maxCostUsd > 0 ? " of " + money(c.maxCostUsd) : "") + ", " + shortCount(ag.sessionTotalTokens()) + " tokens"});
        g.facts.push_back({"Session", m.activeSessionId.empty() ? "not saved" : m.activeSessionId});
    }
    {
        auto& g = group("Context");
        const long long win = num("context_window") > 0 ? num("context_window") : knownWindow > 0 ? knownWindow : metrics::kFallbackCtxWindow, used = num("prompt_tokens_est"), arm = c.compaction.triggerContextTokens;
        // The first turn of a session: nothing has been counted yet.
        const bool counted = cs.isMember("prompt_tokens_est");
        if (win > 0 && counted) {
            g.gauge = static_cast<float>(used) / static_cast<float>(win);
            if (arm > 0) g.marks.push_back(static_cast<float>(arm) / static_cast<float>(win));
        }
        if (counted) {
            g.facts.push_back({"In it", "about " + shortCount(used) + (win > 0 ? " of " + shortCount(win) : "") + " tokens"});
            g.facts.push_back({"History", std::to_string(num("history_lines")) + " lines, " + std::to_string(num("history_cap")) + " sent at most"});
        } else {
            g.facts.push_back({"Window", shortCount(win) + " tokens"});
        }
        g.facts.push_back({"Trimming", c.trim.enabled ? "on" : "off"});
        g.facts.push_back({"Compaction", !c.compaction.enabled ? "off" : spaced(c.compaction.profile) + (arm > 0 ? ", from " + shortCount(arm) + " tokens" : "")});
        if (num("pins")) g.facts.push_back({"Pinned", std::to_string(num("pins"))});
        if (num("peeks")) g.facts.push_back({"Peeked at", std::to_string(num("peeks"))});
        const std::string note = cs.get("last_compact_note", "").asString();
        if (!note.empty()) g.facts.push_back({"Last time", note});
        if (running && counted) g.facts.push_back({"", "As it was before this turn"});
    }
    {
        auto& g = group("Engine");
        g.facts = {{"First", tier(c.provider, c.model)},
                   {"Then", tier(c.altTier.provider, c.altTier.model)},
                   {"Last", tier(c.fallbackTier.provider, c.fallbackTier.model)},
                   {"Tries each", std::to_string(c.providerMaxRetries + 1)},
                   {"Thinking", (c.thinkingLevel.empty() ? std::string("off") : c.thinkingLevel) + (c.requireThought ? ", required" : "")}};
        char t[16];
        std::snprintf(t, sizeof t, "%.2g", c.temperature);
        g.facts.push_back({"Temperature", t});
        g.facts.push_back({"Answer", c.maxTokens > 0 ? shortCount(c.maxTokens) + " tokens at most" : "no limit"});
        g.facts.push_back({"Gives up", "after " + secs(c.streamStallTimeoutSec) + " of silence, tools after " + secs(c.actionTimeoutSec)});
    }
    {
        auto& g = group("Last steps");
        const auto v = chat::steps(m.activeRows(), false, false);
        const size_t n = v.size(), from = n > 8 ? n - 8 : 0;
        for (size_t i = from; i < n; ++i) {
            const auto& s = v[i];
            std::string what = s.kind == chat::Step::You ? "You" : s.kind == chat::Step::Answer ? "Answer" : s.kind == chat::Step::Bad ? "Error"
                               : s.name.empty() ? "Note" : s.name;
            std::string about = inkcell::text::truncate(s.about, 64);
            g.facts.push_back({what, (s.live ? "running, " : !s.ok ? "failed, " : "") + about + (s.took.empty() ? "" : ", " + s.took)});
        }
        if (!n) g.facts.push_back({"", "None yet"});
    }
    auto names = [](const std::vector<std::string>& v) {
        std::string s;
        for (const auto& n : v) s += (s.empty() ? "" : ", ") + n;
        return s;
    };
    {
        const auto tools = ag.toolNames();
        group(std::to_string(tools.size()) + (tools.size() == 1 ? " tool" : " tools")).facts = {{"", tools.empty() ? "None" : names(tools)}};
        const auto subs = ag.subAgentNames();
        if (!subs.empty()) group(std::to_string(subs.size()) + (subs.size() == 1 ? " sub-agent" : " sub-agents")).facts = {{"", names(subs)}};
    }
    {
        auto& g = group("Files");
        auto file = [](const std::string& p, const char* none) {
            if (p.empty()) return std::string(none);
            std::string s = std::filesystem::path(p).lexically_normal().string();
            const char* home = std::getenv("HOME");
            if (home && *home && s.rfind(std::string(home) + "/", 0) == 0) s = "~" + s.substr(std::string(home).size());
            // The end of a path is the part that tells them apart.
            while (s.size() > 44 && s.find('/', 4) != std::string::npos) s = "…" + s.substr(s.find('/', 4));
            return s;
        };
        g.facts = {{"Manifest", file(c.manifestPath, "none")},
                   {"Harness", file(c.harnessPath, "built in")},
                   {"System", file(c.systemPromptPath, c.systemPromptText.empty() ? "built in" : "in the manifest")},
                   {"Persona", file(c.personaPath, "none")},
                   {"Sandbox", c.sandboxConfigured ? c.sandboxMode + (c.sandboxImage.empty() ? "" : ", " + c.sandboxImage) : "off"}};
        if (m.manifestPages.size() > 1) {
            std::vector<std::string> pages;
            for (const auto& p : m.manifestPages) pages.push_back(p.name.empty() ? p.kind : p.name);
            g.facts.push_back({"Pages", names(pages)});
        }
    }
    return out;
}

}  // namespace leviathan::ui::scenes
