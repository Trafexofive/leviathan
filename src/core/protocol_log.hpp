#pragma once
// Thread-safe protocol event log.
// Parser / runLoop write. TUI reads snapshots. No naked vector across threads.

#include <mutex>
#include <utility>
#include <vector>

#include "../protocol/events.hpp"

namespace leviathan {

struct ProtocolLog {
    void clear() {
        std::lock_guard<std::mutex> g(mu_);
        events_.clear();
        exchangeStarts_.clear();
    }

    // Chat powers: exchange boundaries for pop-last-exchange (undo).
    // Recorded at prompt() entry; pop truncates events+starts together.
    void pushExchangeStart() {
        std::lock_guard<std::mutex> g(mu_);
        exchangeStarts_.push_back(events_.size());
    }

    // Truncate to before the last exchange. Returns false when no marker.
    bool popLastExchange() {
        std::lock_guard<std::mutex> g(mu_);
        if (exchangeStarts_.empty()) return false;
        const size_t at = exchangeStarts_.back();
        exchangeStarts_.pop_back();
        if (at < events_.size()) events_.resize(at);
        return true;
    }

    bool hasExchangeStarts() const {
        std::lock_guard<std::mutex> g(mu_);
        return !exchangeStarts_.empty();
    }

    void push(ProtocolEvent e) {
        std::lock_guard<std::mutex> g(mu_);
        events_.push_back(std::move(e));
    }

    size_t size() const {
        std::lock_guard<std::mutex> g(mu_);
        return events_.size();
    }

    // Attempt-scoped rollback: remove events appended after mark while keeping
    // prior turns and exchange boundaries intact.
    void truncateTo(size_t mark) {
        std::lock_guard<std::mutex> g(mu_);
        if (mark < events_.size()) events_.resize(mark);
        for (auto& s : exchangeStarts_)
            if (s > events_.size()) s = events_.size();
    }

    std::vector<ProtocolEvent> snapshot() const {
        std::lock_guard<std::mutex> g(mu_);
        return events_;
    }

    template <typename F>
    void mutate(F&& f) {
        std::lock_guard<std::mutex> g(mu_);
        f(events_);
    }

    template <typename F>
    void read(F&& f) const {
        std::lock_guard<std::mutex> g(mu_);
        f(events_);
    }

private:
    mutable std::mutex mu_;
    std::vector<ProtocolEvent> events_;
    std::vector<size_t> exchangeStarts_;
};

}  // namespace leviathan
