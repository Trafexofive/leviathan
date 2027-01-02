#pragma once
// One workflow: its runs, its steps and what the selected one did. State is
// ui/workflow/view.hpp, drawing ui/workflow/page.hpp; here are the keys. A key
// added to on_key() belongs in helpSheet() in the same change.

#include <algorithm>
#include <cstring>
#include <string>

#include "base_scene.hpp"
#include "manifest_debug_action.hpp"
#include "src/manifest/agent_catalog.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "src/ui/components/cmd_palette.hpp"
#include "src/ui/components/page_chrome.hpp"
#include "src/ui/model/section_help.hpp"
#include "src/ui/model/ui_prefs.hpp"
#include "src/ui/theme/motion.hpp"
#include "src/ui/workflow/page.hpp"
#include "src/workflows/runner.hpp"
#include "src/workflows/value.hpp"

namespace leviathan::ui::scenes {

class WorkflowScene final : public BaseScene {
   public:
    using BaseScene::BaseScene;
    std::string name() const override { return "Workflow"; }

    void on_enter() override {
        BaseScene::on_enter();
        model_->composer.focused = false;
        model_->timelineFocus = false;
        model_->helpVisible = false;
        model_->status = "ready";
        if (!model_->pageKindList) sync(true);
    }

    void on_tick(inkcell::Tick t) override {
        BaseScene::on_tick(t);
        if (model_->pageKindList) return;
        sync(false);
        auto& v = page_.view;
        bool changed = v.tick(gfx::nowSeconds());
        if (!v.now.id.empty() && v.now.live()) changed = model_->workflowRuns.said(v.now.id, v.said) || changed;
        if (t.clock && (changed || page_.animating() || v.form.open)) t.clock->mark();
    }

    bool on_key(const inkcell::KeyEvent& e) override {
        using inkcell::KeyCode;
        if (askKey(e)) return true;
        if (jumpKey(e)) return true;
        if (helpFirst(e)) return true;
        const bool plain = e.code == KeyCode::Character && !e.ctrl();
        const char ch = plain ? e.ch : 0;
        if (model_->manifestDebugOpen) return false;
        if (!model_->pageKindList && page_.view.form.open) return formKey(e);
        if (paletteKey(e)) return true;
        if (e.ctrl() && e.code == KeyCode::Character && e.ch && std::strchr("jJkK", e.ch))
            return model_->cycleManifestPage(e.ch == 'j' || e.ch == 'J' ? -1 : 1);
        if (ch == '?' || (e.code == KeyCode::Function && e.function == 1)) { showHelp(); return true; }
        if (model_->pageKindList) return listKey(e, ch);

        auto& v = page_.view;
        const double now = gfx::nowSeconds();
        const int dx = e.code == KeyCode::ArrowLeft || ch == 'h' ? -1 : e.code == KeyCode::ArrowRight || ch == 'l' ? 1 : 0;
        const int dy = e.code == KeyCode::ArrowUp || ch == 'k' ? -1 : e.code == KeyCode::ArrowDown || ch == 'j' ? 1 : 0;
        if (dx || dy) { move(dx, dy); return true; }
        switch (e.code) {
            case KeyCode::Tab:
            case KeyCode::BackTab:
                if (!v.whole) v.pane = static_cast<flow::Pane>((static_cast<int>(v.pane) + (e.code == KeyCode::BackTab || e.shift() ? 2 : 1)) % 3);
                return true;
            case KeyCode::Enter:
                if (v.pane == flow::Pane::Runs) v.pane = flow::Pane::Graph;
                else if (waits() && v.now.look(v.selected) == flow::Look::Wait) v.openAnswerForm(now);
                else { v.whole = !v.whole; v.scroll = 0; }
                return true;
            case KeyCode::Escape:
            case KeyCode::Backspace:
                // One layer at a time. A run goes on when its page closes.
                if (!v.planned.empty()) { v.planned.clear(); v.scroll = 0; }
                else if (v.whole) v.whole = false;
                else if (v.comparing) v.compare();
                else leave();
                return true;
            case KeyCode::PageUp: scroll(-page_.pageRows()); return true;
            case KeyCode::PageDown: scroll(page_.pageRows()); return true;
            default: break;
        }
        switch (ch) {
            case 'g': case 'G': ends(ch == 'G'); return true;
            case '[': page_.items(-1); return true;
            case ']': page_.items(1); return true;
            case 'r': run(now); return true;
            case 'R': resume(""); return true;
            case 'f': resume(v.selected); return true;
            case 'd': dryRun(); return true;
            case 'x': stop(); return true;
            case 'a':
                if (waits()) v.openAnswerForm(now);
                else say(v.now.live() && v.now.look(v.selected) == flow::Look::Wait ? "its question is on the card (Alt-0)" : "nothing is waiting for you here");
                return true;
            case 'c':
                v.compare();
                if (!v.comparing && v.run >= 0 && v.run + 1 >= static_cast<int>(v.runs.size())) say("there is no earlier run to compare with");
                return true;
            case 'v': case 'V':
                page_.setShape(static_cast<flow::Shape>((static_cast<int>(v.shape) + (ch == 'v' ? 1 : 2)) % 3), now);
                model_->dashboard.workflowShape = static_cast<int>(v.shape);
                persistUiPrefs(*model_);
                say(flow::shapeName(v.shape));
                return true;
            case 'y': case 'Y': copy(ch == 'Y'); return true;
            case 'I': return openManifestDebugForPath(model_.get(), v.path, "workflow");
            case 'm': model_->requestRoute(PendingRoute::Main); return true;
            case 'q': model_->requestRoute(PendingRoute::Quit); return true;
            default: return false;
        }
    }

    void draw(inkcell::Surface& surface) const override {
        const auto ask = askOverlay(surface);
        if (layout::render_min_size_notice(surface)) return;
        auto p = layout::page(surface);
        p.y += model_->routeEntryLift();
        theme::stage(surface);
        {
            theme::Glass glass(surface, surface.bounds());
            if (model_->pageKindList) components::drawKindListPage(surface, p, *model_, "workflow", "WORKFLOWS");
            else {
                page_.motion.still = motion::level() == 0;
                page_.notice = model_->dashboard.noticeExpireAtMs > 0 ? model_->dashboard.notice : "";
                page_.draw(surface, p, gfx::nowSeconds());
            }
        }
        if (model_->cmdPalette.open || model_->cmdPalette.closing)
            components::drawCmdPalette(surface, surface.bounds(), model_->cmdPalette);
        if (model_->helpVisible)
            chat::drawHelpOverlay(surface, p, helpSheet(), model::helpOpenElapsed(model_->helpOpenedAtMs));
    }

    components::HelpSheet helpSheet() const {
        components::HelpSheet h;
        if (model_->pageKindList) {
            h.title = "Workflows";
            h.about = "of " + (model_->agentName.empty() ? std::string("this agent") : model_->agentName);
            h.key("j / k", "Move").key("Enter", "Open").key("Backspace", "Back to the chat").key("Esc / m", "Hub");
            h.group("Anywhere").key("Ctrl-J / K", "Previous, next kind").key("Ctrl-P", "Commands");
            return h;
        }
        const auto& v = page_.view;
        h.title = v.file ? v.file->name : "Workflow";
        h.about = "workflow";
        const auto* s = v.step(v.selected);
        const auto look = v.now.look(v.selected);
        if (s) {
            h.group(s->title.empty() ? s->id : s->title);
            h.key("Enter", look == flow::Look::Wait ? "Answer it" : v.whole ? "Back to the page" : "Read all of it");
            if (v.now.items(v.selected).size() > 1) h.key("[ / ]", "Previous, next round or item");
            if (!v.now.id.empty() && !v.now.live()) h.key("f", "Run again from here", "what came before is kept");
            h.key("y", "Copy its answer").key("Y", "Copy what it was given");
        }
        h.group("Run").key("r", "Start one", v.runs.empty() ? "" : "with the last input filled in").key("d", "Dry run", "what would happen, calling nothing");
        if (waits()) h.key("a", "Answer", v.now.info.meta["waiting"]["ask"].asString());
        if (v.now.live()) h.key("x", "Stop it", "it can be taken on later");
        else if (!v.now.id.empty() && v.now.info.status != "succeeded") h.key("R", "Take it on", "from the step that failed");
        if (v.run >= 0) h.key("c", v.comparing ? "Stop comparing" : "Compare", "with the run before it");
        h.group("Page").key("h j k l", "Move").key("Tab", "Runs, steps, details").key("g / G", "First, last")
            .key("PgUp / PgDn", "Scroll the details").key("v / V", "Flow, timeline, outline").key("I", "Check the file", "parsing, ownership, git")
            .key("Esc", "Back", "a run goes on without the page");
        helpOpenSessions(h);
        h.group("Anywhere").key("Ctrl-J / K", "Previous, next kind").key("Ctrl-P", "Commands").key("m", "Hub").key("q", "Quit");
        return h;
    }

    // For tests.
    flow::Page& page() { return page_; }

   private:
    mutable flow::Page page_;

    void say(const std::string& text) { model_->dashboard.flashNotice(text); }
    bool waits() const { return page_.view.now.info.status == "waiting" && page_.view.now.info.meta["waiting"].isObject(); }

    void sync(bool entered) {
        auto& v = page_.view;
        const std::string& want = model_->activeWorkflowManifestPath;
        v.shape = static_cast<flow::Shape>(std::max(0, std::min(2, model_->dashboard.workflowShape)));
        if (want != v.path) {
            v.open(want);
            page_.motion = {};
            page_.graphKey.clear();
        } else if (entered && !v.now.live()) {
            v.tick(0);
            if (!v.runs.empty() && v.runs[0].id != v.now.id && v.runs[0].status == "running") v.pick(0);
        }
        if (model_->openWorkflowForm) {
            model_->openWorkflowForm = false;
            run(gfx::nowSeconds());
        }
    }

    void leave() {
        if (model_->detailFromKindList) {
            model_->detailFromKindList = false;
            model_->pageKindList = true;
            return;
        }
        model_->requestRoute(PendingRoute::Main);
    }

    void move(int dx, int dy) {
        auto& v = page_.view;
        if (v.whole || v.pane == flow::Pane::Step || !v.planned.empty()) {
            if (dy) scroll(dy);
            else if (dx < 0 && !v.whole) { v.planned.clear(); v.pane = flow::Pane::Graph; }
            return;
        }
        if (v.pane == flow::Pane::Runs) {
            if (dy) v.pick(v.run + dy);
            else if (dx > 0) v.pane = flow::Pane::Graph;
            return;
        }
        page_.step(dx, dy);
    }

    void scroll(int by) {
        auto& v = page_.view;
        v.scroll = std::max(0, std::max(0, v.scroll) + by);
    }

    void ends(bool last) {
        auto& v = page_.view;
        if (v.whole || v.pane == flow::Pane::Step) v.scroll = last ? 1 << 20 : 0;
        else if (v.pane == flow::Pane::Runs) v.pick(last ? static_cast<int>(v.runs.size()) - 1 : -1);
        else { v.selected = last ? flow::kOut : flow::kIn; v.item = -1; v.scroll = 0; }
    }

    // ── Runs ──

    void begin(flow::Start s) {
        auto& v = page_.view;
        s.path = v.path;
        s.provider = model_->agentProvider;
        s.model = model_->agentModel;
        // Its questions go to the session in front now: Alt-0 finds them from anywhere.
        s.ask = [b = model_->bridge](const Json::Value& q) { return b->requestAsk(q); };
        s.hush = [b = model_->bridge] { b->cancelAsk(); };
        const bool again = !s.resume.empty();
        if (const std::string why = model_->workflowRuns.start(std::move(s)); !why.empty()) { say(why); return; }
        v.form.open = false;
        v.planned.clear();
        v.said.clear();
        v.pane = flow::Pane::Graph;
        if (again) v.watch();
        else v.followNext();
    }

    void run(double now) {
        auto& v = page_.view;
        if (!v.file || !v.file->valid()) { say("the file does not load, so it cannot run"); return; }
        v.openRunForm(now);
        if (v.form.fields.empty() || (model_->dashboard.workflowForm == 1 && v.form.valid())) submit();
    }

    void submit() {
        auto& f = page_.view.form;
        f.check();
        if (!f.valid()) {
            for (size_t i = 0; i < f.fields.size(); ++i)
                if (!f.fields[i].error.empty()) { f.at = static_cast<int>(i); f.cursor = f.fields[i].text.size(); break; }
            return;
        }
        flow::Start s;
        if (f.what == flow::Form::For::Run) s.input = f.values();
        else {
            const Json::Value& w = page_.view.now.info.meta["waiting"];
            const Json::Value got = f.values();
            s.resume = page_.view.now.id;
            s.answers[w["step"].asString()] = f.fields.size() == 1 && f.fields[0].name == "answer" ? got["answer"] : got;
        }
        begin(std::move(s));
    }

    void resume(const std::string& from) {
        auto& v = page_.view;
        if (v.now.id.empty()) { say("pick a run first"); return; }
        if (v.now.live()) { say("it is still running"); return; }
        if (waits() && from.empty()) { v.openAnswerForm(gfx::nowSeconds()); return; }
        if (from.empty() && v.now.info.status == "succeeded") { say("it finished: f runs it again from a step, r starts a new one"); return; }
        if (!from.empty() && !v.step(from)) { say("pick a step first"); return; }
        flow::Start s;
        s.resume = v.now.id;
        s.from = from;
        begin(std::move(s));
    }

    void stop() {
        const auto& v = page_.view;
        if (!v.now.live()) { say("it is not running"); return; }
        workflows::requestStop(v.now.id);  // whoever started it
        model_->workflowRuns.stop(v.path);
        say("stopping");
    }

    void dryRun() {
        auto& v = page_.view;
        if (!v.file || !v.file->valid()) return;
        Json::Value input(Json::objectValue);
        if (v.now.info.meta["input"].isObject()) input = v.now.info.meta["input"];
        v.planned = workflows::planText(*v.file, input);
        v.scroll = 0;
        v.pane = flow::Pane::Step;
    }

    void copy(bool given) {
        const auto& v = page_.view;
        std::string text;
        if (const auto* st = v.now.at(v.selected, v.item)) text = flow::prettyValue(given ? st->given : st->record);
        else if (v.selected == flow::kIn) text = flow::prettyValue(v.now.info.meta["input"]);
        else if (v.selected == flow::kOut) text = flow::prettyValue(v.now.info.meta["output"]);
        if (text.empty()) { say("nothing to copy"); return; }
        const auto r = chat::copyText(text, "/tmp/leviathan-yank.txt");
        say(r.copied ? "copied" : "no clipboard here, so it is in " + r.destination);
    }

    // ── Keys of the things on top ──

    bool formKey(const inkcell::KeyEvent& e) {
        using inkcell::KeyCode;
        auto& f = page_.view.form;
        const int n = static_cast<int>(f.fields.size());
        flow::Field* x = f.at < n ? &f.fields[static_cast<size_t>(f.at)] : nullptr;
        auto go = [&](int to) {
            f.at = std::max(0, std::min(n, to));
            f.cursor = f.at < n ? f.fields[static_cast<size_t>(f.at)].text.size() : 0;
        };
        auto choose = [&](int by) {
            const auto& c = x->choices;
            const int m = static_cast<int>(c.size());
            const int at = static_cast<int>(std::find(c.begin(), c.end(), x->text) - c.begin());
            x->text = c[static_cast<size_t>(at >= m ? (by > 0 ? 0 : m - 1) : (at + by + m) % m)];
            f.check();
        };
        switch (e.code) {
            case KeyCode::Escape: f.open = false; return true;
            case KeyCode::Tab: go(f.at + (e.shift() ? -1 : 1)); return true;
            case KeyCode::BackTab: go(f.at - 1); return true;
            case KeyCode::ArrowDown: go(f.at + 1); return true;
            case KeyCode::ArrowUp: go(f.at - 1); return true;
            case KeyCode::Enter:
                // With one thing to fill in there is nothing to walk to.
                if (!x || n == 1) submit();
                else go(f.at + 1);
                return true;
            default: break;
        }
        if (!x) return true;
        if (!x->choices.empty()) {
            if (e.code == KeyCode::ArrowLeft || (e.code == KeyCode::Character && e.ch == 'h')) choose(-1);
            else if (e.code == KeyCode::ArrowRight || (e.code == KeyCode::Character && (e.ch == 'l' || e.ch == ' '))) choose(1);
            else if (e.code == KeyCode::Character && e.ch >= '1' && e.ch <= '9' && e.ch - '1' < static_cast<int>(x->choices.size())) {
                x->text = x->choices[static_cast<size_t>(e.ch - '1')];
                f.check();
            } else if (e.code == KeyCode::Backspace && !x->required) { x->text.clear(); f.check(); }
            return true;
        }
        std::string& t = x->text;
        f.cursor = std::min(f.cursor, t.size());
        auto back = [&](size_t at) { while (at > 0 && (static_cast<unsigned char>(t[--at]) & 0xC0) == 0x80) {} return at; };
        auto ahead = [&](size_t at) { if (at < t.size()) ++at; while (at < t.size() && (static_cast<unsigned char>(t[at]) & 0xC0) == 0x80) ++at; return at; };
        if (e.code == KeyCode::ArrowLeft) f.cursor = back(f.cursor);
        else if (e.code == KeyCode::ArrowRight) f.cursor = ahead(f.cursor);
        else if (e.code == KeyCode::Home) f.cursor = 0;
        else if (e.code == KeyCode::End) f.cursor = t.size();
        else if (e.code == KeyCode::Backspace) { const size_t at = back(f.cursor); t.erase(at, f.cursor - at); f.cursor = at; }
        else if (e.code == KeyCode::Delete) t.erase(f.cursor, ahead(f.cursor) - f.cursor);
        else if (e.ctrl() && e.code == KeyCode::Character && (e.ch == 'u' || e.ch == 'U')) { t.clear(); f.cursor = 0; }
        else if (e.code == KeyCode::Paste || (e.printable() && !e.ctrl())) {
            std::string c = e.utf8();
            for (char& k : c) if (static_cast<unsigned char>(k) < 32) k = ' ';
            t.insert(f.cursor, c);
            f.cursor += c.size();
        }
        f.check();
        return true;
    }

    bool paletteKey(const inkcell::KeyEvent& e) {
        using inkcell::KeyCode;
        if (model_->cmdPalette.open && !model_->cmdPalette.closing) {
            std::string action;
            if (!components::handleCmdPaletteKey(model_->cmdPalette, e, &action)) return false;
            if (action == "nav.main") model_->requestRoute(PendingRoute::Main);
            else if (action == "sys.quit") model_->requestRoute(PendingRoute::Quit);
            else if (action == "act.wf_run") run(gfx::nowSeconds());
            else if (action == "act.wf_stop") stop();
            else if (action == "act.wf_resume") resume("");
            return true;
        }
        if (e.code == KeyCode::Character && e.ctrl() && (e.ch == 'p' || e.ch == 'P')) {
            model_->cmdPalette.toggle(components::hubCommands());
            return true;
        }
        return false;
    }

    // The workflows an agent owns, one page of the ring.
    bool listKey(const inkcell::KeyEvent& e, char ch) {
        using inkcell::KeyCode;
        const int n = static_cast<int>(model_->kindPageItems("workflow").size());
        int& at = model_->pageKindIndex;
        if (e.code == KeyCode::Backspace || e.code == KeyCode::Escape || ch == 'm' || ch == 'M') {
            model_->pageKindList = false;
            model_->requestRoute(e.code == KeyCode::Backspace ? PendingRoute::Agent : PendingRoute::Main);
        } else if (e.code == KeyCode::ArrowDown || ch == 'j') at = std::min(at + 1, std::max(0, n - 1));
        else if (e.code == KeyCode::ArrowUp || ch == 'k') at = std::max(at - 1, 0);
        else if (e.code == KeyCode::Enter && n > 0) { model_->openKindItem("workflow", at); sync(true); }
        return true;
    }
};

}  // namespace leviathan::ui::scenes
