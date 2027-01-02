#pragma once
// A finished turn in one line: what you asked, a line on how it went, the
// answer. The steps between are still there; opening the line shows them.
// The newest turn is never folded, so you see work as it happens and after.

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "src/ui/model/timeline_codec.hpp"

namespace leviathan::ui {

struct TurnFold {
    int user = -1;             // the prompt that started it
    int first = 0, last = -1;  // the rows between the prompt and the answer
    std::string says;
};

inline std::string foldSays(int calls, int failed, int edits, int children, uint64_t ms) {
    std::string out;
    auto add = [&](const std::string& s) { out += (out.empty() ? "" : "  ·  ") + s; };
    auto many = [](int n, const char* one, const char* more) { return std::to_string(n) + " " + (n == 1 ? one : more); };
    if (calls) add(many(calls, "call", "calls"));
    else add("Thinking");
    if (failed) add(std::to_string(failed) + " failed");
    if (edits) add(many(edits, "edit", "edits"));
    if (children) add(many(children, "agent", "agents"));
    if (ms >= 1000) {
        char b[24];
        const unsigned long long s = ms / 1000;
        if (s < 60) std::snprintf(b, sizeof b, "%.1fs", static_cast<double>(ms) / 1000.0);
        else std::snprintf(b, sizeof b, "%llum %llus", s / 60, s % 60);
        add(b);
    }
    return out;
}

// Turns that can fold, oldest first, opened ones included.
template <typename Rows>
std::vector<TurnFold> turnFolds(const Rows& rows, bool thoughtsShown) {
    std::vector<TurnFold> out;
    const int n = static_cast<int>(rows.size());
    auto at = [&](int i) -> const TimelineRow& { return rows[static_cast<size_t>(i)]; };
    int user = -1;
    for (int i = 0; i < n; ++i) {
        if (at(i).kind != TimelineKind::User) continue;
        if (user >= 0) {
            // The answer stays; without one, whatever the turn ended on does.
            int keep = i;
            for (int k = i; k-- > user + 1 && keep == i;)
                if (at(k).kind == TimelineKind::Final || at(k).kind == TimelineKind::Response) keep = k;
            if (keep == i)
                for (int k = i; k-- > user + 1 && keep == i;)
                    if (at(k).kind == TimelineKind::Error || at(k).kind == TimelineKind::Status) keep = k;
            TurnFold f;
            f.user = user, f.first = user + 1, f.last = keep - 1;
            int calls = 0, failed = 0, edits = 0, children = 0, shown = 0;
            uint64_t from = 0, to = 0;
            for (int k = f.first; k <= f.last; ++k) {
                const TimelineRow& r = at(k);
                if (r.kind == TimelineKind::Action) {
                    ++calls;
                    edits += r.actionName == "fs_write" || r.actionName == "apply_patch";
                    children += r.actionType == "agent";
                }
                failed += r.kind == TimelineKind::Error || (r.kind == TimelineKind::Result && !r.ok);
                shown += r.kind != TimelineKind::Stream && (r.kind != TimelineKind::Thought || thoughtsShown);
                if (r.startMs && (!from || r.startMs < from)) from = r.startMs;
                to = std::max(to, r.lastMs);
            }
            if (shown) {
                f.says = foldSays(calls, failed, edits, children, from && to > from ? to - from : 0);
                out.push_back(f);
            }
        }
        user = i;
    }
    return out;
}

}  // namespace leviathan::ui
