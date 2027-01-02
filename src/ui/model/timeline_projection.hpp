#pragma once
// Timeline → transcriptView projection (F4). Out-of-line ShellModel methods.
// Included at the bottom of inkcell_app_model.hpp after ShellModel is complete.

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

#include "inkcell/text.hpp"
#include "src/ui/chat/reply_ink.hpp"

namespace leviathan::ui {

// Display-line count for one source row (aligned with chat wrap semantics).
// Kept local to avoid pulling chat_view.hpp into the model include graph.
inline int countSourceDisplaySpan(const std::string& original, int width) {
    width = std::max(1, width);
    if (original.empty()) return 1;
    // hard-wrap by display width — same family as chat hardWrapUtf8.
    int columns = 0;
    int lines = 1;
    for (size_t i = 0; i < original.size();) {
        size_t len = 1;
        unsigned char ch = static_cast<unsigned char>(original[i]);
        if ((ch & 0xE0) == 0xC0) len = 2;
        else if ((ch & 0xF0) == 0xE0) len = 3;
        else if ((ch & 0xF8) == 0xF0) len = 4;
        if (i + len > original.size()) len = 1;
        int gw = inkcell::text::display_width(original.substr(i, len));
        if (gw <= 0) gw = (len == 1 && original[i] == ' ') ? 1 : 0;
        if (gw == 0) {
            i += len;
            continue;
        }
        if (columns + gw > width && columns > 0) {
            ++lines;
            columns = 0;
        }
        columns += gw;
        i += len;
    }
    return std::max(1, lines);
}

// Middle-ellipsize any unbroken token (path, URL, hash, minified blob) longer
// than `maxTok` columns so one giant line cannot wall the card; the reader and
// /truncate off still show the full text. UTF-8 safe (cuts on code points).
inline std::string ellipsizeLongToken(const std::string& line, int maxTok = 96) {
    if (static_cast<int>(line.size()) <= maxTok) return line;
    std::string out;
    size_t i = 0;
    while (i < line.size()) {
        if (line[i] == ' ') { out += line[i++]; continue; }
        size_t j = i;
        while (j < line.size() && line[j] != ' ') ++j;
        std::string tok = line.substr(i, j - i);
        int w = inkcell::text::display_width(tok);
        if (w > maxTok) {
            const int keepH = maxTok / 2, keepT = maxTok - keepH - 1;
            size_t a = 0;
            int cols = 0;
            while (a < tok.size()) {
                size_t len = 1;
                unsigned char ch = static_cast<unsigned char>(tok[a]);
                if ((ch & 0xE0) == 0xC0) len = 2;
                else if ((ch & 0xF0) == 0xE0) len = 3;
                else if ((ch & 0xF8) == 0xF0) len = 4;
                if (a + len > tok.size()) len = 1;
                int gw = std::max(1, inkcell::text::display_width(tok.substr(a, len)));
                if (cols + gw > keepH) break;
                cols += gw;
                a += len;
            }
            size_t b = tok.size();
            cols = 0;
            while (b > a) {
                size_t st = b - 1;
                while (st > a && (static_cast<unsigned char>(tok[st]) & 0xC0) == 0x80) --st;
                int gw = std::max(1, inkcell::text::display_width(tok.substr(st, b - st)));
                if (cols + gw > keepT) break;
                cols += gw;
                b = st;
            }
            tok = tok.substr(0, a) + "…" + tok.substr(b);
        }
        out += tok;
        i = j;
    }
    return out;
}

// Compact well under a spawned child.
// Live  → tool tail. Done → final reply (responseOutput / row body), not empty stats.
// Height budget matches truncated results (~14). Drill for the full chat.
inline void appendChildWell(std::vector<std::string>& lines, Agent* child,
                            const std::string& name, bool live, int maxLines,
                            const std::string& resultBody = {}) {
    maxLines = std::max(4, std::min(maxLines, 14));
    const std::string nm = name.empty() ? "subagent" : name;

    int acts = 0, ress = 0;
    std::string last;
    std::string finalReply;
    if (child) {
        const auto& evs = child->protocolEvents();
        for (const auto& pe : evs) {
            if (pe.kind == ProtocolEventKind::ACTION) {
                ++acts;
                last = pe.action.name.empty() ? pe.action.type : pe.action.name;
            } else if (pe.kind == ProtocolEventKind::RESULT) {
                ++ress;
            } else if (pe.kind == ProtocolEventKind::THOUGHT && last.empty()) {
                last = "thinking";
            } else if (pe.kind == ProtocolEventKind::RESPONSE) {
                last = "reply";
                if (!pe.text.empty()) finalReply = pe.text;
            }
        }
        // Fallback counts from history when protocol stream is thin/empty.
        if (acts == 0 && ress == 0) {
            const auto lines = child->historySnapshot();
            for (const auto& h : *lines) {
                if (h.find("<action") != std::string::npos) ++acts;
                if (h.find("<result") != std::string::npos) ++ress;
            }
        }
        if (finalReply.empty() && !child->responseOutput().empty())
            finalReply = child->responseOutput();
    }
    if (finalReply.empty() && !resultBody.empty()) {
        // Strip trailing "Nms" meta line the reducer sometimes appends.
        finalReply = resultBody;
        auto nl = finalReply.find_last_of('\n');
        if (nl != std::string::npos) {
            std::string tail = finalReply.substr(nl + 1);
            if (tail.find("ms") != std::string::npos && tail.size() < 24)
                finalReply = finalReply.substr(0, nl);
        }
    }
    if (!live && finalReply.empty()) last = last.empty() ? "done" : last;
    if (!live && !finalReply.empty()) last = "reply";

    std::string head = "    ┌ " + nm + (live ? "  ·  ● LIVE" : "  ·  ○ done");
    if (!last.empty()) head += "  ·  " + last;
    lines.push_back(head);
    int used = 1;

    if (child) {
        const auto& cfg = child->config();
        std::string eng;
        if (!cfg.provider.empty() || !cfg.model.empty()) {
            eng = cfg.provider.empty() ? "?" : cfg.provider;
            eng += "/";
            eng += cfg.model.empty() ? "?" : cfg.model;
        }
        const int li = child->liveIteration();
        const int cap = cfg.iterationCap > 0 ? cfg.iterationCap : 0;
        std::string eline = "    │  ";
        if (!eng.empty()) eline += eng;
        if (live && li > 0) {
            if (!eng.empty()) eline += "  ·  ";
            eline += "iter ";
            eline += std::to_string(li);
            if (cap > 0) {
                eline += "/";
                eline += std::to_string(cap);
            }
        } else if (cap > 0 && !live) {
            if (!eng.empty()) eline += "  ·  ";
            eline += "cap ";
            eline += std::to_string(cap);
        }
        if (eline.size() > 7) {
            lines.push_back(eline);
            ++used;
        }
    }

    {
        char meta[96];
        std::snprintf(meta, sizeof(meta), "    │  %d tools · %d results · hist %zu",
                      acts, ress, child ? child->historyCount() : 0);
        lines.push_back(meta);
        ++used;
    }

    if (live && child) {
        // Live: last few tools only.
        int room = maxLines - used - 1;
        std::vector<std::string> tail;
        const auto& evs = child->protocolEvents();
        for (auto it = evs.rbegin(); it != evs.rend() && static_cast<int>(tail.size()) < room; ++it) {
            if (it->kind != ProtocolEventKind::ACTION && it->kind != ProtocolEventKind::RESULT)
                continue;
            std::string t;
            if (it->kind == ProtocolEventKind::ACTION)
                t = std::string("    │  ▸ ") +
                    (it->action.name.empty() ? it->action.type : it->action.name);
            else
                t = std::string(it->result.ok ? "    │  ✓ " : "    │  ✗ ") + it->result.toolName;
            if (t.size() > 56) t = t.substr(0, 54) + "…";
            tail.push_back(std::move(t));
        }
        std::reverse(tail.begin(), tail.end());
        for (auto& t : tail) {
            lines.push_back(std::move(t));
            ++used;
        }
        lines.push_back("    └ live");
        return;
    }

    // Done: paint final reply (markdown-ish plain lines). Cap to budget.
    if (!finalReply.empty()) {
        int room = maxLines - used - 1;
        if (room < 2) room = 2;
        int shown = 0;
        int total = 0;
        size_t start = 0;
        while (start <= finalReply.size()) {
            size_t end = finalReply.find('\n', start);
            if (end == std::string::npos) end = finalReply.size();
            if (!(start == 0 && end == 0 && finalReply.empty())) {
                ++total;
                if (shown < room) {
                    std::string line = finalReply.substr(start, end - start);
                    // Light md soften — keep readable in the well.
                    if (line.rfind("# ", 0) == 0) line = std::string("▸ ") + line.substr(2);
                    else if (line.rfind("## ", 0) == 0) line = std::string("· ") + line.substr(3);
                    else if (line.rfind("- ", 0) == 0) line = std::string("• ") + line.substr(2);
                    if (line.size() > 72) line = line.substr(0, 70) + "…";
                    lines.push_back("    │  " + line);
                    ++shown;
                }
            }
            if (end == finalReply.size()) break;
            start = end + 1;
        }
        if (total > shown)
            lines.push_back("    │  … " + std::to_string(total - shown) +
                            (total - shown == 1 ? " more line" : " more lines"));
        lines.push_back("    └");
        return;
    }

    lines.push_back("    │  (no reply yet)");
    lines.push_back(live ? "    └ live" : "    └");
}

// Emit one root/nested row into transcriptView.lines (+ optional block index).
// Returns true if the row produced a focusable block.
inline bool ShellModel::projectOneRow(const TimelineRow& row, int ri, int& focusIdx, const std::string& scopeName,
                   bool recordRootLineStart) {
    if (const int f = foldHiding(ri); f >= 0) {
        const TurnFold& fold = folds[static_cast<size_t>(f)];
        if (ri != fold.first) {
            if (recordRootLineStart) rootRowLineStart.push_back(-1);
            return false;
        }
        const int line = static_cast<int>(transcriptView.lines.size());
        if (recordRootLineStart) rootRowLineStart.push_back(line);
        blockRowIndex.push_back(ri);
        blockLineStart.push_back(line);
        const bool on = timelineFocus && focusIdx == selectedBlock;
        transcriptView.lines.push_back(std::string(on ? "› " : "  ") + "▸  " + fold.says);
        transcriptView.lines.push_back("");
        ++focusIdx;
        return true;
    }
    if (row.kind == TimelineKind::Thought && !showThoughts) {
        if (recordRootLineStart) rootRowLineStart.push_back(-1);
        return false;
    }
    if (row.kind == TimelineKind::Thought) {
        bool any = false;
        for (char c : row.body) {
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
                any = true;
                break;
            }
        }
        if (!any) {
            if (recordRootLineStart) rootRowLineStart.push_back(-1);
            return false;
        }
    }
    if (row.kind == TimelineKind::Stream && !showRaw) {
        if (recordRootLineStart) rootRowLineStart.push_back(-1);
        return false;
    }

    bool selected = timelineFocus && (focusIdx == selectedBlock);
    // A result directly under its own action is one IN/OUT card: drop the
    // separator row the action left behind so the pair reads as a unit.
    if (row.kind == TimelineKind::Result && !row.actionId.empty() && ri > 0) {
        const auto& all = activeRows();
        if (ri <= static_cast<int>(all.size())) {
            const TimelineRow& prev = all[static_cast<size_t>(ri - 1)];
            if (prev.kind == TimelineKind::Action && prev.actionId == row.actionId &&
                !prev.collapsed && !transcriptView.lines.empty() &&
                transcriptView.lines.back().empty())
                transcriptView.lines.pop_back();
        }
    }
    if (recordRootLineStart)
        rootRowLineStart.push_back(static_cast<int>(transcriptView.lines.size()));
    blockRowIndex.push_back(ri);
    blockLineStart.push_back(static_cast<int>(transcriptView.lines.size()));

    std::string label;
    switch (row.kind) {
        case TimelineKind::User:
            if (row.title.rfind("parent:", 0) == 0)
                label = "PARENT  " + row.title.substr(7);
            else
                label = "YOU";
            break;
        case TimelineKind::Thought: {
            // Same grammar as tool cards: glyph, name, then dim chips.
            // "…" stays first (block classifier keys on it).
            label = "…  thinking";
            if (!scopeName.empty()) label += "  ·  " + scopeName;
            if (row.startMs > 0 && row.lastMs >= row.startMs) {
                const uint64_t ms = row.lastMs - row.startMs;
                char el[24];
                if (ms < 1000) std::snprintf(el, sizeof(el), "%llums", static_cast<unsigned long long>(ms));
                else std::snprintf(el, sizeof(el), "%.1fs", static_cast<double>(ms) / 1000.0);
                label += std::string("  ·  ") + el;
            }
            int words = 0;
            bool inWord = false;
            for (char c : row.body) {
                const bool sp = (c == ' ' || c == '\n' || c == '\t');
                if (!sp && !inWord) ++words;
                inWord = !sp;
            }
            label += "  ·  " + std::to_string(words) + (words == 1 ? " word" : " words");
            label += row.collapsed ? "  ▸" : "  ▾";
            break;
        }
        case TimelineKind::Action: {
            // Color/rail encode kind; no TOOL/AGENT/FEED/... word prefixes.
            // Header starts with the action name (or type fallback if unnamed).
            label = row.actionName.empty()
                        ? (row.actionType.empty() ? std::string("action") : row.actionType)
                        : row.actionName;
            if (!row.actionId.empty()) label += "  #" + row.actionId;
            if (!row.actionMode.empty()) label += "  " + row.actionMode;
            if (!row.actionMeta.empty()) label += "  " + row.actionMeta;
            // Body args render cleanly below; do NOT duplicate a long command/
            // path preview in the header (was sloppy/truncated header noise).
            if (row.drillable) label += "  ↳";
            if (!row.actionId.empty() && pendingActionIds.count(row.actionId))
                label += row.partial ? "  ·  streaming" : "  ·  running";
            break;
        }
        case TimelineKind::Result: {
            // Color + ✓/✗ already encode result kind/status; no "RESULT" word.
            label = row.ok ? "✓" : "✗";
            if (!row.actionName.empty()) label += "  " + row.actionName;
            if (!row.actionId.empty()) label += "  #" + row.actionId;
            // Result storage has meta first line (ms · bytes · exit). Prefer
            // first line when it looks like meta, else trailing meta line.
            if (!row.body.empty()) {
                std::string metaLine;
                size_t firstNl = row.body.find('\n');
                std::string head = firstNl == std::string::npos ? row.body : row.body.substr(0, firstNl);
                auto looksMeta = [](const std::string& s) {
                    return s.find("ms") != std::string::npos || s.find("exit ") != std::string::npos ||
                           s.find(" bytes") != std::string::npos ||
                           (s.find('B') != std::string::npos && s.find('\n') == std::string::npos &&
                            s.size() < 48);
                };
                if (looksMeta(head) && head.size() < 80) {
                    metaLine = head;
                } else {
                    size_t lastNl = row.body.find_last_of('\n');
                    if (lastNl != std::string::npos && lastNl + 1 < row.body.size()) {
                        std::string tail = row.body.substr(lastNl + 1);
                        if (looksMeta(tail)) metaLine = tail;
                    }
                }
                if (!metaLine.empty() &&
                    (metaLine.find("ms") != std::string::npos || metaLine.find('B') != std::string::npos ||
                     metaLine.find("exit") != std::string::npos || !row.ok)) {
                    if (metaLine.size() > 52) metaLine = metaLine.substr(0, 50) + "…";
                    label += "  ·  " + metaLine;
                }
            }
            if (row.partial) label += "  ·  live";
            if (row.drillable) label += "  ↳";
            break;
        }
        case TimelineKind::Response:
        case TimelineKind::Final:
            label = scopeName.empty() ? "LEVIATHAN" : scopeName;
            if (atRoot() && !row.engine.empty()) label += "  " + row.engine;
            break;
        case TimelineKind::Error:
            label = "✗";
            break;
        case TimelineKind::Ledger:
            label = "≡";
            break;
        case TimelineKind::Status:
            if (row.title == "limit") label = "⚠";
            else if (row.title == "timeout") label = "⏱";
            else if (row.title == "cancel") label = "⏹";
            else if (row.title == "fallback" || row.title == TimelineStore::kRecovery) label = "↺";
            else if (row.title == "harness" || row.title == "finalize") label = "▣";
            else if (row.title == "steer") label = "⟹";
            else if (row.title == "error") label = "✗";
            else label = "·";
            break;
        case TimelineKind::Stream:
            label = "~";
            break;
        case TimelineKind::Log:
            label = row.title.empty() ? "NOTICE" : row.title;
            break;
    }
    // A status is one line: its sign and what it says. Only what is under that
    // line, if anything, becomes a body.
    std::string said;
    if (row.kind == TimelineKind::Status) {
        const size_t from = row.body.find_first_not_of(" \n");
        if (from != std::string::npos) said = row.body.substr(from, row.body.find('\n', from) - from);
        if (!said.empty()) label += "  " + said;
        if (row.collapsed) {
            const auto under = std::count(row.body.begin(), row.body.end(), '\n');
            if (under > 0) label += "  +" + std::to_string(under) + (under == 1 ? " line" : " lines");
        }
    }
    const bool multiSel = selectedBlocks.count(focusIdx) > 0;
    transcriptView.lines.push_back(
        std::string(selected ? "› " : (multiSel ? "▌ " : "  ")) + label);
    {
        if (row.collapsed) {
            if (said.empty()) {
                // Folded, a block still says what it is: its first line and how much is under it.
                const std::string& whole = row.body.empty() ? row.title : row.body;
                const size_t from = whole.find_first_not_of(" \n");
                std::string first = from == std::string::npos ? "" : whole.substr(from, whole.find('\n', from) - from);
                const auto more = std::count(whole.begin() + static_cast<std::ptrdiff_t>(std::min(whole.size(), from + first.size())), whole.end(), '\n');
                transcriptView.lines.push_back("    " + first + (more > 0 ? "  +" + std::to_string(more) + (more == 1 ? " line" : " lines") : ""));
            }
            transcriptView.lines.push_back("");
            ++focusIdx;
            return true;
        }
        const bool childRow =
            (row.kind == TimelineKind::Action || row.kind == TimelineKind::Result) &&
            (row.actionType == "agent" ||
             (rootAgent && !row.actionName.empty() && rootAgent->hasSubAgent(row.actionName)));
        if (childRow) {
            Agent* ch = rootAgent ? rootAgent->getSubAgent(row.actionName) : nullptr;
            bool live = !row.actionId.empty() && pendingActionIds.count(row.actionId);
            // RESULT rows that finished: never treat as live; show final reply.
            if (row.kind == TimelineKind::Result) live = false;
            std::string body = row.body;
            if (body.empty() && ch && !ch->responseOutput().empty())
                body = ch->responseOutput();
            appendChildWell(transcriptView.lines, ch, row.actionName, live, 14, body);
            transcriptView.lines.push_back("");
            ++focusIdx;
            return true;
        }
        // Density: truncateBodies ON = short cards; OFF = near-full body
        // (store safety still caps pathological dumps at 256KB).
        int bodyCap = kMaxBodyLines;
        if (!truncateBodies) {
            bodyCap = 100000;  // effectively full for normal results
        } else if (row.kind == TimelineKind::Thought) {
            bodyCap = 16;
        } else if (row.kind == TimelineKind::Action) {
            bodyCap = 10;
        } else if (row.kind == TimelineKind::Result) {
            bodyCap = 14;
        } else if (row.kind == TimelineKind::Status) {
            bodyCap = 4;
        } else if (row.kind == TimelineKind::Ledger) {
            bodyCap = 10;
        } else if (row.kind == TimelineKind::Response ||
                   row.kind == TimelineKind::Final) {
            bodyCap = 40;
        }

        // Render mode for action/result bodies (pretty / compact / raw).
        std::string renderedBody = row.body;
        if (!said.empty()) {
            const size_t nl = renderedBody.find('\n', renderedBody.find(said));
            renderedBody = nl == std::string::npos ? "" : renderedBody.substr(nl + 1);
        }
        if ((row.kind == TimelineKind::Response || row.kind == TimelineKind::Final) &&
            markdownBackend == 1) {
            // Md4c transcript normalization: strip markers, join tables.
            const auto& parsed = chat::parseMarkdownCached(
                row.body, chat::MarkdownBackend::Md4c);
            std::string flat;
            for (const auto& ml : parsed) {
                if (!flat.empty()) flat += '\n';
                flat += ml.text;
            }
            renderedBody = std::move(flat);
        } else if ((row.kind == TimelineKind::Response || row.kind == TimelineKind::Final) && !showRaw) {
            renderedBody = chat::alignTables(row.body);
        }
        if (row.kind == TimelineKind::Action) {
            // Progressive mode renders args as clean YAML-ish key/value lines
            // consistently from first streamed byte through close (no partial
            // YAML → full JSON visual jump). Raw stays raw.
            BodyRenderMode am = actionBodyMode;
            if (streamingMode == 1 && am != BodyRenderMode::Raw)
                am = BodyRenderMode::PrettyYaml;
            std::string card;
            if (am != BodyRenderMode::Raw && row.actionType == "tool") {
                // Builtins get a card of their own, from the first byte on.
                Json::Value args;
                if (tryParseJsonBody(row.body, args) ||
                    (row.partial && tryParseJsonBody(closePartialJson(row.body), args)) ||
                    xmlParamsToJsonLoose(row.body, args, true))
                    card = toolCardBody(row.actionName, args, row.partial);
            }
            renderedBody = !card.empty() ? sanitizeForDisplay(card)
                                         : formatActionBodyForChat(row.body, am, streamingMode == 1);
        } else if (row.kind == TimelineKind::Result) {
            if (row.partial && streamingMode == 1)
                renderedBody = formatActionBodyForChat(row.body, resultBodyMode, true);
            else
                renderedBody = formatStoredResultBody(row.body, resultBodyMode,
                                                      streamingMode == 1);
        }
        // Trailing blank lines (tool output ends in "\n") would stack on the
        // card separator; the separator alone spaces blocks.
        if (row.kind != TimelineKind::Response && row.kind != TimelineKind::Final)
            while (!renderedBody.empty() &&
                   (renderedBody.back() == '\n' || renderedBody.back() == ' '))
                renderedBody.pop_back();
        if (truncateBodies && row.kind == TimelineKind::Result &&
            (row.partial || row.actionName == "exec" || row.actionName == "exec_output"))
            renderedBody = clipMiddle(renderedBody, bodyCap, row.ok && !row.partial ? 4 : 0);
        int shown = 0;
        int total = 0;
        bool more = false;
        size_t start = 0;
        const std::string& body = renderedBody;
        while (start <= body.size()) {
            size_t end = body.find('\n', start);
            if (end == std::string::npos) end = body.size();
            // Skip a single empty body (no lines).
            if (!(start == 0 && end == 0 && body.empty())) {
                ++total;
                if (!truncateBodies || shown < bodyCap) {
                    std::string ln = body.substr(start, end - start);
                    if (truncateBodies) ln = ellipsizeLongToken(ln);
                    transcriptView.lines.push_back("    " + ln);
                    ++shown;
                } else {
                    more = true;
                    // Keep counting remaining newlines cheaply for the note.
                    if (truncateBodies) {
                        size_t p = end;
                        while (p < body.size()) {
                            if (body[p] == '\n') ++total;
                            ++p;
                        }
                        // last line after final newline already counted via loop structure
                        break;
                    }
                }
            }
            if (end == body.size()) break;
            start = end + 1;
        }
        if (truncateBodies && more && total > shown) {
            transcriptView.lines.push_back(
                "    … " + std::to_string(total - shown) + " more lines");
        }
    }
    transcriptView.lines.push_back("");
    ++focusIdx;
    return true;
}

inline void ShellModel::rebuildInspector() {
    inspectorView.lines.clear();
    inspectorView.lines.push_back("path     " + breadcrumb());
    inspectorView.lines.push_back("status   " + status);
    inspectorView.lines.push_back("bytes    " + std::to_string(tokenBytes));
    inspectorView.lines.push_back("actions  " + std::to_string(actionCount));
    inspectorView.lines.push_back("results  " + std::to_string(resultCount));
    inspectorView.lines.push_back("pending  " + std::to_string(pendingOps));
    inspectorView.lines.push_back("wakes    " + std::to_string(wakeCount));
    inspectorView.lines.push_back("focus    " + std::string(timelineFocus ? "timeline" : "composer"));
    inspectorView.lines.push_back("");
    if (eventLog.empty()) {
        inspectorView.lines.push_back("No protocol events yet.");
    } else {
        for (int i = static_cast<int>(eventLog.size()) - 1;
             i >= 0 && inspectorView.lines.size() < 200; --i)
            inspectorView.lines.push_back(eventLog[static_cast<size_t>(i)]);
    }
    if (inspectorView.stick_bottom) inspectorView.scroll_to_end();
}

inline void ShellModel::finishRebuildScroll() {
    int focusable = static_cast<int>(blockRowIndex.size());
    if (focusable <= 0) selectedBlock = 0;
    else selectedBlock = std::max(0, std::min(selectedBlock, focusable - 1));

    // Live lock policy:
    //   stick_bottom is the single source of truth for auto-follow.
    //   We only auto-follow while stick_bottom is set (set when the operator
    //   is on the last block / scrolls to end). Never force-lock just because
    //   running && composer-focused — that stole navigation mid-turn.
    //   ensureSelectionVisible only on explicit selection moves, otherwise
    //   Ctrl-J/K free-scroll is snapped back every rebuild (last-block fight).
    if (transcriptView.stick_bottom) {
        transcriptView.scroll_to_end();
        selectionNavPending = false;
        // Belt: while pinned to live edge, only the selected block may own ›.
        // Incremental path can leave a stale › on the previous last block.
        if (timelineFocus && focusable > 0 && selectedBlock >= 0 &&
            selectedBlock < static_cast<int>(blockRowIndex.size()) &&
            !transcriptView.lines.empty()) {
            int wantLine = -1;
            const int ri = blockRowIndex[static_cast<size_t>(selectedBlock)];
            if (ri >= 0 && ri < static_cast<int>(rootRowLineStart.size()))
                wantLine = rootRowLineStart[static_cast<size_t>(ri)];
            for (int i = 0; i < static_cast<int>(transcriptView.lines.size()); ++i) {
                auto& line = transcriptView.lines[static_cast<size_t>(i)];
                if (line.size() < 2) continue;
                const bool hasMarker = line.rfind("› ", 0) == 0;
                if (i == wantLine) {
                    if (!hasMarker && line.rfind("  ", 0) == 0)
                        line.replace(0, 2, "› ");
                } else if (hasMarker) {
                    line.replace(0, 2, "  ");
                }
            }
        }
    } else if (selectionNavPending && timelineFocus && focusable > 0) {
        // Do NOT clamp offset here with approximate spans — drawTranscript
        // snaps to the real › line after word-wrap (see selectionNavPending).
        // Calling ensureSelectionVisible with hard-wrap math scrolled past the
        // highlight on upward j/k.
    } else {
        transcriptView.clamp();
        selectionNavPending = false;
    }
    // Inspector is secondary chrome — skip while streaming to save a full
    // eventLog walk every frame. Rebuild on idle / turn boundaries.
    if (!running) rebuildInspector();
}

// Full projection (nested views, filter toggles, selection chrome, load).
inline void ShellModel::rebuildViewsFull() {
    const auto& rows = activeRows();
    transcriptView.lines.clear();
    blockRowIndex.clear();
    blockLineStart.clear();
    rootRowLineStart.clear();
    solveFolds();
    if (rows.empty()) {
        if (atRoot()) timelineState = PageState::Empty;
        projDirtyFrom = rows.size();
        return;
    }
    std::string scopeName = agentName;
    if (!atRoot()) {
        if (Agent* cur = currentAgent()) scopeName = cur->name();
        else if (!agentPath.empty()) scopeName = agentPath.back();
    }
    int focusIdx = 0;
    const bool record = atRoot();
    for (int ri = 0; ri < static_cast<int>(rows.size()); ++ri) {
        projectOneRow(rows[static_cast<size_t>(ri)], ri, focusIdx, scopeName, record);
    }
    if (atRoot() && !rows.empty()) timelineState = PageState::Populated;
    projDirtyFrom = rows.size();
}

// Streaming fast path: re-project only rootRows[projDirtyFrom..).
// Invariants for success:
//   - at root, not timeline-focused
//   - rootRowLineStart.size() == N where N is the previously projected
//     root row count (stable prefix length before this dirty wave)
//   - projDirtyFrom in (0, rootRows.size()]  (0 forces full)
inline bool ShellModel::tryRebuildViewsIncremental() {
    // Timeline focus used to force full rebuild every stream tick (› chrome).
    // projectOneRow already paints › from current selectedBlock on the dirty
    // tail; stable prefix keeps its prior chrome. Allow incremental either way.
    if (!atRoot()) return false;
    if (projDirtyFrom == 0) return false;
    if (projDirtyFrom > rootRows.size()) return false;
    // Map must describe exactly the stable prefix [0, projDirtyFrom).
    // After a previous full/inc pass, size == old rootRows.size() which may
    // be > projDirtyFrom (we dirtied a middle/last row). Accept:
    //   map.size() >= projDirtyFrom  (prefix valid)
    if (rootRowLineStart.size() < projDirtyFrom) return false;

    int cutLine = -1;
    if (projDirtyFrom == rootRowLineStart.size()) {
        // Pure append past previously projected rows.
        cutLine = static_cast<int>(transcriptView.lines.size());
    } else if (rootRowLineStart[projDirtyFrom] >= 0) {
        cutLine = rootRowLineStart[projDirtyFrom];
    } else {
        // Dirty row was filtered last time; find next projected start.
        cutLine = static_cast<int>(transcriptView.lines.size());
        for (size_t j = projDirtyFrom + 1; j < rootRowLineStart.size(); ++j) {
            if (rootRowLineStart[j] >= 0) {
                cutLine = rootRowLineStart[j];
                break;
            }
        }
    }
    if (cutLine < 0 || cutLine > static_cast<int>(transcriptView.lines.size()))
        return false;

    transcriptView.lines.resize(static_cast<size_t>(cutLine));

    // Keep block indices that point only at stable prefix rows.
    std::vector<int> newBlocks;
    newBlocks.reserve(blockRowIndex.size());
    for (int ri : blockRowIndex) {
        if (ri >= 0 && ri < static_cast<int>(projDirtyFrom)) newBlocks.push_back(ri);
    }
    blockRowIndex.swap(newBlocks);
    blockLineStart.resize(blockRowIndex.size());
    rootRowLineStart.resize(projDirtyFrom);

    std::string scopeName = agentName.empty() ? "LEVIATHAN" : agentName;
    if (!agentModel.empty() || !agentProvider.empty()) {
        // scopeName for Response labels is just agentName; model meta added in projectOneRow
    }
    int focusIdx = static_cast<int>(blockRowIndex.size());
    for (size_t ri = projDirtyFrom; ri < rootRows.size(); ++ri) {
        projectOneRow(rootRows[ri], static_cast<int>(ri), focusIdx, scopeName, true);
    }
    if (!rootRows.empty()) timelineState = PageState::Populated;
    projDirtyFrom = rootRows.size();
    return true;
}

inline void ShellModel::rebuildViews() {
    if (batchingEvents) {
        viewRebuildPending = true;
        return;
    }
    viewRebuildPending = false;
    if (parked) {  // nobody is looking; laid out whole when it is opened again
        forceFullProject_ = true;
        return;
    }
    ++viewRebuildCount;

    // Cap eviction shifts indices — always full after that.
    // Nested drill uses nestedRows; keep full path.
    // forceFullProject_: trunc/fmt/selection-index jumps cannot use incremental
    // (stable prefix would keep old density or stale › chrome).
    bool didInc = false;
    const bool forceFull = forceFullProject_;
    forceFullProject_ = false;
    if (!forceFull && atRoot() && projDirtyFrom > 0 && projDirtyFrom <= rootRows.size() &&
        !rootRowLineStart.empty()) {
        didInc = tryRebuildViewsIncremental();
    }
    if (!didInc) {
        rebuildViewsFull();
    }
    ++transcriptVersion;  // wrap cache: dirty-tail rewrap via source snapshot
    finishRebuildScroll();
}

inline void ShellModel::ensureSelectionVisible() {
    // Map selected focusable block → DISPLAY line (wrapped).
    // transcriptView.offset is display-space (see ScrollViewState::content_h).
    // Never trust a stale wrap-cache here — recompute spans from source lines.
    if (selectedBlock < 0 || selectedBlock >= static_cast<int>(blockRowIndex.size()))
        return;
    const int ri = blockRowIndex[static_cast<size_t>(selectedBlock)];
    int sourceLine = -1;
    if (ri >= 0 && ri < static_cast<int>(rootRowLineStart.size()) &&
        rootRowLineStart[static_cast<size_t>(ri)] >= 0) {
        sourceLine = rootRowLineStart[static_cast<size_t>(ri)];
    }
    if (sourceLine < 0) return;

    const int wrapW = transcriptWrapCache.width > 0 ? transcriptWrapCache.width : 100;
    int displayLine = 0;
    int totalDisplay = 0;
    const auto& src = transcriptView.lines;
    for (int i = 0; i < static_cast<int>(src.size()); ++i) {
        int span = countSourceDisplaySpan(src[static_cast<size_t>(i)], wrapW);
        if (i < sourceLine) displayLine += span;
        totalDisplay += span;
    }
    transcriptView.content_h = totalDisplay;

    const int vh = std::max(1, transcriptView.viewport_h);
    const int top = transcriptView.offset;
    const int bot = top + vh - 1;
    // Keep a 1-line pad so the selection rail isn't glued to the edge.
    if (displayLine < top + 1) {
        transcriptView.stick_bottom = false;
        transcriptView.offset = std::max(0, displayLine - 1);
        transcriptView.clamp();
    } else if (displayLine > bot - 1) {
        transcriptView.stick_bottom = false;
        transcriptView.offset = std::max(0, displayLine - vh + 2);
        transcriptView.clamp();
    }
}


}  // namespace leviathan::ui
