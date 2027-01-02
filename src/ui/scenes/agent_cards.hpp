#pragma once
// Carries out what a card offers (model/card_actions.hpp decides what that is).
// Shared by Enter, clicks, the card menu and lines in the reader.

#include <cstdlib>
#include <string>

#include "src/tools/builtins/exec_bg.hpp"
#include "src/ui/chat/artifact_browser.hpp"
#include "src/ui/chat/block_reader.hpp"
#include "src/ui/chat/card_menu.hpp"
#include "src/ui/chat/chat_io.hpp"
#include "src/ui/chat/composer_extras.hpp"
#include "src/ui/model/card_actions.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/ui/scenes/chat_metrics.hpp"

namespace leviathan::ui::scenes::carddesk {

inline void say(ShellModel& m, const std::string& text, bool warn = false) {
    chat::Notification n;
    n.id = "card";
    n.severity = warn ? "warn" : "info";
    n.lifetimeMs = metrics::kNoticeMediumMs;
    n.title = text;
    m.notificationStack.push(std::move(n));
}

inline std::string shellQuote(const std::string& s) {
    std::string q = "'";
    for (char c : s) q += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return q + "'";
}

// Read a text on top of whatever is open. Tool text is never markdown.
inline chat::BlockReaderState& read(ShellModel& m, const std::string& title, const std::string& body,
                                    bool prose = false) {
    auto& r = chat::pushBlockReader(m.blockReader, title, body, prose ? m.markdownBackend : 0);
    r.plain = !prose;
    m.timelineFocus = true;
    m.composer.focused = false;
    return r;
}

inline void openFile(ShellModel& m, const cards::Place& p) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(p.path, ec)) {
        say(m, p.path + " isn't there any more", true);
        return;
    }
    auto& r = read(m, p.path, chat::readArtifact(p.path, 8 << 20));
    r.path = p.path;
    r.showLineNumbers = true;
    if (p.from) {
        chat::readerGoTo(r, p.from);
        r.markTo = std::max(p.from, p.to);
    }
}

inline void openEditor(ShellModel& m, const cards::Place& p) {
    const char* e = std::getenv("VISUAL");
    if (!e || !e[0]) e = std::getenv("EDITOR");
    const std::string editor = e && e[0] ? e : "${EDITOR:-nvim}";
    const std::string file = (p.path[0] == '-' ? "./" : "") + p.path;
    if (m.suspendTui) m.suspendTui();
    const int rc = std::system((editor + (p.from ? " +" + std::to_string(p.from) : "") + " " + shellQuote(file)).c_str());
    if (m.resumeTui) m.resumeTui();
    m.fullFrameRequested = true;
    if (rc != 0) say(m, editor + " ended with an error. $EDITOR picks another", true);
}

// A job's output, growing while it runs.
inline void openJob(ShellModel& m, const std::string& id, const std::string& recorded) {
    using tools::builtins::BackgroundExec;
    Json::Value p(Json::objectValue);
    p["session_id"] = id;
    std::string err;
    auto job = BackgroundExec::instance().find(p, err);
    if (!job) {
        auto& r = read(m, (id.empty() ? std::string("background job") : id) + "  ·  as it was then",
                       recorded.empty() ? "(no output kept)" : recorded);
        r.links.tool.clear();
        return;
    }
    auto& r = read(m, job->id, "");
    auto seen = std::make_shared<std::pair<size_t, bool>>(static_cast<size_t>(-1), false);
    r.follow = true;
    r.refresh = [job, seen](chat::BlockReaderState& b) {
        std::lock_guard<std::mutex> lk(job->mu);
        b.title = job->id + "  ·  " +
                  (!job->done ? "running" : job->cancelled ? "stopped" : "exited " + std::to_string(job->exitCode)) +
                  "  ·  $ " + job->label.substr(0, job->label.find('\n'));
        const size_t total = job->cut + job->text.size();
        if (total == seen->first && job->done == seen->second) return false;
        *seen = {total, job->done};
        b.body = job->text.empty() ? std::string(job->done ? "(no output)" : "(nothing yet)") : job->shown();
        b.follow = false;  // from now on only while the cursor is on the last line
        return true;
    };
}

inline void openOutput(ShellModel& m, const cards::Card& c) {
    const std::string cmd = cards::commandOf(c);
    std::string text = cards::resultText(c.result);
    if (c.tool == "!") text = text.find('\n') == std::string::npos ? "" : text.substr(text.find('\n') + 1);
    auto& r = read(m, "$ " + cmd.substr(0, cmd.find('\n')), text.empty() && !c.running ? "(no output)" : text);
    if (!c.running) {
        r.cursor = c.failed ? 1 << 30 : 0;  // a failure explains itself at the end
        return;
    }
    r.follow = true;
    const std::string id = c.row->actionId;
    ShellModel* model = &m;
    r.refresh = [model, id](chat::BlockReaderState& b) {
        const auto& rows = model->activeRows();
        for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
            if (it->kind != TimelineKind::Result || it->actionId != id) continue;
            auto row = std::make_shared<TimelineRow>();
            row->body = it->body;
            const std::string now = cards::resultText(row);
            const bool done = !it->partial;
            if (now == b.body) return false;
            b.body = now;
            if (done) b.follow = false;
            return true;
        }
        return false;
    };
}

inline std::string answersText(const cards::Card& c) {
    const Json::Value norm = tools::normalizeAskParams(c.args);
    std::vector<tools::AskCard> qs;
    std::string err, out;
    if (!tools::parseAskCards(norm, qs, err)) return "The question had a mistake, so nothing was asked:\n" + err;
    const std::string got = cards::resultText(c.result);
    const std::string title = tools::askText(norm["title"]), message = tools::askText(norm["message"]);
    if (!title.empty()) out += title + "\n";
    if (!message.empty()) out += message + "\n";
    if (c.running) out += "\nWaiting for your answer.\n";
    for (const auto& q : qs) {
        if (q.isNote()) continue;
        const std::string head = q.title + "  →  ";
        std::string answer;
        bool has = false;
        for (size_t at = 0; at < got.size();) {
            const size_t end = std::min(got.size(), got.find('\n', at));
            if (got.compare(at, head.size(), head) == 0) {
                answer = got.substr(at + head.size(), end - at - head.size());
                has = true;
                break;
            }
            at = end + 1;
        }
        out += "\n" + (q.title == title && qs.size() == 1 ? std::string("Question") : q.title) + "\n";
        const bool picks = q.type == "choice" || q.type == "multi_choice";
        if (picks) {
            const std::string list = ", " + answer + ", ";
            bool any = false;
            for (const auto& o : q.options) {
                const bool on = has && (q.type == "choice" ? answer == o.label
                                                           : list.find(", " + o.label + ", ") != std::string::npos);
                any = any || on;
                out += std::string(on ? "  ● " : "  ○ ") + o.label + (o.description.empty() ? "" : "  ·  " + o.description) + "\n";
            }
            if (has && !any) out += "  ● " + answer + "  ·  your own words\n";
        } else if (has) out += "  " + answer + "\n";
        if (!has && !c.running) out += "  not answered\n";
    }
    if (c.failed && !got.empty()) out += "\n" + got + "\n";
    return out;
}

// Put a command in the prompt to change. What was there goes into the history.
inline void editCommand(ShellModel& m, const std::string& cmd) {
    if (!tools::askTrim(m.composer.value).empty() && m.composer.value != "!" + cmd) {
        m.pushPromptHistory(m.composer.value);
        say(m, "your draft is in the prompt history");
    }
    m.composer.value = "!" + cmd;
    m.composer.cursor = static_cast<int>(m.composer.value.size());
    m.focusComposer();
}

inline void rerun(ShellModel& m, const std::string& cmd) {
    if (m.running) {
        say(m, "the agent is working. Ctrl-X stops it, then run this", true);
        return;
    }
    if (m.rootAgent)
        if (const std::string gone = m.rootAgent->secrets().firstIn(cmd, false); !gone.empty()) {
            say(m, "the secret \"" + gone + "\" is gone: it was kept for the chat it was typed in", true);
            return;
        }
    // The prompt is his: what he was typing stays.
    const auto draft = m.composer;
    chat::runBangCommand(m, "! " + cmd, 600000);
    m.composer = draft;
}

inline void readShownArtifact(ShellModel& m) {
    const auto* e = m.artifactBrowser.current();
    if (!e) return;
    const std::string path = e->shown().path;
    auto& r = read(m, e->name + (e->versions.size() > 1 ? "  v" + std::to_string(e->shown().n) : ""),
                   chat::readArtifact(path), e->type != "application/json");
    r.path = path;
}

inline void openPage(ShellModel& m, const cards::Card& c) {
    if (c.type == "agent") {
        m.enterSubAgent(c.tool);
        return;
    }
    const std::string kind = c.call ? c.call->actionType : c.row->actionType;
    const auto& items = m.kindPageItems(kind);
    for (size_t i = 0; i < items.size(); ++i) {
        // An import by path goes by its path; the file names it.
        const std::filesystem::path file(items[i].path);
        const std::string stem = file.stem().string(), folder = file.parent_path().filename().string();
        const std::string& n = stem == c.tool || (folder == c.tool && stem == kind) ? c.tool : items[i].name;
        if (n != c.tool && c.tool.rfind(n + ".", 0) != 0 && c.tool.rfind(n + ":", 0) != 0) continue;
        m.openKindItem(kind, static_cast<int>(i));
        m.requestRoute(kind == "workflow" ? PendingRoute::Workflow
                       : kind == "relic"  ? PendingRoute::Relic
                                          : PendingRoute::Feed);
        return;
    }
    say(m, "this agent has no page for " + (kind.empty() ? std::string("") : kind + " ") + c.tool, true);
}

inline void follow(ShellModel& m, const cards::Target& t) {
    if (t.kind == cards::Target::File) openFile(m, t.place);
    else if (t.kind == cards::Target::Job) openJob(m, t.name, {});
    else if (t.kind == cards::Target::Artifact && !chat::openArtifactBrowser(m.artifactBrowser, t.name))
        say(m, t.name + " was deleted since", true);
    if (t.kind == cards::Target::Artifact) chat::closeBlockReader(m.blockReader);
}

inline void readText(ShellModel& m, const cards::Card& c) {
    const TimelineRow& row = *c.row;
    std::string title;
    bool prose = false;
    switch (row.kind) {
        case TimelineKind::User: title = "you", prose = true; break;
        case TimelineKind::Thought: title = "thought", prose = true; break;
        case TimelineKind::Response:
        case TimelineKind::Final: title = m.agentName.empty() ? "response" : m.agentName, prose = true; break;
        case TimelineKind::Error: title = "error"; break;
        case TimelineKind::Status: title = "status"; break;
        case TimelineKind::Stream: title = "raw"; break;
        default: title = row.title.empty() ? "block" : row.title; break;
    }
    std::string body = row.body.empty() ? row.title : row.body;
    if (c.call || c.result) {
        // What came back; what was sent has its own action.
        const auto* src = c.result ? c.result.get() : c.call.get();
        title = (c.tool.empty() ? src->actionType : c.tool) + (c.failed ? "  ·  failed" : "");
        body = c.result ? cards::resultText(c.result) : src->body;
        if (body.empty()) body = c.running ? "(nothing yet)" : "(no output)";
        prose = c.type == "web" || c.type == "agent" ||
                (c.type == "artifact" && tools::askText(c.args["content_type"]) != "application/json");
    }
    auto& r = read(m, title, body, prose);
    r.links.tool = c.tool;
}

inline void perform(ShellModel& m, const cards::Card& c, const std::string& id) {
    if (!c.row || id.empty()) return;
    if (id == "menu") {
        const auto* t = cards::typeOf(c.type);
        chat::openCardMenu(m.cardMenu, c, t ? t->choices.front() : "");
    } else if (id == "text") {
        readText(m, c);
    } else if (id == "file") {
        openFile(m, cards::placeOf(c));
    } else if (id == "editor") {
        openEditor(m, cards::placeOf(c));
    } else if (id == "diff") {
        const auto p = cards::placeOf(c);
        std::string text = c.tool == "apply_patch" ? cards::patchText(c) : cards::resultText(c.result);
        auto& r = read(m, p.path, text);
        r.diff = true;
        r.path = p.path;
        // Start on the first change, not on the line that sums it up.
        size_t at = 0;
        for (int i = 1; at < text.size(); ++i) {
            const size_t end = std::min(text.size(), text.find('\n', at));
            const std::string line = text.substr(at, end - at);
            if (cards::numbered(line, "+-") || (c.tool == "apply_patch" && (line[0] == '+' || line[0] == '-'))) {
                chat::readerGoTo(r, i);
                r.markFrom = r.markTo = 0;
                break;
            }
            at = end + 1;
        }
    } else if (id == "hits") {
        auto& r = read(m, c.tool + "  ·  " + toolCardBody(c.tool, c.args), cards::resultText(c.result));
        r.links.tool = c.tool;
        if (c.tool != "grep" && c.tool != "squeezer") r.links.base = tools::askText(c.args["path"]);
        chat::rebuildBlockReaderLines(r, 100000);
        // Start on the first line that leads somewhere; with one, go there.
        std::vector<int> at;
        for (size_t i = 0; i < r.source.size() && at.size() < 2; ++i)
            if (cards::targetOf(r.source, i, r.links).kind != cards::Target::None) at.push_back(static_cast<int>(i));
        if (!at.empty()) r.cursor = at[0];
        if (at.size() == 1 && c.tool == "grep") follow(m, cards::targetOf(r.source, static_cast<size_t>(at[0]), r.links));
        m.blockReader.wrapW = -1;
    } else if (id == "output") {
        if (c.type == "job" && c.tool == "exec_sessions") {
            readText(m, c);
        } else if (c.type == "job") {
            openJob(m, cards::jobOf(c), cards::resultText(c.result));
        } else openOutput(m, c);
    } else if (id == "rerun") {
        rerun(m, cards::commandOf(c));
    } else if (id == "edit") {
        editCommand(m, cards::commandOf(c));
    } else if (id == "page") {
        openPage(m, c);
    } else if (id == "answers") {
        read(m, "ask_tool", answersText(c));
    } else if (id == "artifact") {
        const std::string name = cards::artifactOf(c);
        int version = 0;
        if (c.args["version"].isInt()) version = c.args["version"].asInt();
        if (!chat::openArtifactBrowser(m.artifactBrowser, name, version)) say(m, name + " was deleted since", true);
        // No room for the preview: go straight to the text, the list is one Esc away.
        else if (const auto& c = m.transcriptWrapCache; c.paintW < 84 && c.paintH < 28) readShownArtifact(m);
    } else if (id == "browser") {
        const std::string url = tools::askText(c.args["url"]);
        if (std::system("command -v xdg-open >/dev/null 2>&1") != 0) say(m, "xdg-open isn't installed", true);
        else if (std::system(("xdg-open " + shellQuote(url) + " >/dev/null 2>&1 &").c_str()) == 0) say(m, "opening " + url);
    } else if (id == "args") {
        std::string body = c.call ? c.call->body : std::string();
        if (!c.args.empty()) {
            Json::StreamWriterBuilder w;
            w["indentation"] = "  ";
            w["emitUTF8"] = true;
            body = Json::writeString(w, c.args);
        }
        read(m, c.tool + "  ·  what was sent", body);
    }
}

}  // namespace leviathan::ui::scenes::carddesk
