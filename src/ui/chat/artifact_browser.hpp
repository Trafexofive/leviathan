#pragma once
// Artifacts page: what the artifact tool stored (every version), loose files in
// .artifacts/ and the archives compaction leaves. A list with a live preview
// beside it when there is room; Enter opens the reader. "?" lists the keys.

#include <json/json.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "inkcell/command.hpp"
#include "inkcell/key.hpp"
#include "inkcell/surface.hpp"
#include "src/tools/ask_protocol.hpp"
#include "src/ui/chat/block_reader.hpp"
#include "src/ui/theme/leviathan_theme.hpp"

namespace leviathan::ui::chat {

struct ArtifactEntry {
    struct Version {
        int n = 0;
        std::string path;
        uint64_t bytes = 0;
        int64_t when = 0;  // unix seconds
    };
    enum Kind { Stored, Loose, Archive } kind = Stored;
    std::string name;  // "report", "notes/plan"
    std::string type, tags;
    std::vector<Version> versions;  // oldest first
    size_t at = 0;                  // the one on show
    const Version& shown() const { return versions[at]; }
};

struct ArtifactBrowserState {
    bool open = false;
    bool help = false;
    std::vector<ArtifactEntry> items;
    std::vector<int> seen;  // items that pass the filter
    int cursor = 0;         // into seen
    int scroll = 0;
    std::string filter;
    bool filtering = false;
    bool confirmDelete = false;
    std::string peekPath;
    BlockReaderState peek;  // the preview
    // Written by draw, read by clicks.
    inkcell::Rect list{};

    ArtifactEntry* current() {
        if (cursor < 0 || cursor >= static_cast<int>(seen.size())) return nullptr;
        return &items[static_cast<size_t>(seen[static_cast<size_t>(cursor)])];
    }
};

inline int64_t unixTime(const std::filesystem::path& p) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(p, ec);
    if (ec) return 0;
    const auto age = std::filesystem::file_time_type::clock::now() - t;
    return std::chrono::duration_cast<std::chrono::seconds>(
               (std::chrono::system_clock::now() -
                std::chrono::duration_cast<std::chrono::system_clock::duration>(age)).time_since_epoch())
        .count();
}

inline void filterArtifacts(ArtifactBrowserState& b) {
    b.seen.clear();
    const std::string want = tools::askLower(b.filter);
    for (size_t i = 0; i < b.items.size(); ++i)
        if (want.empty() || tools::askLower(b.items[i].name + " " + b.items[i].tags).find(want) != std::string::npos)
            b.seen.push_back(static_cast<int>(i));
    b.cursor = std::max(0, std::min(b.cursor, static_cast<int>(b.seen.size()) - 1));
}

inline void scanArtifacts(ArtifactBrowserState& b, const std::filesystem::path& root = ".") {
    namespace fs = std::filesystem;
    b.items.clear();
    std::error_code ec;
    auto version = [&](const fs::path& p, int n) {
        ArtifactEntry::Version v;
        v.n = n;
        v.path = p.lexically_normal().string();
        std::error_code se;
        const auto size = fs::file_size(p, se);
        v.bytes = se ? 0 : size;
        v.when = unixTime(p);
        return v;
    };
    // A listing that fails halfway (a folder that vanished) keeps what it has.
    auto each = [](const fs::path& dir, auto&& fn) {
        std::error_code e;
        for (fs::directory_iterator it(dir, e), end; !e && it != end; it.increment(e)) fn(it->path());
    };
    each(root / ".leviathan" / "artifacts", [&](const fs::path& ns) {
        each(ns, [&](const fs::path& dir) {
            ArtifactEntry e;
            each(dir, [&](const fs::path& f) {
                const std::string n = f.stem().string();
                if (f.extension() == ".data" && n.size() > 1 && n[0] == 'v' &&
                    n.find_first_not_of("0123456789", 1) == std::string::npos && n.size() < 10)
                    e.versions.push_back(version(f, std::stoi(n.substr(1))));
            });
            if (e.versions.empty()) return;
            std::sort(e.versions.begin(), e.versions.end(), [](const auto& x, const auto& y) { return x.n < y.n; });
            e.at = e.versions.size() - 1;
            std::ifstream in(fs::path(e.versions.back().path).replace_extension(".json"));
            Json::Value meta;
            Json::CharReaderBuilder rb;
            std::string errs, key = dir.filename().string();
            if (in && Json::parseFromStream(rb, in, &meta, &errs) && meta.isObject()) {
                if (!tools::askText(meta["key"]).empty()) key = tools::askText(meta["key"]);
                e.type = tools::askText(meta["content_type"]);
                for (const auto& t : meta["tags"]) e.tags += (e.tags.empty() ? "" : ", ") + tools::askText(t);
            }
            const std::string space = ns.filename().string();
            e.name = space == "default" ? key : space + "/" + key;
            b.items.push_back(std::move(e));
        });
    });
    each(root / ".artifacts", [&](const fs::path& p) {
        ArtifactEntry e;
        e.kind = ArtifactEntry::Loose;
        e.name = p.filename().string();
        if (fs::is_directory(p, ec)) {
            for (const char* f : {"content.md", "content.txt", "content.json"})
                if (fs::exists(p / f, ec)) {
                    e.versions.push_back(version(p / f, 1));
                    break;
                }
        } else if (fs::is_regular_file(p, ec)) {
            e.versions.push_back(version(p, 1));
        }
        if (!e.versions.empty()) b.items.push_back(std::move(e));
    });
    each(root / ".leviathan" / "compact", [&](const fs::path& session) {
        each(session, [&](const fs::path& f) {
            if (f.filename().string()[0] != 't' || (f.extension() != ".md" && f.extension() != ".jsonl")) return;
            ArtifactEntry e;
            e.kind = ArtifactEntry::Archive;
            e.name = session.filename().string() + "/" + f.filename().string();
            e.versions.push_back(version(f, 1));
            b.items.push_back(std::move(e));
        });
    });
    std::stable_sort(b.items.begin(), b.items.end(), [](const ArtifactEntry& x, const ArtifactEntry& y) {
        // His work first; archives are only there when he looks for them.
        if ((x.kind == ArtifactEntry::Archive) != (y.kind == ArtifactEntry::Archive))
            return y.kind == ArtifactEntry::Archive;
        return x.versions.back().when > y.versions.back().when;
    });
    filterArtifacts(b);
}

// `name` ("" for the newest) and a version (0 for the last) to start on.
inline bool openArtifactBrowser(ArtifactBrowserState& b, const std::string& name = {}, int version = 0) {
    b = ArtifactBrowserState{};
    scanArtifacts(b);
    b.open = true;
    for (size_t i = 0; i < b.items.size() && !name.empty(); ++i) {
        auto& e = b.items[i];
        if (e.name != name || e.kind != ArtifactEntry::Stored) continue;
        b.cursor = static_cast<int>(i);
        for (size_t v = 0; v < e.versions.size(); ++v)
            if (e.versions[v].n == version) e.at = v;
        return true;
    }
    return name.empty();
}

inline std::string readArtifact(const std::string& path, size_t cap = 512 * 1024) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return "(can't read " + path + ")";
    std::string text(cap + 1, '\0');
    in.read(&text[0], static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<size_t>(in.gcount()));
    if (text.find('\0') != std::string::npos) return "(binary, not shown)";
    if (text.size() > cap) {
        text.resize(cap);
        text += "\n[only the first 512 KB]";
    }
    return text;
}

// Deletes every version of the entry on show. Loose files and archives stay.
inline bool deleteArtifact(ArtifactBrowserState& b) {
    namespace fs = std::filesystem;
    ArtifactEntry* e = b.current();
    if (!e || e->kind != ArtifactEntry::Stored) return false;
    std::error_code ec;
    for (const auto& v : e->versions) {
        fs::remove(fs::path(v.path).replace_extension(".json"), ec);
        fs::remove(v.path, ec);
    }
    fs::remove(fs::path(e->versions[0].path).parent_path(), ec);  // only when empty
    const int at = b.cursor;
    scanArtifacts(b);
    b.cursor = std::max(0, std::min(at, static_cast<int>(b.seen.size()) - 1));
    return true;
}

enum class ArtifactKey { Ignored, Handled, Open, Editor, YankPath, YankText, Pipe };

inline ArtifactKey handleArtifactKey(ArtifactBrowserState& b, const inkcell::KeyEvent& ev) {
    using inkcell::KeyCode;
    const bool plain = ev.code == KeyCode::Character && !ev.ctrl() && !ev.alt();
    const char ch = plain ? ev.ch : 0;
    const bool sure = b.confirmDelete;
    b.confirmDelete = false;
    if (b.help) {
        b.help = false;
        if (ev.code == KeyCode::Escape || ch == '?') return ArtifactKey::Handled;
    }
    const int n = static_cast<int>(b.seen.size());
    auto move = [&](int by) {
        b.cursor = std::max(0, std::min(n - 1, b.cursor + by));
        return ArtifactKey::Handled;
    };
    if (ev.code == KeyCode::ArrowDown) return move(1);
    if (ev.code == KeyCode::ArrowUp) return move(-1);
    if (ev.code == KeyCode::Enter) {
        b.filtering = false;
        return b.current() ? ArtifactKey::Open : ArtifactKey::Handled;
    }
    if (ev.code == KeyCode::Escape || (ch == 'q' && !b.filtering)) {
        if (b.filtering || !b.filter.empty()) {
            b.filtering = false;
            b.filter.clear();
            filterArtifacts(b);
        } else if (!sure) b.open = false;
        return ArtifactKey::Handled;
    }
    if (b.filtering) {
        if (ev.code == KeyCode::Backspace) {
            while (!b.filter.empty() && (b.filter.back() & 0xC0) == 0x80) b.filter.pop_back();
            if (b.filter.empty()) b.filtering = false;
            else b.filter.pop_back();
        } else if (plain) b.filter += ev.utf8();
        filterArtifacts(b);
        return ArtifactKey::Handled;
    }
    if (ev.code == KeyCode::PageDown) return move(10);
    if (ev.code == KeyCode::PageUp) return move(-10);
    ArtifactEntry* e = b.current();
    const int older = ev.code == KeyCode::ArrowLeft || ch == 'h' ? -1
                      : ev.code == KeyCode::ArrowRight || ch == 'l' ? 1 : 0;
    if (older && e) {
        if (older < 0 && e->at > 0) --e->at;
        if (older > 0 && e->at + 1 < e->versions.size()) ++e->at;
        return ArtifactKey::Handled;
    }
    switch (ch) {
        case 'j': return move(1);
        case 'k': return move(-1);
        case 'g': return move(-n);
        case 'G': return move(n);
        case '?': b.help = true; return ArtifactKey::Handled;
        case '/': b.filtering = true; return ArtifactKey::Handled;
        case 'r': scanArtifacts(b); return ArtifactKey::Handled;
        case 'y': return e ? ArtifactKey::YankPath : ArtifactKey::Handled;
        case 'Y': return e ? ArtifactKey::YankText : ArtifactKey::Handled;
        case 'p': return e ? ArtifactKey::Pipe : ArtifactKey::Handled;
        case 'e': return e ? ArtifactKey::Editor : ArtifactKey::Handled;
        case 'x':
            if (e && e->kind == ArtifactEntry::Stored) {
                if (sure) deleteArtifact(b);
                else b.confirmDelete = true;
            }
            return ArtifactKey::Handled;
        default: break;
    }
    return ev.ctrl() ? ArtifactKey::Ignored : ArtifactKey::Handled;
}

inline ArtifactKey handleArtifactMouse(ArtifactBrowserState& b, const inkcell::KeyEvent& ev) {
    b.confirmDelete = false;
    const bool up = ev.mouse_button == inkcell::MouseButton::WheelUp;
    if (up || ev.mouse_button == inkcell::MouseButton::WheelDown) {
        b.cursor = std::max(0, std::min(static_cast<int>(b.seen.size()) - 1, b.cursor + (up ? -1 : 1)));
        return ArtifactKey::Handled;
    }
    if (!ev.mouse_press || ev.mouse_button != inkcell::MouseButton::Left) return ArtifactKey::Handled;
    b.help = false;
    if (!b.list.contains({ev.mouse_x, ev.mouse_y}))
        return b.current() && ev.mouse_x >= b.list.right() ? ArtifactKey::Open : ArtifactKey::Handled;
    const int i = b.scroll + ev.mouse_y - b.list.y;
    if (i < 0 || i >= static_cast<int>(b.seen.size())) return ArtifactKey::Handled;
    b.cursor = i;
    return ArtifactKey::Open;
}

inline inkcell::CommandRegistry artifactHelp(ArtifactBrowserState& b) {
    inkcell::CommandRegistry reg;
    auto add = [&](const char* key, const char* title, const std::string& what = "") {
        inkcell::Command c;
        c.id = std::string("artifacts.") + key;
        c.category = "THIS VIEW";
        c.default_key = key;
        c.title = title;
        c.description = what;
        reg.add(c);
    };
    const ArtifactEntry* e = b.current();
    if (e) {
        add("Enter", "Open", "read, search and copy from it");
        if (e->versions.size() > 1)
            add("←/→", "Version", std::to_string(e->versions.size()) + " of them, newest on show");
    }
    add("j/k", "Move");
    add("g/G", "Ends");
    add("/", "Filter", "by name or tag");
    if (e) {
        add("e", "Open in $EDITOR");
        add("p", "Put it in the prompt");
        add("y/Y", "Copy", "its path / its text");
        if (e->kind == ArtifactEntry::Stored) add("x", "Delete", "asks once more");
    }
    add("r", "Look again", "files that changed since");
    add("Esc", "Back to the chat");
    return reg;
}

inline std::string artifactDate(int64_t when) {
    const std::time_t t = static_cast<std::time_t>(when);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%b %e %H:%M", &tm);
    return buf;
}

inline std::string artifactSize(uint64_t n) {
    if (n < 1024) return std::to_string(n) + " B";
    const double kb = static_cast<double>(n) / 1024;
    char buf[32];
    std::snprintf(buf, sizeof(buf), kb < 10 ? "%.1f KB" : kb < 1024 ? "%.0f KB" : "%.1f MB", kb < 1024 ? kb : kb / 1024);
    return buf;
}

inline void drawArtifactBrowser(inkcell::Surface& s, inkcell::Rect page, ArtifactBrowserState& b) {
    if (page.w < 12 || page.h < 5) return;
    s.fill(page, " ", theme::panel_bg());
    // The preview sits beside the list, or under it where the page is tall.
    const bool wide = page.w >= 90, tall = !wide && page.h >= 30;
    const int lw = wide ? std::max(38, std::min(56, page.w * 2 / 5)) : page.w - 2;
    const int lh = tall ? std::max(4, std::min(static_cast<int>(b.seen.size()) + 2, page.h / 3)) : page.h;
    const inkcell::Rect left{page.x + 1, page.y, lw, lh};
    const auto strip = theme::panel_3().bg;
    s.fill(left, " ", theme::panel_2());
    s.fill({left.x, left.y, left.w, 1}, " ", theme::panel_3());

    ArtifactEntry* cur = b.current();
    std::string head = "▌ Artifacts", right = std::to_string(b.seen.size());
    auto headSt = theme::bright().with_bg(strip);
    headSt.bold = true;
    if (b.confirmDelete && cur) {
        head = "▌ x again deletes " + cur->name +
               (cur->versions.size() > 1 ? ", all " + std::to_string(cur->versions.size()) + " versions" : "");
        headSt = theme::amber().with_bg(strip);
        right.clear();
    } else if (b.filtering || !b.filter.empty()) {
        head += "  /" + b.filter + (b.filtering ? "█" : "");
        right += " of " + std::to_string(b.items.size());
    }
    const int rw = inkcell::text::display_width(right);
    s.text({left.x, left.y}, inkcell::text::truncate(head, std::max(1, left.w - rw - 2)), headSt);
    s.text({left.right() - rw - 1, left.y}, right, theme::dim().with_bg(strip));

    b.list = {left.x, left.y + 1, left.w, left.h - 1};
    const int vis = b.list.h;
    b.scroll = std::max(0, std::min(b.scroll, static_cast<int>(b.seen.size()) - vis));
    if (b.cursor < b.scroll) b.scroll = b.cursor;
    if (b.cursor >= b.scroll + vis) b.scroll = b.cursor - vis + 1;
    const auto flat = theme::panel_2().bg;
    if (b.seen.empty()) {
        s.text({left.x + 2, left.y + 2},
               b.items.empty() ? "Nothing stored in this folder yet." : "Nothing matches.", theme::dim().with_bg(flat));
        if (b.items.empty() && vis > 4)
            s.text({left.x + 2, left.y + 3},
                   inkcell::text::truncate("The artifact tool keeps plans and reports here.", left.w - 3),
                   theme::dim().with_bg(flat));
    }
    for (int y = 0; y < vis && b.scroll + y < static_cast<int>(b.seen.size()); ++y) {
        const int at = b.scroll + y;
        const auto& e = b.items[static_cast<size_t>(b.seen[static_cast<size_t>(at)])];
        const bool sel = at == b.cursor;
        const auto bg = sel ? strip : flat;
        if (sel) s.fill({left.x, b.list.y + y, left.w, 1}, " ", theme::panel_3());
        std::string meta = (e.versions.size() > 1 || e.shown().n > 1 ? "v" + std::to_string(e.shown().n) + "  " : "") +
                           artifactSize(e.shown().bytes) + "  " + artifactDate(e.shown().when);
        if (inkcell::text::display_width(meta) > left.w / 2) meta = artifactDate(e.shown().when);
        const int mw = inkcell::text::display_width(meta);
        auto name = (sel ? theme::bright() : e.kind == ArtifactEntry::Archive ? theme::dim() : theme::text()).with_bg(bg);
        name.bold = sel;
        s.text({left.x, b.list.y + y}, sel ? "▌" : " ", theme::cyan().with_bg(bg));
        const int room = std::max(4, left.w - mw - 5);
        const std::string label = (e.kind == ArtifactEntry::Archive ? "compacted " : "") + e.name;
        s.text({left.x + 2, b.list.y + y}, inkcell::text::truncate(label, room), name);
        const int used = inkcell::text::display_width(label);
        if (!e.tags.empty() && used + 4 < room)
            s.text({left.x + 4 + used, b.list.y + y}, inkcell::text::truncate("#" + e.tags, room - used - 2),
                   theme::violet_soft().with_bg(bg));
        s.text({left.right() - mw - 1, b.list.y + y}, meta, theme::dim().with_bg(bg));
    }
    if (!wide && !tall) return;

    const inkcell::Rect side = wide ? inkcell::Rect{left.right(), page.y, page.right() - left.right(), page.h}
                                    : inkcell::Rect{page.x, left.bottom(), page.w, page.bottom() - left.bottom()};
    if (!cur) {
        s.fill({side.x + 1, side.y, side.w - 2, side.h}, " ", theme::panel_2());
        return;
    }
    if (b.peekPath != cur->shown().path) {
        b.peekPath = cur->shown().path;
        openBlockReader(b.peek, {}, readArtifact(b.peekPath, 64 * 1024));
        if (cur->type == "application/json") b.peek.plain = true;
        b.peek.cursor = 0;
        b.peek.quiet = true;
    }
    b.peek.title = cur->name + (cur->versions.size() > 1 ? "  v" + std::to_string(cur->shown().n) + " of " +
                                                               std::to_string(cur->versions.back().n) : "");
    drawBlockReader(s, side, b.peek);
}

}  // namespace leviathan::ui::chat
