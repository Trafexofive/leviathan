#pragma once
// The page that edits a manifest of any kind: the file as it is, one line
// marked, and beside it what that line means and may hold.
//
// Every change is checked and saved as it is made (ui/model/manifest_doc.hpp),
// and the running agent follows the file, so there is no save and no reload. A
// change that does not load stays here, in red, until it does or is undone.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "base_scene.hpp"
#include "inkcell/widgets/textinput/input.hpp"
#include "src/core/agent.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "src/ui/components/page_chrome.hpp"
#include "src/ui/model/manifest_doc.hpp"
#include "src/ui/model/manifest_links.hpp"

namespace leviathan::ui::scenes {

class ManifestEditScene final : public BaseScene {
   public:
    using BaseScene::BaseScene;
    std::string name() const override { return "Edit"; }

    void on_enter() override {
        BaseScene::on_enter();
        model_->composer.focused = false;
        model_->timelineFocus = false;
        model_->helpVisible = false;
        load(model_->manifestEdit.path, model_->manifestEdit.line - 1);
    }

    void on_tick(inkcell::Tick t) override {
        BaseScene::on_tick(t);
        if (fileMoved(doc_.path()) && doc_.movedOnDisk()) {
            if (doc_.held()) {
                say("the file changed on disk; undo your change to see it", true);
            } else {
                doc_.reread();
                move(0);
                say("read again: it changed on disk");
            }
        }
        const float want = static_cast<float>(cur_);
        if (glide_ != want) {
            glide_ = std::fabs(want - glide_) < .3f || std::fabs(want - glide_) > 12.f ? want : glide_ + (want - glide_) * .55f;
            if (t.clock) t.clock->mark();
        }
        if (sayUntil_ && model::DashboardState::nowMs() > sayUntil_) {
            say_.clear();
            sayUntil_ = 0;
            if (t.clock) t.clock->mark();
        }
    }

    bool on_mouse(const inkcell::KeyEvent& e) override {
        if (model_->askActive || model_->helpVisible) return false;
        if (e.mouse_button == inkcell::MouseButton::WheelDown || e.mouse_button == inkcell::MouseButton::WheelUp) {
            move(e.mouse_button == inkcell::MouseButton::WheelDown ? 3 : -3);
            return true;
        }
        if (!e.mouse_press || e.mouse_button != inkcell::MouseButton::Left) return false;
        for (const auto& [y, line] : rows_)
            if (y == e.mouse_y) {
                if (typing_) commit();
                if (line == cur_) act();
                else move(line - cur_);
                return true;
            }
        return true;
    }

    bool on_key(const inkcell::KeyEvent& e) override {
        using inkcell::KeyCode;
        if (askKey(e)) return true;
        if (typing_) return typingKey(e);
        if (adding_) return addingKey(e);
        if (!doc_.held() && jumpKey(e)) return true;
        if (helpFirst(e)) return true;
        const bool plain = e.code == KeyCode::Character && !e.ctrl() && !e.alt();
        const char c = plain ? e.ch : 0;
        const char last = std::exchange(last_, c);
        if (e.code == KeyCode::Character && e.ctrl()) {
            switch (e.ch) {
                case 'j': case 'J': cycle(-1); return true;
                case 'k': case 'K': cycle(1); return true;
                case 'r': case 'R': return did(doc_.redo(), "nothing to redo");
                case 'd': move(page_ / 2); return true;
                case 'u': move(-page_ / 2); return true;
                default: return false;
            }
        }
        switch (e.code) {
            case KeyCode::ArrowDown: move(1); return true;
            case KeyCode::ArrowUp: move(-1); return true;
            case KeyCode::PageDown: move(page_); return true;
            case KeyCode::PageUp: move(-page_); return true;
            case KeyCode::Home: move(-doc_.size()); return true;
            case KeyCode::End: move(doc_.size()); return true;
            case KeyCode::ArrowLeft: step(-1); return true;
            case KeyCode::ArrowRight: step(1); return true;
            case KeyCode::Enter: act(); return true;
            case KeyCode::Backspace: case KeyCode::Escape: leave(); return true;
            default: break;
        }
        switch (c) {
            case 'j': move(1); return true;
            case 'k': move(-1); return true;
            case 'g': if (last == 'g') move(-doc_.size()); return true;
            case 'G': move(doc_.size()); return true;
            case '{': case '[': section(-1); return true;
            case '}': case ']': section(1); return true;
            case 'h': step(-1); return true;
            case 'l': step(1); return true;
            case ' ': step(1); return true;
            case 'i': type(false); return true;
            case 'I': case 'c': type(true); return true;
            case 'a': startAdding(); return true;
            case 'o': newLine(); return true;
            case 'd':
                if (last == 'd') {
                    last_ = 0;
                    after(doc_.remove(cur_));
                }
                return true;
            case 'J': case 'K': {
                int now = cur_;
                const auto was = doc_.text(cur_);
                after(doc_.move(cur_, c == 'J' ? 1 : -1, &now));
                if (now != cur_) move(now - cur_);
                return true;
            }
            case 'u': return did(doc_.undo(), "nothing to undo");
            case 'f': follow(); return true;
            case 'E': openInEditor(*model_, doc_.path(), cur_ + 1); return true;
            case 'y': copyPath(); return true;
            case '?': showHelp(); return true;
            case 'm': if (!doc_.held()) model_->requestRoute(PendingRoute::Main); else leave(); return true;
            default: return true;
        }
    }

    void draw(inkcell::Surface& surface) const override {
        const auto ask = askOverlay(surface);
        if (layout::render_min_size_notice(surface)) return;
        auto p = layout::page(surface);
        p.y += model_->routeEntryLift();
        theme::stage(surface);
        theme::Glass glass(surface, surface.bounds());
        drawHeader(surface, p);
        const inkcell::Rect body{p.x, p.y + 3, p.w, std::max(1, p.h - 3)};
        if (!doc_.isOpen()) {
            theme::inkFit(surface, body.x, body.y, body.w, "This file is gone: " + model_->manifestEdit.path, theme::red());
            return;
        }
        const int side = p.w >= 92 ? std::min(46, p.w / 3) : 0;
        const int foot = side ? 0 : 4;
        drawLines(surface, {body.x, body.y, body.w - (side ? side + 3 : 0), body.h - foot});
        drawSide(surface, side ? inkcell::Rect{p.right() - side, body.y, side, body.h}
                               : inkcell::Rect{body.x, body.bottom() - foot + 1, body.w, foot - 1});
        if (model_->helpVisible) {
            glass.finish();
            chat::drawHelpOverlay(surface, p, helpSheet(), model::helpOpenElapsed(model_->helpOpenedAtMs));
        }
    }

   private:
    using Doc = model::ManifestDoc;
    Doc doc_;
    int cur_ = 0;
    mutable int top_ = 0, page_ = 10;
    float glide_ = 0;
    char last_ = 0;
    mutable std::vector<std::pair<int, int>> rows_;  // screen row → line
    std::vector<model::ManifestChild> ring_;
    std::string ringFrom_;
    bool typing_ = false, whole_ = false, fresh_ = false;
    inkcell::widgets::InputState in_;
    bool adding_ = false;
    std::string filter_;
    int pick_ = 0;
    std::vector<model::ManifestOffer> offers_, shown_;
    std::string say_;
    bool sayBad_ = false;
    int64_t sayUntil_ = 0;
    bool dropAsked_ = false;
    std::string link_;

    // ── where it is ──
    void load(const std::string& path, int line) {
        const bool same = path == doc_.path() && doc_.isOpen();
        typing_ = adding_ = dropAsked_ = false;
        say_.clear();
        if (same) doc_.reread();
        else doc_.open(path);
        if (line >= 0) cur_ = line;
        else if (!same) {
            cur_ = 0;
            if (!doc_.issues().empty() && doc_.issues()[0].line > 0) cur_ = doc_.issues()[0].line - 1;
        }
        top_ = std::max(0, cur_ - page_ / 2);
        fileMoved(path);
        makeRing();
        move(0);
        glide_ = static_cast<float>(cur_);
    }
    void move(int by) {
        cur_ = std::max(0, std::min(doc_.size() - 1, cur_ + by));
        if (by != 0 && std::abs(by) == 1)  // a blank line has nothing to say
            while (doc_.at(cur_).blank && cur_ + by >= 0 && cur_ + by < doc_.size()) cur_ += by;
        dropAsked_ = false;
        link_ = model::linkAt(doc_, cur_);
    }
    void section(int dir) {
        for (int i = cur_ + dir; i >= 0 && i < doc_.size(); i += dir) {
            const auto& l = doc_.at(i);
            if (!l.blank && !l.comment && !l.text && l.indent == 0 && !l.item) return move(i - cur_);
        }
        move(dir > 0 ? doc_.size() : -doc_.size());
    }
    // The agent and all it imports, when this is one of them.
    void makeRing() {
        ring_.clear();
        const Agent* agent = model_->rootAgent;
        std::vector<std::string> tops;
        if (!model_->manifestEdit.trail.empty()) tops.push_back(model_->manifestEdit.trail.front().path);
        if (agent) tops.push_back(agent->config().manifestPath);
        tops.push_back(doc_.path());
        for (const auto& top : tops) {
            if (top.empty()) continue;
            auto ring = model::ownedManifests(top);
            if (ring.size() > 1 && place(ring) >= 0) {
                ring_ = std::move(ring);
                return;
            }
        }
    }
    int place(const std::vector<model::ManifestChild>& ring) const {
        const auto here = catalog::absPath(doc_.path());
        for (size_t i = 0; i < ring.size(); ++i)
            if (catalog::absPath(ring[i].path) == here) return static_cast<int>(i);
        return -1;
    }
    bool mayGo() {
        if (!doc_.held()) return true;
        if (dropAsked_) return true;
        say("not saved: once more to leave it behind", true);
        dropAsked_ = true;
        return false;
    }
    void cycle(int dir) {
        const int at = place(ring_), n = static_cast<int>(ring_.size());
        if (at < 0 || n < 2) return say("nothing else belongs to this one");
        if (!mayGo()) return;
        const auto path = ring_[static_cast<size_t>((at + dir + n) % n)].path;
        model_->manifestEdit.path = path;
        load(path, -1);
    }
    void follow() {
        if (link_.empty()) return say("this line names no file");
        if (std::filesystem::path(link_).extension() != ".yml") {
            openInEditor(*model_, link_);
            return;
        }
        if (!mayGo()) return;
        auto& e = model_->manifestEdit;
        e.trail.push_back({doc_.path(), cur_});
        e.path = link_;
        load(e.path, -1);
    }
    void leave() {
        if (!mayGo()) return;
        if (doc_.held()) doc_.reread();
        auto& e = model_->manifestEdit;
        if (!e.trail.empty()) {
            const auto stop = e.trail.back();
            e.trail.pop_back();
            e.path = stop.path;
            return load(stop.path, stop.line);
        }
        model_->requestRoute(e.back);
        if (e.backToKindItem) {
            model_->detailFromKindList = true;
            model_->pageKindCycleRoute = true;  // keeps it over the route
        }
    }

    // ── changing it ──
    void say(std::string what, bool bad = false) {
        say_ = std::move(what);
        sayBad_ = bad;
        sayUntil_ = model::DashboardState::nowMs() + 4000;
    }
    void after(Doc::Saved how) {
        if (how == Doc::Saved::Failed) say(doc_.error(), true);
        else say_.clear();
        model_->manifestLookedAtMs = 0;  // the agent looks at once
        catalog::invalidateManifestCache();
        move(0);
    }
    bool did(bool ok, const char* otherwise) {
        if (ok) after(doc_.error().empty() ? Doc::Saved::Yes : Doc::Saved::Failed);
        else say(otherwise);
        return true;
    }
    const ManifestSetting* setting() const { return manifestSetting(doc_.kind(), doc_.at(cur_).path); }

    // Enter: what this line is there for.
    void act() {
        const auto& l = doc_.at(cur_);
        if (l.blank || l.comment || l.text) return type(true);
        if (l.item && !link_.empty()) return follow();
        if (doc_.choices(cur_).size() == 2) return step(1);
        if (doc_.value(cur_).empty() && doc_.blockEnd(cur_) > cur_ + 1) return startAdding();
        type(false);
    }
    // Left and right: the next word, or a little more.
    void step(int dir) {
        const auto& l = doc_.at(cur_);
        if (l.blank || l.comment || l.text) return;
        const auto v = ManifestCheck::lower(doc_.value(cur_));
        const auto words = doc_.choices(cur_);
        if (!words.empty()) {
            const auto it = std::find(words.begin(), words.end(), v);
            const int n = static_cast<int>(words.size());
            const int at = it == words.end() ? (dir > 0 ? -1 : n) : static_cast<int>(it - words.begin());
            return after(doc_.setValue(cur_, words[static_cast<size_t>((at + dir + n) % n)]));
        }
        const auto* s = setting();
        char* end = nullptr;
        const double was = std::strtod(v.c_str(), &end);
        if (v.empty() || *end || (s && s->is == ManifestSetting::Is::Text)) return;
        const auto dot = v.find('.');
        const bool whole = s ? s->is == ManifestSetting::Is::Whole : dot == std::string::npos;
        const size_t places = whole ? 0 : std::max<size_t>(1, dot == std::string::npos ? 1 : v.size() - dot - 1);
        double by = whole ? (std::fabs(was) >= 10000 ? 1000 : std::fabs(was) >= 1000 ? 100 : std::fabs(was) >= 100 ? 10 : 1) : std::pow(10., -static_cast<double>(places));
        char out[48];
        std::snprintf(out, sizeof out, "%.*f", static_cast<int>(places), std::max(0., was + dir * by));
        after(doc_.setValue(cur_, out));
    }
    void type(bool whole) {
        const auto& l = doc_.at(cur_);
        whole_ = whole || l.blank || l.comment;
        in_.value = whole_ ? doc_.text(cur_) : doc_.value(cur_);
        in_.end();
        typing_ = true;
    }
    void newLine() {
        const auto& l = doc_.at(cur_);
        const bool opens = !l.blank && !l.comment && !l.text && !l.item && doc_.value(cur_).empty();
        int indent = l.indent;
        if (opens) {
            indent += 2;
            for (int j = cur_ + 1; j < doc_.blockEnd(cur_); ++j)
                if (!doc_.at(j).blank) {
                    indent = doc_.at(j).indent;
                    break;
                }
        }
        const bool item = l.item || (opens && doc_.isList(cur_));
        fresh_ = true;
        lineAt_ = cur_;
        const int to = opens ? cur_ : std::max(cur_, doc_.blockEnd(cur_) - 1);
        in_.value = std::string(static_cast<size_t>(indent), ' ') + (item ? "- " : "");
        in_.end();
        whole_ = typing_ = true;
        insertAfter_ = to;
    }
    int lineAt_ = 0, insertAfter_ = 0;

    void commit() {
        typing_ = false;
        if (fresh_) {
            fresh_ = false;
            if (in_.value.find_first_not_of(" -") == std::string::npos) return;
            const auto how = doc_.insertAfter(insertAfter_, in_.value);
            cur_ = insertAfter_ + 1;
            return after(how);
        }
        after(whole_ ? doc_.setLine(cur_, in_.value) : doc_.setValue(cur_, in_.value));
    }
    bool typingKey(const inkcell::KeyEvent& e) {
        using inkcell::KeyCode;
        if (e.code == KeyCode::Escape) {
            typing_ = fresh_ = false;
            return true;
        }
        if (e.code == KeyCode::Enter) {
            commit();
            return true;
        }
        if (e.code == KeyCode::Character && e.ctrl() && e.ch == 'u') {
            in_.value.clear();
            in_.cursor = 0;
            return true;
        }
        if (e.code == KeyCode::Character && e.ctrl() && e.ch == 'w') {
            while (in_.cursor > 0 && in_.value[static_cast<size_t>(in_.cursor - 1)] == ' ') in_.backspace();
            while (in_.cursor > 0 && in_.value[static_cast<size_t>(in_.cursor - 1)] != ' ') in_.backspace();
            return true;
        }
        in_.handle_key(e);
        return true;
    }

    void startAdding() {
        offers_ = model::offersAt(doc_, cur_, model_->dashboard.manifestDir);
        if (offers_.empty()) return say("nothing left to add here");
        adding_ = true;
        filter_.clear();
        pick_ = 0;
        refilter();
    }
    void refilter() {
        shown_.clear();
        const auto want = ManifestCheck::lower(filter_);
        for (int where : {0, 1})  // by name first, then by what it says
            for (const auto& o : offers_) {
                const bool name = ManifestCheck::lower(o.label).find(want) != std::string::npos;
                const bool text = ManifestCheck::lower(o.about).find(want) != std::string::npos;
                if (where == 0 ? name : text && !name) shown_.push_back(o);
            }
        pick_ = std::max(0, std::min(pick_, static_cast<int>(shown_.size()) - 1));
    }
    bool addingKey(const inkcell::KeyEvent& e) {
        using inkcell::KeyCode;
        const int n = static_cast<int>(shown_.size());
        if (e.code == KeyCode::Escape) adding_ = false;
        else if (e.code == KeyCode::ArrowDown || e.code == KeyCode::Tab || (e.ctrl() && (e.ch == 'j' || e.ch == 'n'))) pick_ = n ? (pick_ + 1) % n : 0;
        else if (e.code == KeyCode::ArrowUp || e.code == KeyCode::BackTab || (e.ctrl() && (e.ch == 'k' || e.ch == 'p'))) pick_ = n ? (pick_ + n - 1) % n : 0;
        else if (e.code == KeyCode::Backspace) {
            if (filter_.empty()) adding_ = false;
            else {
                do filter_.pop_back();
                while (!filter_.empty() && (static_cast<unsigned char>(filter_.back()) & 0xc0) == 0x80);
                refilter();
            }
        } else if (e.code == KeyCode::Enter) {
            if (n) put(shown_[static_cast<size_t>(pick_)]);
        } else if (e.printable() && !e.ctrl()) {
            filter_ += e.utf8();
            pick_ = 0;
            refilter();
        }
        return true;
    }
    void put(const model::ManifestOffer& o) {
        adding_ = false;
        int line = cur_;
        if (!o.kind.empty()) {
            int list = doc_.find(o.path);
            if (list < 0) after(doc_.add(o.path, "", &list));
            after(doc_.addItem(list, o.value, &line));
            move(line - cur_);
            return;
        }
        after(doc_.add(o.path, o.value, &line));
        move(line - cur_);
        if (doc_.choices(cur_).empty() && doc_.at(cur_).path == o.path) type(false);
    }
    void copyPath() {
        const auto copied = chat::copyText(doc_.path(), "/tmp/leviathan-yank.txt");
        say(copied.copied ? "copied the path" : "the path is in " + copied.destination);
    }

    // ── drawing ──
    void drawHeader(inkcell::Surface& s, inkcell::Rect p) const {
        components::PageChrome pc;
        pc.kind = doc_.kind().empty() ? "file" : doc_.kind();
        pc.name = doc_.name().empty() ? std::filesystem::path(doc_.path()).filename().string() : doc_.name();
        pc.sub = shortPath(doc_.path());
        for (auto it = model_->manifestEdit.trail.rbegin(); it != model_->manifestEdit.trail.rend(); ++it)
            pc.sub = std::filesystem::path(it->path).parent_path().filename().string() + " › " + pc.sub;
        // Of the open sessions: how many use this file, and run what it says now.
        int use = 0, live = 0;
        const auto open = model_->live ? model_->live->agents() : std::vector<OpenAgent>{{model_->rootAgent, nullptr, true}};
        for (const auto& o : open) {
            std::string text;
            if (!o.agent || !o.agent->manifestGood(doc_.path(), text)) continue;
            ++use;
            live += text == doc_.saved();
        }
        if (doc_.held()) {
            pc.status = doc_.broken() ? "not saved" : "not saved yet";
            pc.statusSt = theme::red();
        } else if (use) {
            pc.status = live == use ? (use > 1 ? "● live in " + std::to_string(use) + " sessions" : "● live") : live ? "live in " + std::to_string(live) + " of " + std::to_string(use) + " sessions" : "live at the next step";
            pc.statusSt = live == use ? theme::green() : theme::amber();
        } else {
            pc.status = "saved";
            pc.statusSt = theme::dim();
        }
        // The bar of the other pages counts their ring; this one has its own.
        int lim = theme::inkRight(s, p.right(), p.y, pc.status, pc.statusSt, p.x + 20) - 3;
        if (const int at = place(ring_); at >= 0 && p.w >= 60)
            lim = theme::inkRight(s, lim, p.y, std::to_string(at + 1) + " of " + std::to_string(ring_.size()), theme::dim(), p.x + 20) - 3;
        const int x = theme::inkFit(s, p.x, p.y, lim - p.x, pc.name, theme::bright()) + 2;
        theme::inkFit(s, x, p.y, lim - x, pc.kind, theme::kindAccent(pc.kind, false));
        theme::inkFit(s, p.x, p.y + 1, p.w, say_.empty() ? pc.sub : say_, say_.empty() ? theme::dim() : sayBad_ ? theme::red() : theme::text());
    }
    static std::string shortPath(const std::string& path) {
        const char* home = std::getenv("HOME");
        std::error_code ec;
        const auto cwd = std::filesystem::current_path(ec).string();
        if (!ec && path.rfind(cwd + "/", 0) == 0) return path.substr(cwd.size() + 1);
        if (home && *home && path.rfind(std::string(home) + "/", 0) == 0) return "~" + path.substr(std::string(home).size());
        return path;
    }

    const ManifestIssue* issueAt(int line) const {
        for (const auto& i : doc_.issues())
            if (i.line == line + 1 && i.file == doc_.path()) return &i;
        return nullptr;
    }
    void drawLines(inkcell::Surface& s, inkcell::Rect r) const {
        page_ = std::max(1, r.h - 2);
        const int margin = std::min(3, r.h / 4);
        const int n = doc_.size() + (typing_ && fresh_ ? 1 : 0);
        if (cur_ < top_ + margin) top_ = std::max(0, cur_ - margin);
        int below = 0;  // rows that the findings take on the way down
        for (int i = top_; i <= cur_; ++i) below += issueAt(i) != nullptr;
        if (cur_ + below >= top_ + r.h - margin) top_ = std::max(0, std::min(cur_ + below - r.h + margin + 1, n - 1));
        if (n <= r.h) top_ = 0;
        const int numW = static_cast<int>(std::to_string(n).size());
        const int x0 = r.x + numW + 2;
        rows_.clear();
        int y = r.y;
        for (int i = top_; i < doc_.size() && y < r.bottom(); ++i) {
            const bool here = i == cur_ && !(typing_ && fresh_);
            const auto* issue = issueAt(i);
            rows_.push_back({y, i});
            if (i == static_cast<int>(std::lround(glide_)) && !(typing_ && fresh_)) theme::lift(s, {r.x - 1, y, r.w + 1, 1}, 1.f, adding_ ? .06f : .13f);
            theme::inkRight(s, r.x + numW, y, std::to_string(i + 1), issue ? theme::red() : here ? theme::text() : theme::dim());
            if (here && typing_) drawInput(s, x0, y, r.right() - x0);
            else drawLine(s, x0, y, r.right() - x0, i);
            ++y;
            if (issue && y < r.bottom() && !(here && typing_)) {
                const int in = x0 + std::min(doc_.at(i).indent, r.w / 3);
                theme::inkFit(s, in, y++, r.right() - in, issue->text, doc_.blocks(*issue) ? theme::red() : theme::amber());
            }
            if (typing_ && fresh_ && i == insertAfter_ && y < r.bottom()) {
                theme::lift(s, {r.x - 1, y, r.w + 1, 1});
                theme::inkRight(s, r.x + numW, y, "+", theme::text());
                drawInput(s, x0, y++, r.right() - x0);
            }
        }
        if (top_ > 0) theme::inkRight(s, r.right(), r.y, "↑", theme::dim());
        if (!rows_.empty() && rows_.back().second + 1 < doc_.size()) theme::inkRight(s, r.right(), r.bottom() - 1, "↓", theme::dim());
    }
    void drawLine(inkcell::Surface& s, int x, int y, int w, int i) const {
        const auto& t = doc_.text(i);
        const auto& l = doc_.at(i);
        if (l.blank) return;
        if (l.comment) return void(theme::inkFit(s, x, y, w, t, theme::italic_dim()));
        if (l.text) return void(theme::inkFit(s, x, y, w, t, theme::muted()));
        int left = w;
        auto put = [&](const std::string& part, inkcell::Style st) {
            if (part.empty() || left <= 0) return;
            const int to = theme::inkFit(s, x, y, left, part, st);
            left -= to - x;
            x = to;
        };
        const auto v = doc_.value(i);
        const auto head = t.substr(0, l.at);
        const auto key = l.key.empty() ? std::string::npos : head.rfind(l.key);
        if (key == std::string::npos) {
            put(head, theme::dim());
        } else {
            put(head.substr(0, key), theme::dim());
            put(l.key, l.indent == 0 ? theme::bright() : theme::text());
            put(head.substr(key + l.key.size()), theme::dim());
        }
        const auto* set = manifestSetting(doc_.kind(), l.path);
        const bool bad = set && !v.empty() && !ManifestCheck::wrong(*set, v).empty();
        const bool number = !v.empty() && v.find_first_not_of("0123456789.-") == std::string::npos;
        const auto kind = model::importKind(l.path);
        put(v, bad ? theme::red() : l.key == "kind" ? theme::kindAccent(ManifestCheck::lower(v), false)
               : !kind.empty() && l.item ? theme::kindAccent(kind, false)
               : number || v == "true" || v == "false" ? theme::amber_soft() : theme::cyan_soft());
        put(t.substr(std::min(l.end, t.size())), theme::italic_dim());
    }
    void drawInput(inkcell::Surface& s, int x, int y, int w) const {
        const std::string head = whole_ ? "" : doc_.text(cur_).substr(0, doc_.at(cur_).at);
        x = theme::inkFit(s, x, y, w, head + (!head.empty() && head.back() != ' ' ? " " : ""), theme::dim());
        w -= inkcell::text::display_width(head);
        // What is typed stays in view: cut on the left as the cursor moves right.
        size_t from = 0;
        const auto cur = static_cast<size_t>(std::min<int>(in_.cursor, static_cast<int>(in_.value.size())));
        auto width = [&](size_t a, size_t b) { return inkcell::text::display_width(in_.value.substr(a, b - a)); };
        while (from < cur && width(from, cur) > std::max(4, w - 4)) from += inkcell::text::utf8_codepoint_len(static_cast<unsigned char>(in_.value[from]));
        const auto* set = whole_ ? nullptr : setting();
        const bool bad = set && !in_.value.empty() && !ManifestCheck::wrong(*set, in_.value).empty();
        const auto st = bad ? theme::red() : theme::bright();
        theme::inkFit(s, x, y, w, in_.value.substr(from), st);
        const int cx = x + width(from, cur);
        const size_t len = cur < in_.value.size() ? static_cast<size_t>(inkcell::text::utf8_codepoint_len(static_cast<unsigned char>(in_.value[cur]))) : 0;
        auto on = theme::bright();
        std::swap(on.fg, on.bg);
        s.put({cx, y}, len ? in_.value.substr(cur, len) : " ", on);
    }

    // What the marked line means.
    void drawSide(inkcell::Surface& s, inkcell::Rect r) const {
        int y = r.y;
        auto line = [&](const std::string& t, inkcell::Style st) {
            if (y < r.bottom()) theme::inkFit(s, r.x, y, r.w, t, st);
            ++y;
        };
        auto wrapped = [&](const std::string& t, inkcell::Style st) {
            for (const auto& l : chat::wrapWordsLossless(t, r.w)) line(l, st);
        };
        if (adding_) return drawOffers(s, r);
        const auto& l = doc_.at(cur_);
        if (typing_ && whole_) {
            line(fresh_ ? "new line" : "the whole line", theme::dim());
            return;
        }
        if (l.blank || l.comment) return drawRing(s, r, y);
        auto at = crumbs(l.path);
        while (inkcell::text::display_width(at) > r.w && at.find(" › ") != std::string::npos)
            at = "… › " + at.substr(at.find(" › ", at.rfind("… › ", 0) == 0 ? std::string("… › ").size() : 0) + std::string(" › ").size());
        line(at, theme::dim());
        const auto* set = setting();
        if (set) wrapped(set->about, theme::text());
        else if (const auto about = ownWords(l.path); !about.empty()) wrapped(about, theme::text());
        if (typing_ && set) {
            if (const auto why = in_.value.empty() ? std::string() : ManifestCheck::wrong(*set, in_.value); !why.empty()) wrapped(l.key + " " + why, theme::red());
        }
        if (const auto words = doc_.choices(cur_); !words.empty()) {
            ++y;
            const auto v = ManifestCheck::lower(typing_ ? in_.value : doc_.value(cur_));
            for (const auto& w : words) line((w == v ? "● " : "  ") + w, w == v ? theme::bright() : theme::muted());
        }
        if (!link_.empty()) {
            ++y;
            std::string about;
            for (const auto& c : ring_)
                if (catalog::absPath(c.path) == catalog::absPath(link_)) about = c.kind + "  ";
            line("→ " + about + shortPath(link_), theme::cyan_soft());
            if (const auto sum = summaryOf(link_); !sum.empty()) wrapped(sum, theme::muted());
        }
        // What is wrong on this line stands under it; the rest would be missed.
        size_t other = 0;
        for (const auto& i : doc_.issues()) other += i.line != cur_ + 1 || i.file != doc_.path();
        if (other) {
            ++y;
            size_t n = 0;
            for (const auto& i : doc_.issues()) {
                if (i.line == cur_ + 1 && i.file == doc_.path()) continue;
                if (++n > 4) break;
                line((i.line ? std::to_string(i.line) + "  " : "") + i.text, doc_.blocks(i) ? theme::red() : theme::amber());
            }
        }
        drawRing(s, r, y);
    }
    // The agent and what it owns, with this one marked: what Ctrl-J/K walks.
    void drawRing(inkcell::Surface& s, inkcell::Rect r, int from) const {
        const int n = static_cast<int>(ring_.size()), at = place(ring_);
        const int rows = std::min(n, std::min(r.h / 2, r.bottom() - from - 1));
        if (at < 0 || n < 2 || rows < 3) return;
        const int top = std::max(0, std::min(at - rows / 2, n - rows));
        for (int i = top; i < top + rows; ++i) {
            const auto& c = ring_[static_cast<size_t>(i)];
            const int y = r.bottom() - rows + i - top;
            if (i == at) theme::lift(s, {r.x - 1, y, r.w + 1, 1}, 1.f, .09f);
            const int to = theme::inkFit(s, r.x + (i ? 2 : 0), y, r.w - 2, c.name, i == at ? theme::bright() : theme::muted());
            if (i == 0 || ring_[static_cast<size_t>(i - 1)].kind != c.kind || i == top) theme::inkRight(s, r.right(), y, c.kind, theme::kindAccent(c.kind, false), to + 2);
        }
    }
    void drawOffers(inkcell::Surface& s, inkcell::Rect r) const {
        int x = theme::inkFit(s, r.x, r.y, r.w, "add  ", theme::dim());
        x = theme::inkFit(s, x, r.y, r.right() - x - 1, filter_, theme::bright());
        auto on = theme::bright();
        std::swap(on.fg, on.bg);
        s.put({x, r.y}, " ", on);
        theme::inkRight(s, r.right(), r.y, std::to_string(shown_.size()), theme::dim(), x + 2);
        const int about = r.h > 8 ? 3 : 1, rows = std::max(1, r.h - 2 - about);
        const int n = static_cast<int>(shown_.size());
        const int top = std::max(0, std::min(pick_ - rows / 2, n - rows));
        for (int i = top; i < n && i < top + rows; ++i) {
            const int y = r.y + 1 + (r.h > 8) + i - top;
            if (y >= r.bottom()) break;
            if (i == pick_) theme::lift(s, {r.x - 1, y, r.w + 1, 1});
            const auto& o = shown_[static_cast<size_t>(i)];
            const auto dot = o.kind.empty() ? o.label.rfind('.') : std::string::npos;
            const std::string leaf = dot == std::string::npos ? o.label : o.label.substr(dot + 1);
            const int to = theme::inkFit(s, r.x, y, r.w, leaf, i == pick_ ? theme::bright() : theme::text());
            if (!o.kind.empty()) theme::inkRight(s, r.right(), y, o.kind, theme::kindAccent(o.kind, false), to + 2);
            else if (dot != std::string::npos) theme::inkRight(s, r.right(), y, crumbs(o.label.substr(0, dot)), theme::dim(), to + 2);
        }
        if (n && r.h > 8) {
            int y = r.bottom() - about + 1;
            for (const auto& l : chat::wrapWordsLossless(shown_[static_cast<size_t>(pick_)].about, r.w))
                if (y < r.bottom()) theme::inkFit(s, r.x, y++, r.w, l, theme::muted());
        }
    }
    static std::string crumbs(const std::string& path) {
        std::string out;
        for (size_t i = 0; i < path.size(); ++i) out += path[i] == '.' ? " › " : path.substr(i, 2) == "[]" ? (++i, "") : std::string(1, path[i]);
        return out;
    }
    // A parameter's own description, in a schema.
    std::string ownWords(const std::string& path) const {
        if (doc_.at(cur_).key == "description" || doc_.at(cur_).item) return {};
        for (int i = cur_ + 1; i < doc_.blockEnd(cur_); ++i)
            if (doc_.at(i).path == path + ".description") return doc_.value(i);
        return {};
    }
    std::string summaryOf(const std::string& path) const {
        for (const auto& e : model_->dashboard.manifests)
            if (catalog::absPath(e.path) == catalog::absPath(path)) return e.summary;
        return {};
    }

    components::HelpSheet helpSheet() const {
        components::HelpSheet h;
        const auto& l = doc_.at(cur_);
        h.title = l.key.empty() ? (l.item ? doc_.value(cur_) : "Line " + std::to_string(cur_ + 1)) : l.key;
        h.about = doc_.name();
        const auto words = doc_.choices(cur_);
        if (!link_.empty()) h.key(l.item ? "Enter / f" : "f", "Open what it names");
        if (words.size() == 2) h.key("Enter", "Switch it");
        else if (link_.empty() || !l.item) h.key("Enter", "Change it");
        h.key("h / l", words.empty() ? "Less, more" : "Previous, next word").key("i", "Type the value").key("c", "Type the whole line")
            .key("J / K", "Move it down, up").key("d d", "Delete it", "with what hangs under it");
        h.group("This file").key("a", "Add", "a setting, or a module in an import").key("o", "New line").key("u", "Undo", "also from earlier days")
            .key("Ctrl-R", "Redo").key("E", "Your editor", "at this line").key("y", "Copy its path");
        h.group("Move").key("j / k", "Move").key("[ / ]", "Previous, next block").key("g g / G", "Top, end").key("Ctrl-U / D", "Half a page");
        h.group("Go to").key("Ctrl-J / K", "Previous, next manifest", "of the same agent").key("Esc", model_->manifestEdit.trail.empty() ? "Back" : "Back to where it is named").key("m", "Hub");
        return h;
    }
};

}  // namespace leviathan::ui::scenes
