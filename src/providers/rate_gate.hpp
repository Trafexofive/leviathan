#pragma once
// One wait for everybody on the same rate limit.
//
// A provider that answers 429 means the key, not the session that happened to
// ask. So the first refusal closes the route for every agent in the process,
// and when it opens again they go through one after another instead of all at
// once into the next refusal.
//
// A route is address + model + key: a fallback model on the same key keeps its
// own limit at most providers, so it isn't held back.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>

namespace leviathan::providers {

class RateGate {
   public:
    using Clock = std::chrono::steady_clock;
    using Ms = std::chrono::milliseconds;

    struct Slot {
        Ms wait{0};         // 0: go now
        uint64_t round = 0;  // the refusal this slot comes after
    };

    static RateGate& instance() {
        static RateGate g;
        return g;
    }

    static std::string route(const std::string& url, const std::string& model, const std::string& key) {
        return url + "\n" + model + "\n" + std::to_string(std::hash<std::string>{}(key));
    }

    // This route was refused; nobody asks again before `wait` is over.
    void refused(const std::string& route, Ms wait) {
        std::lock_guard<std::mutex> l(mu_);
        Route& r = routes_[route];
        r.opens = std::max(r.opens, Clock::now() + wait);
        r.next = r.opens;
        r.step = std::min(kStep, std::max(Ms(50), wait / 4));
        r.calm = r.opens + r.step * kPaced;
        ++r.round;
    }

    // When may I ask? A slot later than `patience` is not taken: then ask now
    // and let the provider say no, as if you were alone.
    Slot slot(const std::string& route, Ms patience) {
        std::lock_guard<std::mutex> l(mu_);
        const auto it = routes_.find(route);
        if (it == routes_.end()) return {};
        Route& r = it->second;
        const auto now = Clock::now();
        if (now > r.calm) {
            routes_.erase(it);
            return {};
        }
        const auto at = std::max(now, r.next);
        const Ms wait = std::chrono::duration_cast<Ms>(at - now);
        if (wait > patience) return {};
        r.next = at + r.step;
        return {wait, r.round};
    }

    // Was there another refusal while you waited for your slot?
    bool stale(const std::string& route, const Slot& s) {
        std::lock_guard<std::mutex> l(mu_);
        const auto it = routes_.find(route);
        return it != routes_.end() && it->second.round != s.round;
    }

   private:
    static constexpr Ms kStep{1500};
    static constexpr int kPaced = 12;  // turns after it opens that go one by one
    struct Route {
        Clock::time_point opens, next, calm;
        Ms step{0};
        uint64_t round = 0;
    };
    std::mutex mu_;
    std::unordered_map<std::string, Route> routes_;
};

}  // namespace leviathan::providers
