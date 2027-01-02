#pragma once
// What Enter, a click and "o" do on a chat card. Every kind of card names the
// things it can do, its own first choice, and Settings > CARDS can change that
// choice. Nothing here draws or runs anything: see scenes/agent_cards.hpp.

#include "src/ui/model/timeline_codec.hpp"
#include "src/ui/model/tool_cards.hpp"

#include <json/json.h>

#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace leviathan::ui::cards {

struct Action {
    char key;           // picks it in the menu
    std::string id;     // what Settings stores
    std::string title;  // "Open the file"
    std::string what;   // the file, the command: what it acts on
};

// One call: its arguments and its result, whichever of the two is selected.
// Copies, because rows move while a turn runs.
struct Card {
    std::shared_ptr<const TimelineRow> row, call, result;
    std::string tool;  // "fs_read", or the agent's or workflow's name
    std::string type;  // one of types()
    Json::Value args{Json::objectValue};
    bool running = false;
    bool failed = false;
};

struct Type {
    const char* id;
    const char* label;  // Settings row
    const char* desc;
    std::vector<std::string> choices;  // the built-in default first
};

// "menu" asks every time.
inline const std::vector<Type>& types() {
    static const std::vector<Type> all = {
        {"command", "Command", "exec, when it worked", {"output", "rerun", "edit", "menu"}},
        {"failed", "Failed Command", "exec, when it failed", {"menu", "edit", "rerun", "output"}},
        {"read", "File Read", "fs_read", {"file", "text", "editor", "menu"}},
        {"edit", "File Edit", "fs_write and apply_patch", {"diff", "file", "editor", "menu"}},
        {"search", "Search", "grep", {"hits", "text", "menu"}},
        {"listing", "Listing", "list, tree and squeezer", {"hits", "text", "menu"}},
        {"web", "Web Page", "web_fetch", {"text", "browser", "menu"}},
        {"artifact", "Artifact", "artifact", {"artifact", "text", "menu"}},
        {"job", "Background Job", "a command left running", {"output", "text", "menu"}},
        {"question", "Question", "ask_tool", {"answers", "text", "menu"}},
        {"agent", "Sub-agent", "a call to another agent", {"page", "text", "menu"}},
        {"module", "Workflow, Relic, Feed", "a call to another manifest", {"page", "text", "menu"}},
    };
    return all;
}

inline const Type* typeOf(const std::string& id) {
    for (const auto& t : types())
        if (id == t.id) return &t;
    return nullptr;
}

inline std::string choiceLabel(const std::string& id) {
    static const std::map<std::string, std::string> names = {
        {"output", "Output"}, {"rerun", "Run Again"}, {"edit", "Edit And Run"}, {"menu", "Ask Me"},
        {"file", "Open File"}, {"text", "Read Text"}, {"editor", "My Editor"}, {"diff", "Diff"},
        {"hits", "Jump To It"}, {"browser", "Web Browser"}, {"artifact", "Open It"},
        {"answers", "Answers"}, {"page", "Its Page"}};
    auto it = names.find(id);
    return it == names.end() ? id : it->second;
}

// ── reading a card ───────────────────────────────────────────────────

// A stored result opens with "12ms · 4B · exit 1"; the rest is the tool's text.
inline bool isMetaLine(const std::string& line) {
    size_t at = 0;
    bool any = false;
    for (const char* part : {"ms", "B", "exit "}) {
        size_t i = at;
        if (any) {
            if (line.compare(i, 4, " · ") != 0) return i == line.size();
            i += 4;
        }
        const bool word = part[0] == 'e';
        if (word) {
            if (line.compare(i, 5, part) != 0) continue;
            i += 5;
            if (i < line.size() && line[i] == '-') ++i;
        }
        const size_t digits = i;
        while (i < line.size() && line[i] >= '0' && line[i] <= '9') ++i;
        if (i == digits) continue;
        if (!word) {
            const std::string unit = part;
            if (line.compare(i, unit.size(), unit) != 0) continue;
            i += unit.size();
        }
        any = true;
        at = i;
    }
    return any && at == line.size();
}

inline std::string resultText(const std::shared_ptr<const TimelineRow>& r) {
    if (!r) return {};
    const std::string& b = r->body;
    const size_t nl = b.find('\n');
    if (!isMetaLine(b.substr(0, nl))) return b;
    return nl == std::string::npos ? std::string() : b.substr(nl + 1);
}

// "12 | text", "12 + text", "12 - text": the number, or 0.
inline int numbered(const std::string& line, const char* marks) {
    size_t i = line.find_first_not_of(' ');
    if (i == std::string::npos) return 0;
    int n = 0;
    const size_t from = i;
    for (; i < line.size() && line[i] >= '0' && line[i] <= '9' && i - from < 8; ++i) n = n * 10 + (line[i] - '0');
    if (i == from || i + 1 >= line.size() || line[i] != ' ') return 0;
    return std::string(marks).find(line[i + 1]) == std::string::npos ? 0 : n;
}

struct Place {
    std::string path;
    int from = 0, to = 0;  // lines; 0 is "the whole file"
    bool operator==(const Place& o) const { return path == o.path && from == o.from && to == o.to; }
    std::string text() const {
        return path + (from ? ":" + std::to_string(from) + (to > from ? "-" + std::to_string(to) : "") : "");
    }
};

// Lines of `text` that carry numbers, first and last.
inline void spanOf(const std::string& text, const char* marks, Place& p) {
    size_t at = 0;
    while (at < text.size()) {
        const size_t end = std::min(text.size(), text.find('\n', at));
        if (const int n = numbered(text.substr(at, end - at), marks)) {
            if (!p.from) p.from = n;
            p.to = n;
        }
        at = end + 1;
    }
}

inline std::vector<std::string> patchFiles(const std::string& patch) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at < patch.size()) {
        const size_t end = std::min(patch.size(), patch.find('\n', at));
        const std::string line = patch.substr(at, end - at);
        for (const char* k : {"*** Update File: ", "*** Add File: ", "*** Move to: "})
            if (line.rfind(k, 0) == 0) {
                std::string p = tools::askTrim(line.substr(std::string(k).size()));
                if (std::string(k) == "*** Move to: " && !out.empty()) out.back() = p;
                else out.push_back(p);
            }
        at = end + 1;
    }
    return out;
}

inline std::string patchText(const Card& c) {
    for (const char* k : {"patch", "patch_text"})
        if (c.args[k].isString()) return c.args[k].asString();
    return c.call && c.call->body.find("*** Begin Patch") != std::string::npos ? c.call->body : std::string();
}

// Where a read or an edit happened.
inline Place placeOf(const Card& c) {
    Place p;
    if (c.tool == "apply_patch") {
        const auto files = patchFiles(patchText(c));
        if (!files.empty()) p.path = files[0];
        return p;
    }
    p.path = tools::askText(c.args["path"]);
    if (c.type == "read") {
        if (c.args.isMember("offset") || c.args.isMember("start_line") || c.args.isMember("limit") ||
            c.args.isMember("end_line"))
            spanOf(resultText(c.result), "|", p);
    } else if (c.type == "edit") {
        spanOf(resultText(c.result), "+-", p);
    }
    return p;
}

// The command as he would type it.
inline std::string commandOf(const Card& c) {
    toolcard::Args a{c.args, {}};
    std::string cmd = a.str({"command", "cmd", "input"});
    if (cmd.empty() && c.args["argv"].isArray())
        for (const auto& x : c.args["argv"]) {
            const std::string s = tools::askText(x);
            const bool plain = !s.empty() && s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                                                 "0123456789_-+=./:,@%") == std::string::npos;
            std::string q = "'";
            for (char ch : s) q += ch == '\'' ? std::string("'\\''") : std::string(1, ch);
            cmd += (cmd.empty() ? "" : " ") + (plain ? s : q + "'");
        }
    while (!cmd.empty() && (cmd.back() == '\n' || cmd.back() == ' ')) cmd.pop_back();
    const std::string cwd = a.str({"cwd"});
    if (!cmd.empty() && !cwd.empty() && cwd != ".") {
        std::string q = "'";
        for (char ch : cwd) q += ch == '\'' ? std::string("'\\''") : std::string(1, ch);
        cmd = "cd " + q + "' && " + (cmd.find('\n') == std::string::npos ? cmd : "{ " + cmd + "\n}");
    }
    return cmd;
}

inline std::string jobOf(const Card& c) {
    std::string id = tools::askText(c.args["session_id"]);
    if (id.empty()) id = tools::askText(c.args["id"]);
    if (id.empty()) {
        // exec in the background answers with "bg-1 running for ...".
        const std::string t = resultText(c.result);
        if (t.rfind("bg-", 0) == 0) id = t.substr(0, t.find_first_of(" \n"));
    }
    return id;
}

inline std::string artifactOf(const Card& c) {
    toolcard::Args a{c.args, {}};
    const std::string ns = a.str({"namespace"}), key = a.str({"key", "name"});
    return ns.empty() || ns == "default" ? key : key.empty() ? std::string() : ns + "/" + key;
}

inline std::string typeFor(const std::string& kind, const std::string& tool, const Card& c) {
    if (kind == "agent") return "agent";
    if (kind == "workflow" || kind == "relic" || kind == "feed") return "module";
    if (tool == "exec") {
        bool bg = false;
        if (tools::askBool(c.args["background"], bg) && bg) return "job";
        return c.failed ? "failed" : "command";
    }
    static const std::map<std::string, std::string> byTool = {
        {"fs_read", "read"},       {"fs_write", "edit"},     {"apply_patch", "edit"},
        {"grep", "search"},        {"list", "listing"},      {"tree", "listing"},
        {"squeezer", "listing"},   {"web_fetch", "web"},     {"artifact", "artifact"},
        {"exec_output", "job"},    {"exec_kill", "job"},     {"exec_sessions", "job"},
        {"ask_tool", "question"}};
    auto it = byTool.find(tool);
    return it == byTool.end() ? std::string() : it->second;
}

inline Card cardAt(const std::deque<TimelineRow>& rows, const TimelineRow* row) {
    Card c;
    if (!row) return c;
    c.row = std::make_shared<TimelineRow>(*row);
    if (row->kind == TimelineKind::Log && row->title[0] == '!' && row->body.rfind("$ ", 0) == 0) {
        // His own "!command".
        c.result = c.row;
        c.tool = "!";
        c.failed = !row->ok;
        c.args["command"] = row->body.substr(2, row->body.find('\n') - 2);
        c.type = c.failed ? "failed" : "command";
        return c;
    }
    if (row->kind == TimelineKind::Action) c.call = c.row;
    else if (row->kind == TimelineKind::Result) c.result = c.row;
    else return c;
    // The other half: nearest row with the same id, in the right direction.
    long at = -1;
    for (size_t i = 0; i < rows.size(); ++i)
        if (&rows[i] == row) at = static_cast<long>(i);
    if (at >= 0 && !row->actionId.empty()) {
        const long step = c.call ? 1 : -1;
        const auto want = c.call ? TimelineKind::Result : TimelineKind::Action;
        for (long i = at + step; i >= 0 && i < static_cast<long>(rows.size()); i += step) {
            const auto& r = rows[static_cast<size_t>(i)];
            if (r.actionId != row->actionId) continue;
            if (r.kind == row->kind) break;  // ids start over in a later turn
            if (r.kind == want) {
                (c.call ? c.result : c.call) = std::make_shared<TimelineRow>(r);
                break;
            }
        }
    }
    c.tool = row->actionName;
    c.running = !c.result || c.result->partial;
    c.failed = c.result && !c.result->partial && !c.result->ok;
    if (c.call) {
        Json::Value v;
        if ((tryParseJsonBody(c.call->body, v) || xmlParamsToJsonLoose(c.call->body, v, true)) && v.isObject())
            c.args = toolcard::canonical(c.tool, v);
    }
    std::string kind = c.call ? c.call->actionType : row->actionType;
    if (row->drillable) kind = "agent";
    c.type = typeFor(kind, c.tool, c);
    return c;
}

// ── what it can do ───────────────────────────────────────────────────

inline Action make(const std::string& id, const std::string& what = {}) {
    static const std::map<std::string, std::pair<char, const char*>> all = {
        {"text", {'t', "Read the text"}},        {"file", {'f', "Open the file"}},
        {"editor", {'e', "Open in $EDITOR"}},     {"diff", {'d', "Show the diff"}},
        {"hits", {'g', "Go through the lines"}}, {"output", {'o', "Read the output"}},
        {"rerun", {'r', "Run it again"}},        {"edit", {'c', "Change it, then run"}},
        {"page", {'p', "Open its page"}},        {"answers", {'a', "See the answers"}},
        {"browser", {'b', "Open in the web browser"}}, {"artifact", {'v', "Open the artifact"}},
        {"args", {'s', "See what was sent"}}};
    const auto& a = all.at(id);
    return {a.first, id, a.second, what};
}

// Everything this card offers now, its own first choice first.
inline std::vector<Action> actionsFor(const Card& c) {
    std::vector<Action> out;
    if (!c.row) return out;
    if (c.type.empty()) {
        out.push_back(make("text"));
        if (c.call) out.push_back(make("args"));
        return out;
    }
    const std::string cmd = commandOf(c);
    if (c.type == "command" || c.type == "failed") {
        if (c.type == "failed") {
            out = {make("edit", cmd), make("rerun", cmd), make("output")};
        } else {
            out = {make("output")};
            if (!c.running) out.push_back(make("rerun", cmd)), out.push_back(make("edit", cmd));
        }
    } else if (c.type == "read" || c.type == "edit") {
        const Place p = placeOf(c);
        std::error_code ec;
        const bool dir = std::filesystem::is_directory(p.path, ec);
        const bool there = !p.path.empty() && std::filesystem::exists(p.path, ec);
        if (c.type == "edit" && !c.failed) out.push_back(make("diff"));
        if (dir) out.push_back(make("hits"));
        else if (there && !(c.type == "read" && c.failed)) {
            out.push_back(make("file", p.text()));
            out.push_back(make("editor", p.text()));
        }
        out.push_back(make("text"));
        if (c.failed) std::swap(out.front(), out.back());  // what went wrong comes first
    } else if (c.type == "search" || c.type == "listing") {
        if (!c.failed && c.result) out.push_back(make("hits"));
        out.push_back(make("text"));
    } else if (c.type == "web") {
        out = {make("text")};
        const std::string url = tools::askText(c.args["url"]);
        if (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0) out.push_back(make("browser", url));
    } else if (c.type == "artifact") {
        if (!c.failed) out.push_back(make("artifact", artifactOf(c)));
        out.push_back(make("text"));
    } else if (c.type == "job") {
        if (!c.failed) out.push_back(make("output", jobOf(c)));
        if (c.tool == "exec") {
            out.push_back(make("rerun", cmd));
            out.push_back(make("edit", cmd));
        }
        out.push_back(make("text"));
    } else if (c.type == "question") {
        out = {make("answers"), make("text")};
    } else {
        out = {make("page", c.tool), make("text")};
    }
    out.push_back(make("args"));
    return out;
}

using Choices = std::map<std::string, std::string>;  // type -> action id

// What Enter does: his choice where the card can do it, else the card's own.
inline std::string defaultFor(const Card& c, const Choices& chosen) {
    const auto offers = actionsFor(c);
    if (offers.empty()) return {};
    const Type* t = typeOf(c.type);
    if (!t) return offers.front().id;
    auto it = chosen.find(c.type);
    const std::string want = it == chosen.end() ? t->choices.front() : it->second;
    if (want == "menu") return offers.size() > 1 ? want : offers.front().id;
    for (const auto& a : offers)
        if (a.id == want) return want;
    return offers.front().id;
}

// ── lines that point somewhere ───────────────────────────────────────

// How to read the lines of a text: which of them name a file, a job...
struct Lines {
    std::string tool;  // "" is any text: path:line, as compilers print it
    std::string base;  // folder the paths are relative to
};

struct Target {
    enum Kind { None, File, Artifact, Job } kind = None;
    Place place;
    std::string name;  // artifact or job
};

inline std::string under(const std::string& base, const std::string& p) {
    if (base.empty() || base == "." || (!p.empty() && p[0] == '/')) return std::filesystem::path(p).lexically_normal().string();
    return (std::filesystem::path(base) / p).lexically_normal().string();
}

inline Target targetOf(const std::vector<std::string>& lines, size_t i, const Lines& how) {
    Target t;
    if (i >= lines.size()) return t;
    const std::string& line = lines[i];
    std::error_code ec;
    auto file = [&](const std::string& p, int n) {
        for (const std::string& q : {under(how.base, p), p})
            if (!q.empty() && std::filesystem::is_regular_file(q, ec)) {
                t.kind = Target::File;
                t.place = {q, n, n};
                return true;
            }
        return false;
    };
    if (how.tool == "artifact") {
        const size_t v = line.find("  v");
        if (v != std::string::npos && v > 0 && line[0] != ' ' && line[0] != '[') {
            t.kind = Target::Artifact;
            t.name = line.substr(0, v);
        }
        return t;
    }
    if (how.tool == "exec_sessions") {
        if (line.rfind("bg-", 0) == 0) {
            t.kind = Target::Job;
            t.name = line.substr(0, line.find(' '));
        }
        return t;
    }
    if (how.tool == "list" || how.tool == "fs_read") {
        if (line.rfind("file ", 0) == 0) {
            const size_t end = line.rfind("  ");
            file(tools::askTrim(line.substr(5, end == std::string::npos || end < 5 ? std::string::npos : end - 5)), 0);
        }
        if (t.kind != Target::None) return t;
    }
    if (how.tool == "squeezer") {
        // "src/a.cpp  cpp", then "  12: int f()".
        size_t c = line.find(':');
        int n = 0;
        if (line.rfind("  ", 0) == 0 && c != std::string::npos) n = std::atoi(line.c_str());
        for (size_t k = i + 1; k-- > 0;)
            if (!lines[k].empty() && lines[k][0] != ' ' && lines[k][0] != '[') {
                file(lines[k].substr(0, lines[k].find("  ")), n);
                break;
            }
        return t;
    }
    if (how.tool == "tree") {
        // Four columns a level: walk up to the folders this line hangs from.
        auto split = [](const std::string& l, int& depth, std::string& name) {
            depth = 0;
            size_t at = 0;
            for (;;) {
                if (l.compare(at, 6, "│   ") == 0) at += 6;
                else if (l.compare(at, 4, "    ") == 0) at += 4;
                else break;
                ++depth;
            }
            const size_t bar = l.compare(at, 10, "├── ") == 0 || l.compare(at, 10, "└── ") == 0 ? 10 : 0;
            if (!bar) return false;
            name = l.substr(at + bar);
            const size_t size = name.rfind(" (");
            if (size != std::string::npos && name.back() == ')') name.resize(size);
            return true;
        };
        int depth = 0, d = 0;
        std::string name, n;
        if (!split(line, depth, name)) return t;
        for (size_t k = i; k-- > 0 && depth > 0;)
            if (split(lines[k], d, n) && d < depth) {
                name = n + "/" + name;
                depth = d;
            }
        file(name, 0);
        return t;
    }
    // path:12 or path-12-, anywhere a path can start.
    for (size_t at = 0; at < line.size();) {
        const size_t c = line.find(':', at);
        if (c == std::string::npos) break;
        size_t e = c + 1;
        int n = 0;
        while (e < line.size() && line[e] >= '0' && line[e] <= '9' && e - c < 8) n = n * 10 + (line[e++] - '0');
        if (n > 0) {
            size_t b = line.find_last_of(" \t\"'(<", c);
            b = b == std::string::npos ? 0 : b + 1;
            if (file(line.substr(b, c - b), n) || file(line.substr(0, c), n)) return t;
        }
        at = c + 1;
    }
    if (how.tool == "grep") {
        // Context lines: path-12-text.
        for (size_t at = line.find('-'); at != std::string::npos; at = line.find('-', at + 1)) {
            size_t e = at + 1;
            int n = 0;
            while (e < line.size() && line[e] >= '0' && line[e] <= '9' && e - at < 8) n = n * 10 + (line[e++] - '0');
            if (n > 0 && e < line.size() && line[e] == '-' && file(line.substr(0, at), n)) return t;
        }
    }
    return t;
}

}  // namespace leviathan::ui::cards
