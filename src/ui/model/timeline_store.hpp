#pragma once
#include <chrono>
// =============================================================================
// TimelineStore — pure row storage + protocol index map (foundation F3).
// No Surface, no Agent*, no rebuildViews. Callers apply projection after.
// =============================================================================

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <set>
#include <string>
#include <vector>

#include "src/ui/model/timeline_codec.hpp"
#include "src/ui/text/sanitize.hpp"

namespace leviathan::ui {

struct TimelineStore {
    std::deque<TimelineRow> rootRows;
    std::deque<TimelineRow> nestedRows;
    std::vector<int> activeProtocolRows;
    std::set<std::string> pendingActionIds;
    std::set<std::string> completedResultIds;

    int tokenBytes = 0;       // live stream this turn (reset on TurnDone)
    int lastStreamBytes = 0;  // last completed generation's stream size
    int64_t lastTokenMs = 0;  // steady_clock ms of the last stream token (stall honesty)
    int actionCount = 0;
    int resultCount = 0;
    int pendingOps = 0;
    PageState timelineState = PageState::Empty;

    // Incremental projection bookkeeping (owned with rows so caps stay consistent).
    size_t projDirtyFrom = 0;
    std::vector<int> rootRowLineStart;

    static constexpr int kRootRowCap = 600;
    // Was 8KB — permanently mangled scouts/results with "truncated for chat".
    // Safety only; normal rows stay whole. Display density = truncateBodies.
    static constexpr std::size_t kBodyCap = 256 * 1024;

    void clear() {
        rootRows.clear();
        nestedRows.clear();
        activeProtocolRows.clear();
        pendingActionIds.clear();
        completedResultIds.clear();
        tokenBytes = 0;
        lastStreamBytes = 0;
        lastTokenMs = 0;
        actionCount = 0;
        resultCount = 0;
        pendingOps = 0;
        timelineState = PageState::Empty;
        markProjFull();
    }

    void clearProtocolEpoch() {
        activeProtocolRows.clear();
        pendingActionIds.clear();
        completedResultIds.clear();
        pendingOps = 0;
    }

    void markProjDirty(size_t rootIndex) {
        if (rootIndex < projDirtyFrom) projDirtyFrom = rootIndex;
    }

    void markProjFull() {
        projDirtyFrom = 0;
        rootRowLineStart.clear();
    }

    // Cap + sanitize body; append to rootRows. Does not project.
    // Returns true if a row was appended.
    bool appendRoot(TimelineRow row) {
        clampAndSanitize(row);
        signAnswer(row);
        if (row.kind == TimelineKind::User) markProjFull();  // the turn before it may fold now
        rootRows.push_back(std::move(row));
        timelineState = PageState::Populated;
        markProjDirty(rootRows.size() - 1);
        return true;
    }

    void upsertProtocol(size_t index, TimelineRow row) {
        // Same body policy as appendRoot (cap + symbol-dump collapse).
        clampAndSanitize(row);
        noteEngine(row);
        signAnswer(row);
        if (activeProtocolRows.size() <= index) activeProtocolRows.resize(index + 1, -1);
        int& mapped = activeProtocolRows[index];
        const uint64_t now = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        row.startMs = now;
        row.lastMs = now;
        if (mapped >= 0 && mapped < static_cast<int>(rootRows.size())) {
            if (isRecoveryNote(row) && !isRecoveryNote(rootRows[static_cast<size_t>(mapped)])) return;  // folded below
            if (rootRows[static_cast<size_t>(mapped)].startMs)
                row.startMs = rootRows[static_cast<size_t>(mapped)].startMs;
            rootRows[static_cast<size_t>(mapped)] = std::move(row);
            markProjDirty(static_cast<size_t>(mapped));
        } else if (isRetryNote(row) && !rootRows.empty() && isRetryNote(rootRows.back())) {
            // One line for a run of retries: nine attempts used to be eighteen
            // blocks. The counted line wins over the prose about it.
            mapped = static_cast<int>(rootRows.size()) - 1;
            TimelineRow& last = rootRows.back();
            if (row.body.find(" attempt ") != std::string::npos) {
                row.startMs = last.startMs;
                last = std::move(row);
                markProjDirty(static_cast<size_t>(mapped));
            }
        } else if (isRecoveryNote(row) && !rootRows.empty() && isRecovery(rootRows.back())) {
            // The harness narrates every step of getting a dead provider back.
            // One line says where that stands; the steps are in the block.
            mapped = static_cast<int>(rootRows.size()) - 1;
            TimelineRow& last = rootRows.back();
            std::string steps = last.title == kRecovery ? last.body.substr(last.body.find('\n') + 1) : last.body;
            steps += "\n" + row.body;
            last.title = kRecovery;
            last.body = recoverySummary(steps) + "\n" + steps;
            last.collapsed = true;
            last.lastMs = now;
            markProjDirty(static_cast<size_t>(mapped));
        } else {
            mapped = static_cast<int>(rootRows.size());
            rootRows.push_back(std::move(row));
            markProjDirty(static_cast<size_t>(mapped));
        }
        timelineState = PageState::Populated;
    }

    // Answers carry the engine that wrote them: the session may be opened later
    // under another one. `engine` is the one answering now; a failover moves it.
    std::string engine;
    void signAnswer(TimelineRow& row) const {
        if (row.engine.empty() && (row.kind == TimelineKind::Response || row.kind == TimelineKind::Final)) row.engine = engine;
    }
    void noteEngine(const TimelineRow& row) {
        if (!isRecoveryNote(row)) return;
        const std::string to = recoveryEngine(row.body);
        if (!to.empty()) engine = to;
    }

    static constexpr const char* kRecovery = "recovering";
    static bool isRecoveryNote(const TimelineRow& r) {
        if (r.kind != TimelineKind::Status) return false;
        for (const char* tag : {"[RETRY]", "[AUTO-RETRY]", "[AUTO_CONTINUE]", "[ALT]", "[FALLBACK]", "[PRIMARY]", "[FAILOVER", "[NONFINAL]"})
            if (r.body.rfind(tag, 0) == 0) return true;
        return false;
    }
    static bool isRecovery(const TimelineRow& r) {
        return isRecoveryNote(r) || (r.kind == TimelineKind::Status && r.title == kRecovery);
    }
    static int recoveryTries(const std::string& steps) {
        int n = 0;
        for (size_t at = 0; at < steps.size();) {
            const size_t end = std::min(steps.find('\n', at), steps.size());
            if (steps.compare(at, 12, "[AUTO-RETRY]") == 0 || steps.compare(at, 7, "[RETRY]") == 0) ++n;
            at = end + 1;
        }
        return n;
    }
    static std::string recoveryEngine(const std::string& line) {
        for (const char* said : {"switched engine to ", "rotated to "}) {
            const size_t to = line.find(said);
            if (to == std::string::npos) continue;
            const size_t from = to + std::string(said).size();
            return line.substr(from, line.find_first_of(" \n", from) - from);
        }
        return "";
    }
    // "No usable answer, 5 tries. HTTP 401, Invalid API key"
    static std::string recoverySummary(const std::string& steps) {
        const int tries = recoveryTries(steps);
        std::string cause, engine;
        for (size_t at = 0; at < steps.size();) {
            const size_t end = std::min(steps.find('\n', at), steps.size());
            const std::string line = steps.substr(at, end - at);
            at = end + 1;
            const size_t http = line.find("HTTP ");
            const size_t curl = line.find("CURL error: ");
            if (http != std::string::npos) cause = line.substr(http);
            else if (curl != std::string::npos) cause = line.substr(curl + 12);
            const std::string to = recoveryEngine(line);
            if (!to.empty()) engine = to;
        }
        const size_t dash = cause.find(" — ");
        if (dash != std::string::npos) cause.replace(dash, std::string(" — ").size(), ", ");
        std::string out = engine.empty() ? "No usable answer" : "Now on " + engine;
        if (tries > 1) out += (engine.empty() ? ", " : " after ") + std::to_string(tries) + " tries";
        if (!cause.empty()) out += ". " + cause;
        return out;
    }

    static bool isRetryNote(const TimelineRow& r) {
        return r.kind == TimelineKind::Status && r.body.rfind("[RETRY]", 0) == 0;
    }

    void setStreamProgress(int bytes) {
        tokenBytes = bytes;
        if (!rootRows.empty() && rootRows.back().kind == TimelineKind::Stream) {
            rootRows.back().title = "stream";
            rootRows.back().body = std::to_string(bytes) + " bytes received";
            markProjDirty(rootRows.size() - 1);
        } else {
            rootRows.push_back(
                {TimelineKind::Stream, "stream", std::to_string(bytes) + " bytes received", true});
            timelineState = PageState::Populated;
            markProjDirty(rootRows.size() - 1);
        }
    }

    // Drop oldest Thought/Stream rows until under cap. Returns rows dropped.
    // Shifts activeProtocolRows; marks full projection.
    size_t enforceRowCap(int& selectedBlock) {
        if (static_cast<int>(rootRows.size()) < kRootRowCap) return 0;
        int excess = static_cast<int>(rootRows.size()) - kRootRowCap;
        size_t drop = 0;
        while (static_cast<int>(drop) < excess) {
            const auto& r = rootRows[drop];
            if (r.kind == TimelineKind::Thought || r.kind == TimelineKind::Stream) {
                ++drop;
            } else {
                break;
            }
        }
        if (drop == 0) return 0;
        for (size_t i = 0; i < drop; ++i) rootRows.pop_front();
        selectedBlock = std::max(0, selectedBlock - static_cast<int>(drop));
        for (auto& idx : activeProtocolRows) {
            if (idx >= 0) idx -= static_cast<int>(drop);
        }
        timelineState = PageState::Populated;
        markProjFull();
        return drop;
    }

    template <typename RowRange>
    static int countFocusable(const RowRange& rows, bool showThoughtsFlag = true) {
        int n = 0;
        for (const auto& row : rows) {
            if (row.kind == TimelineKind::Thought && !showThoughtsFlag) continue;
            if (row.kind == TimelineKind::Stream) continue;
            ++n;
        }
        return n;
    }

    static void clampAndSanitize(TimelineRow& row) {
        // Safety rail only — do NOT permanently mangle operator-visible bodies
        // at 8KB. Display density is controlled by truncateBodies + projection
        // line caps / wrap. Hard-cap pathological dumps so the store can't OOM.
        if (row.body.size() > kBodyCap) {
            const size_t keepHead = kBodyCap - 512;
            const size_t keepTail = 384;
            std::string body;
            body.reserve(kBodyCap);
            body.append(row.body, 0, keepHead);
            body.append("\n…[store safety ");
            body.append(std::to_string(row.body.size()));
            body.append("B → ");
            body.append(std::to_string(kBodyCap));
            body.append("B; za/expand or export dump for full]…\n");
            body.append(row.body, row.body.size() - keepTail, keepTail);
            row.body = std::move(body);
        }
        // Thoughts stream many times/sec — full sanitizeForDisplay is UTF-8
        // validation over the whole body. Skip the heavy pass for pure thought
        // rows once past a small size; C0 strip is enough for live paint.
        if (row.body.empty()) return;
        if (row.kind == TimelineKind::Thought && row.body.size() > 256) {
            // Strip C0 controls only (keep \n). O(n) single pass, no alloc if clean.
            std::string out;
            out.reserve(row.body.size());
            bool dirty = false;
            for (unsigned char c : row.body) {
                if (c == '\r') {
                    dirty = true;
                    continue;
                }
                if (c < 0x09 || (c > 0x0A && c < 0x20) || c == 0x7F) {
                    dirty = true;
                    continue;
                }
                out.push_back(static_cast<char>(c));
            }
            if (dirty) row.body = std::move(out);
            return;
        }
        row.body = sanitizeForDisplay(row.body);
    }
};

}  // namespace leviathan::ui
