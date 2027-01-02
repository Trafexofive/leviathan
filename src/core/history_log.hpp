#pragma once
// The agent's history lines. One thread writes them (the one inside prompt());
// the UI reads them while that happens. Writes take the lock, and another
// thread reads through snapshot() / count() / tokens(). The writing thread
// reads its own lines directly.

#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "../economy/compaction.hpp"

namespace leviathan {

class HistoryLog {
public:
    using Lines = std::vector<std::string>;

    // ── any thread ──
    // A copy that stays put, shared until the next write.
    std::shared_ptr<const Lines> snapshot() const {
        std::lock_guard<std::mutex> lock(mu_);
        if (!copy_) copy_ = std::make_shared<const Lines>(lines_);
        return copy_;
    }
    size_t count() const {
        std::lock_guard<std::mutex> lock(mu_);
        return lines_.size();
    }
    // Estimated once per change: the footer asks every frame.
    int tokens() const {
        std::lock_guard<std::mutex> lock(mu_);
        if (tokens_ < 0) tokens_ = static_cast<int>(compaction::estimateTokens(lines_));
        return tokens_;
    }

    // ── writing thread ──
    void push_back(std::string line) {
        std::lock_guard<std::mutex> lock(mu_);
        lines_.push_back(std::move(line));
        touch();
    }
    void clear() {
        std::lock_guard<std::mutex> lock(mu_);
        lines_.clear();
        touch();
    }
    void resize(size_t n) {
        std::lock_guard<std::mutex> lock(mu_);
        lines_.resize(n);
        touch();
    }
    HistoryLog& operator=(Lines lines) {
        std::lock_guard<std::mutex> lock(mu_);
        lines_ = std::move(lines);
        touch();
        return *this;
    }

    const Lines& lines() const { return lines_; }
    operator const Lines&() const { return lines_; }
    Lines::const_iterator begin() const { return lines_.begin(); }
    Lines::const_iterator end() const { return lines_.end(); }
    Lines::const_reverse_iterator rbegin() const { return lines_.rbegin(); }
    Lines::const_reverse_iterator rend() const { return lines_.rend(); }
    const std::string& operator[](size_t i) const { return lines_[i]; }
    const std::string& back() const { return lines_.back(); }
    const std::string& front() const { return lines_.front(); }
    size_t size() const { return lines_.size(); }
    bool empty() const { return lines_.empty(); }

private:
    void touch() {
        copy_.reset();
        tokens_ = -1;
    }
    mutable std::mutex mu_;
    Lines lines_;
    mutable std::shared_ptr<const Lines> copy_;
    mutable int tokens_ = -1;
};

}  // namespace leviathan
