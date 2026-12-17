#pragma once
// Artifacts browser overlay (frontend backlog): browse project artifacts
// (.artifacts/*) and compaction archives (.leviathan/compact/*) without
// leaving the chat. j/k select · Enter preview · y yank path · Esc back.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "src/ui/theme/leviathan_theme.hpp"
#include "src/ui/chat/chat_view.hpp"

namespace leviathan::ui::chat {

struct ArtifactEntry {
    std::string name;
    std::string path;
    std::string kind;  // artifact | compact
    uint64_t bytes = 0;
    int64_t mtime = 0;
};

struct ArtifactBrowserState {
    bool open = false;
    bool preview = false;
    std::vector<ArtifactEntry> items;
    int cursor = 0;
    int scroll = 0;
    int previewScroll = 0;
    std::string previewText;
};

inline void scanArtifacts(ArtifactBrowserState& b) {
    namespace fs = std::filesystem;
    b.items.clear();
    std::error_code ec;
    auto addFile = [&](const fs::path& p, const std::string& kind,
                       const std::string& label) {
        const auto sz = fs::file_size(p, ec);
        if (ec) return;
        ArtifactEntry e;
        e.name = label;
        e.path = p.string();
        e.kind = kind;
        e.bytes = sz;
        const auto ft = fs::last_write_time(p, ec);
        if (!ec)
            e.mtime = std::chrono::duration_cast<std::chrono::seconds>(
                          ft.time_since_epoch())
                          .count();
        b.items.push_back(std::move(e));
    };
    for (const auto& ent : fs::directory_iterator(".artifacts", ec)) {
        if (ent.is_directory(ec)) {
            for (const char* fn : {"content.md", "content.txt", "content.json"}) {
                const fs::path p = ent.path() / fn;
                if (fs::exists(p, ec)) {
                    addFile(p, "artifact", ent.path().filename().string());
                    break;
                }
            }
        } else if (ent.is_regular_file(ec)) {
            addFile(ent.path(), "artifact", ent.path().filename().string());
        }
    }
    for (const auto& sess : fs::directory_iterator(".leviathan/compact", ec)) {
        if (!sess.is_directory(ec)) continue;
        for (const auto& f : fs::directory_iterator(sess.path(), ec)) {
            const std::string fn = f.path().filename().string();
            if (fn.rfind("t", 0) == 0 &&
                (fn.size() > 3 && fn.substr(fn.size() - 3) == ".md") || (fn.size() > 6 && fn.substr(fn.size() - 6) == ".jsonl"))
                addFile(f.path(), "compact",
                        "compact " + sess.path().filename().string() + "/" + fn);
        }
    }
    std::sort(b.items.begin(), b.items.end(),
              [](const ArtifactEntry& a, const ArtifactEntry& c) {
                  return a.mtime > c.mtime;
              });
    if (b.cursor >= (int)b.items.size()) b.cursor = 0;
}

inline void openArtifactBrowser(ArtifactBrowserState& b) {
    scanArtifacts(b);
    b.open = true;
    b.preview = false;
    b.cursor = 0;
    b.scroll = 0;
    b.previewScroll = 0;
}

inline bool loadArtifactPreview(ArtifactBrowserState& b) {
    if (b.cursor < 0 || b.cursor >= (int)b.items.size()) return false;
    std::ifstream in(b.items[static_cast<size_t>(b.cursor)].path, std::ios::binary);
    if (!in) return false;
    std::string text((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    if (text.size() > 512 * 1024) text.resize(512 * 1024);
    b.previewText = std::move(text);
    b.preview = true;
    b.previewScroll = 0;
    return true;
}

inline std::string artifactAge(int64_t mtime) {
    const std::time_t t = static_cast<std::time_t>(mtime);
    char buf[32];
    std::tm tmv{};
    localtime_r(&t, &tmv);
    std::strftime(buf, sizeof(buf), "%m-%d %H:%M", &tmv);
    return buf;
}

inline void drawArtifactBrowser(inkcell::Surface& s, inkcell::Rect frame,
                                const ArtifactBrowserState& b) {
    s.fill(frame, " ", theme::panel_bg());
    const int ix = frame.x + 2;
    const int iw = std::max(8, frame.w - 4);
    int y = frame.y + 1;
    std::string head = "ARTIFACTS \u00b7 ctrl-a close";
    if (b.preview) head += " \u00b7 Esc back";
    else head += " \u00b7 Enter preview \u00b7 y yank path";
    s.text({ix, y++}, inkcell::text::truncate(head, iw), theme::dim());
    if (y < frame.bottom()) ++y;
    if (!b.preview) {
        const int vis = std::max(1, frame.bottom() - y);
        int start = b.cursor - vis / 3;
        if (start < 0) start = 0;
        const int maxStart = std::max(0, (int)b.items.size() - vis);
        if (start > maxStart) start = maxStart;
        for (int i = start; i < (int)b.items.size() && y < frame.bottom(); ++i, ++y) {
            const auto& e = b.items[static_cast<size_t>(i)];
            const bool sel = i == b.cursor;
            auto st = sel ? theme::bright() : theme::text();
            if (sel) {
                s.fill({frame.x, y, frame.w, 1}, " ", theme::panel_3());
                st = theme::bright();
                st.bold = true;
            }
            std::string line = sel ? "\u203a " : "  ";
            line += e.kind == "compact" ? "[cmp] " : "[art] ";
            line += e.name;
            const std::string meta = "  " + std::to_string(e.bytes) + "B \u00b7 " + artifactAge(e.mtime);
            const int budget = std::max(8, iw - (int)meta.size() - 2);
            s.text({ix, y}, inkcell::text::truncate(line, budget), st);
            s.text({ix + budget + 2, y}, inkcell::text::truncate(meta, iw), theme::dim());
        }
        if (b.items.empty() && y < frame.bottom())
            s.text({ix, y}, "no artifacts found (.artifacts/, .leviathan/compact/)", theme::italic_dim());
        return;
    }
    // Preview: wrapped file lines with scroll.
    const ArtifactEntry* cur =
        (b.cursor >= 0 && b.cursor < (int)b.items.size())
            ? &b.items[static_cast<size_t>(b.cursor)]
            : nullptr;
    if (cur) {
        s.text({ix, y}, inkcell::text::truncate(cur->path, iw), theme::cyan());
        if (y < frame.bottom()) ++y;
    }
    if (y >= frame.bottom()) return;
    ++y;
    // Plain line-split preview (no rewrap): long lines truncate at the
    // right edge; previewScroll counts source lines.
    {
        int lineIdx = 0;
        size_t pos = 0;
        const std::string& text = b.previewText;
        while (pos <= text.size() && y < frame.bottom()) {
            const size_t nl = text.find('\n', pos);
            const std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            if (lineIdx >= b.previewScroll)
                s.text({ix, y++}, inkcell::text::truncate(line, iw), theme::text());
            ++lineIdx;
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
    }
}

}  // namespace leviathan::ui::chat
