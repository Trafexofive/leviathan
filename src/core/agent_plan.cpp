// Agent plan/todo state + context introspection tools.
#include "agent.hpp"

#include <algorithm>
#include <sstream>

#include "../providers/generic_openai.hpp"

namespace leviathan {

namespace {

const char* kPlanStatuses[] = {"todo", "doing", "done", "blocked"};

bool validPlanStatus(const std::string& s) {
    for (const char* v : kPlanStatuses)
        if (s == v) return true;
    return false;
}

Json::Value planToJson(const AgentPlanState& p) {
    Json::Value root(Json::objectValue);
    root["title"] = p.title;
    root["summary"] = p.summary;
    Json::Value steps(Json::arrayValue);
    for (const auto& st : p.steps) {
        Json::Value sj(Json::objectValue);
        sj["text"] = st.text;
        sj["status"] = st.status;
        Json::Value subs(Json::arrayValue);
        for (const auto& sub : st.subs) {
            Json::Value x(Json::objectValue);
            x["text"] = sub.text;
            x["status"] = sub.status;
            subs.append(x);
        }
        sj["subs"] = subs;
        steps.append(sj);
    }
    root["steps"] = steps;
    return root;
}

AgentPlanState planFromJson(const Json::Value& root) {
    AgentPlanState p;
    if (!root.isObject()) return p;
    p.title = root.get("title", "").asString();
    p.summary = root.get("summary", "").asString();
    if (root.isMember("steps") && root["steps"].isArray()) {
        for (const auto& sj : root["steps"]) {
            AgentPlanStep st;
            if (sj.isString()) {
                st.text = sj.asString();
            } else {
                st.text = sj.get("text", "").asString();
                st.status = sj.get("status", "todo").asString();
                if (sj.isMember("subs") && sj["subs"].isArray()) {
                    for (const auto& x : sj["subs"]) {
                        AgentPlanSubItem sub;
                        if (x.isString()) sub.text = x.asString();
                        else {
                            sub.text = x.get("text", "").asString();
                            sub.status = x.get("status", "todo").asString();
                        }
                        if (!sub.text.empty()) st.subs.push_back(std::move(sub));
                    }
                }
            }
            if (!st.text.empty()) {
                if (!validPlanStatus(st.status)) st.status = "todo";
                for (auto& sub : st.subs)
                    if (!validPlanStatus(sub.status)) sub.status = "todo";
                p.steps.push_back(std::move(st));
            }
        }
    }
    return p;
}

void planTreeText(const AgentPlanState& p, std::ostringstream& out,
                  Json::Value* counts = nullptr) {
    int todo = 0, doing = 0, done = 0, blocked = 0;
    auto bump = [&](const std::string& st) {
        if (st == "doing") ++doing;
        else if (st == "done") ++done;
        else if (st == "blocked") ++blocked;
        else ++todo;
    };
    if (!p.title.empty()) out << "title: " << p.title << "\n";
    if (!p.summary.empty()) out << "summary: " << p.summary << "\n";
    for (size_t i = 0; i < p.steps.size(); ++i) {
        const auto& st = p.steps[i];
        bump(st.status);
        out << (i + 1) << ". [" << st.status << "] " << st.text << "\n";
        for (size_t j = 0; j < st.subs.size(); ++j) {
            const auto& sub = st.subs[j];
            bump(sub.status);
            out << "   " << (i + 1) << "." << (j + 1) << " [" << sub.status << "] "
                << sub.text << "\n";
        }
    }
    if (counts) {
        (*counts)["todo"] = todo;
        (*counts)["doing"] = doing;
        (*counts)["done"] = done;
        (*counts)["blocked"] = blocked;
        (*counts)["total"] = todo + doing + done + blocked;
    }
}

std::string nextPlanPath(const AgentPlanState& p) {
    // Prefer an explicit "doing" item anywhere (subs before parent path when
    // the parent has sub-items), else first non-done depth-first: unresolved
    // sub-items come before their parent step index.
    for (size_t i = 0; i < p.steps.size(); ++i) {
        for (size_t j = 0; j < p.steps[i].subs.size(); ++j)
            if (p.steps[i].subs[j].status == "doing")
                return std::to_string(i + 1) + "." + std::to_string(j + 1);
    }
    for (size_t i = 0; i < p.steps.size(); ++i)
        if (p.steps[i].status == "doing" && p.steps[i].subs.empty())
            return std::to_string(i + 1);
    for (size_t i = 0; i < p.steps.size(); ++i) {
        if (p.steps[i].status == "done") continue;
        if (!p.steps[i].subs.empty()) {
            for (size_t j = 0; j < p.steps[i].subs.size(); ++j)
                if (p.steps[i].subs[j].status != "done")
                    return std::to_string(i + 1) + "." + std::to_string(j + 1);
        }
        return std::to_string(i + 1);
    }
    for (size_t i = 0; i < p.steps.size(); ++i)
        for (size_t j = 0; j < p.steps[i].subs.size(); ++j)
            if (p.steps[i].subs[j].status != "done")
                return std::to_string(i + 1) + "." + std::to_string(j + 1);
    return {};
}

std::vector<std::string> splitPaths(const std::string& raw) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : raw) {
        if (c == ',' || c == ' ') {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
        } else cur.push_back(c);
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

// Parse "2" or "2.1" (1-indexed).
bool parsePlanPath(const std::string& path, int& step, int& sub) {
    step = -1; sub = 0;
    if (path.empty()) return false;
    size_t dot = path.find('.');
    try {
        if (dot == std::string::npos) {
            step = std::stoi(path) - 1;
        } else {
            step = std::stoi(path.substr(0, dot)) - 1;
            sub = std::stoi(path.substr(dot + 1));  // 1-indexed, 0 = none
            if (sub <= 0) return false;
        }
    } catch (...) {
        return false;
    }
    return step >= 0;
}

}  // namespace

Json::Value Agent::planTodo(const Json::Value& params) {
    std::string action = params.get("action", "list").asString();
    if (action.empty()) action = "list";
    // Snapshot for undo on mutating operations.
    auto pushUndo = [&]() {
        planUndo_.push_back(planToJson(plan_));
        if (planUndo_.size() > 50) planUndo_.erase(planUndo_.begin());
    };
    std::string err;
    auto finish = [&](bool ok, const std::string& msg = {}) -> Json::Value {
        Json::Value r(Json::objectValue);
        r["success"] = ok;
        if (!ok && !msg.empty()) r["error"] = msg;
        else if (!msg.empty()) r["note"] = msg;
        r["title"] = plan_.title;
        r["summary"] = plan_.summary;
        std::ostringstream tree;
        Json::Value counts(Json::objectValue);
        planTreeText(plan_, tree, &counts);
        r["tree"] = tree.str();
        r["counts"] = counts;
        std::string next = nextPlanPath(plan_);
        r["next"] = next;
        if (!next.empty()) {
            int si = 0, sub = 0;
            if (parsePlanPath(next, si, sub) && si >= 0 &&
                si < static_cast<int>(plan_.steps.size())) {
                if (sub == 0) r["next_text"] = plan_.steps[static_cast<size_t>(si)].text;
                else if (sub - 1 < static_cast<int>(plan_.steps[static_cast<size_t>(si)].subs.size()))
                    r["next_text"] =
                        plan_.steps[static_cast<size_t>(si)].subs[static_cast<size_t>(sub - 1)].text;
            }
        }
        r["plan"] = planToJson(plan_);
        return r;
    };

    if (action == "list" || action == "show") {
        return finish(true);
    }
    if (action == "next") {
        Json::Value r = finish(true);
        return r;
    }
    if (action == "submit" || action == "set" || action == "replace") {
        AgentPlanState p = planFromJson(params);
        if (p.title.empty()) p.title = params.get("title", "").asString();
        if (p.summary.empty()) p.summary = params.get("summary", "").asString();
        if (p.steps.empty())
            return finish(false, "steps[] required (array of strings or {text,subs})");
        pushUndo();
        // Preserve existing statuses when replacing text-only steps with same index?
        plan_ = std::move(p);
        return finish(true, "plan submitted");
    }
    if (action == "clear") {
        pushUndo();
        plan_ = AgentPlanState{};
        return finish(true, "plan cleared");
    }
    if (action == "undo") {
        if (planUndo_.empty()) return finish(false, "nothing to undo");
        plan_ = planFromJson(planUndo_.back());
        planUndo_.pop_back();
        return finish(true, "undo applied");
    }
    if (action == "add") {
        std::string text = params.get("text", "").asString();
        if (text.empty()) return finish(false, "text is required");
        std::string path = params.get("path", "").asString();
        if (path.empty()) {
            pushUndo();
            AgentPlanStep st;
            st.text = text;
            st.status = params.get("status", "todo").asString();
            if (!validPlanStatus(st.status)) st.status = "todo";
            plan_.steps.push_back(std::move(st));
            return finish(true, "added step");
        }
        int si = 0, sub = 0;
        if (!parsePlanPath(path, si, sub) || sub != 0)
            return finish(false, "add path must be a step index like \"2\"");
        if (si >= static_cast<int>(plan_.steps.size()))
            return finish(false, "step not found: " + path);
        pushUndo();
        AgentPlanSubItem item;
        item.text = text;
        item.status = params.get("status", "todo").asString();
        if (!validPlanStatus(item.status)) item.status = "todo";
        plan_.steps[static_cast<size_t>(si)].subs.push_back(std::move(item));
        return finish(true, "added sub-item " + path);
    }
    if (action == "edit") {
        std::string path = params.get("path", "").asString();
        std::string text = params.get("text", "").asString();
        if (path.empty() || text.empty())
            return finish(false, "path and text are required");
        int si = 0, sub = 0;
        if (!parsePlanPath(path, si, sub) || si >= static_cast<int>(plan_.steps.size()))
            return finish(false, "unknown plan path: " + path);
        pushUndo();
        if (sub == 0) {
            auto& st = plan_.steps[static_cast<size_t>(si)];
            st.text = text;
            st.status = "todo";
            for (auto& x : st.subs) x.status = "todo";
        } else {
            auto& st = plan_.steps[static_cast<size_t>(si)];
            if (sub - 1 >= static_cast<int>(st.subs.size()))
                return finish(false, "unknown sub-item: " + path);
            st.subs[static_cast<size_t>(sub - 1)].text = text;
            st.subs[static_cast<size_t>(sub - 1)].status = "todo";
        }
        return finish(true, "edited " + path);
    }
    if (action == "mark" || action == "unmark" || action == "status") {
        std::string rawPaths = params.get("path", "").asString();
        std::string status = params.get("status", "").asString();
        if (action == "mark") {
            status = params.get("done", true).asBool() ? "done" : "todo";
        } else if (action == "unmark") {
            status = "todo";
        }
        if (status.empty()) status = "done";
        if (!validPlanStatus(status))
            return finish(false, "status must be todo|doing|done|blocked");
        if (rawPaths.empty()) return finish(false, "path is required");
        auto paths = splitPaths(rawPaths);
        pushUndo();
        for (const auto& path : paths) {
            int si = 0, sub = 0;
            if (!parsePlanPath(path, si, sub) || si >= static_cast<int>(plan_.steps.size()))
                return finish(false, "unknown plan path: " + path);
            if (sub == 0) {
                auto& st = plan_.steps[static_cast<size_t>(si)];
                st.status = status;
                for (auto& x : st.subs) x.status = status;
            } else {
                auto& st = plan_.steps[static_cast<size_t>(si)];
                if (sub - 1 >= static_cast<int>(st.subs.size()))
                    return finish(false, "unknown sub-item: " + path);
                st.subs[static_cast<size_t>(sub - 1)].status = status;
                bool allDone = !st.subs.empty();
                for (const auto& x : st.subs) if (x.status != "done") allDone = false;
                if (allDone) st.status = "done";
                else if (st.status == "done") st.status = "doing";
            }
        }
        return finish(true, action == "status" ? "status updated" : ("marked " + status));
    }
    if (action == "remove" || action == "rm") {
        std::string path = params.get("path", "").asString();
        int si = 0, sub = 0;
        if (!parsePlanPath(path, si, sub) || si >= static_cast<int>(plan_.steps.size()))
            return finish(false, "unknown plan path: " + path);
        pushUndo();
        if (sub == 0) {
            plan_.steps.erase(plan_.steps.begin() + si);
        } else {
            auto& st = plan_.steps[static_cast<size_t>(si)];
            if (sub - 1 >= static_cast<int>(st.subs.size()))
                return finish(false, "unknown sub-item: " + path);
            st.subs.erase(st.subs.begin() + (sub - 1));
        }
        return finish(true, "removed " + path);
    }
    return finish(false, "unknown action: " + action +
                             " (list|next|submit|add|edit|mark|status|remove|undo|clear)");
}

std::string Agent::renderPlanXml() const {
    if (plan_.steps.empty()) return {};
    std::ostringstream tree;
    planTreeText(plan_, tree);
    std::ostringstream out;
    out << "<plan>\n  <description>Current task plan (update via plan_todo; mark items "
           "done; use next path)</description>\n";
    if (!plan_.title.empty()) out << "  <title>" << plan_.title << "</title>\n";
    if (!plan_.summary.empty()) out << "  <summary>" << plan_.summary << "</summary>\n";
    out << "  <steps>\n" << tree.str() << "  </steps>\n";
    std::string next = nextPlanPath(plan_);
    if (!next.empty()) out << "  <next path=\"" << next << "\"/>\n";
    out << "</plan>\n";
    return out.str();
}

Json::Value Agent::contextStatus() const {
    Json::Value r(Json::objectValue);
    r["success"] = true;
    int win = config_.trim.modelContextTokens > 0 ? config_.trim.modelContextTokens : 0;
    if (config_.compaction.modelContextTokens > win) win = config_.compaction.modelContextTokens;
    if (win <= 0)
        win = providers::providerKnownContextWindow(config_.provider, config_.model);
    int promptEst = estimatedPromptTokens();
    r["context_window"] = win;
    r["prompt_tokens_est"] = promptEst;
    if (win > 0) r["used_pct"] = static_cast<double>(promptEst) * 100.0 / static_cast<double>(win);
    r["history_lines"] = static_cast<Json::UInt64>(history_.count());
    r["history_cap"] = config_.effectiveHistoryCap();
    r["tail_cap"] = config_.trim.tailCap > 0 ? config_.trim.tailCap : config_.historyCap;
    r["trim_enabled"] = config_.trim.enabled;
    r["trim_filter"] = config_.trim.filterEnabled;
    r["compaction_enabled"] = config_.compaction.enabled;
    r["compaction_profile"] = config_.compaction.profile;
    int compactArm = config_.compaction.triggerContextTokens;
    r["compact_arm_tokens"] = compactArm;
    r["pins"] = static_cast<Json::UInt64>(pinned_.size());
    r["peeks"] = static_cast<Json::UInt64>(peeking_.size());
    r["protocol_events"] = static_cast<Json::UInt64>(protocol_.size());
    r["session_tokens"] = static_cast<Json::Int64>(sessionTotalTokens());
    r["cost_usd"] = sessionCostUsd();
    r["max_cost_usd"] = config_.maxCostUsd;
    r["runtime_mode"] = config_.runtimeMode;
    r["thinking_level"] = config_.thinkingLevel.empty() ? "off" : config_.thinkingLevel;
    r["iteration"] = liveIteration_.load() > 0 ? liveIteration_.load() : lastIteration();
    r["iteration_cap"] = config_.iterationCap;
    r["last_economy"] = lastEconomyCode();
    if (!lastCompactNote_.empty()) r["last_compact_note"] = lastCompactNote_;
    std::string next = nextPlanPath(plan_);
    if (!next.empty()) r["plan_next"] = next;
    r["plan_items"] = static_cast<Json::UInt64>(plan_.steps.size());
    return r;
}

Json::Value Agent::contextCompact(const Json::Value& params) {
    Json::Value r(Json::objectValue);
    bool fired = applyCtxEconomyInPlace(0, /*force=*/true, lastSessionId_);
    r["success"] = true;
    r["fired"] = fired;
    r["note"] = lastCompactNote_;
    r["economy"] = lastEconomyCode();
    r["history_lines"] = static_cast<Json::UInt64>(history_.size());
    r["prompt_tokens_est"] = estimatedPromptTokens();
    r["instructions_ignored"] = params.isMember("instructions");
    return r;
}

}  // namespace leviathan
