#pragma once
// run_loop_state.hpp — the vocabulary of Agent::runLoop.
//
// runLoop used to be a single ~650-line function with its completion policy
// built by an inline lambda, its limits as bare literals inline (120/600/8000)
// and ten loose control flags threaded through the body. Nothing could be read
// or changed in isolation.
//
// This header holds the three things that are *policy*, not flow:
//
//   Limits            every bound the loop enforces, derived from config in one
//                     place instead of scattered literals.
//   CompletionPolicy   how bare / non-final model output is treated, resolved
//                     once from config (replaces the inline enum + lambda).
//   State             the turn's control flags, named and grouped so the loop
//                     body reads as decisions rather than booleans.
//
// Flow stays in run_loop.cpp. Nothing here owns I/O, timing or history.

#include <cstddef>
#include <string>

#include "src/core/agent.hpp"

namespace cortex::mk3::runloop {

// ── Limits ─────────────────────────────────────────────────────────────────
// Sub-agent joins get a floor because a child turn legitimately runs minutes;
// the old inline 120/600 pair was invisible at the call site.
struct Limits {
    static constexpr int kSubagentJoinFloorSec = 120;
    static constexpr int kSubagentJoinDefaultSec = 600;
    static constexpr size_t kMaxSalvageBytes = 8000;

    int workCap = 1;      // usable turns before finalization
    int joinFloorSec = kSubagentJoinFloorSec;
    int joinDefaultSec = kSubagentJoinDefaultSec;

    static Limits from(const AgentConfig& config) {
        Limits l;
        l.workCap = std::max(1, config.iterationCap);
        return l;
    }
};

// ── Completion policy ──────────────────────────────────────────────────────
// Recover  — nudge the model back onto protocol (default in normal mode).
// Promote  — accept protocol-less output as the final answer (autonomous).
// Strict   — refuse to accept anything without an explicit final response.
enum class CompletionPolicy { Recover, Promote, Strict };

inline CompletionPolicy resolveCompletionPolicy(const AgentConfig& config) {
    if (config.completionPolicy == "strict") return CompletionPolicy::Strict;
    if (config.completionPolicy == "promote") return CompletionPolicy::Promote;
    if (config.completionPolicy == "recover") return CompletionPolicy::Recover;
    if (config.runtimeMode == "autonomous") return CompletionPolicy::Promote;
    return CompletionPolicy::Recover;
}

// ── Turn state ─────────────────────────────────────────────────────────────
struct State {
    // Protocol recovery bookkeeping.
    bool incompleteNoted = false;    // at most one BARE_TEXT/NONFINAL notice per turn
    bool finalizationTurn = false;   // tools disabled, model gets a last chance
    bool finalizationDone = false;

    // Salvage holds.
    std::string lastSalvage;         // most recent non-final <response> body
    std::string lastThoughtContent;  // last thought block, for recovery prompts
    std::string limitReason;         // why finalization was entered

    void reset() { *this = State{}; }
};

}  // namespace cortex::mk3::runloop
