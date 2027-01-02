#pragma once
// Semantic chat block classification and palette.
// Each kind has a distinct hue family: rail + header + body + wash.
// Not a gray stack with one accent.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::chat {

enum class ChatBlockKind {
    None,
    User,
    Assistant,
    Agent,
    ToolRead,
    ToolExec,
    ToolWrite,
    ToolAsk,
    ToolOther,
    ResultOk,
    ResultError,
    Error,
    Thought,
    Raw,
    Notice,
    Fold,  // a finished turn in one line (turn_folds.hpp)
};

// Per-kind chroma. Graphite keeps readable mid tones; neon punches.
struct KindPalette {
    inkcell::Color railG, railN;       // left gutter
    inkcell::Color headG, headN;       // header fg
    inkcell::Color bodyG, bodyN;       // body fg
    inkcell::Color washG, washN;       // row bg
    inkcell::Color washHiG, washHiN;   // selected / header wash lift
};

// Calm: colour is for who speaks and for what went wrong; calls keep it in their
// rail alone. Full: every kind in its own colour, name, text and ground.
inline bool& calmBlocks() { static bool on = true; return on; }  // as UiPrefState
inline bool keepsColour(ChatBlockKind k) {
    return k == ChatBlockKind::User || k == ChatBlockKind::Assistant || k == ChatBlockKind::ResultError ||
           k == ChatBlockKind::Error || k == ChatBlockKind::ToolAsk;
}

inline KindPalette fullPalette(ChatBlockKind kind) {
    using C = inkcell::Color;
    switch (kind) {
        case ChatBlockKind::Fold:
            return {C::rgb(84, 88, 98), C::rgb(70, 90, 120), C::rgb(140, 145, 156), C::rgb(130, 150, 185),
                    C::rgb(140, 145, 156), C::rgb(130, 150, 185), C::rgb(22, 24, 28), C::rgb(10, 16, 26),
                    C::rgb(32, 35, 41), C::rgb(16, 26, 40)};
        case ChatBlockKind::User:
            // Mint — operator voice
            return {C::rgb(72, 168, 132), C::rgb(64, 230, 170),
                    C::rgb(150, 220, 180), C::rgb(120, 255, 190),
                    C::rgb(168, 198, 178), C::rgb(150, 220, 185),
                    C::rgb(18, 32, 26), C::rgb(6, 28, 22),
                    C::rgb(28, 48, 38), C::rgb(10, 42, 34)};
        case ChatBlockKind::Assistant:
            // Ice cyan — main agent prose
            return {C::rgb(78, 168, 198), C::rgb(70, 220, 255),
                    C::rgb(150, 210, 230), C::rgb(130, 240, 255),
                    C::rgb(175, 200, 215), C::rgb(165, 220, 240),
                    C::rgb(16, 26, 36), C::rgb(5, 18, 34),
                    C::rgb(24, 40, 54), C::rgb(8, 30, 52)};
        case ChatBlockKind::Agent:
            // Violet — child / sub-agent well
            return {C::rgb(168, 120, 210), C::rgb(210, 120, 255),
                    C::rgb(200, 165, 230), C::rgb(230, 160, 255),
                    C::rgb(185, 165, 205), C::rgb(200, 170, 230),
                    C::rgb(30, 22, 40), C::rgb(28, 10, 48),
                    C::rgb(44, 32, 58), C::rgb(42, 16, 68)};
        case ChatBlockKind::ToolRead:
            // Steel blue — read/list/grep
            return {C::rgb(88, 148, 188), C::rgb(80, 190, 255),
                    C::rgb(140, 190, 220), C::rgb(120, 210, 255),
                    C::rgb(150, 175, 195), C::rgb(140, 185, 220),
                    C::rgb(16, 28, 38), C::rgb(4, 22, 40),
                    C::rgb(24, 42, 56), C::rgb(8, 34, 58)};
        case ChatBlockKind::ToolExec:
            // Amber — exec/shell/sleep
            return {C::rgb(210, 150, 70), C::rgb(255, 175, 60),
                    C::rgb(230, 185, 110), C::rgb(255, 200, 100),
                    C::rgb(195, 170, 130), C::rgb(220, 180, 110),
                    C::rgb(36, 28, 16), C::rgb(42, 24, 4),
                    C::rgb(52, 40, 22), C::rgb(58, 34, 8)};
        case ChatBlockKind::ToolWrite:
            // Coral — write/mutate
            return {C::rgb(210, 110, 100), C::rgb(255, 110, 120),
                    C::rgb(230, 150, 140), C::rgb(255, 145, 150),
                    C::rgb(200, 155, 150), C::rgb(220, 155, 160),
                    C::rgb(38, 22, 22), C::rgb(44, 10, 16),
                    C::rgb(54, 32, 32), C::rgb(62, 16, 24)};
        case ChatBlockKind::ToolAsk:
            // Magenta — ask_tool
            return {C::rgb(190, 110, 185), C::rgb(240, 120, 230),
                    C::rgb(220, 160, 210), C::rgb(250, 150, 240),
                    C::rgb(190, 160, 185), C::rgb(215, 160, 210),
                    C::rgb(34, 22, 36), C::rgb(36, 8, 42),
                    C::rgb(48, 32, 52), C::rgb(52, 14, 60)};
        case ChatBlockKind::ToolOther:
            // Gold — other tools
            return {C::rgb(190, 170, 80), C::rgb(230, 210, 70),
                    C::rgb(215, 200, 120), C::rgb(245, 230, 100),
                    C::rgb(185, 175, 130), C::rgb(210, 200, 120),
                    C::rgb(32, 30, 18), C::rgb(34, 30, 6),
                    C::rgb(46, 44, 26), C::rgb(48, 42, 10)};
        case ChatBlockKind::ResultOk:
            // Green seal
            return {C::rgb(90, 175, 120), C::rgb(80, 230, 140),
                    C::rgb(140, 205, 160), C::rgb(120, 245, 170),
                    C::rgb(155, 185, 165), C::rgb(145, 205, 170),
                    C::rgb(16, 32, 22), C::rgb(4, 32, 16),
                    C::rgb(24, 46, 32), C::rgb(8, 48, 26)};
        case ChatBlockKind::ResultError:
        case ChatBlockKind::Error:
            // Red alarm
            return {C::rgb(220, 90, 95), C::rgb(255, 90, 110),
                    C::rgb(235, 140, 145), C::rgb(255, 140, 150),
                    C::rgb(205, 155, 155), C::rgb(230, 155, 160),
                    C::rgb(40, 18, 20), C::rgb(48, 6, 14),
                    C::rgb(56, 26, 28), C::rgb(66, 10, 20)};
        case ChatBlockKind::Thought:
            // Soft slate-violet — internal, never competes with reply
            return {C::rgb(100, 105, 140), C::rgb(110, 120, 180),
                    C::rgb(145, 148, 175), C::rgb(150, 155, 200),
                    C::rgb(125, 128, 150), C::rgb(130, 135, 175),
                    C::rgb(20, 20, 28), C::rgb(10, 12, 24),
                    C::rgb(28, 28, 40), C::rgb(16, 18, 36)};
        case ChatBlockKind::Raw:
            // Dim steel
            return {C::rgb(90, 100, 115), C::rgb(80, 100, 140),
                    C::rgb(130, 140, 155), C::rgb(120, 140, 180),
                    C::rgb(115, 120, 135), C::rgb(110, 125, 160),
                    C::rgb(14, 16, 20), C::rgb(4, 8, 16),
                    C::rgb(22, 24, 30), C::rgb(8, 14, 26)};
        case ChatBlockKind::Notice:
            // Warm gray / status
            return {C::rgb(150, 140, 100), C::rgb(180, 160, 90),
                    C::rgb(185, 175, 140), C::rgb(210, 190, 120),
                    C::rgb(160, 155, 135), C::rgb(175, 165, 130),
                    C::rgb(26, 24, 20), C::rgb(18, 16, 10),
                    C::rgb(36, 34, 28), C::rgb(28, 24, 14)};
        case ChatBlockKind::None:
        default:
            return {C::rgb(70, 70, 78), C::rgb(50, 60, 80),
                    C::rgb(210, 210, 216), C::rgb(215, 222, 234),
                    C::rgb(180, 180, 188), C::rgb(185, 195, 210),
                    C::rgb(20, 20, 23), C::rgb(8, 11, 18),
                    C::rgb(28, 28, 34), C::rgb(14, 20, 32)};
    }
}

inline std::string stripSelectionMarker(const std::string& line) {
    size_t first = line.find_first_not_of(' ');
    std::string value = first == std::string::npos ? std::string() : line.substr(first);
    const std::string selected = "› ";
    const std::string picked = "▌ ";
    if (value.rfind(selected, 0) == 0) value.erase(0, selected.size());
    else if (value.rfind(picked, 0) == 0) value.erase(0, picked.size());
    return value;
}

// Classify a semantic chat block header. `agentName` is the real assistant
// display name (replaces the LEVIATHAN sentinel) — Assistant kind matches it
// first, then falls back to "LEVIATHAN" for standalone tests that never wire it.
inline std::string chatHeaderFirstToken(const std::string& value) {
    size_t a = 0;
    while (a < value.size() && (value[a] == ' ' || value[a] == '\t')) ++a;
    size_t b = a;
    while (b < value.size() && value[b] != ' ' && value[b] != '\t') ++b;
    return value.substr(a, b - a);
}

inline bool isChatToolToken(const std::string& s) {
    static const char* kTools[] = {
        "exec", "exec_output", "exec_kill", "exec_sessions", "read", "fs_read",
        "write", "fs_write", "apply_patch", "grep", "list", "tree", "json",
        "squeezer", "artifact", "ask_tool", "web_fetch", "sleep", "term",
        "context_peek", "context_pin", "context_unpin", "context_status",
        "context_compact", "context_yank", "context_analyze", "plan_todo",
        "session_bundle", "diagram_render"};
    for (const char* t : kTools)
        if (s == t) return true;
    return false;
}

inline bool looksLikeChatActionHeader(const std::string& value) {
    if (value.find("  #") != std::string::npos) return true;
    if (value.find("  sync") != std::string::npos || value.find("  async") != std::string::npos ||
        value.find("  fire_and_forget") != std::string::npos)
        return true;
    return isChatToolToken(chatHeaderFirstToken(value));
}

inline ChatBlockKind classifyChatBlock(const std::string& header,
                                       const std::string& agentName = {}) {
    std::string value = stripSelectionMarker(header);
    if (value.rfind("YOU", 0) == 0) return ChatBlockKind::User;
    if (value.rfind("PARENT", 0) == 0) return ChatBlockKind::User;
    if (!agentName.empty() && value.rfind(agentName, 0) == 0) return ChatBlockKind::Assistant;
    if (value.rfind("LEVIATHAN", 0) == 0) return ChatBlockKind::Assistant;
    if (value.rfind("┌ ", 0) == 0 || value.rfind("│", 0) == 0 || value.rfind("└ ", 0) == 0)
        return ChatBlockKind::Agent;
    if (value.rfind("✓", 0) == 0) return ChatBlockKind::ResultOk;
    if (value.rfind("✗", 0) == 0) return ChatBlockKind::ResultError;
    if (value.rfind("…", 0) == 0 || value.rfind("THOUGHT", 0) == 0) return ChatBlockKind::Thought;
    if (value.rfind("▸", 0) == 0) return ChatBlockKind::Fold;
    if (value.rfind("~", 0) == 0 || value.rfind("RAW", 0) == 0) return ChatBlockKind::Raw;
    if (value.rfind("⚠", 0) == 0 || value.rfind("⏱", 0) == 0 || value.rfind("⏹", 0) == 0 ||
        value.rfind("↺", 0) == 0 || value.rfind("▣", 0) == 0 || value.rfind("⟹", 0) == 0 ||
        value.rfind("·", 0) == 0 || value.rfind("≡", 0) == 0 || value.rfind("NOTICE", 0) == 0)
        return ChatBlockKind::Notice;
    if (value.rfind("AGENT", 0) == 0) return ChatBlockKind::Agent;
    std::string tok = chatHeaderFirstToken(value);
    if (isChatToolToken(tok)) {
        if (tok == "fs_read" || tok == "read" || tok == "grep" || tok == "list" ||
            tok == "json" || tok == "web_fetch" || tok == "tree" || tok == "squeezer" ||
            tok == "context_peek" || tok == "context_unpin" || tok == "context_status" ||
            tok == "context_compact" || tok == "context_yank" || tok == "context_analyze" ||
            tok == "plan_todo" || tok == "session_bundle" || tok == "context_pin")
            return ChatBlockKind::ToolRead;
        if (tok == "exec" || tok == "exec_output" || tok == "exec_kill" || tok == "exec_sessions" ||
            tok == "sleep" || tok == "term")
            return ChatBlockKind::ToolExec;
        if (tok == "fs_write" || tok == "write" || tok == "apply_patch" || tok == "artifact" ||
            tok == "diagram_render")
            return ChatBlockKind::ToolWrite;
        if (tok == "ask_tool") return ChatBlockKind::ToolAsk;
        return ChatBlockKind::ToolOther;
    }
    if (looksLikeChatActionHeader(value)) return ChatBlockKind::Agent;
    if (!value.empty() && value[0] != ' ')
        return ChatBlockKind::Notice;
    return ChatBlockKind::None;
}

inline KindPalette kindPalette(ChatBlockKind kind) {
    KindPalette p = fullPalette(kind);
    if (!calmBlocks() || keepsColour(kind)) return p;
    auto quiet = [](inkcell::Color& c, float keep) {
        const float grey = .3f * static_cast<float>(c.r) + .59f * static_cast<float>(c.g) + .11f * static_cast<float>(c.b);
        auto to = [&](uint8_t v) { return static_cast<uint8_t>(std::lround(grey + (static_cast<float>(v) - grey) * keep)); };
        c = inkcell::Color::rgb(to(c.r), to(c.g), to(c.b));
    };
    for (auto* c : {&p.headG, &p.headN, &p.bodyG, &p.bodyN}) quiet(*c, .18f);
    for (auto* c : {&p.washG, &p.washN, &p.washHiG, &p.washHiN}) quiet(*c, .1f);
    return p;
}

inline inkcell::Color blockBackground(ChatBlockKind kind, bool selected = false,
                                      uint64_t nowMs = 0, bool header = false) {
    auto p = kindPalette(kind);
    auto wash = theme::color(p.washG, p.washN);
    if (header) {
        auto hi = theme::color(p.washHiG, p.washHiN);
        // Blend header wash slightly brighter than body.
        wash = inkcell::Color::rgb(
            std::min(255, (wash.r * 2 + hi.r) / 3),
            std::min(255, (wash.g * 2 + hi.g) / 3),
            std::min(255, (wash.b * 2 + hi.b) / 3));
    }
    if (selected) {
        // Static lift only — no sin-breath flash (was seizure chrome).
        (void)nowMs;
        const int lift = 22;
        wash = inkcell::Color::rgb(std::min(255, wash.r + lift),
                                   std::min(255, wash.g + lift + 2),
                                   std::min(255, wash.b + lift + 4));
    }
    const auto page = theme::panel_bg().bg;
    if (kind == ChatBlockKind::None) return page;
    // The answer is the page: no slab. Everything else is a tint of it, strong
    // enough to group a card's rows and weak enough to read past.
    auto soften = [&](uint8_t v, uint8_t base, float t) {
        return static_cast<uint8_t>(std::lround(base + (static_cast<float>(v) - base) * t));
    };
    const bool quiet = calmBlocks() && !keepsColour(kind);
    const float t = selected ? .8f : kind == ChatBlockKind::Assistant || kind == ChatBlockKind::Fold || (quiet && !header) ? 0.f
                    : quiet ? .45f : header ? .7f : .45f;
    return inkcell::Color::rgb(soften(wash.r, page.r, t), soften(wash.g, page.g, t), soften(wash.b, page.b, t));
}

// Kind-colored gutter. Headers get full rail; body gets a quieter tick.
inline inkcell::Style blockRailStyle(ChatBlockKind kind, bool header, bool selected = false,
                                     uint64_t nowMs = 0) {
    auto p = kindPalette(kind);
    auto bg = blockBackground(kind, selected, nowMs, header);
    auto st = inkcell::Style::normal().with_bg(bg);
    st.fg = theme::color(p.railG, p.railN);
    if (header || selected) st.bold = true;
    if (!header && !selected) st.dim = true;
    (void)nowMs;
    // Selected = bold rail, never blinking dim.
    return st;
}

inline const char* blockRailGlyph(ChatBlockKind kind, bool header, bool selected) {
    if (selected) return "▌";
    if (header) {
        switch (kind) {
            case ChatBlockKind::User: return "▌";
            case ChatBlockKind::Thought: return "┊";
            case ChatBlockKind::ResultOk: return "▌";
            case ChatBlockKind::ResultError:
            case ChatBlockKind::Error: return "▌";
            case ChatBlockKind::Agent: return "┃";
            default: return "▎";
        }
    }
    // Body continuum — soft kind tick, not empty gutter
    switch (kind) {
        case ChatBlockKind::Thought: return " ";
        case ChatBlockKind::Raw: return " ";
        case ChatBlockKind::None: return " ";
        default: return "│";
    }
}

inline inkcell::Style blockStyle(ChatBlockKind kind, bool header, bool selected = false,
                                 uint64_t nowMs = 0) {
    auto p = kindPalette(kind);
    auto style = inkcell::Style::normal().with_bg(blockBackground(kind, selected, nowMs, header));

    if (header) {
        style.fg = theme::color(p.headG, p.headN);
        style.bold = kind != ChatBlockKind::Fold;
        style.dim = false;
        if (kind == ChatBlockKind::Thought) style.italic = true;
    } else {
        // Body: lift toward white while keeping kind tint — mid-grays read as mono.
        auto bg = theme::color(p.bodyG, p.bodyN);
        style.fg = theme::color(
            inkcell::Color::rgb(std::min(255, (bg.r * 2 + 235) / 3),
                                std::min(255, (bg.g * 2 + 235) / 3),
                                std::min(255, (bg.b * 2 + 240) / 3)),
            inkcell::Color::rgb(std::min(255, (bg.r + 245) / 2),
                                std::min(255, (bg.g + 248) / 2),
                                std::min(255, (bg.b + 255) / 2)));
        style.bold = false;
        style.dim = false;  // never SGR-dim body — kills chroma on real terminals
        style.italic = (kind == ChatBlockKind::Thought);
    }

    if (selected && header) {
        style.fg = theme::color(
            inkcell::Color::rgb(std::min(255, p.headG.r + 40),
                                std::min(255, p.headG.g + 40),
                                std::min(255, p.headG.b + 40)),
            inkcell::Color::rgb(std::min(255, p.headN.r + 25),
                                std::min(255, p.headN.g + 25),
                                std::min(255, p.headN.b + 25)));
        style.bold = true;
        style.dim = false;
    }
    return style;
}

// Content-aware body paint — paths / errors / JSON / meta chips pop inside the wash.
inline inkcell::Style blockLineStyle(ChatBlockKind kind, bool header, const std::string& line,
                                     bool selected = false, uint64_t nowMs = 0) {
    auto st = blockStyle(kind, header, selected, nowMs);
    if (header) return st;

    std::string t = line;
    size_t i = t.find_first_not_of(" \t│┃▎▌┊›");
    if (i != std::string::npos) t = t.substr(i);

    auto withFg = [&](inkcell::Color g, inkcell::Color n, bool bold = false, bool ital = false) {
        st.fg = theme::color(g, n);
        st.bold = bold;
        st.italic = ital || st.italic;
        st.dim = false;
        return st;
    };

    // Tool cards: the command, answers, and diff lines ("12 + text").
    if (t.rfind("$ ", 0) == 0) {
        st.bold = true;
        return st;
    }
    if (kind == ChatBlockKind::ResultOk || kind == ChatBlockKind::ResultError) {
        if (t.find("  →  ") != std::string::npos)
            return withFg(theme::text().fg, theme::text().fg);
        size_t d = 0;
        while (d < t.size() && t[d] >= '0' && t[d] <= '9') ++d;
        if (d && d + 1 < t.size() && t[d] == ' ') {
            if (t[d + 1] == '+') return withFg(theme::green().fg, theme::green().fg);
            if (t[d + 1] == '-') return withFg(theme::red().fg, theme::red().fg);
        }
    }

    // Errors / fail
    if (t.rfind("error", 0) == 0 || t.rfind("Error", 0) == 0 ||
        t.find("ERROR") != std::string::npos || t.rfind("✗", 0) == 0 ||
        t.find("failed") != std::string::npos || t.find("protocol_error") != std::string::npos)
        return withFg(inkcell::Color::rgb(255, 140, 145), inkcell::Color::rgb(255, 120, 140), true);

    // Success meta
    if (t.rfind("✓", 0) == 0 || t.find(" ok") != std::string::npos ||
        t.rfind("success", 0) == 0)
        return withFg(inkcell::Color::rgb(130, 220, 160), inkcell::Color::rgb(110, 245, 170), true);

    // Calm blocks: what a line means is said by its words.
    if (calmBlocks()) return st;

    // Paths / files
    if (t.rfind("/", 0) == 0 || t.rfind("./", 0) == 0 || t.rfind("~/", 0) == 0 ||
        t.find(".hpp") != std::string::npos || t.find(".cpp") != std::string::npos ||
        t.find(".md") != std::string::npos || t.find("examples/") != std::string::npos ||
        t.rfind("dir  ", 0) == 0 || t.rfind("file ", 0) == 0)
        return withFg(inkcell::Color::rgb(130, 200, 230), inkcell::Color::rgb(120, 230, 255));

    // JSON / code-ish
    if ((!t.empty() && (t[0] == '{' || t[0] == '[' || t[0] == '"')) ||
        t.find(": \"") != std::string::npos || t.find("\"path\"") != std::string::npos)
        return withFg(inkcell::Color::rgb(230, 200, 130), inkcell::Color::rgb(255, 215, 120));

    // Timing / size chips (12ms · 4.2KB)
    if (t.find("ms") != std::string::npos &&
        (t.find("·") != std::string::npos || t.find("B") != std::string::npos))
        return withFg(inkcell::Color::rgb(160, 165, 190), inkcell::Color::rgb(150, 170, 210), false,
                      true);

    // Markdown headings inside replies
    if (t.rfind("# ", 0) == 0 || t.rfind("## ", 0) == 0 || t.rfind("### ", 0) == 0)
        return withFg(inkcell::Color::rgb(240, 240, 250), inkcell::Color::rgb(245, 250, 255), true);

    // Tree art
    if (t.rfind("├", 0) == 0 || t.rfind("└", 0) == 0 || t.rfind("│", 0) == 0 ||
        t.rfind("┌", 0) == 0)
        return withFg(inkcell::Color::rgb(120, 175, 200), inkcell::Color::rgb(100, 200, 240));

    // Thought body stays softer violet-gray but still readable
    if (kind == ChatBlockKind::Thought)
        return withFg(inkcell::Color::rgb(155, 158, 185), inkcell::Color::rgb(160, 165, 210), false,
                      true);

    return st;
}

}  // namespace leviathan::ui::chat
