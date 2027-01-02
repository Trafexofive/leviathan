#pragma once
// A manifest open for editing, of any kind. It is the file itself, line by
// line: what nobody touched is written back as it was, comments and order
// included. No drawing here (scenes/manifest_edit_scene.hpp).
//
// Every edit is checked. One that loads is saved at once, which is what makes it
// live: the running agent follows the file. One that does not is kept here, on
// screen, and the file stays as it was.

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "src/manifest/manifest_check.hpp"
#include "src/manifest/manifest_loader.hpp"

namespace leviathan::ui::model {

class ManifestDoc {
   public:
    struct Line {
        int indent = 0;
        bool blank = false;
        bool comment = false;
        bool item = false;      // starts with a dash
        bool text = false;      // inside a | scalar, or a value that goes on
        std::string key;        // `key` of `key: value`
        size_t at = 0, end = 0;  // where the value is; at == end when there is none
        std::string path;       // runtime.max_iterations, import.tools[]
    };
    enum class Saved { Yes, Held, Failed };

    bool open(const std::string& path) {
        path_ = path;
        lines_.clear();
        undo_.clear();
        redo_.clear();
        return reread();
    }

    // Take what is on disk, and forget an edit that was not saved.
    bool reread() {
        std::error_code ec;
        ok_ = std::filesystem::is_regular_file(path_, ec);
        const std::string now = ok_ ? ManifestCheck::slurp(path_) : std::string();
        if (!lines_.empty() && now != joined() && undo_.size() + redo_.size()) undo_.push_back(lines_);
        disk_ = now;
        split(disk_);
        known_.clear();
        look();
        known_ = issues_;
        return ok_;
    }

    bool isOpen() const { return ok_; }
    const std::string& path() const { return path_; }
    const std::string& kind() const { return kind_; }
    const std::string& name() const { return name_; }
    int size() const { return static_cast<int>(lines_.size()); }
    const std::string& text(int i) const { return lines_[static_cast<size_t>(i)]; }
    const Line& at(int i) const { return parts_[static_cast<size_t>(i)]; }
    std::string value(int i) const {
        const auto& l = at(i);
        return text(i).substr(l.at, l.end - l.at);
    }
    const std::vector<ManifestIssue>& issues() const { return issues_; }
    // What was wrong in the file already does not keep an edit back.
    bool blocks(const ManifestIssue& i) const {
        return i.error && std::find(known_.begin(), known_.end(), i) == known_.end();
    }
    bool broken() const {
        return std::any_of(issues_.begin(), issues_.end(), [&](const auto& i) { return blocks(i); });
    }
    // An edit that is on screen and not in the file.
    bool held() const { return joined() != disk_; }
    bool movedOnDisk() const { return ManifestCheck::slurp(path_) != disk_; }
    const std::string& error() const { return error_; }
    const std::string& saved() const { return disk_; }

    // What this line may hold: the words, or true and false; empty when anything.
    std::vector<std::string> choices(int i) const {
        const auto* s = manifestSetting(kind_, at(i).path);
        const auto v = value(i);
        if (s ? s->is == ManifestSetting::Is::Flag : v == "true" || v == "false") return {"true", "false"};
        return s ? s->words : std::vector<std::string>{};
    }

    // ── edits: each one is checked, and saved when it loads ──
    Saved setValue(int i, const std::string& v) {
        const auto& l = at(i);
        std::string s = text(i).substr(0, l.at);
        if (!v.empty() && !s.empty() && s.back() != ' ') s += ' ';
        s += l.text ? v : plain(v);
        std::string rest = text(i).substr(l.end);
        while (!rest.empty() && rest.back() == ' ') rest.pop_back();
        if (!rest.empty() && rest[0] == '#') s += ' ';
        return change([&] { lines_[static_cast<size_t>(i)] = s + rest; });
    }
    Saved setLine(int i, const std::string& s) {
        return change([&] { lines_[static_cast<size_t>(i)] = s; });
    }
    Saved insertAfter(int i, const std::string& s) {
        return change([&] { lines_.insert(lines_.begin() + (i + 1), s); });
    }
    // The line, and what hangs under it.
    Saved remove(int i) {
        const int to = blockEnd(i);
        return change([&] { lines_.erase(lines_.begin() + i, lines_.begin() + to); });
    }
    // Swap with the neighbour of the same depth, each with what hangs under it.
    Saved move(int i, int dir, int* now = nullptr) {
        int a = i, b = blockEnd(i);
        if (dir < 0) {
            int p = i - 1;
            while (p >= 0 && (at(p).indent > at(i).indent || at(p).blank)) --p;
            if (p < 0 || at(p).indent != at(i).indent) return Saved::Held;
            if (now) *now = p;
            b = i, a = p;
        }
        const int mid = blockEnd(a), end = mid < size() ? blockEnd(mid) : mid;
        if (mid >= size() || at(mid).indent != at(a).indent || at(mid).blank) return Saved::Held;
        if (now && dir > 0) *now = a + (end - mid);
        (void)b;
        return change([&] { std::rotate(lines_.begin() + a, lines_.begin() + mid, lines_.begin() + end); });
    }
    // First line after i that does not belong to it.
    int blockEnd(int i) const {
        int j = i + 1;
        for (; j < size(); ++j)
            if (!at(j).blank && at(j).indent <= at(i).indent &&
                // `key:` with its list at the same column
                !(at(j).item && !at(i).item && at(j).indent == at(i).indent))
                break;
        while (j > i + 1 && at(j - 1).blank) --j;
        return j;
    }

    // The line of a setting, or -1.
    int find(const std::string& path) const {
        for (int i = 0; i < size(); ++i)
            if (!at(i).text && !at(i).blank && !at(i).comment && !at(i).key.empty() && at(i).path == path) return i;
        return -1;
    }
    bool isList(int i) const {
        const auto v = value(i);
        if (!v.empty()) return v[0] == '[';
        for (int j = i + 1; j < blockEnd(i); ++j)
            if (!at(j).blank && !at(j).comment) return at(j).item;
        return false;
    }

    // Add a setting where it belongs, with the blocks above it that are missing.
    // `line` is where its value went.
    Saved add(const std::string& path, const std::string& value, int* line = nullptr) {
        std::string have = path;
        std::vector<std::string> missing;
        int at0 = -1;
        while (!have.empty() && (at0 = find(have)) < 0) {
            const auto dot = have.rfind('.');
            missing.insert(missing.begin(), have.substr(dot == std::string::npos ? 0 : dot + 1));
            have = dot == std::string::npos ? "" : have.substr(0, dot);
        }
        if (missing.empty()) {
            if (line) *line = at0;
            return setValue(at0, value);
        }
        if (at0 >= 0 && !this->value(at0).empty()) {  // `parameters: { … }` in one line
            std::string inner = missing.back() + ": " + plain(value);
            for (size_t i = missing.size() - 1; i-- > 0;) inner = missing[i] + ": { " + inner + " }";
            if (line) *line = at0;
            return intoFlow(at0, inner);
        }
        int where = size(), indent = 0;
        if (at0 >= 0) {
            where = blockEnd(at0);
            indent = at(at0).indent + 2;
            for (int j = at0 + 1; j < where; ++j)
                if (!at(j).blank && !at(j).comment) {
                    indent = at(j).indent;
                    break;
                }
        } else {
            while (where > 1 && at(where - 1).blank) --where;
        }
        std::vector<std::string> fresh;
        for (size_t i = 0; i < missing.size(); ++i) {
            const bool last = i + 1 == missing.size();
            fresh.push_back(std::string(static_cast<size_t>(indent) + 2 * i, ' ') + missing[i] + ":" +
                            (last && !value.empty() ? " " + plain(value) : ""));
        }
        if (line) *line = where + static_cast<int>(fresh.size()) - 1;
        return change([&] { lines_.insert(lines_.begin() + where, fresh.begin(), fresh.end()); });
    }
    // One more item for the list at line i.
    Saved addItem(int i, const std::string& item, int* line = nullptr) {
        if (!value(i).empty()) {
            if (line) *line = i;
            return intoFlow(i, plain(item));
        }
        const int where = blockEnd(i);
        int indent = at(i).indent + 2;
        for (int j = i + 1; j < where; ++j)
            if (at(j).item) {
                indent = at(j).indent;
                break;
            }
        if (line) *line = where;
        return change([&] { lines_.insert(lines_.begin() + where, std::string(static_cast<size_t>(indent), ' ') + "- " + plain(item)); });
    }

    // ── undo ──
    bool undo() {
        if (undo_.empty()) {
            // Before this page was opened: the versions that saving replaced.
            std::string old;
            if (!popHistory(old)) return false;
            redo_.push_back(lines_);
            split(old);
        } else {
            redo_.push_back(std::move(lines_));
            lines_ = std::move(undo_.back());
            undo_.pop_back();
            // Saving had put this one aside; it is the current one again.
            const auto all = history();
            std::error_code ec;
            if (!all.empty() && ManifestCheck::slurp(all.back().string()) == joined()) std::filesystem::remove(all.back(), ec);
        }
        look();
        keepHistory_ = false;
        save();
        keepHistory_ = true;
        return true;
    }
    bool redo() {
        if (redo_.empty()) return false;
        undo_.push_back(std::move(lines_));
        lines_ = std::move(redo_.back());
        redo_.pop_back();
        look();
        save();
        return true;
    }

    // Where the older versions of a file are kept: out of the manifests, so that
    // nothing finds them as modules.
    static std::filesystem::path historyDir(const std::string& path) {
        const char* home = std::getenv("HOME");
        uint64_t h = 1469598103934665603ull;
        for (unsigned char c : path) h = (h ^ c) * 1099511628211ull;
        char hex[17];
        std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(h));
        return std::filesystem::path(home ? home : "/tmp") / ".leviathan" / "manifest-history" / hex;
    }

   private:
    static constexpr int kHistory = 50;
    std::string path_, disk_, kind_, name_, error_;
    bool ok_ = false, keepHistory_ = true;
    std::vector<std::string> lines_;
    std::vector<Line> parts_;
    std::vector<ManifestIssue> issues_, known_;
    std::vector<std::vector<std::string>> undo_, redo_;

    // A value typed as one: quoted when it would read as something else.
    static std::string plain(const std::string& v) {
        if (v.empty() || v[0] == '"' || v[0] == '\'' || v[0] == '[' || v[0] == '{' || v[0] == '|' || v[0] == '>') return v;
        const bool quote = v.find(": ") != std::string::npos || v.find(" #") != std::string::npos || v.back() == ':' ||
                           (std::string("#&*!%@`-?").find(v[0]) != std::string::npos && !(v[0] == '-' && v.size() > 1 && v[1] != ' '));
        if (!quote) return v;
        std::string out = "\"";
        for (char c : v) out += c == '"' || c == '\\' ? std::string("\\") + c : std::string(1, c);
        return out + "\"";
    }

    void split(const std::string& all) {
        lines_.clear();
        size_t from = 0;
        while (from < all.size()) {
            auto nl = all.find('\n', from);
            if (nl == std::string::npos) nl = all.size();
            lines_.push_back(all.substr(from, nl - from));
            from = nl + 1;
        }
        endsInNewline_ = all.empty() || all.back() == '\n';
        if (lines_.empty()) lines_.push_back("");
    }
    std::string joined() const {
        std::string out;
        for (const auto& l : lines_) out += l + "\n";
        if (!endsInNewline_ && !out.empty()) out.pop_back();
        return out;
    }
    bool endsInNewline_ = true;

    // Before the bracket that closes the value of line i.
    Saved intoFlow(int i, const std::string& more) {
        const auto v = value(i);
        const char close = v.empty() ? 0 : v[0] == '[' ? ']' : v[0] == '{' ? '}' : 0;
        if (!close || v.back() != close) {
            error_ = "this one goes over several lines: add it by hand";
            return Saved::Failed;
        }
        std::string in = v.substr(1, v.size() - 2);
        while (!in.empty() && in.back() == ' ') in.pop_back();
        const bool spaced = !in.empty() && in[0] == ' ';
        return setValue(i, v.substr(0, 1) + in + (in.empty() ? "" : ", ") + more + (spaced ? " " : "") + close);
    }

    template <typename Fn>
    Saved change(Fn fn) {
        auto before = lines_;
        fn();
        if (lines_.empty()) lines_.push_back("");
        if (lines_ == before) return held() ? Saved::Held : Saved::Yes;
        undo_.push_back(std::move(before));
        redo_.clear();
        look();
        return save();
    }

    void look() {
        takeApart();
        const std::string all = joined();
        // An agent is as good as what it imports.
        issues_ = kind_ == "agent" ? ManifestLoader::scan(path_, true, &all).issues : ManifestCheck::text(path_, all);
    }

    void takeApart() {
        parts_.assign(lines_.size(), {});
        std::vector<std::pair<int, std::string>> up;  // indent → path
        int textOver = -1;                            // lines deeper than this are text
        bool open = false;                            // a [ or { or quote is open
        std::string openText;
        for (size_t i = 0; i < lines_.size(); ++i) {
            const auto& s = lines_[i];
            auto& p = parts_[i];
            const auto a = ManifestYaml::anatomy(s);
            p.indent = a.indent;
            p.blank = a.blank;
            p.comment = a.comment;
            auto asText = [&] {
                p.text = true;
                p.comment = false;
                p.at = static_cast<size_t>(std::min<int>(a.indent, static_cast<int>(s.size())));
                p.end = s.size();
                if (!up.empty()) p.path = up.back().second;
            };
            if (open) {
                openText += " " + s;
                open = ManifestYaml::isOpen(openText);
                asText();
                continue;
            }
            if (a.blank) continue;
            if (textOver >= 0 && a.indent > textOver) {
                asText();
                continue;
            }
            textOver = -1;
            if (a.comment) continue;
            p.item = a.item;
            p.key = a.key;
            p.at = a.valueAt;
            p.end = a.valueEnd;
            while (!up.empty() && up.back().first >= a.indent) up.pop_back();
            std::string parent = up.empty() ? std::string() : up.back().second;
            if (a.item) {
                // A list at the column of its key: the key is still the parent.
                if (up.empty() || up.back().first < a.indent) {
                    for (size_t j = i; j-- > 0;)
                        if (!parts_[j].blank && !parts_[j].comment && !parts_[j].text && !parts_[j].item &&
                            parts_[j].indent <= a.indent) {
                            parent = parts_[j].path;
                            break;
                        }
                }
                parent += "[]";
                up.push_back({a.indent, parent});
            }
            p.path = a.key.empty() ? parent : (parent.empty() ? "" : parent + ".") + a.key;
            if (!a.key.empty()) up.push_back({a.item ? a.keyAt : a.indent, p.path});
            const std::string v = s.substr(p.at, p.end - p.at);
            if (!v.empty() && (v[0] == '|' || v[0] == '>')) textOver = a.item ? a.keyAt : a.indent;
            else if (ManifestYaml::isOpen(v)) open = true, openText = v;
            else if (!v.empty()) textOver = a.item && !a.key.empty() ? a.keyAt : a.indent;
        }
        kind_.clear();
        name_.clear();
        for (const auto& p : parts_) {
            const auto i = static_cast<int>(&p - parts_.data());
            if (p.path == "kind") kind_ = ManifestCheck::lower(value(i));
            if (p.path == "name") name_ = value(i);
        }
        for (auto* s : {&kind_, &name_})
            if (s->size() > 1 && (s->front() == '"' || s->front() == '\'')) *s = s->substr(1, s->size() - 2);
    }

    Saved save() {
        error_.clear();
        if (broken()) return Saved::Held;
        const std::string all = joined();
        if (all == disk_) return Saved::Yes;
        if (movedOnDisk()) {
            error_ = "the file changed on disk meanwhile";
            return Saved::Failed;
        }
        std::error_code ec;
        const auto real = std::filesystem::canonical(path_, ec);
        if (ec) {
            error_ = ec.message();
            return Saved::Failed;
        }
        if (keepHistory_) pushHistory(disk_);
        const auto tmp = real.parent_path() / ("." + real.filename().string() + ".saving");
        {
            std::ofstream out(tmp, std::ios::trunc | std::ios::binary);
            if (!(out << all) || !out.flush()) {
                error_ = "cannot write next to " + real.string();
                std::filesystem::remove(tmp, ec);
                return Saved::Failed;
            }
        }
        std::filesystem::permissions(tmp, std::filesystem::status(real).permissions(), ec);
        std::filesystem::rename(tmp, real, ec);
        if (ec) {
            error_ = ec.message();
            std::filesystem::remove(tmp, ec);
            return Saved::Failed;
        }
        disk_ = all;
        return Saved::Yes;
    }

    std::vector<std::filesystem::path> history() const {
        std::vector<std::filesystem::path> all;
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(historyDir(path_), ec))
            if (e.path().extension() == ".yml") all.push_back(e.path());
        std::sort(all.begin(), all.end());
        return all;
    }
    void pushHistory(const std::string& old) const {
        const auto dir = historyDir(path_);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count();
        std::ofstream(dir / (std::to_string(ms) + ".yml"), std::ios::binary) << old;
        std::ofstream(dir / "path", std::ios::trunc) << path_ << "\n";
        auto all = history();
        for (size_t i = 0; i + kHistory < all.size(); ++i) std::filesystem::remove(all[i], ec);
    }
    bool popHistory(std::string& old) const {
        auto all = history();
        const auto now = joined();
        std::error_code ec;
        while (!all.empty()) {
            old = ManifestCheck::slurp(all.back().string());
            std::filesystem::remove(all.back(), ec);
            all.pop_back();
            if (old != now && !old.empty()) return true;
        }
        return false;
    }
};

}  // namespace leviathan::ui::model
