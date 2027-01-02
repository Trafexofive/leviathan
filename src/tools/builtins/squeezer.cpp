// src/tools/builtins/squeezer.cpp — what is in a source tree, without the code:
// imports, types and signatures, each with its line. Scanners, not parsers:
// they know comments, strings and nesting, and that is enough for a map.
#include "squeezer.hpp"

#include <filesystem>
#include <fstream>
#include <functional>
#include <set>

#include "common.hpp"

namespace fs = std::filesystem;

namespace leviathan::tools::builtins {

namespace {

struct Sig {
    int line;
    int depth;
    std::string text;
};
struct Map {
    std::vector<std::string> imports;
    std::vector<Sig> sigs;
};

const char* langOf(const fs::path& p) {
    const std::string e = askLower(p.extension().string());
    if (e == ".py" || e == ".pyi") return "python";
    if (e == ".c") return "c";
    if (e == ".h" || e == ".cpp" || e == ".hpp" || e == ".cc" || e == ".cxx" || e == ".hh" || e == ".ipp") return "cpp";
    if (e == ".js" || e == ".jsx" || e == ".mjs" || e == ".cjs") return "javascript";
    if (e == ".ts" || e == ".tsx" || e == ".mts") return "typescript";
    if (e == ".go") return "go";
    return nullptr;
}

bool word(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$'; }

bool starts(const std::string& s, const char* w) {
    const size_t n = std::char_traits<char>::length(w);
    return s.compare(0, n, w) == 0 && (s.size() == n || !word(s[n]) || !word(w[n - 1]));
}

bool hasWord(const std::string& s, const char* w) {
    const size_t n = std::char_traits<char>::length(w);
    for (size_t at = s.find(w); at != std::string::npos; at = s.find(w, at + 1))
        if ((at == 0 || !word(s[at - 1])) && (at + n >= s.size() || !word(s[at + n]))) return true;
    return false;
}

// One space for every run of blanks, none inside brackets' edges.
std::string tidy(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            if ((c == ')' || c == ',' || c == ']') && !out.empty() && out.back() == ' ') out.pop_back();
            out += c;
        } else if (!out.empty() && out.back() != ' ' && out.back() != '(' && out.back() != '[') out += ' ';
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.size() > 300) out = out.substr(0, 300) + "...";
    return out;
}

// ── C, C++, JavaScript, TypeScript, Go ───────────────────────────────
// All five put declarations in braces. What differs is which braces to look into.

enum class Look { Inside, Skip };
struct Verdict {
    Look look = Look::Skip;
    std::string sig;  // "" for nothing to report
};
using Judge = std::function<Verdict(const std::string& text, char end, int depth)>;

// Calls `judge` with the text before each "{", ";" or end of line (when
// `newlines`) that stands where declarations stand.
void scanBraces(const std::string& s, bool newlines, bool backticks, bool regexes, Map& map, const Judge& judge) {
    std::string acc;
    std::vector<Look> scopes;
    std::vector<bool> named;
    int paren = 0, line = 1, from = 1, depth = 0, skip = 0;
    auto settle = [&](char end) {
        Verdict v;
        const std::string text = tidy(acc);
        if (!text.empty()) v = judge(text, end, depth);
        if (!v.sig.empty()) map.sigs.push_back({from, depth, v.sig});
        acc.clear();
        return v;
    };
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        const char n = i + 1 < s.size() ? s[i + 1] : 0;
        if (c == '\n') ++line;
        if (c == '/' && n == '/') {
            i = std::min(s.find('\n', i), s.size()) - 1;
            continue;
        }
        if (c == '/' && n == '*') {
            const size_t end = s.find("*/", i + 2);
            const size_t stop = end == std::string::npos ? s.size() : end + 2;
            line += static_cast<int>(std::count(s.begin() + static_cast<long>(i), s.begin() + static_cast<long>(stop), '\n'));
            i = stop - 1;
            continue;
        }
        // 1'000'000 is a number, not the start of a character.
        const bool digits = c == '\'' && i && std::isalnum(static_cast<unsigned char>(s[i - 1])) &&
                            std::isalnum(static_cast<unsigned char>(n));
        if ((c == '"' || (c == '\'' && !digits) || (c == '`' && backticks))) {
            if (c == '"' && i && s[i - 1] == 'R' && !backticks) {  // R"x(...)x"
                const size_t open = s.find('(', i);
                const std::string close = ")" + s.substr(i + 1, open == std::string::npos ? 0 : open - i - 1) + "\"";
                const size_t end = open == std::string::npos ? open : s.find(close, open);
                const size_t stop = end == std::string::npos ? s.size() : end + close.size();
                line += static_cast<int>(std::count(s.begin() + static_cast<long>(i), s.begin() + static_cast<long>(stop), '\n'));
                i = stop - 1;
                if (!skip) acc += "\"\"";
                continue;
            }
            const size_t begin = i;
            for (++i; i < s.size() && s[i] != c && (c == '`' || s[i] != '\n'); ++i) {
                if (s[i] == '\\') ++i;
                if (i < s.size() && s[i] == '\n') ++line;
            }
            if (i < s.size() && s[i] == '\n') ++line;
            // Default values and import paths read better whole. Long ones don't.
            if (!skip) acc += i - begin > 40 ? "\"...\"" : s.substr(begin, i - begin + 1);
            continue;
        }
        if (regexes && c == '/' && n != 0) {
            size_t b = i;
            while (b > 0 && s[b - 1] == ' ') --b;
            if (b == 0 || std::string("=(,:[!&|?{};\n").find(s[b - 1]) != std::string::npos) {
                bool set = false;
                size_t k = i + 1;
                for (; k < s.size() && s[k] != '\n' && (set || s[k] != '/'); ++k) {
                    if (s[k] == '\\') ++k;
                    else if (s[k] == '[') set = true;
                    else if (s[k] == ']') set = false;
                }
                if (k < s.size() && s[k] == '/') {
                    i = k;
                    continue;
                }
            }
        }
        if (skip) {
            if (c == '{') ++skip;
            else if (c == '}') --skip;
            if (!skip && c == '}' && !acc.empty() && acc.back() != '\x01') acc.clear();
            if (!skip && !acc.empty() && acc.back() == '\x01') acc.pop_back();
            continue;
        }
        if (c == '(' || c == '[') ++paren;
        else if ((c == ')' || c == ']') && paren) --paren;
        if (paren) {
            if (acc.empty()) from = line;
            acc += c;
            continue;
        }
        if (c == '{') {
            // A brace that belongs to the declaration: a default value, a member
            // in a constructor's list, a TypeScript object type.
            const std::string text = tidy(acc);
            const Verdict v = judge(text, '{', depth);
            if (v.look == Look::Skip && v.sig.empty() && !text.empty() && !newlines) {
                acc += "{...}\x01";
                skip = 1;
                continue;
            }
            settle('{');
            if (v.look == Look::Inside) {
                scopes.push_back(v.look);
                named.push_back(!v.sig.empty());
                depth += v.sig.empty() ? 0 : 1;
            } else skip = 1;
        } else if (c == '}') {
            settle('}');
            if (!scopes.empty()) {
                depth -= named.back() ? 1 : 0;
                scopes.pop_back();
                named.pop_back();
            }
        } else if (c == ';' || (c == '\n' && newlines)) {
            settle(c);
        } else {
            if (acc.empty()) {
                if (std::isspace(static_cast<unsigned char>(c))) continue;
                from = line;
            }
            acc += c;
        }
    }
}

std::string nameBefore(const std::string& s, size_t at) {
    while (at > 0 && s[at - 1] == ' ') --at;
    size_t a = at;
    while (a > 0 && (word(s[a - 1]) || s[a - 1] == '~' || s[a - 1] == ':')) --a;
    return s.substr(a, at - a);
}

// First `want` outside (), [], <> and {}.
size_t topLevel(const std::string& s, char want, size_t from = 0) {
    int d = 0;
    for (size_t i = from; i < s.size(); ++i) {
        const char c = s[i];
        if (!d && c == want) return i;
        if (c == '(' || c == '[' || c == '{') ++d;
        else if (c == ')' || c == ']' || c == '}') --d;
    }
    return std::string::npos;
}

void mapC(const std::string& src, Map& map) {
    // Preprocessor lines go first: they end at the line, not at a ";".
    std::string s;
    bool directive = false;
    for (size_t i = 0; i < src.size();) {
        const size_t nl = std::min(src.find('\n', i), src.size());
        const std::string l = src.substr(i, nl - i);
        const std::string t = askTrim(l);
        if (directive || (!t.empty() && t[0] == '#')) {
            if (!directive && t.find("include") != std::string::npos) {
                const size_t a = t.find_first_of("<\"");
                const size_t b = a == std::string::npos ? a : t.find_first_of(">\"", a + 1);
                if (b != std::string::npos) map.imports.push_back(t.substr(a + 1, b - a - 1));
            }
            directive = !t.empty() && t.back() == '\\';
        } else s += l;
        s += '\n';
        i = nl + 1;
    }
    scanBraces(s, false, false, false, map, [](std::string t, char end, int) -> Verdict {
        for (bool again = true; again;) {
            again = false;
            for (const char* label : {"public", "private", "protected", "signals", "slots"})
                if (starts(t, label) && t.find(':') != std::string::npos && t.find(':') < std::string(label).size() + 2 &&
                    t.compare(t.find(':'), 2, "::") != 0) {
                    t = askTrim(t.substr(t.find(':') + 1));
                    again = true;
                }
        }
        if (t.empty()) return {end == '{' ? Look::Skip : Look::Inside, ""};
        if (starts(t, "namespace") || starts(t, "inline namespace") || (starts(t, "extern") && t.find('(') == std::string::npos && t.find('"') != std::string::npos))
            return {Look::Inside, ""};
        if (starts(t, "using") || starts(t, "typedef") || starts(t, "friend") || starts(t, "static_assert")) return {};
        const size_t lp = topLevel(t, '('), eq = topLevel(t, '=');
        const bool op = hasWord(t, "operator");
        const std::string head = t.substr(0, std::min(lp, t.find('{')));
        const bool type = (hasWord(head, "class") || hasWord(head, "struct") || hasWord(head, "union") || hasWord(head, "enum"));
        if (type && lp == std::string::npos && eq == std::string::npos) {
            if (end != '{') return {};  // a forward declaration, or a variable
            return {hasWord(head, "enum") ? Look::Skip : Look::Inside, t};
        }
        if (lp == std::string::npos || lp == 0) return {};
        if (eq != std::string::npos && eq < lp && !op) return {};
        const std::string name = nameBefore(t, lp);
        static const std::set<std::string> no = {"if", "for", "while", "switch", "return", "catch", "sizeof",
                                                 "decltype", "alignas", "defined", "__attribute__"};
        if ((name.empty() && !op) || no.count(name)) return {};
        // "x(1);" at file scope has a name and nothing before it: a macro call.
        if (end == ';' && name == t.substr(0, name.size()) && eq == std::string::npos && name.find('~') == std::string::npos &&
            t.back() == ')' && name.find_first_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos)
            return {};
        // The constructor's member list is code, not signature.
        size_t colon = topLevel(t, ':', lp);
        while (colon != std::string::npos && colon + 1 < t.size() && t[colon + 1] == ':') colon = topLevel(t, ':', colon + 2);
        if (colon != std::string::npos && end == '{') {
            const char before = t.back();
            if (word(before) && !starts(t.substr(t.find_last_of(" ,:") + 1), "{")) return {};  // "b_{1}" still to come
            t = askTrim(t.substr(0, colon));
        }
        return {Look::Skip, t};
    });
}

void mapJs(const std::string& s, Map& map) {
    auto quoted = [](const std::string& t, size_t at) -> std::string {
        const size_t a = t.find_first_of("'\"", at);
        const size_t b = a == std::string::npos ? a : t.find(t[a], a + 1);
        return b == std::string::npos ? "" : t.substr(a + 1, b - a - 1);
    };
    scanBraces(s, true, true, true, map, [&](const std::string& full, char end, int depth) -> Verdict {
        std::string t = full;
        for (const char* w : {"export", "default", "declare", "abstract"})
            if (starts(t, w)) t = askTrim(t.substr(std::string(w).size()));
        if (starts(t, "import") || starts(full, "} from") || (starts(full, "from") && depth == 0)) {
            const std::string from = quoted(t, 0);
            if (!from.empty()) map.imports.push_back(from);
            return {};
        }
        if (const size_t r = t.find("require("); r != std::string::npos && depth == 0) {
            const std::string from = quoted(t, r);
            if (!from.empty()) map.imports.push_back(from);
            return {};
        }
        if (starts(t, "class") || starts(t, "namespace")) return end == '{' ? Verdict{Look::Inside, full} : Verdict{};
        if (starts(t, "interface") || starts(t, "enum") || starts(t, "const enum"))
            return end == '{' ? Verdict{Look::Skip, full} : Verdict{};
        if (starts(t, "type") && t.find('=') != std::string::npos) return {Look::Skip, full.substr(0, full.find('=')) + "= ..."};
        if (starts(t, "function") || starts(t, "async function")) return {Look::Skip, full};
        if ((starts(t, "const") || starts(t, "let") || starts(t, "var")) && depth == 0) {
            const size_t arrow = t.find("=>"), fn = t.find("function");
            if (arrow == std::string::npos && fn == std::string::npos) return {};
            return {Look::Skip, full.substr(0, arrow == std::string::npos ? std::string::npos : full.find("=>") + 2)};
        }
        // Inside a class: methods, and fields that hold an arrow function.
        const size_t lp = topLevel(t, '(');
        if (depth > 0 && end == '{' && lp != std::string::npos && lp > 0) {
            const std::string name = nameBefore(t, lp);
            if (name != "if" && name != "for" && name != "while" && name != "switch" && name != "catch") return {Look::Skip, full};
        }
        return {};
    });
}

void mapGo(const std::string& s, Map& map) {
    bool block = false;
    for (size_t i = 0; i < s.size();) {
        const size_t nl = std::min(s.find('\n', i), s.size());
        const std::string t = askTrim(s.substr(i, nl - i));
        i = nl + 1;
        if (t.rfind("import (", 0) == 0) block = true;
        else if (block && t == ")") block = false;
        else if (block || t.rfind("import ", 0) == 0) {
            const size_t a = t.find('"'), b = a == std::string::npos ? a : t.find('"', a + 1);
            if (b != std::string::npos) map.imports.push_back(t.substr(a + 1, b - a - 1));
        }
    }
    scanBraces(s, true, true, false, map, [](const std::string& t, char end, int) -> Verdict {
        if (starts(t, "func") && end == '{') return {Look::Skip, t};
        if (starts(t, "type") && t.find('(') != 5) return {Look::Skip, t};
        return {};
    });
}

// ── Python ───────────────────────────────────────────────────────────

void mapPython(const std::string& s, Map& map) {
    std::vector<size_t> classes;  // indentation of the classes we are in
    int line = 1;
    for (size_t i = 0; i < s.size();) {
        const int from = line;
        size_t indent = 0;
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) indent += s[i++] == '\t' ? 8 : 1;
        // One logical line: brackets and triple quotes carry on over newlines.
        std::string t;
        int depth = 0;
        size_t colon = std::string::npos;
        for (; i < s.size() && (s[i] != '\n' || depth || (!t.empty() && t.back() == '\\')); ++i) {
            const char c = s[i];
            if (c == '\n') ++line;
            if (c == '#') {
                i = std::min(s.find('\n', i), s.size()) - 1;
                continue;
            }
            if (c == '"' || c == '\'') {
                const std::string q = s.compare(i, 3, std::string(3, c)) == 0 ? std::string(3, c) : std::string(1, c);
                const size_t a = i;
                for (i += q.size(); i < s.size() && s.compare(i, q.size(), q) != 0 && (q.size() == 3 || s[i] != '\n'); ++i) {
                    if (s[i] == '\n') ++line;
                    if (s[i] == '\\') ++i;
                }
                i += q.size() - 1;
                t += i - a > 40 ? "\"...\"" : s.substr(a, i - a + 1);
                continue;
            }
            if (c == '(' || c == '[' || c == '{') ++depth;
            else if ((c == ')' || c == ']' || c == '}') && depth) --depth;
            if (c == ':' && !depth && colon == std::string::npos) colon = t.size();
            t += c == '\n' ? ' ' : c;
        }
        if (i < s.size()) ++i;
        ++line;
        if (askTrim(t).empty()) continue;
        while (!classes.empty() && indent <= classes.back()) classes.pop_back();
        if (starts(t, "import") || (starts(t, "from") && hasWord(t, "import"))) {
            if (!indent) map.imports.push_back(tidy(t));
            continue;
        }
        const bool cls = starts(t, "class"), def = starts(t, "def") || starts(t, "async def");
        // A function inside a function is its own business.
        if ((cls || def) && indent <= (classes.empty() ? 0 : classes.back() + 8)) {
            std::string sig = tidy(t.substr(0, colon));
            if (!sig.empty() && sig[sig.size() - 1] == ',') sig.pop_back();
            if (const size_t odd = sig.find(",)"); odd != std::string::npos) sig.erase(odd, 1);
            map.sigs.push_back({from, static_cast<int>(classes.size()), sig});
            if (cls) classes.push_back(indent);
        }
    }
}

}  // namespace

std::string squeezer(const Json::Value& p) {
    const std::string path = argStr(p, {"path"});
    if (path.empty()) return jsonErr("path is required");
    const bool recursive = argBool(p, {"recursive"}, true);
    const int maxFiles = std::clamp(argInt(p, {"max_files"}, 200), 1, 2000);
    std::set<std::string> only;
    for (std::string l : argList(p, {"languages", "language"})) {
        l = askLower(l);
        only.insert(l == "c++" || l == "cxx" || l == "hpp" ? "cpp" : l == "py" ? "python"
                    : l == "js" ? "javascript" : l == "ts" ? "typescript" : l);
    }

    std::error_code ec;
    const fs::path root(path);
    if (!fs::exists(root, ec)) return jsonErr(pathNotFound(path));
    Json::Value files(Json::arrayValue);
    std::string text;
    int mapped = 0, left = 0, large = 0, total = 0;
    bool stopped = false;
    auto one = [&](const fs::path& f) {
        const char* lang = langOf(f);
        if (!lang || (!only.empty() && !only.count(lang))) return;
        if (mapped >= maxFiles) {
            ++left;
            return;
        }
        std::error_code se;
        if (fs::file_size(f, se) > 2u << 20 || se) {
            ++large;
            return;
        }
        std::ifstream in(f, std::ios::binary);
        const std::string src{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        if (!in || looksBinary(src)) return;
        Map map;
        const std::string l = lang;
        if (l == "python") mapPython(src, map);
        else if (l == "go") mapGo(src, map);
        else if (l == "c" || l == "cpp") mapC(src, map);
        else mapJs(src, map);

        ++mapped;
        total += static_cast<int>(map.sigs.size());
        Json::Value rec;
        rec["path"] = f.string();
        rec["language"] = lang;
        rec["imports"] = Json::Value(Json::arrayValue);
        rec["signatures"] = Json::Value(Json::arrayValue);
        text += f.string() + "  " + lang + "\n";
        std::string uses;
        for (const auto& i : map.imports) {
            rec["imports"].append(i);
            if (uses.size() < 400) uses += (uses.empty() ? "" : l == "python" ? "; " : ", ") + i;
        }
        if (!uses.empty()) text += "  uses " + uses + "\n";
        for (const auto& s : map.sigs) {
            rec["signatures"].append(s.text);
            text += "  " + std::to_string(s.line) + ": " + std::string(static_cast<size_t>(s.depth) * 2, ' ') + s.text + "\n";
        }
        files.append(rec);
    };
    std::function<void(const fs::path&)> visit = [&](const fs::path& dir) {
        std::vector<fs::directory_entry> kids;
        sortedEntries(dir, kids);
        for (const auto& e : kids) {
            if (!runIsActive()) stopped = true;
            if (stopped) return;
            std::error_code se;
            if (!e.is_directory(se)) {
                if (e.is_regular_file(se)) one(e.path());
            } else if (recursive && !e.is_symlink(se) && !skipDirName(e.path().filename().string())) visit(e.path());
        }
    };
    if (fs::is_directory(root, ec)) visit(root);
    else {
        one(root);
        if (!mapped && !langOf(root)) {
            Json::Value rec;
            rec["path"] = path;
            rec["skipped_reason"] = "unsupported extension: " + root.extension().string();
            files.append(rec);
            text = path + " is in no language this tool maps (C, C++, Python, JavaScript, TypeScript, Go). fs_read reads it\n";
        }
    }
    if (stopped) return jsonErr("stopped by the operator");
    if (text.empty()) text = "(no C, C++, Python, JavaScript, TypeScript or Go files here)\n";
    if (left) text += note(std::to_string(left) + " more files not mapped. Raise max_files or narrow path");
    if (large) text += note(std::to_string(large) + " files over 2 MB left out");

    Json::Value r;
    r["success"] = true;
    r["root"] = root.string();
    r["files"] = files;
    r["stats"]["files_processed"] = mapped;
    r["stats"]["files_skipped"] = left + large;
    r["stats"]["total_signatures"] = total;
    r["stats"]["truncated"] = left > 0;
    r["truncated"] = left > 0;
    r["output"] = text;
    return jsonStr(r);
}

std::string squeezerStreaming(const Json::Value& p, const std::function<void(const std::string&, bool)>&) {
    return squeezer(p);
}

}  // namespace leviathan::tools::builtins
