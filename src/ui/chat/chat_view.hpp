#pragma once
// Inkcell chat surface ported from the ReplSession composition contract:
// transcript viewport + truthful status line + prompt line. No per-row boxes,
// no scene-specific business logic, no dependency on src/tui.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "inkcell/text.hpp"
#include "inkcell/widgets/data/status_bar.hpp"
#include "inkcell/command.hpp"
#include "src/ui/chat/ask_dialog_model.hpp"
#include "src/ui/chat/chat_blocks.hpp"
#include "src/ui/chat/chat_footer.hpp"
#include "src/ui/chat/markdown_spans.hpp"
#include "src/ui/chat/notification.hpp"
#include "src/ui/chat/transcript_cache.hpp"
#include "src/ui/model/timeline_codec.hpp"
#include "src/ui/theme/leviathan_theme.hpp"
#include "src/ui/gfx/field_raster.hpp"
#include "src/ui/model/inkcell_commands.hpp"
#include "src/ui/model/ui_prefs.hpp"

#include <deque>

namespace leviathan::ui::chat {

struct ChatLine {
    std::string text;
    bool selected = false;
};

struct ChatSurfaceModel {
    std::string title = "LEVIATHAN";
    std::string path;
    std::string provider;
    std::string model;
    std::string sessionId;
    std::string status = "idle";
    std::string mode = "FULL";
    bool running = false;
    bool failed = false;
    bool inputFocused = true;
    bool historyFocused = false;
    bool showThoughts = false;
    bool showRaw = false;
    int pendingOps = 0;
    int queuedSteer = 0;
    int actionCount = 0;
    int resultCount = 0;
    int tokenBytes = 0;
    int lastStreamBytes = 0;
    int64_t turnElapsedMs = 0;   // live elapsed while running, else last turn
    int64_t lastTurnElapsedMs = 0;
    uint64_t nowMs = 0;          // animation clock (steady_clock ms)
    int scrollOffset = 0;
    bool followBottom = true;
    std::vector<std::string> transcript;  // standalone/test fallback
    const std::vector<std::string>* transcriptSource = nullptr;
    uint64_t transcriptVersion = 0;
    TranscriptWrapCache* transcriptCache = nullptr;
    std::string input;
    int inputCursor = 0;
    int inputScrollRow = 0;   // first visible logical/wrapped row in multi-line prompt
    int inputMaxRows = 8;     // hard cap for grow-with-content prompt box
    std::string hint;
    std::string agentName;  // real agent display name for the assistant label (replaces LEVIATHAN)
    std::string scopeName;  // drilled-in subagent name (empty at root) for header/status scope indicator
    // 0 stream · 1 compact · 2 alt inspector · 3 agent debug — Ctrl-O cycle
    int bodyMode = 0;
    // Agent debug page lines (built from live Agent/ShellModel by AgentScene).
    std::vector<std::string> agentDebugLines;
    int agentDebugScroll = 0;
    int* agentDebugScrollWriteback = nullptr;
    int* agentDebugMaxScrollWriteback = nullptr;
    int altInspectorScroll = 0;
    int* altInspectorScrollWriteback = nullptr;
    int* altInspectorMaxScrollWriteback = nullptr;
    int altBlockFilter = 0;
    int markdownBackend = 0;  // 0 legacy · 1 md4c · 2 plain
    // Field underlay (Settings · CHAT field_bg + LOOK field controls).
    bool fieldEnabled = true;
    int fieldVariant = 0;
    float fieldSeconds = 0.f;
    // Structured timeline for compact (not re-parsed display text).
    const std::deque<TimelineRow>* timelineRows = nullptr;
    int selectedRow = -1;
    // Transient readline-style completion menu (NOT transcript history).
    // Drawn between the body separator and the status line; cleared when the
    // operator types, submits, or leaves the stem.
    std::vector<std::string> completionMenu;
    std::vector<std::string> completionDescriptions;  // parallel to completionMenu
    std::vector<std::string> completionKinds;         // cmd|skill|prompt|history|arg
    int completionSelected = -1;  // index highlighted while cycling; -1 = none
    // Optional transient feedback strip (above status). Not owned; may be null.
    const NotificationStack* notifications = nullptr;

    // Selection nav writeback — drawTranscript snaps offset to the real › line
    // after word-wrap so j/k never loses the highlight (source≠display space).
    bool* selectionNavPending = nullptr;
    int* scrollOffsetWriteback = nullptr;
    bool* stickBottomWriteback = nullptr;
    int* contentHWriteback = nullptr;
};

inline std::string suffix(const std::string& id) {
    if (id.empty()) return "no-session";
    return id.size() > 8 ? id.substr(id.size() - 8) : id;
}

inline inkcell::Style lineStyle(const std::string& line, bool selected,
                             const std::string& agentName = {}) {
    if (selected) return theme::selected_style();
    size_t first = line.find_first_not_of(' ');
    std::string content = first == std::string::npos ? std::string() : line.substr(first);
    if (content.rfind("YOU", 0) == 0 || content.rfind("PARENT", 0) == 0) return theme::green();
    // Assistant label is the real agent name (or LEVIATHAN fallback) + meta.
    if (!agentName.empty() && content.rfind(agentName, 0) == 0) return theme::cyan();
    if (content.rfind("LEVIATHAN", 0) == 0) return theme::cyan();
    if (content.rfind("AGENT", 0) == 0 || looksLikeChatActionHeader(content))
        return theme::amber();
    if (content.rfind("✓", 0) == 0) return theme::green();
    if (content.rfind("✗", 0) == 0 || content.rfind("ERROR", 0) == 0) return theme::red();
    if (content.rfind("…", 0) == 0 || content.rfind("THOUGHT", 0) == 0 ||
        content.rfind("~", 0) == 0 || content.rfind("RAW", 0) == 0)
        return theme::muted();
    if (content.rfind("┌─", 0) == 0 || content.rfind("└─", 0) == 0 ||
        content.rfind("│ ", 0) == 0) return theme::dim();
    if (content.rfind("# ", 0) == 0 || content.rfind("## ", 0) == 0 ||
        content.rfind("### ", 0) == 0) return theme::bright();
    if (line.rfind("    ", 0) == 0) return theme::text();
    return theme::dim();
}

inline std::string fmtCompactBytes(int bytes) {
    if (bytes < 1024) return std::to_string(bytes) + "B";
    if (bytes < 1024 * 1024) {
        int tenths = (bytes * 10) / 1024;
        return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + "KB";
    }
    int tenths = (bytes * 10) / (1024 * 1024);
    return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + "MB";
}

inline std::string fmtCompactElapsed(int64_t ms) {
    if (ms < 0) ms = 0;
    if (ms < 1000) return std::to_string(static_cast<int>(ms)) + "ms";
    if (ms < 60000) {
        int tenths = static_cast<int>(ms / 100);
        return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + "s";
    }
    int secs = static_cast<int>(ms / 1000);
    int m = secs / 60;
    int s = secs % 60;
    return std::to_string(m) + "m" + (s < 10 ? "0" : "") + std::to_string(s) + "s";
}

// Braille spinner — only while running. Phase from nowMs (~12.5 fps feel).
inline const char* liveSpinner(uint64_t nowMs) {
    static const char* kFrames[] = {"⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏"};
    return kFrames[(nowMs / 80) % 10];
}

// Blinking block cursor when focused; solid when typing recently is overkill —
// simple 530ms duty cycle keeps it zen without fighting the input stream.
inline bool cursorVisible(uint64_t nowMs, bool focused) {
    if (!focused) return false;
    return ((nowMs / 530) % 2) == 0;
}

// Elevated footer: status metrics row + prompt row on a raised panel.
// No placeholder copy. Running state is the spinner + live chips, never the
// input text. Completion menus sit above this block (caller reserves space).
inline void drawStatusLine(inkcell::Surface& surface, inkcell::Rect row, const ChatSurfaceModel& m) {
    const bool focusBar = m.inputFocused && !m.running;
    auto bg = focusBar ? theme::footer_bg_focus() : theme::footer_bg();
    surface.fill(row, " ", bg);

    // Live alert (retry / protocol) rides the status line — no second row.
    const chat::Notification* alert =
        (m.notifications && !m.notifications->empty()) ? m.notifications->top() : nullptr;

    // Product accent tick; metrics via inkcell StatusBar segments (fill off).
    auto accent = alert && alert->severity == "error" ? theme::red().with_bg(bg.bg)
                  : alert && alert->severity == "warn"  ? theme::footer_warn()
                  : m.running   ? theme::footer_accent_live()
                  : m.failed  ? theme::footer_warn()
                  : focusBar  ? theme::footer_accent_focus()
                              : theme::footer_accent_idle();
    if (alert && (alert->severity == "error" || alert->severity == "warn")) accent.bold = true;
    surface.text({row.x, row.y}, "▌", accent);

    std::string glyph = m.running ? liveSpinner(m.nowMs)
                        : m.failed ? "✗"
                                   : "○";
    std::string state = m.status.empty() || m.status == "idle" ? "ready" : m.status;
    if (state.rfind("cancelling", 0) == 0) state = "cancelling";
    int64_t elapsed = m.running ? m.turnElapsedMs : m.lastTurnElapsedMs;

    inkcell::widgets::StatusBar bar;
    auto inkTheme = theme::activeInkcellTheme();
    bar.theme(inkTheme).separator(" ").fill_background(false);
    bar.left_seg(glyph + " " + state,
                 m.failed ? inkcell::Role::Error
                 : m.running ? inkcell::Role::Success
                             : inkcell::Role::TextMuted,
                 m.running || m.failed);
    if (m.running || elapsed > 0)
        bar.left_seg(fmtCompactElapsed(elapsed), inkcell::Role::Info);
    if (!m.scopeName.empty())
        bar.left_seg("◀" + m.scopeName, inkcell::Role::Accent);
    // Live chips only while the turn is in flight (or cancelling). Sticky actN
    // after done was reading as a hung turn.
    const bool liveChips = m.running || state.rfind("cancel", 0) == 0;
    if (liveChips && m.pendingOps > 0)
        bar.left_seg("pend" + std::to_string(m.pendingOps), inkcell::Role::Warning, true);
    if (m.queuedSteer > 0)
        bar.left_seg("queued " + std::to_string(m.queuedSteer), inkcell::Role::Warning, true);
    if (liveChips && m.actionCount > 0)
        bar.left_seg("act" + std::to_string(m.actionCount), inkcell::Role::TextMuted);
    if (liveChips && m.resultCount > 0)
        bar.left_seg("res" + std::to_string(m.resultCount), inkcell::Role::TextMuted);
    if (m.tokenBytes > 0)
        bar.left_seg(fmtCompactBytes(m.tokenBytes), inkcell::Role::TextMuted);

    // Alert first on the right (highest priority transient), then mode/theme.
    if (alert) {
        std::string a;
        if (!alert->source.empty()) {
            a = alert->source;
            a += " · ";
        }
        a += alert->title;
        if (alert->maxAttempts > 0) {
            a += " ";
            a += std::to_string(std::max(1, alert->attempt));
            a += "/";
            a += std::to_string(alert->maxAttempts);
        }
        // Keep metrics readable — cap alert width roughly.
        if (a.size() > 42) a = a.substr(0, 39) + "…";
        inkcell::Role ar = inkcell::Role::Info;
        bool bold = false;
        if (alert->severity == "error") {
            ar = inkcell::Role::Error;
            bold = true;
        } else if (alert->severity == "warn") {
            ar = inkcell::Role::Warning;
            bold = true;
        }
        bar.right_seg(std::move(a), ar, bold);
    }
    bar.right_seg(m.mode, inkcell::Role::TextMuted);
    bar.right_seg(theme::name(), inkcell::Role::Ghost);

    inkcell::Rect barRow{row.x + 2, row.y, std::max(0, row.w - 2), row.h};
    bar.draw(surface, barRow);
}

// Soft-wrap helper for the multi-line prompt box. Logical \n lines first,
// then hard-wrap by display width so long lines don't clip into oblivion.
inline std::vector<std::string> promptDisplayLines(const std::string& input, int maxW) {
    if (maxW < 1) maxW = 1;
    std::vector<std::string> out;
    auto logical = inkcell::text::split_lines(input);
    if (logical.empty()) logical.push_back({});
    for (const auto& ln : logical) {
        if (ln.empty()) {
            out.push_back({});
            continue;
        }
        // Greedy codepoint wrap by display width (no word-break heroics).
        std::string cur;
        size_t i = 0;
        while (i < ln.size()) {
            size_t len = 1;
            while (i + len < ln.size() &&
                   (static_cast<unsigned char>(ln[i + len]) & 0xc0) == 0x80)
                ++len;
            std::string cp = ln.substr(i, len);
            if (!cur.empty() &&
                inkcell::text::display_width(cur) + inkcell::text::display_width(cp) > maxW) {
                out.push_back(cur);
                cur.clear();
            }
            cur += cp;
            i += len;
        }
        out.push_back(cur);
    }
    if (out.empty()) out.push_back({});
    return out;
}

// Map a byte cursor in `input` onto a display-row index under the same wrap
// rules as promptDisplayLines. Used for scroll + cursor paint.
inline int promptCursorDisplayRow(const std::string& input, int cursor, int maxW) {
    if (maxW < 1) maxW = 1;
    cursor = std::max(0, std::min(cursor, static_cast<int>(input.size())));
    // Prefix up to cursor, then count display rows of that prefix. If cursor
    // sits on a trailing newline, split_lines yields an extra empty line —
    // which is the row we want.
    std::string prefix = input.substr(0, static_cast<size_t>(cursor));
    auto rows = promptDisplayLines(prefix, maxW);
    int row = static_cast<int>(rows.size()) - 1;
    if (row < 0) row = 0;
    // If prefix ends with \n, last row is empty and correct. If not, still last.
    return row;
}

// Height of the grow-with-content prompt box: top rule + content rows +
// bottom rule (pi-editor style box: horizontal rules, no side borders).
inline int promptBoxHeight(const ChatSurfaceModel& m, int frameW) {
    const int maxW = std::max(1, frameW - 4);
    int n = 1;
    if (!m.input.empty()) {
        auto rows = promptDisplayLines(m.input, maxW);
        n = static_cast<int>(rows.size());
        int cap = std::max(1, m.inputMaxRows);
        if (n < 1) n = 1;
        if (n > cap) n = cap;
    }
    return 1 + n + 1;
}

inline void drawPromptBox(inkcell::Surface& surface, inkcell::Rect box, const ChatSurfaceModel& m,
                          const ChatFooterModel* foot = nullptr) {
    // Pi-style composer: rules above/below (no side borders, no rail), status
    // embedded in the top rule, scroll counters in the rule, text padded.
    if (box.w <= 0 || box.h < 3) return;
    const bool focusBar = m.inputFocused;
    auto bg = theme::footer_bg();
    surface.fill(box, " ", bg);

    auto borderSt = theme::footer_dim().with_bg(bg.bg);
    if (m.running) borderSt = theme::footer_accent_live().with_bg(bg.bg);
    else if (m.failed) borderSt = theme::footer_warn().with_bg(bg.bg);
    else if (focusBar) borderSt = theme::footer_chip().with_bg(bg.bg);
    auto textSt = theme::footer_text().with_bg(bg.bg);
    auto dimSt = theme::footer_dim().with_bg(bg.bg);
    dimSt.dim = false;
    auto brightSt = theme::footer_bright().with_bg(bg.bg);
    auto cursorInv = theme::footer_bright().with_bg(
        theme::color(inkcell::Color::rgb(206, 210, 222), inkcell::Color::rgb(200, 225, 250)));
    cursorInv.fg = bg.bg;
    cursorInv.bold = false;

    const int padX = 2;
    const int maxW = std::max(1, box.w - padX * 2);
    const int contentTop = box.y + 1;
    const int contentH = std::max(1, box.h - 2);

    auto lines = promptDisplayLines(m.input, maxW);
    if (lines.empty()) lines.push_back(std::string());

    const int cursor = std::max(0, std::min(m.inputCursor, static_cast<int>(m.input.size())));
    const int cursorRow = promptCursorDisplayRow(m.input, cursor, maxW);
    int cursorCol = 0;
    {
        auto prefRows = promptDisplayLines(m.input.substr(0, static_cast<size_t>(cursor)), maxW);
        if (!prefRows.empty()) cursorCol = inkcell::text::display_width(prefRows.back());
    }
    int scroll = std::max(0, m.inputScrollRow);
    if (scroll > std::max(0, static_cast<int>(lines.size()) - contentH))
        scroll = std::max(0, static_cast<int>(lines.size()) - contentH);
    if (cursorRow < scroll) scroll = cursorRow;
    if (cursorRow >= scroll + contentH) scroll = cursorRow - contentH + 1;
    if (scroll < 0) scroll = 0;

    auto ruleRow = [&](int y, const std::string& label, inkcell::Style labelSt) {
        surface.fill({box.x, y, box.w, 1}, " ", bg);
        auto dash = [&](int x, int n) {
            if (n <= 0) return;
            std::string s;
            s.reserve(static_cast<size_t>(n) * 3);
            for (int i = 0; i < n; ++i) s += "─";
            surface.text({x, y}, s, borderSt);
        };
        if (label.empty()) {
            dash(box.x, box.w);
            return;
        }
        const int lw = static_cast<int>(inkcell::text::display_width(label));
        if (lw + 6 > box.w) {
            dash(box.x, box.w);
            return;
        }
        surface.text({box.x, y}, "── ", borderSt);
        surface.text({box.x + 3, y}, label, labelSt);
        surface.text({box.x + 3 + lw, y}, " ", borderSt);
        dash(box.x + 4 + lw, box.w - (4 + lw));
    };

    // Top rule: scroll-up counter, else live working status, else quiet.
    std::string topLabel;
    inkcell::Style topSt = borderSt;
    const int hiddenAbove = scroll;
    if (hiddenAbove > 0) {
        topLabel = "↑ " + std::to_string(hiddenAbove) + " more";
        topSt = dimSt;
    } else if (foot && (foot->running || foot->failed)) {
        const bool stalled = footerStalled(*foot);
        std::string glyph = foot->failed ? "✖" : (stalled ? "▲" : footerSpinner(foot->nowMs));
        topLabel = glyph + " " + footerStateWord(*foot);
        if (foot->running && !foot->failed && foot->turnElapsedMs > 0)
            topLabel += " · " + footerFmtElapsed(foot->turnElapsedMs);
        if (foot->failed || stalled) topSt = theme::footer_warn().with_bg(bg.bg);
        else topSt = theme::footer_live().with_bg(bg.bg);
    } else if (foot && foot->queuedSteer > 0) {
        topLabel = "steer queued ×" + std::to_string(foot->queuedSteer);
        topSt = theme::amber().with_bg(bg.bg);
    }
    ruleRow(box.y, topLabel, topSt);

    const bool showCursor = cursorVisible(m.nowMs, focusBar);
    for (int r = 0; r < contentH; ++r) {
        const int li = scroll + r;
        if (li < 0 || li >= static_cast<int>(lines.size())) continue;
        const std::string& line = lines[static_cast<size_t>(li)];
        const int lx = box.x + padX;
        if (focusBar && li == cursorRow && showCursor) {
            std::string before;
            int col = 0;
            size_t bi = 0;
            while (bi < line.size()) {
                size_t len = 1;
                while (bi + len < line.size() &&
                       (static_cast<unsigned char>(line[bi + len]) & 0xc0) == 0x80)
                    ++len;
                std::string cp = line.substr(bi, len);
                int cw = inkcell::text::display_width(cp);
                if (col + cw > cursorCol) break;
                before += cp;
                col += cw;
                bi += len;
            }
            std::string after = line.substr(bi);
            if (!before.empty()) surface.text({lx, contentTop + r}, before, textSt);
            if (after.empty()) {
                surface.text({lx + col, contentTop + r}, "█", brightSt);
            } else {
                size_t len = 1;
                while (len < after.size() &&
                       (static_cast<unsigned char>(after[len]) & 0xc0) == 0x80)
                    ++len;
                const std::string glyph = after.substr(0, len);
                const std::string rest = after.substr(len);
                surface.text({lx + col, contentTop + r}, glyph, cursorInv);
                const int cw = inkcell::text::display_width(glyph);
                if (!rest.empty() && col + cw < maxW)
                    surface.text({lx + col + cw, contentTop + r},
                                 inkcell::text::truncate(rest, maxW - col - cw), textSt);
            }
        } else {
            surface.text({lx, contentTop + r}, inkcell::text::truncate(line, maxW), textSt);
        }
    }

    // Bottom rule: scroll-down counter when content continues below.
    const int hiddenBelow =
        std::max(0, static_cast<int>(lines.size()) - (scroll + contentH));
    std::string botLabel;
    if (hiddenBelow > 0) botLabel = "↓ " + std::to_string(hiddenBelow) + " more";
    ruleRow(box.y + box.h - 1, botLabel, dimSt);
}

// Back-compat name used by older call sites.
inline void drawPromptLine(inkcell::Surface& surface, inkcell::Rect row, const ChatSurfaceModel& m) {
    drawPromptBox(surface, row, m);
}

inline void drawHeader(inkcell::Surface& surface, inkcell::Rect frame, const ChatSurfaceModel& m) {
    std::string path = m.path.empty() ? "root" : m.path;
    // Render the title + path with a highlighted drilled-in segment so the
    // operator can see WHERE they are in the agent tree at a glance. The root
    // segment stays bright; the current scope (last path segment) is rendered
    // in the agent-amber color to match AGENT blocks. Intermediate segments
    // are dim to convey the breadcrumb hierarchy.
    std::string left = m.title + "  /  ";
    int x = frame.x;
    int rightReserve = std::max(0, frame.w - x);
    surface.text({x, frame.y}, inkcell::text::truncate(left, rightReserve), theme::bright());
    int used = inkcell::text::display_width(left);
    x += used; rightReserve = std::max(0, frame.w - x);
    if (rightReserve <= 0) return;
    // Split the path on " / " and render each segment with hierarchy styling.
    std::vector<std::string> segments;
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find(" / ", start);
        if (end == std::string::npos) { segments.push_back(path.substr(start)); break; }
        segments.push_back(path.substr(start, end - start));
        start = end + 3;
    }
    auto segStyle = [&](size_t i) -> inkcell::Style {
        if (i + 1 == segments.size() && !m.scopeName.empty()) return theme::amber(); // current scope
        if (i == 0) return theme::bright();                                            // root
        return theme::dim();                                                            // intermediate
    };
    for (size_t i = 0; i < segments.size() && rightReserve > 0; ++i) {
        if (i > 0) {
            std::string sep = " / ";
            surface.text({x, frame.y}, inkcell::text::truncate(sep, rightReserve), theme::dim());
            int w = inkcell::text::display_width(sep);
            x += w; rightReserve = std::max(0, frame.w - x);
            if (rightReserve <= 0) break;
        }
        surface.text({x, frame.y}, inkcell::text::truncate(segments[i], rightReserve), segStyle(i));
        int w = inkcell::text::display_width(segments[i]);
        x += w; rightReserve = std::max(0, frame.w - x);
    }
    // Backend + session suffix on the right edge, dim.
    std::string backend = (m.provider.empty() ? "provider?" : m.provider) + "/" +
                          (m.model.empty() ? "default" : m.model);
    std::string right = backend + "  ·  " + suffix(m.sessionId);
    int rightWidth = inkcell::text::display_width(right);
    surface.text({std::max(frame.x, frame.right() - rightWidth), frame.y},
                 inkcell::text::truncate(right, std::max(0, frame.w - rightWidth - 2)), theme::dim());
}

inline std::vector<std::string> hardWrapUtf8(const std::string& value, int width) {
    std::vector<std::string> out;
    width = std::max(1, width);
    // Hard ceiling: a 12 KiB tool-plan thought must not become 200+ wrap
    // rows (and then be re-wrapped every tick). Keep a short prefix + note.
    constexpr size_t kMaxWrapSrc = 2048;
    // Was 48 — long result paragraphs hit "truncated for chat" mid-wrap while
    // the store still held full text. Projection line-caps own density.
    constexpr int kMaxWrapRows = 400;
    std::string src = value;
    bool clipped = false;
    if (src.size() > kMaxWrapSrc) {
        src.resize(kMaxWrapSrc);
        clipped = true;
    }
    std::string line;
    int columns = 0;
    for (size_t i = 0; i < src.size();) {
        size_t len = inkcell::text::utf8_codepoint_len(static_cast<unsigned char>(value[i]));
        if (i + len > value.size()) len = 1;
        std::string glyph = value.substr(i, len);
        int glyphWidth = std::max(1, inkcell::text::display_width(glyph));
        if (!line.empty() && columns + glyphWidth > width) {
            out.push_back(line);
            line.clear();
            columns = 0;
        }
        line += glyph;
        columns += glyphWidth;
        i += len;
        if (static_cast<int>(out.size()) >= kMaxWrapRows) {
            clipped = true;
            break;
        }
    }
    if (!line.empty() || out.empty()) out.push_back(line);
    if (clipped) out.push_back("… [truncated for chat — row was " +
                               std::to_string(value.size()) + " bytes]");
    return out;
}

inline std::vector<std::string> wrapWordsLossless(const std::string& value, int width) {
    if (value.size() > 2048) return hardWrapUtf8(value, width);
    std::vector<std::string> out;
    std::istringstream words(value);
    std::string word;
    std::string line;
    while (words >> word) {
        if (inkcell::text::display_width(word) > width) {
            if (!line.empty()) {
                out.push_back(line);
                line.clear();
            }
            auto chunks = hardWrapUtf8(word, width);
            out.insert(out.end(), chunks.begin(), chunks.end());
            continue;
        }
        int next = inkcell::text::display_width(line) + inkcell::text::display_width(word) +
                   (line.empty() ? 0 : 1);
        if (next > width) {
            out.push_back(line);
            line = word;
        } else {
            if (!line.empty()) line += ' ';
            line += word;
        }
    }
    if (!line.empty()) out.push_back(line);
    return out;
}

// Hanging indent for wrapped body lines: continuation rows align under the
// text, not under the gutter/marker. Returns the byte length of the marker
// prefix ("  12 | ", "- ", "3. ", "• ", "key: ") or 0 when the line has none.
inline size_t hangingMarkerLen(const std::string& c) {
    size_t i = 0;
    while (i < c.size() && c[i] == ' ') ++i;
    size_t j = i;
    while (j < c.size() && c[j] >= '0' && c[j] <= '9') ++j;
    if (j > i && c.compare(j, 3, " | ") == 0) return j + 3;            // line-number gutter
    if (j > i && j < c.size() && (c[j] == '.' || c[j] == ')') && c.compare(j + 1, 1, " ") == 0)
        return j + 2;                                                   // "3. " / "3) "
    if (c.compare(i, 2, "- ") == 0 || c.compare(i, 2, "* ") == 0) return i + 2;
    if (c.compare(i, 4, "\xE2\x80\xA2 ") == 0) return i + 4;           // "• "
    // YAML-ish "key: value" (short identifier key) hangs under the value.
    size_t k = i;
    while (k < c.size() && (std::isalnum(static_cast<unsigned char>(c[k])) || c[k] == '_' || c[k] == '-'))
        ++k;
    if (k > i && k - i <= 20 && c.compare(k, 2, ": ") == 0) return k + 2;
    return 0;
}

inline std::vector<std::string> wrapWordsHanging(const std::string& value, int width) {
    const size_t mk = hangingMarkerLen(value);
    if (mk == 0 || value.size() > 2048) return wrapWordsLossless(value, width);
    const std::string head = value.substr(0, mk);
    const int hang = inkcell::text::display_width(head);
    if (width - hang < 12) return wrapWordsLossless(value, width);
    auto rest = wrapWordsLossless(value.substr(mk), width - hang);
    if (rest.empty()) return {head};
    std::vector<std::string> out;
    for (size_t r = 0; r < rest.size(); ++r)
        out.push_back((r == 0 ? head : std::string(static_cast<size_t>(hang), ' ')) + rest[r]);
    return out;
}

// Count display lines for one source row without allocating the strings.
// Must stay semantically aligned with wrapTranscriptRange for scroll math.
inline int countTranscriptLineSpan(const std::string& original, int width, bool& inCode,
                                   const std::string& agentName = {}) {
    width = std::max(1, width);
    if (original.empty()) return 1;
    size_t indentSize = 0;
    while (indentSize < original.size() && original[indentSize] == ' ' && indentSize < 6) ++indentSize;
    std::string content = original.substr(indentSize);
    int available = std::max(1, width - static_cast<int>(indentSize));
    const std::string selectionPrefix = "› ";
    const std::string pickedPrefix = "▌ ";
    std::string semanticProbe = content.rfind(selectionPrefix, 0) == 0
                                    ? content.substr(selectionPrefix.size())
                                    : (content.rfind(pickedPrefix, 0) == 0
                                           ? content.substr(pickedPrefix.size())
                                           : content);
    bool semanticHeader = semanticProbe.rfind("YOU", 0) == 0 ||
                          (!agentName.empty() && semanticProbe.rfind(agentName, 0) == 0) ||
                          semanticProbe.rfind("LEVIATHAN", 0) == 0 ||
                          semanticProbe.rfind("AGENT", 0) == 0 || looksLikeChatActionHeader(semanticProbe) ||
                          semanticProbe.rfind("✓", 0) == 0 || semanticProbe.rfind("✗", 0) == 0 ||
                          semanticProbe.rfind("…", 0) == 0 || semanticProbe.rfind("~", 0) == 0 ||
                          semanticProbe.rfind("⚠", 0) == 0 || semanticProbe.rfind("⏱", 0) == 0 ||
                          semanticProbe.rfind("⏹", 0) == 0 || semanticProbe.rfind("↺", 0) == 0 ||
                          semanticProbe.rfind("▣", 0) == 0 || semanticProbe.rfind("⟹", 0) == 0 ||
                          semanticProbe.rfind("·", 0) == 0 || semanticProbe.rfind("≡", 0) == 0 ||
                          semanticProbe.rfind("┌ ", 0) == 0 || semanticProbe.rfind("│", 0) == 0 ||
                          semanticProbe.rfind("└ ", 0) == 0;
    if (semanticHeader) {
        return std::max(1, static_cast<int>(hardWrapUtf8(content, available).size()));
    }
    if (content.rfind("```", 0) == 0) {
        inCode = !inCode;
        return 1;
    }
    if (inCode) {
        return std::max(1, static_cast<int>(hardWrapUtf8(content, std::max(1, available - 2)).size()));
    }
    auto wrapped = wrapWordsHanging(content, available);
    return std::max(1, static_cast<int>(wrapped.size()));
}

inline void countTranscriptRangeSpans(const std::vector<std::string>& source, size_t begin, size_t end,
                                      int width, bool inCodeInit, std::vector<int>& spans,
                                      std::vector<bool>& inCodeAfter,
                                      const std::string& agentName = {}) {
    width = std::max(1, width);
    bool inCode = inCodeInit;
    for (size_t idx = begin; idx < end; ++idx) {
        int n = countTranscriptLineSpan(source[idx], width, inCode, agentName);
        spans.push_back(n);
        inCodeAfter.push_back(inCode);
    }
}

inline void wrapTranscriptRange(const std::vector<std::string>& source, size_t begin, size_t end,
                                int width, bool inCodeInit,
                                std::vector<std::string>& out,
                                std::vector<int>& spans,
                                std::vector<bool>& inCodeAfter,
                                const std::string& agentName = {}) {
    width = std::max(1, width);
    bool inCode = inCodeInit;
    for (size_t idx = begin; idx < end; ++idx) {
        const auto& original = source[idx];
        size_t before = out.size();
        if (original.empty()) {
            out.push_back("");
            spans.push_back(static_cast<int>(out.size() - before));
            inCodeAfter.push_back(inCode);
            continue;
        }
        size_t indentSize = 0;
        while (indentSize < original.size() && original[indentSize] == ' ' && indentSize < 6) ++indentSize;
        std::string indent(indentSize, ' ');
        std::string content = original.substr(indentSize);
        int available = std::max(1, width - static_cast<int>(indentSize));
        const std::string selectionPrefix = "› ";
        const std::string pickedPrefix = "▌ ";
        std::string semanticProbe = content.rfind(selectionPrefix, 0) == 0
                                        ? content.substr(selectionPrefix.size())
                                        : (content.rfind(pickedPrefix, 0) == 0
                                               ? content.substr(pickedPrefix.size())
                                               : content);
        bool semanticHeader = semanticProbe.rfind("YOU", 0) == 0 ||
                              (!agentName.empty() && semanticProbe.rfind(agentName, 0) == 0) ||
                              semanticProbe.rfind("LEVIATHAN", 0) == 0 ||
                              semanticProbe.rfind("LEVIATHAN", 0) == 0 ||
                              semanticProbe.rfind("AGENT", 0) == 0 || looksLikeChatActionHeader(semanticProbe) ||
                              semanticProbe.rfind("✓", 0) == 0 || semanticProbe.rfind("✗", 0) == 0 ||
                              semanticProbe.rfind("…", 0) == 0 || semanticProbe.rfind("~", 0) == 0 ||
                              semanticProbe.rfind("⚠", 0) == 0 || semanticProbe.rfind("⏱", 0) == 0 ||
                              semanticProbe.rfind("⏹", 0) == 0 || semanticProbe.rfind("↺", 0) == 0 ||
                              semanticProbe.rfind("▣", 0) == 0 || semanticProbe.rfind("⟹", 0) == 0 ||
                              semanticProbe.rfind("·", 0) == 0 || semanticProbe.rfind("≡", 0) == 0 ||
                              semanticProbe.rfind("┌ ", 0) == 0 || semanticProbe.rfind("│", 0) == 0 ||
                              semanticProbe.rfind("└ ", 0) == 0;
        if (semanticHeader) {
            for (const auto& line : hardWrapUtf8(content, available)) out.push_back(indent + line);
        } else if (content.rfind("```", 0) == 0) {
            if (!inCode) {
                std::string language = content.substr(3);
                size_t first = language.find_first_not_of(" \t");
                language = first == std::string::npos ? std::string() : language.substr(first);
                out.push_back(indent + "┌─" + (language.empty() ? std::string() : " " + language));
            } else {
                out.push_back(indent + "└─");
            }
            inCode = !inCode;
        } else if (inCode) {
            for (const auto& line : hardWrapUtf8(content, std::max(1, available - 2)))
                out.push_back(indent + "│ " + line);
        } else {
            auto wrapped = wrapWordsHanging(content, available);
            if (wrapped.empty()) out.push_back(indent);
            else for (const auto& line : wrapped) out.push_back(indent + line);
        }
        spans.push_back(static_cast<int>(out.size() - before));
        inCodeAfter.push_back(inCode);
    }
}

inline std::vector<std::string> wrapTranscript(const std::vector<std::string>& source, int width,
                                              const std::string& agentName = {}) {
    std::vector<std::string> out;
    std::vector<int> spans;
    std::vector<bool> inCodeAfter;
    wrapTranscriptRange(source, 0, source.size(), width, false, out, spans, inCodeAfter, agentName);
    return out;
}

inline void buildBlockMetadata(const std::vector<std::string>& lines,
                               std::vector<uint8_t>& kinds,
                               std::vector<bool>& headers,
                               std::vector<bool>& selected,
                               const std::string& agentName = {}) {
    kinds.assign(lines.size(), static_cast<uint8_t>(ChatBlockKind::None));
    headers.assign(lines.size(), false);
    selected.assign(lines.size(), false);
    ChatBlockKind currentKind = ChatBlockKind::None;
    bool currentSelected = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        // Empty separator lines inherit the current block's kind so the block
        // background flows through them — contiguous rendering with no base-bg
        // gutters between colored blocks. Separators stay marker-less (header
        // is false) so the ━▎ only marks real block headers.
        if (line.empty()) {
            kinds[i] = static_cast<uint8_t>(currentKind);
            headers[i] = false;
            selected[i] = currentSelected;
            continue;
        }
        bool header = line.rfind("    ", 0) != 0;
        if (header) {
            currentKind = classifyChatBlock(line, agentName);
            currentSelected = line.rfind("› ", 0) == 0 || line.rfind("▌ ", 0) == 0;
        }
        kinds[i] = static_cast<uint8_t>(currentKind);
        headers[i] = header;
        selected[i] = currentSelected;
    }
}

inline int sumSpans(const std::vector<int>& spans) {
    int t = 0;
    for (int s : spans) t += s;
    return t;
}

// Map a display-line offset → first source index whose span range covers it.
// displayStartOut = display line index where that source line begins.
inline size_t sourceIndexAtDisplayOffset(const std::vector<int>& spans, int displayOffset,
                                         int& displayStartOut) {
    int acc = 0;
    for (size_t i = 0; i < spans.size(); ++i) {
        int next = acc + spans[i];
        if (displayOffset < next) {
            displayStartOut = acc;
            return i;
        }
        acc = next;
    }
    displayStartOut = acc;
    return spans.size();
}

// Ensure span map (+ optional full materialization) matches source/version/width.
// virtualize=true → only update spans/snapshot; leave cache.lines empty/unused.
inline void syncTranscriptWrapCache(TranscriptWrapCache& cache,
                                    const std::vector<std::string>& source, int wrapWidth,
                                    uint64_t version, const std::string& agentName,
                                    bool virtualize) {
    if (cache.sourceVersion == version && cache.width == wrapWidth &&
        cache.sourceSnapshot.size() == source.size() &&
        cache.sourceLineSpans.size() == source.size()) {
        // Still valid. For non-virtualized path, lines must exist.
        if (!virtualize && cache.lines.empty() && !source.empty()) {
            // Fall through to rebuild materialization.
        } else {
            return;
        }
    }

    const bool sameWidth = cache.width == wrapWidth;
    if (!sameWidth || cache.sourceSnapshot.empty() || cache.sourceLineSpans.empty()) {
        cache.sourceLineSpans.clear();
        cache.inCodeAfter.clear();
        cache.lines.clear();
        if (virtualize) {
            countTranscriptRangeSpans(source, 0, source.size(), wrapWidth, false,
                                      cache.sourceLineSpans, cache.inCodeAfter, agentName);
        } else {
            wrapTranscriptRange(source, 0, source.size(), wrapWidth, false, cache.lines,
                                cache.sourceLineSpans, cache.inCodeAfter, agentName);
        }
        cache.sourceSnapshot = source;
    } else {
        // Incremental dirty-tail update of spans (and lines if not virtualizing).
        size_t d = 0;
        const auto& snap = cache.sourceSnapshot;
        while (d < source.size() && d < snap.size() && source[d] == snap[d]) ++d;
        int stableEnd = 0;
        for (size_t i = 0; i < d && i < cache.sourceLineSpans.size(); ++i)
            stableEnd += cache.sourceLineSpans[i];
        cache.sourceLineSpans.resize(d);
        cache.inCodeAfter.resize(d);
        bool inCode = d > 0 ? cache.inCodeAfter[d - 1] : false;
        if (virtualize) {
            countTranscriptRangeSpans(source, d, source.size(), wrapWidth, inCode,
                                      cache.sourceLineSpans, cache.inCodeAfter, agentName);
            cache.lines.clear();  // invalidate full materialization
        } else {
            cache.lines.resize(static_cast<size_t>(stableEnd));
            wrapTranscriptRange(source, d, source.size(), wrapWidth, inCode, cache.lines,
                                cache.sourceLineSpans, cache.inCodeAfter, agentName);
        }
        // Tail-only snapshot update: the stable prefix strings are already
        // captured — recopying all of them every sync was O(transcript)
        // alloc churn per streaming frame. Truncate to the divergence point,
        // then append just the changed tail.
        cache.sourceSnapshot.resize(d);
        cache.sourceSnapshot.insert(cache.sourceSnapshot.end(),
                                    source.begin() + static_cast<std::ptrdiff_t>(d),
                                    source.end());
    }
    cache.blockKinds.clear();
    cache.blockHeaders.clear();
    cache.blockSelected.clear();
    cache.viewportOffset = -1;
    cache.viewportH = -1;
    cache.viewportLines.clear();
    cache.totalDisplayLines = sumSpans(cache.sourceLineSpans);
    cache.sourceVersion = version;
    cache.width = wrapWidth;
}

// Materialize display lines covering [displayOffset, displayOffset+height).
inline void materializeViewport(TranscriptWrapCache& cache, const std::vector<std::string>& source,
                                int wrapWidth, int displayOffset, int height,
                                const std::string& agentName) {
    if (height <= 0) {
        cache.viewportLines.clear();
        cache.viewportOffset = displayOffset;
        cache.viewportH = 0;
        return;
    }
    // Reuse if same window already painted. Caller must clear viewportOffset
    // (via syncTranscriptWrapCache) whenever source/version changes — otherwise
    // streaming would paint stale mashed lines over live content.
    if (cache.viewportOffset == displayOffset && cache.viewportH == height &&
        !cache.viewportLines.empty() &&
        cache.viewportLines.size() >= static_cast<size_t>(height)) {
        return;
    }
    int overscan = std::max(4, height / 2);
    int winStart = std::max(0, displayOffset - overscan);
    int winEnd = displayOffset + height + overscan;

    int srcDisplayStart = 0;
    size_t srcBegin =
        sourceIndexAtDisplayOffset(cache.sourceLineSpans, winStart, srcDisplayStart);
    // Expand srcEnd until we cover winEnd display lines.
    size_t srcEnd = srcBegin;
    int covered = srcDisplayStart;
    while (srcEnd < cache.sourceLineSpans.size() && covered < winEnd) {
        covered += cache.sourceLineSpans[srcEnd];
        ++srcEnd;
    }
    if (srcBegin > source.size()) srcBegin = source.size();
    if (srcEnd > source.size()) srcEnd = source.size();

    bool inCode = srcBegin > 0 && srcBegin - 1 < cache.inCodeAfter.size()
                      ? cache.inCodeAfter[srcBegin - 1]
                      : false;
    cache.viewportLines.clear();
    std::vector<int> localSpans;
    std::vector<bool> localInCode;
    wrapTranscriptRange(source, srcBegin, srcEnd, wrapWidth, inCode, cache.viewportLines,
                        localSpans, localInCode, agentName);
    // viewportLines[0] corresponds to display line srcDisplayStart.
    // Trim leading lines if winStart > srcDisplayStart.
    int lead = winStart - srcDisplayStart;
    if (lead > 0 && lead < static_cast<int>(cache.viewportLines.size())) {
        cache.viewportLines.erase(cache.viewportLines.begin(),
                                  cache.viewportLines.begin() + lead);
        // winStart is now the base of viewportLines[0]
    } else if (lead >= static_cast<int>(cache.viewportLines.size())) {
        cache.viewportLines.clear();
    }
    // Now viewportLines[0] is display line winStart (or empty).
    // We need lines starting at displayOffset.
    int skip = displayOffset - winStart;
    if (skip > 0 && skip < static_cast<int>(cache.viewportLines.size())) {
        cache.viewportLines.erase(cache.viewportLines.begin(),
                                  cache.viewportLines.begin() + skip);
    } else if (skip >= static_cast<int>(cache.viewportLines.size())) {
        cache.viewportLines.clear();
    }
    if (static_cast<int>(cache.viewportLines.size()) > height)
        cache.viewportLines.resize(static_cast<size_t>(height));

    buildBlockMetadata(cache.viewportLines, cache.viewportKinds, cache.viewportHeaders,
                       cache.viewportSelected, agentName);
    cache.viewportOffset = displayOffset;
    cache.viewportH = height;
}

inline void drawTranscript(inkcell::Surface& surface, inkcell::Rect body, const ChatSurfaceModel& m) {
    if (body.w <= 0 || body.h <= 0) return;
    const auto& source = m.transcriptSource ? *m.transcriptSource : m.transcript;
    // Rail column + scrollbar column are both reserved. Wrapping at body.w-1
    // let a full-width line collide with the scrollbar, and fit_left then
    // clipped it with "…" mid-word ("cod…" / "g work": characters lost).
    int wrapWidth = std::max(1, body.w - 2);
    const bool virtualize =
        m.transcriptCache && source.size() >= kViewportVirtualizeSourceThreshold;

    std::vector<std::string> uncachedLines;
    const std::vector<std::string>* displayLinesPtr = nullptr;
    int total = 0;
    int offset = 0;
    bool useViewportWindow = false;
    bool offsetFromSelectionSnap = false;

    if (m.transcriptCache) {
        auto& cache = *m.transcriptCache;
        syncTranscriptWrapCache(cache, source, wrapWidth, m.transcriptVersion, m.agentName,
                                virtualize);
        total = cache.totalDisplayLines;
        if (total <= 0 && source.empty()) {
            // empty state below
        } else if (virtualize) {
            useViewportWindow = true;
            int maxOffset = std::max(0, total - body.h);
            offset = m.followBottom ? maxOffset : std::max(0, std::min(m.scrollOffset, maxOffset));

            // One-shot snap after j/k: map › source line → display via REAL spans.
            if (m.selectionNavPending && *m.selectionNavPending && !m.followBottom) {
                int srcLine = -1;
                for (size_t i = 0; i < source.size(); ++i) {
                    if (source[i].rfind("› ", 0) == 0) {
                        srcLine = static_cast<int>(i);
                        break;
                    }
                }
                if (srcLine >= 0) {
                    int selDisp = 0;
                    for (int i = 0; i < srcLine && i < static_cast<int>(cache.sourceLineSpans.size()); ++i)
                        selDisp += std::max(1, cache.sourceLineSpans[static_cast<size_t>(i)]);
                    if (selDisp < offset + 1)
                        offset = std::max(0, selDisp - 1);
                    else if (selDisp > offset + body.h - 2)
                        offset = std::max(0, selDisp - body.h + 2);
                    offset = std::min(offset, maxOffset);
                    offsetFromSelectionSnap = true;
                }
                *m.selectionNavPending = false;
                if (m.scrollOffsetWriteback) *m.scrollOffsetWriteback = offset;
                if (m.stickBottomWriteback) *m.stickBottomWriteback = false;
            }

            materializeViewport(cache, source, wrapWidth, offset, body.h, m.agentName);
            displayLinesPtr = &cache.viewportLines;
            if (m.contentHWriteback) *m.contentHWriteback = total;
        } else {
            displayLinesPtr = &cache.lines;
            total = static_cast<int>(cache.lines.size());
            // Keep totalDisplayLines in sync for non-virtual path.
            cache.totalDisplayLines = total;
        }
    } else {
        uncachedLines = wrapTranscript(source, wrapWidth, m.agentName);
        displayLinesPtr = &uncachedLines;
        total = static_cast<int>(uncachedLines.size());
    }

    // A transcript that is non-empty but entirely blank still counts as empty.
    // wrapTranscript emits structural lines (agent headers, spacers) even when
    // there is no content, so total > 0 and the empty-state block below never
    // ran: the chat body rendered as a silent void with only the footer. Treat
    // "no visible glyphs" as empty.
    bool hasVisibleText = false;
    if (displayLinesPtr) {
        for (const auto& line : *displayLinesPtr) {
            if (line.find_first_not_of(" \t\r\n") != std::string::npos) {
                hasVisibleText = true;
                break;
            }
        }
    }
    if (!hasVisibleText) total = 0;

    // Non-virtual selection snap (same › → display math).
    if (!useViewportWindow && m.selectionNavPending && *m.selectionNavPending && !m.followBottom &&
        total > 0 && displayLinesPtr) {
        int maxOffset = std::max(0, total - body.h);
        offset = std::max(0, std::min(m.scrollOffset, maxOffset));
        int selDisp = -1;
        const auto& dl = *displayLinesPtr;
        for (int i = 0; i < total; ++i) {
            if (dl[static_cast<size_t>(i)].rfind("› ", 0) == 0) {
                selDisp = i;
                break;
            }
        }
        if (selDisp >= 0) {
            if (selDisp < offset + 1)
                offset = std::max(0, selDisp - 1);
            else if (selDisp > offset + body.h - 2)
                offset = std::max(0, selDisp - body.h + 2);
            offset = std::min(offset, maxOffset);
            offsetFromSelectionSnap = true;
        }
        *m.selectionNavPending = false;
        if (m.scrollOffsetWriteback) *m.scrollOffsetWriteback = offset;
        if (m.stickBottomWriteback) *m.stickBottomWriteback = false;
        if (m.contentHWriteback) *m.contentHWriteback = total;
    }

    if (total <= 0) {
        const std::string headline = "No conversation yet";
        const std::string tip = "Type a prompt below and press Enter \xe2\x80\x94 or press ? for help";
        int yHeadline = body.y + std::max(0, body.h / 2 - 1);
        int yTip = yHeadline + 1;
        if (yTip < body.y + body.h) {
            int xHeadline =
                body.x + std::max(0, (body.w - inkcell::text::display_width(headline)) / 2);
            int xTip = body.x + std::max(0, (body.w - inkcell::text::display_width(tip)) / 2);
            if (yHeadline >= body.y)
                surface.text({xHeadline, yHeadline},
                             inkcell::text::truncate(headline,
                                                     std::max(0, body.w - (xHeadline - body.x))),
                             theme::muted());
            surface.text({xTip, yTip},
                         inkcell::text::truncate(tip, std::max(0, body.w - (xTip - body.x))),
                         theme::text());
        }
        return;
    }

    const auto& displayLines = *displayLinesPtr;
    std::vector<uint8_t> localKinds;
    std::vector<bool> localHeaders;
    std::vector<bool> localSelected;
    std::vector<uint8_t>* blockKinds = &localKinds;
    std::vector<bool>* blockHeaders = &localHeaders;
    std::vector<bool>* blockSelected = &localSelected;

    if (useViewportWindow && m.transcriptCache) {
        blockKinds = &m.transcriptCache->viewportKinds;
        blockHeaders = &m.transcriptCache->viewportHeaders;
        blockSelected = &m.transcriptCache->viewportSelected;
        // displayLines already IS the viewport window starting at `offset`.
        int visible = std::min(body.h, static_cast<int>(displayLines.size()));
        int firstY = body.y;
        int blockWidth = std::max(1, body.w - (total > body.h ? 1 : 0));
        for (int y = 0; y < visible; ++y) {
            const auto& line = displayLines[static_cast<size_t>(y)];
            ChatBlockKind kind =
                y < static_cast<int>(blockKinds->size())
                    ? static_cast<ChatBlockKind>((*blockKinds)[static_cast<size_t>(y)])
                    : ChatBlockKind::None;
            bool header =
                y < static_cast<int>(blockHeaders->size()) ? (*blockHeaders)[static_cast<size_t>(y)]
                                                           : false;
            bool selected = m.historyFocused && y < static_cast<int>(blockSelected->size()) &&
                            (*blockSelected)[static_cast<size_t>(y)];
            if (kind != ChatBlockKind::None) {
                auto fillSt = blockStyle(kind, header, selected, m.nowMs);
                auto style = blockLineStyle(kind, header, line, selected, m.nowMs);
                surface.fill({body.x, firstY + y, blockWidth, 1}, " ", fillSt);
                std::string paint = line;
                if (selected && (paint.rfind("› ", 0) == 0 || paint.rfind("▌ ", 0) == 0))
                    paint = "  " + paint.substr(4);
                auto rail = blockRailStyle(kind, header, selected, m.nowMs);
                surface.text({body.x, firstY + y},
                             blockRailGlyph(kind, header, selected), rail);
                surface.text({body.x + 1, firstY + y},
                             inkcell::text::fit_left(paint, std::max(1, blockWidth - 1)), style);
            } else {
                surface.text({body.x, firstY + y}, inkcell::text::fit_left(line, body.w),
                             theme::text());
            }
        }
        int maxOffset = std::max(0, total - body.h);
        if (total > body.h && body.w > 4) {
            int thumb = std::max(1, body.h * body.h / std::max(1, total));
            int thumbY = (offset * std::max(1, body.h - thumb)) / std::max(1, maxOffset);
            for (int y = 0; y < body.h; ++y) {
                surface.put({body.right() - 1, body.y + y},
                            (y >= thumbY && y < thumbY + thumb) ? "│" : "┆", theme::dim());
            }
        }
        return;
    }

    // Non-virtualized: full displayLines vector (small transcripts / tests).
    if (m.transcriptCache) {
        if (m.transcriptCache->blockKinds.size() != displayLines.size())
            buildBlockMetadata(displayLines, m.transcriptCache->blockKinds,
                               m.transcriptCache->blockHeaders, m.transcriptCache->blockSelected,
                               m.agentName);
        blockKinds = &m.transcriptCache->blockKinds;
        blockHeaders = &m.transcriptCache->blockHeaders;
        blockSelected = &m.transcriptCache->blockSelected;
    } else {
        buildBlockMetadata(displayLines, localKinds, localHeaders, localSelected, m.agentName);
    }

    int maxOffset = std::max(0, total - body.h);
    // Preserve operator scroll; j/k snap sets offsetFromSelectionSnap above.
    if (!offsetFromSelectionSnap)
        offset = m.followBottom ? maxOffset : std::max(0, std::min(m.scrollOffset, maxOffset));
    if (m.contentHWriteback) *m.contentHWriteback = total;
    int visible = std::min(body.h, total - offset);
    int firstY = body.y;
    for (int y = 0; y < visible; ++y) {
        int idx = offset + y;
        const auto& line = displayLines[static_cast<size_t>(idx)];
        ChatBlockKind kind = static_cast<ChatBlockKind>((*blockKinds)[static_cast<size_t>(idx)]);
        bool header = (*blockHeaders)[static_cast<size_t>(idx)];
        bool selected = m.historyFocused && (*blockSelected)[static_cast<size_t>(idx)];
        if (kind != ChatBlockKind::None) {
            auto fillSt = blockStyle(kind, header, selected, m.nowMs);
            auto style = blockLineStyle(kind, header, line, selected, m.nowMs);
            int blockWidth = std::max(1, body.w - (total > body.h ? 1 : 0));
            surface.fill({body.x, firstY + y, blockWidth, 1}, " ", fillSt);
            std::string paint = line;
            if (selected && (paint.rfind("› ", 0) == 0 || paint.rfind("▌ ", 0) == 0))
                paint = "  " + paint.substr(4);
            auto rail = blockRailStyle(kind, header, selected, m.nowMs);
            surface.text({body.x, firstY + y},
                         blockRailGlyph(kind, header, selected), rail);
            surface.text({body.x + 1, firstY + y},
                         inkcell::text::fit_left(paint, std::max(1, blockWidth - 1)), style);
        } else {
            surface.text({body.x, firstY + y}, inkcell::text::fit_left(line, body.w), theme::text());
        }
    }
    if (total > body.h && body.w > 4) {
        int thumb = std::max(1, body.h * body.h / total);
        int thumbY = (offset * std::max(1, body.h - thumb)) / std::max(1, maxOffset);
        for (int y = 0; y < body.h; ++y) {
            surface.put({body.right() - 1, body.y + y},
                        (y >= thumbY && y < thumbY + thumb) ? "│" : "┆", theme::dim());
        }
    }
}

inline void drawHelpOverlay(inkcell::Surface& surface, inkcell::Rect page,
                            const inkcell::CommandRegistry& reg,
                            const char* title = "HELP",
                            int64_t openElapsedMs = 100000) {
    // Calendar help sheet: bottom-anchored, rises with a 160ms ease, left
    // accent bar, header strip, cyan key column, one-line globals footer.
    // No category rules, no full-page dump (operator directive).
    // Presentation prefs (Settings · OVERLAYS): style 0 classic bottom sheet,
    // 1 floating card, 2 fullscreen; animation ms; backdrop dim level.
    const auto& uprefs = ::leviathan::ui::uiPrefShadow();
    const int animMs = uprefs.overlayAnimMs;
    float rawT = (animMs <= 0 || openElapsedMs >= 100000)
                     ? 1.f
                     : std::min(1.f, std::max(0.f, static_cast<float>(openElapsedMs) /
                                                          static_cast<float>(animMs)));
    float ease = 1.f - std::pow(1.f - rawT, 3.f);
    float openFrac = (animMs <= 0) ? 1.f : std::max(0.24f, ease);

    struct HelpRow { std::string key; std::string title; std::string desc; };
    std::vector<HelpRow> viewRows;
    std::string globals;
    for (const auto& cat : registryCategoryOrder(reg)) {
        for (const auto& cmd : reg.by_category(cat)) {
            if (!cmd.visible || !cmd.enabled) continue;
            if (cat == "THIS VIEW") {
                viewRows.push_back({cmd.default_key, cmd.title, cmd.description});
            } else if (cat == "GLOBAL") {
                if (!globals.empty()) globals += "  \u00b7  ";
                globals += cmd.default_key + " " + cmd.title;
            }
        }
    }
    if (viewRows.empty()) {
        for (const auto& cat : registryCategoryOrder(reg))
            for (const auto& cmd : reg.by_category(cat))
                if (cmd.visible && cmd.enabled) viewRows.push_back({cmd.default_key, cmd.title, cmd.description});
    }

    const int style = std::max(0, std::min(2, uprefs.helpStyle));
    const int sheetW = style == 2 ? page.w
                                 : (style == 1 ? std::min(page.w - 8, 76)
                                               : std::min(page.w - 4, 68));
    const int wantH = static_cast<int>(viewRows.size()) + 4;
    const int fullH = style == 2 ? page.h : std::min(page.h - 2, wantH);
    const int curH = style == 2
                         ? fullH
                         : std::max(2, static_cast<int>(std::lround(fullH * openFrac)));
    const int px = style == 2 ? page.x : page.x + (page.w - sheetW) / 2;
    const int py = style == 2
                       ? page.y
                       : (style == 1 ? page.y + std::max(0, (page.h - fullH) / 2)
                                     : page.bottom() - curH);
    if (sheetW < 12 || curH < 2) return;

    auto lerpCol = [](inkcell::Color a, inkcell::Color b, float t) {
        auto mix = [&](int x, int y) {
            return static_cast<int>(std::lround(x + (y - x) * t));
        };
        return inkcell::Color::rgb(mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b));
    };
    const float dimStrength =
        openFrac * (0.55f + 0.18f * static_cast<float>(uprefs.overlayBgDim));
    auto dimBg = theme::panel_2().with_bg(
        lerpCol(theme::panel_bg().bg, theme::base_bg().bg, std::min(1.f, dimStrength)));
    surface.fill(page, " ", dimBg);

    inkcell::Rect sheet{px, py, sheetW, curH};
    surface.fill(sheet, " ", theme::panel_2());
    surface.fill({px, py, 1, curH}, " ", theme::cyan().with_bg(theme::panel_2().bg));

    surface.fill({px + 1, py, sheetW - 1, 1}, " ", theme::panel_3());
    surface.text({px + 3, py}, std::string(title) + "  \u00b7  Keys",
                 theme::bright().with_bg(theme::panel_3().bg));
    {
        std::string tag = "? / Esc";
        int tx = px + sheetW - inkcell::text::display_width(tag) - 2;
        if (tx > px + 6)
            surface.text({tx, py}, tag, theme::dim().with_bg(theme::panel_3().bg));
    }

    int sy = py + 2;
    for (const auto& cmd : viewRows) {
        if (sy >= sheet.bottom() - 3) break;
        std::string k = cmd.key.empty() ? "\u00b7" : cmd.key;
        surface.text({px + 3, sy}, inkcell::text::truncate(k, 14),
                     theme::cyan().with_bg(theme::panel_2().bg));
        std::string desc = cmd.title;
        if (!cmd.desc.empty()) desc += "  \u00b7  " + cmd.desc;
        surface.text({px + 18, sy},
                     inkcell::text::truncate(desc, std::max(0, sheetW - 20)),
                     theme::text().with_bg(theme::panel_2().bg));
        ++sy;
    }

    if (sheet.bottom() - 2 > py + 1 && !globals.empty()) {
        surface.hline({px + 3, sheet.bottom() - 2}, std::max(0, sheetW - 5), "\u2500",
                      theme::dim().with_bg(theme::panel_2().bg));
        surface.text({px + 3, sheet.bottom() - 1},
                     inkcell::text::truncate(globals, sheetW - 5),
                     theme::dim().with_bg(theme::panel_2().bg));
    }
}
// Default chat help: keybinds only. Slash command catalogue belongs to /help,
// never the ? overlay (no command dump in the help sheet).
inline inkcell::CommandRegistry chatKeysHelpRegistry() {
    inkcell::CommandRegistry reg;
    auto add = [&](const char* id, const char* key, const char* title, const char* desc,
                   const char* cat = "THIS VIEW") {
        inkcell::Command cmd;
        cmd.id = id;
        cmd.category = cat;
        cmd.default_key = key;
        cmd.title = title;
        cmd.description = desc;
        cmd.visible = true;
        cmd.enabled = true;
        reg.add(cmd);
    };
    add("chat.enter", "Enter", "Send", "submit prompt or run slash command");
    add("chat.tab", "Tab", "Complete", "slash / arg completion to LCP (no cycle)");
    add("chat.history", "↑/↓", "History / rows", "prompt history or completion row");
    add("chat.pages", "Ctrl-J/K", "Menu / Page", "traverse completion rows or cycle pages");
    add("chat.bodyview", "Ctrl-O", "Body View", "cycle stream / compact / alt inspector / agent debug page");
    add("chat.palette", "Ctrl-P", "Palette", "command palette");
    add("chat.stop", "Ctrl-C/X", "Stop", "stop the running turn");
    add("chat.thoughts", "Ctrl-T", "Thoughts", "toggle thought rows");
    add("chat.footer", "Ctrl-F", "Footer", "cycle footer pane");
    add("chat.select", "j/k · Enter", "Blocks", "select block · read / drill");
    add("chat.visual", "v / V", "Visual", "pick blocks / grab range");
    add("chat.yank", "y · p · a", "Yank / Pipe / Ask", "copy · stage in composer · ask context");
    add("chat.collapse", "z", "Collapse", "toggle selected block body");
    add("chat.bang", "!cmd", "Shell", "run shell from composer · !! inserts output");
    add("chat.help", "?", "Help", "toggle this sheet", "GLOBAL");
    add("chat.esc", "Esc", "Focus", "composer ↔ timeline / close overlay", "GLOBAL");
    return reg;
}
inline void drawHelpOverlay(inkcell::Surface& surface, inkcell::Rect page) {
    drawHelpOverlay(surface, page, chatKeysHelpRegistry());
}

inline void drawAskDialog(inkcell::Surface& surface, inkcell::Rect page, const DialogState& state,
                          const std::string& input, const std::set<int>& multiSelected) {
    const DialogCard* card = state.current();
    if (!card) return;
    int width = std::max(40, std::min(page.w - 4, 92));
    int height = std::max(12, std::min(page.h - 4, 24));
    inkcell::Rect frame{page.x + (page.w - width) / 2, page.y + (page.h - height) / 2, width, height};
    surface.fill(frame, " ", theme::panel_2());
    surface.box(frame, inkcell::BorderStyle::Square, theme::cyan());
    int x = frame.x + 2;
    int y = frame.y + 1;
    int inner = frame.w - 4;
    surface.text({x, y++}, inkcell::text::truncate(state.chainTitle, inner), theme::cyan());
    surface.text({x, y++}, inkcell::text::truncate("card " + std::to_string(state.index + 1) + "/" +
                                                       std::to_string(state.cards.size()) + " · " + card->type,
                                                   inner), theme::dim());
    ++y;
    surface.text({x, y++}, inkcell::text::truncate(card->title.empty() ? card->id : card->title, inner), theme::bright());
    for (const auto& line : inkcell::text::wrap_words(card->message, inner)) {
        if (y >= frame.bottom() - 6) break;
        surface.text({x, y++}, line, theme::text());
    }
    if (!card->help.empty() && y < frame.bottom() - 6)
        surface.text({x, y++}, inkcell::text::truncate(card->help, inner), theme::dim());

    if (card->type == "choice" || card->type == "multi_choice" || card->type == "ranker") {
        ++y;
        for (int i = 0; i < static_cast<int>(card->options.size()) && y < frame.bottom() - 4; ++i) {
            const auto& option = card->options[static_cast<size_t>(i)];
            bool selected = i == state.selectedOption;
            bool checked = multiSelected.count(i) > 0;
            std::string marker = selected ? "> " : "  ";
            if (card->type == "multi_choice") marker += checked ? "[x] " : "[ ] ";
            else if (card->type == "ranker") marker += std::to_string(i + 1) + ". ";
            std::string label = option.label;
            if (!option.description.empty()) label += "  — " + option.description;
            surface.text({x, y++}, inkcell::text::truncate(marker + label, inner),
                         option.disabled ? theme::dim() : selected ? theme::selected_style() : theme::text());
        }
        if (y < frame.bottom() - 2) {
            if (card->type == "multi_choice")
                surface.text({x, y++}, "Space toggle · Enter submit", theme::dim());
            else if (card->type == "choice")
                surface.text({x, y++}, "↑↓ / j k select · Enter confirm", theme::dim());
            else
                surface.text({x, y++}, "Enter accepts current order (or type 1,3,2…)", theme::dim());
        }
    } else if (card->type == "confirm") {
        ++y;
        surface.text({x, y++}, "[Y] yes    [N] no", theme::bright());
        surface.text({x, y++}, "single key — no Enter needed", theme::dim());
    } else if (card->type == "type_confirm") {
        ++y;
        surface.text({x, y++},
                     inkcell::text::truncate("type exactly: " + card->confirmWord, inner),
                     theme::amber());
        std::string shown = input;
        surface.text({x, y++}, inkcell::text::truncate("> " + shown + "█", inner), theme::bright());
    } else if (card->type == "note" || card->type == "info" || card->type == "section_header") {
        ++y;
        surface.text({x, y++}, "(auto) non-interactive card", theme::dim());
    } else {
        ++y;
        if (!card->defaultValue.empty() && input.empty() && y < frame.bottom() - 3)
            surface.text({x, y++},
                         inkcell::text::truncate("default: " + card->defaultValue + "  (Enter accepts)",
                                                 inner),
                         theme::dim());
        if (card->type == "number" && (card->hasNumberMin || card->hasNumberMax) &&
            y < frame.bottom() - 3) {
            std::string bounds = "range";
            if (card->hasNumberMin) bounds += " ≥" + std::to_string(card->numberMin);
            if (card->hasNumberMax) bounds += " ≤" + std::to_string(card->numberMax);
            surface.text({x, y++}, bounds, theme::dim());
        }
        std::string shown = card->type == "secret" ? std::string(input.size(), '*') : input;
        surface.text({x, y++}, inkcell::text::truncate("> " + shown + "█", inner), theme::bright());
    }

    if (!state.error.empty())
        surface.text({x, frame.bottom() - 3}, inkcell::text::truncate("error: " + state.error, inner), theme::red());
    std::string hint = (card->type == "choice") ? "↑↓/j/k select · Enter choose · Esc cancel"
                       : (card->type == "multi_choice") ? "↑↓ select · Space toggle · Enter done · Esc cancel"
                       : (card->type == "confirm") ? "y/n answer · Esc cancel"
                       : "Enter submit · Esc cancel";
    surface.text({x, frame.bottom() - 2}, inkcell::text::truncate(hint, inner), theme::dim());
}

// Stacked slash/arg completion dropdown (one row per item) with kind tag and
// description. Scrolls a window around the selection; caps at 8 visible rows.
inline int completionMenuHeight(const ChatSurfaceModel& m, int width) {
    (void)width;
    if (m.completionMenu.empty()) return 0;
    return static_cast<int>(std::min<size_t>(8, m.completionMenu.size()));
}

inline void drawCompletionMenu(inkcell::Surface& surface, inkcell::Rect area,
                               const ChatSurfaceModel& m) {
    if (m.completionMenu.empty() || area.h <= 0 || area.w <= 0) return;
    const int n = static_cast<int>(m.completionMenu.size());
    int sel = m.completionSelected;
    if (sel < 0 || sel >= n) sel = 0;
    const int visible = std::min(area.h, n);
    int start = 0;
    if (n > visible) {
        start = sel - visible / 2;
        start = std::max(0, std::min(start, n - visible));
    }
    int valW = 8;
    for (const auto& s : m.completionMenu)
        valW = std::max(valW, inkcell::text::display_width(s));
    valW = std::min(valW, std::min(30, std::max(8, area.w / 3)));
    const int x = area.x + 1;
    for (int row = 0; row < visible; ++row) {
        const int i = start + row;
        const int y = area.y + row;
        const bool selected = (i == sel) && (m.completionSelected >= 0);
        const std::string kind = i < static_cast<int>(m.completionKinds.size())
                                     ? m.completionKinds[static_cast<size_t>(i)]
                                     : std::string();
        const std::string desc = i < static_cast<int>(m.completionDescriptions.size())
                                     ? m.completionDescriptions[static_cast<size_t>(i)]
                                     : std::string();
        int cx = x;
        surface.text({cx, y}, selected ? "▸" : " ", selected ? theme::amber() : theme::dim());
        cx += 2;
        // Arg/history rows repeat the command token; show just the argument
        // value so the column reads cleanly (composer already shows /cmd).
        std::string shown = m.completionMenu[static_cast<size_t>(i)];
        if (kind == "arg" || kind == "history") {
            auto sp = shown.find(' ');
            if (sp != std::string::npos) shown = shown.substr(sp + 1);
        }
        const std::string vt = inkcell::text::truncate(shown, valW);
        surface.text({cx, y}, vt, selected ? theme::bright() : theme::text());
        cx += valW + 2;
        if (!kind.empty() && cx + 4 < area.right() - 2) {
            const std::string kt = "[" + kind + "]";
            const int kw = inkcell::text::display_width(kt);
            if (cx + kw < area.right() - 2) {
                surface.text({cx, y}, kt, selected ? theme::amber_soft() : theme::dim());
                cx += kw + 1;
            }
        }
        if (!desc.empty() && cx < area.right() - 4) {
            const int dw = area.right() - 1 - cx;
            surface.text({cx, y}, inkcell::text::truncate(desc, dw),
                         selected ? theme::text() : theme::italic_dim());
        }
    }
    if (start > 0) surface.text({area.right() - 2, area.y}, "↑", theme::dim());
    if (start + visible < n)
        surface.text({area.right() - 2, area.y + visible - 1}, "↓", theme::dim());
}

// Footer height is density/pane-driven (see chat_footer.hpp).
inline int chatFooterReserve(const ChatFooterModel* footer, int frameH, int promptH,
                             int menuH) {
    if (!footer) return 0;
    const int avail = std::max(1, frameH - promptH - menuH - 2);
    if (frameH < 12) return std::min(footerHeightFor(*footer, 5), std::max(1, frameH / 4));
    return footerHeightFor(*footer, avail);
}

}  // namespace leviathan::ui::chat

#include "src/ui/chat/chat_body_views.hpp"

namespace leviathan::ui::chat {

inline inkcell::Rect chatContentFrame(inkcell::Rect page) {
    const auto& prefs = ui::uiPrefShadow();
    const int px = std::max(0, std::min(4, prefs.chatPadX));
    const int py = std::max(0, std::min(3, prefs.chatPadY));
    return inkcell::Rect{page.x + px, page.y + py,
                         std::max(1, page.w - 2 * px),
                         std::max(1, page.h - 2 * py)};
}

inline void drawAgentDebugView(inkcell::Surface& surface, inkcell::Rect body,
                               const ChatSurfaceModel& m) {
    if (body.w <= 0 || body.h <= 0) return;
    surface.fill(body, " ", theme::panel_bg());
    const int x = body.x + 1;
    const int inner = std::max(8, body.w - 2);
    int y = body.y;
    std::vector<std::string> wrapped;
    for (const auto& line : m.agentDebugLines) {
        if (line.rfind("§", 0) == 0) {
            if (!wrapped.empty()) wrapped.push_back("");
            wrapped.push_back(line);
            continue;
        }
        auto w = inkcell::text::wrap_words(line, inner);
        if (w.empty()) wrapped.push_back(line.empty() ? "" : inkcell::text::truncate(line, inner));
        else
            for (const auto& l : w) wrapped.push_back(l);
    }
    if (wrapped.empty()) wrapped.push_back("(no agent loaded)");
    const int avail = std::max(1, static_cast<int>(body.h) - 2);
    const int maxScroll = std::max(0, static_cast<int>(wrapped.size()) - avail);
    int scroll = std::max(0, std::min(maxScroll, m.agentDebugScroll));
    if (m.agentDebugScrollWriteback) *m.agentDebugScrollWriteback = scroll;
    if (m.agentDebugMaxScrollWriteback) *m.agentDebugMaxScrollWriteback = maxScroll;
    // Header row with identity + position
    surface.fill({body.x, y, body.w, 1}, " ", theme::panel_3());
    std::string title = "AGENT DEBUG";
    if (!m.agentName.empty()) title += " · " + m.agentName;
    if (!m.scopeName.empty()) title += " / " + m.scopeName;
    title += "  [" + std::to_string(scroll + 1) + "–" +
             std::to_string(std::min(static_cast<int>(wrapped.size()), scroll + avail)) + "/" +
             std::to_string(wrapped.size()) + "]";
    surface.text({x, y++}, inkcell::text::truncate(title, inner), theme::cyan());
    const int first = y;
    for (int i = 0; i < avail && scroll + i < static_cast<int>(wrapped.size()); ++i) {
        const std::string& line = wrapped[static_cast<size_t>(scroll + i)];
        if (line.rfind("§", 0) == 0) {
            std::string h = line.substr(std::string("§ ").size());
            surface.text({x, y++}, inkcell::text::truncate(h, inner), theme::cyan());
        } else if (line.empty()) {
            ++y;
        } else {
            surface.text({x, y++}, line, theme::text());
        }
    }
    if (body.bottom() - 1 >= first && maxScroll > 0)
        surface.text({x, body.bottom() - 1},
                     inkcell::text::truncate(
                         "j/k · PgUp/PgDn scroll  [" + std::to_string(scroll) + "/" +
                             std::to_string(maxScroll) + "]",
                         inner),
                     theme::dim());
}

inline std::string altSnippet(const std::string& body, int maxW) {
    std::string s;
    s.reserve(static_cast<size_t>(std::max(0, maxW)));
    for (char c : body) {
        if (c == '\n' || c == '\r') {
            if (!s.empty()) break;
            continue;
        }
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
        s.push_back(c);
        if (static_cast<int>(s.size()) >= maxW) break;
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return inkcell::text::truncate(s, std::max(1, maxW));
}

inline std::string altKindLabel(const TimelineRow& r) {
    switch (r.kind) {
        case TimelineKind::User: return "YOU";
        case TimelineKind::Thought: return "thought";
        case TimelineKind::Action:
            return r.actionName.empty() ? (r.actionType.empty() ? std::string("action")
                                                                : r.actionType)
                                        : r.actionName;
        case TimelineKind::Result: return r.ok ? "result · ok" : "result · fail";
        case TimelineKind::Response:
        case TimelineKind::Final: return "response";
        case TimelineKind::Status: return r.title.empty() ? "status" : r.title;
        case TimelineKind::Error: return "error";
        case TimelineKind::Log: return r.title.empty() ? "log" : r.title;
        case TimelineKind::Stream: return "raw stream";
        case TimelineKind::Ledger: return "ledger";
    }
    return "block";
}

inline const char* altBlockFilterName(int f) {
    switch (f) {
        case 1: return "you";
        case 2: return "thought";
        case 3: return "action";
        case 4: return "result";
        case 5: return "reply";
        case 6: return "status";
        default: return "all";
    }
}

inline bool altRowMatchesFilter(const TimelineRow& r, int f) {
    switch (f) {
        case 1: return r.kind == TimelineKind::User;
        case 2: return r.kind == TimelineKind::Thought;
        case 3: return r.kind == TimelineKind::Action;
        case 4: return r.kind == TimelineKind::Result;
        case 5:
            return r.kind == TimelineKind::Response || r.kind == TimelineKind::Final;
        case 6:
            return r.kind == TimelineKind::Status || r.kind == TimelineKind::Error ||
                   r.kind == TimelineKind::Log || r.kind == TimelineKind::Ledger;
        default: return true;
    }
}

// Ambitious Alt chat view (Ctrl-O): Session Observatory — block timeline +
// rich selected-block inspector (always shows tool INPUT + OUTPUT) + live
// session telemetry/activity bars. Responsive: wide = three zones,
// medium = timeline + inspector with compact telemetry, narrow = inspector.
inline void drawAltChatView(inkcell::Surface& surface, inkcell::Rect body,
                            const ChatSurfaceModel& m, const ChatFooterModel* footer) {
    if (body.w <= 0 || body.h <= 0) return;
    const auto& panelBg = theme::panel_bg();
    surface.fill(body, " ", panelBg);
    // Outer accent hairline
    {
        std::string rule;
        rule.reserve(static_cast<size_t>(std::max(0, body.w)));
        for (int i = 0; i < body.w - 1; ++i) rule += "─";
        surface.text({body.x, body.y}, rule, theme::dim().with_bg(panelBg.bg));
    }

    std::vector<int> focusIdx;
    if (m.timelineRows)
        filterTimelineIdx(*m.timelineRows, m.showThoughts, m.showRaw, focusIdx);
    const int allBlocks = static_cast<int>(focusIdx.size());
    // Kind filter (f cycles): visible subset of focusIdx block positions.
    std::vector<int> visibleBlocks;
    visibleBlocks.reserve(focusIdx.size());
    for (int bi = 0; bi < allBlocks; ++bi) {
        if (!m.timelineRows) break;
        const auto& rr = (*m.timelineRows)[static_cast<size_t>(focusIdx[static_cast<size_t>(bi)])];
        if (altRowMatchesFilter(rr, m.altBlockFilter)) visibleBlocks.push_back(bi);
    }
    if (visibleBlocks.empty() && allBlocks > 0) {
        // No matching blocks in this filter: show all rather than a void.
        for (int bi = 0; bi < allBlocks; ++bi) visibleBlocks.push_back(bi);
    }
    const int totalBlocks = static_cast<int>(visibleBlocks.size());
    int selBlock = -1;
    if (totalBlocks > 0) {
        int pos = 0;
        for (int i = 0; i < totalBlocks; ++i)
            if (visibleBlocks[static_cast<size_t>(i)] == m.selectedRow) { pos = i; break; }
        selBlock = pos;
    }
    const TimelineRow* sel = nullptr;
    if (m.timelineRows && selBlock >= 0)
        sel = &(*m.timelineRows)[static_cast<size_t>(
            focusIdx[static_cast<size_t>(visibleBlocks[static_cast<size_t>(selBlock)])])];

    // Find linked input/output by action id (so a selected Result still shows
    // the tool INPUT that produced it, and an Action shows its result preview).
    const TimelineRow* actionRow = nullptr;
    const TimelineRow* resultRow = nullptr;
    if (sel && !sel->actionId.empty() && m.timelineRows) {
        for (size_t k = 0; k < focusIdx.size(); ++k) {
            const auto& r = (*m.timelineRows)[static_cast<size_t>(focusIdx[k])];
            if (r.actionId != sel->actionId) continue;
            if (r.kind == TimelineKind::Action && !actionRow) actionRow = &r;
            if (r.kind == TimelineKind::Result && !resultRow) resultRow = &r;
        }
    }
    if (sel && sel->kind == TimelineKind::Action) actionRow = sel;
    if (sel && sel->kind == TimelineKind::Result) resultRow = sel;

    const bool wide = body.w >= 94 && body.h >= 14;
    const bool medium = !wide && body.w >= 66 && body.h >= 11;
    inkcell::Rect left{}, insp{}, telem{};
    if (wide) {
        const int leftW = std::max(28, std::min(48, body.w * 36 / 100));
        const int rightW = body.w - leftW - 1;
        const int telemH = std::max(6, std::min(8, body.h / 3));
        left = {body.x, body.y + 1, leftW, body.h - 1};
        insp = {body.x + leftW + 1, body.y + 1, rightW, std::max(4, body.h - 1 - telemH)};
        telem = {body.x + leftW + 1, insp.bottom(), rightW, telemH};
    } else if (medium) {
        const int leftW = std::max(24, body.w * 38 / 100);
        const int rightW = body.w - leftW - 1;
        const int telemH = 4;
        left = {body.x, body.y + 1, leftW, body.h - 1};
        insp = {body.x + leftW + 1, body.y + 1, rightW, std::max(4, body.h - 1 - telemH)};
        telem = {body.x + leftW + 1, insp.bottom(), rightW, telemH};
    } else {
        const int telemH = body.h >= 10 ? 4 : 0;
        insp = {body.x, body.y + 1, body.w, std::max(3, body.h - 1 - telemH)};
        telem = {body.x, insp.bottom(), body.w, telemH};
    }

    auto panelFrame = [&](inkcell::Rect r, const char* title, inkcell::Style accent) {
        if (r.w <= 0 || r.h <= 0) return;
        surface.fill(r, " ", panelBg);
        surface.fill({r.x, r.y, r.w, 1}, " ", theme::panel_2());
        surface.text({r.x + 1, r.y}, inkcell::text::truncate(title, r.w - 2),
                     accent.with_bg(theme::panel_2().bg));
        if (r.w > 2)
            surface.put({r.x, r.y}, "▌", accent.with_bg(theme::panel_2().bg));
    };

    // ── Left: block timeline ───────────────────────────────────────────
    if (wide || medium) {
        if (left.w > 0) {
            panelFrame(left, "BLOCKS", theme::cyan());
            // column header
            int ly = left.y + 1;
            if (ly < left.bottom()) {
                std::string cnt = std::to_string(totalBlocks) + " blocks · " +
                                  (selBlock >= 0 ? std::to_string(selBlock + 1) + "/" +
                                                       std::to_string(totalBlocks)
                                                 : std::string("-"));
                if (m.altBlockFilter != 0)
                    cnt += std::string(" · filter ") + altBlockFilterName(m.altBlockFilter) +
                           " (" + std::to_string(totalBlocks) + "/" + std::to_string(allBlocks) + ")";
                surface.text({left.x + 2, ly}, inkcell::text::truncate(cnt, left.w - 3),
                             theme::dim().with_bg(panelBg.bg));
                ++ly;
            }
            const int rowH = 2;
            const int availRows = std::max(0, (left.bottom() - ly) / rowH);
            int startRow = 0;
            if (totalBlocks > availRows && selBlock >= 0)
                startRow = std::max(0, std::min(selBlock - availRows / 2,
                                                totalBlocks - availRows));
            for (int vi = 0; vi < availRows; ++vi) {
                int bi = startRow + vi;
                if (bi >= totalBlocks || !m.timelineRows) break;
                const auto& rw = (*m.timelineRows)[static_cast<size_t>(
                    focusIdx[static_cast<size_t>(visibleBlocks[static_cast<size_t>(bi)])])];
                const bool selected = bi == selBlock;
                auto kind = kindFromTimeline(rw.kind, rw.ok, rw.actionType, rw.actionName);
                auto rowBg = selected ? blockBackground(kind, true, m.nowMs, true)
                                      : theme::panel_bg().bg;
                if (!selected && (vi % 2) == 1)
                    rowBg = theme::panel_2().bg;
                const int ry = ly + vi * rowH;
                if (ry + 1 >= left.bottom()) break;
                surface.fill({left.x, ry, left.w, rowH}, " ",
                             inkcell::Style::normal().with_bg(rowBg));
                if (selected)
                    surface.text({left.x, ry}, "▌", theme::cyan().with_bg(rowBg));
                else
                    surface.text({left.x, ry},
                                 blockRailGlyph(kind, true, false),
                                 blockRailStyle(kind, true, false, m.nowMs).with_bg(rowBg));
                // header line
                auto headSt = blockStyle(kind, true, selected, m.nowMs);
                headSt.bg = rowBg;
                std::string head = std::string(kindGlyph(rw.kind, rw.ok)) + " " +
                                   altKindLabel(rw);
                if (rw.kind == TimelineKind::Action && !rw.actionId.empty())
                    head += "  #" + rw.actionId;
                if (rw.kind == TimelineKind::Result && !rw.actionId.empty())
                    head += "  #" + rw.actionId;
                if (rw.partial) head += rw.kind == TimelineKind::Result ? "  · live" : "  · stream";
                if (!rw.actionMode.empty() && rw.kind == TimelineKind::Action)
                    head += "  " + rw.actionMode;
                if (rw.collapsed) head += "  ▸";
                int headW = std::max(1, left.w - 3);
                surface.text({left.x + 2, ry},
                             inkcell::text::truncate(head, headW), headSt);
                // snippet line
                std::string snipSource = rw.body.empty() ? rw.title : rw.body;
                if (rw.kind == TimelineKind::Action && !rw.body.empty()) {
                    // Show a compact one-line argument preview (real input hint).
                    std::string flat = formatActionBodyForChat(rw.body, BodyRenderMode::PrettyYaml, true);
                    std::string one;
                    for (char c : flat) {
                        if (c == '\n' || c == '\r') { if (!one.empty()) one += " · "; continue; }
                        if (c == ' ' && !one.empty() && one.back() == ' ') continue;
                        one.push_back(c);
                        if (one.size() > 100) break;
                    }
                    snipSource = one;
                } else if (rw.kind == TimelineKind::User || rw.kind == TimelineKind::Response ||
                           rw.kind == TimelineKind::Final || rw.kind == TimelineKind::Thought) {
                    snipSource = rw.body.empty() ? rw.title : rw.body;
                } else if (rw.kind == TimelineKind::Result) {
                    snipSource = rw.actionMeta.empty() ? rw.body : rw.actionMeta + " · " + rw.body;
                }
                if (rw.collapsed) snipSource = "collapsed · z to expand";
                std::string snip = altSnippet(snipSource, std::max(4, left.w - 4));
                surface.text({left.x + 2, ry + 1},
                             inkcell::text::truncate(snip, std::max(1, left.w - 3)),
                             (selected ? theme::text() : theme::dim()).with_bg(rowBg));
            }
            if (selBlock >= 0 && totalBlocks > 0) {
                // vertical position indicator
                int barH = left.h - 3;
                if (barH > 2) {
                    int pos = static_cast<int>((static_cast<long long>(selBlock) * (barH - 1)) /
                                               std::max(1, totalBlocks - 1));
                    for (int i = 0; i < barH; ++i)
                        surface.put({left.right() - 1, left.y + 2 + i},
                                    i == pos ? "█" : "┆",
                                    (i == pos ? theme::cyan() : theme::dim()).with_bg(panelBg.bg));
                }
            }
        }
    }

    // ── Right top: selected block inspector (scrollable) ──────────────
    if (insp.w > 0) {
        panelFrame(insp, "INSPECTOR", theme::cyan());
        const int ix = insp.x + 2;
        const int iw = std::max(8, insp.w - 3);
        int iy = insp.y + 1;
        auto line = [&](const std::string& s, inkcell::Style st) {
            if (iy >= insp.bottom()) return;
            surface.text({ix, iy++}, inkcell::text::truncate(s, iw), st.with_bg(panelBg.bg));
        };
        if (!sel) {
            line("no block selected", theme::italic_dim());
            line("j/k select a block · Enter open reader", theme::dim());
            line("Ctrl-O cycles views", theme::dim());
        } else {
            const auto selKind = kindFromTimeline(sel->kind, sel->ok, sel->actionType, sel->actionName);
            std::string head = std::string(kindGlyph(sel->kind, sel->ok)) + "  " +
                               timelineKindName(sel->kind);
            if (!sel->actionName.empty()) head += " · " + sel->actionName;
            if (!sel->actionId.empty()) head += "  #" + sel->actionId;
            if (sel->kind == TimelineKind::Result || sel->kind == TimelineKind::Action)
                head += sel->ok ? "  ·  ok" : "  ·  fail";
            if (sel->partial) head += sel->kind == TimelineKind::Result ? "  ·  live" : "  ·  streaming";
            if (sel->collapsed) head += "  ·  collapsed";
            line(head, blockStyle(selKind, true, true, m.nowMs));
            {
                std::string meta;
                auto addm = [&](const std::string& v) {
                    if (!v.empty()) meta += (meta.empty() ? "" : "  ·  ") + v;
                };
                if (!sel->actionType.empty()) addm(sel->actionType);
                if (!sel->actionMode.empty()) addm(sel->actionMode);
                if (!sel->actionMeta.empty()) addm(sel->actionMeta);
                if (!sel->body.empty()) addm(std::to_string(sel->body.size()) + "B");
                if (!meta.empty()) line(meta, theme::dim());
            }
            // Build body content lines (scrollable window inside fixed header/hint).
            struct InspLine { std::string text; inkcell::Style st; };
            std::vector<InspLine> content;
            const int kMaxInspLines = 800;
            auto pushRule = [&](const char* label, inkcell::Style accent) {
                if (static_cast<int>(content.size()) >= kMaxInspLines) return;
                std::string l = std::string("─ ") + label + " ";
                int lw = static_cast<int>(inkcell::text::display_width(l));
                std::string rest;
                for (int i = 0; i < std::max(0, iw - lw); ++i) rest += "─";
                content.push_back({l + rest, accent.with_bg(panelBg.bg)});
            };
            auto kvStyle = [&](const std::string& raw) -> inkcell::Style {
                const bool keyish = raw.find(':') != std::string::npos &&
                                    raw.find_first_not_of(" \t") != std::string::npos &&
                                    raw[raw.find_first_not_of(" \t")] != '-' &&
                                    raw[raw.find_first_not_of(" \t")] != '#';
                return keyish ? theme::cyan().with_bg(panelBg.bg)
                              : theme::text().with_bg(panelBg.bg);
            };
            auto pushBody = [&](const std::string& text, bool keyValue,
                                inkcell::Style fallbackSt) {
                const std::string src =
                    text.empty() ? std::string("(empty)") : text.substr(0, 32768);
                for (const auto& raw : wrapWordsLossless(src, iw)) {
                    if (static_cast<int>(content.size()) >= kMaxInspLines) {
                        content.push_back({"… truncated (Enter reader for full block)",
                                           theme::dim().with_bg(panelBg.bg)});
                        return;
                    }
                    content.push_back({inkcell::text::truncate(raw, iw),
                                       keyValue ? kvStyle(raw) : fallbackSt});
                }
            };
            const bool isAction = sel->kind == TimelineKind::Action;
            const bool isResult = sel->kind == TimelineKind::Result;
            if (isAction || isResult) {
                // INPUT — always shown for Action or selected Result (linked).
                pushRule("INPUT", theme::cyan());
                const TimelineRow* inRow = isAction ? sel : actionRow;
                if (inRow && (!inRow->body.empty() || !inRow->title.empty())) {
                    std::string formatted =
                        formatActionBodyForChat(inRow->body.empty() ? inRow->title : inRow->body,
                                                BodyRenderMode::PrettyYaml, true);
                    pushBody(formatted, true, theme::text().with_bg(panelBg.bg));
                } else if (isAction) {
                    pushBody("(empty input)", false, theme::italic_dim().with_bg(panelBg.bg));
                } else {
                    pushBody("(no matching action found)", false,
                             theme::italic_dim().with_bg(panelBg.bg));
                }
                if (sel->partial && isAction)
                    content.push_back({"· input still streaming…",
                                       theme::amber().with_bg(panelBg.bg)});
                // OUTPUT
                pushRule("OUTPUT", theme::amber());
                const TimelineRow* outRow = isResult ? sel : resultRow;
                if (outRow) {
                    std::string formatted = outRow->body;
                    if (outRow->partial)
                        formatted = formatActionBodyForChat(outRow->body, BodyRenderMode::PrettyJson, true);
                    else if (!outRow->body.empty())
                        formatted = formatStoredResultBody(outRow->body, BodyRenderMode::PrettyJson, true);
                    pushBody(formatted, false, theme::text().with_bg(panelBg.bg));
                    if (outRow->partial)
                        content.push_back({"· output live…",
                                           theme::cyan().with_bg(panelBg.bg)});
                } else if (isAction) {
                    pushBody(sel->partial ? "· still streaming — no result yet"
                                          : "· pending / no result yet",
                             false, theme::amber().with_bg(panelBg.bg));
                } else {
                    pushBody("(no output)", false, theme::italic_dim().with_bg(panelBg.bg));
                }
            } else {
                const char* sec = sel->kind == TimelineKind::User ? "PROMPT"
                                  : sel->kind == TimelineKind::Thought ? "THOUGHT"
                                  : sel->kind == TimelineKind::Response ||
                                            sel->kind == TimelineKind::Final
                                        ? "RESPONSE"
                                        : "DETAIL";
                pushRule(sec, theme::cyan());
                pushBody(sel->body.empty() ? sel->title : sel->body, false,
                         theme::text().with_bg(panelBg.bg));
            }
            // Render scrollable content window.
            const int hintY = insp.bottom() - 1;
            const int avail = std::max(1, hintY - iy);
            const int maxScroll = std::max(0, static_cast<int>(content.size()) - avail);
            int scroll = std::max(0, std::min(maxScroll, m.altInspectorScroll));
            if (m.altInspectorScrollWriteback) *m.altInspectorScrollWriteback = scroll;
            if (m.altInspectorMaxScrollWriteback) *m.altInspectorMaxScrollWriteback = maxScroll;
            for (int r = 0; r < avail && scroll + r < static_cast<int>(content.size()); ++r) {
                const auto& ln = content[static_cast<size_t>(scroll + r)];
                surface.text({ix, iy + r}, ln.text, ln.st);
            }
            if (hintY >= iy) {
                std::string hint = "Enter read · y yank · p pipe · a ask · z collapse · F fork · f filter";
                if (maxScroll > 0)
                    hint += " · PgUp/PgDn scroll [" + std::to_string(scroll) + "/" +
                            std::to_string(maxScroll) + "]";
                surface.text({ix, hintY}, inkcell::text::truncate(hint, iw),
                             theme::dim().with_bg(panelBg.bg));
            }
        }
    }

    // ── Right bottom: telemetry ─────────────────────────────────────────
    if (telem.w > 0 && telem.h > 0) {
        panelFrame(telem, "SESSION TELEMETRY", theme::violet_soft());
        const int tx = telem.x + 2;
        const int tw = std::max(8, telem.w - 3);
        int ty = telem.y + 1;
        auto putLine = [&](const std::string& s, inkcell::Style st) {
            if (ty >= telem.bottom()) return;
            surface.text({tx, ty++}, inkcell::text::truncate(s, tw), st.with_bg(panelBg.bg));
        };
        // Context gauge
        int ctxMax = footer ? footer->ctxMaxTokens : 128000;
        int ctxUsed = footer ? footer->ctxUsedTokens : std::max(0, m.tokenBytes / 3);
        if (ctxMax <= 0) ctxMax = 128000;
        float pct = std::max(0.f, std::min(1.f, static_cast<float>(ctxUsed) / static_cast<float>(ctxMax)));
        auto ctxSt = pct >= 0.85f ? theme::red() : pct >= 0.6f ? theme::amber() : theme::cyan();
        if (ty < telem.bottom()) {
            std::string left = "ctx ";
            surface.text({tx, ty}, left, theme::dim().with_bg(panelBg.bg));
            auto val = fmtCompactBytes(ctxUsed) + "/" + fmtCompactBytes(ctxMax) + " " +
                       std::to_string(static_cast<int>(pct * 100.f)) + "%";
            surface.text({tx + 4, ty}, val, ctxSt.with_bg(panelBg.bg));
            int vw = static_cast<int>(inkcell::text::display_width(val));
            int barW = std::max(0, tw - 5 - vw);
            int x0 = tx + 5 + vw;
            int fillN = static_cast<int>(pct * static_cast<float>(barW));
            for (int i = 0; i < barW; ++i)
                surface.put({x0 + i, ty}, i < fillN ? "█" : "░",
                            (i < fillN ? ctxSt : theme::dim()).with_bg(panelBg.bg));
            ++ty;
        }
        std::string stats;
        auto addStat = [&](const std::string& v) {
            if (!stats.empty()) stats += "  ·  ";
            stats += v;
        };
        if (m.running) addStat("● live");
        else if (m.failed) addStat("✖ failed");
        else addStat("○ ready");
        if (footer) {
            if (footer->iterMax > 0)
                addStat("iter " + std::to_string(footer->iterCurrent) + "/" +
                        std::to_string(footer->iterMax));
            if (footer->costUsd > 0) addStat("$" + std::to_string(footer->costUsd).substr(0, 5));
        }
        addStat(std::to_string(m.tokenBytes) + "B stream");
        addStat("actions " + std::to_string(m.actionCount));
        addStat("results " + std::to_string(m.resultCount));
        if (m.pendingOps > 0) addStat("pending " + std::to_string(m.pendingOps));
        putLine(stats, m.running ? theme::green().with_bg(panelBg.bg)
                                 : m.failed ? theme::red().with_bg(panelBg.bg)
                                            : theme::text().with_bg(panelBg.bg));
        // Activity bars by tool/name from timeline rows.
        if (m.timelineRows && ty < telem.bottom()) {
            std::vector<std::pair<std::string, int>> counts;
            int thoughts = 0, actions = 0, results = 0, replies = 0;
            for (const auto& r : *m.timelineRows) {
                if (r.kind == TimelineKind::Thought) ++thoughts;
                else if (r.kind == TimelineKind::Action) {
                    ++actions;
                    std::string n = r.actionName.empty() ? "action" : r.actionName;
                    bool found = false;
                    for (auto& [k, c] : counts)
                        if (k == n) { ++c; found = true; break; }
                    if (!found) counts.push_back({n, 1});
                } else if (r.kind == TimelineKind::Result) ++results;
                else if (r.kind == TimelineKind::Response || r.kind == TimelineKind::Final) ++replies;
            }
            std::sort(counts.begin(), counts.end(),
                      [](const auto& a, const auto& b) { return a.second > b.second; });
            int rowBudget = std::max(1, telem.bottom() - ty - 1);
            if (counts.empty() || rowBudget < 1) {
                putLine("activity: thought " + std::to_string(thoughts) + " · action " +
                            std::to_string(actions) + " · result " + std::to_string(results) +
                            " · reply " + std::to_string(replies),
                        theme::dim().with_bg(panelBg.bg));
            } else {
                putLine("tool activity  (thought " + std::to_string(thoughts) + " · reply " +
                            std::to_string(replies) + ")",
                        theme::dim().with_bg(panelBg.bg));
                int maxCount = std::max(1, counts[0].second);
                int shown = 0;
                for (const auto& [name, c] : counts) {
                    if (shown >= rowBudget - 1 || ty >= telem.bottom()) break;
                    std::string label = inkcell::text::truncate(name, 12);
                    surface.text({tx, ty}, label, theme::text().with_bg(panelBg.bg));
                    std::string num = std::to_string(c);
                    int lw = static_cast<int>(inkcell::text::display_width(label));
                    surface.text({tx + 13, ty}, num, theme::dim().with_bg(panelBg.bg));
                    int barW = std::max(4, tw - 17);
                    int fill = std::max(1, c * barW / maxCount);
                    for (int i = 0; i < barW; ++i)
                        surface.put({tx + 15 + i, ty}, i < fill ? "█" : "░",
                                    (i < fill ? theme::cyan() : theme::dim()).with_bg(panelBg.bg));
                    ++ty;
                    ++shown;
                }
            }
        }
    }

    // panel dividers
    if (wide || medium) {
        for (int y = body.y + 1; y < body.bottom(); ++y)
            surface.put({insp.x - 1, y}, "│", theme::dim().with_bg(panelBg.bg));
        // (telemetry header already owns its separator row)
    }
}

inline void drawChatSurface(inkcell::Surface& surface, inkcell::Rect frame, const ChatSurfaceModel& m,
                            const ChatFooterModel* footer = nullptr) {
    if (m.fieldEnabled)
        gfx::drawFieldBg(surface, surface.bounds(), m.fieldVariant, m.fieldSeconds);
    else
        surface.clear(theme::base_bg());
    // Translucent UI over the field: with compositing on, every later
    // fill/text/prompt write blends with the half-block underlay (veils for
    // panel fills, field-tinted bg for glyphs) instead of painting opaque
    // blocks — the field stays visible on the sides and behind panels.
    // RAII guard survives every early return below.
    auto compGuard = surface.scoped_compositing(m.fieldEnabled, gfx::fieldOverlayAlpha8());
    if (frame.w <= 0 || frame.h <= 0) return;
    // Layout (bottom-up): footer(5) · prompt · menu · transcript.
    const int promptH = std::max(3, promptBoxHeight(m, frame.w));
    int menuH = completionMenuHeight(m, frame.w);
    const int footerH = chatFooterReserve(footer, frame.h, promptH, menuH);
    const int footerY = frame.bottom() - footerH;
    // Pi-editor layout: prompt box (rules embedded), completion menu BELOW
    // its bottom rule, then the footer instrument.
    int menuY = footerY - menuH;
    int promptY = menuY - promptH;
    if (!footer || footerH <= 0) {
        promptY = footerY - promptH;
        menuY = promptY - menuH;
    }
    const int legacyStatusH = footer ? 0 : 1;
    const int statusY = promptY - legacyStatusH;
    const int bodyBottom = (footer && footerH > 0) ? promptY : std::min(menuY, statusY);
    inkcell::Rect body{frame.x, frame.y, frame.w, std::max(1, bodyBottom - frame.y)};
    if (m.bodyMode == 3) {
        drawAgentDebugView(surface, body, m);
    } else if (m.bodyMode == 2) {
        drawAltChatView(surface, body, m, footer);
    } else if (m.bodyMode == 1) {
        drawTranscriptCompact(surface, body, m);
    } else {
        drawTranscript(surface, body, m);
    }
    if (menuH > 0)
        drawCompletionMenu(surface, {frame.x, menuY, frame.w, menuH}, m);
    if (!footer)
        drawStatusLine(surface, {frame.x, statusY, frame.w, 1}, m);
    drawPromptBox(surface, {frame.x, promptY, frame.w, promptH}, m, footer);
    if (footer && footerH > 0)
        drawChatFooter(surface, {frame.x, footerY, frame.w, footerH}, *footer);
}

}  // namespace leviathan::ui::chat
