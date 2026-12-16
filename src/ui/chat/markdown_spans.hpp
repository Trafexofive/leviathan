#pragma once
// Markdown span model — one parsed representation shared by the block
// reader and the Alt inspector, with swappable backends:
//
//   Legacy — the original heuristic line classifier (fence/heading/list/
//            quote by prefix), preserved verbatim behind the setting.
//   Md4c   — system libmd4c SAX parse (GFM tables/strikethrough/autolinks)
//            mapped to styled spans. Built once per body, cached.
//   Plain  — raw lines, no styling (fast path / debugging).
//
// Transcript rows still paint plain wrapped text in this tranche; the
// Md4c backend normalizes Response bodies (markers stripped, tables
// joined) at projection time. Span painting lands in reader/inspector.

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <md4c.h>

namespace cortex::mk3::ui::chat {

enum class MarkdownBackend : uint8_t { Legacy = 0, Md4c = 1, Plain = 2 };

inline const char* markdownBackendName(MarkdownBackend b) {
    switch (b) {
        case MarkdownBackend::Md4c: return "md4c";
        case MarkdownBackend::Plain: return "plain";
        default: return "legacy";
    }
}

inline MarkdownBackend markdownBackendFromName(const std::string& s) {
    if (s == "md4c") return MarkdownBackend::Md4c;
    if (s == "plain") return MarkdownBackend::Plain;
    return MarkdownBackend::Legacy;
}

// Span flags (bitmask).
inline constexpr uint8_t MdBold = 1;
inline constexpr uint8_t MdItalic = 2;
inline constexpr uint8_t MdCode = 4;
inline constexpr uint8_t MdLink = 8;
inline constexpr uint8_t MdStrike = 16;

struct MdSpan {
    std::string text;
    uint8_t flags = 0;
};

// One logical (unwrapped) markdown line. kind mirrors the reader's
// lineKind: 0 normal · 1 heading · 2 code · 3 bullet · 4 quote/dim.
struct MdLine {
    std::string text;
    uint8_t kind = 0;
    std::vector<MdSpan> spans;
};

namespace detail {

inline std::vector<std::string> splitLines(const std::string& body) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= body.size()) {
        size_t end = body.find('\n', start);
        if (end == std::string::npos) end = body.size();
        out.push_back(body.substr(start, end - start));
        if (end == body.size()) break;
        start = end + 1;
    }
    return out;
}

inline void appendSpan(MdLine& line, const std::string& text, uint8_t flags) {
    if (text.empty()) return;
    line.text += text;
    if (!line.spans.empty() && line.spans.back().flags == flags)
        line.spans.back().text += text;
    else
        line.spans.push_back({text, flags});
}

struct Md4cBuilder {
    std::vector<MdLine> lines;
    MdLine cur;
    bool curActive = false;
    uint8_t curKind = 0;
    std::vector<uint8_t> spanStack;
    int quoteDepth = 0;
    int listDepth = 0;
    std::vector<int> listCounters;
    std::vector<bool> listOrdered;
    bool inCode = false;
    bool inTable = false;
    std::vector<std::string> rowCells;
    std::string cellBuf;

    uint8_t curFlags() const {
        uint8_t f = 0;
        for (auto b : spanStack) f |= b;
        return f;
    }
    void startLine(uint8_t kind) {
        if (curActive) flushLine();
        cur = MdLine{};
        cur.kind = kind;
        curKind = kind;
        curActive = true;
    }
    void flushLine() {
        if (!curActive) return;
        if (quoteDepth > 0 && cur.kind == 0) {
            cur.text = "> " + cur.text;
            if (cur.spans.empty())
                cur.spans.push_back({"> ", 0});
            else
                cur.spans[0].text = "> " + cur.spans[0].text;
        }
        lines.push_back(std::move(cur));
        cur = MdLine{};
        curActive = false;
    }
    void blankLine() {
        flushLine();
        MdLine e;
        e.kind = 0;
        lines.push_back(std::move(e));
    }
    void appendText(const std::string& text, uint8_t flags) {
        if (!curActive) startLine(inCode ? 2 : 0);
        appendSpan(cur, text, flags);
    }
    void appendCodeText(const std::string& text) {
        // Verbatim: split on '\n', one MdLine per physical line.
        size_t start = 0;
        bool first = true;
        while (start <= text.size()) {
            size_t end = text.find('\n', start);
            if (end == std::string::npos) end = text.size();
            std::string piece = text.substr(start, end - start);
            if (first && curActive) {
                appendSpan(cur, piece, MdCode);
            } else {
                flushLine();
                startLine(2);
                appendSpan(cur, piece, MdCode);
            }
            first = false;
            if (end == text.size()) break;
            start = end + 1;
        }
    }
};

inline int mdEnterBlock(MD_BLOCKTYPE type, void* detail, void* userdata) {
    auto& b = *static_cast<Md4cBuilder*>(userdata);
    switch (type) {
        case MD_BLOCK_H: {
            b.startLine(1);
            auto* d = static_cast<MD_BLOCK_H_DETAIL*>(detail);
            int lvl = d ? std::max(1, std::min(6, static_cast<int>(d->level))) : 1;
            b.appendText(std::string(static_cast<size_t>(lvl), '#') + " ", 0);
            break;
        }
        case MD_BLOCK_P:
            b.startLine(b.quoteDepth > 0 ? 4 : 0);
            break;
        case MD_BLOCK_QUOTE:
            ++b.quoteDepth;
            break;
        case MD_BLOCK_UL:
            ++b.listDepth;
            b.listCounters.push_back(1);
            b.listOrdered.push_back(false);
            break;
        case MD_BLOCK_OL: {
            ++b.listDepth;
            auto* d = static_cast<MD_BLOCK_OL_DETAIL*>(detail);
            b.listCounters.push_back(d ? static_cast<int>(d->start) : 1);
            b.listOrdered.push_back(true);
            break;
        }
        case MD_BLOCK_LI: {
            b.startLine(3);
            if (!b.listOrdered.empty() && b.listOrdered.back()) {
                int n = b.listCounters.back()++;
                b.appendText(std::to_string(n) + ". ", 0);
            } else {
                b.appendText("• ", 0);
            }
            break;
        }
        case MD_BLOCK_CODE:
            b.inCode = true;
            break;
        case MD_BLOCK_TABLE:
            b.inTable = true;
            b.rowCells.clear();
            break;
        case MD_BLOCK_TR:
            b.rowCells.clear();
            break;
        case MD_BLOCK_TH:
        case MD_BLOCK_TD:
            b.cellBuf.clear();
            break;
        case MD_BLOCK_HR:
            b.startLine(4);
            b.appendText("---", 0);
            b.flushLine();
            break;
        default:
            break;
    }
    return 0;
}

inline int mdLeaveBlock(MD_BLOCKTYPE type, void*, void* userdata) {
    auto& b = *static_cast<Md4cBuilder*>(userdata);
    switch (type) {
        case MD_BLOCK_H:
            b.flushLine();
            break;
        case MD_BLOCK_P:
            b.flushLine();
            b.blankLine();
            break;
        case MD_BLOCK_QUOTE:
            if (b.quoteDepth > 0) --b.quoteDepth;
            break;
        case MD_BLOCK_UL:
        case MD_BLOCK_OL:
            if (b.listDepth > 0) --b.listDepth;
            if (!b.listCounters.empty()) b.listCounters.pop_back();
            if (!b.listOrdered.empty()) b.listOrdered.pop_back();
            break;
        case MD_BLOCK_LI:
            b.flushLine();
            break;
        case MD_BLOCK_CODE:
            b.inCode = false;
            b.flushLine();
            b.blankLine();
            break;
        case MD_BLOCK_TABLE:
            b.inTable = false;
            break;
        case MD_BLOCK_TR: {
            if (b.rowCells.empty()) break;
            b.startLine(0);
            for (size_t i = 0; i < b.rowCells.size(); ++i) {
                if (i) b.appendText(" | ", 0);
                b.appendText(b.rowCells[i], 0);
            }
            b.flushLine();
            break;
        }
        case MD_BLOCK_TH:
        case MD_BLOCK_TD: {
            std::string cell = b.cellBuf;
            // Trim cell padding.
            size_t s = cell.find_first_not_of(" \t");
            size_t e = cell.find_last_not_of(" \t\r\n");
            cell = (s == std::string::npos) ? std::string() : cell.substr(s, e - s + 1);
            b.rowCells.push_back(std::move(cell));
            break;
        }
        default:
            break;
    }
    return 0;
}

inline uint8_t mdSpanFlag(MD_SPANTYPE type) {
    switch (type) {
        case MD_SPAN_EM: return MdItalic;
        case MD_SPAN_STRONG: return MdBold;
        case MD_SPAN_CODE: return MdCode;
        case MD_SPAN_A: return MdLink;
        case MD_SPAN_IMG: return MdLink;
        case MD_SPAN_DEL: return MdStrike;
        case MD_SPAN_U: return MdItalic;
        default: return 0;
    }
}

inline int mdEnterSpan(MD_SPANTYPE type, void*, void* userdata) {
    auto& b = *static_cast<Md4cBuilder*>(userdata);
    b.spanStack.push_back(mdSpanFlag(type));
    return 0;
}

inline int mdLeaveSpan(MD_SPANTYPE, void*, void* userdata) {
    auto& b = *static_cast<Md4cBuilder*>(userdata);
    if (!b.spanStack.empty()) b.spanStack.pop_back();
    return 0;
}

inline std::string decodeEntity(const std::string& s) {
    if (s == "&amp;") return "&";
    if (s == "&lt;") return "<";
    if (s == "&gt;") return ">";
    if (s == "&quot;") return "\"";
    if (s == "&apos;" || s == "&#39;") return "'";
    if (s == "&nbsp;") return " ";
    return s;
}

inline int mdText(MD_TEXTTYPE type, const MD_CHAR* text, MD_SIZE size,
                  void* userdata) {
    auto& b = *static_cast<Md4cBuilder*>(userdata);
    std::string data(text, text + size);
    if (b.inTable) {
        // Cell buffer collects span text (flags ignored inside cells v1).
        if (type == MD_TEXT_BR || type == MD_TEXT_SOFTBR)
            b.cellBuf += ' ';
        else
            b.cellBuf += (type == MD_TEXT_ENTITY) ? decodeEntity(data) : data;
        return 0;
    }
    if (b.inCode) {
        b.appendCodeText(data);
        return 0;
    }
    if (type == MD_TEXT_BR) {
        b.flushLine();
        b.startLine(b.curKind);
        return 0;
    }
    if (type == MD_TEXT_SOFTBR) {
        b.appendText(" ", b.curFlags());
        return 0;
    }
    if (type == MD_TEXT_ENTITY) data = decodeEntity(data);
    b.appendText(data, b.curFlags());
    return 0;
}

}  // namespace detail

inline std::vector<MdLine> parseMarkdown(const std::string& body,
                                         MarkdownBackend backend) {
    std::vector<MdLine> out;
    if (backend == MarkdownBackend::Plain) {
        for (auto& l : detail::splitLines(body)) {
            MdLine ml;
            ml.text = l;
            ml.spans.push_back({l, 0});
            out.push_back(std::move(ml));
        }
        return out;
    }
    if (backend == MarkdownBackend::Legacy) {
        bool inFence = false;
        for (auto& l : detail::splitLines(body)) {
            MdLine ml;
            ml.text = l;
            if (l.rfind("```", 0) == 0) {
                inFence = !inFence;
                ml.kind = 2;
            } else if (inFence) {
                ml.kind = 2;
            } else if (l.rfind("### ", 0) == 0 || l.rfind("## ", 0) == 0 ||
                       l.rfind("# ", 0) == 0) {
                ml.kind = 1;
            } else if (l.rfind("- ", 0) == 0 || l.rfind("* ", 0) == 0 ||
                       (l.size() > 2 && l[0] >= '0' && l[0] <= '9' &&
                        l.find(". ") != std::string::npos && l.find(". ") < 4)) {
                ml.kind = 3;
            } else if (l.rfind("> ", 0) == 0) {
                ml.kind = 4;
            }
            ml.spans.push_back({l, 0});
            out.push_back(std::move(ml));
        }
        return out;
    }
    // Md4c
    detail::Md4cBuilder b;
    MD_PARSER parser{};
    parser.abi_version = 0;
    parser.flags = MD_DIALECT_GITHUB;
    parser.enter_block = &detail::mdEnterBlock;
    parser.leave_block = &detail::mdLeaveBlock;
    parser.enter_span = &detail::mdEnterSpan;
    parser.leave_span = &detail::mdLeaveSpan;
    parser.text = &detail::mdText;
    parser.debug_log = nullptr;
    parser.syntax = nullptr;
    md_parse(body.data(), static_cast<MD_SIZE>(body.size()), &parser, &b);
    b.flushLine();
    out = std::move(b.lines);
    // Trim trailing blank lines (block separators) for display parity.
    while (!out.empty() && out.back().text.empty()) out.pop_back();
    if (out.empty()) {
        MdLine e;
        e.spans.push_back({"", 0});
        out.push_back(std::move(e));
    }
    return out;
}

// Bounded LRU-ish cache (UI thread only): body hash + backend → parsed lines.
inline const std::vector<MdLine>& parseMarkdownCached(const std::string& body,
                                                      MarkdownBackend backend) {
    static std::vector<std::pair<uint64_t, std::vector<MdLine>>> cache;
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : body) {
        h ^= c;
        h *= 1099511628211ull;
    }
    h ^= (static_cast<uint64_t>(backend) + 1) * 0x9E3779B97F4A7C15ull ^
         static_cast<uint64_t>(body.size()) << 32;
    for (size_t i = 0; i < cache.size(); ++i) {
        if (cache[i].first == h) {
            auto hit = std::move(cache[i]);
            cache.erase(cache.begin() + static_cast<long>(i));
            cache.push_back(std::move(hit));
            return cache.back().second;
        }
    }
    cache.push_back({h, parseMarkdown(body, backend)});
    if (cache.size() > 24) cache.erase(cache.begin());
    return cache.back().second;
}

}  // namespace cortex::mk3::ui::chat
