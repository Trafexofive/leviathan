// src/tools/builtins/html_text.hpp — an HTML page as text a model can read.
// Keeps headings, list items, table cells, code blocks and links. No DOM: one
// pass over the tags, which is enough to drop the 90% of a page that is markup.
#pragma once

#include <cctype>
#include <cstdlib>
#include <map>
#include <string>

namespace leviathan::tools::builtins {

namespace htmltext {

inline void utf8(std::string& out, unsigned long c) {
    if (c == 0 || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) return;
    if (c < 0x80) out += static_cast<char>(c);
    else if (c < 0x800) {
        out += static_cast<char>(0xC0 | c >> 6);
        out += static_cast<char>(0x80 | (c & 63));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | c >> 12);
        out += static_cast<char>(0x80 | (c >> 6 & 63));
        out += static_cast<char>(0x80 | (c & 63));
    } else {
        out += static_cast<char>(0xF0 | c >> 18);
        out += static_cast<char>(0x80 | (c >> 12 & 63));
        out += static_cast<char>(0x80 | (c >> 6 & 63));
        out += static_cast<char>(0x80 | (c & 63));
    }
}

inline std::string entities(const std::string& s) {
    static const std::map<std::string, const char*> named = {
        {"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "},
        {"ndash", "-"}, {"mdash", "-"}, {"hellip", "..."}, {"lsquo", "'"}, {"rsquo", "'"},
        {"ldquo", "\""}, {"rdquo", "\""}, {"copy", "(c)"}, {"middot", "·"}, {"bull", "•"},
        {"rarr", "→"}, {"larr", "←"}, {"times", "×"}, {"euro", "€"}, {"shy", ""}, {"zwnj", ""}};
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        const size_t end = s[i] == '&' ? s.find(';', i) : std::string::npos;
        if (end == std::string::npos || end - i > 10) {
            out += s[i];
            continue;
        }
        const std::string name = s.substr(i + 1, end - i - 1);
        if (name.size() > 1 && name[0] == '#') {
            const bool hex = name[1] == 'x' || name[1] == 'X';
            const unsigned long c = std::strtoul(name.c_str() + (hex ? 2 : 1), nullptr, hex ? 16 : 10);
            if (c == 0xA0) out += ' ';
            else utf8(out, c);
        } else if (auto it = named.find(name); it != named.end()) out += it->second;
        else {
            out += s[i];
            continue;
        }
        i = end;
    }
    return out;
}

inline std::string attribute(const std::string& tag, const std::string& name) {
    std::string low;
    for (char c : tag) low += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (size_t at = low.find(name); at != std::string::npos; at = low.find(name, at + 1)) {
        if (at == 0 || !std::isspace(static_cast<unsigned char>(low[at - 1]))) continue;
        size_t i = at + name.size();
        while (i < low.size() && std::isspace(static_cast<unsigned char>(low[i]))) ++i;
        if (i >= low.size() || low[i] != '=') continue;
        ++i;
        while (i < low.size() && std::isspace(static_cast<unsigned char>(low[i]))) ++i;
        if (i >= low.size()) return {};
        if (tag[i] == '"' || tag[i] == '\'') return entities(tag.substr(i + 1, tag.find(tag[i], i + 1) - i - 1));
        return entities(tag.substr(i, tag.find_first_of(" \t\r\n>", i) - i));
    }
    return {};
}

inline std::string absolute(const std::string& href, const std::string& base) {
    if (href.find("://") != std::string::npos) return href;
    const size_t host = base.find("://");
    if (host == std::string::npos) return href;
    const size_t path = base.find('/', host + 3);
    const std::string origin = base.substr(0, path);
    if (href.rfind("//", 0) == 0) return base.substr(0, host + 1) + href;
    if (href[0] == '/') return origin + href;
    const std::string dir = path == std::string::npos ? origin + "/" : base.substr(0, base.find_first_of("?#", path));
    return dir.substr(0, dir.rfind('/') + 1) + href;
}

}  // namespace htmltext

inline std::string htmlToText(const std::string& html, const std::string& base) {
    using namespace htmltext;
    std::string out, href;
    size_t linkStart = 0;
    int pre = 0;
    auto lineBreak = [&](int blank) {
        while (!pre && !out.empty() && out.back() == ' ') out.pop_back();
        if (out.empty()) return;
        int have = 0;
        while (have < static_cast<int>(out.size()) && out[out.size() - 1 - static_cast<size_t>(have)] == '\n') ++have;
        for (; have < blank + 1; ++have) out += '\n';
    };
    for (size_t i = 0; i < html.size();) {
        if (html[i] != '<') {
            const size_t end = std::min(html.size(), html.find('<', i));
            const std::string text = entities(html.substr(i, end - i));
            i = end;
            if (pre) {
                out += text;
                continue;
            }
            for (char c : text) {
                if (std::isspace(static_cast<unsigned char>(c))) {
                    if (!out.empty() && out.back() != ' ' && out.back() != '\n') out += ' ';
                } else out += c;
            }
            continue;
        }
        if (html.compare(i, 4, "<!--") == 0) {
            const size_t end = html.find("-->", i + 4);
            i = end == std::string::npos ? html.size() : end + 3;
            continue;
        }
        size_t n = i + 1;
        const bool close = n < html.size() && html[n] == '/';
        if (close) ++n;
        std::string name;
        while (n < html.size() && std::isalnum(static_cast<unsigned char>(html[n])))
            name += static_cast<char>(std::tolower(static_cast<unsigned char>(html[n++])));
        if (name.empty() && !close && n < html.size() && html[n] != '!' && html[n] != '?') {
            out += '<';  // a bare "a < b"
            ++i;
            continue;
        }
        // The tag's end, past any ">" inside quotes.
        char quote = 0;
        while (n < html.size() && (quote || html[n] != '>')) {
            if (quote) quote = html[n] == quote ? 0 : quote;
            else if (html[n] == '"' || html[n] == '\'') quote = html[n];
            ++n;
        }
        const std::string tag = html.substr(i, n - i);
        i = std::min(html.size(), n + 1);

        if (!close && (name == "script" || name == "style" || name == "noscript" || name == "svg" ||
                       name == "template" || name == "iframe")) {
            size_t end = i;
            const std::string stop = "</" + name;
            auto same = [&](size_t at) {
                for (size_t k = 0; k < stop.size(); ++k)
                    if (std::tolower(static_cast<unsigned char>(html[at + k])) != stop[k]) return false;
                return true;
            };
            while ((end = html.find("</", end)) != std::string::npos && end + stop.size() <= html.size() && !same(end))
                end += 2;
            if (end == std::string::npos || end + stop.size() > html.size()) break;
            i = std::min(html.size(), html.find('>', end));
            if (i < html.size()) ++i;
        } else if (name == "title") {
            if (!close) lineBreak(0);
            else lineBreak(1);
        } else if (name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6') {
            lineBreak(1);
            if (!close) out += std::string(static_cast<size_t>(name[1] - '0'), '#') + " ";
        } else if (name == "pre") {
            lineBreak(0);
            out += close ? "```\n" : "```\n";
            pre = close ? std::max(0, pre - 1) : pre + 1;
        } else if (name == "code" && !pre) {
            out += '`';
        } else if (name == "br") {
            out += '\n';
        } else if (name == "li") {
            lineBreak(0);
            if (!close) out += "- ";
        } else if (name == "tr") {
            lineBreak(0);
        } else if (name == "td" || name == "th") {
            if (!close && !out.empty() && out.back() != '\n') out += out.back() == ' ' ? "| " : " | ";
        } else if (name == "a") {
            if (!close) {
                href = attribute(tag, "href");
                linkStart = out.size();
            } else if (!href.empty()) {
                // A link with words gets its address; anchors and scripts don't.
                if (href[0] != '#' && href.rfind("javascript:", 0) != 0 && out.size() > linkStart &&
                    out.find_first_not_of(" \n", linkStart) != std::string::npos)
                    out += " (" + absolute(href, base) + ")";
                href.clear();
            }
        } else if (name == "img" && !close) {
            const std::string alt = attribute(tag, "alt");
            if (!alt.empty()) out += "[image: " + alt + "]";
        } else if (name == "p" || name == "table" || name == "ul" || name == "ol" || name == "blockquote" ||
                   name == "section" || name == "article" || name == "dl") {
            lineBreak(1);
        } else if (name == "div" || name == "header" || name == "footer" || name == "nav" || name == "main" ||
                   name == "aside" || name == "form" || name == "dt" || name == "dd" || name == "option" ||
                   name == "figure" || name == "figcaption" || name == "hr" || name == "button") {
            lineBreak(0);
        }
    }
    // Empty list items and table rows leave marks with nothing behind them.
    std::string clean, line;
    int blank = 0;
    for (size_t i = 0; i <= out.size(); ++i) {
        if (i < out.size() && out[i] != '\n') {
            line += out[i];
            continue;
        }
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r')) line.pop_back();
        const bool bare = line.find_first_not_of(" -|#`") == std::string::npos && line != "```";
        if (bare) line.clear();
        if (!line.empty()) {
            if (blank && !clean.empty()) clean += '\n';
            clean += line + "\n";
            blank = 0;
        } else ++blank;
        line.clear();
    }
    return clean;
}

}  // namespace leviathan::tools::builtins
