#pragma once
// Nested drill + session timeline load/persist (F4b). Out-of-line ShellModel methods.
// Included at the bottom of inkcell_app_model.hpp after ShellModel is complete.

#include <atomic>
#include <chrono>
#include <string>
#include <vector>

namespace leviathan::ui {

inline std::vector<TimelineRow> rowsFromAgent(Agent* agent) {
    std::vector<TimelineRow> out;
    if (!agent) {
        out.push_back({TimelineKind::Error, "missing agent", "No agent instance at this path.", false});
        return out;
    }

    // Nested rows must pass the same hygiene as the root reducer path:
    // drop noise/empty rows, collapse raw harness XML to one-line status.
    // (Root view never shows `<harness ...>` literals; nested used to.)
    // C1: extract <context_ledger> inner text (special LEDGER row).
    auto ledgerInner = [](const std::string& seg, std::string& inner) -> bool {
        auto o = seg.find("<context_ledger>");
        if (o == std::string::npos) return false;
        auto c = seg.find("</context_ledger>", o);
        if (c == std::string::npos) return false;
        inner = seg.substr(o + 16, c - o - 16);
        size_t b = inner.find_first_not_of(" \t\r\n");
        if (b != std::string::npos) inner = inner.substr(b);
        while (!inner.empty() && (inner.back() == ' ' || inner.back() == '\t' ||
                                  inner.back() == '\r' || inner.back() == '\n'))
            inner.pop_back();
        return true;
    };

    auto tidyNested = [&](std::vector<TimelineRow>& rows) {
        std::vector<TimelineRow> kept;
        kept.reserve(rows.size());
        for (auto& row : rows) {
            if (row.kind == TimelineKind::Log && row.title == "noise") continue;
            std::string trimmed = row.body;
            size_t b = trimmed.find_first_not_of(" \t\r\n");
            if (b != std::string::npos) trimmed = trimmed.substr(b);
            while (!trimmed.empty() &&
                   (trimmed.back() == ' ' || trimmed.back() == '\t' ||
                    trimmed.back() == '\r' || trimmed.back() == '\n'))
                trimmed.pop_back();
            if (trimmed.empty()) continue;
            // Mid-body harness segment: cut it out, emit a STATUS row.
            if (auto hp = trimmed.find("<harness"); hp != std::string::npos) {
                std::string code = "harness";
                size_t cp = trimmed.find("code=\"", hp);
                if (cp != std::string::npos) {
                    size_t cs = cp + 6;
                    size_t ce = trimmed.find('"', cs);
                    if (ce != std::string::npos) code = trimmed.substr(cs, ce - cs);
                }
                size_t segEnd = trimmed.size();
                if (auto cl = trimmed.find("</harness>", hp); cl != std::string::npos)
                    segEnd = cl + 10;
                std::string note = code;
                if (code == "PROMOTED") note = "thought-only close accepted (promote)";
                else if (code == "BARE_TEXT") note = "bare text noted \u2014 recovery steered";
                else if (code == "THOUGHT_STALL") note = "stalled: two thought-only generations";
                else if (code == "TOOL_PLAN") note = "tools dictated as text, not executed";
                else if (code == "FINALIZE_ON_STALL") note = "finalization turn entered";
                {
                    std::string inner;
                    const std::string seg = trimmed.substr(hp, segEnd - hp);
                    if (ledgerInner(seg, inner))
                        kept.push_back({TimelineKind::Ledger, "ledger", inner, true});
                    else
                        kept.push_back({TimelineKind::Status, code, note, true});
                }
                std::string cleaned = trimmed.substr(0, hp);
                if (segEnd < trimmed.size()) {
                    if (!cleaned.empty()) cleaned += "\n";
                    cleaned += trimmed.substr(segEnd);
                }
                trimmed = cleaned;
                size_t b2 = trimmed.find_first_not_of(" \t\r\n");
                trimmed = b2 == std::string::npos ? std::string() : trimmed.substr(b2);
                while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t' ||
                                            trimmed.back() == '\r' || trimmed.back() == '\n'))
                    trimmed.pop_back();
                if (trimmed.empty()) continue;
            }
            // Raw protocol <action> in Agent bodies (history fallback):
            // split into text + Action rows like the structured path does.
            if (trimmed.find("<action") != std::string::npos) {
                size_t pos = 0;
                auto pushText = [&](const std::string& seg) {
                    std::string t = seg;
                    size_t b = t.find_first_not_of(" \t\r\n");
                    if (b != std::string::npos) t = t.substr(b);
                    while (!t.empty() && (t.back() == ' ' || t.back() == '\t' ||
                                           t.back() == '\r' || t.back() == '\n'))
                        t.pop_back();
                    if (t.empty()) return;
                    TimelineRow tr = row;
                    tr.kind = TimelineKind::Response;
                    tr.title = row.title;
                    tr.body = t;
                    kept.push_back(std::move(tr));
                };
                while (pos < trimmed.size()) {
                    size_t a = trimmed.find("<action", pos);
                    if (a == std::string::npos) { pushText(trimmed.substr(pos)); break; }
                    if (a > pos) pushText(trimmed.substr(pos, a - pos));
                    size_t gt = trimmed.find('>', a);
                    if (gt == std::string::npos) break;
                    std::string tag = trimmed.substr(a, gt - a);
                    auto attr = [&](const char* key) -> std::string {
                        std::string pat = std::string(key) + "=\"";
                        size_t k = tag.find(pat);
                        if (k == std::string::npos) return "";
                        size_t vs = k + pat.size();
                        size_t ve = tag.find('"', vs);
                        return ve == std::string::npos ? std::string() : tag.substr(vs, ve - vs);
                    };
                    size_t close = trimmed.find("</action>", gt);
                    TimelineRow ar;
                    ar.kind = TimelineKind::Action;
                    ar.ok = true;
                    ar.actionType = attr("type");
                    ar.actionName = attr("name");
                    ar.actionId = attr("id");
                    std::string md = attr("mode");
                    ar.actionMode = md.empty() ? "sync" : md;
                    ar.title = ar.actionType + ":" + ar.actionName + " #" + ar.actionId;
                    if (ar.actionType == "agent") ar.title += "  \u21b3 enter";
                    ar.body = close != std::string::npos ? trimmed.substr(gt + 1, close - gt - 1) : std::string();
                    kept.push_back(std::move(ar));
                    pos = close != std::string::npos ? close + 9 : trimmed.size();
                }
                continue;
            }
            if (trimmed.rfind("<result", 0) == 0) {
                // History-fallback tool results: <result id="x" ok="true"...>body</result>
                std::string rid = "?";
                size_t ip = trimmed.find("id=");
                if (ip != std::string::npos) {
                    size_t is = ip + 4;
                    size_t ie = trimmed.find('"', is);
                    if (ie != std::string::npos) rid = trimmed.substr(is, ie - is);
                }
                size_t gt = trimmed.find('>');
                std::string body = gt != std::string::npos ? trimmed.substr(gt + 1) : trimmed;
                size_t cl = body.rfind("</result>");
                if (cl != std::string::npos) body = body.substr(0, cl);
                bool okFix = trimmed.find("ok=\"true\"") != std::string::npos;
                TimelineRow rr;
                rr.kind = TimelineKind::Result;
                for (auto it = kept.rbegin(); it != kept.rend(); ++it) {
                    if (it->kind != TimelineKind::Action || it->actionId != rid) continue;
                    rr.actionName = it->actionName;
                    // History holds what the model read, typed secrets included.
                    Json::Value args;
                    std::vector<tools::AskCard> cards;
                    std::string ignored;
                    if (it->actionName == "ask_tool" && okFix && tryParseJsonBody(it->body, args) &&
                        tools::parseAskCards(tools::normalizeAskParams(args), cards, ignored)) {
                        const std::string shown = tools::askTranscriptFromOutput(cards, body);
                        const bool secret = std::any_of(cards.begin(), cards.end(), [](const auto& c) {
                            return c.type == "secret";
                        });
                        if (!shown.empty()) body = shown;
                        else if (secret) body = "answered (hidden: it holds a secret)";
                    }
                    break;
                }
                rr.title = "#" + rid;
                rr.actionId = rid;
                rr.body = body;
                rr.ok = okFix;
                kept.push_back(std::move(rr));
                continue;
            }
            if (trimmed.rfind("<harness", 0) == 0) {
                std::string code = "harness";
                size_t cp = trimmed.find("code=\"");
                if (cp != std::string::npos) {
                    size_t cs = cp + 6;
                    size_t ce = trimmed.find('"', cs);
                    if (ce != std::string::npos) code = trimmed.substr(cs, ce - cs);
                }
                std::string note;
                if (code == "PROMOTED") note = "thought-only close accepted (promote)";
                else if (code == "BARE_TEXT") note = "bare text noted \u2014 recovery steered";
                else if (code == "THOUGHT_STALL") note = "stalled: two thought-only generations";
                else if (code == "TOOL_PLAN") note = "tools dictated as text, not executed";
                else if (code == "FINALIZE_ON_STALL") note = "finalization turn entered";
                else note = code;
                {
                    std::string inner;
                    if (ledgerInner(trimmed, inner))
                        kept.push_back({TimelineKind::Ledger, "ledger", inner, true});
                    else
                        kept.push_back({TimelineKind::Status, code, note, true});
                }
                continue;
            }
            row.body = trimmed;
            kept.push_back(std::move(row));
        }
        rows.swap(kept);
    };
    // Prefer structured protocolEvents_ (same Thought/Action/Result/Response
    // path as the parent chat — full palette). Events now accumulate across
    // non-ephemeral prompt() calls. Fall back to history_ only when events
    // are empty (e.g. session restore without event replay).
    const auto& events = agent->protocolEvents();
    if (!events.empty()) {
        for (const auto& pe : events) {
            TimelineRow row = rowFromProtocol(pe);
            if (row.kind == TimelineKind::Result && agent->hasSubAgent(row.actionName)) {
                row.drillable = true;
                row.actionType = "agent";
                if (row.title.find("↳") == std::string::npos) row.title += "  ↳ enter";
            } else if (row.kind == TimelineKind::Action && row.actionType == "agent") {
                row.drillable = agent->hasSubAgent(row.actionName);
            }
            out.push_back(std::move(row));
        }
        // Parent missions that only exist in history_ (User/Parent lines) are
        // not protocol events — prepend missing initiator turns from history
        // so the nested chat still shows who spoke, then the structured body.
        std::vector<TimelineRow> inits;
        const auto lines = agent->historySnapshot();
        for (const auto& h : *lines) {
            TimelineRow row;
            row.ok = true;
            if (h.rfind("User: ", 0) == 0) {
                row.kind = TimelineKind::User;
                row.title = "user";
                row.body = h.substr(6);
            } else if (h.rfind("Parent(", 0) == 0) {
                row.kind = TimelineKind::User;
                auto close = h.find(')');
                std::string from = "parent";
                std::string body = h;
                if (close != std::string::npos) {
                    from = h.substr(7, close - 7);
                    body = (close + 1 < h.size() && h[close + 1] == ':') ? h.substr(close + 2)
                                                                         : h.substr(close + 1);
                    if (!body.empty() && body[0] == ' ') body = body.substr(1);
                }
                row.title = "parent:" + from;
                row.body = body;
            } else {
                continue;
            }
            if (!row.body.empty()) inits.push_back(std::move(row));
        }
        if (!inits.empty()) {
            // Interleave is hard without timestamps; show initiators first then
            // the full structured event stream (matches multi-prompt continuity).
            inits.insert(inits.end(), out.begin(), out.end());
            out.swap(inits);
        }
        tidyNested(out);
        return out;
    }

    // History-only fallback (no structured events).
    const auto lines = agent->historySnapshot();
    for (const auto& h : *lines) {
        TimelineRow row;
        row.ok = true;
        if (h.rfind("User: ", 0) == 0) {
            row.kind = TimelineKind::User;
            row.title = "user";
            row.body = h.substr(6);
        } else if (h.rfind("Parent(", 0) == 0) {
            row.kind = TimelineKind::User;
            auto close = h.find(')');
            std::string from = "parent";
            std::string body = h;
            if (close != std::string::npos) {
                from = h.substr(7, close - 7);
                body = (close + 1 < h.size() && h[close + 1] == ':') ? h.substr(close + 2)
                                                                     : h.substr(close + 1);
                if (!body.empty() && body[0] == ' ') body = body.substr(1);
            }
            row.title = "parent:" + from;
            row.body = body;
        } else if (h.rfind("Agent: ", 0) == 0) {
            row.kind = TimelineKind::Response;
            row.title = "response";
            row.body = h.substr(7);
        } else if (h.rfind("System: ", 0) == 0) {
            row.kind = TimelineKind::Log;
            row.title = "system";
            row.body = h.substr(8);
        } else {
            row.kind = TimelineKind::Log;
            row.title = "note";
            row.body = h;
        }
        if (!row.body.empty()) out.push_back(std::move(row));
    }

    if (out.empty()) {
        if (!agent->responseOutput().empty()) {
            out.push_back({TimelineKind::Final, "final", agent->responseOutput(), true});
        } else {
            out.push_back({TimelineKind::Log, "empty", "No history recorded for this agent yet.", true});
        }
    }
    tidyNested(out);
    return out;
}

// Manual drill only (↳ Enter). Never auto-enter on AGENT action —
// the operator chooses when to open a sub-agent's full chat.
inline bool ShellModel::enterSubAgent(const std::string& name) {
    if (name.empty()) return false;
    Agent* parent = currentAgent();
    if (!parent) parent = rootAgent;
    if (!atRoot() && rootAgent && rootAgent->hasSubAgent(name) &&
        (agentPath.size() == 1 || !parent->hasSubAgent(name))) {
        agentPath.clear();
        parent = rootAgent;
    }
    if (!parent) parent = rootAgent;
    if (!parent || !parent->hasSubAgent(name)) {
        status = "no sub-agent: " + name;
        rebuildViews();
        return false;
    }
    if (!agentPath.empty() && agentPath.back() == name) {
        refreshNested();
        return true;
    }
    agentPath.push_back(name);
    {
        Agent* sub = parent->getSubAgent(name);
        // Restored sessions: fresh subagent instances have empty history
        // until loadSession runs — drill showed "No history recorded".
        if (sub && sub->historyCount() == 0 && !activeSessionId.empty()) {
            sub->loadSession(activeSessionId + "__subagent__" + name);
        }
        auto rows = rowsFromAgent(sub);
        nestedRows.assign(std::make_move_iterator(rows.begin()),
                          std::make_move_iterator(rows.end()));
    }
    selectedBlock = 0;
    timelineFocus = false;
    composer.focused = true;
    transcriptView.stick_bottom = true;
    rebuildViews();
    return true;
}

inline bool ShellModel::enterSelected() {
    const TimelineRow* row = selectedRow();
    if (!row) return false;
    // Agent actions still drill into nested history (existing contract).
    if (row->drillable && !row->actionName.empty())
        return enterSubAgent(row->actionName);

    // Default click: open full-text reader for any body-bearing block.
    std::string body = row->body.empty() ? row->title : row->body;
    if (body.empty()) return false;

    std::string title;
    switch (row->kind) {
        case TimelineKind::User: title = "you"; break;
        case TimelineKind::Thought: title = "thought"; break;
        case TimelineKind::Response:
        case TimelineKind::Final: title = agentName.empty() ? "response" : agentName; break;
        case TimelineKind::Result:
            title = std::string(row->ok ? "result" : "result · error");
            if (!row->actionName.empty()) title += " · " + row->actionName;
            break;
        case TimelineKind::Action:
            title = row->actionType.empty() ? "action" : row->actionType;
            if (!row->actionName.empty()) title += " · " + row->actionName;
            break;
        case TimelineKind::Error: title = "error"; break;
        case TimelineKind::Status: title = "status"; break;
        case TimelineKind::Stream: title = "raw"; break;
        case TimelineKind::Log: title = row->title.empty() ? "notice" : row->title; break;
        default: title = row->title.empty() ? "block" : row->title; break;
    }
    chat::openBlockReader(blockReader, std::move(title), std::move(body), markdownBackend);
    timelineFocus = true;
    composer.focused = false;
    return true;
}

inline bool ShellModel::goBack() {
    if (blockReader.open) {
        chat::closeBlockReader(blockReader);
        return true;
    }
    if (agentPath.empty()) return false;
    agentPath.pop_back();
    if (agentPath.empty()) {
        nestedRows.clear();
    } else {
        Agent* parent = rootAgent;
        for (size_t i = 0; i + 1 < agentPath.size(); ++i) {
            if (!parent) break;
            parent = parent->getSubAgent(agentPath[i]);
        }
        auto rows = rowsFromAgent(parent ? parent->getSubAgent(agentPath.back()) : nullptr);
        nestedRows.assign(std::make_move_iterator(rows.begin()),
                          std::make_move_iterator(rows.end()));
    }
    selectedBlock = 0;
    timelineFocus = true;
    composer.focused = false;
    rebuildViews();
    return true;
}

inline void ShellModel::refreshNested() {
    if (atRoot()) return;
    // Vet-fix: refreshNested runs per child token and rebuilds an entire
    // timeline view from the agent's protocol event log — at 50+ tokens/sec
    // noticeable stalls come from this path, NOT from the apply() route.
    // Cache: budget gated by elapsed wall time; correctness gated by
    // child protocol events growth (size + last child sees a *new*
    // finely-delivered token).
    Agent* cur = currentAgent();
    if (cur) {
        const int64_t now =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count();
        if (now - lastNestedRefreshMs < 100) return;
        lastNestedRefreshMs = now;
    }
    {
        auto rows = rowsFromAgent(cur);
        nestedRows.assign(std::make_move_iterator(rows.begin()),
                          std::make_move_iterator(rows.end()));
    }
    rebuildViews();
}

inline void ShellModel::reannotateDrillable() {
    // Session restore deserializes drillable flags from disk, but those can be
    // stale/false when the live Agent tree was rebuilt (or when older timelines
    // never set actionName). Re-resolve against the current rootAgent so ↳ Enter
    // works after resume the same way it does on first-start live turns.
    if (!rootAgent) return;
    auto fix = [this](TimelineRow& row) {
        // Recover agent name from titles when older/partial rows lost actionName.
        if (row.actionName.empty()) {
            // Live titles: "agent:reader  ↳ enter" / Result titles often include the name.
            auto recover = [](const std::string& s) -> std::string {
                // "agent:NAME" prefix
                if (s.rfind("agent:", 0) == 0) {
                    std::string n = s.substr(6);
                    auto sp = n.find_first_of(" \t");
                    if (sp != std::string::npos) n = n.substr(0, sp);
                    return n;
                }
                return {};
            };
            std::string n = recover(row.title);
            if (n.empty()) n = recover(row.actionType == "agent" ? row.title : "");
            if (!n.empty() && rootAgent->hasSubAgent(n)) {
                row.actionName = n;
                row.actionType = "agent";
            }
        }
        const bool isAgentish =
            row.actionType == "agent" ||
            (row.kind == TimelineKind::Action && !row.actionName.empty() &&
             rootAgent->hasSubAgent(row.actionName)) ||
            (row.kind == TimelineKind::Result && !row.actionName.empty() &&
             rootAgent->hasSubAgent(row.actionName));
        if (!isAgentish) {
            // Don't force-clear non-agent drillable (none today); only agent rows.
            if (row.actionType == "agent") row.drillable = false;
            return;
        }
        if (row.actionName.empty() || !rootAgent->hasSubAgent(row.actionName)) {
            row.drillable = false;
            return;
        }
        row.drillable = true;
        if (row.actionType.empty()) row.actionType = "agent";
        if (row.title.find("↳") == std::string::npos) row.title += "  ↳ enter";
    };
    for (auto& row : rootRows) fix(row);
    for (auto& row : nestedRows) fix(row);
}

inline void ShellModel::loadSessionRecords(const std::vector<SessionRecord>& records) {
    rootRows.clear();
    for (const auto& record : records) {
        TimelineRow row;
        row.body = record.content;
        row.ok = true;
        switch (record.role) {
            case SessionRecord::USER:
                row.kind = TimelineKind::User;
                row.title = "you";
                break;
            case SessionRecord::AGENT:
                row.kind = TimelineKind::Response;
                row.title = "response";
                break;
            case SessionRecord::TOOL_CALL:
                row.kind = TimelineKind::Action;
                row.title = "tool call";
                break;
            case SessionRecord::TOOL_RESULT:
                row.kind = TimelineKind::Result;
                row.title = "tool result";
                break;
            case SessionRecord::SYSTEM:
                row.kind = TimelineKind::Log;
                row.title = "system";
                break;
        }
        rootRows.push_back(std::move(row));
    }
    reannotateDrillable();
    timelineState = rootRows.empty() ? PageState::Empty : PageState::Populated;
    selectedBlock = 0;
    markProjFull();
    rebuildViews();
}

// Prefer structured ui_timeline when present (exact live parity).
// Fall back to records projection when older sessions lack the field.
inline void ShellModel::loadSessionUi(const Session& session) {
    activeProtocolRows.clear();
    pendingActionIds.clear();
    completedResultIds.clear();
    pendingOps = 0;
    if (!session.uiTimelineJson.empty()) {
        auto rows = deserializeTimeline(session.uiTimelineJson);
        if (!rows.empty()) {
            rootRows.assign(std::make_move_iterator(rows.begin()),
                            std::make_move_iterator(rows.end()));
            // Critical: re-bind ↳ drill targets to the LIVE agent tree.
            // Without this, resume shows agent rows but Enter is a no-op
            // (drillable false / empty actionName / subagent not resolved).
            reannotateDrillable();
            timelineState = PageState::Populated;
            selectedBlock = 0;
            markProjFull();
            rebuildViews();
            return;
        }
    }
    loadSessionRecords(session.records);
}

// Snapshot live rootRows onto the session file so resume == live.
// Non-blocking: coalesced async writer (session/perf audit commitAsync).
// Call persistUiTimelineFlush() on process exit if hard durability required.
inline void ShellModel::persistUiTimeline() {
    if (activeSessionId.empty()) return;
    if (session::activeSession().isEphemeral()) return;
    // Armed by /new and nothing said yet: no file for it.
    if (std::all_of(rootRows.begin(), rootRows.end(), [](const TimelineRow& r) {
            return r.kind == TimelineKind::Log && r.title == "new session";
        }))
        return;
    // Keep process-wide SessionRef aligned (single active id).
    if (!parked) session::activeSession().set(activeSessionId, false);
    std::vector<TimelineRow> snap(rootRows.begin(), rootRows.end());
    std::string json = serializeTimeline(snap);
    static std::atomic<uint64_t> gen{1};
    session::UiTimelineCommit c;
    c.sessionId = activeSessionId;
    c.baseDir = rootAgent ? rootAgent->sessionMgr().baseDir() : std::string{};
    c.uiTimelineJson = std::move(json);
    c.agentName = agentName;
    c.model = agentModel;
    c.provider = agentProvider;
    c.manifestPath = activeManifestPath;
    if (c.manifestPath.empty() && rootAgent &&
        !rootAgent->config().manifestPath.empty())
        c.manifestPath = rootAgent->config().manifestPath;
    c.generation = gen.fetch_add(1, std::memory_order_relaxed);
    session::AsyncUiTimelineWriter::instance().enqueue(std::move(c));
}

inline void ShellModel::persistUiTimelineFlush() {
    session::AsyncUiTimelineWriter::instance().flush();
}

inline void ShellModel::clearTranscript() {
    rootRows.clear();
    nestedRows.clear();
    activeProtocolRows.clear();
    pendingActionIds.clear();
    completedResultIds.clear();
    pendingOps = 0;
    selectedBlock = 0;
    // A cleared/new transcript must not retain edit history or selection
    // state from the previous session: /undo after /clear or /new used to
    // resurrect old rows+Agent history under the new session id.
    blockUndoStack.clear();
    blockRedoStack.clear();
    selectedBlocks.clear();
    blockVisualMode = BlockVisualMode::None;
    blockVisualAnchor = 0;
    pendingSteerBuffer.clear();
    pendingContinue = false;
    markProjFull();
    rebuildViews();
}


// ── Manifest page ring (Ctrl-J/K) ────────────────────────────────────
// One page per manifest KIND owned by the active agent — Chat, Workflows,
// Tools, Relics, Feeds — never one page per manifest instance. Each kind
// page is a browser of the owned instances; Enter opens the instance,
// Backspace returns to the kind list.
inline void ShellModel::buildManifestPages() {
    manifestPages.clear();
    manifestKindItems.clear();
    const std::string agentPath = activeManifestPath;
    ManifestPageRef chat;
    chat.kind = "chat";
    chat.path = agentPath;
    chat.name = agentName.empty() ? std::string("chat") : agentName;
    manifestPages.push_back(chat);
    manifestPagesForPath = agentPath;
    if (agentPath.empty()) return;

    const std::string& mdir = dashboard.manifestDir;
    auto agents = catalog::discoverAgents(mdir);
    const catalog::AgentEntry* mine = nullptr;
    const std::string wantAbs = catalog::absPath(agentPath);
    for (const auto& a : agents) {
        if (catalog::absPath(a.manifestPath) == wantAbs) {
            mine = &a;
            break;
        }
    }
    std::map<std::string, std::set<std::string>> seenPaths;
    auto addItem = [&](const std::string& kind, const std::string& path,
                       const std::string& name) {
        if (path.empty()) return;
        if (!seenPaths[kind].insert(catalog::absPath(path)).second) return;
        ManifestPageRef pg;
        pg.kind = kind;
        pg.path = path;
        pg.name = name.empty() ? std::filesystem::path(path).parent_path().filename().string()
                               : name;
        manifestKindItems[kind].push_back(std::move(pg));
    };
    std::string relDir;
    {
        auto p = std::filesystem::path(wantAbs);
        auto root = catalog::resolveManifestsRoot(p);
        if (!root.empty()) {
            std::error_code ec;
            auto rel = std::filesystem::relative(p.parent_path(), root, ec);
            if (!ec) relDir = rel.generic_string();
        }
    }
    // Owned workflows on disk (workflows/ dir) even when not import-listed.
    if (!relDir.empty()) {
        for (const auto& e : catalog::discoverManifestsCached(mdir)) {
            if (e.kind != "workflow") continue;
            if (catalog::workflowOwnerOf(e) == relDir)
                addItem("workflow", e.path, e.name);
        }
    }
    if (mine) {
        for (const char* wantKind : {"workflow", "tool", "relic", "feed"}) {
            for (const auto& o : mine->owned) {
                if (o.kind != wantKind || !o.exists || o.resolved.empty()) continue;
                addItem(o.kind, o.resolved, o.name);
            }
        }
    }
    // One ring page per manifest KIND, always (even when empty) so the ring is
    // stable: Chat → Workflows → Tools → Relics → Feeds.
    for (const char* kind : {"workflow", "tool", "relic", "feed"}) {
        auto& items = manifestKindItems[kind];
        std::sort(items.begin(), items.end(),
                  [](const ManifestPageRef& a, const ManifestPageRef& b) {
                      return a.name < b.name;
                  });
        ManifestPageRef pg;
        pg.kind = kind;
        pg.path.clear();
        pg.name = std::string(kind) == "workflow" ? "Workflows"
                  : std::string(kind) == "tool"   ? "Tools"
                  : std::string(kind) == "relic"  ? "Relics"
                                                  : "Feeds";
        manifestPages.push_back(std::move(pg));
    }
}

inline const std::vector<ShellModel::ManifestPageRef>&
ShellModel::kindPageItems(const std::string& kind) {
    if (manifestPages.empty() || manifestPagesForPath != activeManifestPath)
        buildManifestPages();
    return manifestKindItems[kind];
}

inline void ShellModel::openKindItem(const std::string& kind, int idx) {
    const auto& items = kindPageItems(kind);
    if (idx < 0 || idx >= static_cast<int>(items.size())) return;
    const auto& it = items[static_cast<size_t>(idx)];
    pageKindIndex = idx;
    pageKindList = false;
    detailFromKindList = true;
    if (kind == "workflow") {
        activeWorkflowManifestPath = it.path;
        activeWorkflowName = it.name;
    } else if (kind == "tool") {
        activeToolManifestPath = it.path;
        activeToolName = it.name;
    } else if (kind == "relic") {
        activeRelicManifestPath = it.path;
        activeRelicName = it.name;
    } else if (kind == "feed") {
        activeFeedManifestPath = it.path;
    }
}

inline bool ShellModel::cycleManifestPage(int dir) {
    if (dir == 0) return false;
    if (manifestPages.empty() || manifestPagesForPath != activeManifestPath)
        buildManifestPages();
    if (manifestPages.size() < 2) return false;

    auto routeFor = [](const std::string& kind) {
        if (kind == "workflow") return PendingRoute::Workflow;
        if (kind == "tool") return PendingRoute::Tool;
        if (kind == "relic") return PendingRoute::Relic;
        if (kind == "feed") return PendingRoute::Feed;
        return PendingRoute::Agent;
    };
    auto rowFor = [](const ManifestPageRef& pg) {
        return pg.kind == "chat" ? std::string("chat") : pg.name;
    };

    int cur = 0;
    for (int i = 0; i < static_cast<int>(manifestPages.size()); ++i) {
        const auto& pg = manifestPages[static_cast<size_t>(i)];
        bool here = false;
        if (pg.kind == "chat")
            here = (activePage == "Chat");
        else if (pg.kind == "workflow")
            here = (activePage == "Workflow");
        else if (pg.kind == "tool")
            here = (activePage == "Tool");
        else if (pg.kind == "relic")
            here = (activePage == "Relic");
        else if (pg.kind == "feed")
            here = (activePage == "Feed");
        if (here) {
            cur = i;
            break;
        }
    }
    const int n = static_cast<int>(manifestPages.size());
    const int next = ((cur + dir) % n + n) % n;
    const auto& pg = manifestPages[static_cast<size_t>(next)];
    if (pg.kind == "chat") {
        pageKindList = false;
        detailFromKindList = false;
    } else {
        pageKindList = true;
        detailFromKindList = false;
        pageKindIndex = 0;
    }
    routeAnimDir = dir > 0 ? 1 : -1;
    dashboard.flashNotice("page · " + rowFor(pg) + "  (ctrl-j/k)");
    pageKindCycleRoute = true;
    requestRoute(routeFor(pg.kind));
    return true;
}

}  // namespace leviathan::ui
