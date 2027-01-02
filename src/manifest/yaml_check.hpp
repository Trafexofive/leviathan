#pragma once
// Says where a manifest stops being YAML. The parser reads what it can and
// drops the rest, which turns a missing bracket into a strange error further
// down, or into none.
#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace leviathan {

struct YamlProblem {
    int line = 0;  // 0: none
    std::string text;
};

inline YamlProblem yamlProblem(const std::string& yaml) {
    std::vector<std::string> lines(1);
    for (char c : yaml) {
        if (c == '\n') lines.emplace_back();
        else if (c != '\r') lines.back() += c;
    }
    struct Level { int col; bool list; std::map<std::string, int> keys; };
    std::vector<Level> levels;
    std::string brackets;     // what has to close, innermost last
    char quote = 0;
    int openLine = 0, openCol = 0;
    int blockCol = -1;        // inside `key: |`, whose key stands here
    int taken = -1;           // column of a key that already has a value on its line
    int waiting = -1;         // column of a key without one

    // Reads a value's brackets and quotes. False when something closes that was not open.
    auto read = [&](const std::string& s, size_t from, int line, int col) {
        bool start = true;
        for (size_t i = from; i < s.size(); ++i) {
            const char c = s[i];
            if (quote) {
                if (c == '\\' && quote == '"') ++i;
                else if (c == quote && quote == '\'' && i + 1 < s.size() && s[i + 1] == '\'') ++i;
                else if (c == quote) quote = 0;
                continue;
            }
            if (c == '#' && (i == from || s[i - 1] == ' ' || s[i - 1] == '\t')) break;
            if ((c == '"' || c == '\'') && start) {
                if (brackets.empty()) { openLine = line; openCol = col; }
                quote = c;
                start = false;
                continue;
            }
            if (c == '[' || c == '{') {
                if (brackets.empty()) { openLine = line; openCol = col; }
                brackets += c == '[' ? ']' : '}';
            } else if (c == ']' || c == '}') {
                if (brackets.empty() || brackets.back() != c) return false;
                brackets.pop_back();
                if (brackets.empty()) break;  // `[a] and more` is text
            }
            if (c != ' ' && c != '\t') start = c == '[' || c == '{' || c == ',' || c == ':';
        }
        return true;
    };
    auto never = [&] {
        return YamlProblem{openLine, quote ? std::string("a ") + quote + " opens here and never closes"
                                           : std::string("a `") + (brackets.front() == ']' ? "[" : "{") + "` opens here and never closes"};
    };

    for (size_t n = 0; n < lines.size(); ++n) {
        const std::string& l = lines[n];
        const int line = (int)n + 1;
        size_t col = l.find_first_not_of(' ');
        if (col == std::string::npos) continue;
        const bool blank = l.find_first_not_of(" \t") == std::string::npos;
        if (blockCol >= 0) {
            if (blank || (int)col > blockCol) continue;
            blockCol = -1;
        }
        if (blank) continue;
        if (quote || !brackets.empty()) {
            if ((int)col <= openCol && l[col] != ']' && l[col] != '}' && (!quote || l.find(": ", col) != std::string::npos || l.back() == ':'))
                return never();
            if (!read(l, col, line, openCol)) return {line, std::string("`") + "]}"[brackets.empty() ? 0 : brackets.back() == ']'] + "` closes something else than what is open"};
            continue;
        }
        if (l[col] == '#') continue;
        if (l[col] == '\t') return {line, "this line is indented with a tab. YAML wants spaces"};
        if (col == 0 && (l.compare(0, 3, "---") == 0 || l.compare(0, 3, "...") == 0)) continue;

        // Each dash opens a list, and what follows it stands in its own column.
        bool fresh = true;
        auto enter = [&](int c, bool list) -> std::string {
            bool left = false;
            while (!levels.empty() && levels.back().col > c) { levels.pop_back(); left = true; }
            if (left && fresh && (levels.empty() || levels.back().col < c)) return "this line lines up with nothing above it";
            if (levels.empty() || levels.back().col < c) {
                if (fresh && !levels.empty() && waiting < 0 && !levels.back().list) return "this line is deeper than the one above it, which already has a value";
                if (fresh && !levels.empty() && waiting != levels.back().col && !levels.back().list) return "this line lines up with nothing above it";
                levels.push_back({c, list, {}});
            } else if (levels.back().list != list) {
                // A list may stand in its key's own column.
                if (list && waiting == c) levels.push_back({c, true, {}});
                else if (!list && levels.size() > 1 && levels[levels.size() - 2].col == c) levels.pop_back();
                else return list ? "a list item stands among keys" : "a key stands among list items";
            }
            return "";
        };
        bool item = false;
        while (l[col] == '-' && (col + 1 == l.size() || l[col + 1] == ' ')) {
            if (const std::string bad = enter((int)col, true); !bad.empty()) return {line, bad};
            item = true;
            fresh = false;
            waiting = taken = -1;
            const size_t next = l.find_first_not_of(' ', col + 1);
            if (next == std::string::npos || l[next] == '#') { col = std::string::npos; break; }
            col = next;
        }
        if (col == std::string::npos) continue;

        // The colon of `key: value`, outside quotes and brackets.
        size_t colon = std::string::npos;
        {
            char q = 0;
            int depth = 0;
            bool start = true;
            for (size_t i = col; i < l.size(); ++i) {
                const char c = l[i];
                if (q) { if (c == '\\' && q == '"') ++i; else if (c == q) q = 0; continue; }
                if (c == '#' && i && l[i - 1] == ' ') break;
                if ((c == '"' || c == '\'') && start) { q = c; start = false; continue; }
                if (c == '[' || c == '{') ++depth;
                if (c == ']' || c == '}') --depth;
                if (c == ':' && depth <= 0 && (i + 1 == l.size() || l[i + 1] == ' ' || l[i + 1] == '\t')) { colon = i; break; }
                if (c != ' ') start = false;
            }
        }
        size_t value = col;
        if (colon != std::string::npos && l[col] != '[' && l[col] != '{') {
            if (const std::string bad = enter((int)col, false); !bad.empty()) return {line, bad};
            std::string key = l.substr(col, colon - col);
            while (!key.empty() && key.back() == ' ') key.pop_back();
            auto [was, added] = levels.back().keys.emplace(key, line);
            if (!added) return {line, "`" + key + "` is here twice, first on line " + std::to_string(was->second)};
            value = l.find_first_not_of(" \t", colon + 1);
            if (value == std::string::npos || l[value] == '#') { waiting = (int)col; taken = -1; continue; }
            waiting = -1;
            taken = (int)col;
        } else if (!item) {
            // A plain value may go on below, and may start below its key.
            const bool goesOn = taken >= 0 && (int)col > taken, starts = waiting >= 0 && (int)col > waiting;
            if (!goesOn && !starts) {
                std::string t = l.substr(col, 40);
                return {line, "`" + t + (l.size() > col + 40 ? "…" : "") + "` is neither `key: value` nor a list item"};
            }
            if (goesOn) continue;
            taken = waiting;
            waiting = -1;
        } else {
            taken = (int)col - 1;
        }
        const char c = l[value];
        if (c == '|' || c == '>') {
            size_t e = value + 1;
            while (e < l.size() && std::string("+-123456789").find(l[e]) != std::string::npos) ++e;
            const size_t rest = l.find_first_not_of(' ', e);
            if (rest == std::string::npos || l[rest] == '#') blockCol = colon == std::string::npos && item ? (int)l.find_first_not_of(' ') : (int)col;
        } else if (c == '[' || c == '{' || c == '"' || c == '\'') {
            if (!read(l, value, line, (int)col)) return {line, "a bracket closes something else than what is open"};
        }
    }
    if (quote || !brackets.empty()) return never();
    return {};
}

}  // namespace leviathan
