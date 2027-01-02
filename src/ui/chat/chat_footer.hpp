#pragma once
// Chat footer — 3 rows idle, 4th only while a turn is live.
// Type hierarchy: name bright, meta quiet, one context gauge. State lives in the
// composer's bar and top row, so nothing here repeats it.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "inkcell/text.hpp"
#include "src/ui/components/chrome.hpp"
#include "src/ui/theme/leviathan_theme.hpp"
#include "src/core/cost.hpp"

namespace leviathan::ui::chat {

// The ways to look at a chat, Ctrl-O.
inline const char* viewName(int mode) {
    static const char* k[] = {"Stream", "Outline", "Inspector", "Agent"};
    return k[std::max(0, std::min(3, mode))];
}

inline std::string footerFmtBytes(int bytes) {
    if (bytes < 0) bytes = 0;
    if (bytes < 1024) return std::to_string(bytes) + "B";
    if (bytes < 1024 * 1024) {
        int t = (bytes * 10) / 1024;
        return std::to_string(t / 10) + "." + std::to_string(t % 10) + "kB";
    }
    int t = (bytes * 10) / (1024 * 1024);
    return std::to_string(t / 10) + "." + std::to_string(t % 10) + "MB";
}

inline std::string footerFmtElapsed(int64_t ms) {
    if (ms < 0) ms = 0;
    if (ms < 1000) return std::to_string(static_cast<int>(ms)) + "ms";
    if (ms < 60000) {
        int t = static_cast<int>((ms + 50) / 100);
        return std::to_string(t / 10) + "." + std::to_string(t % 10) + "s";
    }
    int secs = static_cast<int>(ms / 1000);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%d:%02d", secs / 60, secs % 60);
    return buf;
}

inline std::string fmtTok(int n) {
    if (n < 0) n = 0;
    if (n < 1000) return std::to_string(n);
    if (n < 1000000) {
        int t = (n * 10) / 1000;
        if (n < 10000) return std::to_string(t / 10) + "." + std::to_string(t % 10) + "k";
        return std::to_string(n / 1000) + "k";
    }
    int t = (n * 10) / 1000000;
    if (n < 10000000) return std::to_string(t / 10) + "." + std::to_string(t % 10) + "M";
    return std::to_string(n / 1000000) + "M";
}

// Braille spinner for the live state chip (~12 fps by nowMs).
inline const char* footerSpinner(uint64_t nowMs) {
    static const char* kFrames[] = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};
    return kFrames[(nowMs / 80) % 10];
}

// Compact $HOME → ~ for one-line path fields.
inline std::string shortHomePath(const std::string& path) {
    if (path.empty()) return path;
    const char* home = std::getenv("HOME");
    if (!home || !home[0]) return path;
    std::string h(home);
    if (path == h) return "~";
    if (path.size() > h.size() && path.compare(0, h.size(), h) == 0 && path[h.size()] == '/')
        return "~" + path.substr(h.size());
    return path;
}

inline std::string suffix8(const std::string& id) {
    if (id.empty()) return {};
    return id.size() > 8 ? id.substr(id.size() - 8) : id;
}

enum class ChatFooterPane : uint8_t { Live = 0, Session = 1, Engine = 2, Count = 3 };

inline const char* footerPaneName(ChatFooterPane p) {
    switch (p) {
        case ChatFooterPane::Live: return "live";
        case ChatFooterPane::Session: return "session";
        case ChatFooterPane::Engine: return "engine";
        default: return "live";
    }
}

inline ChatFooterPane nextFooterPane(ChatFooterPane p, int dir = 1) {
    int n = static_cast<int>(ChatFooterPane::Count);
    int i = (static_cast<int>(p) + (dir >= 0 ? 1 : n - 1)) % n;
    return static_cast<ChatFooterPane>(i);
}

inline std::string phaseVerb(const std::string& key, const std::string& detail) {
    if (key == "think") return "thinking";
    if (key == "act") return detail.empty() ? "tool" : detail;
    if (key == "wait") return "waiting";
    if (key == "delegate") return detail.empty() ? "child" : detail;
    if (key == "reply") return "replying";
    if (key == "ask") return "your move";
    if (key == "ready") return "ready";
    if (key == "cancel") return "stopping";
    if (key == "fail") return "failed";
    return key.empty() ? "ready" : key;
}

struct ChatFooterModel {
    ChatFooterPane pane = ChatFooterPane::Live;
    bool running = false;
    bool failed = false;
    bool inputFocused = false;
    uint64_t nowMs = 0;
    int64_t turnElapsedMs = 0;
    int actionCount = 0;
    int resultCount = 0;
    int pendingOps = 0;
    int tokenBytes = 0;        // live stream this turn, else last gen
    int lastStreamBytes = 0;
    int ctxUsedTokens = 0;
    int ctxMaxTokens = 128000;
    int ctxCompactAt = 60000;
    bool compactEnabled = false;   // compaction: enabled
    bool trimEnabled = false;      // trim: block (tail always if cap>0)
    bool trimFilter = false;       // trim policy/trigger armed
    bool compactedRecently = false;
    int trimArmTokens = 0;
    int compactArmTokens = 0;
    int tailCap = 0;
    int tailEvery = 0;
    std::string lastEconomyCode;  // TRIM | COMPACT | TAIL
    int iterCurrent = 0;
    int iterMax = 80;
    int historyUsed = 0;
    int historyMax = 1700;
    double costUsd = 0.0;      // metered spend this session (hybrid)
    double maxCostUsd = 0.0;   // money cap (0 = off)
    long long totalTokens = 0; // prompt + completion usage this session
    long long promptTokens = 0;  // session prompt tokens (cache-hit denominator)
    long long cachedTokens = 0;  // session cache-read tokens
    int priceKind = 0;           // 0 unknown · 1 free/flat · 2 metered
    // The composer's top rule already shows run state + elapsed while live;
    // the footer then drops its own copy and shows iteration chips instead.
    bool stateInComposer = false;
    int silentSec = 0;         // seconds since last stream token (0 = live)
    int stallTimeoutSec = 45;  // when silentSec passes this, call it stalled
    std::string phaseKey = "ready";
    std::string phaseDetail;
    std::string focusLine;
    std::string lastResultLine;
    std::string openLine;
    std::string statusHint;
    int childPending = 0;
    std::string agentName;
    std::string provider;
    std::string model;
    std::string sessionId;
    std::string path;
    std::string manifestStem;
    std::string bodyFmt;
    std::string themeName;
    std::string runtimeMode;
    std::string thinkingLevel;
    double temperature = -1.0;
    double topP = -1.0;
    int maxTokens = 0;
    int turnCount = 0;
    int queuedSteer = 0;
    int bodyMode = 0;  // 0 stream · 1 compact
    int footerDensity = 0;  // 0 auto · 1 compact(3) · 2 expanded(5)
    std::string compactProfile;  // light | balanced | aggressive | trim | …
    std::vector<std::string> extraLines;
    // ── foot_line.hpp ──
    bool line = true;          // one line (else the three-row panel in this file)
    bool details = false;      // Ctrl-F: the facts under the line
    std::string failText;      // first line of the error that ended the turn
    std::string retryReason;   // a retry under way (attempt 0 = none)
    int retryAttempt = 0;
    int retryMax = 0;
    int64_t retryInMs = 0;
    bool retryShared = false;  // waits along with another session
    int othersLive = 0;        // other sessions with a turn running
    int othersAsking = 0;      // other sessions with a question for you
    double allUsd = 0.0;       // every session together, since the app started
    double allCapUsd = 0.0;    // the cap they share (0 = off)
    std::string note;          // a passing remark ("compacted 40 lines")
};

inline bool footerStalled(const ChatFooterModel& f) {
    return f.running && !f.failed && f.silentSec >= f.stallTimeoutSec &&
           f.stallTimeoutSec > 0 && f.pendingOps <= 0;
}

inline std::string footerStateWord(const ChatFooterModel& f) {
    if (f.failed) return "failed";
    if (footerStalled(f)) return "stalled";
    if (f.running) {
        const std::string& k = f.phaseKey;
        if (k == "think") return "thinking";
        if (k == "act") return "working";
        if (k == "wait") return "waiting";
        if (k == "delegate") return "child";
        if (k == "reply") return "replying";
        if (k == "cancel") return "stopping";
        if (k == "ask") return "your move";
        return "running";
    }
    return (f.phaseKey == "ask") ? "your move" : "ready";
}

inline int footerBaseRows(const ChatFooterModel& f) {
    if (f.pane != ChatFooterPane::Live) {
        if (f.footerDensity == 1) return 3;
        return 5;
    }
    if (f.footerDensity == 1) return 2;  // compact: identity + ctx
    if (f.footerDensity == 2) return 5;  // expanded: + occupancy + place
    // auto: 3 rows (identity + info/NOW + ctx) so engineers see live metadata
    const bool active = f.running || f.failed || f.childPending > 0 || f.queuedSteer > 0;
    (void)active;
    return 3;
}

inline int footerHeightFor(const ChatFooterModel& f, int maxAvail) {
    if (maxAvail < 1) return 0;
    return std::min(footerBaseRows(f), maxAvail);
}

inline constexpr int kChatFooterHMin = 3;
inline constexpr int kChatFooterHTypical = 4;

inline void drawCtxMeter(inkcell::Surface& surface, int x, int y, int barW, float pct,
                         inkcell::Style on, inkcell::Style off) {
    barW = std::max(6, std::min(16, barW));
    pct = std::max(0.f, std::min(1.f, pct));
    int filled = static_cast<int>(pct * static_cast<float>(barW) + 1e-6f);
    if (pct > 0.02f && filled == 0) filled = 1;
    for (int i = 0; i < barW; ++i)
        surface.put({x + i, y}, i < filled ? "█" : "░", i < filled ? on : off);
}

inline void drawChatFooter(inkcell::Surface& surface, inkcell::Rect box,
                           const ChatFooterModel& f) {
    if (box.h < 1 || box.w < 12) return;

    const bool live = f.running && !f.failed;
    auto bg = theme::footer_bg();
    components::fillRect(surface, box, bg);

    // Style ramp bound to this plate's bg.
    auto dim = theme::dim().with_bg(bg.bg);
    auto muted = theme::muted().with_bg(bg.bg);
    auto text = theme::footer_text().with_bg(bg.bg);
    auto bright = theme::footer_bright().with_bg(bg.bg);
    auto liveSt = theme::footer_live().with_bg(bg.bg);
    auto warn = theme::footer_warn().with_bg(bg.bg);
    auto cyan = theme::cyan().with_bg(bg.bg);
    auto cyanSoft = theme::cyan_soft().with_bg(bg.bg);
    auto amber = theme::amber().with_bg(bg.bg);
    auto amberSoft = theme::amber_soft().with_bg(bg.bg);
    auto barEmpty = bg;
    barEmpty.fg = theme::color(inkcell::Color::rgb(56, 58, 68),
                               inkcell::Color::rgb(30, 44, 64));

    const int y0 = box.y;
    const int x0 = box.x + 2;  // lines up with the composer text
    const int inner = std::max(1, box.w - 4);
    const int right = box.right() - 2;
    const bool narrow = inner < 64;
    const char* paneHint = "^F cycle";

    auto putL = [&](int row, int x, const std::string& s, inkcell::Style st, int maxW) {
        if (row < 0 || row >= box.h || s.empty() || maxW < 1) return;
        surface.text({x, y0 + row}, inkcell::text::truncate(s, maxW), st);
    };
    auto putR = [&](int row, const std::string& s, inkcell::Style st) -> int {
        if (s.empty() || row < 0 || row >= box.h) return 0;
        int ww = inkcell::text::display_width(s);
        int x = std::max(x0, right - ww);
        surface.text({x, y0 + row}, s, st);
        return ww + 2;
    };
    struct Seg {
        std::string s;
        inkcell::Style st;
    };
    auto putRSegs = [&](int row, const std::vector<Seg>& segs) -> int {
        int total = 0;
        for (const auto& sg : segs) total += static_cast<int>(inkcell::text::display_width(sg.s));
        if (total <= 0) return 0;
        int x = std::max(x0, right - total);
        for (const auto& sg : segs) {
            if (x > right) break;
            surface.text({x, y0 + row}, inkcell::text::truncate(sg.s, right - x + 1), sg.st);
            x += static_cast<int>(inkcell::text::display_width(sg.s));
        }
        return total + 2;
    };

    // ── Panes (Ctrl-F): Session / Engine keep their detail sheets ──
    if (f.pane == ChatFooterPane::Session) {
        putL(0, x0, f.sessionId.empty() ? "no session" : f.sessionId, bright, inner);
        if (box.h >= 2) putL(1, x0, shortHomePath(f.path.empty() ? "." : f.path), dim, inner);
        if (box.h >= 3) {
            std::string m = std::to_string(f.turnCount) + (f.turnCount == 1 ? " turn" : " turns");
            if (!f.manifestStem.empty()) m += "   " + f.manifestStem;
            if (!f.agentName.empty()) m += "   " + f.agentName;
            putL(2, x0, m, text, inner);
        }
        if (box.h >= 4) {
            std::string m = f.bodyFmt.empty() ? ((f.bodyMode == 1) ? "outline" : "stream")
                                              : f.bodyFmt;
            m += "   ";
            m += paneHint;
            putL(3, x0, m, dim, inner);
        }
        if (box.h >= 5) putL(4, x0, "session pane · Shift-F cycles", dim, inner);
        return;
    }
    if (f.pane == ChatFooterPane::Engine) {
        std::string eng = (f.provider.empty() ? "?" : f.provider) + " / " +
                          (f.model.empty() ? "?" : f.model);
        putL(0, x0, eng, bright, inner);
        if (box.h >= 2) {
            std::string t = "trim  ";
            t += f.trimFilter ? "filter" : (f.trimEnabled ? "tail" : "off");
            if (f.trimArmTokens > 0) t += "  arm " + fmtTok(f.trimArmTokens);
            putL(1, x0, t, f.trimFilter ? text : dim, inner);
        }
        if (box.h >= 3) {
            std::string c = "compact  ";
            c += f.compactEnabled ? "on" : "off";
            if (f.compactEnabled && !f.compactProfile.empty()) c += "  " + f.compactProfile;
            if (f.compactArmTokens > 0) c += "  arm " + fmtTok(f.compactArmTokens);
            putL(2, x0, c, f.compactEnabled ? text : dim, inner);
        }
        if (box.h >= 4) {
            std::string h = "tail " + std::to_string(std::max(0, f.tailCap));
            if (f.tailEvery >= 0) h += " / " + std::to_string(f.tailEvery) + "t";
            h += "  ·  hist " + std::to_string(f.historyUsed) + "/" +
                 std::to_string(f.historyMax);
            if (!f.lastEconomyCode.empty()) {
                h += "  ·  last ";
                h += f.lastEconomyCode;
            }
            putL(3, x0, h, text, inner);
        }
        if (box.h >= 5) putL(4, x0, std::string(paneHint) + "  ·  engine pane", dim, inner);
        return;
    }

    // ── Live pane ────────────────────────────────────────────────────
    const bool stalled = live && f.silentSec >= f.stallTimeoutSec &&
                         f.stallTimeoutSec > 0 && f.pendingOps <= 0;
    std::string stateWord;
    inkcell::Style stateSt = cyanSoft;
    if (f.failed) {
        stateWord = "failed";
        stateSt = warn;
    } else if (live) {
        if (stalled) {
            stateWord = "stalled";
            stateSt = warn;
        } else {
            const std::string& k = f.phaseKey;
            if (k == "think") stateWord = "thinking";
            else if (k == "act") stateWord = "working";
            else if (k == "wait") stateWord = "waiting";
            else if (k == "delegate") stateWord = "child";
            else if (k == "reply") stateWord = "replying";
            else if (k == "cancel") stateWord = "stopping";
            else if (k == "ask") stateWord = "your move";
            else stateWord = "running";
            stateSt = liveSt;
        }
    } else {
        stateWord = (f.phaseKey == "ask") ? "your move" : "ready";
        stateSt = cyanSoft;
    }

    // Row 0 — identity · state.  agent  ·  provider/model  ........  ◐ state timer
    {
        std::string name = f.agentName.empty() ? "-" : f.agentName;
        auto nst = bright;
        if (f.failed) nst = warn;

        std::string glyph = "●";
        if (live) glyph = stalled ? "▲" : footerSpinner(f.nowMs);
        else if (f.failed) glyph = "✖";

        std::vector<Seg> rsegs;
        const bool composerOwnsState = f.stateInComposer && (live || f.failed);
        if (!composerOwnsState) {
            rsegs.push_back({glyph + " " + stateWord, stateSt});
            if (live && f.turnElapsedMs > 0)
                rsegs.push_back({"  " + footerFmtElapsed(f.turnElapsedMs), dim});
        } else if (live) {
            // State/elapsed live in the composer rule; show run position here.
            rsegs.push_back({"step " + std::to_string(std::max(0, f.iterCurrent)) + " of " +
                                 std::to_string(std::max(0, f.iterMax)),
                             f.iterCurrent > 0 ? liveSt : muted});
            if (f.childPending > 0) rsegs.push_back({"   child " + std::to_string(f.childPending), cyan});
            if (f.queuedSteer > 0) rsegs.push_back({"   steer " + std::to_string(f.queuedSteer), amber});
        }
        const int rw = putRSegs(0, rsegs);

        int lx = x0;
        putL(0, lx, name, nst, std::max(4, inner - rw));
        lx += static_cast<int>(inkcell::text::display_width(name));
        int avail = right - rw - lx;
        if (avail > 3 && (!f.provider.empty() || !f.model.empty())) {
            const std::string sep = "   ";
            const int sepW = static_cast<int>(inkcell::text::display_width(sep));
            if (avail > sepW + 2) {
                surface.text({lx, y0}, sep, dim);
                lx += sepW;
                avail -= sepW;
                if (!narrow && !f.provider.empty() && !f.model.empty()) {
                    const std::string p = f.provider + "/";
                    const int pw = static_cast<int>(inkcell::text::display_width(p));
                    if (pw < avail - 3) {
                        surface.text({lx, y0}, p, muted);
                        lx += pw;
                        avail -= pw;
                        surface.text({lx, y0}, inkcell::text::truncate(f.model, avail), text);
                    } else {
                        surface.text({lx, y0},
                                     inkcell::text::truncate(f.model, avail), text);
                    }
                } else {
                    std::string m = f.model.empty() ? f.provider : f.model;
                    surface.text({lx, y0}, inkcell::text::truncate(m, avail), text);
                }
            }
        }
    }

    // Context row renderer (also the compact-dock row 1).
    auto drawCtxRow = [&](int row) {
        const int win = std::max(1, f.ctxMaxTokens > 0 ? f.ctxMaxTokens : 128000);
        const int used = std::max(0, f.ctxUsedTokens);
        const float pct = std::min(1.f, static_cast<float>(used) / static_cast<float>(win));
        const int compactArm = f.compactArmTokens;
        const int trimArm = f.trimArmTokens;
        const float armPctF = compactArm > 0
                                  ? std::min(100.f, compactArm * 100.f / static_cast<float>(win))
                                  : 0.f;
        const float trimArmPctF = trimArm > 0
                                      ? std::min(100.f, trimArm * 100.f / static_cast<float>(win))
                                      : 0.f;
        auto pctLabel = [](float p) -> std::string {
            if (p <= 0.f) return {};
            if (p < 1.f) {
                char b[16];
                std::snprintf(b, sizeof(b), "%.1f%%", p);
                return b;
            }
            return std::to_string(static_cast<int>(p + 0.5f)) + "%";
        };
        const bool trimArmed = f.trimFilter && trimArm > 0;
        const bool compactArmed = f.compactEnabled && compactArm > 0;
        const bool trimPassed = trimArmed && pct * 100.f + 1e-3f >= trimArmPctF;
        const bool compactPassed = compactArmed && pct * 100.f + 1e-3f >= armPctF;
        // User limit on the window: the nearest armed economy trigger (trim
        // gate, else compaction threshold). The meter paints cells beyond that
        // limit in a warmer "restricted" tone — the configured budget, not an
        // invented default.
        float limitFrac = -1.f;
        if (trimArmed) limitFrac = trimArmPctF / 100.f;
        if (compactArmed) {
            const float cf = armPctF / 100.f;
            if (limitFrac < 0.f || cf < limitFrac) limitFrac = cf;
        }

        // Right tags: economy truth. Only real configured triggers are shown.
        std::vector<Seg> rsegs;
        if (!narrow) {
            std::vector<Seg> tags;
            auto addTag = [&](const std::string& s, inkcell::Style st) {
                if (!tags.empty()) tags.push_back({"   ", dim});
                tags.push_back({s, st});
            };
            if (f.othersAsking > 0) addTag(std::to_string(f.othersAsking) + (f.othersAsking == 1 ? " other asks" : " others ask"), warn);
            if (f.othersLive > 0) addTag(std::to_string(f.othersLive) + (f.othersLive == 1 ? " other live" : " others live"), liveSt);
            if (f.bodyMode > 0) addTag(std::string(viewName(f.bodyMode)) + " view", amberSoft);
            if (f.compactedRecently && !f.lastEconomyCode.empty()) {
                std::string lbl = f.lastEconomyCode == "TRIM"   ? "trimmed"
                                 : f.lastEconomyCode == "TAIL"  ? "tailed"
                                                                : "compacted";
                addTag(lbl, amberSoft);
            } else {
                // The marker on the gauge shows where trimming starts. Words
                // join it once the window is two thirds of the way there.
                const bool full = f.footerDensity == 2;
                if (trimArmed && (full || pct * 100.f >= trimArmPctF * .66f))
                    addTag("trims at " + pctLabel(trimArmPctF), trimPassed ? warn : muted);
                else if (full && f.trimEnabled && f.tailCap > 0)
                    addTag("tail " + std::to_string(f.tailCap), muted);
                if (f.compactEnabled && compactArmed && !full) {
                    if (pct * 100.f >= armPctF * .66f)
                        addTag("compacts at " + pctLabel(armPctF), compactPassed ? warn : muted);
                } else if (f.compactEnabled && full) {
                    std::string c = "compact";
                    if (!f.compactProfile.empty()) c += " " + f.compactProfile;
                    if (compactArmed) c += " " + pctLabel(armPctF);
                    addTag(c, compactPassed ? warn : muted);
                } else if (f.footerDensity == 2) {
                    addTag("compact off", dim);
                }
            }
            // Usage strip: cache hit · tokens · cost ("free" on flat routes).
            if (f.promptTokens > 0 && f.cachedTokens >= 0)
                addTag(std::to_string(static_cast<int>(
                           f.cachedTokens * 100 / std::max(1LL, f.promptTokens))) + "% cached", muted);
            if (f.totalTokens > 0) addTag(formatTokensShort(f.totalTokens) + " tokens", muted);
            std::string money;
            if (f.priceKind == 1) money = "free";
            else {
                money = formatUsd(f.costUsd);
                if (f.maxCostUsd > 0.0) money += "/" + formatUsd(f.maxCostUsd);
                if (f.priceKind == 0) money += " ?";
            }
            const bool capHit = f.maxCostUsd > 0.0 && f.costUsd >= f.maxCostUsd;
            const bool capNear = f.maxCostUsd > 0.0 && f.costUsd >= 0.9 * f.maxCostUsd;
            addTag(money, capHit ? warn : (capNear ? amberSoft : text));
            rsegs = std::move(tags);
        } else {
            std::string money = f.priceKind == 1 ? std::string("free") : formatUsd(f.costUsd);
            if (f.priceKind != 1 && f.maxCostUsd > 0.0) money += "/" + formatUsd(f.maxCostUsd);
            rsegs.push_back({money, text});
        }
        int rw = 0;
        for (const auto& sg : rsegs) rw += static_cast<int>(inkcell::text::display_width(sg.s));
        if (rw > 0) rw += 2;
        const int lmax = std::max(8, right - x0 - rw);

        int x = x0;
        std::string nums = fmtTok(used) + " of " + fmtTok(win);
        if (x + static_cast<int>(inkcell::text::display_width(nums)) + 1 < x0 + lmax) {
            surface.text({x, y0 + row}, nums, muted);
            x += static_cast<int>(inkcell::text::display_width(nums));
        }
        // Meter: solid fill cells; empty cells quiet until the user limit,
        // then painted in the "beyond budget" tone. Fill warms with pressure.
        int barW = inner >= 110 ? 24 : (inner >= 72 ? 14 : 8);
        const int pctW = 4;  // "100%"
        if (x + 2 + barW + 1 + pctW > x0 + lmax) barW = 6;
        int filled = static_cast<int>(pct * static_cast<float>(barW));
        if (pct > 0.0f && filled == 0) filled = 1;
        if (filled > barW) filled = barW;
        auto on = pct >= 0.85f ? warn : (pct >= 0.60f ? amber : (live ? liveSt : cyanSoft));
        on.bold = true;
        auto zoneSt = bg;
        zoneSt.fg = theme::color(inkcell::Color::rgb(92, 72, 46),
                                 inkcell::Color::rgb(112, 88, 44));
        auto beyondSt = pct >= 0.85f ? warn : amber;
        beyondSt.bold = true;
        const bool hasLimit = limitFrac > 0.f && limitFrac < 1.f;
        const int barX = x + 1;
        if (barX + barW <= x0 + lmax + 2) {
            bool zoneMarked = false;
            for (int i = 0; i < barW; ++i) {
                const bool zone =
                    hasLimit &&
                    (static_cast<float>(i) / static_cast<float>(barW) >= limitFrac - 1e-4f);
                if (i < filled)
                    surface.put({barX + i, y0 + row}, "━", zone ? beyondSt : on);
                else
                    surface.put({barX + i, y0 + row}, zone && !zoneMarked ? "╋" : "━", zone ? zoneSt : barEmpty), zoneMarked = zoneMarked || zone;
            }
            x = barX + barW + 1;
        }
        float pctF = pct * 100.f;
        std::string pctText;
        if (pctF > 0.f && pctF < 1.f) {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "%.1f%%", pctF);
            pctText = buf;
        } else {
            pctText = std::to_string(static_cast<int>(pctF + 0.5f)) + "%";
        }
        auto pctSt = pct >= 0.85f ? warn : muted;
        if (x < right) surface.text({x, y0 + row}, pctText, pctSt);

        if (!rsegs.empty()) putRSegs(row, rsegs);
    };

    if (box.h < 2) return;
    if (box.h == 2) {
        // Compact dock: identity/state + context instrument.
        drawCtxRow(1);
        return;
    }

    // Row 1 — NOW. Left: what is actually happening (or the last outcome).
    // Right: compact live telemetry (auto density) / turn summary (idle).
    {
        std::string main;
        inkcell::Style mst = text;
        std::string tail;
        inkcell::Style tst = dim;
        if (f.failed) {
            main = f.statusHint.empty() ? "failed" : f.statusHint;
            mst = warn;
        } else if (live) {
            if (!f.openLine.empty()) main = f.openLine;
            else if (!f.focusLine.empty() && f.focusLine != stateWord && f.focusLine != f.phaseDetail)
                main = f.focusLine;
            else if (!f.phaseDetail.empty() && f.phaseDetail != stateWord) {
                main = f.phaseDetail;
                mst = text;
            }
            if (stalled) {
                tail = " · " + std::to_string(f.silentSec) + "s silent";
                tst = warn;
            } else if (f.silentSec >= 8 && f.pendingOps <= 0 && f.phaseKey == "think") {
                tail = " · " + std::to_string(f.silentSec) + "s silent";
                tst = warn;
            }
            if (main.empty() && !f.path.empty() && f.path != f.agentName) {
                main = shortHomePath(f.path);
                mst = dim;
            }
        } else if (!f.statusHint.empty() &&
                   (f.statusHint.find("FALLBACK") != std::string::npos ||
                    f.statusHint.find("RETRY") != std::string::npos ||
                    f.statusHint.find("ALT") != std::string::npos ||
                    f.statusHint.find("PRIMARY") != std::string::npos ||
                    f.statusHint.find("TIMEOUT") != std::string::npos ||
                    f.statusHint.find("CANCEL") != std::string::npos ||
                    f.statusHint.find("403") != std::string::npos)) {
            main = f.statusHint;
            mst = warn;
        } else if (!f.lastResultLine.empty()) {
            main = f.lastResultLine;
            mst = text;
        } else if (!f.path.empty() && f.path != f.agentName) {
            main = shortHomePath(f.path);
            mst = dim;
        }

        // Right side: auto-density telemetry (live) or turn summary (idle).
        std::vector<Seg> rsegs;
        if (live && box.h <= 3) {
            if (f.stateInComposer) {
                if (f.pendingOps > 0)
                    rsegs.push_back({"open " + std::to_string(f.pendingOps), liveSt});
            } else {
                rsegs.push_back({"step " + std::to_string(std::max(0, f.iterCurrent)) + " of " +
                                     std::to_string(std::max(0, f.iterMax)),
                                 f.iterCurrent > 0 ? liveSt : muted});
                if (f.childPending > 0) {
                    rsegs.push_back({"   ", dim});
                    rsegs.push_back({"child " + std::to_string(f.childPending), cyan});
                }
                if (f.queuedSteer > 0) {
                    rsegs.push_back({"   ", dim});
                    rsegs.push_back({"steer " + std::to_string(f.queuedSteer), amber});
                }
            }
        } else if (!live && !f.failed) {
            auto addR = [&](const std::string& s, inkcell::Style st) {
                if (s.empty()) return;
                if (!rsegs.empty()) rsegs.push_back({"   ", dim});
                rsegs.push_back({s, st});
            };
            // "i a/b" already says how far the last turn got; turn count and
            // default mode/think are noise, shown only when non-default.
            if (f.iterCurrent > 0 || f.iterMax > 0)
                addR("step " + std::to_string(std::max(0, f.iterCurrent)) + " of " +
                         std::to_string(std::max(0, f.iterMax)), muted);
            if (!f.runtimeMode.empty() && f.runtimeMode != "normal")
                addR(f.runtimeMode, muted);
            if (!f.thinkingLevel.empty() && f.thinkingLevel != "off")
                addR("thinking " + f.thinkingLevel, muted);
            if (f.turnElapsedMs > 0)
                addR("last " + footerFmtElapsed(f.turnElapsedMs), dim);
        }
        int rw = 0;
        for (const auto& sg : rsegs) rw += static_cast<int>(inkcell::text::display_width(sg.s));
        if (rw > 0) rw += 2;

        int x = x0;
        int avail = std::max(4, right - rw - x0);
        if (!main.empty()) {
            std::string m = inkcell::text::truncate(main, avail);
            surface.text({x, y0 + 1}, m, mst);
            x += static_cast<int>(inkcell::text::display_width(m));
            avail -= static_cast<int>(inkcell::text::display_width(m));
        }
        if (!tail.empty() && avail > 2) {
            surface.text({x, y0 + 1}, inkcell::text::truncate(tail, avail), tst);
        }
        if (!rsegs.empty()) putRSegs(1, rsegs);
    }

    // Row 2 — context instrument.
    drawCtxRow(2);
    if (box.h < 4) return;

    // Row 3 (expanded) — occupancy. Every kv is live.
    {
        auto kv = [&](int& x, const char* k, const std::string& v, inkcell::Style vs) {
            if (x >= right - 6) return;
            surface.text({x, y0 + 3}, k, muted);
            x += static_cast<int>(inkcell::text::display_width(k)) + 1;
            surface.text({x, y0 + 3}, v, vs);
            x += static_cast<int>(inkcell::text::display_width(v)) + 3;
        };
        int x = x0;
        kv(x, "turn",
           std::to_string(std::max(0, f.iterCurrent)) + "/" +
               std::to_string(std::max(0, f.iterMax)),
           (live && f.iterCurrent > 0) ? liveSt : text);
        kv(x, "open", std::to_string(std::max(0, f.pendingOps)),
           f.pendingOps > 0 ? liveSt : text);
        if (f.childPending > 0) kv(x, "child", std::to_string(f.childPending), cyan);
        if (f.queuedSteer > 0) kv(x, "steer", std::to_string(f.queuedSteer), amber);
        kv(x, "hist",
           std::to_string(std::max(0, f.historyUsed)) + "/" +
               std::to_string(std::max(0, f.historyMax)),
           text);
        if (f.tailCap > 0 && f.tailCap != f.historyMax)
            kv(x, "tail", std::to_string(f.tailCap), text);
        int streamB = f.running ? f.tokenBytes
                                : (f.lastStreamBytes > 0 ? f.lastStreamBytes : f.tokenBytes);
        if (streamB > 0) kv(x, "stream", footerFmtBytes(streamB), f.running ? liveSt : text);
        if (!f.runtimeMode.empty()) kv(x, "mode", f.runtimeMode, text);
        if (!f.thinkingLevel.empty()) kv(x, "think", f.thinkingLevel, text);
        if (f.temperature >= 0.0) {
            char tb[16];
            std::snprintf(tb, sizeof(tb), "%.2f", f.temperature);
            kv(x, "temp", tb, text);
        }
        if (f.topP >= 0.0) {
            char pb[16];
            std::snprintf(pb, sizeof(pb), "%.2f", f.topP);
            kv(x, "top_p", pb, text);
        }
        if (f.maxTokens > 0) kv(x, "maxtok", fmtTok(f.maxTokens), text);
    }

    if (box.h < 5) return;

    // Row 4 (expanded) — place: cwd · manifest · session.
    {
        std::string left;
        if (!f.path.empty() && f.path != f.agentName)
            left = shortHomePath(f.path);
        if (!f.manifestStem.empty() && f.manifestStem != f.agentName) {
            if (!left.empty()) left += "   ";
            left += f.manifestStem;
        }
        if (left.empty()) left = shortHomePath(f.path.empty() ? "." : f.path);
        std::string sid = f.sessionId.empty() ? std::string()
                                              : ("session " + f.sessionId);
        int rw = putR(4, sid.empty() ? paneHint : sid, dim);
        putL(4, x0, left, dim, std::max(8, inner - rw));
    }
}


}  // namespace leviathan::ui::chat
