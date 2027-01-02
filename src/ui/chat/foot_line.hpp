#pragma once
// The chat footer in one line, under the composer. It changes with the state:
//   idle      who answers, how the last turn went, how full the context is
//   working   what is running, for how long, which step
//   trouble   what is wrong, what happens next, the key that stops it
// The composer's bottom edge is the context gauge, so it costs no row. The
// rest (cache, arms, history, mode...) is in the details under the line, on
// Ctrl-F, and a value comes forward by itself only when it is about to matter.
// The three-row panel it replaced is still there: Settings, CHAT, Footer.
//
// footerLine() decides the words; fitFootLine() drops the least important
// until they fit; drawing knows nothing about either.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "inkcell/surface.hpp"
#include "inkcell/text.hpp"
#include "src/core/cost.hpp"
#include "src/ui/chat/chat_footer.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::chat {

// Transport errors in plain words; anything unknown stays as it came.
inline std::string plainProviderError(const std::string& raw) {
    auto has = [&](const char* s) { return raw.find(s) != std::string::npos; };
    if (has("429")) {
        const size_t at = raw.find("(asks to wait "), end = at == std::string::npos ? at : raw.find(')', at);
        return end == std::string::npos ? "rate limited" : "rate limited, " + raw.substr(at + 1, end - at - 1);
    }
    if (has("401") || has("403")) return "key refused";
    if (has("402")) return "out of credit";
    if (has("404")) return "no such model";
    if (has("connect to server") || has("Failed to connect")) return "can't connect";
    if (has("resolve host")) return "no such host";
    if (has("timed out") || has("Timeout") || has("stall")) return "no answer in time";
    if (has("empty-response") || has("empty response")) return "empty answer";
    const size_t http = raw.find("HTTP 5");
    if (http != std::string::npos) return "server error " + raw.substr(http + 5, 3);
    std::string s = raw.substr(0, raw.find('\n'));
    for (const char* lead : {"CURL error: ", "provider_error: "})
        if (s.rfind(lead, 0) == 0) s = s.substr(std::string(lead).size());
    return s;
}

// "[RETRY] primary x/y · attempt 4/9 · reason" from the harness.
inline bool parseRetryNote(const std::string& note, int& attempt, int& max, std::string& reason) {
    const size_t at = note.find(" attempt ");
    if (note.rfind("[RETRY]", 0) != 0 || at == std::string::npos) return false;
    if (std::sscanf(note.c_str() + at, " attempt %d/%d", &attempt, &max) != 2) return false;
    const size_t dot = note.find(" · ", at);
    reason = dot == std::string::npos ? "" : plainProviderError(note.substr(dot + std::string(" · ").size()));
    return true;
}

// ── The line ─────────────────────────────────────────────────────────────

enum class FootTone : uint8_t { Bright, Text, Muted, Dim, Key, Live, Warn, Bad };

// `keep` is how long a piece survives as the line narrows; the highest on the
// left is cut with an ellipsis rather than dropped.
struct FootPiece {
    std::string s;
    FootTone tone = FootTone::Text;
    int keep = 50;
};
struct FootLine {
    std::vector<FootPiece> left, right;
};

inline float footerCtxFrac(const ChatFooterModel& f) {
    return f.ctxMaxTokens > 0
               ? std::min(1.f, static_cast<float>(std::max(0, f.ctxUsedTokens)) / static_cast<float>(f.ctxMaxTokens))
               : 0.f;
}

inline std::string footerPct(float frac) {
    const float p = frac * 100.f;
    if (p > 0.f && p < 1.f) return "<1%";
    return std::to_string(static_cast<int>(p + .5f)) + "%";
}

inline std::string footerVerb(const ChatFooterModel& f) {
    const std::string& k = f.phaseKey;
    std::string s;
    if (k == "think") s = "thinking";
    else if (k == "reply") s = "answering";
    else if (k == "ask") s = "waiting for your answer";
    else if (k == "cancel") s = "stopping";
    else if (k == "delegate")
        return f.childPending > 1 ? std::to_string(f.childPending) + " agents are working"
                                  : (f.phaseDetail.empty() ? "A child agent" : f.phaseDetail) + " is working";
    else if (k == "act") s = f.phaseDetail.empty() ? "running a tool" : f.phaseDetail;
    else s = "waiting for " + (f.model.empty() ? std::string("the model") : f.model);
    if (!s.empty()) s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

inline FootLine footerLine(const ChatFooterModel& f) {
    FootLine L;
    auto left = [&](std::string s, FootTone t, int keep) { L.left.push_back({std::move(s), t, keep}); };
    auto right = [&](std::string s, FootTone t, int keep) { L.right.push_back({std::move(s), t, keep}); };
    const std::string who = f.provider.empty() ? "the provider" : f.provider;

    // What comes forward in any state, because it is about to bite.
    const float ctx = footerCtxFrac(f);
    const float armTok = static_cast<float>(f.trimArmTokens > 0 && f.compactArmTokens > 0
                                                ? std::min(f.trimArmTokens, f.compactArmTokens)
                                                : std::max(f.trimArmTokens, f.compactArmTokens));
    const bool trimsFirst = f.trimArmTokens > 0 && (f.compactArmTokens <= 0 || f.trimArmTokens <= f.compactArmTokens);
    const bool nearArm = armTok > 0 && static_cast<float>(f.ctxUsedTokens) >= .8f * armTok;
    const bool nearCap = f.maxCostUsd > 0 && f.costUsd >= .8 * f.maxCostUsd;
    auto pressing = [&] {
        if (f.othersAsking > 0)
            right(std::to_string(f.othersAsking) + (f.othersAsking == 1 ? " other asks" : " others ask"), FootTone::Warn, 76);
        if (f.othersLive > 0)
            right(std::to_string(f.othersLive) + (f.othersLive == 1 ? " other live" : " others live"), FootTone::Live, 62);
        if (f.allCapUsd > 0 && f.allUsd >= .8 * f.allCapUsd)
            right("all sessions " + formatUsd(f.allUsd) + " of " + formatUsd(f.allCapUsd), f.allUsd >= f.allCapUsd ? FootTone::Bad : FootTone::Warn, 74);
        if (nearCap)
            right(formatUsd(f.costUsd) + " of " + formatUsd(f.maxCostUsd), f.costUsd >= f.maxCostUsd ? FootTone::Bad : FootTone::Warn, 75);
        if (f.compactedRecently && !f.lastEconomyCode.empty())
            right(f.lastEconomyCode == "TRIM" ? "trimmed" : f.lastEconomyCode == "TAIL" ? "oldest turns dropped" : "compacted", FootTone::Warn, 66);
        else if (nearArm)
            right(std::string(trimsFirst ? "trims" : "compacts") + " at " + footerPct(armTok / static_cast<float>(std::max(1, f.ctxMaxTokens))), FootTone::Warn, 65);
    };
    auto context = [&](bool full) {
        if (full) right(fmtTok(f.ctxUsedTokens) + " of " + fmtTok(f.ctxMaxTokens), FootTone::Dim, 40);
        right(footerPct(ctx), ctx >= .85f ? FootTone::Bad : ctx >= .6f ? FootTone::Warn : FootTone::Muted, 90);
    };

    if (f.running && !f.failed) {
        if (f.phaseKey == "cancel") {
            left(footerSpinner(f.nowMs), FootTone::Warn, 99);
            left("Stopping", FootTone::Warn, 100);
            return L;
        }
        if (f.retryAttempt > 0) {
            left("▲", FootTone::Warn, 99);
            std::string why = f.retryReason.empty() ? "no answer" : f.retryReason;
            why[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(why[0])));
            left(why, FootTone::Warn, 100);
            left("trying again on " + who + (f.retryInMs >= 1000 ? " in " + std::to_string((f.retryInMs + 999) / 1000) + "s" : ""), FootTone::Text, 80);
            if (f.retryShared) left("waiting along with another session", FootTone::Muted, 70);
            else left("attempt " + std::to_string(f.retryAttempt) + (f.retryMax > 0 ? " of " + std::to_string(f.retryMax) : ""), FootTone::Muted, 70);
        } else if (footerStalled(f)) {
            left("▲", FootTone::Warn, 99);
            left("Nothing from " + who + " for " + std::to_string(f.silentSec) + "s", FootTone::Warn, 100);
            left("reconnects by itself", FootTone::Text, 70);
        } else {
            left(f.phaseKey == "ask" ? "◆" : footerSpinner(f.nowMs), FootTone::Live, 99);
            left(footerVerb(f), FootTone::Bright, 100);
            if (f.phaseKey != "delegate" && f.pendingOps > 1)
                left("and " + std::to_string(f.pendingOps - 1) + " more", FootTone::Muted, 60);
            if (f.turnElapsedMs > 0) left(footerFmtElapsed(f.turnElapsedMs), FootTone::Muted, 85);
            if (f.silentSec >= 8 && f.pendingOps <= 0)
                left("quiet for " + std::to_string(f.silentSec) + "s", FootTone::Warn, 75);
            if (f.iterCurrent > 1 || f.iterMax <= 1) {
                const bool nearEnd = f.iterMax > 0 && f.iterCurrent * 5 >= f.iterMax * 4;
                if (f.iterCurrent > 0)
                    left("step " + std::to_string(f.iterCurrent) + (nearEnd ? " of " + std::to_string(f.iterMax) : ""),
                         nearEnd ? FootTone::Warn : FootTone::Muted, nearEnd ? 78 : 55);
            }
        }
        if (f.queuedSteer > 0) left("your note goes in next", FootTone::Live, 65);
        pressing();
        context(true);
        if (f.retryAttempt > 0 || footerStalled(f)) right("Ctrl-X stops", FootTone::Key, 95);
        return L;
    }
    if (f.failed) {
        left("✖", FootTone::Bad, 99);
        left(f.failText.empty() ? "The turn failed" : f.failText, FootTone::Bad, 100);
        if (f.turnElapsedMs > 0) right("after " + footerFmtElapsed(f.turnElapsedMs), FootTone::Dim, 42);
        pressing();
        context(false);
        return L;
    }
    if (f.phaseKey == "ask") {
        left("◆", FootTone::Live, 99);
        left((f.agentName.empty() ? "The agent" : f.agentName) + " is waiting for your answer", FootTone::Bright, 100);
    } else if (!f.note.empty()) {
        left(f.note, FootTone::Text, 100);
    } else {
        left(f.agentName.empty() ? "no agent" : f.agentName, FootTone::Bright, 100);
        const std::string& m = f.model.empty() ? f.provider : f.model;
        if (!m.empty()) left(m, FootTone::Muted, 85);
        if (f.bodyMode > 0)
            left(std::string(viewName(f.bodyMode)) + " view", FootTone::Dim, 50);
    }
    if (f.note.empty() && f.phaseKey != "ask") {
        if (!f.runtimeMode.empty() && f.runtimeMode != "normal") left(f.runtimeMode, FootTone::Dim, 35);
        if (f.thinkingLevel != "off" && !f.thinkingLevel.empty()) left("thinks " + f.thinkingLevel, FootTone::Dim, 30);
        if (f.turnElapsedMs > 0) {
            std::string last = "last turn " + footerFmtElapsed(f.turnElapsedMs);
            if (f.iterCurrent > 1) last += ", " + std::to_string(f.iterCurrent) + " steps";
            right(last, FootTone::Dim, 42);
        }
        if (f.promptTokens > 0) right(std::to_string(f.cachedTokens * 100 / f.promptTokens) + "% cached", FootTone::Dim, 32);
        if (f.priceKind == 2 && f.costUsd > 0 && !nearCap) right(formatUsd(f.costUsd), FootTone::Muted, 60);
    }
    pressing();
    context(true);
    return L;
}

// Drop the least important pieces until both sides fit in `w` cells.
inline void fitFootLine(FootLine& L, int w) {
    auto cells = [](const FootPiece& p) {
        return inkcell::text::display_width(p.s);
    };
    auto width = [&] {
        int n = L.left.empty() || L.right.empty() ? 0 : 3;
        for (const auto* side : {&L.left, &L.right})
            for (size_t i = 0; i < side->size(); ++i) n += cells((*side)[i]) + (i ? ((*side)[i - 1].keep == 99 ? 1 : 3) : 0);
        return n;
    };
    while (width() > w) {
        std::vector<FootPiece>* from = nullptr;
        size_t at = 0;
        for (auto* side : {&L.left, &L.right})
            for (size_t i = 0; i < side->size(); ++i)
                if ((*side)[i].keep < 99 && (!from || (*side)[i].keep < (*from)[at].keep)) from = side, at = i;
        if (!from) break;
        from->erase(from->begin() + static_cast<long>(at));
    }
    const int over = width() - w;
    if (over > 0)
        for (auto& p : L.left)
            if (p.keep == 100) p.s = inkcell::text::truncate(p.s, std::max(1, cells(p) - over));
}

inline void drawFooterLine(inkcell::Surface& s, inkcell::Rect r, const ChatFooterModel& f) {
    FootLine L = footerLine(f);
    fitFootLine(L, r.w);
    auto style = [](FootTone t) {
        switch (t) {
            case FootTone::Bright: return theme::bright();
            case FootTone::Muted: return theme::muted();
            case FootTone::Dim: return theme::dim();
            case FootTone::Key: return theme::cyan_soft();
            case FootTone::Live: return theme::green();
            case FootTone::Warn: return theme::amber();
            case FootTone::Bad: return theme::red();
            default: return theme::text();
        }
    };
    auto put = [&](const std::vector<FootPiece>& side, int x) {
        for (size_t i = 0; i < side.size(); ++i) {
            if (i) x += side[i - 1].keep == 99 ? 1 : 3;
            x = theme::ink(s, {x, r.y}, side[i].s, style(side[i].tone));
        }
        return x;
    };
    put(L.left, r.x);
    int rw = 0;
    for (size_t i = 0; i < L.right.size(); ++i)
        rw += (i ? 3 : 0) + inkcell::text::display_width(L.right[i].s);
    put(L.right, r.right() - rw);
}

// ── The details ──────────────────────────────────────────────────────────

using FootFact = std::pair<std::string, std::string>;

// Most asked first: a short terminal shows the top of this list.
inline std::vector<FootFact> footerFacts(const ChatFooterModel& f) {
    std::vector<FootFact> v;
    auto add = [&](const char* k, std::string s) { if (!s.empty()) v.emplace_back(k, std::move(s)); };
    const auto at = [&](int tok) { return fmtTok(tok) + " (" + footerPct(static_cast<float>(tok) / static_cast<float>(std::max(1, f.ctxMaxTokens))) + ")"; };
    add("provider", f.provider);
    add("tokens", f.totalTokens > 0 ? formatTokensShort(f.totalTokens) : "0");
    add("cached", f.promptTokens > 0 ? std::to_string(f.cachedTokens * 100 / f.promptTokens) + "%" : "");
    add("spent", f.priceKind == 1 ? "free" : formatUsd(f.costUsd) + (f.maxCostUsd > 0 ? " of " + formatUsd(f.maxCostUsd) : "") + (f.priceKind == 0 ? ", price unknown" : ""));
    add("all sessions", f.allUsd > 0 || f.allCapUsd > 0 ? formatUsd(f.allUsd) + (f.allCapUsd > 0 ? " of " + formatUsd(f.allCapUsd) : "") : "");
    add("trims at", f.trimArmTokens > 0 ? at(f.trimArmTokens) : "off");
    add("compacts at", f.compactArmTokens > 0 ? at(f.compactArmTokens) + (f.compactProfile.empty() ? "" : " " + f.compactProfile) : "off");
    add("history", std::to_string(f.historyUsed) + (f.historyMax > 0 ? " of " + std::to_string(f.historyMax) : ""));
    add("tail", f.tailCap > 0 ? std::to_string(f.tailCap) : "off");
    add("step", std::to_string(f.iterCurrent) + " of " + std::to_string(f.iterMax));
    add("last turn", !f.running && f.turnElapsedMs > 0 ? footerFmtElapsed(f.turnElapsedMs) : "");
    add("turns", std::to_string(f.turnCount));
    add("mode", f.runtimeMode);
    add("thinking", f.thinkingLevel);
    if (f.temperature >= 0) {
        char b[16];
        std::snprintf(b, sizeof b, "%.2f", f.temperature);
        add("temperature", b);
    }
    add("session", suffix8(f.sessionId));
    add("folder", shortHomePath(f.path));
    return v;
}

inline int footerFactCols(int w) { return std::max(1, std::min(4, (w + 3) / 31)); }

inline int footLineHeight(const ChatFooterModel& f, int maxAvail, int w) {
    if (maxAvail < 1) return 0;
    if (!f.details) return 1;
    const int cols = footerFactCols(w - 4), n = static_cast<int>(footerFacts(f).size());
    return std::min(1 + (n + cols - 1) / cols, std::max(1, std::min(7, maxAvail)));
}

// The composer's last row: how much of the window is used, and where the next
// trim or compaction sits. While a turn runs, a light travels along it.
inline void drawContextRail(inkcell::Surface& s, inkcell::Rect r, const ChatFooterModel& f, bool moving) {
    if (r.w < 8 || f.ctxMaxTokens <= 0) return;
    const float frac = footerCtxFrac(f);
    const float fill = frac * static_cast<float>(r.w);
    const auto on = frac >= .85f ? theme::red() : frac >= .6f ? theme::amber() : theme::cyan();
    auto armAt = [&](int tok) {
        return tok > 0 && tok < f.ctxMaxTokens
                   ? std::min(r.w - 1, static_cast<int>(static_cast<float>(tok) / static_cast<float>(f.ctxMaxTokens) * static_cast<float>(r.w)))
                   : -1;
    };
    const int trim = armAt(f.trimArmTokens), compact = armAt(f.compactArmTokens);
    const bool live = moving && f.running && !f.failed;
    const float head = live ? static_cast<float>(f.nowMs % 2600) / 2600.f * static_cast<float>(r.w + 24) - 12.f : 0.f;
    const inkcell::Color light = f.retryAttempt > 0 || footerStalled(f) ? theme::amber().fg : theme::bright().fg;
    for (int i = 0; i < r.w; ++i) {
        const inkcell::Point p{r.x + i, r.y};
        const auto under = s.cell(p).style.bg;
        auto st = theme::dim();
        const float part = std::max(0.f, std::min(1.f, fill - static_cast<float>(i)));
        st.fg = theme::mix(theme::mix(under, theme::dim().fg, .28f), on.fg, f.ctxUsedTokens > 0 && i == 0 ? std::max(part, .6f) : part * .8f);
        if (i == trim || i == compact) st.fg = theme::amber().fg;
        if (live) {
            const float d = std::fabs(static_cast<float>(i) - head) / 9.f;
            if (d < 1.f) st.fg = theme::mix(st.fg, light, (1.f - d) * (1.f - d) * .8f);
        }
        theme::ink(s, p, "▁", st);
    }
}

inline void drawFootLine(inkcell::Surface& s, inkcell::Rect box, const ChatFooterModel& f) {
    if (box.h < 1 || box.w < 12) return;
    const inkcell::Rect r{box.x + 2, box.y, box.w - 4, 1};  // lines up with the composer's text
    drawFooterLine(s, r, f);
    if (!f.details || box.h < 2) return;
    const auto facts = footerFacts(f);
    const int cols = footerFactCols(r.w), colW = (r.w + 3) / cols;
    for (size_t i = 0; i < facts.size(); ++i) {
        const int col = static_cast<int>(i) % cols, y = box.y + 1 + static_cast<int>(i) / cols;
        if (y >= box.bottom()) break;
        const int x = r.x + col * colW;
        theme::inkFit(s, x, y, 12, facts[i].first, theme::dim());
        theme::inkFit(s, x + 13, y, colW - 16, facts[i].second, theme::muted());
    }
}

}  // namespace leviathan::ui::chat
