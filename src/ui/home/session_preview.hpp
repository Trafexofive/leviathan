#pragma once
// Last exchange of a session file, for the Home preview.
//
// Session files reach megabytes, so parsing never happens in draw: the first
// ask for an id starts one worker, later frames read the cache. Keyed by id
// and `updated`, so a session that grew is read again.

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "src/session/manager.hpp"
#include "src/ui/model/timeline_codec.hpp"

namespace leviathan::ui::homeui {

struct SessionPreview {
    bool ready = false;
    std::string asked;     // last thing the operator said
    std::string answered;  // last answer, protocol tags removed
    int tools = 0;         // actions in the transcript
};

// The text of the last <response> in a raw assistant record, or the record
// without its tags when it has none.
inline std::string responseText(const std::string& raw) {
    const size_t open = raw.rfind("<response");
    if (open != std::string::npos) {
        const size_t gt = raw.find('>', open);
        if (gt != std::string::npos) {
            const size_t end = raw.find("</response>", gt);
            return raw.substr(gt + 1, end == std::string::npos ? end : end - gt - 1);
        }
    }
    if (raw.find("<action") != std::string::npos || raw.find("<thought") != std::string::npos) return {};
    return raw;
}

inline SessionPreview readSessionPreview(const Session& s) {
    SessionPreview p;
    p.ready = true;
    for (const auto& row : deserializeTimeline(s.uiTimelineJson)) {
        if (row.kind == TimelineKind::User) { p.asked = row.body; p.answered.clear(); }
        else if (row.kind == TimelineKind::Response || row.kind == TimelineKind::Final) p.answered = row.body;
        else if (row.kind == TimelineKind::Action) ++p.tools;
    }
    if (p.asked.empty())
        for (const auto& r : s.records) {
            if (r.role == SessionRecord::USER) { p.asked = r.content; p.answered.clear(); }
            else if (r.role == SessionRecord::AGENT) {
                std::string t = responseText(r.content);
                if (!t.empty()) p.answered = std::move(t);
            }
        }
    p.asked = sanitizeForDisplay(p.asked);
    p.answered = sanitizeForDisplay(p.answered);
    return p;
}

class PreviewCache {
   public:
    // Ready preview, or {ready=false} while the worker reads it.
    SessionPreview get(const std::string& id, const std::string& updated) {
        const std::string key = id + "@" + updated;
        std::lock_guard<std::mutex> g(state_->mu);
        auto it = state_->done.find(key);
        if (it != state_->done.end()) return it->second;
        if (state_->busy || id.empty()) return {};
        state_->busy = true;
        std::thread([st = state_, id, key] {
            SessionPreview p;
            try {
                p = readSessionPreview(session::SessionManager().load(id));
            } catch (...) {
                p.ready = true;
            }
            std::lock_guard<std::mutex> g2(st->mu);
            if (st->done.size() > 64) st->done.clear();
            st->done[key] = std::move(p);
            st->busy = false;
        }).detach();
        return {};
    }
    bool busy() const {
        std::lock_guard<std::mutex> g(state_->mu);
        return state_->busy;
    }

   private:
    struct State {
        std::mutex mu;
        bool busy = false;
        std::map<std::string, SessionPreview> done;
    };
    // Shared with the worker, which can outlive the scene at quit.
    std::shared_ptr<State> state_ = std::make_shared<State>();
};

inline PreviewCache& previewCache() {
    static PreviewCache c;
    return c;
}

}  // namespace leviathan::ui::homeui
