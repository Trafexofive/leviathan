#pragma once
// chat_metrics.hpp — named numbers for the chat scene.
//
// agent_scene.hpp carried its timings, notice lifetimes and clamp widths as
// bare literals (2800, 2200, 1800, 1500, 4500, 128000, 60000, 96/94, 48/46).
// Reading the scene meant reverse-engineering intent from integers, and tuning
// a notice meant hunting every occurrence.
//
// Anything the scene repeats or tunes belongs here with a name that says what
// it is. Values are unchanged from the literals they replace.

namespace cortex::mk3::ui::scenes::metrics {

// ── Notice lifetimes (ms) ──────────────────────────────────────────────────
// How long a transient notice stays on screen. Distinct bands because the
// messages have different weight: a status blip should not linger as long as a
// recovery hint the operator needs to read.
constexpr int kNoticeBriefMs = 1500;   // acknowledgement: "copied", "sent"
constexpr int kNoticeNormalMs = 1800;  // routine outcome
constexpr int kNoticeExtendedMs = 2200;  // needs a moment: model/agent switch
constexpr int kNoticeLongMs = 2800;    // default operator-facing notice
constexpr int kNoticeMediumMs = 2500;  // yank/clipboard acknowledgements
constexpr int kNoticeStickyMs = 4500;  // error / recovery guidance

// ── Input / repetition guards ──────────────────────────────────────────────
constexpr int kRepeatedKeyGuardMs = 450;  // debounce for held-key actions

// ── Context meter fallbacks ────────────────────────────────────────────────
// Only used when the provider catalog says nothing about the model. The real
// window comes from providers::providerKnownContextWindow().
constexpr int kFallbackCtxWindow = 128000;
constexpr int kFallbackCompactAt = 60000;

// ── Inline body clamps ─────────────────────────────────────────────────────
// Truncate-with-ellipsis pairs: over N, cut to N-2 so the glyph fits.
constexpr size_t kBodyClampMax = 48;
constexpr size_t kBodyClampKeep = 46;
constexpr size_t kStringClampMax = 96;
constexpr size_t kStringClampKeep = 94;

}  // namespace cortex::mk3::ui::scenes::metrics
