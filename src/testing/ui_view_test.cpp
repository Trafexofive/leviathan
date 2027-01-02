#include <iostream>
#include "src/ui/components/cmd_palette.hpp"
#include "src/ui/model/ui_prefs.hpp"
#include "src/ui/model/timeline_store.hpp"
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "src/ui/chat/context_canvas.hpp"
#include "src/ui/home/home_view.hpp"
#include "src/ui/views/timeline_view.hpp"

using namespace leviathan::ui;
using namespace leviathan::ui::model;
using namespace leviathan::ui::views;

namespace {
int failures = 0;

void check(bool cond, const std::string& name) {
    if (cond) std::cout << "  " << name << "... PASS\n";
    else {
        std::cout << "  " << name << "... FAIL\n";
        ++failures;
    }
}

std::string rowText(const inkcell::Surface& s, int y) {
    std::string out;
    for (int x = 0; x < s.width(); ++x) out += s.at({x, y}).glyph;
    return out;
}
std::string allRowsText(const inkcell::Surface& s) {
    std::string out;
    for (int y = 0; y < s.height(); ++y) out += rowText(s, y) + "\n";
    return out;
}


bool containsRow(const inkcell::Surface& s, const std::string& needle) {
    for (int y = 0; y < s.height(); ++y)
        if (rowText(s, y).find(needle) != std::string::npos) return true;
    return false;
}

TimelineBlock block(BlockKind kind, BlockStatus status, std::string title, std::string summary) {
    TimelineBlock b;
    b.kind = kind;
    b.status = status;
    b.title = std::move(title);
    b.summary = std::move(summary);
    b.hasDetail = true;
    return b;
}

void test_empty_state() {
    inkcell::Surface s({100, 24});
    s.clear(theme::base_bg());
    TimelineViewModel model;
    drawTimeline(s, {2, 2, 96, 10}, model);
    check(containsRow(s, "No turns yet"), "empty state message rendered");
    check(containsRow(s, "Enter sends"), "empty state key hint rendered");
    check(rowText(s, 2).substr(0, 2) == "  ", "empty state preserves left edge inset");
}

void test_selected_block_cues() {
    inkcell::Surface s({100, 24});
    s.clear(theme::base_bg());
    TimelineViewModel model;
    model.focused = true;
    model.selectedIndex = 1;
    model.blocks.push_back(block(BlockKind::Action, BlockStatus::Pending, "tool:fs_read #a1", "reading"));
    model.blocks.back().tags = {"tool", "sync"};
    model.blocks.push_back(block(BlockKind::Result, BlockStatus::Ok, "result #a1 fs_read", "read 42 bytes"));
    model.blocks.back().tags = {"ok", "fs_read"};
    drawTimeline(s, {2, 2, 96, 12}, model);
    check(containsRow(s, "◐ tool:fs_read #a1  [pending]"), "pending action glyph/status rendered");
    check(containsRow(s, "> ✓ result #a1 fs_read  [ok]"), "selected result has marker and glyph");
    check(containsRow(s, "│ read 42 bytes"), "selected body continuation marker rendered");
    check(containsRow(s, "#ok #fs_read"), "tags rendered");
}

void test_drillable_tag() {
    inkcell::Surface s({100, 24});
    s.clear(theme::base_bg());
    TimelineBlock b = block(BlockKind::Action, BlockStatus::Pending, "agent:reader #r1", "inspect");
    b.drillable = true;
    b.related.label = "reader";
    b.tags = {"agent"};
    TimelineViewModel model;
    model.blocks.push_back(b);
    drawTimeline(s, {2, 2, 96, 8}, model);
    check(containsRow(s, "↳ reader"), "drillable child target rendered");
}

void test_chat_block_primitives() {
    check(chat::classifyChatBlock("  YOU") == chat::ChatBlockKind::User,
          "chat block classifies user primitive");
    check(chat::classifyChatBlock("  LEVIATHAN") == chat::ChatBlockKind::Assistant,
          "chat block classifies assistant primitive");
    check(chat::classifyChatBlock("  AGENT  reader  #r1") == chat::ChatBlockKind::Agent,
          "chat block classifies agent primitive");
    check(chat::classifyChatBlock("  exec  #e1") == chat::ChatBlockKind::ToolExec,
          "chat block classifies exec builtin");
    check(chat::classifyChatBlock("  read  #r1") == chat::ChatBlockKind::ToolRead,
          "chat block classifies read builtin");
    check(chat::classifyChatBlock("  fs_write  #w1") == chat::ChatBlockKind::ToolWrite,
          "chat block classifies write builtin");

    // Agent-name aware classification: the assistant label is now the real agent
    // name (e.g. "coder") + model/provider meta, not the generic "LEVIATHAN" sentinel.
    // The classifier matches the agent name first, with "LEVIATHAN" kept as a
    // fallback for standalone tests that never wire agentName.
    const std::string agent = "coder";
    check(chat::classifyChatBlock("  coder  openai-codex/gpt-5.5", agent) ==
              chat::ChatBlockKind::Assistant,
          "chat block classifies real agent-name assistant label");
    check(chat::classifyChatBlock("  AGENT  reader  #ping  ↳", agent) ==
              chat::ChatBlockKind::Agent,
          "chat block classifies subagent action (name + id + drillable)");
    check(chat::classifyChatBlock("  LEVIATHAN", agent) == chat::ChatBlockKind::Assistant,
          "chat block falls back to LEVIATHAN sentinel when no agent name wired");
    check(chat::classifyChatBlock("  coder", "") != chat::ChatBlockKind::Assistant,
          "chat block does not mis-classify a bare agent name as Assistant when no agent name is wired");

    inkcell::Surface surface({60, 14});
    chat::ChatSurfaceModel model;
    model.transcript = {"  YOU", "    hello", "", "  exec  #e1", "    pwd"};
    chat::drawTranscript(surface, {2, 2, 56, 8}, model);
    // Top-anchored: short transcripts start at the top of the body (body.y = 2),
    // not bottom-anchored with a void above.
    int firstY = 2;
    auto userHeaderBg = chat::blockBackground(chat::ChatBlockKind::User, false, 0, true);
    auto userBodyBg = chat::blockBackground(chat::ChatBlockKind::User, false, 0, false);
    auto execHeaderBg = chat::blockBackground(chat::ChatBlockKind::ToolExec, false, 0, true);
    auto execBodyBg = chat::blockBackground(chat::ChatBlockKind::ToolExec, false, 0, false);
    auto baseBg = theme::base_bg().bg;
    check(inkcell::same_color(surface.at({2, firstY}).style.bg, userHeaderBg) &&
              inkcell::same_color(surface.at({2, firstY + 1}).style.bg, userBodyBg) &&
              !inkcell::same_color(userHeaderBg, baseBg),
          "chat user background spans header and body");
    // Empty separator line inherits the prior block's background (contiguous:
    // no base-bg gutter between the YOU block and the exec block).
    check(inkcell::same_color(surface.at({2, firstY + 2}).style.bg, userBodyBg) &&
              !inkcell::same_color(surface.at({2, firstY + 2}).style.bg, baseBg),
          "chat empty separator inherits the prior block background (contiguous)");
    check(inkcell::same_color(surface.at({2, firstY + 3}).style.bg, execHeaderBg) &&
              inkcell::same_color(surface.at({2, firstY + 4}).style.bg, execBodyBg),
          "chat builtin background spans header and body");
}

void test_chat_transcript_wraps_long_lines() {
    std::vector<std::string> source = {
        "  This response is deliberately longer than the available transcript width and must wrap.",
    };
    auto lines = chat::wrapTranscript(source, 32);
    check(lines.size() >= 3, "chat transcript wraps long response");
    bool preservedIndent = true;
    for (const auto& line : lines) preservedIndent = preservedIndent && line.rfind("  ", 0) == 0;
    check(preservedIndent, "chat transcript preserves indentation while wrapping");

    std::string token(90, 'x');
    auto tokenLines = chat::wrapTranscript({"    " + token}, 24);
    std::string reconstructed;
    for (const auto& line : tokenLines) reconstructed += line.substr(std::min<size_t>(4, line.size()));
    check(reconstructed == token, "chat wrapping never truncates long tokens");

    auto semantic = chat::wrapTranscript({"  AGENT  reader  #ping  ↳"}, 40);
    check(semantic.size() == 1 && semantic[0] == "  AGENT  reader  #ping  ↳",
          "chat wrapping preserves semantic header spacing");
    auto selectedSemantic = chat::wrapTranscript({"› AGENT  reader  #ping  ↳"}, 40);
    check(selectedSemantic.size() == 1 && selectedSemantic[0] == "› AGENT  reader  #ping  ↳",
          "selected semantic header preserves spacing");

    auto code = chat::wrapTranscript({"    ```cpp", "    int  x = 1;", "    ```"}, 40);
    check(code.size() == 3 && code[0].find("┌─ cpp") != std::string::npos &&
              code[1].find("│ int  x = 1;") != std::string::npos &&
              code[2].find("└─") != std::string::npos,
          "chat code fences preserve code whitespace");
}

// An answer shows every letter at every width, with a scrollbar and without.
void test_answer_keeps_its_letters() {
    std::string words, code = "x = ";
    for (int i = 100; i < 400; ++i) words += "w" + std::to_string(i) + " ";
    for (int i = 100; i < 120; ++i) code += "c" + std::to_string(i) + "+";
    const std::vector<std::string> source = {"  default  engine", "    " + words, "    ```cpp", "    " + code + "end", "    ```"};
    bool whole = true, noDots = true, codeEnds = true;
    for (int w = 44; w <= 180; ++w)
        for (const int h : {12, 120}) {
            chat::ChatSurfaceModel m;
            m.agentName = "default";
            m.transcript = source;
            m.followBottom = h == 120;
            inkcell::Surface s({w, h});
            chat::drawTranscript(s, {0, 0, w, h}, m);
            for (int y = 0; y < h; ++y) {
                std::string row;
                for (int x = 0; x < w; ++x)
                    if (!s.cell({x, y}).continuation) row += s.cell({x, y}).glyph;
                noDots = noDots && row.find("…") == std::string::npos;
                for (size_t p = row.find(" w"); p != std::string::npos; p = row.find(" w", p + 1))
                    whole = whole && p + 5 <= row.size() && std::isdigit(static_cast<unsigned char>(row[p + 4]));
            }
            if (h == 120) {
                std::string all;
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                        if (const auto& g = s.cell({x, y}).glyph; g.size() == 1 && g != " ") all += g;
                codeEnds = codeEnds && all.find("x=" + code.substr(4) + "end") != std::string::npos;
            }
        }
    check(noDots, "no line of an answer is cut short");
    check(whole, "every word of an answer is whole");
    check(codeEnds, "a long line of code is whole");
}

void test_chat_wrap_hanging_indent() {
    std::vector<std::string> src = {
        "      3 | alpha beta gamma delta epsilon zeta eta theta iota kappa lambda",
        "    - bullet text that is long enough to wrap onto a second row for sure ok",
        "    path: /a/very/long/value that keeps going and going until it must wrap around"};
    auto out = chat::wrapTranscript(src, 40);
    bool numOk = false, bulletOk = false, keyOk = false;
    for (size_t i = 0; i + 1 < out.size(); ++i) {
        if (out[i].find("3 | alpha") != std::string::npos)
            numOk = out[i + 1].rfind(std::string(out[i].find("alpha"), ' '), 0) == 0 &&
                    out[i + 1][out[i].find("alpha")] != ' ';
        if (out[i].find("- bullet") != std::string::npos)
            bulletOk = out[i + 1].rfind(std::string(out[i].find("bullet"), ' '), 0) == 0 &&
                       out[i + 1][out[i].find("bullet")] != ' ';
        if (out[i].find("path: ") != std::string::npos)
            keyOk = out[i + 1].rfind(std::string(out[i].find("/a/very"), ' '), 0) == 0 &&
                    out[i + 1][out[i].find("/a/very")] != ' ';
    }
    check(numOk, "wrapped numbered-gutter line hangs under the text");
    check(bulletOk, "wrapped bullet hangs under the text");
    check(keyOk, "wrapped key: value hangs under the value");
}

void test_chat_wrap_cache() {
    inkcell::Surface surface({60, 14});
    std::vector<std::string> source = {"  LEVIATHAN", "    cached response"};
    chat::TranscriptWrapCache cache;
    chat::ChatSurfaceModel model;
    model.transcriptSource = &source;
    model.transcriptCache = &cache;
    model.transcriptVersion = 7;
    chat::drawTranscript(surface, {2, 2, 56, 8}, model);
    check(cache.sourceVersion == 7 && cache.width == 54 && !cache.lines.empty(),
          "chat wrap cache records source version and width");
    const auto* storage = cache.lines.data();
    chat::drawTranscript(surface, {2, 2, 56, 8}, model);
    check(cache.lines.data() == storage, "chat wrap cache reuses wrapped storage without mutation");
    source.push_back("    updated");
    model.transcriptVersion = 8;
    chat::drawTranscript(surface, {2, 2, 56, 8}, model);
    check(cache.sourceVersion == 8 && cache.lines.size() == 3,
          "chat wrap cache invalidates on transcript version change");
}

void test_chat_wrap_cache_incremental_tail() {
    // Incremental wrap: on a transcriptVersion bump at the same width, only the
    // dirty tail re-wraps. The stable prefix is reused as-is, and code-fence state
    // carries across the boundary so appended code lines render inside the fence.
    inkcell::Surface surface({60, 20});
    std::vector<std::string> source = {
        "  LEVIATHAN",
        "    first response line",
        "    ```cpp",
        "    int x = 1;",
    };
    chat::TranscriptWrapCache cache;
    chat::ChatSurfaceModel model;
    model.transcriptSource = &source;
    model.transcriptCache = &cache;
    model.transcriptVersion = 1;
    chat::drawTranscript(surface, {2, 2, 56, 16}, model);
    size_t initialLines = cache.lines.size();
    check(initialLines == 4, "incremental wrap baseline produces 4 display lines");
    check(cache.sourceSnapshot.size() == source.size() &&
              cache.sourceLineSpans.size() == source.size(),
          "incremental wrap records source snapshot and per-line spans");
    check(cache.lines[2].find("┌─ cpp") != std::string::npos,
          "incremental wrap baseline renders open code fence");
    std::vector<std::string> prefixCopy(cache.lines.begin(), cache.lines.end());

    // Append a code-body line; fence state must carry (renders with │ prefix).
    source.push_back("    int y = 2;");
    model.transcriptVersion = 2;
    chat::drawTranscript(surface, {2, 2, 56, 16}, model);
    check(cache.lines.size() == initialLines + 1,
          "incremental append adds exactly one tail line");
    check(cache.lines.back().find("│ int y = 2;") != std::string::npos,
          "incremental wrap carries code-fence state across boundary");
    bool prefixIntact = true;
    for (size_t i = 0; i < initialLines; ++i)
        if (cache.lines[i] != prefixCopy[i]) { prefixIntact = false; break; }
    check(prefixIntact, "incremental wrap preserves stable prefix on append");

    // Mutate the last line; dirty start = last source line, tail re-wrapped.
    source[4] = "    int z = 3;";
    model.transcriptVersion = 3;
    chat::drawTranscript(surface, {2, 2, 56, 16}, model);
    check(cache.lines.back().find("│ int z = 3;") != std::string::npos,
          "incremental wrap re-wraps mutated tail line");
    check(cache.lines.size() == initialLines + 1,
          "incremental wrap preserves line count on tail mutate");
    prefixIntact = true;
    for (size_t i = 0; i < initialLines; ++i)
        if (cache.lines[i] != prefixCopy[i]) { prefixIntact = false; break; }
    check(prefixIntact, "incremental wrap preserves stable prefix on tail mutate");

    // Close the fence; carried open state makes ``` render as └─.
    source.push_back("    ```");
    model.transcriptVersion = 4;
    chat::drawTranscript(surface, {2, 2, 56, 16}, model);
    check(cache.lines.back().find("└─") != std::string::npos,
          "incremental wrap renders fence close after carried open state");
    check(cache.lines.size() == initialLines + 2,
          "incremental wrap appends fence-close line");
    prefixIntact = true;
    for (size_t i = 0; i < initialLines; ++i)
        if (cache.lines[i] != prefixCopy[i]) { prefixIntact = false; break; }
    check(prefixIntact, "incremental wrap preserves stable prefix across fence close");
}

void test_chat_selection_stays_visible_after_wrap() {
    inkcell::Surface s({60, 16});
    chat::ChatSurfaceModel model;
    model.historyFocused = true;
    model.followBottom = true;
    for (int i = 0; i < 18; ++i) model.transcript.push_back("    history line " + std::to_string(i));
    model.transcript.push_back("› LEVIATHAN");
    model.transcript.push_back("    selected response");
    chat::drawTranscript(s, {2, 2, 56, 10}, model);
    check(containsRow(s, "LEVIATHAN"), "selected transcript block remains visible");
}

void test_chat_nested_sub_block_rendering() {
    // Sub-agent nesting, the clean way: the child's final response is
    // appended as extra body lines of the parent's Result block (6-space
    // indent, 2 deeper than the parent's own 4-space body). No sub-rect,
    // no new color — the lines inherit the parent block's kind via
    // buildBlockMetadata, so the render paints them with the parent's
    // own bg. 'Pad with the main parent bg/block' — one cohesive block.
    inkcell::Surface s({60, 14});
    chat::ChatSurfaceModel model;
    // 2 lines: a Result header + an indented sub-content body line
    // (the rebuildViews sub-content prefix is "      " = 6 spaces).
    model.transcript = {"  \xe2\x9c\x93  reader  #r1  \xe2\x86\xb3",
                       "      child final answer here"};
    chat::drawTranscript(s, {2, 2, 56, 8}, model);
    // Both the header row and the sub-content row share the parent
    // block's bg (ResultOk) — no separate sub-rect, no frame, no
    // distinct sub-color. The sub-content is a padded, indented part
    // of the parent block.
    auto headerCell = s.at({3, 2});   // header row, x=3
    auto subCell    = s.at({3, 3});   // sub-content row, x=3
    auto resultBodyBg = chat::blockBackground(chat::ChatBlockKind::ResultOk, false, 0, false);
    auto resultHeaderBg = chat::blockBackground(chat::ChatBlockKind::ResultOk, false, 0, true);
    check(inkcell::same_color(headerCell.style.bg, resultHeaderBg) &&
              inkcell::same_color(subCell.style.bg, resultBodyBg),
          "nested sub-content shares the parent block's bg family (no sub-color)");
    // The sub-content text starts at x=body.x+6 (2 deeper than the
    // parent's body at body.x+4), marking the visual nesting depth
    // while staying inside the parent's padded bg.
    auto subText = s.at({2 + 6, 3});
    check(!subText.glyph.empty(),
          "nested sub-content text is drawn at x=body.x+6 (indented within parent bg)");
}

void test_chat_transcript_empty_state() {
    // First-run UX: an empty transcript body must show a centered dim
    // headline + tip instead of a blank void between the header and the
    // status line. The empty state is hidden the moment any content exists.
    inkcell::Surface s({60, 14});
    chat::ChatSurfaceModel model;
    model.transcript = {};   // empty
    chat::drawTranscript(s, {2, 2, 56, 8}, model);
    // The empty state renders the headline + tip centered in the body.
    // The body starts at y=2 and is 8 rows tall, so the headline sits at
    // y = 2 + (8/2 - 1) = 5 and the tip at y = 6.
    std::string headline = rowText(s, 5);
    std::string tip = rowText(s, 6);
    check(headline.find("No conversation yet") != std::string::npos,
          "empty transcript shows the centered headline");
    check(tip.find("Type a prompt below") != std::string::npos,
          "empty transcript shows the centered tip line");
    // Non-empty transcript: the empty state must NOT show. Use a fresh
    // surface so leftover cells from the empty-state draw above don't
    // false-positive the suppression check.
    inkcell::Surface s2({60, 14});
    chat::ChatSurfaceModel populated;
    populated.transcript = {"  YOU", "    hello"};
    chat::drawTranscript(s2, {2, 2, 56, 8}, populated);
    std::string anyRow2;
    for (int y = 2; y < 10; ++y) anyRow2 += rowText(s2, y);
    check(anyRow2.find("No conversation yet") == std::string::npos,
          "populated transcript suppresses the empty state headline");
}

void test_chat_prompt_empty_no_placeholder() {
    // Design: elevated prompt bar, no instructional placeholder copy.
    // Focused empty = glyph + blinking cursor only. Unfocused = quiet bar.
    inkcell::Surface s({60, 8});
    chat::ChatSurfaceModel model;
    model.input = "";
    model.inputCursor = 0;
    model.inputFocused = true;
    model.nowMs = 0;  // cursor visible phase
    chat::drawChatSurface(s, {0, 0, 60, 8}, model);
    std::string prompt = allRowsText(s);
    check(prompt.find("Ask anything") == std::string::npos,
          "empty focused composer has no placeholder copy");
    check(prompt.find("\xe2\x96\x88") != std::string::npos || prompt.find("›") != std::string::npos,
          "empty focused composer shows prompt glyph/cursor");
    chat::ChatSurfaceModel unfocused;
    unfocused.input = "";
    unfocused.inputCursor = 0;
    unfocused.inputFocused = false;
    chat::drawChatSurface(s, {0, 0, 60, 8}, unfocused);
    std::string unfocusedPrompt = allRowsText(s);
    check(unfocusedPrompt.find("Ask anything") == std::string::npos,
          "unfocused composer has no placeholder copy");
    chat::ChatSurfaceModel typing;
    typing.input = "hello";
    typing.inputCursor = 5;
    typing.inputFocused = true;
    typing.nowMs = 0;
    chat::drawChatSurface(s, {0, 0, 60, 8}, typing);
    std::string typingPrompt = allRowsText(s);
    check(typingPrompt.find("hello") != std::string::npos,
          "typing renders the input in the composer");
}

void test_chat_prompt_cursor_position() {
    inkcell::Surface s({40, 8});
    chat::ChatSurfaceModel model;
    model.input = "abcd";
    model.inputCursor = 2;
    model.inputFocused = true;
    model.nowMs = 0;  // cursor-on phase
    chat::drawChatSurface(s, {0, 0, 40, 8}, model);
    check(containsRow(s, "abcd"), "chat prompt renders cursor at model position");
}

void test_chat_prompt_keeps_input_while_running() {
    // Regression: the composer must not be replaced by a running placeholder.
    // The status line (● agent running) already communicates the running state.
    inkcell::Surface s({40, 8});
    chat::ChatSurfaceModel model;
    model.input = "hello";
    model.inputCursor = 5;
    model.inputFocused = true;
    model.running = true;
    model.status = "agent running";
    model.pendingOps = 2;
    model.actionCount = 3;
    model.nowMs = 0;
    chat::drawChatSurface(s, {0, 0, 40, 8}, model);
    bool sawHello = false, helloRowHasStatus = false;
    for (int y = 0; y < s.height(); ++y) {
        const std::string row = rowText(s, y);
        if (row.find("hello") != std::string::npos) {
            sawHello = true;
            if (row.find("agent running") != std::string::npos) helloRowHasStatus = true;
        }
    }
    check(sawHello, "composer keeps input text while running");
    check(!helloRowHasStatus, "composer is not replaced by running placeholder");
    // Elevated status row carries live chips (pend/act/…) + spinner — not prose
    // stuffed into the prompt.
    std::string statusRow = allRowsText(s);
    check(statusRow.find("pend") != std::string::npos || statusRow.find("act") != std::string::npos ||
              statusRow.find("running") != std::string::npos,
          "status line still reports running state via metrics chips");
}

void test_chat_subagent_scope_chrome() {
    // Subagent drilldown UX: the header breadcrumb highlights the current scope
    // (amber, matching AGENT blocks) and the status line shows a ◀ <name>
    // indicator so the operator knows WHERE they are in the agent tree.
    inkcell::Surface s({120, 24});
    chat::ChatSurfaceModel model;
    model.title = "LEVIATHAN LEVIATHAN";
    model.path = "root / reader";
    model.provider = "openai-codex";
    model.model = "gpt-5.5";
    model.scopeName = "reader";
    chat::drawHeader(s, {0, 0, 120, 1}, model);
    std::string header = rowText(s, 0);
    check(header.find("LEVIATHAN LEVIATHAN") != std::string::npos,
          "header renders the title");
    check(header.find("root") != std::string::npos && header.find("reader") != std::string::npos,
          "header renders the full breadcrumb path");
    // The drilled-in scope segment should be styled amber; find any amber cell
    // in the header row to confirm the highlight.
    int amberCol = -1;
    for (int x = 0; x < s.width(); ++x) {
        if (inkcell::same_color(s.at({x, 0}).style.fg, theme::amber().fg)) { amberCol = x; break; }
    }
    check(amberCol >= 0, "header highlights the drilled-in scope in amber");

    // Status line: when scoped, it carries the ◀ reader indicator.
    chat::drawStatusLine(s, {0, 4, 120, 1}, model);
    std::string status = rowText(s, 4);
    check(status.find("\xe2\x97\x80") != std::string::npos && status.find("reader") != std::string::npos,
          "status line shows the drilled-in scope indicator when scoped");
    // At root: no scope indicator.
    chat::ChatSurfaceModel rootModel;
    rootModel.title = "LEVIATHAN LEVIATHAN";
    rootModel.path = "root";
    rootModel.provider = "openai-codex";
    rootModel.model = "gpt-5.5";
    chat::drawStatusLine(s, {0, 5, 120, 1}, rootModel);
    std::string rootStatus = rowText(s, 5);
    check(rootStatus.find("\xe2\x97\x80") == std::string::npos,
          "status line omits the scope indicator at root");
}

void test_chat_help_and_theme() {
    inkcell::Surface s({100, 30});
    theme::set(theme::Variant::Graphite);
    check(std::string(theme::name()) == "graphite", "graphite is the default chat theme");
    chat::drawHelpOverlay(s, {2, 2, 96, 26},
                          components::HelpSheet{"Prompt", "to default", {}}.key("Ctrl-T", "Hide thoughts").key("Ctrl-O", "Next view"));
    check(containsRow(s, "Prompt") && containsRow(s, "to default"), "the ? sheet names what its keys act on");
    check(containsRow(s, "Ctrl-T") && containsRow(s, "Next view"), "the ? sheet lists its keys");
    theme::toggle();
    check(std::string(theme::name()) == "neon", "chat theme toggles to neon");
    theme::set(theme::Variant::Graphite);
}

void test_ask_dialog_overlay() {
    inkcell::Surface s({100, 30});
    Json::Value params;
    params["chainTitle"] = "Select worker";
    Json::Value card;
    card["id"] = "worker";
    card["type"] = "choice";
    card["title"] = "Worker";
    card["message"] = "Choose one worker.";
    card["options"].append("reader");
    card["options"].append("tester");
    params["cards"].append(card);
    auto state = chat::parseDialogState(params);
    chat::drawAskCard(s, {2, 2, 96, 26}, state, 90000);
    check(containsRow(s, "Select worker"), "ask card renders the title");
    check(containsRow(s, "› 1  reader"), "ask card marks the selected choice");
    check(!containsRow(s, "Enter send"), "ask card keeps its keys behind ?, not in a legend");
    check(containsRow(s, "1:30"), "ask card shows the time left");
}
}  // namespace

void test_home_panels() {
    using namespace homeui;
    Repo r;
    facts_detail::readStatus("# branch.oid abc\n# branch.head main\n# branch.upstream origin/main\n# branch.ab +1 -2\n1 .M N... a.cpp\n? b.cpp\n", r);
    check(r.branch == "main" && r.ahead == 1 && r.behind == 2 && r.changed == 2, "git status reads as branch, ahead, behind, changed");
    facts_detail::readLog("aaa\t1700000000\tfirst\twith a tab\nbbb\t1690000000\tsecond\nbroken\n", r, r.ahead);
    check(r.log.size() == 2 && !r.log[0].pushed && r.log[1].pushed && r.log[0].what == "first\twith a tab", "the newest commit is not pushed, the next one is");
    const auto j = facts_detail::jiffies("cpu  100 0 50 800 50 0 0 0 0 0\ncpu0 1 1 1 1\n");
    check(j[0] == 150 && j[1] == 1000, "busy time leaves out idle and waiting for the disk");
    check(facts_detail::kb("MemTotal:       2048 kB\nMemAvailable:   1024 kB\n", "MemAvailable:") == 1024.0 * 1024.0, "meminfo reads in bytes");
    check(bytes(62.5 * 1024 * 1024 * 1024) == "62 GB" && bytes(1.5 * 1024 * 1024 * 1024) == "1.5 GB" && bytes(0) == "0 B", "sizes read short: " + bytes(1.5 * 1024 * 1024 * 1024));

    model::DashboardState d;
    HomeSnap S;
    S.d = &d;
    S.wall = 1767312000;  // 2 January 2026
    for (const auto& [name, when, turns] : std::vector<std::tuple<std::string, std::string, size_t>>{
             {"default", "2026-01-02T01:00:00Z", 9}, {"scout", "2025-12-30T10:00:00Z", 3}, {"default", "2025-11-03T10:00:00Z", 1}}) {
        SessionInfo se;
        se.id = when, se.agentName = name, se.updated = when, se.turnCount = turns;
        d.sessions.push_back(se);
    }
    const auto by = turnsByAgent(d);
    check(by.size() == 2 && by[0].first == "default" && by[0].second == 10, "turns add up by agent");
    r.name = "leviathan";
    S.repo = r;
    S.machine.memAll = 8e9, S.machine.memUsed = 2e9, S.machine.diskAll = 1e12, S.machine.diskUsed = 5e11, S.machine.cores = 8;
    S.machine.cpu = {.1f, .5f, .95f};
    for (int w = 38; w <= 120; w += 41)
        for (int h = kPanelH; h <= kPanelTall; h += 4)
            for (const auto p : {Panel::Repo, Panel::Machine, Panel::Days, Panel::Agents}) {
                inkcell::Surface s({w + 4, h + 2});
                drawPanel(s, {2, 1, w, h}, p, S);
                bool in = true;
                for (int y = 0; y < h + 2; ++y)
                    for (int x = 0; x < w + 4; ++x)
                        if ((x < 2 || y < 1 || x >= w + 2 || y >= h + 1) && s.at({x, y}).glyph != " ") in = false;
                check(in, "panel " + std::to_string(static_cast<int>(p)) + " stays inside " + std::to_string(w) + "x" + std::to_string(h));
            }
    inkcell::Surface s({60, 12});
    drawPanel(s, {0, 0, 60, 12}, Panel::Days, S);
    check(containsRow(s, "13 turns on 3 days") && containsRow(s, "Nov"), "the calendar counts turns and days");
    drawPanel(s, {0, 0, 60, 12}, Panel::Repo, S);
}

void test_agent_view() {
    std::vector<chat::FactGroup> facts;
    for (int i = 0; i < 12; ++i) facts.push_back({"Group " + std::to_string(i), {{"Name", "value " + std::to_string(i)}}, i ? -1.f : .5f, {.7f}});
    chat::ChatSurfaceModel m;
    m.facts = &facts;
    int at = -1, most = -1;
    m.factsScrollWriteback = &at;
    m.factsMaxScrollWriteback = &most;
    inkcell::Surface s({60, 10});
    chat::drawAgentView(s, {0, 0, 60, 10}, m);
    check(containsRow(s, "Group 0") && containsRow(s, "value 0"), "agent view shows the first group");
    check(containsRow(s, "━"), "agent view draws the gauge");
    m.factsScroll = 999;
    inkcell::Surface e({60, 10});
    chat::drawAgentView(e, {0, 0, 60, 10}, m);
    check(most > 0 && at == most, "agent view clamps its scroll and writes it back");
    check(!containsRow(e, "Group 0") && containsRow(e, "value 11"), "agent view reaches the last group");
    inkcell::Surface w({170, 20});
    m.factsScroll = 0;
    chat::drawAgentView(w, {0, 0, 170, 20}, m);
    check(most == 0 && containsRow(w, "value 11"), "a wide window lays every group out in columns");
    m.facts = nullptr;
    inkcell::Surface n({60, 10});
    chat::drawAgentView(n, {0, 0, 60, 10}, m);
    check(containsRow(n, "No agent is loaded"), "agent view says when there is no agent");
}

std::deque<TimelineRow> stepRows() {
    std::deque<TimelineRow> rows;
    auto add = [&](TimelineKind k, const std::string& body) -> TimelineRow& {
        rows.push_back(TimelineRow{k, "", body, true});
        return rows.back();
    };
    auto tool = [&](TimelineKind k, const std::string& id, const std::string& name, const std::string& body, bool ok = true) {
        auto& r = add(k, body);
        r.actionType = "tool", r.actionName = name, r.actionId = id, r.ok = ok;
    };
    add(TimelineKind::User, "look at the web fetch tool");
    add(TimelineKind::Thought, "List it first.");
    tool(TimelineKind::Action, "a", "exec", "{\"command\":\"ls -R web_fetch\",\"timeout_ms\":30000}");
    tool(TimelineKind::Action, "b", "grep", "{\"pattern\":\"curl\",\"path\":\"src\"}");
    tool(TimelineKind::Result, "a", "exec", "1840ms · 862B\nrun.sh\ntool.yml");  // side by side: b is between a and its result
    tool(TimelineKind::Result, "b", "grep", "4ms · 12B · exit 2\nno such directory", false);
    add(TimelineKind::Response, "## **Done**, see `run.sh`\n\nMore.").engine = "x/y";
    add(TimelineKind::User, "thanks");
    return rows;
}

void test_steps() {
    const auto rows = stepRows();
    auto v = chat::steps(rows, true, false);
    check(v.size() == 6, "a call and its result are one step: " + std::to_string(v.size()));
    check(v[2].name == "exec" && v[2].about == "ls -R web_fetch" && v[2].result == 4, "a call says what it is about, and finds its result past another call");
    check(v[2].took == "1.8s" && v[2].size == "862B" && v[2].ok, "a call says how long it took and how much came back");
    check(!v[3].ok && v[3].about == "no such directory", "a failed call says why");
    check(v[4].about == "Done, see run.sh", "an answer is its first line, without markdown: " + v[4].about);
    check(chat::stepOf(v, 4) == 2 && chat::stepOf(v, 7) == 5, "a row finds its step");
    check(chat::steps(rows, false, false).size() == 5, "hidden thoughts are no steps");
    check(chat::steps(rows, true, false, chat::OnlyFailed).size() == 1, "only the failures");
    check(chat::steps(rows, true, false, chat::OnlyTools).size() == 2, "only the tools");
    check(chat::stepOf({}, 3) == -1, "no steps, no selection");
    // Time as it reads.
    check(chat::outline_detail::shownTime(0) == "<1ms" && chat::outline_detail::shownTime(61500) == "1m01", "times read as people say them");
}

void test_outline_and_inspector() {
    const auto rows = stepRows();
    chat::ChatSurfaceModel m;
    m.timelineRows = &rows;
    m.historyFocused = true;
    m.selectedRow = 4;  // the result of the first call
    m.agentName = "default";
    chat::ChatFooterModel foot;
    foot.line = true;
    auto shown = [&](int w, int h) {
        inkcell::Surface s({w, h});
        chat::drawChatSurface(s, {0, 0, w, h}, m, &foot);
        return allRowsText(s);
    };
    m.bodyMode = 1;
    std::string t = shown(130, 30);
    check(t.find("ls -R web_fetch") != std::string::npos && t.find("1.8s") != std::string::npos, "outline shows the call and its time");
    check(t.find("More.") != std::string::npos && t.find("tool.yml") == std::string::npos && t.find("**") == std::string::npos,
          "with room, outline adds the first line of what came back, and no markdown");
    check(shown(130, 11).find("More.") == std::string::npos, "without room it is one line a step");
    m.bodyMode = 2;
    t = shown(130, 30);
    check(t.find("Asked") != std::string::npos && t.find("$ ls -R web_fetch") != std::string::npos, "inspector shows what was asked");
    check(t.find("Came back") != std::string::npos && t.find("tool.yml") != std::string::npos, "inspector shows what came back");
    check(t.find("no such directory") != std::string::npos, "inspector keeps the list beside it");
    m.selectedRow = 5;
    check(shown(130, 30).find("Failed") != std::string::npos, "inspector says that it failed");
    m.selectedRow = 6;
    t = shown(130, 30);
    check(t.find("x/y") != std::string::npos && t.find("More.") != std::string::npos, "an answer is headed with its engine");
    m.stepFilter = chat::OnlyNotes;
    check(shown(130, 30).find("none here") != std::string::npos, "a filter with nothing in it says so");
    m.stepFilter = 0;
    m.historyFocused = false;  // typing: the newest step
    check(shown(130, 30).find("5 of 5") != std::string::npos, "while you type it follows the newest step");
    m.historyFocused = true;

    // Long output scrolls, and ends at the end.
    auto longRows = rows;
    longRows[4].body = "12ms\n";
    for (int i = 0; i < 60; ++i) longRows[4].body += "out-" + std::to_string(i) + "-\n";
    m.timelineRows = &longRows;
    m.selectedRow = 4;
    int at = -1, most = -1;
    m.inspectScrollWriteback = &at;
    m.inspectMaxScrollWriteback = &most;
    check(shown(120, 24).find("out-0-") != std::string::npos && at == 0 && most > 0, "long output starts at the top");
    m.inspectScroll = 9999;
    t = shown(120, 24);
    check(t.find("out-59-") != std::string::npos && at == most, "long output scrolls to its last line");

    // Another session in the same place, with as many rows and the same version.
    {
        chat::OutlineView view;
        std::deque<TimelineRow> one = rows, two = rows;
        two[0].body = "the other session";
        const auto first = view.list(one, 1, true, false, 0)[0].about;
        one.swap(two);
        check(view.list(one, 1, true, false, 0)[0].about == "the other session" && first != "the other session", "opening another session changes the list");
    }

    // No size breaks it.
    m.timelineRows = &rows;
    m.inspectScroll = 0;
    for (int w = 1; w <= 200; w += 7)
        for (int h = 1; h <= 60; h += 3)
            for (int mode = 1; mode <= 3; ++mode) m.bodyMode = mode, shown(w, h);
    for (int w = 1; w <= 220; ++w)
        for (int h = 1; h <= 60; ++h) {
            const auto L = chat::solveInspector({0, 0, w, h});
            const bool in = L.list.right() <= w && L.list.bottom() <= h && L.text.right() <= w && L.text.bottom() <= h && L.title.bottom() <= h;
            const bool apart = L.list.h == 0 || L.text.h == 0 || L.list.right() <= L.text.x || L.list.bottom() <= L.title.y;
            if (!in || !apart) check(false, "inspector layout at " + std::to_string(w) + "x" + std::to_string(h));
        }
}

void test_context_map() {
    chat::ContextCanvasState c;
    const auto rows = stepRows();
    c.rows.assign(rows.begin(), rows.end());
    c.rows[4].body = std::string(4000, 'x');
    const auto share = chat::shareTiles(c.rows, 400);
    int sum = 0;
    for (const int n : share) sum += n, check(n >= 1, "every block has a tile");
    check(sum <= 400 && share[4] > 300, "a block is as big as it is: " + std::to_string(share[4]));
    check(chat::shareTiles(c.rows, 3).size() == c.rows.size(), "fewer tiles than blocks still gives each one");
    inkcell::Surface s({100, 30});
    c.cursor = 4;
    chat::drawContextCanvas(s, {0, 0, 100, 30}, c);
    check(containsRow(s, "Context map") && containsRow(s, "exec") && containsRow(s, "block 5 of 8"), "context map names the selected block");
    check(chat::mapStep(c, 1) > 4 && chat::mapStep(c, -1) < 4, "down and up leave the block");
    for (int w = 1; w <= 200; w += 9)
        for (int h = 1; h <= 60; h += 5) {
            inkcell::Surface any({w, h});
            chat::drawContextCanvas(any, {0, 0, w, h}, c);
        }
}

// Effects: each does what its switch says, stops with motion off, and leaves
// the words alone.
bool sameColor(inkcell::Color a, inkcell::Color b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

void test_effects() {
    namespace fx = leviathan::ui::fx;
    namespace motion = leviathan::ui::motion;
    const int level = motion::level();
    motion::setLevel(1);

    // The ring leaves the middle, passes, and is gone at the end.
    check(fx::ringAt(.05f, .08f) > fx::ringAt(.9f, .08f), "a ripple starts at its origin");
    check(fx::ringAt(.9f, .5f) > .1f || fx::ringAt(1.f, .6f) > .05f, "a ripple reaches the far corner");
    check(fx::ringAt(.3f, 1.f) == 0.f, "a ripple ends");

    inkcell::Surface s({60, 12});
    s.clear(leviathan::ui::theme::base_bg());
    s.text({2, 3}, "the words stay", leviathan::ui::theme::text());
    const auto words = s.cell({2, 3}).style.fg;
    fx::ripples().clear();
    fx::ripple(.5f, .5f, leviathan::ui::theme::green().fg);
    fx::ripples().back().at = motion::now() - motion::ms(900) / 3;
    fx::drawRipples(s);
    int lit = 0;
    for (int y = 0; y < 12; ++y)
        for (int x = 0; x < 60; ++x) lit += !sameColor(s.cell({x, y}).style.bg, leviathan::ui::theme::base_bg().bg);
    check(lit > 40, "a ripple shows on the background");
    check(s.cell({2, 3}).glyph == "t" && sameColor(s.cell({2, 3}).style.fg, words), "a ripple leaves text alone");
    fx::ripples().back().at = motion::now() - motion::ms(900) - 50;
    fx::drawRipples(s);
    check(fx::ripples().empty(), "a finished ripple is dropped");

    // Decoding keeps the width, the spaces and every letter that has settled.
    const std::string title = "Context map";
    for (int t = 0; t <= 260; t += 13) {
        const auto d = fx::decode(title, t, 240);
        check(d.size() == title.size() && d[7] == ' ', "decoding keeps its width and spaces");
    }
    check(fx::decode(title, 120, 240).substr(0, 5) == "Conte", "decoding settles from the left");
    check(fx::decode(title, 240, 240) == title, "a title ends as itself");
    check(fx::decode("\xe2\x97\x86 é", 10, 240) == "\xe2\x97\x86 é", "only plain letters decode");

    // The bar ends on the row it was asked for and never leaves the list.
    fx::Bar bar;
    bar.draw(s, {0, 2, 20, 1}, {0, 2, 20, 6}, .2f);
    bar.draw(s, {0, 6, 20, 1}, {0, 2, 20, 6}, .2f);
    check(bar.y.at() < 6.f, "the bar is on its way");
    bar.y.jump(6.f);
    check(bar.draw(s, {0, 6, 20, 1}, {0, 2, 20, 6}, .2f) == 6, "the bar arrives");
    check(bar.draw(s, {5, 3, 20, 1}, {5, 2, 20, 6}, .2f) == 3, "another list: no travel");

    // A page comes up from the background and ends as it was drawn.
    motion::arrivedAt() = motion::now();
    check(fx::arrived() < .5f, "a page starts in the background");
    motion::arrivedAt() = motion::now() - motion::ms(200) - 5;
    check(fx::arrived() == 1.f, "a page ends up whole");
    motion::arrivedAt() = 0;

    // Off means off: one by one, and all of them with motion.
    for (int e = 0; e < fx::EffectCount; ++e) check(fx::on(static_cast<fx::Effect>(e)), "effects start on");
    fx::switches()[fx::Decoding] = false;
    check(fx::decode(title, 10, 240) == title, "decoding off: the title is there at once");
    fx::switches()[fx::Decoding] = true;
    motion::setLevel(0);
    for (int e = 0; e < fx::EffectCount; ++e) check(!fx::on(static_cast<fx::Effect>(e)), "no effect with motion off");
    fx::ripple(.5f, .5f, leviathan::ui::theme::green().fg);
    check(fx::ripples().empty(), "no ripple with motion off");
    motion::Glide g;
    check(fx::scrolled(g, 9, 20) == 9, "no slide with motion off");
    motion::setLevel(level);
}

void test_command_palette_customization() {
    auto& pp = uiPrefShadow();
    const int w0 = pp.paletteWidthPct, h0 = pp.paletteHeightPct, rows0 = pp.paletteMaxRows;
    const int dens0 = pp.paletteDensity, match0 = pp.paletteMatchMode;
    const bool grp0 = pp.paletteShowGroups, keys0 = pp.paletteShowKeys;
    const bool hints0 = pp.paletteShowHints, det0 = pp.paletteShowDetail;
    const bool hist0 = pp.paletteShowHistory, anim0 = pp.paletteAnimate;
    pp.paletteAnimate = false;
    pp.paletteWidthPct = 70;
    pp.paletteHeightPct = 70;
    pp.paletteMaxRows = 8;
    pp.paletteDensity = 1;
    pp.paletteShowGroups = false;
    pp.paletteShowKeys = false;
    pp.paletteShowHints = true;
    pp.paletteShowDetail = false;
    pp.paletteShowHistory = false;

    components::CmdPalette pal;
    pal.show(components::hubCommands());
    inkcell::Surface s({100, 30});
    components::drawCmdPalette(s, {0, 0, 100, 30}, pal);
    const std::string txt = allRowsText(s);
    check(txt.find("COMMANDS") != std::string::npos && txt.find("Home") != std::string::npos,
          "command palette renders commands with custom options");
    check(txt.find("recent sessions") != std::string::npos,
          "palette keys-off shows description hints");
    check(txt.find("NAV") == std::string::npos,
          "palette group headers toggle hides NAV group header");

    pp.paletteMatchMode = 1;  // Prefix
    components::CmdPalette pal2;
    pal2.show(components::chatCommands());
    pal2.query = "tg";
    pal2.refilter();
    // Skills and prompts on disk are commands too, so some may really hold "tg"
    // (postgres-tuning). Toggle must not match.
    bool scattered = false;
    for (const auto& it : pal2.filtered) {
        std::string hay = it.label + " " + it.hint + " " + it.id + " " + it.group;
        for (char& c : hay) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        scattered = scattered || hay.find("tg") == std::string::npos;
    }
    check(!scattered, "palette Prefix match rejects fuzzy subsequence 'tg'");
    pp.paletteMatchMode = 0;  // Fuzzy
    pal2.refilter();
    check(!pal2.filtered.empty(), "palette Fuzzy match accepts subsequence 'tg'");
    // Case-sensitive matching distinguishes Toggle from toggle.
    pp.paletteCaseSensitive = true;
    pp.paletteMatchMode = 1;
    std::vector<components::CmdItem> caseItems = {
        {"x", "Toggle", "switch", "G", "k"},
        {"y", "Other", "misc", "G", "k"},
    };
    components::CmdPalette palCase;
    palCase.show(caseItems);
    palCase.query = "Toggle";
    palCase.refilter();
    const bool caseHit = !palCase.filtered.empty();
    palCase.query = "toggle";
    palCase.refilter();
    check(caseHit && palCase.filtered.empty(),
          "palette Case Sensitive distinguishes Toggle vs toggle");
    pp.paletteCaseSensitive = false;
    // Minimal/dark backdrops render without crashing or field glyph slop.
    pp.paletteBackdrop = 1;
    components::CmdPalette pal3;
    pal3.show(components::hubCommands());
    inkcell::Surface sDark({90, 24});
    components::drawCmdPalette(sDark, {0, 0, 90, 24}, pal3);
    check(allRowsText(sDark).find("COMMANDS") != std::string::npos,
          "palette Dark backdrop renders palette");
    pp.paletteBackdrop = 2;
    inkcell::Surface sMin({90, 24});
    components::drawCmdPalette(sMin, {0, 0, 90, 24}, pal3);
    check(allRowsText(sMin).find("COMMANDS") != std::string::npos,
          "palette Minimal backdrop renders palette");
    pp.paletteBackdrop = 0;
    // Default category filter: NAV only from chat palette.
    pp.paletteGroup = "NAV";
    components::CmdPalette palGroup;
    palGroup.show(components::chatCommands());
    bool onlyNav = !palGroup.filtered.empty();
    for (const auto& item : palGroup.filtered) onlyNav = onlyNav && item.group == "NAV";
    check(onlyNav && palGroup.filtered.size() < components::chatCommands().size(),
          "palette default category filter restricts to NAV group");
    pp.paletteGroup.clear();

    pp.paletteWidthPct = w0; pp.paletteHeightPct = h0; pp.paletteMaxRows = rows0;
    pp.paletteDensity = dens0; pp.paletteMatchMode = match0;
    pp.paletteShowGroups = grp0; pp.paletteShowKeys = keys0; pp.paletteShowHints = hints0;
    pp.paletteShowDetail = det0; pp.paletteShowHistory = hist0; pp.paletteAnimate = anim0;
    pp.paletteHighlight = true; pp.paletteCaseSensitive = false; pp.paletteBackdrop = 0;
}

int main() {
    std::cout << "UI view tests\n";
    test_empty_state();
    test_selected_block_cues();
    test_drillable_tag();
    test_chat_block_primitives();
    test_chat_transcript_wraps_long_lines();
    test_chat_wrap_cache();
    test_chat_wrap_hanging_indent();
    test_answer_keeps_its_letters();
    test_chat_wrap_cache_incremental_tail();
    test_chat_selection_stays_visible_after_wrap();
    test_chat_prompt_cursor_position();
    test_chat_prompt_keeps_input_while_running();
    test_chat_prompt_empty_no_placeholder();
    test_chat_transcript_empty_state();
    test_chat_nested_sub_block_rendering();
    test_chat_subagent_scope_chrome();
    test_chat_help_and_theme();
    test_ask_dialog_overlay();
    test_home_panels();
    test_agent_view();
    test_steps();
    test_outline_and_inspector();
    test_context_map();
    test_effects();
    test_command_palette_customization();
    std::cout << "\n" << (failures == 0 ? "all passed" : "failures: " + std::to_string(failures)) << "\n";
    return failures == 0 ? 0 : 1;
}
