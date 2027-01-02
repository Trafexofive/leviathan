#pragma once
// What the pages know about the sessions that are open. The app side
// (app/live_sessions.hpp) owns the agents and workers behind it.

#include <string>
#include <vector>

namespace leviathan::ui {

enum class LiveState {
    None,      // not open
    Idle,      // open, nothing running
    Running,
    Stopping,  // stopped, the worker is still winding down
    Waiting,   // a question is on the table
};

struct LiveRow {
    std::string id;
    std::string agent;
    std::string title;  // its first prompt, in one line
    LiveState state = LiveState::Idle;
    bool front = false;
    bool unseen = false;  // finished while you were elsewhere
    bool failed = false;
};

struct SessionHost {
    virtual ~SessionHost() = default;
    // Oldest first, so a session keeps its number while it is open.
    virtual std::vector<LiveRow> list() const = 0;
    virtual LiveState state(const std::string& id) const = 0;
    // Bring an open session to the front. False when it isn't open.
    virtual bool show(const std::string& id) = 0;
    // Put an empty session in front, with an agent of its own. `manifest` empty
    // means the same agent as now. The one that was in front goes on.
    virtual bool fresh(const std::string& manifest, std::string& err) = 0;
    virtual bool stop(const std::string& id) = 0;
    virtual int stopAll() = 0;
    // Forget an open session that isn't running, without saving it.
    virtual void drop(const std::string& id) = 0;
};

inline bool isBusy(LiveState s) {
    return s == LiveState::Running || s == LiveState::Stopping || s == LiveState::Waiting;
}

}  // namespace leviathan::ui
