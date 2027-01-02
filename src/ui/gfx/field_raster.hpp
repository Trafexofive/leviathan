#pragma once
// Software fragment fields → half-block cells (▀).
// NOT GLSL. Continuous f(x,y,t) → 2× vertical samples → cached blit.
// Multiple named fields; cycle like theme from Settings.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "inkcell/surface.hpp"
#include "src/ui/gfx/blit.hpp"
#include "src/ui/gfx/cache.hpp"
#include "src/ui/gfx/shader.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::gfx {

struct Rgb8 {
    uint8_t r, g, b;
};

inline Rgb8 lerpRgb(Rgb8 a, Rgb8 b, float t) {
    t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
    auto L = [&](uint8_t x, uint8_t y) {
        return static_cast<uint8_t>(x + static_cast<int>((y - x) * t));
    };
    return {L(a.r, b.r), L(a.g, b.g), L(a.b, b.b)};
}

inline float clampf(float v, float a, float b) {
    return v < a ? a : (v > b ? b : v);
}

inline float hash21(float x, float y) {
    float n = std::sin(x * 127.1f + y * 311.7f) * 43758.5453f;
    return n - std::floor(n);
}

// ── Field functions (0..1) ───────────────────────────────────────────
inline float fieldPlasma(float u, float v, float t) {
    float x = u * 6.2831853f, y = v * 6.2831853f;
    float p = std::sin(x * 1.1f + t * 1.3f);
    p += std::sin(y * 1.4f - t * 0.9f);
    p += std::sin((x + y) * 0.7f + t * 0.6f);
    float cx1 = 0.35f + 0.15f * std::sin(t * 0.7f);
    float cy1 = 0.40f + 0.12f * std::cos(t * 0.55f);
    float cx2 = 0.70f + 0.12f * std::cos(t * 0.5f);
    float cy2 = 0.60f + 0.14f * std::sin(t * 0.65f);
    float d1 = std::sqrt((u - cx1) * (u - cx1) + (v - cy1) * (v - cy1));
    float d2 = std::sqrt((u - cx2) * (u - cx2) * 0.85f + (v - cy2) * (v - cy2));
    p += std::sin(d1 * 28.f - t * 4.5f) * 0.85f;
    p += std::sin(d2 * 22.f - t * 3.2f) * 0.70f;
    return 0.5f + 0.5f * std::tanh(p * 0.35f);
}

inline float fieldVortex(float u, float v, float t) {
    float dx = u - 0.5f, dy = v - 0.52f;
    float r = std::sqrt(dx * dx + dy * dy) + 1e-4f;
    float ang = std::atan2(dy, dx) + t * 0.8f + 1.8f / (r + 0.15f);
    float arms = std::sin(ang * 3.f + r * 18.f - t * 2.f);
    float core = std::exp(-r * 4.5f);
    return clampf(0.35f + 0.45f * arms * (1.f - r) + core * 0.5f, 0.f, 1.f);
}

inline float fieldMatrix(float u, float v, float t) {
    float col = std::floor(u * 48.f);
    float speed = 0.35f + hash21(col, 0.f) * 0.9f;
    float head = std::fmod(t * speed + hash21(col, 1.f) * 4.f, 1.4f) - 0.2f;
    float trail = head - v;
    float on = 0.f;
    if (trail > 0.f && trail < 0.55f) {
        on = (1.f - trail / 0.55f);
        on *= on;
        // glyph-ish flicker
        on *= 0.55f + 0.45f * hash21(col, std::floor(v * 40.f + t * 8.f));
    }
    float bg = 0.08f + 0.04f * hash21(u * 10.f, v * 10.f);
    return clampf(bg + on * 0.95f, 0.f, 1.f);
}

inline float fieldAurora(float u, float v, float t) {
    float band = std::sin(u * 3.5f + t * 0.6f) * 0.12f +
                 std::sin(u * 7.f - t * 0.4f) * 0.05f;
    float y0 = 0.35f + band;
    float d = std::abs(v - y0);
    float curtain = std::exp(-d * d * 55.f);
    float shimmer = 0.5f + 0.5f * std::sin(u * 20.f - t * 3.f + v * 8.f);
    float wash = std::exp(-(v - 0.2f) * (v - 0.2f) * 6.f) * 0.25f;
    return clampf(curtain * (0.55f + 0.45f * shimmer) + wash, 0.f, 1.f);
}

inline float fieldCheckerWave(float u, float v, float t) {
    float warp = 0.08f * std::sin(v * 10.f + t) + 0.06f * std::cos(u * 9.f - t * 0.7f);
    float cx = std::floor((u + warp) * 14.f);
    float cy = std::floor((v + warp * 0.7f) * 10.f);
    float cell = std::fmod(cx + cy, 2.f);
    float pulse = 0.5f + 0.5f * std::sin(t * 2.f + cx * 0.4f - cy * 0.3f);
    return cell > 0.5f ? 0.25f + 0.35f * pulse : 0.55f + 0.35f * (1.f - pulse);
}

inline float fieldStarfield(float u, float v, float t) {
    // nebula base
    float n = hash21(std::floor(u * 30.f), std::floor(v * 18.f));
    float neb = 0.12f + 0.18f * hash21(u * 3.f + t * 0.05f, v * 3.f);
    neb += 0.1f * std::sin(u * 5.f + t * 0.2f) * std::cos(v * 4.f - t * 0.15f);
    // stars
    float sx = std::floor(u * 64.f), sy = std::floor(v * 36.f);
    float star = hash21(sx, sy);
    float tw = 0.f;
    if (star > 0.97f) {
        tw = 0.5f + 0.5f * std::sin(t * (4.f + star * 8.f) + sx);
        tw *= (star - 0.97f) / 0.03f;
    }
    return clampf(neb + tw, 0.f, 1.f);
}

inline float fieldHexPulse(float u, float v, float t) {
    // axial hex-ish distance
    float x = (u - 0.5f) * 1.15f, y = (v - 0.5f);
    float q = x * 1.1547f;  // 2/√3
    float r = y - x * 0.5f;
    float hq = std::floor(q + 0.5f);
    float hr = std::floor(r + 0.5f);
    float dq = q - hq, dr = r - hr;
    float edge = std::max(std::abs(dq), std::max(std::abs(dr), std::abs(dq + dr)));
    float ring = std::sin(edge * 22.f - t * 3.f);
    float cell = hash21(hq, hr);
    return clampf(0.3f + 0.35f * ring + 0.2f * cell * std::sin(t + hq), 0.f, 1.f);
}

using FieldFn = float (*)(float, float, float);

struct FieldShaderInfo {
    const char* id;
    const char* name;
    FieldFn fn;
};

inline const std::vector<FieldShaderInfo>& fieldShaders() {
    static const std::vector<FieldShaderInfo> k = {
        {"plasma", "plasma ripple", fieldPlasma},
        {"vortex", "vortex", fieldVortex},
        {"matrix", "matrix rain", fieldMatrix},
        {"aurora", "aurora", fieldAurora},
        {"checker", "checker wave", fieldCheckerWave},
        {"stars", "starfield", fieldStarfield},
        {"hex", "hex pulse", fieldHexPulse},
    };
    return k;
}

inline int& activeFieldIndex() {
    static int idx = 0;
    return idx;
}

// When false: no field bake — callers use solid theme base_bg.
inline bool& fieldEnabledFlag() {
    static bool on = true;
    return on;
}
inline bool fieldEnabled() { return fieldEnabledFlag(); }
inline void setFieldEnabled(bool on) { fieldEnabledFlag() = on; }
inline void toggleFieldEnabled() { fieldEnabledFlag() = !fieldEnabledFlag(); }

// ── Field quality/motion knobs (Settings · LOOK, persisted in ui.json) ──
inline int& fieldResolutionFlag() { static int r = 0; return r; }  // 0 full · 1 half · 2 quarter
inline int fieldResolution() { return fieldResolutionFlag(); }
inline void setFieldResolution(int r) { fieldResolutionFlag() = std::max(0, std::min(2, r)); }
inline int fieldResolutionDivisor() {
    return fieldResolution() == 2 ? 4 : fieldResolution() == 1 ? 2 : 1;
}
inline bool& fieldStaticFlag() { static bool st = false; return st; }
inline bool fieldStatic() { return fieldStaticFlag(); }
inline void setFieldStatic(bool v) { fieldStaticFlag() = v; }
inline bool fieldAnimated() { return !fieldStaticFlag(); }
inline int& fieldBucketMsFlag() { static int ms = 100; return ms; }
inline int fieldBucketMs() { return fieldBucketMsFlag(); }
inline void setFieldBucketMs(int ms) {
    fieldBucketMsFlag() = std::max(50, std::min(2000, ms));
}
inline int& fieldIntensityPctFlag() { static int pct = 100; return pct; }
inline int fieldIntensityPct() { return fieldIntensityPctFlag(); }
inline void setFieldIntensityPct(int pct) {
    // Settings exposes 50..200%; below 50% the field washes out to black-on-black.
    fieldIntensityPctFlag() = std::max(50, std::min(200, pct));
}
inline int& fieldSpeedPermilleFlag() { static int sp = 1000; return sp; }
inline int fieldSpeedPermille() { return fieldSpeedPermilleFlag(); }
inline void setFieldSpeedPermille(int sp) {
    fieldSpeedPermilleFlag() = std::max(500, std::min(2000, sp));
}
// Redraw cadence for animated fields (bucket shortened by speed).
inline int fieldAnimIntervalMs() {
    if (fieldStatic()) return 0;
    int sp = std::max(100, fieldSpeedPermille());
    return std::max(16, fieldBucketMs() * 1000 / sp);
}

// ── Overlay translucency ────────────────────────────────────────────────
// How opaque UI drawn ABOVE the field is: 100 = solid panel blocks (legacy),
// 0 = field untouched by fills (max see-through, text still renders on a
// field-averaged bg). Blend happens in Surface::put compositing; chat/
// scenes enable it via scoped_compositing(fieldOverlayAlpha8()).
inline int& fieldOverlayAlphaPctFlag() { static int pct = 80; return pct; }
inline int fieldOverlayAlphaPct() { return fieldOverlayAlphaPctFlag(); }
inline void setFieldOverlayAlphaPct(int pct) {
    fieldOverlayAlphaPctFlag() = std::max(0, std::min(100, pct));
}
inline uint8_t fieldOverlayAlpha8() {
    return static_cast<uint8_t>(std::min(255, fieldOverlayAlphaPct() * 255 / 100));
}

inline int fieldCount() { return static_cast<int>(fieldShaders().size()); }

inline const FieldShaderInfo& activeField() {
    const auto& all = fieldShaders();
    int i = activeFieldIndex();
    if (i < 0 || i >= static_cast<int>(all.size())) i = 0;
    return all[static_cast<size_t>(i)];
}

inline const char* activeFieldName() { return activeField().name; }
inline const char* activeFieldId() { return activeField().id; }

inline void setFieldIndex(int i) {
    int n = fieldCount();
    if (n <= 0) return;
    i %= n;
    if (i < 0) i += n;
    activeFieldIndex() = i;
}

inline void cycleField(int delta = 1) { setFieldIndex(activeFieldIndex() + delta); }

inline Rgb8 fieldColor(float intensity, int variant, int shaderIdx) {
    // Per-shader tint bias
    if (variant) {
        Rgb8 a{4, 8, 14};
        Rgb8 b{20, 90, 120};
        Rgb8 c{90, 220, 255};
        Rgb8 d{101, 227, 154};
        if (shaderIdx == 2) {  // matrix → green
            b = {10, 60, 30};
            c = {40, 200, 90};
            d = {180, 255, 160};
        } else if (shaderIdx == 3) {  // aurora
            b = {30, 40, 90};
            c = {80, 220, 180};
            d = {200, 120, 255};
        } else if (shaderIdx == 5) {  // stars
            b = {20, 24, 50};
            c = {120, 140, 220};
            d = {255, 240, 200};
        }
        if (intensity < 0.45f) return lerpRgb(a, b, intensity / 0.45f);
        if (intensity < 0.75f) return lerpRgb(b, c, (intensity - 0.45f) / 0.30f);
        return lerpRgb(c, d, (intensity - 0.75f) / 0.25f);
    }
    Rgb8 a{12, 12, 14};
    Rgb8 b{28, 36, 42};
    Rgb8 c{70, 110, 125};
    Rgb8 d{120, 110, 150};
    if (shaderIdx == 2) {
        b = {24, 40, 28};
        c = {60, 120, 80};
        d = {140, 180, 140};
    } else if (shaderIdx == 3) {
        b = {30, 34, 48};
        c = {80, 130, 120};
        d = {140, 120, 160};
    } else if (shaderIdx == 5) {
        b = {22, 24, 36};
        c = {90, 100, 140};
        d = {180, 175, 160};
    }
    if (intensity < 0.40f) return lerpRgb(a, b, intensity / 0.40f);
    if (intensity < 0.72f) return lerpRgb(b, c, (intensity - 0.40f) / 0.32f);
    return lerpRgb(c, d, (intensity - 0.72f) / 0.28f);
}

inline Shader makeFieldShader(int idx) {
    const auto& all = fieldShaders();
    const auto& info = all[static_cast<size_t>(std::max(0, std::min(idx, static_cast<int>(all.size()) - 1)))];
    Shader s;
    s.id = std::string("field.") + info.id;
    // 30 phase slices: at the default 100ms bucket that keeps the original
    // 3s visual cycle (was 12 x 250ms) at 10 fps instead of 4 fps.
    s.buckets = 30;
    s.bucketMs = 100;
    FieldFn fn = info.fn;
    s.shade = [fn, idx](int x, int y, const ShaderEnv& env) -> CellPx {
        CellPx px;
        const float t = env.timeBucket / 12.f * 6.2831853f;
        const float u = (x + 0.5f) / std::max(1, env.w);
        const float v0 = (y * 2 + 0.5f) / std::max(1, env.h * 2);
        const float v1 = (y * 2 + 1.5f) / std::max(1, env.h * 2);
        // Intensity packed into uniforms bits 8..15 (percent, 100 = unity).
        const float inten = static_cast<float>((env.uniforms >> 8) & 0xFFu) / 100.f;
        float i0 = clampf(fn(u, v0, t) * inten, 0.f, 1.f);
        float i1 = clampf(fn(u, v1, t + 0.12f) * inten, 0.f, 1.f);
        Rgb8 c0 = fieldColor(i0, env.variant, idx);
        Rgb8 c1 = fieldColor(i1, env.variant, idx);
        // Real space cell with averaged two-row field color as bg — no
        // half-block glyphs anywhere in the UI (copy/paste + text stay clean).
        const Rgb8 avg{static_cast<uint8_t>((c0.r + c1.r) / 2),
                       static_cast<uint8_t>((c0.g + c1.g) / 2),
                       static_cast<uint8_t>((c0.b + c1.b) / 2)};
        px.glyph = " ";
        px.style.fg = inkcell::Color::rgb(avg.r, avg.g, avg.b);
        px.style.bg = inkcell::Color::rgb(avg.r, avg.g, avg.b);
        px.alpha = 255;
        return px;
    };
    return s;
}

// Descriptors are built once per shader index (no per-frame allocation).
inline const Shader& fieldShaderDescriptor(int idx) {
    static const std::vector<Shader> kAll = [] {
        std::vector<Shader> v;
        for (int i = 0; i < fieldCount(); ++i) v.push_back(makeFieldShader(i));
        return v;
    }();
    int i = std::max(0, std::min(idx, static_cast<int>(kAll.size()) - 1));
    return kAll[static_cast<size_t>(i)];
}

inline const Shader& makeActiveFieldShader() {
    return fieldShaderDescriptor(activeFieldIndex());
}

// Bake dimensions quantized (16x8 cells) so menu/prompt height jitter does
// not thrash the cache with a fresh size every frame.
inline void quantizedBakeDims(int w, int h, int divisor, int& bw, int& bh) {
    int sw = std::max(1, (std::max(1, w) + divisor - 1) / divisor);
    int sh = std::max(1, (std::max(1, h) + divisor - 1) / divisor);
    bw = ((sw + 15) / 16) * 16;
    bh = ((sh + 7) / 8) * 8;
}

// Active field frame cache with one-bucket lookahead prefetch.
// Baking a full-screen bucket on the render thread caused periodic frame spikes
// (every 100ms bucket rollover) that read as stutter/tearing. Frames are held
// by shared_ptr so a background prefetch can never invalidate a reference the
// render thread is currently blitting; the FIFO cap only bounds memory.
struct FieldFrameKey {
    int w = 0, h = 0, variant = 0, bucket = 0;
    uint32_t uniforms = 0;
    bool operator==(const FieldFrameKey& o) const {
        return w == o.w && h == o.h && variant == o.variant && bucket == o.bucket &&
               uniforms == o.uniforms;
    }
};
struct FieldFrameKeyHash {
    size_t operator()(const FieldFrameKey& k) const {
        size_t h = static_cast<size_t>(k.w) * 73856093u;
        h ^= static_cast<size_t>(k.h) * 19349663u;
        h ^= static_cast<size_t>(k.variant) * 83492791u;
        h ^= static_cast<size_t>(k.bucket) * 2654435761u;
        h ^= static_cast<size_t>(k.uniforms) * 2246822519u;
        return h;
    }
};
struct FieldFrameCache {
    static constexpr size_t kCap = 72;
    std::mutex mu;
    std::unordered_map<FieldFrameKey, std::shared_ptr<const CellBuffer>, FieldFrameKeyHash> map;
    std::unordered_map<FieldFrameKey, bool, FieldFrameKeyHash> pending;
    std::deque<FieldFrameKey> fifo;

    std::shared_ptr<const CellBuffer> get(const FieldFrameKey& k) {
        std::lock_guard<std::mutex> lock(mu);
        auto it = map.find(k);
        return it == map.end() ? nullptr : it->second;
    }
    void put(const FieldFrameKey& k, std::shared_ptr<const CellBuffer> buf) {
        std::lock_guard<std::mutex> lock(mu);
        pending.erase(k);
        if (map.count(k)) return;
        map.emplace(k, std::move(buf));
        fifo.push_back(k);
        while (map.size() > kCap && !fifo.empty()) {
            map.erase(fifo.front());
            fifo.pop_front();
        }
    }
    bool beginPending(const FieldFrameKey& k) {
        std::lock_guard<std::mutex> lock(mu);
        if (map.count(k) || pending.count(k) || pending.size() >= 4) return false;
        pending.emplace(k, true);
        return true;
    }
    void cancelPending(const FieldFrameKey& k) {
        std::lock_guard<std::mutex> lock(mu);
        pending.erase(k);
    }
};
inline FieldFrameCache& fieldFrameCache() {
    // Never destroyed: a prefetch may still be baking when the app exits.
    static auto* c = new FieldFrameCache();
    return *c;
}

inline ShaderEnv makeFieldEnv(int bw, int bh, int variant, float seconds, int bucketOverride = -1) {
    const Shader& sh = makeActiveFieldShader();
    const float speed = static_cast<float>(fieldSpeedPermille()) / 1000.f;
    const float eff = fieldStatic() ? 0.f : seconds * speed;
    const int bucketMs = fieldBucketMs();
    ShaderEnv env;
    env.w = bw;
    env.h = bh;
    env.variant = variant;
    env.t = eff;
    env.timeBucket = bucketOverride >= 0 ? bucketOverride
                       : (bucketMs > 0 ? static_cast<int>(eff * 1000.f / static_cast<float>(bucketMs)) %
                                              sh.buckets
                                       : 0);
    env.uniforms = static_cast<uint32_t>(activeFieldIndex()) |
                   (static_cast<uint32_t>(std::max(0, std::min(255, fieldIntensityPct()))) << 8) |
                   (static_cast<uint32_t>(fieldResolution()) << 24);
    return env;
}

inline FieldFrameKey fieldKeyFor(const ShaderEnv& env) {
    return FieldFrameKey{env.w, env.h, env.variant, env.timeBucket, env.uniforms};
}

inline std::shared_ptr<const CellBuffer> bakeActiveField(int w, int h, int variant, float seconds) {
    const Shader& sh = makeActiveFieldShader();
    const int div = fieldResolutionDivisor();
    int bw = 0, bh = 0;
    quantizedBakeDims(w, h, div, bw, bh);
    ShaderEnv env = makeFieldEnv(bw, bh, variant, seconds);
    const FieldFrameKey key = fieldKeyFor(env);
    auto& cache = fieldFrameCache();
    if (auto hit = cache.get(key)) return hit;
    auto buf = std::make_shared<CellBuffer>(bake(sh, env));
    cache.put(key, buf);
    return buf;
}

// Queue the next bucket bake off-thread so the 100ms rollover does not spike
// the render frame. Deduped per key; capped pending count; harmless if aspect
// or knobs change mid-flight (fifo cap bounds memory; render holds its own
// shared_ptr).
inline void prefetchNextField(const ShaderEnv& cur, const Shader& sh, float seconds) {
    if (sh.buckets <= 1 || fieldStatic()) return;
    FieldFrameKey nextKey = fieldKeyFor(cur);
    nextKey.bucket = (cur.timeBucket + 1) % sh.buckets;
    auto& cache = fieldFrameCache();
    if (cache.get(nextKey)) return;
    if (!cache.beginPending(nextKey)) return;
    Shader shCopy = sh;
    ShaderEnv envNext = cur;
    envNext.timeBucket = nextKey.bucket;
    std::thread([&cache, shCopy, envNext, nextKey]() {
        try {
            auto buf = std::make_shared<CellBuffer>(bake(shCopy, envNext));
            cache.put(nextKey, std::move(buf));
        } catch (...) {
            cache.cancelPending(nextKey);
        }
    }).detach();
    (void)seconds;
}

inline void drawFieldBg(inkcell::Surface& s, inkcell::Rect area, int variant, float seconds) {
    if (area.w <= 0 || area.h <= 0) return;
    if (!fieldEnabled()) {
        s.fill(area, " ", theme::base_bg());
        return;
    }
    const Shader& sh = makeActiveFieldShader();
    const int div = fieldResolutionDivisor();
    int bw = 0, bh = 0;
    quantizedBakeDims(area.w, area.h, div, bw, bh);
    ShaderEnv env = makeFieldEnv(bw, bh, variant, seconds);
    auto frame = bakeActiveField(area.w, area.h, variant, seconds);
    if (frame) {
        if (div > 1)
            blitScaled(s, *frame, area.x, area.y, area.w, area.h, area);
        else
            blit(s, *frame, area.x, area.y, BlitMode::Opaque, area);
    }
    prefetchNextField(env, sh, seconds);
}

// Borderless panel — fill only, no ─/│ chrome (field shows at edges).
inline void drawBorderlessPanel(inkcell::Surface& s, inkcell::Rect r, inkcell::Style fill) {
    if (r.w < 1 || r.h < 1) return;
    s.fill(r, " ", fill);
}

}  // namespace leviathan::ui::gfx
