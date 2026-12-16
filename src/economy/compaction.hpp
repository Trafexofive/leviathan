// ─────────────────────────────────────────────────────────────────────────────
// Context compaction — hybrid of minimal / recommended / profile sugar.
// Canonical docs: docs/manifests/compaction.md
//
// Applies BEFORE history_cap windowing when building the LLM prompt.
// history_cap remains the dumb seatbelt (recomputed every maxTurnsPerCycle).
// ─────────────────────────────────────────────────────────────────────────────
#pragma once

#include <algorithm>
#include <chrono>
#include <cctype>
#include <map>
#include <optional>
#include <sstream>
#include <set>
#include <string>
#include <vector>
#include <filesystem>
#include <fstream>

#include "../core/types.hpp"
#include "profiles.hpp"

namespace cortex {
namespace mk3 {
namespace compaction {

inline CompactionTagPolicy tagOrDefault(const CompactionConfig& cfg, const std::string& name) {
    auto it = cfg.filter.tags.find(name);
    if (it != cfg.filter.tags.end())
        return it->second;
    return cfg.filter.defaultPolicy;
}

// Shared profile baseline per tag key — single source for applyProfile and
// policyForKind's explicit missing-tag fallback (A1.3).
inline CompactionTagPolicy baselinePolicyForKey(const std::string& key) {
    if (key == "user" || key == "parent") return CompactionTagPolicy{"all", 0, 0, true};
    if (key == "thought") return CompactionTagPolicy{"none", 0, 0, true};
    if (key == "action") return CompactionTagPolicy{"tail", 12, 1200, true};
    if (key == "result") return CompactionTagPolicy{"tail", 12, 1000, true};
    if (key == "response") return CompactionTagPolicy{"tail", 4, 4000, true};
    if (key == "agent") return CompactionTagPolicy{"tail", 12, 4000, true};
    if (key == "system") return CompactionTagPolicy{"tail", 12, 1200, true};
    return CompactionTagPolicy{};
}

// A1.4: known tag keys + validation. Unknown tags/keeps/profiles are
// load errors (reported via CompactionConfig::validationErrors and stderr),
// never silently ignored.
inline bool isKnownTagKey(const std::string& key) {
    static const char* kKnown[] = {"user",   "parent", "thought", "action",
                                   "result", "response", "agent",  "system",
                                   "other",  nullptr};
    for (int i = 0; kKnown[i]; ++i)
        if (key == kKnown[i]) return true;
    return false;
}

inline bool isKnownKeepValue(const std::string& keep) {
    return keep == "all" || keep == "tail" || keep == "none";
}

// B3.1: known top-level keys of a compaction:/trim: block.
inline bool isKnownCompactionKey(const std::string& key) {
    static const char* kKnown[] = {"enabled", "profile", "trigger", "cooldown",
                                   "policy", "filter", "overrides", "output",
                                   "archive", "subagents", "protect", "tail", "cap",
                                   "history_cap", "every_turns",
                                   "max_turns_per_cycle", nullptr};
    for (int i = 0; kKnown[i]; ++i)
        if (key == kKnown[i]) return true;
    return false;
}

inline std::vector<std::string> validateCompactionConfig(
    const CompactionConfig& cfg) {
    std::vector<std::string> errs;
    static const char* kProfiles[] = {"", "none", "trim", "light", "balanced",
                                      "aggressive", "archive_first", nullptr};
    bool profOk = false;
    for (int i = 0; kProfiles[i]; ++i)
        if (cfg.profile == kProfiles[i]) profOk = true;
    if (!profOk)
        errs.push_back("unknown compaction profile '" + cfg.profile + "'");
    if (cfg.profile == "trim" && cfg.outputMode == "summarize_llm")
        errs.push_back("contradiction: trim profile forbids summarize_llm");
    if (cfg.triggerContextPct < 0.0 || cfg.triggerContextPct > 1.0)
        errs.push_back("trigger context_pct out of [0,1]: " +
                       std::to_string(cfg.triggerContextPct));
    auto checkPol = [&](const std::string& where, const CompactionTagPolicy& pol) {
        if (!isKnownKeepValue(pol.keep))
            errs.push_back("tag '" + where + "' has unknown keep='" + pol.keep +
                           "' (want all|tail|none)");
        if (pol.keepLast < 0)
            errs.push_back("tag '" + where + "' has negative keep_last");
    };
    checkPol("default", cfg.filter.defaultPolicy);
    for (const auto& [key, pol] : cfg.filter.tags) {
        if (!isKnownTagKey(key))
            errs.push_back("unknown compaction tag '" + key + "'");
        else
            checkPol(key, pol);
    }
    return errs;
}

// Expand profile → base policy (overrides merge later in loader).
inline void applyProfile(CompactionConfig& cfg) {
    std::string p = cfg.profile;
    for (char& c : p)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (p.empty() || p == "none")
        return;

    // Shared baseline
    cfg.filter.defaultPolicy.keep = "tail";
    cfg.filter.defaultPolicy.keepLast = 6;
    cfg.filter.defaultPolicy.truncateChars = 2000;
    for (const char* key : {"user", "parent", "thought", "action", "result",
                          "response", "agent", "system"})
        cfg.filter.tags[key] = baselinePolicyForKey(key);
    if (cfg.filter.neverDrop.empty())
        cfg.filter.neverDrop = {"pin", "open_ask"};
    if (cfg.outputMode.empty())
        cfg.outputMode = "summarize_rules";

    // B2.1: profile deltas are data (profiles.hpp); baseline above is shared.
    const ProfileDef* def = findProfile(p);
    if (!def) def = findProfile("balanced");  // historical fall-through;
    // unknown names are rejected at load by validateCompactionConfig.
    if (def->triggerPct > 0 && cfg.triggerContextPct <= 0)
        cfg.triggerContextPct = def->triggerPct;
    if (def->triggerTokens > 0 && cfg.triggerContextTokens <= 0)
        cfg.triggerContextTokens = def->triggerTokens;
    if (def->defaultKeepLast >= 0)
        cfg.filter.defaultPolicy.keepLast = def->defaultKeepLast;
    for (const auto& [key, pol] : def->tagOverrides)
        cfg.filter.tags[key] = pol;
    cfg.archiveEnabled = def->archiveEnabled;
    if (def->archiveEnabled && cfg.archiveSink.empty())
        cfg.archiveSink = "artifact";
    if (def->outputMode[0])
        cfg.outputMode = def->outputMode;

    if (cfg.cooldownMinTurns <= 0)
        cfg.cooldownMinTurns = (p == "trim") ? 8 : 2;
    // Default turn trigger aligns with max_turns_per_cycle spirit
    if (cfg.triggerTurns <= 0)
        cfg.triggerTurns = 15;
}

inline size_t estimateTokens(const std::string& s) {
    // Better-than-chars/4 without a real tokenizer.
    // Multi-byte glyphs ≈ 1 tok; ASCII ≈ /4; light word floor.
    if (s.empty()) return 0;
    size_t ascii = 0, multi = 0, words = 0;
    bool inWord = false;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            ++ascii;
            bool w = std::isalnum(c) || c == '_' || c == '-';
            if (w && !inWord) ++words;
            inWord = w;
            ++i;
        } else {
            int len = 1;
            if ((c & 0xE0) == 0xC0) len = 2;
            else if ((c & 0xF0) == 0xE0) len = 3;
            else if ((c & 0xF8) == 0xF0) len = 4;
            ++multi;
            inWord = false;
            i += static_cast<size_t>(len);
            if (i > s.size()) break;
        }
    }
    return std::max<size_t>(1, multi + ascii / 4 + words / 8);
}

inline size_t estimateTokens(const std::vector<std::string>& lines) {
    size_t n = 0;
    for (const auto& l : lines)
        n += estimateTokens(l);
    return n;
}

inline int countUserTurns(const std::vector<std::string>& history) {
    int n = 0;
    for (const auto& h : history) {
        if (h.rfind("User: ", 0) == 0)
            ++n;
    }
    return n;
}

enum class LineKind { User, Parent, Agent, System, Other };

inline LineKind classifyLine(const std::string& h) {
    if (h.rfind("User: ", 0) == 0)
        return LineKind::User;
    if (h.rfind("Parent(", 0) == 0)
        return LineKind::Parent;
    if (h.rfind("Agent: ", 0) == 0)
        return LineKind::Agent;
    if (h.rfind("System: ", 0) == 0)
        return LineKind::System;
    return LineKind::Other;
}

inline std::string kindName(LineKind k) {
    switch (k) {
        case LineKind::User:
            return "user";
        case LineKind::Parent:
            return "parent";
        case LineKind::Agent:
            return "agent";
        case LineKind::System:
            return "system";
        default:
            return "other";
    }
}

// A1.3: explicit LineKind -> policy-key table. ONLY Other may fall through
// to cfg.filter.defaultPolicy; the four classified kinds resolve to their named
// tag or the shared baseline — never silently to defaultPolicy. (Thought /
// action / result / response are pseudo-tags handled by finer-tag code.)
struct KindPolicyEntry {
    LineKind kind;
    const char* key;
    bool mayUseDefault;
};
inline constexpr KindPolicyEntry kKindPolicyTable[] = {
    {LineKind::User, "user", false},
    {LineKind::Parent, "parent", false},
    {LineKind::Agent, "agent", false},
    {LineKind::System, "system", false},
    {LineKind::Other, "other", true},
};

inline CompactionTagPolicy policyForKind(const CompactionConfig& cfg, LineKind kind) {
    for (const auto& e : kKindPolicyTable) {
        if (e.kind != kind) continue;
        auto it = cfg.filter.tags.find(e.key);
        if (it != cfg.filter.tags.end()) return it->second;
        if (e.mayUseDefault) return cfg.filter.defaultPolicy;
        return baselinePolicyForKey(e.key);
    }
    return cfg.filter.defaultPolicy;  // unreachable: table covers every LineKind
}

inline bool isNeverDropLine(const std::string& h, const std::vector<std::string>& neverDrop) {
    std::string lower = h;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const auto& nd : neverDrop) {
        std::string key = nd;
        std::transform(key.begin(), key.end(), key.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (key == "pin" &&
            (lower.find("context_pin") != std::string::npos ||
             lower.find("<pin") != std::string::npos || lower.find("[pin]") != std::string::npos))
            return true;
        if (key == "open_ask" &&
            (lower.find("ask_tool") != std::string::npos ||
             lower.find("open_ask") != std::string::npos ||
             lower.find("[ask pending]") != std::string::npos))
            return true;
        if (!key.empty() && lower.find(key) != std::string::npos)
            return true;
    }
    return false;
}

inline std::string humanBytes(size_t n) {
    char buf[32];
    if (n < 1024)
        std::snprintf(buf, sizeof(buf), "%zuB", n);
    else if (n < 1024 * 1024)
        std::snprintf(buf, sizeof(buf), "%.1fKB", static_cast<double>(n) / 1024.0);
    else
        std::snprintf(buf, sizeof(buf), "%.1fMB", static_cast<double>(n) / (1024.0 * 1024.0));
    return buf;
}

// Elision must never be silent: a truncated body that looks complete is how a
// harness makes its model confabulate. The marker states how much was removed
// and how much was total, so the model knows the source is partial and can ask
// for the rest instead of inventing it.
inline std::string truncateBody(const std::string& s, int maxChars) {
    if (maxChars <= 0 || (int)s.size() <= maxChars)
        return s;
    const size_t total = s.size();
    // A2.3: the marker counts toward the budget. Its length depends on the
    // removed byte count, which depends on the head size — iterate to a
    // fixed point (digit counts stabilize within a few rounds).
    auto markerFor = [&](size_t removed) {
        return "\n…[elided " + humanBytes(removed) + " of " +
               humanBytes(total) + "]";
    };
    size_t headLen = static_cast<size_t>(maxChars) > 24
                         ? static_cast<size_t>(maxChars) - 24
                         : 0;
    std::string marker;
    for (int iter = 0; iter < 4; ++iter) {
        marker = markerFor(total - headLen);
        if (headLen + marker.size() <= static_cast<size_t>(maxChars))
            break;
        headLen = static_cast<size_t>(maxChars) > marker.size()
                      ? static_cast<size_t>(maxChars) - marker.size()
                      : 0;
    }
    if (headLen == 0 || headLen + marker.size() > static_cast<size_t>(maxChars)) {
        // Budget too small to carry a truthful marker — hard cut only.
        return s.substr(0, static_cast<size_t>(maxChars));
    }
    return s.substr(0, headLen) + marker;
}

// Strip closed <thought>...</thought> blocks (non-greedy-ish scan).
inline std::string stripThoughts(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        auto open = s.find("<thought", i);
        if (open == std::string::npos) {
            out.append(s, i, std::string::npos);
            break;
        }
        out.append(s, i, open - i);
        auto gt = s.find('>', open);
        if (gt == std::string::npos) {
            out.append(s, open, std::string::npos);
            break;
        }
        auto close = s.find("</thought>", gt + 1);
        if (close == std::string::npos) {
            // unclosed — drop rest of thought start
            break;
        }
        i = close + 10;
    }
    return out;
}

inline bool looksLikeErrorResult(const std::string& s) {
    auto p = s.find("\"success\"");
    if (p != std::string::npos) {
        auto t = s.find("true", p);
        auto f = s.find("false", p);
        if (f != std::string::npos && (t == std::string::npos || f < t))
            return true;
    }
    return s.find("\"error\"") != std::string::npos || s.find("ERROR") != std::string::npos;
}

// A generated elision/ledger marker. Chrome: regenerated, never re-elided.
inline bool isElisionMarker(const std::string& s) {
    return s.find("[elided ") != std::string::npos ||
           s.find("[COMPACTED]") != std::string::npos ||
           s.find("<context_ledger>") != std::string::npos;
}


// A3: source-of-truth protection classes. Instruction = operator/parent
// brief (inviolable). Source = tool results / file reads / command output
// (arrive as System: lines; never dropped while unarchived — dropping is
// only truthful when the archive keeps the body addressable). Narrative =
// agent prose incl. thoughts (drop-eligible). Chrome = generated markers
// and notes (regenerated, always droppable, never protected).
// never_drop (A3.4) is an ADDITIVE user list on top of these classes.
enum class SourceClass { Instruction, Source, Narrative, Chrome };

inline const char* sourceClassName(SourceClass c) {
    switch (c) {
        case SourceClass::Instruction: return "instruction";
        case SourceClass::Source: return "source";
        case SourceClass::Narrative: return "narrative";
        case SourceClass::Chrome: return "chrome";
    }
    return "narrative";
}

inline SourceClass classifySourceClass(const std::string& h, LineKind lk) {
    // Chrome first: a marker/note body must never inherit Source protection
    // from its Agent:/System: prefix.
    std::string body = h;
    for (const char* pfx : {"Agent: ", "System: ", "User: ", "Parent: "}) {
        const std::string p(pfx);
        if (body.rfind(p, 0) == 0) { body = body.substr(p.size()); break; }
    }
    if (body.rfind("[elided ", 0) == 0 || body.rfind("[COMPACTED]", 0) == 0 ||
        body.rfind("<context_ledger>", 0) == 0 ||
        h.find("<context_ledger>") != std::string::npos)  // C1.3 anywhere
        return SourceClass::Chrome;
    switch (lk) {
        case LineKind::User:
        case LineKind::Parent: return SourceClass::Instruction;
        case LineKind::System: return SourceClass::Source;
        case LineKind::Agent:
        case LineKind::Other: return SourceClass::Narrative;
    }
    return SourceClass::Narrative;
}inline std::string correlationId(const std::string& s) {
    auto readTok = [&](size_t from) -> std::string {
        std::string out;
        for (size_t i = from; i < s.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            const bool ok =
                (c < 128) && (std::isalnum(c) || c == 95 || c == 45 || c == 46);
            if (!ok) break;
            out.push_back(static_cast<char>(c));
        }
        return out;
    };
    const size_t id = s.find("id=");
    if (id != std::string::npos) {
        auto tok = readTok(id + 3);
        if (!tok.empty()) return tok;
    }
    const size_t hash = s.find("#");
    if (hash != std::string::npos) {
        auto tok = readTok(hash + 1);
        if (!tok.empty()) return tok;
    }
    return {};
}

inline std::string transformLine(const std::string& h, const CompactionConfig& cfg) {
    LineKind lk = classifyLine(h);
    std::string body = h;
    // Thought stripping uses thought policy even on Agent lines
    auto thoughtPol = tagOrDefault(cfg, "thought");
    if (lk == LineKind::Agent && thoughtPol.keep == "none") {
        if (body.rfind("Agent: ", 0) == 0) {
            body = "Agent: " + stripThoughts(body.substr(7));
        } else {
            body = stripThoughts(body);
        }
    }

    auto pol = policyForKind(cfg, lk);
    // Prefer finer tags when content looks like result
    if (lk == LineKind::System) {
        auto rp = cfg.filter.tags.find("result");
        if (rp != cfg.filter.tags.end())
            pol = rp->second;
    }

    int trunc = pol.truncateChars;
    // P4: operator and parent instructions are never truncated, under any
    // profile and any tag policy. Losing half an instruction is worse than
    // losing a whole tool result: the model cannot tell it was cut.
    if (lk == LineKind::User || lk == LineKind::Parent)
        trunc = 0;
    // Idempotence: a line already carrying a marker is Chrome. Re-eliding it
    // would stack markers and inflate the context we are trying to shrink.
    if (isElisionMarker(body))
        trunc = 0;
    if (lk == LineKind::System && pol.onErrorKeepFull && looksLikeErrorResult(body))
        trunc = 0;

    if (trunc > 0) {
        // Preserve prefix ("Agent: " / "System: ")
        size_t prefix = 0;
        if (body.rfind("Agent: ", 0) == 0)
            prefix = 7;
        else if (body.rfind("System: ", 0) == 0)
            prefix = 8;
        else if (body.rfind("User: ", 0) == 0)
            prefix = 6;
        std::string head = body.substr(0, prefix);
        std::string rest = body.substr(prefix);
        body = head + truncateBody(rest, trunc);
    }
    return body;
}

struct CompactResult {
    std::vector<std::string> lines;  // compacted history slice (full vector replacement view)
    bool didCompact = false;
    int dropped = 0;
    int kept = 0;
    long long durationUs = 0;  // A7 measured wall time of this call
    std::map<std::string, int> droppedByClass;  // A3/A7 measured per class
    std::map<std::string, int> intactByClass;   // kept verbatim, per class
    std::map<std::string, int> elidedByClass;
    // Measured, not extrapolated (plan A7). Sizes are of the real vectors;
    // token figures come from the same estimator the triggers use.
    size_t bytesBefore = 0;
    size_t bytesAfter = 0;
    size_t tokensBefore = 0;
    size_t tokensAfter = 0;
    int elidedLines = 0;    // kept but shortened by transformLine
    int pairedRescued = 0;  // kept only to preserve an action/result pair
    std::string note;  // [COMPACTED] system note body (no prefix)
    // Optional archive payload (markdown/jsonl text) — caller may persist
    std::string archiveBody;
    // C3: dropped-narrative slice awaiting LLM summary (caller fills it).
    std::string summarySlice;
    int summarySliceTokens = 0;
    bool summaryPending = false;
};

inline bool shouldTrigger(const CompactionConfig& cfg, size_t promptTokens, int userTurns,
                          int lastCompactUserTurn, int64_t nowMs = 0,
                          int64_t lastCompactWallMs = 0) {
    if (!cfg.enabled)
        return false;
    int since = userTurns - lastCompactUserTurn;
    if (cfg.cooldownMinTurns > 0 && lastCompactUserTurn >= 0 && since < cfg.cooldownMinTurns)
        return false;
    if (cfg.cooldownMinSeconds > 0 && lastCompactWallMs > 0 && nowMs > 0) {
        int64_t elapsed = nowMs - lastCompactWallMs;
        if (elapsed < static_cast<int64_t>(cfg.cooldownMinSeconds) * 1000)
            return false;
    }

    bool anyTrigger = false;
    bool fired = false;

    if (cfg.triggerContextTokens > 0) {
        anyTrigger = true;
        if ((int)promptTokens >= cfg.triggerContextTokens)
            fired = true;
    }
    if (cfg.triggerContextPct > 0.0 && cfg.modelContextTokens > 0) {
        anyTrigger = true;
        double pct = static_cast<double>(promptTokens) / static_cast<double>(cfg.modelContextTokens);
        if (pct >= cfg.triggerContextPct)
            fired = true;
    }
    if (cfg.triggerTurns > 0) {
        anyTrigger = true;
        // Never treat "never compacted" as immediate fire — that painted
        // COMPACTED on every turn at 5% ctx (lastCompactAtUserTurn init < 0).
        // First fire: only after N user turns. Later: every N turns since last.
        if (lastCompactUserTurn < 0) {
            if (userTurns >= cfg.triggerTurns)
                fired = true;
        } else if (since >= cfg.triggerTurns) {
            fired = true;
        }
    }

    // No triggers configured → do not auto-fire
    if (!anyTrigger)
        return false;
    return fired;
}

// Compact a full history vector. Returns filtered/transformed lines (same order).
inline CompactResult compactHistory(const std::vector<std::string>& history,
                                    const CompactionConfig& cfg) {
    const auto t0 = std::chrono::steady_clock::now();
    CompactResult r;
    if (!cfg.enabled || history.empty()) {
        r.lines = history;
        r.kept = (int)history.size();
        return r;
    }

    // Index by kind for tail selection
    std::map<std::string, std::vector<size_t>> byKind;
    std::vector<bool> protect(history.size(), false);
    for (size_t i = 0; i < history.size(); ++i) {
        if (isNeverDropLine(history[i], cfg.filter.neverDrop))
            protect[i] = true;
        // An error result is the only record of why something failed. Dropping
        // it leaves the model free to invent a cause. Never dropped; it may
        // still be length-limited by the elision marker above.
        const LineKind kind = classifyLine(history[i]);
        const SourceClass sclass = classifySourceClass(history[i], kind);
        // Chrome is regenerated: never protected by class rules. (An
        // additive never_drop hit above may still protect such a line.)
        if (sclass == SourceClass::Chrome) {
            byKind[kindName(kind)].push_back(i);
            continue;
        }
        // A3: Source lines are never dropped while unarchived. With an
        // archive sink the body stays addressable, so tail-drop is truthful.
        if (sclass == SourceClass::Source && cfg.protectSource &&
            !(cfg.archiveEnabled && cfg.archiveSink != "none"))
            protect[i] = true;
        if (kind == LineKind::System && looksLikeErrorResult(history[i]))
            protect[i] = true;
        // P4, absolute: operator and parent instructions are never dropped and
        // never truncated, whatever the profile or tag policy says. A tag policy
        // can describe how narrative is trimmed; it cannot erase the brief.
        if (kind == LineKind::User || kind == LineKind::Parent)
            protect[i] = true;
        byKind[kindName(classifyLine(history[i]))].push_back(i);
    }

    std::vector<bool> keep(history.size(), false);
    for (size_t i = 0; i < history.size(); ++i) {
        if (protect[i])
            keep[i] = true;
    }

    auto applyKind = [&](LineKind kind) {
        const std::string kn = kindName(kind);
        auto pol = policyForKind(cfg, kind);
        auto it = byKind.find(kn);
        if (it == byKind.end())
            return;
        const auto& idxs = it->second;
        if (pol.keep == "all") {
            for (size_t i : idxs)
                keep[i] = true;
            return;
        }
        if (pol.keep == "none") {
            // only protected already marked
            return;
        }
        // tail: keepLast is explicit (0 keeps none; <0 clamped). No silent
        // inheritance from defaultPolicy — loaders default it to 8.
        int n = pol.keepLast;
        if (n < 0)
            n = 0;
        int start = std::max(0, (int)idxs.size() - n);
        for (int j = start; j < (int)idxs.size(); ++j)
            keep[idxs[static_cast<size_t>(j)]] = true;
    };

    // Apply every classified kind via the explicit table (A1.3).
    for (const auto& e : kKindPolicyTable)
        applyKind(e.kind);

    // Honest tag mapping. Tool results arrive as System: lines, so a manifest
    // asking result:{keep: all} must protect them. Before this, that policy was
    // read only by transformLine (truncation) and silently ignored for dropping.
    {
        auto it = cfg.filter.tags.find("result");
        if (it != cfg.filter.tags.end() && it->second.keep == "all") {
            auto sys = byKind.find("system");
            if (sys != byKind.end())
                for (size_t i : sys->second) keep[i] = true;
        }
        auto rt = cfg.filter.tags.find("response");
        if (rt != cfg.filter.tags.end() && rt->second.keep == "all") {
            auto ag = byKind.find("agent");
            if (ag != byKind.end())
                for (size_t i : ag->second) keep[i] = true;
        }
    }

    // ── A4: action<->result pairing ─────────────────────────────────────
    // A result without its call reads as a standalone fact, and a call without
    // its result reads as unattempted work. Either orphan is a lie the model
    // will build on, so keeping one member of an id group keeps the group.
    {
        std::map<std::string, std::vector<size_t>> byId;
        for (size_t i = 0; i < history.size(); ++i) {
            const auto id = correlationId(history[i]);
            if (!id.empty()) byId[id].push_back(i);
        }
        for (const auto& [id, idxs] : byId) {
            if (idxs.size() < 2) continue;
            bool anyKept = false;
            for (size_t i : idxs)
                if (keep[i]) { anyKept = true; break; }
            if (!anyKept) continue;
            for (size_t i : idxs) {
                if (!keep[i]) {
                    keep[i] = true;
                    r.pairedRescued++;
                }
            }
        }
    }

    for (const auto& h : history) r.bytesBefore += h.size();
    r.tokensBefore = estimateTokens(history);

    std::set<std::string> elidedIds;  // A4.4 paired-marker tracking
    std::ostringstream arch;
    if (cfg.archiveEnabled && cfg.archiveSink != "none") {
        arch << "# compact archive\n\n";
    }

    for (size_t i = 0; i < history.size(); ++i) {
        if (!keep[i]) {
            r.dropped++;
            r.droppedByClass[sourceClassName(
                classifySourceClass(history[i], classifyLine(history[i])))]++;
            if (cfg.archiveEnabled && cfg.archiveSink != "none") {
                arch << "## dropped [" << kindName(classifyLine(history[i])) << "] @" << i << "\n\n";
                arch << history[i] << "\n\n";
            }
            // C3.1/C3.2: dropped NARRATIVE lines feed the LLM slice (hard
            // cap); Source lines never enter it (archive pointers only).
            if (cfg.outputMode == "summarize_llm" &&
                classifySourceClass(history[i], classifyLine(history[i])) ==
                    SourceClass::Narrative) {
                const size_t capChars =
                    static_cast<size_t>(std::max(64, std::min(4096, cfg.summarizeMaxTokens))) * 12;
                if (r.summarySlice.size() < capChars) {
                    if (!r.summarySlice.empty()) r.summarySlice += "\n";
                    r.summarySlice += history[i];
                }
                if (!r.summaryPending) {
                    r.summaryPending = true;
                    r.lines.push_back("Agent: [compact summary pending]");
                    r.kept++;
                }
            }
            continue;
        }
        std::string transformed = transformLine(history[i], cfg);
        // A4.4: when both members of a pair are elided, the second carries
        // ONE paired marker referencing the pair instead of a second byte
        // accounting marker (the action line already reported the loss).
        {
            const std::string cid = correlationId(history[i]);
            const bool thisElided = transformed.size() < history[i].size();
            if (!cid.empty() && thisElided && elidedIds.count(cid)) {
                const size_t mpos = transformed.find("[elided ");
                if (mpos != std::string::npos) {
                    const size_t mend = transformed.find(']', mpos);
                    if (mend != std::string::npos)
                        transformed = transformed.substr(0, mpos) +
                                      "[elided with paired id=" + cid + "]" +
                                      transformed.substr(mend + 1);
                }
            } else if (!cid.empty() && thisElided) {
                elidedIds.insert(cid);
            }
        }
        {
            const auto sc = classifySourceClass(history[i], classifyLine(history[i]));
            if (transformed.size() < history[i].size()) {
                r.elidedLines++;
                r.elidedByClass[sourceClassName(sc)]++;
                // A8.1: elided originals archive too (markers must resolve).
                if (cfg.archiveEnabled && cfg.archiveSink != "none") {
                    arch << "## elided [" << kindName(classifyLine(history[i])) << "] @" << i << "\n\n";
                    arch << history[i] << "\n\n";
                }
            } else if (transformed == history[i]) {
                r.intactByClass[sourceClassName(sc)]++;
            }
        }
        r.lines.push_back(transformed);
        r.kept++;
    }

    for (const auto& h : r.lines) r.bytesAfter += h.size();
    r.tokensAfter = estimateTokens(r.lines);

    r.didCompact = r.dropped > 0 || r.lines.size() != history.size();
    // Always mark didCompact when we ran transforms that shrink thoughts even if count same
    if (!r.didCompact) {
        for (size_t i = 0; i < history.size() && i < r.lines.size(); ++i) {
            if (history[i] != r.lines[i]) {
                r.didCompact = true;
                break;
            }
        }
    }

    // ── C1: context ledger replaces the count-only note ───────────────
    // Machine-parseable "key: value" lines inside <context_ledger>, all
    // numbers measured from the real vectors (A7). Chrome class: the
    // ledger itself is regenerated each compaction, never elided (C1.3).
    if (r.didCompact &&
        (cfg.outputMode == "summarize_rules" || cfg.outputMode == "summarize_llm") &&
        (r.dropped > 0 || r.elidedLines > 0)) {
        auto cls = [&](const std::map<std::string, int>& m, const char* k) {
            auto it = m.find(k);
            return it == m.end() ? 0 : it->second;
        };
        std::ostringstream note;
        note << "<context_ledger>\n";
        note << "dropped: " << r.dropped << " (source:" << cls(r.droppedByClass, "source")
             << " narrative:" << cls(r.droppedByClass, "narrative")
             << " chrome:" << cls(r.droppedByClass, "chrome")
             << " instruction:" << cls(r.droppedByClass, "instruction") << ")\n";
        note << "elided: " << r.elidedLines << " (source:" << cls(r.elidedByClass, "source")
             << " narrative:" << cls(r.elidedByClass, "narrative") << ")\n";
        note << "intact_instruction: " << cls(r.intactByClass, "instruction") << "\n";
        note << "intact_source: " << cls(r.intactByClass, "source") << "\n";
        if (!r.lines.empty()) {
            std::string oldest = r.lines.front();
            for (auto& ch : oldest) if (ch == '\n') ch = ' ';
            if (oldest.size() > 48) oldest = oldest.substr(0, 48) + "...";
            note << "oldest_retained: \"" << oldest << "\"\n";
        }
        note << "tokens: " << r.tokensBefore << "->" << r.tokensAfter << "\n";
        note << "archive: "
             << ((cfg.archiveEnabled && cfg.archiveSink != "none" &&
                    (r.dropped > 0 || r.elidedLines > 0))
                     ? cfg.archiveSink + " dropped=" + std::to_string(r.dropped) + " elided=" + std::to_string(r.elidedLines)
                     : std::string("none"))
             << "\n";
        note << "</context_ledger>";
        r.note = note.str();
    }
    if (cfg.archiveEnabled && cfg.archiveSink != "none" &&
        (r.dropped > 0 || r.elidedLines > 0))
        r.archiveBody = arch.str();

    if (r.summaryPending) {
        r.summarySliceTokens = static_cast<int>(estimateTokens(r.summarySlice));
        if (!r.note.empty()) {
            const size_t close = r.note.rfind("</context_ledger>");
            const std::string sline =
                "summarize: pending slice_tokens=" +
                std::to_string(r.summarySliceTokens) + "\n";
            if (close != std::string::npos)
                r.note.insert(close, sline);
        }
    }
    r.durationUs = std::chrono::duration_cast<std::chrono::microseconds>(
                       std::chrono::steady_clock::now() - t0)
                       .count();
    return r;
}


// ── C2: ctx:// archive retrieval ──────────────────────────────────────
// Address form: ctx://<sessionId>/<turn> resolves to
//   <baseDir>/<sessionId>/t<turn>.md (fallback .jsonl)
// An explicit filename (contains a dot) is used verbatim under the
// session dir. Traversal segments are rejected.
inline bool parseCtxAddress(const std::string& addr, std::string& sessionOut,
                            std::string& fileOut) {
    const std::string pfx = "ctx://";
    if (addr.rfind(pfx, 0) != 0) return false;
    const std::string rest = addr.substr(pfx.size());
    const size_t slash = rest.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 >= rest.size())
        return false;
    const std::string sess = rest.substr(0, slash);
    const std::string file = rest.substr(slash + 1);
    auto segOk = [](const std::string& s) {
        if (s.empty() || s == "." || s == "..") return false;
        for (char c : s) {
            const unsigned char u = static_cast<unsigned char>(c);
            if (!(std::isalnum(u) || c == '-' || c == '_' || c == '.'))
                return false;
        }
        return s.find("..") == std::string::npos;
    };
    if (!segOk(sess) || !segOk(file)) return false;
    sessionOut = sess;
    fileOut = file.find('.') != std::string::npos
                  ? file
                  : "t" + file + ".md";
    return true;
}

inline std::optional<std::string> readCtxAddress(const std::string& addr,
                                                 const std::string& baseDir) {
    std::string sess, file;
    if (!parseCtxAddress(addr, sess, file)) return std::nullopt;
    namespace fs = std::filesystem;
    const fs::path dir = fs::path(baseDir) / sess;
    std::vector<fs::path> candidates = {dir / file};
    if (file.size() > 3 && file.substr(file.size() - 3) == ".md")
        candidates.push_back(dir / (file.substr(0, file.size() - 3) + ".jsonl"));
    for (const auto& p : candidates) {
        std::ifstream in(p, std::ios::binary);
        if (!in) continue;
        std::string body((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
        if (in.bad()) return std::nullopt;
        return body;
    }
    return std::nullopt;
}

// D3.1: rebuild pre-compaction history from an archive body + the retained
// (post-compaction) lines. Dropped lines carry their original index
// ("## dropped [kind] @<i>"); legacy archives without @index append their
// dropped lines at the end, in encounter order. Elided-but-retained lines
// stay elided \u2014 rebuild is exact for drops, best-effort for elisions
// (the archive stores dropped bodies only, by design A8.1).
inline std::vector<std::string> rebuildHistory(const std::string& archiveBody,
                                               const std::vector<std::string>& retained) {
    struct Drop { int pos; std::string text; };
    std::vector<Drop> drops;
    {
        const std::string marker = "## dropped [";
        size_t at = 0;
        while (true) {
            const size_t m = archiveBody.find(marker, at);
            if (m == std::string::npos) break;
            const size_t hdrEnd = archiveBody.find('\n', m);
            if (hdrEnd == std::string::npos) break;
            int pos = -1;
            const size_t atSign = archiveBody.rfind('@', hdrEnd);
            const size_t hdrStart = archiveBody.rfind(marker, hdrEnd);
            if (atSign != std::string::npos && atSign > hdrStart) {
                try { pos = std::stoi(archiveBody.substr(atSign + 1)); } catch (...) { pos = -1; }
            }
            size_t bodyStart = hdrEnd + 1;
            while (bodyStart < archiveBody.size() && archiveBody[bodyStart] == '\n') ++bodyStart;
            const size_t next = archiveBody.find(marker, bodyStart);
            std::string text = archiveBody.substr(
                bodyStart, (next == std::string::npos ? archiveBody.size() : next) - bodyStart);
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
                text.pop_back();
            // Archive bodies are single history lines; embedded newlines from
            // the original line are preserved verbatim above.
            drops.push_back({pos, text});
            at = (next == std::string::npos) ? archiveBody.size() : next;
        }
    }
    const size_t total = retained.size() + drops.size();
    std::vector<std::string> slots(total);
    std::vector<char> filled(total, 0);
    std::vector<std::string> legacy;
    for (const auto& d : drops) {
        if (d.pos >= 0 && d.pos < (int)total && !filled[static_cast<size_t>(d.pos)]) {
            slots[static_cast<size_t>(d.pos)] = d.text;
            filled[static_cast<size_t>(d.pos)] = 1;
        } else {
            legacy.push_back(d.text);
        }
    }
    size_t ri = 0;
    std::vector<std::string> out;
    out.reserve(total);
    for (size_t i = 0; i < total; ++i) {
        if (filled[i]) { out.push_back(slots[i]); continue; }
        if (ri < retained.size()) { out.push_back(retained[ri++]); continue; }
        if (!legacy.empty()) { out.push_back(legacy.front()); legacy.erase(legacy.begin()); continue; }
        break;
    }
    return out;
}
// Resolve history window start under history_cap + every_turns.
// userTurns = count of User: lines in full history.
// Returns histStart index into history.

// ── A8: atomic archive persistence ────────────────────────────────────
// writeArchiveAtomic writes `body` to dir/fileName via temp+rename (never
// a partial final file), then appends one JSON line to dir/index.jsonl.
// Returns false on ANY failure (caller must abort compaction — fail
// closed: markers must never point at missing bodies).
inline bool writeArchiveAtomic(const std::string& dir, const std::string& fileName,
                               const std::string& body,
                               const std::string& indexLine) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return false;
    const fs::path tmp = fs::path(dir) / (fileName + ".tmp");
    const fs::path fin = fs::path(dir) / fileName;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << body;
        out.flush();
        if (!out) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, fin, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    if (!indexLine.empty()) {
        std::ofstream idx(fs::path(dir) / "index.jsonl",
                          std::ios::binary | std::ios::app);
        if (!idx) return false;
        idx << indexLine << "\n";
        idx.flush();
        if (!idx) return false;
    }
    return true;
}
inline size_t resolveHistoryWindowStart(size_t historySize, int historyCap, int everyTurns,
                                        int userTurns, int& ioAppliedAtUserTurn,
                                        size_t& ioFrozenStart) {
    if (historyCap <= 0 || historySize <= (size_t)historyCap) {
        ioFrozenStart = 0;
        return 0;
    }
    size_t desired = historySize - static_cast<size_t>(historyCap);

    // First apply
    if (ioAppliedAtUserTurn < -999999) {
        ioFrozenStart = desired;
        ioAppliedAtUserTurn = userTurns;
        return ioFrozenStart;
    }

    int every = everyTurns;
    if (every < 0)
        every = 15;
    if (every == 1)
        every = 8;  // every user-turn reclamps bust prefix cache
    // every == 0 → never recompute after first
    bool recompute = (every > 1 && (userTurns - ioAppliedAtUserTurn) >= every);
    if (recompute) {
        ioFrozenStart = desired;
        ioAppliedAtUserTurn = userTurns;
    }
    // Frozen start must not exceed desired max (if history shrank) or go past end
    if (ioFrozenStart > desired)
        ioFrozenStart = desired;
    if (ioFrozenStart >= historySize)
        ioFrozenStart = historySize > 0 ? historySize - 1 : 0;
    return ioFrozenStart;
}

}  // namespace compaction
}  // namespace mk3
}  // namespace cortex
