#pragma once
// Full-page reader: a block of the chat, a file at its lines, a diff, the live
// output of a job. Vim-ish cursor, visual selection, search and yank; Enter on
// a line that names a file goes there, Esc comes back. "?" lists the keys.

#include <algorithm>
#include <cctype>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "inkcell/text.hpp"
#include "src/ui/theme/leviathan_theme.hpp"
#include "src/ui/chat/markdown_spans.hpp"
#include "src/ui/model/card_actions.hpp"

namespace leviathan::ui::chat {

enum class ReaderVisual : uint8_t { None = 0, Char = 1, Line = 2 };

struct BlockReaderState {
    bool open = false;
    std::string title;
    std::string body;
    int scroll = 0;
    int cursor = 0;       // line index into lines[]
    int cursorCol = 0;    // display column within line (char visual)
    bool markdown = false;
    ReaderVisual visual = ReaderVisual::None;
    int selAnchor = 0;    // line
    int selAnchorCol = 0;
    // Search (/ n N)
    bool wrap = true;
    bool showLineNumbers = false;
    int markdownBackend = 0;  // 0 legacy · 1 md4c · 2 plain (set at open)
    int parsedBackend = -1;
    bool parsedWrap = true;
    std::vector<std::vector<MdSpan>> lineSpans;  // parallel to lines (empty = plain)
    bool searchMode = false;
    std::string searchQuery;
    std::string lastSearch;
    int searchHit = -1;
    // Cached wrap for current width.
    int wrapW = -1;
    std::vector<std::string> lines;
    std::vector<uint8_t> lineKind;  // 0 normal, 1 header, 2 code, 3 bullet, 4 dim
    std::vector<int> lineSource;    // the body line each display line is part of
    // What is being read, when it isn't prose.
    bool plain = false;             // never markdown
    std::string path;               // the file on show
    bool diff = false;              // color added and removed lines
    int markFrom = 0, markTo = 0;   // body lines (from 1) to point out
    std::vector<std::string> source;  // body lines, for links
    cards::Lines links;
    std::function<bool(BlockReaderState&)> refresh;  // new body while it is open
    bool follow = false;            // stay at the end as it grows
    bool quiet = false;             // a preview: no cursor
    std::shared_ptr<BlockReaderState> back;  // what Esc returns to
    inkcell::Rect body_rect{};      // written by draw, read by clicks
};

inline void readerEnsureCursorVisible(BlockReaderState& r, int viewH);  // fwd

inline bool readerLineHas(const std::string& line, const std::string& q) {
    if (q.empty()) return false;
    // case-insensitive substring
    auto lower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    return lower(line).find(lower(q)) != std::string::npos;
}

// dir +1 forward, -1 backward. Returns true if landed on a hit.
inline bool readerSearchStep(BlockReaderState& r, int dir, int viewH) {
    if (r.lines.empty()) return false;
    const std::string& q = r.lastSearch.empty() ? r.searchQuery : r.lastSearch;
    if (q.empty()) return false;
    const int n = static_cast<int>(r.lines.size());
    int start = r.cursor;
    for (int step = 1; step <= n; ++step) {
        int i = (start + dir * step) % n;
        if (i < 0) i += n;
        if (readerLineHas(r.lines[static_cast<size_t>(i)], q)) {
            r.cursor = i;
            r.cursorCol = 0;
            r.searchHit = i;
            readerEnsureCursorVisible(r, viewH);
            return true;
        }
    }
    return false;
}

inline bool looksLikeMarkdown(const std::string& body) {
    if (body.size() < 8) return false;
    int hits = 0;
    if (body.find("\n#") != std::string::npos || body.rfind("# ", 0) == 0) ++hits;
    if (body.find("```") != std::string::npos) ++hits;
    if (body.find("**") != std::string::npos) ++hits;
    if (body.find("\n- ") != std::string::npos || body.find("\n* ") != std::string::npos) ++hits;
    if (body.find("`") != std::string::npos) ++hits;
    if (body.find("\n> ") != std::string::npos) ++hits;
    return hits >= 2;
}

inline void openBlockReader(BlockReaderState& r, std::string title, std::string body,
                            int backend = 0) {
    r = BlockReaderState{};
    r.open = true;
    r.title = std::move(title);
    r.body = std::move(body);
    r.markdownBackend = backend;
    r.markdown = looksLikeMarkdown(r.body);
}

// Open on top of what is being read; Esc comes back to it.
inline BlockReaderState& pushBlockReader(BlockReaderState& r, std::string title, std::string body,
                                         int backend = 0) {
    std::shared_ptr<BlockReaderState> below;
    if (r.open) {
        below = std::make_shared<BlockReaderState>(std::move(r));
    }
    openBlockReader(r, std::move(title), std::move(body), backend);
    r.back = below;
    return r;
}

inline void closeBlockReader(BlockReaderState& r) { r = BlockReaderState{}; }

inline void popBlockReader(BlockReaderState& r) {
    auto below = r.back;
    if (below) r = std::move(*below);
    else r = BlockReaderState{};
}

// Put the cursor on a body line (from 1), a few lines of context above it.
inline void readerGoTo(BlockReaderState& r, int line) {
    r.markFrom = line;
    if (r.markTo < line) r.markTo = line;
    r.wrapW = -1;  // the jump happens once the lines are laid out
    r.cursor = -line;
}

inline cards::Target readerTarget(const BlockReaderState& r) {
    if (r.cursor < 0 || r.cursor >= static_cast<int>(r.lineSource.size()) || r.markdown) return {};
    const auto line = static_cast<size_t>(r.lineSource[static_cast<size_t>(r.cursor)]);
    const int n = r.diff && line < r.source.size() ? cards::numbered(r.source[line], "+-") : 0;
    if (n && !r.path.empty()) {
        cards::Target t;
        t.kind = cards::Target::File;
        t.place = {r.path, n, n};
        return t;
    }
    return cards::targetOf(r.source, line, r.links);
}

inline void rebuildBlockReaderLines(BlockReaderState& r, int width) {
    width = std::max(20, width);
    if (!r.wrap) width = 100000;
    if (r.wrapW == width && r.parsedBackend == r.markdownBackend &&
        r.parsedWrap == r.wrap && !r.lines.empty())
        return;
    r.parsedBackend = r.markdownBackend;
    r.parsedWrap = r.wrap;
    r.lineSpans.clear();
    r.lineSource.clear();
    r.source.clear();
    for (size_t at = 0; at <= r.body.size();) {
        const size_t end = std::min(r.body.size(), r.body.find('\n', at));
        r.source.push_back(r.body.substr(at, end - at));
        at = end + 1;
    }
    if (r.source.size() > 1 && r.source.back().empty()) r.source.pop_back();
    if (r.plain) r.markdown = false;
    const int jump = r.cursor < 0 ? -r.cursor : 0;
    if (jump) r.cursor = 0;
    auto land = [&] {
        for (size_t i = 0; jump && i < r.lineSource.size(); ++i)
            if (r.lineSource[i] + 1 >= jump) {
                r.cursor = static_cast<int>(i);
                r.scroll = std::max(0, r.cursor - 4);
                break;
            }
        r.cursor = std::max(0, std::min(r.cursor, static_cast<int>(r.lines.size()) - 1));
    };
    if (r.markdownBackend != 0 && !r.plain) {
        // Span backend (Md4c/Plain): wrap span glyphs, preserving styles.
        const auto& parsed = parseMarkdownCached(
            r.body, r.markdownBackend == 2 ? MarkdownBackend::Plain
                                           : MarkdownBackend::Md4c);
        struct Glyph { std::string g; uint8_t flags; int w; };
        for (const auto& ml : parsed) {
            std::vector<Glyph> glyphs;
            for (const auto& sp : ml.spans) {
                const std::string& t = sp.text;
                for (size_t i = 0; i < t.size();) {
                    unsigned char c = static_cast<unsigned char>(t[i]);
                    size_t len = 1;
                    if ((c & 0xE0) == 0xC0) len = 2;
                    else if ((c & 0xF0) == 0xE0) len = 3;
                    else if ((c & 0xF8) == 0xF0) len = 4;
                    if (i + len > t.size()) len = 1;
                    std::string g = t.substr(i, len);
                    int gw = inkcell::text::display_width(g);
                    if (gw <= 0) gw = (g == " " ? 1 : 0);
                    glyphs.push_back({g, sp.flags, gw});
                    i += len;
                }
            }
            std::string cur;
            std::vector<MdSpan> curSpans;
            int used = 0;
            auto flushGlyphs = [&]() {
                r.lines.push_back(cur);
                r.lineKind.push_back(ml.kind);
                r.lineSpans.push_back(curSpans);
                cur.clear();
                curSpans.clear();
                used = 0;
            };
            if (glyphs.empty()) {
                r.lines.push_back("");
                r.lineKind.push_back(ml.kind);
                r.lineSpans.push_back({});
                continue;
            }
            for (size_t gi = 0; gi < glyphs.size(); ++gi) {
                const auto& gl = glyphs[gi];
                // A word that would cross the edge moves down whole.
                if (gi > 0 && gl.g != " " && glyphs[gi - 1].g == " " && !cur.empty()) {
                    int word = 0;
                    for (size_t k = gi; k < glyphs.size() && glyphs[k].g != " "; ++k) word += glyphs[k].w;
                    if (used + word > width && word <= width) flushGlyphs();
                }
                if (gl.w > 0 && used + gl.w > width && !cur.empty()) flushGlyphs();
                if (!curSpans.empty() && curSpans.back().flags == gl.flags)
                    curSpans.back().text += gl.g;
                else
                    curSpans.push_back({gl.g, gl.flags});
                cur += gl.g;
                used += gl.w;
            }
            if (!cur.empty() || glyphs.empty()) flushGlyphs();
        }
        if (r.lines.empty()) {
            r.lines.push_back("(empty)");
            r.lineKind.push_back(4);
            r.lineSpans.push_back({});
        }
        r.wrapW = width;
        r.lineSource.assign(r.lines.size(), 0);
        for (size_t i = 0; i < r.lines.size(); ++i) r.lineSource[i] = static_cast<int>(i);
        land();
        return;
    }
    r.wrapW = width;
    r.lines.clear();
    r.lineKind.clear();
    r.lineSpans.clear();

    bool inFence = false;
    size_t start = 0;
    const std::string& body = r.body;
    int sourceLine = -1;
    auto pushWrapped = [&](const std::string& tabbed, uint8_t kind) {
        ++sourceLine;
        // A tab is no column wide to the surface; give it its four.
        std::string raw;
        for (char c : tabbed) {
            if (c == '\t') raw.append(4, ' ');
            else if (c != '\r') raw += c;
        }
        struct Fill {  // whatever this pushes came from this body line
            BlockReaderState& r;
            int line;
            ~Fill() { r.lineSource.resize(r.lines.size(), line); }
        } fill{r, sourceLine};
        if (raw.empty()) {
            r.lines.push_back("");
            r.lineKind.push_back(kind);
            return;
        }
        std::string cur;
        int used = 0;
        auto flush = [&] {
            r.lines.push_back(cur);
            r.lineKind.push_back(kind);
            if (kind == 3) kind = 0;  // only the first line of an item has the marker
            cur.clear();
            used = 0;
        };
        for (size_t i = 0; i < raw.size();) {
            // A word that would cross the edge moves down whole; code stays put.
            if (kind != 2 && i > 0 && raw[i] != ' ' && raw[i - 1] == ' ' && !cur.empty()) {
                const int word = inkcell::text::display_width(raw.substr(i, std::min(raw.find(' ', i), raw.size()) - i));
                if (used + word > width && word <= width) flush();
            }
            size_t len = 1;
            unsigned char c = static_cast<unsigned char>(raw[i]);
            if ((c & 0x80) == 0) len = 1;
            else if ((c & 0xE0) == 0xC0) len = 2;
            else if ((c & 0xF0) == 0xE0) len = 3;
            else if ((c & 0xF8) == 0xF0) len = 4;
            if (i + len > raw.size()) len = 1;
            std::string g = raw.substr(i, len);
            int gw = inkcell::text::display_width(g);
            if (gw <= 0) gw = (g == " " ? 1 : 0);
            if (gw == 0) {
                // zero-width: keep on current line, don't advance columns
                cur += g;
                i += len;
                continue;
            }
            if (used + gw > width && !cur.empty()) flush();
            cur += g;
            used += gw;
            i += len;
        }
        if (!cur.empty() || raw.empty()) {
            r.lines.push_back(cur);
            r.lineKind.push_back(kind);
        }
    };

    while (start <= body.size()) {
        size_t end = body.find('\n', start);
        if (end == std::string::npos) end = body.size();
        std::string line = body.substr(start, end - start);
        if (!r.markdown) {
            pushWrapped(line, 0);
        } else if (line.rfind("```", 0) == 0) {
            inFence = !inFence;
            pushWrapped(line, 2);
        } else if (inFence) {
            pushWrapped(line, 2);
        } else if (line.rfind("### ", 0) == 0 || line.rfind("## ", 0) == 0 ||
                   line.rfind("# ", 0) == 0) {
            pushWrapped(line, 1);
        } else if (line.rfind("- ", 0) == 0 || line.rfind("* ", 0) == 0 ||
                   (line.size() > 2 && std::isdigit(static_cast<unsigned char>(line[0])) &&
                    line.find(". ") != std::string::npos && line.find(". ") < 4)) {
            pushWrapped(line, 3);
        } else if (line.rfind("> ", 0) == 0) {
            pushWrapped(line, 4);
        } else {
            pushWrapped(line, 0);
        }
        if (end == body.size()) break;
        start = end + 1;
        if (start == body.size()) break;  // the last line's own newline
    }
    if (r.lines.empty() || (r.lines.size() == 1 && r.lines[0].empty())) {
        r.lines = {"(empty)"};
        r.lineKind = {4};
        r.lineSource = {0};
    }
    land();
}

inline void readerEnsureCursorVisible(BlockReaderState& r, int viewH) {
    viewH = std::max(1, viewH);
    if (r.cursor < r.scroll) r.scroll = r.cursor;
    if (r.cursor >= r.scroll + viewH) r.scroll = r.cursor - viewH + 1;
    int maxOff = std::max(0, static_cast<int>(r.lines.size()) - viewH);
    r.scroll = std::max(0, std::min(maxOff, r.scroll));
}

inline void moveReaderCursor(BlockReaderState& r, int dLine, int dCol, int viewH) {
    if (!r.open || r.lines.empty()) return;
    r.cursor = std::max(0, std::min(static_cast<int>(r.lines.size()) - 1, r.cursor + dLine));
    const std::string& line = r.lines[static_cast<size_t>(r.cursor)];
    int maxCol = std::max(0, inkcell::text::display_width(line));
    r.cursorCol = std::max(0, std::min(maxCol, r.cursorCol + dCol));
    // When moving lines, clamp col to new line length.
    if (dLine != 0) r.cursorCol = std::min(r.cursorCol, maxCol);
    readerEnsureCursorVisible(r, viewH);
}

// Byte offset of the glyph that occupies display column `col` on `line`.
// Returns line.size() if col is past the end.
inline size_t readerByteAtCol(const std::string& line, int col) {
    if (col <= 0) return 0;
    int used = 0;
    size_t i = 0;
    while (i < line.size()) {
        size_t len = 1;
        unsigned char c = static_cast<unsigned char>(line[i]);
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > line.size()) len = 1;
        int gw = inkcell::text::display_width(line.substr(i, len));
        if (gw <= 0) gw = (len == 1 && line[i] == ' ') ? 1 : 0;
        if (gw == 0) {
            i += len;
            continue;
        }
        if (used + gw > col) return i;
        used += gw;
        i += len;
        if (used >= col) return i;
    }
    return line.size();
}

inline int readerColAtByte(const std::string& line, size_t byte) {
    int used = 0;
    size_t i = 0;
    while (i < line.size() && i < byte) {
        size_t len = 1;
        unsigned char c = static_cast<unsigned char>(line[i]);
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > line.size()) len = 1;
        int gw = inkcell::text::display_width(line.substr(i, len));
        if (gw <= 0) gw = (len == 1 && line[i] == ' ') ? 1 : 0;
        used += std::max(0, gw);
        i += len;
    }
    return used;
}

inline bool readerIsWordChar(unsigned char c) {
    return std::isalnum(c) || c == '_' || c > 127;
}

// Vim-ish w: forward to start of next word (crosses lines).
inline void readerWordForward(BlockReaderState& r, int viewH) {
    if (!r.open || r.lines.empty()) return;
    const std::string& line = r.lines[static_cast<size_t>(r.cursor)];
    size_t i = readerByteAtCol(line, r.cursorCol);
    auto advanceFrom = [&](int lineIdx, size_t bi) -> bool {
        const std::string& ln = r.lines[static_cast<size_t>(lineIdx)];
        // Skip current word chars.
        while (bi < ln.size() && readerIsWordChar(static_cast<unsigned char>(ln[bi]))) {
            size_t len = 1;
            unsigned char c = static_cast<unsigned char>(ln[bi]);
            if ((c & 0xE0) == 0xC0) len = 2;
            else if ((c & 0xF0) == 0xE0) len = 3;
            else if ((c & 0xF8) == 0xF0) len = 4;
            bi += len;
        }
        // Skip non-word (spaces/punct).
        while (bi < ln.size() && !readerIsWordChar(static_cast<unsigned char>(ln[bi]))) {
            size_t len = 1;
            unsigned char c = static_cast<unsigned char>(ln[bi]);
            if ((c & 0xE0) == 0xC0) len = 2;
            else if ((c & 0xF0) == 0xE0) len = 3;
            else if ((c & 0xF8) == 0xF0) len = 4;
            bi += len;
        }
        if (bi < ln.size()) {
            r.cursor = lineIdx;
            r.cursorCol = readerColAtByte(ln, bi);
            return true;
        }
        return false;
    };
    if (!advanceFrom(r.cursor, i)) {
        // Next lines: first word start.
        for (int li = r.cursor + 1; li < static_cast<int>(r.lines.size()); ++li) {
            const std::string& ln = r.lines[static_cast<size_t>(li)];
            size_t bi = 0;
            while (bi < ln.size() && !readerIsWordChar(static_cast<unsigned char>(ln[bi]))) {
                size_t len = 1;
                unsigned char c = static_cast<unsigned char>(ln[bi]);
                if ((c & 0xE0) == 0xC0) len = 2;
                else if ((c & 0xF0) == 0xE0) len = 3;
                else if ((c & 0xF8) == 0xF0) len = 4;
                bi += len;
            }
            if (bi < ln.size() || ln.empty()) {
                r.cursor = li;
                r.cursorCol = readerColAtByte(ln, bi);
                break;
            }
        }
    }
    readerEnsureCursorVisible(r, viewH);
}

// Vim-ish b: back to start of word.
inline void readerWordBack(BlockReaderState& r, int viewH) {
    if (!r.open || r.lines.empty()) return;
    auto goLineEnd = [&](int li) {
        const std::string& ln = r.lines[static_cast<size_t>(li)];
        r.cursor = li;
        r.cursorCol = std::max(0, inkcell::text::display_width(ln));
    };
    const std::string& line = r.lines[static_cast<size_t>(r.cursor)];
    size_t i = readerByteAtCol(line, r.cursorCol);
    if (i == 0) {
        if (r.cursor > 0) {
            goLineEnd(r.cursor - 1);
            // fall through to find word start on previous line from end
        } else {
            r.cursorCol = 0;
            readerEnsureCursorVisible(r, viewH);
            return;
        }
    }
    {
        const std::string& ln = r.lines[static_cast<size_t>(r.cursor)];
        size_t bi = readerByteAtCol(ln, r.cursorCol);
        if (bi > 0) --bi;
        // Skip non-word backward.
        while (bi > 0 && !readerIsWordChar(static_cast<unsigned char>(ln[bi]))) --bi;
        // Skip word chars backward to start.
        while (bi > 0 && readerIsWordChar(static_cast<unsigned char>(ln[bi - 1]))) --bi;
        r.cursorCol = readerColAtByte(ln, bi);
    }
    readerEnsureCursorVisible(r, viewH);
}

// Vim-ish e: end of word.
inline void readerWordEnd(BlockReaderState& r, int viewH) {
    if (!r.open || r.lines.empty()) return;
    const std::string& line = r.lines[static_cast<size_t>(r.cursor)];
    size_t i = readerByteAtCol(line, r.cursorCol);
    // If on a word char, move past it first when already mid-word at end?
    // Standard e: if not on word, skip non-word then go to end of next word.
    auto endOfWordFrom = [&](int lineIdx, size_t bi) -> bool {
        const std::string& ln = r.lines[static_cast<size_t>(lineIdx)];
        if (bi < ln.size() && readerIsWordChar(static_cast<unsigned char>(ln[bi]))) {
            // advance to last char of this word
            while (bi + 1 < ln.size() &&
                   readerIsWordChar(static_cast<unsigned char>(ln[bi + 1])))
                ++bi;
            r.cursor = lineIdx;
            r.cursorCol = readerColAtByte(ln, bi);
            return true;
        }
        // skip non-word
        while (bi < ln.size() && !readerIsWordChar(static_cast<unsigned char>(ln[bi]))) {
            size_t len = 1;
            unsigned char c = static_cast<unsigned char>(ln[bi]);
            if ((c & 0xE0) == 0xC0) len = 2;
            else if ((c & 0xF0) == 0xE0) len = 3;
            else if ((c & 0xF8) == 0xF0) len = 4;
            bi += len;
        }
        if (bi >= ln.size()) return false;
        while (bi + 1 < ln.size() && readerIsWordChar(static_cast<unsigned char>(ln[bi + 1])))
            ++bi;
        r.cursor = lineIdx;
        r.cursorCol = readerColAtByte(ln, bi);
        return true;
    };
    // If already at end of a word, step one forward first (vim e behavior).
    if (i < line.size() && readerIsWordChar(static_cast<unsigned char>(line[i]))) {
        bool atEnd = (i + 1 >= line.size()) ||
                     !readerIsWordChar(static_cast<unsigned char>(line[i + 1]));
        if (atEnd) {
            size_t len = 1;
            unsigned char c = static_cast<unsigned char>(line[i]);
            if ((c & 0xE0) == 0xC0) len = 2;
            else if ((c & 0xF0) == 0xE0) len = 3;
            else if ((c & 0xF8) == 0xF0) len = 4;
            i += len;
        }
    }
    if (!endOfWordFrom(r.cursor, i)) {
        for (int li = r.cursor + 1; li < static_cast<int>(r.lines.size()); ++li) {
            if (endOfWordFrom(li, 0)) break;
        }
    }
    readerEnsureCursorVisible(r, viewH);
}

inline void scrollBlockReader(BlockReaderState& r, int delta, int viewH) {
    // Prefer cursor motion (scroll follows). Keep for PgUp bulk jumps.
    moveReaderCursor(r, delta, 0, viewH);
}

inline bool readerLineSelected(const BlockReaderState& r, int lineIdx) {
    if (r.visual == ReaderVisual::None) return false;
    int a = std::min(r.selAnchor, r.cursor);
    int b = std::max(r.selAnchor, r.cursor);
    return lineIdx >= a && lineIdx <= b;
}

inline std::string readerYankText(const BlockReaderState& r) {
    if (r.lines.empty()) return r.body;
    if (r.visual == ReaderVisual::None) {
        // Current line.
        return r.lines[static_cast<size_t>(std::max(0, r.cursor))];
    }
    int a = std::min(r.selAnchor, r.cursor);
    int b = std::max(r.selAnchor, r.cursor);
    if (r.visual == ReaderVisual::Line) {
        std::string out;
        for (int i = a; i <= b && i < static_cast<int>(r.lines.size()); ++i) {
            if (!out.empty()) out += '\n';
            out += r.lines[static_cast<size_t>(i)];
        }
        return out;
    }
    // Char visual: column-precise — first line from anchor col, last line
    // to cursor col, middle lines whole.
    std::string out;
    for (int i = a; i <= b && i < static_cast<int>(r.lines.size()); ++i) {
        const std::string& ln = r.lines[static_cast<size_t>(i)];
        if (!out.empty()) out += '\n';
        if (a == b) {
            size_t b0 = readerByteAtCol(ln, std::min(r.selAnchorCol, r.cursorCol));
            size_t b1 = readerByteAtCol(ln, std::max(r.selAnchorCol, r.cursorCol));
            out += ln.substr(b0, b1 - b0);
        } else if (i == a) {
            out += ln.substr(readerByteAtCol(ln, r.selAnchorCol));
        } else if (i == b) {
            out += ln.substr(0, readerByteAtCol(ln, r.cursorCol));
        } else {
            out += ln;
        }
    }
    return out;
}

inline void drawBlockReader(inkcell::Surface& surface, inkcell::Rect page,
                            BlockReaderState& r) {
    if (!r.open || page.w < 10 || page.h < 6) return;

    surface.fill(page, " ", theme::panel_bg());

    inkcell::Rect frame{page.x + 1, page.y, std::max(8, page.w - 2), page.h};
    surface.fill(frame, " ", theme::panel_2());

    auto titleSt = theme::bright();
    titleSt.bold = true;
    titleSt.bg = theme::panel_3().bg;
    surface.fill({frame.x, frame.y, frame.w, 1}, " ", theme::panel_3());
    std::string modeTag;
    if (r.searchMode) modeTag = "  ·  /" + r.searchQuery + "█";
    else if (!r.lastSearch.empty() && r.searchHit >= 0) modeTag = "  ·  n:" + r.lastSearch;
    else if (r.visual == ReaderVisual::Char) modeTag = "  ·  VISUAL";
    else if (r.visual == ReaderVisual::Line) modeTag = "  ·  V-LINE";
    std::string head = "▌ " + (r.title.empty() ? std::string("block") : r.title) + modeTag;

    inkcell::Rect body{frame.x + 1, frame.y + 1, std::max(1, frame.w - 2),
                       std::max(1, frame.h - 1)};
    if (r.refresh) {
        const bool atEnd = r.follow || r.cursor >= static_cast<int>(r.lines.size()) - 1;
        if (r.refresh(r)) {
            r.wrapW = -1;
            if (atEnd && r.visual == ReaderVisual::None) r.cursor = 1 << 30;
        }
    }
    const int digits = static_cast<int>(std::to_string(std::max<size_t>(1, r.source.size())).size());
    const int gutterW = r.showLineNumbers ? std::max(3, digits) + 3 : 1;
    rebuildBlockReaderLines(r, body.w - gutterW - 1);
    readerEnsureCursorVisible(r, body.h);
    r.body_rect = body;

    // Title, and where Enter would go from this line.
    {
        const auto to = readerTarget(r);
        std::string right = to.kind == cards::Target::File ? "→ " + to.place.text()
                            : to.kind != cards::Target::None ? "→ " + to.name
                            : std::to_string(r.cursor + 1) + "/" + std::to_string(r.lines.size());
        if (r.quiet) right.clear();
        right = inkcell::text::truncate(right, std::max(0, frame.w / 2));
        const int rw = inkcell::text::display_width(right);
        surface.text({frame.x, frame.y}, inkcell::text::truncate(head, std::max(1, frame.w - rw - 3)), titleSt);
        surface.text({frame.right() - rw - 1, frame.y}, right,
                     (to.kind == cards::Target::None ? theme::dim() : theme::cyan()).with_bg(theme::panel_3().bg));
    }

    int visible = std::min(body.h, static_cast<int>(r.lines.size()) - r.scroll);
    for (int y = 0; y < visible; ++y) {
        int lineIdx = r.scroll + y;
        size_t idx = static_cast<size_t>(lineIdx);
        uint8_t kind = idx < r.lineKind.size() ? r.lineKind[idx] : 0;
        const bool onCursor = (lineIdx == r.cursor) && !r.quiet;
        const bool inSel = readerLineSelected(r, lineIdx);

        inkcell::Style st = theme::text();
        st.bg = theme::panel_2().bg;
        if (kind == 1) {
            st = theme::bright();
            st.bg = theme::panel_2().bg;
            st.bold = true;
        } else if (kind == 2) {
            st = theme::dim();
            st.bg = theme::panel_bg().bg;
        } else if (kind == 3) {
            st = theme::text();  // list item: only its marker is coloured, below
            st.bg = theme::panel_2().bg;
        } else if (kind == 4) {
            st = theme::italic_dim();
            st.bg = theme::panel_2().bg;
        }

        const int src = idx < r.lineSource.size() ? r.lineSource[idx] : lineIdx;
        const std::string& whole = src < static_cast<int>(r.source.size()) ? r.source[static_cast<size_t>(src)] : r.lines[idx];
        if (r.diff) {
            const char mark = cards::numbered(whole, "+") ? '+' : cards::numbered(whole, "-") ? '-'
                              : whole.rfind("+++", 0) == 0 || whole.rfind("---", 0) == 0 || whole.empty() ? ' ' : whole[0];
            if (mark == '+' || mark == '-') {
                st.fg = (mark == '+' ? theme::green() : theme::red()).fg;
                st.bg = theme::color(mark == '+' ? inkcell::Color::rgb(24, 44, 32) : inkcell::Color::rgb(52, 28, 30),
                                     mark == '+' ? inkcell::Color::rgb(8, 48, 30) : inkcell::Color::rgb(58, 16, 28));
            } else if (whole.rfind("***", 0) == 0 || whole.rfind("@@", 0) == 0) {
                st = theme::cyan().with_bg(st.bg);
            }
        } else if (r.markFrom && src + 1 >= r.markFrom && src + 1 <= r.markTo) {
            st.bg = theme::panel_3().bg;
        }

        if (inSel) {
            st.bg = theme::color(inkcell::Color::rgb(50, 58, 72), inkcell::Color::rgb(20, 55, 48));
            st.bold = onCursor || kind == 1;
        } else if (onCursor) {
            st.bg = theme::color(inkcell::Color::rgb(40, 46, 56), inkcell::Color::rgb(16, 40, 36));
            st.bold = true;
        }

        surface.fill({body.x, body.y + y, body.w, 1}, " ", st);
        // Cursor gutter
        if (onCursor) {
            auto rail = theme::selected_style();
            rail.bg = st.bg;
            surface.text({body.x, body.y + y}, "▌", rail);
        } else if (inSel) {
            surface.text({body.x, body.y + y}, "│", theme::dim().with_bg(st.bg));
        } else {
            surface.text({body.x, body.y + y}, " ", st);
        }
        if (r.showLineNumbers) {
            // The file's own numbers: a folded line has one.
            const bool first = idx == 0 || idx >= r.lineSource.size() || r.lineSource[idx - 1] != src;
            const std::string n = first ? std::to_string(src + 1) : "";
            surface.text({body.x + gutterW - 2 - static_cast<int>(n.size()), body.y + y}, n,
                         theme::dim().with_bg(st.bg));
        }
        if (idx < r.lineSpans.size() && !r.lineSpans[idx].empty()) {
            int cx = body.x + gutterW;
            for (const auto& sp : r.lineSpans[idx]) {
                auto sst = st;
                if (sp.flags & MdBold) sst.bold = true;
                if (sp.flags & MdItalic) sst.italic = true;
                if (sp.flags & MdCode) sst.fg = theme::cyan().fg;
                if (sp.flags & MdLink) { sst.fg = theme::cyan().fg; sst.italic = true; }
                if (sp.flags & MdStrike) sst.dim = true;
                int avail = std::max(0, body.x + body.w - cx);
                if (avail <= 0) break;
                surface.text({cx, body.y + y},
                             inkcell::text::truncate(sp.text, avail), sst);
                cx += static_cast<int>(inkcell::text::display_width(sp.text));
                if (cx >= body.x + body.w) break;
            }
        } else {
            surface.text({body.x + gutterW, body.y + y},
                         inkcell::text::fit_left(r.lines[idx], std::max(1, body.w - gutterW)), st);
            if (kind == 3) {
                const std::string& ln = r.lines[idx];
                const size_t at = ln.find_first_not_of(' ');
                const size_t end = at == std::string::npos ? at : ln.find(' ', at);
                if (end != std::string::npos && end - at <= 4)
                    surface.text({body.x + gutterW + static_cast<int>(at), body.y + y}, ln.substr(at, end - at),
                                 theme::cyan().with_bg(st.bg));
            }
        }

        // Char-visual: underline-ish caret mark via inverse block at cursor col
        if (onCursor && r.visual != ReaderVisual::Line) {
            int col = std::min(r.cursorCol, std::max(0, body.w - 2));
            auto caret = theme::bright();
            caret.bg = theme::color(inkcell::Color::rgb(90, 100, 120), inkcell::Color::rgb(40, 120, 90));
            caret.bold = true;
            // Paint a one-cell caret under the cursor column on this line.
            const std::string& ln = r.lines[idx];
            // Find byte offset at display col (approx: walk glyphs).
            int used = 0;
            size_t bi = 0;
            std::string g = " ";
            if (col == 0 && !ln.empty()) {
                size_t flen = 1;
                unsigned char fc = static_cast<unsigned char>(ln[0]);
                if ((fc & 0xE0) == 0xC0) flen = 2;
                else if ((fc & 0xF0) == 0xE0) flen = 3;
                else if ((fc & 0xF8) == 0xF0) flen = 4;
                if (flen > ln.size()) flen = 1;
                g = ln.substr(0, flen);
            }
            while (bi < ln.size() && used < col) {
                size_t len = 1;
                unsigned char c = static_cast<unsigned char>(ln[bi]);
                if ((c & 0xE0) == 0xC0) len = 2;
                else if ((c & 0xF0) == 0xE0) len = 3;
                else if ((c & 0xF8) == 0xF0) len = 4;
                if (bi + len > ln.size()) len = 1;
                g = ln.substr(bi, len);
                int gw = std::max(1, inkcell::text::display_width(g));
                used += gw;
                bi += len;
            }
            if (bi >= ln.size()) g = " ";
            surface.text({body.x + gutterW + col, body.y + y}, g, caret);
        }
    }

    if (static_cast<int>(r.lines.size()) > body.h && body.w > 2) {
        int total = static_cast<int>(r.lines.size());
        int thumb = std::max(1, body.h * body.h / total);
        int maxOff = std::max(1, total - body.h);
        int thumbY = (r.scroll * std::max(1, body.h - thumb)) / maxOff;
        for (int y = 0; y < body.h; ++y) {
            surface.put({frame.right() - 1, body.y + y},
                        (y >= thumbY && y < thumbY + thumb) ? "│" : "┆", theme::dim());
        }
    }
}

}  // namespace leviathan::ui::chat
