#pragma once
// Free-rewrite context: the transcript is a log, the prompt is a view of it.
//
// The append layout (Agent::appendTranscriptMessages) never edits an earlier
// message, because a hosted provider bills a cache miss at up to 10x. A local
// model has no such bill, so this view is rebuilt from history_ on every
// generation:
//
//   - finished steps fold into a <work_log>, one line each plus a short excerpt
//   - files the agent read or wrote appear once, in <open_files>, with the text
//     that is on disk now; earlier reads of them become a pointer
//   - only the newest generations stay verbatim
//   - reasoning survives as one sentence per folded step
//
// history_ is never modified, so sessions, archives and the append mode see the
// full record, and every cut names ctx://step/<action id>, which context_peek
// resolves. User and parent text is never shortened or dropped (P4).
//
// buildView is a pure function of (history, config, file reader).

#include <json/json.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "../core/types.hpp"
#include "compaction.hpp"

namespace leviathan::rewrite {

inline constexpr const char* kStepScheme = "ctx://step/";

// Text of the file as it is now, or nullopt (missing, directory, refused).
using FileReader = std::function<std::optional<std::string>(const std::string& path)>;

struct ActionRec {
    std::string type;
    std::string name;
    std::string id;
    Json::Value params{Json::objectValue};
    std::string text;  // non-JSON body
};

struct ResultRec {
    bool present = false;
    bool ok = false;
    std::string exitCode;
    std::string body;
};

struct ViewStats {
    int steps = 0;         // actions in history
    int folded = 0;        // actions rendered in the work log
    int elided = 0;        // bodies shortened with an address
    int openFiles = 0;
    int level = 0;         // shrink passes needed to fit the window
    size_t tokens = 0;     // estimate for the messages of this view
};

struct View {
    ChatMessages messages;   // transcript part, no system message, no tail
    std::string openFiles;   // <open_files> block, "" when none
    ViewStats stats;
};

// ── Parsing the transcript ────────────────────────────────────────────────

inline std::string xmlUnescape(const std::string& s) {
    static const std::pair<const char*, char> ents[] = {
        {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}, {"&#39;", '\''}};
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        bool hit = false;
        if (s[i] == '&') {
            for (const auto& [e, c] : ents) {
                const std::string ent(e);
                if (s.compare(i, ent.size(), ent) == 0) {
                    o += c;
                    i += ent.size();
                    hit = true;
                    break;
                }
            }
        }
        if (!hit) o += s[i++];
    }
    return o;
}

// Attributes of the tag opening at `lt`; `gtOut` is the index of its '>'.
inline std::map<std::string, std::string> tagAttrs(const std::string& s, size_t lt, size_t& gtOut) {
    std::map<std::string, std::string> out;
    size_t i = s.find_first_of(" \t\n>", lt);
    while (i != std::string::npos && i < s.size() && s[i] != '>') {
        while (i < s.size() && (std::isspace(static_cast<unsigned char>(s[i])) || s[i] == '/')) ++i;
        if (i >= s.size() || s[i] == '>') break;
        const size_t eq = s.find_first_of("=> \t\n", i);
        if (eq == std::string::npos) break;
        if (s[eq] != '=' || eq + 1 >= s.size() || s[eq + 1] != '"') {
            i = eq + (s[eq] == '=' ? 1 : 0);
            continue;
        }
        const size_t q = s.find('"', eq + 2);
        if (q == std::string::npos) break;
        out[s.substr(i, eq - i)] = xmlUnescape(s.substr(eq + 2, q - eq - 2));
        i = q + 1;
    }
    gtOut = (i == std::string::npos || i >= s.size()) ? std::string::npos : i;
    return out;
}

// The runtime writes one canonical <action …>BODY</action>\n per call. A body
// can quote the closing tag, so a close counts only at the end of a line.
inline size_t findActionClose(const std::string& s, size_t from) {
    static const std::string close = "</action>";
    size_t last = std::string::npos;
    for (size_t p = s.find(close, from); p != std::string::npos; p = s.find(close, p + 1)) {
        const size_t after = p + close.size();
        last = p;
        if (after >= s.size() || s[after] == '\n') return p;
    }
    return last;
}

inline std::vector<ActionRec> parseActions(const std::string& s) {
    std::vector<ActionRec> out;
    size_t pos = 0;
    while ((pos = s.find("<action ", pos)) != std::string::npos) {
        size_t gt = std::string::npos;
        auto attrs = tagAttrs(s, pos, gt);
        if (gt == std::string::npos) break;
        const size_t end = findActionClose(s, gt + 1);
        if (end == std::string::npos) break;
        ActionRec a;
        a.type = attrs["type"];
        a.name = attrs["name"];
        a.id = attrs["id"];
        const std::string body = s.substr(gt + 1, end - gt - 1);
        Json::Value parsed;
        Json::CharReaderBuilder rb;
        std::string errs;
        std::unique_ptr<Json::CharReader> rd(rb.newCharReader());
        if (rd->parse(body.data(), body.data() + body.size(), &parsed, &errs) && parsed.isObject())
            a.params = parsed;
        else
            a.text = body;
        for (const auto& [k, v] : attrs)
            if (k != "type" && k != "name" && k != "id" && k != "mode" && !a.params.isMember(k))
                a.params[k] = v;
        if (!a.id.empty()) out.push_back(std::move(a));
        pos = end + 9;
    }
    return out;
}

inline bool parseResultLine(const std::string& h, std::string& id, ResultRec& r) {
    if (h.rfind("System: <result ", 0) != 0) return false;
    size_t gt = std::string::npos;
    auto attrs = tagAttrs(h, 8, gt);
    id = attrs["id"];
    if (id.empty() || gt == std::string::npos) return false;
    r.present = true;
    r.ok = attrs["ok"] == "true";
    r.exitCode = attrs.count("exit") ? attrs["exit"] : "";
    const size_t end = h.rfind("</result>");
    if (end != std::string::npos && end > gt) r.body = h.substr(gt + 1, end - gt - 1);
    return true;
}

inline std::string thoughtText(const std::string& s) {
    std::string out;
    size_t p = 0;
    while ((p = s.find("<thought", p)) != std::string::npos) {
        const size_t gt = s.find('>', p);
        if (gt == std::string::npos) break;
        const size_t end = s.find("</thought>", gt);
        if (end == std::string::npos) break;
        if (!out.empty()) out += ' ';
        out += s.substr(gt + 1, end - gt - 1);
        p = end + 10;
    }
    return out;
}

inline std::string oneLine(std::string s, size_t maxChars) {
    std::string o;
    bool sp = true;
    for (char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!sp) o += ' ';
            sp = true;
        } else {
            o += c;
            sp = false;
        }
    }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    if (o.size() <= maxChars) return o;
    size_t cut = maxChars;
    while (cut > 0 && (static_cast<unsigned char>(o[cut]) & 0xC0) == 0x80) --cut;
    return o.substr(0, cut) + "…";
}

// The conclusion of a thought is at its end; keep the last sentences that fit.
inline std::string thoughtGist(const std::string& thought, size_t maxChars) {
    std::string t = oneLine(thought, thought.size() + 1);
    if (t.size() <= maxChars) return t;
    size_t from = t.size() - maxChars;
    const size_t dot = t.find(". ", from);
    if (dot != std::string::npos && t.size() - dot > maxChars / 3) from = dot + 2;
    else while (from < t.size() && (static_cast<unsigned char>(t[from]) & 0xC0) == 0x80) ++from;
    return "…" + t.substr(from);
}

// ── What an action touched ────────────────────────────────────────────────

inline bool isReadTool(const std::string& n) { return n == "fs_read"; }
inline bool isWriteTool(const std::string& n) {
    return n == "fs_write" || n == "apply_patch" || n == "patch";
}

inline std::vector<std::string> writtenPaths(const ActionRec& a) {
    std::vector<std::string> out;
    if (a.name == "fs_write") {
        const std::string p = a.params.get("path", "").isString() ? a.params.get("path", "").asString() : "";
        if (!p.empty()) out.push_back(p);
        return out;
    }
    std::string patch = a.text;
    for (const char* k : {"patch", "patch_text"})
        if (patch.empty() && a.params.isMember(k) && a.params[k].isString()) patch = a.params[k].asString();
    std::istringstream in(patch);
    std::string line;
    while (std::getline(in, line))
        for (const char* k : {"*** Update File: ", "*** Add File: ", "*** Move to: "}) {
            const std::string key(k);
            if (line.rfind(key, 0) == 0) out.push_back(line.substr(key.size()));
        }
    return out;
}

inline int intParam(const Json::Value& p, const char* k, int def) {
    if (!p.isMember(k)) return def;
    if (p[k].isInt()) return p[k].asInt();
    if (p[k].isString()) try { return std::stoi(p[k].asString()); } catch (...) {}
    return def;
}

// What the call was about, for the log line and for matching repeats.
inline std::string actionTarget(const ActionRec& a) {
    auto str = [&](const char* k) {
        return a.params.isMember(k) && a.params[k].isString() ? a.params[k].asString() : std::string();
    };
    if (a.name == "exec") {
        for (const char* k : {"command", "cmd", "input"})
            if (!str(k).empty()) return str(k);
        if (a.params.isMember("argv")) return Json::writeString(Json::StreamWriterBuilder(), a.params["argv"]);
        return a.text;
    }
    if (a.name == "grep") return "\"" + str("pattern") + "\" " + (str("path").empty() ? "." : str("path"));
    if (a.name == "fs_read") {
        std::string t = str("path");
        const int off = intParam(a.params, "offset", intParam(a.params, "start_line", 1));
        const int lim = intParam(a.params, "limit", 0);
        if (off > 1 || lim > 0)
            t += ":" + std::to_string(off) + "-" + (lim > 0 ? std::to_string(off + lim - 1) : std::string("end"));
        return t;
    }
    if (a.name == "fs_write") return str("path") + " (" + (str("op").empty() ? "write" : str("op")) + ")";
    if (isWriteTool(a.name)) {
        std::string t;
        for (const auto& p : writtenPaths(a)) t += (t.empty() ? "" : ", ") + p;
        return t;
    }
    if (!str("path").empty()) return str("path");
    Json::StreamWriterBuilder w;
    w["indentation"] = "";
    return a.text.empty() ? Json::writeString(w, a.params) : a.text;
}

// ── Open files ────────────────────────────────────────────────────────────

struct Range {
    int from = 1;
    int to = 0;  // 0 = end of file
};

struct OpenFile {
    std::string path;
    std::vector<Range> ranges;  // empty = whole file
    int lastGen = 0;
    std::string rendered;
};

inline std::string normPath(const std::string& p) {
    return std::filesystem::path(p).lexically_normal().string();
}

inline std::vector<std::string> splitLines(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream in(s);
    std::string l;
    while (std::getline(in, l)) out.push_back(l);
    return out;
}

// Same "<n> | text" form as fs_read, so line numbers are valid edit targets.
inline std::string renderFile(const OpenFile& f, const std::string& content) {
    const auto lines = splitLines(content);
    const int total = static_cast<int>(lines.size());
    const int width = std::max<int>(1, static_cast<int>(std::to_string(std::max(total, 1)).size()));
    std::vector<Range> rs = f.ranges;
    if (rs.empty()) rs.push_back({1, 0});
    for (auto& r : rs) {
        r.from = std::max(1, r.from);
        if (r.to <= 0 || r.to > total) r.to = total;
    }
    std::sort(rs.begin(), rs.end(), [](const Range& a, const Range& b) { return a.from < b.from; });
    std::ostringstream os;
    int next = 1;
    for (const auto& r : rs) {
        const int from = std::max(r.from, next);
        if (from > r.to) continue;
        if (from > next) os << "… lines " << next << "-" << from - 1 << " not shown\n";
        for (int n = from; n <= r.to; ++n)
            os << std::setw(width) << n << " | " << lines[static_cast<size_t>(n - 1)] << "\n";
        next = r.to + 1;
    }
    if (next <= total) os << "… lines " << next << "-" << total << " not shown\n";
    return os.str();
}

// ── The view ──────────────────────────────────────────────────────────────

namespace detail {

struct Gen {
    std::vector<size_t> actions;  // indexes into Model::actions
    size_t agentLine = 0;
};

struct Model {
    std::vector<ActionRec> actions;
    std::vector<int> actionGen;
    std::map<size_t, ResultRec> results;    // by action index
    std::map<size_t, size_t> resultLine;    // history line -> action index
    std::vector<Gen> gens;
    std::map<size_t, int> genOfLine;        // Agent line with actions -> gen
};

inline Model parse(const std::vector<std::string>& history) {
    Model m;
    std::map<std::string, size_t> byId;  // newest call wins if an id repeats
    for (size_t i = 0; i < history.size(); ++i) {
        const std::string& h = history[i];
        if (h.rfind("Agent: ", 0) == 0) {
            auto acts = parseActions(h);
            if (acts.empty()) continue;
            Gen g;
            g.agentLine = i;
            const int gi = static_cast<int>(m.gens.size());
            for (auto& a : acts) {
                byId[a.id] = m.actions.size();
                g.actions.push_back(m.actions.size());
                m.actions.push_back(std::move(a));
                m.actionGen.push_back(gi);
            }
            m.gens.push_back(std::move(g));
            m.genOfLine[i] = gi;
            continue;
        }
        std::string id;
        ResultRec r;
        if (parseResultLine(h, id, r)) {
            auto it = byId.find(id);
            if (it == byId.end()) continue;
            m.results[it->second] = std::move(r);
            m.resultLine[i] = it->second;
        }
    }
    return m;
}

inline std::string elide(const std::string& body, size_t maxChars, const std::string& id, int& elided) {
    if (body.size() <= maxChars + 80) return body;
    auto back = [&](size_t i) {
        while (i > 0 && i < body.size() && (static_cast<unsigned char>(body[i]) & 0xC0) == 0x80) --i;
        return i;
    };
    // Command output ends with its verdict: give the tail the larger share.
    const size_t head = back(maxChars * 2 / 5);
    const size_t tail = back(body.size() - (maxChars - maxChars * 2 / 5));
    ++elided;
    return body.substr(0, head) + "\n…[elided " + compaction::humanBytes(tail - head) + " — full: " +
           kStepScheme + id + "]\n" + body.substr(tail);
}

inline std::string indent(const std::string& s, const char* pad) {
    std::string o = pad;
    for (size_t i = 0; i < s.size(); ++i) {
        o += s[i];
        if (s[i] == '\n' && i + 1 < s.size()) o += pad;
    }
    while (!o.empty() && (o.back() == '\n' || o.back() == ' ')) o.pop_back();
    return o;
}

}  // namespace detail

// Files the agent is working on: read or written successfully, readable now,
// newest first until the byte budget is spent.
inline std::map<std::string, OpenFile> collectOpenFiles(const detail::Model& m,
                                                        const ContextRewriteConfig& cfg,
                                                        const FileReader& reader) {
    std::map<std::string, OpenFile> files;
    std::set<std::string> whole;
    for (size_t i = 0; i < m.actions.size(); ++i) {
        const ActionRec& a = m.actions[i];
        auto rit = m.results.find(i);
        if (rit == m.results.end() || !rit->second.ok) continue;
        if (isReadTool(a.name)) {
            const std::string raw = a.params.get("path", "").isString() ? a.params.get("path", "").asString() : "";
            if (raw.empty()) continue;
            const std::string p = normPath(raw);
            OpenFile& f = files[p];
            if (f.path.empty()) f.path = raw;
            f.lastGen = m.actionGen[i];
            const int off = intParam(a.params, "offset", intParam(a.params, "start_line", 1));
            const int lim = intParam(a.params, "limit", 0);
            if (off <= 1 && lim <= 0) {
                whole.insert(p);
            } else {
                f.ranges.push_back({off, lim > 0 ? off + lim - 1 : 0});
                if (f.ranges.size() > 4) f.ranges.erase(f.ranges.begin());
            }
        } else if (isWriteTool(a.name)) {
            for (const auto& raw : writtenPaths(a)) {
                const std::string p = normPath(raw);
                OpenFile& f = files[p];
                if (f.path.empty()) f.path = raw;
                f.lastGen = m.actionGen[i];
            }
        }
    }
    const int lastGen = static_cast<int>(m.gens.size()) - 1;
    std::vector<OpenFile*> order;
    for (auto& [p, f] : files) order.push_back(&f);
    std::stable_sort(order.begin(), order.end(),
                     [](const OpenFile* a, const OpenFile* b) { return a->lastGen > b->lastGen; });
    const size_t budget = static_cast<size_t>(std::max(0, cfg.openFilesBytes));
    size_t used = 0;
    for (OpenFile* f : order) {
        if (cfg.openFilesIdle > 0 && lastGen - f->lastGen > cfg.openFilesIdle) continue;
        auto content = reader ? reader(f->path) : std::nullopt;
        if (!content || content->find('\0') != std::string::npos) continue;
        // A small file is worth showing whole even if only a slice was read.
        const bool small = content->size() <= budget / 4;
        if (whole.count(normPath(f->path)) || small || f->ranges.empty()) f->ranges.clear();
        std::string text = renderFile(*f, *content);
        if (used + text.size() > budget) continue;
        used += text.size();
        f->rendered = text.empty() ? "(empty file)\n" : std::move(text);
    }
    for (auto it = files.begin(); it != files.end();)
        it = it->second.rendered.empty() ? files.erase(it) : std::next(it);
    return files;
}

inline std::string userLine(const std::string& h, size_t turn, const std::string& sessionId) {
    auto attr = [](const std::string& s) {
        std::string o;
        for (char c : s) {
            if (c == '&') o += "&amp;";
            else if (c == '"') o += "&quot;";
            else if (c == '<') o += "&lt;";
            else o += c;
        }
        return o;
    };
    if (h.rfind("User: ", 0) == 0) {
        std::string s = "<user turn=\"" + std::to_string(turn) + "\" source=\"human\"";
        if (!sessionId.empty()) s += " session=\"" + attr(sessionId) + "\"";
        return s + ">" + h.substr(6) + "</user>";
    }
    const size_t close = h.find(')');
    if (close == std::string::npos) return h;
    std::string body = h.substr(std::min(h.size(), close + 1));
    if (!body.empty() && body[0] == ':') body.erase(0, 1);
    if (!body.empty() && body[0] == ' ') body.erase(0, 1);
    return "<user turn=\"parent\" source=\"parent_agent\" from=\"" + attr(h.substr(7, close - 7)) + "\">" +
           body + "</user>";
}

inline View buildOnce(const std::vector<std::string>& history, const detail::Model& m,
                      const ContextRewriteConfig& cfg, const FileReader& reader,
                      const std::string& sessionId) {
    View v;
    const int gens = static_cast<int>(m.gens.size());
    const int keep = std::max(1, cfg.keepGenerations);
    const int firstKept = std::max(0, gens - keep);
    const auto open = collectOpenFiles(m, cfg, reader);
    auto isOpen = [&](const std::string& p) { return open.count(normPath(p)) > 0; };
    v.stats.steps = static_cast<int>(m.actions.size());
    v.stats.openFiles = static_cast<int>(open.size());

    // The newest call per (tool, target): older identical ones are superseded,
    // and a failure that was later fixed needs only its first line.
    std::map<std::string, size_t> newest;
    for (size_t i = 0; i < m.actions.size(); ++i)
        newest[m.actions[i].name + "\n" + actionTarget(m.actions[i])] = i;

    auto pointer = [&](size_t i) -> std::string {
        const ActionRec& a = m.actions[i];
        const auto rit = m.results.find(i);
        if (rit == m.results.end() || !rit->second.ok) return {};
        if (isReadTool(a.name)) {
            const std::string p = a.params.get("path", "").isString() ? a.params.get("path", "").asString() : "";
            if (!p.empty() && isOpen(p)) return "current text of " + p + " is in <open_files>";
        }
        return {};
    };

    auto emit = [&](ChatRole role, const std::string& text) {
        if (text.empty()) return;
        if (!v.messages.empty() && v.messages.back().role == role) {
            std::string& c = v.messages.back().content;
            if (!c.empty() && c.back() != '\n') c += '\n';
            c += text;
        } else {
            v.messages.push_back(role == ChatRole::ASSISTANT ? ChatMessage::assistant(text)
                                                             : ChatMessage::user(text));
        }
    };

    std::ostringstream log;
    auto flushLog = [&]() {
        const std::string body = log.str();
        log.str("");
        if (body.empty()) return;
        emit(ChatRole::USER,
             "<work_log>\nFinished steps, shortened by the runtime. Full output of a step: "
             "context_peek with path " + std::string(kStepScheme) + "ID.\n" + body + "</work_log>");
    };

    auto logStep = [&](size_t i, bool detailed) {
        const ActionRec& a = m.actions[i];
        const auto rit = m.results.find(i);
        ++v.stats.folded;
        log << "[" << a.id << "] " << a.name << " " << oneLine(actionTarget(a), detailed ? 200 : 100);
        if (rit == m.results.end()) {
            log << " → no result\n";
            return;
        }
        const ResultRec& r = rit->second;
        log << (r.ok ? " → ok" : " → FAILED");
        if (!r.exitCode.empty()) log << " (exit " << r.exitCode << ")";
        const std::string ptr = pointer(i);
        if (!ptr.empty()) {
            log << ", " << ptr << "\n";
            return;
        }
        const size_t last = newest[a.name + "\n" + actionTarget(a)];
        if (last != i) {
            log << ", superseded by [" << m.actions[last].id << "]\n";
            return;
        }
        if (isWriteTool(a.name) && r.ok) {
            bool all = true;
            for (const auto& p : writtenPaths(a)) all = all && isOpen(p);
            log << (all ? ", file shown in <open_files>" : "") << "\n";
            return;
        }
        if (isReadTool(a.name) && r.ok) {
            log << ", text no longer shown; read it again if you need it\n";
            return;
        }
        const size_t cap = static_cast<size_t>(std::max(40, r.ok ? cfg.stepChars : cfg.errorChars));
        if (!detailed) {
            log << (r.body.empty() ? "" : ": " + oneLine(r.body, 80)) << "\n";
            return;
        }
        log << "\n";
        if (!r.body.empty())
            log << detail::indent(detail::elide(r.body, cap, a.id, v.stats.elided), "    ") << "\n";
    };

    // Last Agent line of each user turn that is already closed: its answer.
    std::set<size_t> answers;
    size_t lastAgent = std::string::npos;
    for (size_t i = 0; i < history.size(); ++i) {
        if (history[i].rfind("Agent: ", 0) == 0) lastAgent = i;
        if ((history[i].rfind("User: ", 0) == 0 && history[i].rfind("User: [STEER", 0) != 0) &&
            lastAgent != std::string::npos) {
            if (!m.genOfLine.count(lastAgent)) answers.insert(lastAgent);
            lastAgent = std::string::npos;
        }
    }

    // Lines before the first kept generation are "old". With no generation yet,
    // or while the newest lines are protocol corrections, nothing recent folds.
    const size_t keptFrom = gens > 0 ? m.gens[static_cast<size_t>(firstKept)].agentLine : 0;
    const int detailFrom = firstKept - std::max(0, cfg.detailedSteps);
    size_t userTurn = 0;
    for (size_t i = 0; i < history.size(); ++i) {
        const std::string& h = history[i];
        const bool old = i < keptFrom;
        if (h.rfind("User: ", 0) == 0 || h.rfind("Parent(", 0) == 0) {
            if (h.rfind("User: ", 0) == 0) ++userTurn;
            flushLog();
            emit(ChatRole::USER, userLine(h, userTurn, sessionId));
            continue;
        }
        if (h.rfind("Agent: ", 0) == 0) {
            const auto git = m.genOfLine.find(i);
            const std::string body = h.substr(7);
            if (git == m.genOfLine.end()) {
                // A prose generation: keep closed answers and anything recent.
                if (!old || answers.count(i)) {
                    flushLog();
                    emit(ChatRole::ASSISTANT, old ? compaction::stripThoughts(body) : body);
                }
                continue;
            }
            const int g = git->second;
            if (g < firstKept) {
                const std::string why = thoughtGist(thoughtText(body), static_cast<size_t>(std::max(0, cfg.thoughtChars)));
                if (g >= detailFrom && cfg.thoughtChars > 0 && !why.empty()) log << "note: " << why << "\n";
                for (size_t ai : m.gens[static_cast<size_t>(g)].actions) logStep(ai, g >= detailFrom);
                continue;
            }
            flushLog();
            if (g == gens - 1) {
                emit(ChatRole::ASSISTANT, body);
            } else {
                const std::string why = thoughtGist(thoughtText(body), static_cast<size_t>(std::max(0, cfg.thoughtChars)));
                emit(ChatRole::ASSISTANT,
                     (why.empty() ? "" : "<thought>" + why + "</thought>\n") + compaction::stripThoughts(body));
            }
            continue;
        }
        const auto rl = m.resultLine.find(i);
        if (rl != m.resultLine.end()) {
            if (m.actionGen[rl->second] < firstKept) continue;  // folded with its action
            flushLog();
            const std::string ptr = pointer(rl->second);
            if (ptr.empty()) {
                emit(ChatRole::USER, h.substr(8));
            } else {
                emit(ChatRole::USER, "<result id=\"" + m.actions[rl->second].id + "\" ok=\"true\">" + ptr + "</result>");
            }
            continue;
        }
        // Runtime notes ([RETRY], <harness>, protocol corrections) speak about
        // the generation they follow; once that is old they are noise.
        if (old) continue;
        flushLog();
        emit(ChatRole::USER, h.rfind("System: ", 0) == 0 ? h.substr(8) : h);
    }
    flushLog();

    if (!open.empty()) {
        std::vector<const OpenFile*> order;
        for (const auto& [p, f] : open) order.push_back(&f);
        std::stable_sort(order.begin(), order.end(),
                         [](const OpenFile* a, const OpenFile* b) { return a->lastGen < b->lastGen; });
        std::ostringstream os;
        os << "<open_files>\nFiles you read or wrote, as they are on disk now. "
              "Line numbers are current; no need to read them again.\n";
        for (const OpenFile* f : order) os << "<file path=\"" << f->path << "\">\n" << f->rendered << "</file>\n";
        os << "</open_files>\n";
        v.openFiles = os.str();
    }
    for (const auto& msg : v.messages) v.stats.tokens += compaction::estimateTokens(msg.content);
    v.stats.tokens += compaction::estimateTokens(v.openFiles);
    return v;
}

// Rebuild with tighter limits until the request fits the model's window.
// reservedTokens = everything else in the request (system prompt, tail).
inline View buildView(const std::vector<std::string>& history, ContextRewriteConfig cfg,
                      const FileReader& reader, const std::string& sessionId = "",
                      size_t reservedTokens = 0) {
    const detail::Model m = detail::parse(history);
    View v = buildOnce(history, m, cfg, reader, sessionId);
    if (cfg.windowTokens <= 0) return v;
    const size_t limit = static_cast<size_t>(cfg.windowTokens) * 3 / 4;  // the rest is for the answer
    for (int level = 1; level <= 4 && reservedTokens + v.stats.tokens > limit; ++level) {
        cfg.keepGenerations = std::max(1, cfg.keepGenerations - 1);
        cfg.detailedSteps /= 2;
        cfg.stepChars /= 2;
        cfg.errorChars /= 2;
        cfg.thoughtChars /= 2;
        cfg.openFilesBytes = cfg.openFilesBytes * 2 / 3;
        v = buildOnce(history, m, cfg, reader, sessionId);
        v.stats.level = level;
    }
    return v;
}

// Full text of a step for context_peek ctx://step/<id>.
inline std::optional<std::string> readStep(const std::vector<std::string>& history, const std::string& address) {
    const std::string pfx = kStepScheme;
    if (address.rfind(pfx, 0) != 0) return std::nullopt;
    const std::string want = address.substr(pfx.size());
    std::optional<std::string> out;
    for (const auto& h : history) {
        std::string id;
        ResultRec r;
        if (parseResultLine(h, id, r) && id == want) out = r.body;
    }
    return out;
}

}  // namespace leviathan::rewrite
