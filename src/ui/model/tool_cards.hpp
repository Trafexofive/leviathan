#pragma once
// What a builtin's action card says in the chat: the command, the path, the
// question. Not its JSON. Settings > body format Raw still shows the JSON, and
// the reader and details pane keep every argument.

#include "src/tools/ask_protocol.hpp"

#include <json/json.h>

#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace leviathan::ui {

// Close a JSON text that is still streaming, so a card looks the same from the
// first byte to the last. Returns "" when there is nothing to close.
inline std::string closePartialJson(const std::string& s) {
    std::string stack;
    bool inString = false, escape = false;
    size_t lastSafe = 0;  // end of the last complete element
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (inString) {
            if (escape) escape = false;
            else if (c == '\\') escape = true;
            else if (c == '"') inString = false;
            continue;
        }
        if (c == '"') inString = true;
        else if (c == '{' || c == '[') stack.push_back(c == '{' ? '}' : ']');
        else if (c == '}' || c == ']') {
            if (stack.empty()) return {};
            stack.pop_back();
        } else if (c == ',') lastSafe = i;
    }
    if (stack.empty()) return {};
    auto closed = [&](std::string t) {
        for (size_t i = stack.size(); i-- > 0;) t += stack[i];
        return t;
    };
    auto parses = [](const std::string& t) {
        Json::Value v;
        std::string errs;
        Json::CharReaderBuilder b;
        b["allowTrailingCommas"] = false;
        std::unique_ptr<Json::CharReader> r(b.newCharReader());
        return r->parse(t.data(), t.data() + t.size(), &v, &errs);
    };
    std::string t = s;
    if (inString) {
        if (escape) t.pop_back();
        // A \uXXXX or a UTF-8 character cut in half.
        const size_t u = t.rfind("\\u");
        if (u != std::string::npos && t.size() - u < 6) t.erase(u);
        while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0) == 0x80) t.pop_back();
        if (!t.empty() && static_cast<unsigned char>(t.back()) >= 0xC0) t.pop_back();
        t += '"';
    }
    for (const std::string& tail : {std::string(), std::string("null"), std::string(":null")}) {
        const std::string c = closed(t + tail);
        if (parses(c)) return c;
    }
    // Half a number or keyword: drop back to the last comma at this depth.
    if (lastSafe) {
        const std::string c = closed(s.substr(0, lastSafe));
        if (parses(c)) return c;
    }
    return {};
}

namespace toolcard {

// Arguments with their aliases. Whatever the card doesn't use is listed below
// it, so a misspelled argument stays visible.
struct Args {
    const Json::Value& v;
    std::set<std::string> used;

    const Json::Value& raw(std::initializer_list<const char*> keys) {
        static const Json::Value none;
        const Json::Value* hit = nullptr;
        for (const char* k : keys)
            if (v.isMember(k)) {
                used.insert(k);
                if (!hit && !v[k].isNull()) hit = &v[k];
            }
        return hit ? *hit : none;
    }
    std::string str(std::initializer_list<const char*> keys) { return tools::askText(raw(keys)); }
    bool flag(std::initializer_list<const char*> keys) {
        bool b = false;
        return tools::askBool(raw(keys), b) && b;
    }
    std::string rest() const {
        std::string out;
        for (const auto& k : v.getMemberNames())
            if (!used.count(k) && !v[k].isNull()) out += "\n" + k + ": " + tools::askText(v[k]);
        return out;
    }
};

inline int lineCount(const std::string& s) {
    if (s.empty()) return 0;
    return static_cast<int>(std::count(s.begin(), s.end(), '\n')) + (s.back() == '\n' ? 0 : 1);
}
inline std::string lines(int n) { return std::to_string(n) + (n == 1 ? " line" : " lines"); }

inline std::string join(const std::vector<std::string>& parts, const char* sep = "  ·  ") {
    std::string out;
    for (const auto& p : parts)
        if (!p.empty()) out += (out.empty() ? "" : sep) + p;
    return out;
}

inline std::string askBody(const Json::Value& params, bool streaming) {
    const Json::Value norm = tools::normalizeAskParams(params);
    std::vector<tools::AskCard> cards;
    std::string err;
    const bool ok = tools::parseAskCards(norm, cards, err);
    std::string out = tools::askText(norm["title"]);
    const std::string message = tools::askText(norm["message"]);
    if (!message.empty()) out += (out.empty() ? "" : "\n") + message;
    if (!ok) {
        // The result card says what is wrong; while it streams, nothing is.
        if (streaming) return out.empty() ? "Writing a question…" : out;
        return {};
    }
    int asked = 0;
    for (const auto& c : cards) asked += c.isNote() ? 0 : 1;
    int n = 0;
    for (const auto& c : cards) {
        if (c.isNote()) continue;
        ++n;
        if (asked == 1 && c.title == tools::askText(norm["title"])) break;
        out += out.empty() ? "" : "\n";
        out += (asked > 1 ? std::to_string(n) + "  " : std::string()) + c.title;
    }
    return out;
}

inline std::string execBody(Args& a) {
    std::string cmd = a.str({"command", "cmd", "input"});
    const Json::Value& argv = a.raw({"argv"});
    if (cmd.empty() && argv.isArray())
        for (const auto& x : argv) cmd += (cmd.empty() ? "" : " ") + tools::askText(x);
    while (!cmd.empty() && cmd.back() == '\n') cmd.pop_back();
    std::string out = "$ ";
    for (char c : cmd) {
        out += c;
        if (c == '\n') out += "  ";
    }
    const std::string cwd = a.str({"cwd"});
    const std::string secs = a.str({"timeout"}), ms = a.str({"timeout_ms"});
    const std::string in = a.str({"stdin"});
    a.raw({"shell"});
    const std::string how = join({a.flag({"background"}) ? "in the background" : "",
                                  cwd.empty() ? "" : "in " + cwd,
                                  !ms.empty() ? "stops after " + ms + " ms"
                                              : secs.empty() ? "" : "stops after " + secs + " s",
                                  in.empty() ? "" : "stdin " + lines(lineCount(in))});
    return out + (how.empty() ? "" : "\n" + how);
}

inline std::string writeBody(Args& a) {
    const std::string path = a.str({"path"});
    std::string op = a.str({"op"});
    const std::string content = a.str({"content", "new_text"});
    const std::string old = a.str({"old_text"});
    const std::string from = a.str({"start_line"}), to = a.str({"end_line"}), at = a.str({"line"});
    const bool all = a.flag({"all"});
    a.raw({"create"});
    const int n = lineCount(content);
    std::string what;
    const std::string range = from.empty() ? "" : to.empty() || to == from ? "line " + from
                                                                          : "lines " + from + " to " + to;
    if (op == "write") what = "write " + lines(n);
    else if (op == "append") what = "add " + lines(n) + " at the end";
    else if (op == "prepend") what = "add " + lines(n) + " at the top";
    else if (op == "insert_before" || op == "insert_after")
        what = "add " + lines(n) + (op == "insert_before" ? " before" : " after") + " line " + at;
    else if (op == "replace_range") what = "replace " + range + " with " + lines(n);
    else if (op == "delete_range") what = "delete " + range;
    else if (op == "replace_text") {
        what = "replace " + std::string(all ? "every match of " : "") + lines(lineCount(old)) +
               " with " + lines(n);
        return join({path, what});  // the result card has the diff
    } else what = op;
    return join({path, what}) + (content.empty() ? "" : "\n" + content);
}

// The names a builtin also takes ("file" for path) and the operation it picks
// when none is given, spelled out, so every card reads one set of names.
inline Json::Value canonical(const std::string& tool, Json::Value p) {
    if (!p.isObject()) return p;
    auto name = [&](const char* real, std::initializer_list<const char*> also) {
        for (const char* k : also)
            if (p.isMember(k)) {
                if (!p.isMember(real) || p[real].isNull()) p[real] = p[k];
                p.removeMember(k);
            }
    };
    auto op = [&](const std::string& picked) {
        name("op", {"operation", "action"});
        if (tools::askText(p["op"]).empty()) p["op"] = picked;
    };
    if (tool == "exec") name("cwd", {"workdir"});
    else if (tool == "fs_read") name("path", {"file", "file_path"});
    else if (tool == "fs_write") {
        name("path", {"file", "file_path"});
        name("content", {"new_text", "new_string"});
        name("old_text", {"old_string", "old"});
        name("all", {"replace_all"});
        op(tools::askFlag(p["append"], false) ? "append" : !p["old_text"].isNull() ? "replace_text" : "write");
        p.removeMember("append");
        if (p["old_text"].isNull()) p.removeMember("old_text");
    } else if (tool == "grep") {
        name("pattern", {"regex", "query"});
        name("glob", {"pattern_glob", "include"});
        name("ignore_case", {"case_insensitive"});
    } else if (tool == "json") {
        name("data", {"json", "input"});
        name("path", {"query", "pointer"});
        op(p["path"].isNull() ? "pretty" : "query");
        if (p["path"].isNull()) p.removeMember("path");
    } else if (tool == "artifact") {
        name("content", {"data", "text"});
        name("key", {"name"});
        name("query", {"q"});
        op(!p["content"].isNull() ? "put" : !p["key"].isNull() ? "get" : "list");
        for (const char* k : {"content", "key"})
            if (p[k].isNull()) p.removeMember(k);
    } else if (tool == "web_fetch") name("data", {"body"});
    return p;
}

}  // namespace toolcard

// The card body for a builtin, or "" for a tool this file doesn't know.
inline std::string toolCardBody(const std::string& name, const Json::Value& params,
                                bool streaming = false) {
    using namespace toolcard;
    if (!params.isObject()) return {};
    if (name == "ask_tool") return askBody(params, streaming);
    const Json::Value named = canonical(name, params);
    Args a{named, {}};
    std::string out;
    if (name == "exec") out = execBody(a);
    else if (name == "fs_write") out = writeBody(a);
    else if (name == "fs_read") {
        const std::string from = a.str({"offset", "start_line"}), n = a.str({"limit"}), to = a.str({"end_line"});
        double f = 1, l = 0, e = 0;
        tools::askNumber(Json::Value(from), f);
        tools::askNumber(Json::Value(n), l);
        const auto i = [](double d) { return std::to_string(static_cast<long long>(d)); };
        if (tools::askNumber(Json::Value(to), e) && e >= f) l = e - f + 1;
        const std::string range = f < 0 ? "last " + i(-f) + " lines"
                                        : l > 0 ? "lines " + i(f) + " to " + i(f + l - 1)
                                        : f > 1 ? "from line " + i(f) : "";
        const std::string glob = a.str({"pattern", "glob"});
        out = join({a.str({"path"}), range, glob == "*" ? "" : glob,
                    a.flag({"recursive"}) ? "with subfolders" : "",
                    a.flag({"include_content"}) ? "with contents" : ""});
        a.raw({"line_numbers"});
    } else if (name == "grep") {
        const std::string ctx = a.str({"context"}), cap = a.str({"max_matches"});
        const std::string glob = a.str({"glob", "pattern_glob"}), path = a.str({"path"});
        out = join({a.str({"pattern"}), "in " + (path.empty() ? std::string(".") : path),
                    glob == "*" ? "" : glob, a.flag({"ignore_case"}) ? "any case" : "",
                    a.flag({"literal"}) ? "exact text" : "",
                    ctx.empty() || ctx == "0" ? "" : "±" + ctx + " lines",
                    cap.empty() ? "" : "up to " + cap});
    } else if (name == "list" || name == "tree" || name == "squeezer") {
        const std::string path = a.str({"path"}), glob = a.str({"pattern", "glob"});
        const std::string type = a.str({"type"}), depth = a.str({"max_depth"});
        out = join({path.empty() ? "." : path, glob == "*" ? "" : glob, type == "all" ? "" : type,
                    name == "list" && a.flag({"recursive"}) ? "with subfolders" : "",
                    depth.empty() ? "" : depth + " deep"});
    } else if (name == "web_fetch") {
        std::string method = a.str({"method"});
        if (method.empty()) method = named["data"].isNull() ? "GET" : "POST";
        out = join({method + " " + a.str({"url"}), a.flag({"raw"}) ? "as HTML" : ""});
        const std::string data = a.str({"data"});
        if (!data.empty()) out += "\n" + data;
    } else if (name == "artifact") {
        const std::string op = a.str({"op"});
        const std::string ns = a.str({"namespace"}), key = a.str({"key", "name"});
        const std::string q = a.str({"query", "prefix"}), ver = a.str({"version"});
        const std::string content = a.str({"content"});
        std::string where = ns.empty() || ns == "default" ? key : key.empty() ? ns : ns + "/" + key;
        out = op + (where.empty() ? "" : " " + where) + (ver.empty() ? "" : " v" + ver) +
              (q.empty() ? "" : " " + q);
        if (!content.empty()) out += "\n" + content;
    } else if (name == "json") {
        const std::string path = a.str({"path"}), data = a.str({"data"}), file = a.str({"file"});
        out = a.str({"op"}) + (path.empty() ? "" : " " + path) + (file.empty() ? "" : " in " + file) + (data.empty() ? "" : "\n" + data);
    } else if (name == "sleep") {
        const std::string ms = a.str({"ms", "milliseconds"}), s = a.str({"seconds"}),
                          d = a.str({"duration"}), why = a.str({"reason"});
        out = join({!ms.empty() ? ms + " ms" : !s.empty() ? s + " s" : d, why});
        a.raw({"max_ms"});
    } else if (name == "exec_output") {
        const std::string tail = a.str({"tail_lines"}), pat = a.str({"pattern"});
        out = join({a.str({"session_id"}), tail.empty() || tail == "0" ? "" : "last " + tail + " lines",
                    pat.empty() ? "" : "with " + pat});
    } else if (name == "exec_kill") {
        out = a.str({"session_id"}) + (a.flag({"remove"}) ? "  ·  and forget it" : "");
    } else {
        return {};
    }
    return out + a.rest();
}

// `cap` lines of a long output: the first `head`, a count, then the end. A
// command's verdict is at its end, so that is the part to keep.
inline std::string clipMiddle(const std::string& body, int cap, int head) {
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < body.size(); ++i)
        if (body[i] == '\n' && i + 1 < body.size()) starts.push_back(i + 1);
    const int total = static_cast<int>(starts.size());
    if (total <= cap) return body;
    head = std::max(0, std::min(head, cap - 1));
    const int tail = std::max(1, cap - head - 1);
    const int hidden = total - head - tail;
    return body.substr(0, starts[static_cast<size_t>(head)]) + "… " + std::to_string(hidden) +
           (head ? " more lines\n" : " earlier lines\n") +
           body.substr(starts[static_cast<size_t>(total - tail)]);
}

}  // namespace leviathan::ui
