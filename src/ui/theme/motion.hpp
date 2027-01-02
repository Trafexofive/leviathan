#pragma once
// One place that decides how things move. Settings, Motion: Off, Snappy, Fluid.
// Every duration in the UI goes through motion::ms(), so Off really is off, and
// whoever starts a movement calls motion::keepAlive() so the loop paints it.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace leviathan::ui::motion {

inline int& levelFlag() { static int v = 1; return v; }  // 0 off · 1 snappy · 2 fluid
inline int level() { return levelFlag(); }
inline void setLevel(int v) { levelFlag() = std::max(0, std::min(2, v)); }

inline int ms(int snappy) { return level() == 0 ? 0 : level() == 2 ? snappy * 9 / 5 : snappy; }

inline int64_t now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The loop sleeps when nothing changes; frames are owed until this moment.
inline int64_t& aliveUntil() { static int64_t v = 0; return v; }
inline void keepAlive(int forMs) { aliveUntil() = std::max(aliveUntil(), now() + forMs + 40); }
inline bool alive() { return now() < aliveUntil(); }

inline float clamp01(float t) { return std::max(0.f, std::min(1.f, t)); }
inline float easeOut(float t) { const float u = 1.f - clamp01(t); return 1.f - u * u * u; }

// 0..1 eased, for something that began at `start`.
inline float since(int64_t start, int durationMs, int delayMs = 0) {
    if (durationMs <= 0 || start <= 0) return 1.f;
    return easeOut(static_cast<float>(now() - start - delayMs) / static_cast<float>(durationMs));
}

// When the page in view opened, and when it last changed its view. Scenes say
// so; whoever lays the page down brings it up from the background (fx).
inline int64_t& arrivedAt() { static int64_t at = 0; return at; }
inline int64_t& switchedAt() { static int64_t at = 0; return at; }
inline void arrive() {
    arrivedAt() = now();
    keepAlive(ms(220));
}
inline void switchView() {
    switchedAt() = now();
    keepAlive(ms(220));
}

// A number that travels to where it was last sent, from wherever it is now.
class Glide {
   public:
    void to(float v, int durationMs) {
        if (!set_ || durationMs <= 0) { from_ = to_ = v; set_ = true; start_ = 0; return; }
        if (v == to_) return;
        from_ = at();
        to_ = v;
        dur_ = durationMs;
        start_ = now();
        keepAlive(durationMs);
    }
    void jump(float v) { from_ = to_ = v; set_ = true; start_ = 0; }
    float at() const { return from_ + (to_ - from_) * since(start_, dur_); }
    float target() const { return to_; }

   private:
    float from_ = 0, to_ = 0;
    int dur_ = 0;
    int64_t start_ = 0;
    bool set_ = false;
};

}  // namespace leviathan::ui::motion
