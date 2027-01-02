// ─────────────────────────────────────────────────────────────────────────────
// Mini YAML parser: the one parser behind agent, tool, feed, relic and workflow
// manifests. No anchors, aliases, tags or multiple documents.
//
// Reads block maps and lists, flow maps and lists at any depth and over several
// lines, `|` and `>` scalars (with - + and an indent digit), quoted scalars,
// plain scalars that continue on deeper lines, and comments.
//
// Two deliberate departures from YAML: a block scalar has no final newline, and
// a list item that starts with `key: scalar` keeps that pair on the item itself
// (item.key, item.value), with the rest of its map as children. Use field() to
// read such an item and toJson() (yaml_json.hpp) to convert one.
// ─────────────────────────────────────────────────────────────────────────────
#pragma once
#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

namespace leviathan {

class ManifestYaml {
   public:
    enum class Shape { Scalar, Map, List };

    struct Node {
        std::string key;
        std::string value;
        std::vector<Node> children;
        bool isList = false;  // this node is an item of a list
        int line = 0;         // 1-based source line (0 = unknown)
        bool quoted = false;  // the value was quoted or a block scalar: always text
        Shape shape = Shape::Scalar;
    };

    // A line that the reader has to guess at or skip.
    struct Problem {
        int line = 0;
        std::string text;
    };

    // Reads whatever it can. With `problems`, also says what it could not read.
    static Node parse(const std::string& yaml, std::vector<Problem>* problems = nullptr) {
        Source src;
        src.problems = problems;
        std::istringstream ss(yaml);
        std::string line;
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            src.lines.push_back(line);
        }
        Node root;
        root.key = "root";
        root.shape = Shape::Map;
        parseBlock(root, src, 0);
        return root;
    }

    static std::string get(const Node& parent, const std::string& key,
                           const std::string& def = "") {
        const Node* n = find(parent, key);
        return n && !n->value.empty() ? n->value : def;
    }

    static const Node* find(const Node& parent, const std::string& key) {
        for (auto& c : parent.children)
            if (c.key == key)
                return &c;
        return nullptr;
    }

    // get() that also sees the pair a list item keeps on itself.
    static std::string field(const Node& item, const std::string& key,
                             const std::string& def = "") {
        if (item.isList && item.key == key)
            return item.value.empty() ? def : item.value;
        return get(item, key, def);
    }

    static std::vector<std::string> getList(const Node& parent, const std::string& key) {
        std::vector<std::string> result;
        if (auto* node = find(parent, key))
            for (auto& c : node->children)
                if (!c.value.empty())
                    result.push_back(c.value);
        return result;
    }

    // The parts of one line, for an editor that changes a value and nothing
    // else. Whether the line is text inside a `|` scalar is not known here.
    struct Anatomy {
        int indent = 0;
        bool blank = false;
        bool comment = false;
        bool item = false;
        std::string key;
        int keyAt = 0;                    // column of the key
        size_t valueAt = 0, valueEnd = 0;  // equal when there is no value
    };
    static Anatomy anatomy(const std::string& line) {
        Anatomy a;
        a.indent = indentOf(line);
        size_t at = static_cast<size_t>(a.indent);
        const std::string s = stripComment(line);
        a.blank = trimWs(line).empty();
        a.comment = !a.blank && line[at] == '#';
        a.valueAt = a.valueEnd = s.size();
        if (a.blank || a.comment) return a;
        if (isItem(s.substr(at))) {
            a.item = true;
            at = std::min(s.find_first_not_of(' ', at + 1), s.size());
        }
        a.keyAt = static_cast<int>(at);
        const std::string rest = s.substr(at);
        if (const size_t colon = keyColon(rest); colon != std::string::npos && !isFlow(rest)) {
            a.key = unquote(trimWs(rest.substr(0, colon)));
            at += colon + 1;
            at = std::min(s.find_first_not_of(" \t", at), s.size());
        }
        a.valueAt = at;
        a.valueEnd = s.size();
        return a;
    }
    // A value that goes on in the next line: an open bracket or quote.
    static bool isOpen(const std::string& value) {
        if (!isFlow(value) && (value.empty() || (value[0] != '"' && value[0] != '\''))) return false;
        int depth = 0;
        const bool quote = scan(value, [](size_t, int) { return true; }, &depth);
        return quote || depth > 0;
    }

   private:
    struct Source {
        std::vector<std::string> lines;
        size_t at = 0;
        std::vector<Problem>* problems = nullptr;
        void problem(int line, std::string text) {
            if (problems && (problems->empty() || problems->back().line != line))
                problems->push_back({line, std::move(text)});
        }
    };

    static int indentOf(const std::string& s) {
        size_t n = s.find_first_not_of(' ');
        return n == std::string::npos ? (int)s.size() : (int)n;
    }

    static std::string trimWs(const std::string& s) {
        size_t a = s.find_first_not_of(" \t");
        if (a == std::string::npos)
            return "";
        size_t b = s.find_last_not_of(" \t");
        return s.substr(a, b - a + 1);
    }

    // Calls fn(i, depth) for each character outside quotes, with the depth of
    // brackets before it, until fn returns false. A quote only opens at the
    // start of a token, so the apostrophe in `don't` is text. Returns whether a
    // quote is still open at the end and, in `open`, the bracket depth there.
    template <typename Fn>
    static bool scan(const std::string& s, Fn fn, int* open = nullptr) {
        char quote = 0;
        int depth = 0;
        bool tokenStart = true;
        for (size_t i = 0; i < s.size(); ++i) {
            char c = s[i];
            if (quote) {
                if (c == '\\' && quote == '"')
                    ++i;
                else if (c == quote)
                    quote = 0;
                continue;
            }
            if ((c == '"' || c == '\'') && tokenStart) {
                quote = c;
                tokenStart = false;
                continue;
            }
            if (!fn(i, depth))
                return false;
            if (c == '{' || c == '[')
                ++depth;
            else if (c == '}' || c == ']')
                --depth;
            if (c != ' ' && c != '\t')
                tokenStart = c == '{' || c == '[' || c == ',' || c == ':' ||
                             (c == '-' && tokenStart);
        }
        if (open)
            *open = depth;
        return quote != 0;
    }

    // Drop ` # comment`, and trailing blanks.
    static std::string stripComment(const std::string& s) {
        size_t cut = s.size();
        scan(s, [&](size_t i, int) {
            if (s[i] != '#' || (i && s[i - 1] != ' ' && s[i - 1] != '\t'))
                return true;
            cut = i;
            return false;
        });
        while (cut && (s[cut - 1] == ' ' || s[cut - 1] == '\t'))
            --cut;
        return s.substr(0, cut);
    }

    // Where the colon of `key: value` or `key:` is, or npos.
    static size_t keyColon(const std::string& s, bool flow = false) {
        size_t at = std::string::npos;
        scan(s, [&](size_t i, int depth) {
            if (s[i] == ':' && depth == 0 &&
                (i + 1 == s.size() || s[i + 1] == ' ' || s[i + 1] == '\t' || flow)) {
                at = i;
                return false;
            }
            return true;
        });
        return at;
    }

    static bool isItem(const std::string& s) { return s == "-" || s.rfind("- ", 0) == 0; }

    static bool isFlow(const std::string& s) {
        return !s.empty() && (s.front() == '{' || s.front() == '[');
    }

    static std::string unquote(const std::string& s, bool* quoted = nullptr) {
        if (s.size() < 2 || s.front() != s.back() || (s.front() != '"' && s.front() != '\''))
            return s;
        const char q = s.front();
        std::string out;
        for (size_t i = 1; i + 1 < s.size(); ++i) {
            char c = s[i];
            if (c == q && q == '\'' && s[i + 1] == '\'' && i + 2 < s.size()) {
                ++i;
            } else if (c == q) {
                return s;  // `"a" or "b"`: not one quoted scalar
            } else if (c == '\\' && q == '"' && i + 2 < s.size()) {
                switch (char e = s[++i]) {
                    case 'n': c = '\n'; break;
                    case 't': c = '\t'; break;
                    case '"': case '\\': case '/': c = e; break;
                    default: out += '\\'; c = e;  // `"\d"`: keep a stray escape as written
                }
            }
            out += c;
        }
        if (quoted)
            *quoted = true;
        return out;
    }

    static void setScalar(Node& n, const std::string& raw) {
        n.value = unquote(trimWs(raw), &n.quoted);
    }

    static std::vector<std::string> splitFlow(const std::string& s) {
        std::vector<std::string> out(1);
        size_t from = 0;
        scan(s, [&](size_t i, int depth) {
            if (s[i] == ',' && depth == 0) {
                out.back() = trimWs(s.substr(from, i - from));
                out.emplace_back();
                from = i + 1;
            }
            return true;
        });
        out.back() = trimWs(s.substr(from));
        return out;
    }

    // `{a: b, c: [d]}` or `[a, {b: c}]` becomes the children of n.
    static void parseFlow(Node& n, const std::string& text, Source* src = nullptr) {
        const bool map = text.front() == '{';
        if (text.back() != (map ? '}' : ']')) {  // `[a] and more` is text
            if (src) src->problem(n.line, std::string("text after the closing ") + (map ? "}" : "]"));
            setScalar(n, text);
            return;
        }
        n.shape = map ? Shape::Map : Shape::List;
        for (auto& e : splitFlow(text.substr(1, text.size() - 2))) {
            if (e.empty())
                continue;
            Node c;
            c.line = n.line;
            std::string v = e;
            if (map) {
                size_t colon = keyColon(e);
                if (colon == std::string::npos)
                    colon = keyColon(e, true);
                if (colon == std::string::npos) {
                    if (src) src->problem(n.line, "`" + e + "` in {…} is not a `key: value` pair");
                    continue;
                }
                c.key = unquote(trimWs(e.substr(0, colon)));
                v = trimWs(e.substr(colon + 1));
            } else {
                c.isList = true;
            }
            if (isFlow(v))
                parseFlow(c, v, src);
            else
                setScalar(c, v);
            n.children.push_back(std::move(c));
        }
    }

    static bool isBlockHeader(const std::string& v) {
        return !v.empty() && (v[0] == '|' || v[0] == '>') && v.size() <= 3 &&
               v.find_first_not_of("+-123456789", 1) == std::string::npos;
    }

    // The raw lines under `key: |`, comments and blank lines included.
    static std::string readBlockScalar(Source& src, const std::string& header, int parentIndent) {
        int indent = -1;
        for (char c : header)
            if (c >= '1' && c <= '9')
                indent = parentIndent + (c - '0');
        std::vector<std::string> body;
        for (; src.at < src.lines.size(); ++src.at) {
            const auto& l = src.lines[src.at];
            if (trimWs(l).empty()) {
                body.push_back(indent >= 0 && (int)l.size() > indent ? l.substr(indent) : "");
                continue;
            }
            int in = indentOf(l);
            if (in <= parentIndent)
                break;
            if (indent < 0)
                indent = in;
            body.push_back(l.substr(std::min(in, indent)));
        }
        while (!body.empty() && trimWs(body.back()).empty())
            body.pop_back();
        std::string out;
        const bool fold = header[0] == '>';
        bool gap = true;  // the next line does not need a joiner
        for (size_t i = 0; i < body.size(); ++i) {
            if (!fold) {
                out += (i ? "\n" : "") + body[i];
            } else if (body[i].empty()) {
                out += '\n';
                gap = true;
            } else {
                const bool deeper = body[i][0] == ' ';
                if (deeper && !gap)
                    out += '\n';
                else if (!gap)
                    out += out.back() == '\n' ? "" : " ";
                out += body[i];
                gap = false;
                if (deeper && i + 1 < body.size()) {
                    out += '\n';
                    gap = true;
                }
            }
        }
        return out;
    }

    // Skip blank and comment lines; false at the end or at a line left of indent.
    static bool nextLine(Source& src, int indent) {
        for (; src.at < src.lines.size(); ++src.at) {
            const auto t = trimWs(src.lines[src.at]);
            if (t.empty() || t[0] == '#' || (t == "---" && indentOf(src.lines[src.at]) == 0))
                continue;
            return indentOf(src.lines[src.at]) >= indent;
        }
        return false;
    }

    // Give n the value that starts with `raw` on the current line and may go on
    // below it. src.at is the line after the current one. `ownIndent` is the
    // column of the key; only deeper lines (or a list at the key's own column)
    // belong to it.
    static void parseValue(Node& n, std::string raw, Source& src, int ownIndent) {
        if (isBlockHeader(raw)) {
            n.value = readBlockScalar(src, raw, ownIndent);
            n.quoted = true;
            return;
        }
        if (raw.empty() && nextLine(src, ownIndent + 1)) {
            const auto t = stripComment(trimWs(src.lines[src.at]));
            if (isFlow(t) && keyColon(t) == std::string::npos) {
                raw = t;
                ++src.at;
            }
        }
        if (isFlow(raw)) {
            int depth = 0;
            scan(raw, [](size_t, int) { return true; }, &depth);
            const int from = (int)src.at;
            while (depth > 0 && src.at < src.lines.size()) {
                // A missing comma at a line end is forgiven.
                const auto more = stripComment(trimWs(src.lines[src.at++]));
                const char last = raw.back();
                if (!more.empty() && more[0] != '#')
                    raw += (last == ',' || last == '[' || last == '{' || last == ':' ? " " : ", ") + more;
                scan(raw, [](size_t, int) { return true; }, &depth);
            }
            if (depth > 0)
                src.problem(from, std::string("this ") + raw[0] + " is never closed");
            parseFlow(n, raw, &src);
            return;
        }
        if (raw.empty()) {
            if (nextLine(src, ownIndent + 1))
                parseBlock(n, src, indentOf(src.lines[src.at]));
            else if (!n.isList && nextLine(src, ownIndent) &&
                     isItem(trimWs(src.lines[src.at])))
                parseBlock(n, src, ownIndent, true);
            return;
        }
        // A quoted or plain scalar that goes on.
        const bool inQuote = (raw[0] == '"' || raw[0] == '\'');
        const int from = (int)src.at;
        while (src.at < src.lines.size()) {
            const bool open = inQuote && scan(raw, [](size_t, int) { return true; });
            if (inQuote && !open)
                break;
            const auto& l = src.lines[src.at];
            const auto t = open ? trimWs(l) : stripComment(trimWs(l));
            if (!open && (t.empty() || t[0] == '#' || indentOf(l) <= ownIndent || isItem(t) ||
                          keyColon(t) != std::string::npos))
                break;
            raw += t.empty() ? "\n" : (raw.back() == '\n' ? "" : " ") + t;
            ++src.at;
        }
        if (inQuote && scan(raw, [](size_t, int) { return true; }))
            src.problem(from, "this quote is never closed");
        setScalar(n, raw);
    }

    // Lines at `indent` or deeper become children of parent. With itemsOnly,
    // stop at the first line that is not a list item at that column.
    static void parseBlock(Node& parent, Source& src, int indent, bool itemsOnly = false) {
        while (nextLine(src, indent)) {
            const int lineNo = (int)src.at + 1;
            const int col = indentOf(src.lines[src.at]);
            const std::string t = stripComment(src.lines[src.at].substr(col));
            if (itemsOnly && (col != indent || !isItem(t)))
                return;
            if (!t.empty() && t[0] == '\t')
                src.problem(lineNo, "a tab in the indentation: use spaces");
            else if (col > indent)
                src.problem(lineNo, "indented deeper than the lines it belongs with");
            if (isItem(t)) {
                parent.shape = Shape::List;
                parseItem(parent, src, t, col, lineNo);
                continue;
            }
            ++src.at;
            const size_t colon = keyColon(t);
            if (colon == std::string::npos) {  // stray text
                src.problem(lineNo, keyColon(t, true) != std::string::npos
                                        ? "needs a space after the colon"
                                        : "neither `key: value` nor a list item");
                continue;
            }
            if (parent.shape == Shape::Scalar)
                parent.shape = Shape::Map;
            Node kv;
            kv.line = lineNo;
            kv.key = unquote(trimWs(t.substr(0, colon)));
            if (const Node* twin = find(parent, kv.key))
                src.problem(lineNo, "`" + kv.key + "` is already set on line " +
                                        std::to_string(twin->line) + ", and that one counts");
            else if (parent.shape == Shape::List && !parent.children.empty())
                src.problem(lineNo, "`" + kv.key + ":` among list items");
            parseValue(kv, trimWs(t.substr(colon + 1)), src, col);
            parent.children.push_back(std::move(kv));
        }
    }

    static void parseItem(Node& parent, Source& src, const std::string& t, int col, int lineNo) {
        Node item;
        item.isList = true;
        item.line = lineNo;
        const size_t at = t.find_first_not_of(' ', 1);
        const std::string rest = at == std::string::npos ? "" : t.substr(at);
        const size_t colon = isFlow(rest) ? std::string::npos : keyColon(rest);
        if (!rest.empty() && (colon != std::string::npos || isItem(rest))) {
            // A map or list that starts on the dash line: read it as if the
            // dash were a blank, then lift the first scalar pair.
            src.lines[src.at][col] = ' ';
            parseBlock(item, src, col + (int)at);
            if (item.shape == Shape::Map && item.children.front().shape == Shape::Scalar) {
                Node first = std::move(item.children.front());
                item.children.erase(item.children.begin());
                item.key = first.key;
                item.value = first.value;
                item.quoted = first.quoted;
            }
        } else {
            ++src.at;
            parseValue(item, rest, src, col);
        }
        parent.children.push_back(std::move(item));
    }
};

}  // namespace leviathan
