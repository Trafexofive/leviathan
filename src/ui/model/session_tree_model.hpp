#pragma once
// Read-only session/fork/subagent tree snapshot for the hub Sessions overlay.
#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "src/ui/model/session_host.hpp"
#include "src/session/manager.hpp"

namespace leviathan {
namespace ui {
namespace model {

struct SessionTreeInfo {
    std::vector<std::string> ids;    // parallel to lines (depth-first order)
    std::vector<std::string> lines;
    std::vector<int> depths;
};

inline SessionTreeInfo buildSessionTree(const std::vector<LiveRow>& open = {}) {
    SessionTreeInfo out;
    session::SessionManager manager;
    auto sessions = manager.list();
    if (sessions.empty()) {
        out.lines.push_back("(no saved sessions)");
        return out;
    }
    struct NodeInfo {
        std::string id, title, parent, subName;
        bool subagent = false;
    };
    std::map<std::string, NodeInfo> info;
    for (const auto& s : sessions) {
        NodeInfo n;
        n.id = s.id;
        n.title = s.title;
        n.subagent = s.isSubagent();
        n.subName = s.subName;
        if (n.subagent) n.parent = s.parentId;
        try {
            if (manager.exists(s.id)) {
                auto loaded = manager.load(s.id);
                auto it = loaded.metadata.find("forked_from");
                if (it != loaded.metadata.end() && !it->second.empty())
                    n.parent = it->second;
                auto nt = loaded.metadata.find("name");
                if (nt != loaded.metadata.end() && !nt->second.empty())
                    n.title = nt->second;
            }
        } catch (...) {
        }
        info[s.id] = std::move(n);
    }
    std::map<std::string, std::vector<std::string>> kids;
    std::vector<std::string> roots;
    for (const auto& [id, n] : info) {
        if (!n.parent.empty() && info.count(n.parent) && n.parent != id)
            kids[n.parent].push_back(id);
        else
            roots.push_back(id);
    }
    auto byId = [&](const std::string& a, const std::string& b) {
        const auto& na = info[a];
        const auto& nb = info[b];
        if (na.title != nb.title) return na.title < nb.title;
        return a < b;
    };
    std::sort(roots.begin(), roots.end(), byId);
    for (auto& [_, v] : kids) std::sort(v.begin(), v.end(), byId);

    std::set<std::string> visited;
    std::function<void(const std::string&, int, const std::string&, bool)> walk =
        [&](const std::string& id, int depth, const std::string& prefix, bool last) {
            if (!visited.insert(id).second || out.lines.size() >= 120) return;
            const auto& n = info[id];
            std::string branch;
            if (depth > 0) branch = prefix + (last ? "└─ " : "├─ ");
            std::string line = branch;
            const bool isOpen = std::any_of(open.begin(), open.end(), [&](const LiveRow& r) { return r.id == id; });
            line += isOpen ? "● " : "○ ";
            line += id;
            if (n.subagent) line += " [sub:" + n.subName + "]";
            if (!n.title.empty()) line += "  · " + n.title;
            out.ids.push_back(id);
            out.lines.push_back(std::move(line));
            out.depths.push_back(depth);
            auto kit = kids.find(id);
            if (kit == kids.end()) return;
            std::string nextPrefix = prefix + (depth > 0 ? (last ? "   " : "│  ") : "");
            for (size_t i = 0; i < kit->second.size(); ++i)
                walk(kit->second[i], depth + 1, nextPrefix, i + 1 == kit->second.size());
        };
    for (size_t i = 0; i < roots.size(); ++i)
        walk(roots[i], 0, "", i + 1 == roots.size());
    for (const auto& [id, _] : info)
        if (!visited.count(id)) walk(id, 0, "", true);
    return out;
}

}  // namespace model
}  // namespace ui
}  // namespace leviathan
