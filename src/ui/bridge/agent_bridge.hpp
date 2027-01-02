#pragma once
// =============================================================================
// Leviathan LEVIATHAN — AgentBridge
//
// Thread-safe event conduit between the blocking/streaming Agent runtime and the
// inkcell UI thread. Phase 1 will wire Agent::prompt callbacks into publish().
// =============================================================================

#include <fcntl.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "ui_event.hpp"

namespace leviathan::ui {

class AgentBridge {
   public:
    using Clock = std::chrono::steady_clock;

    AgentBridge() {
        wakeFd_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (wakeFd_ < 0) {
            throw std::runtime_error(std::string("eventfd failed: ") + std::strerror(errno));
        }
    }

    // Wakes the same loop as another bridge: one per open session, one engine.
    explicit AgentBridge(int shareWakeFd) {
        wakeFd_ = ::fcntl(shareWakeFd, F_DUPFD_CLOEXEC, 0);
        if (wakeFd_ < 0) throw std::runtime_error(std::string("dup failed: ") + std::strerror(errno));
    }

    ~AgentBridge() {
        if (wakeFd_ >= 0)
            ::close(wakeFd_);
    }

    AgentBridge(const AgentBridge&) = delete;
    AgentBridge& operator=(const AgentBridge&) = delete;

    AgentBridge(AgentBridge&& other) noexcept {
        std::lock_guard<std::mutex> lock(other.mu_);
        wakeFd_ = other.wakeFd_;
        other.wakeFd_ = -1;
        queue_ = std::move(other.queue_);
        snapshot_ = std::move(other.snapshot_);
    }

    AgentBridge& operator=(AgentBridge&& other) noexcept {
        if (this == &other)
            return *this;
        if (wakeFd_ >= 0)
            ::close(wakeFd_);
        std::scoped_lock lock(mu_, other.mu_);
        wakeFd_ = other.wakeFd_;
        other.wakeFd_ = -1;
        queue_ = std::move(other.queue_);
        snapshot_ = std::move(other.snapshot_);
        return *this;
    }

    int wakeFd() const { return wakeFd_; }
    void wakeNow() const { wake(); }

    void publish(UiEvent event) {
        {
            std::lock_guard<std::mutex> lock(mu_);
            queue_.push_back(std::move(event));
        }
        wake();
    }

    void publishMany(std::vector<UiEvent> events) {
        if (events.empty())
            return;
        {
            std::lock_guard<std::mutex> lock(mu_);
            for (auto& event : events)
                queue_.push_back(std::move(event));
        }
        wake();
    }

    std::vector<UiEvent> drain() {
        std::vector<UiEvent> out;
        {
            std::lock_guard<std::mutex> lock(mu_);
            out.reserve(queue_.size());
            while (!queue_.empty()) {
                out.push_back(std::move(queue_.front()));
                queue_.pop_front();
            }
            if (!out.empty()) {
                for (const auto& e : out) {
                    if (e.kind != UiEventKind::Token && e.kind != UiEventKind::Protocol) {
                        snapshot_.events.push_back(e);
                        if (snapshot_.events.size() > 128)
                            snapshot_.events.erase(snapshot_.events.begin());
                    }
                    if (e.kind == UiEventKind::Status)
                        snapshot_.status = e.text;
                    else if (e.kind == UiEventKind::TurnDone)
                        snapshot_.running = false;
                    else if (e.kind == UiEventKind::Token || e.kind == UiEventKind::Protocol)
                        snapshot_.running = true;
                }
            }
        }
        drainWakeFd();
        return out;
    }

    // A worker is inside a turn, from the moment it is started until it has
    // returned. Unlike snapshot().running this holds before the first token and
    // after a stop, while the agent still winds down.
    void setTurnActive(bool on) { turnActive_.store(on, std::memory_order_release); }
    // The provider said to come back later, and the worker waits.
    struct RetryWait {
        int attempt = 0, max = 0;
        bool shared = false;  // another session was refused, this one waits along
        std::string reason;
        Clock::time_point until{};
    };
    void setRetryWait(RetryWait w) {
        std::lock_guard<std::mutex> lock(mu_);
        retryWait_ = std::move(w);
    }
    // False once the wait is over.
    bool retryWait(RetryWait& w, int64_t& leftMs) const {
        std::lock_guard<std::mutex> lock(mu_);
        leftMs = std::chrono::duration_cast<std::chrono::milliseconds>(retryWait_.until - Clock::now()).count();
        if (leftMs <= 0) return false;
        w = retryWait_;
        return true;
    }

    bool turnActive() const { return turnActive_.load(std::memory_order_acquire); }

    UiSnapshot snapshot() const {
        std::lock_guard<std::mutex> lock(mu_);
        return snapshot_;
    }

    // Put a question to the operator and wait. Called from worker threads; two
    // at once line up, so neither card overwrites the other.
    Json::Value requestAsk(const Json::Value& params) {
        int timeoutSec = 0;
        for (const char* key : {"timeout_sec", "timeout"})
            if (timeoutSec <= 0 && params.isMember(key) && params[key].isNumeric())
                timeoutSec = params[key].asInt();
        if (timeoutSec <= 0) timeoutSec = 120;  // never wait forever

        auto answer = [](bool ok, bool cancelled, bool timedOut, const Json::Value& results) {
            Json::Value out;
            out["success"] = ok;
            out["cancelled"] = cancelled;
            out["timed_out"] = timedOut;
            out["results"] = results.isObject() ? results : Json::Value(Json::objectValue);
            return out;
        };
        std::unique_lock<std::mutex> lock(askMu_);
        const uint64_t round = askRound_;
        askCv_.wait(lock, [&] { return !askPending_ || round != askRound_; });
        if (round != askRound_)  // the run was stopped while this one queued
            return answer(false, true, false, {});
        const uint64_t id = ++askId_;
        askPending_ = true;
        askComplete_ = askCancelled_ = false;
        askResult_ = Json::objectValue;
        askTimeoutSec_ = timeoutSec;
        askDeadline_ = Clock::now() + std::chrono::seconds(timeoutSec);
        lock.unlock();

        UiEvent event;
        event.kind = UiEventKind::AskDialog;
        event.json = params;
        event.json["_ask"] = static_cast<Json::UInt64>(id);
        publish(std::move(event));

        lock.lock();
        // The deadline moves while the operator is at it, so look again at it
        // after every wake.
        while (!askComplete_ && !askCancelled_ && Clock::now() < askDeadline_)
            askCv_.wait_until(lock, askDeadline_);
        const bool timedOut = !askComplete_ && !askCancelled_;
        Json::Value out = answer(askComplete_ && !askCancelled_, askCancelled_, timedOut, askResult_);
        if (timedOut)
            out["error"] = "ask_tool timed out waiting for operator (" + std::to_string(timeoutSec) + "s)";
        askPending_ = false;
        lock.unlock();
        askCv_.notify_all();
        if (timedOut) {
            // Tell the UI to drop the stale card.
            UiEvent ev;
            ev.kind = UiEventKind::AskDialogResult;
            ev.json = out;
            ev.text = out["error"].asString();
            publish(std::move(ev));
        }
        return out;
    }

    // `ask` is the id the card was opened with. An answer that arrives after
    // its question timed out must not land on the one behind it.
    void completeAsk(const Json::Value& results, uint64_t ask = 0) {
        settleAsk(ask, [&] {
            askResult_ = results;
            askComplete_ = true;
        });
    }

    // Results given before the cancel are kept for the record.
    void cancelAsk(uint64_t ask = 0, const Json::Value& results = Json::objectValue) {
        settleAsk(ask, [&] {
            askResult_ = results;
            askCancelled_ = true;
        });
    }

    // The run is over: cancel the open question and every one behind it.
    void cancelAllAsks() {
        {
            std::lock_guard<std::mutex> lock(askMu_);
            ++askRound_;
            if (askPending_ && !askComplete_) askCancelled_ = true;
        }
        askCv_.notify_all();
    }

    // The operator is answering, so the clock starts over, with at least five
    // minutes: nobody should lose a half-typed answer to a 120 s default.
    void touchAsk() {
        std::lock_guard<std::mutex> lock(askMu_);
        askDeadline_ = std::max(askDeadline_,
                                Clock::now() + std::chrono::seconds(std::max(askTimeoutSec_, 300)));
    }

    int64_t askLeftMs() const {
        std::lock_guard<std::mutex> lock(askMu_);
        if (!askPending_) return -1;
        return std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::milliseconds>(
                                        askDeadline_ - Clock::now()).count());
    }

    bool askPending() const {
        std::lock_guard<std::mutex> lock(askMu_);
        return askPending_ && !askComplete_ && !askCancelled_;
    }

    // Put a change in place where the interface does not see half of it: on its
    // own thread, between two frames. Called from worker threads; false when the
    // interface did not get to it, and nothing was done then. With the interface
    // away (an editor has the terminal, or the app is closing) nobody reads, so
    // it happens right here.
    bool runOnUi(const std::function<void()>& fn) {
        {
            // The interface itself never queues up: a worker that waits here
            // waits for it.
            std::unique_lock<std::mutex> lock(jobMu_);
            if (uiThread_ == std::this_thread::get_id()) {
                lock.unlock();
                fn();
                return true;
            }
        }
        std::lock_guard<std::mutex> one(jobCallMu_);
        std::unique_lock<std::mutex> lock(jobMu_);
        if (uiAway_ || uiThread_ == std::thread::id{}) {
            fn();
            return true;
        }
        job_ = &fn;
        jobDone_ = false;
        lock.unlock();
        wake();
        lock.lock();
        jobCv_.wait_for(lock, std::chrono::seconds(2), [&] { return jobDone_ || uiAway_; });
        if (jobDone_) return true;
        job_ = nullptr;
        if (!uiAway_) return false;
        fn();
        return true;
    }

    // Called by the interface's thread once per tick.
    void runJobs() {
        {
            std::lock_guard<std::mutex> lock(jobMu_);
            uiThread_ = std::this_thread::get_id();
            if (!job_) return;
            (*job_)();
            job_ = nullptr;
            jobDone_ = true;
        }
        jobCv_.notify_all();
    }

    void setUiAway(bool away) {
        {
            std::lock_guard<std::mutex> lock(jobMu_);
            uiAway_ = away;
        }
        jobCv_.notify_all();
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mu_);
        queue_.clear();
        snapshot_ = {};
        drainWakeFd();
    }

   private:
    int wakeFd_ = -1;
    std::atomic<bool> turnActive_{false};
    mutable std::mutex mu_;
    std::deque<UiEvent> queue_;
    UiSnapshot snapshot_;
    RetryWait retryWait_;

    std::mutex jobCallMu_, jobMu_;
    std::condition_variable jobCv_;
    const std::function<void()>* job_ = nullptr;
    bool jobDone_ = false, uiAway_ = false;
    std::thread::id uiThread_{};

    template <typename Fn>
    void settleAsk(uint64_t ask, Fn&& fn) {
        {
            std::lock_guard<std::mutex> lock(askMu_);
            if (!askPending_ || askComplete_ || askCancelled_ || (ask && ask != askId_))
                return;  // idempotent
            fn();
        }
        askCv_.notify_all();
    }

    mutable std::mutex askMu_;
    std::condition_variable askCv_;
    bool askPending_ = false;
    bool askComplete_ = false;
    bool askCancelled_ = false;
    uint64_t askId_ = 0;
    uint64_t askRound_ = 0;
    int askTimeoutSec_ = 120;
    Clock::time_point askDeadline_{};
    Json::Value askResult_ = Json::objectValue;

    void wake() const {
        if (wakeFd_ < 0)
            return;
        uint64_t one = 1;
        ssize_t n = ::write(wakeFd_, &one, sizeof(one));
        (void)n;  // EAGAIN is fine; fd already readable.
    }

    void drainWakeFd() const {
        if (wakeFd_ < 0)
            return;
        uint64_t value = 0;
        while (::read(wakeFd_, &value, sizeof(value)) == sizeof(value)) {
        }
    }
};

}  // namespace leviathan::ui
