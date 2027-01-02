#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "inkcell/scene.hpp"
#include "manifest_edit_action.hpp"
#include "src/manifest/manifest_check.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "src/ui/components/cmd_palette.hpp"
#include "src/ui/components/help_sheet.hpp"
#include "src/ui/home/home_view.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/ui/theme/ink.hpp"
#include "src/ui/theme/glass.hpp"
#include "src/ui/views/shell_views.hpp"

namespace leviathan::ui::scenes {

class BaseScene : public inkcell::Scene {
   public:
    BaseScene(InkcellAppConfig cfg, AgentBridge& bridge, std::shared_ptr<ShellModel> model)
        : cfg_(std::move(cfg)), model_(std::move(model)) {
        // Without LiveSessions (tests, one-shot) there is one bridge for good.
        if (!model_->bridge) model_->bridge = std::shared_ptr<AgentBridge>(&bridge, [](AgentBridge*) {});
    }

    void on_enter() override { model_->routeTo(name()); }

    void on_tick(inkcell::Tick t) override {
        model_->tickRoute();
        if (!t.clock) return;
        if (model_->running || model_->routeTicks > 0) t.clock->mark();
        else if (model_->cmdPalette.active()) t.clock->mark();
    }

    void update(inkcell::Tick, inkcell::Action action) override {
        model_->drain(bridge());
        if (bridge().askPending() && model_->askDialog.done()) closeAsk();
        if (action.is("shell.toggle_raw")) {
            model_->showRaw = !model_->showRaw;
            model_->markProjFull();
            model_->rebuildViews();
        } else if (action.is("shell.toggle_thoughts")) {
            model_->showThoughts = !model_->showThoughts;
            model_->markProjFull();
            model_->rebuildViews();
        } else if (action.is("shell.focus_composer")) {
            model_->composer.focused = true;
        } else if (action.is("shell.focus_timeline")) {
            model_->composer.focused = false;
        }
        handle(action);
    }

   protected:
    InkcellAppConfig cfg_;
    std::shared_ptr<ShellModel> model_;
    // The bridge of the session in front. Ask for it each time: it changes.
    AgentBridge& bridge() const { return *model_->bridge; }

    // ── the other open sessions: Alt-1..9 by number, Alt-n / Alt-p around,
    //    Alt-0 to the one that wants you ──
    bool jumpKey(const inkcell::KeyEvent& e) {
        if (!model_->live || e.code != inkcell::KeyCode::Character || !e.alt() || e.ctrl()) return false;
        const auto open = model_->live->list();
        const int n = static_cast<int>(open.size());
        int front = -1, to = -1;
        for (int i = 0; i < n; ++i)
            if (open[static_cast<size_t>(i)].front) front = i;
        if (e.ch >= '1' && e.ch <= '9') {
            to = static_cast<int>(e.ch - '1');
            if (to >= n) to = -1;
        } else if (e.ch == 'n' || e.ch == 'p') {
            if (n > (front >= 0 ? 1 : 0)) to = front < 0 ? 0 : (front + (e.ch == 'n' ? 1 : n - 1)) % n;
        } else if (e.ch == '0') {
            for (int i = 0; i < n && to < 0; ++i)
                if (open[static_cast<size_t>(i)].state == LiveState::Waiting) to = i;
            for (int i = 0; i < n && to < 0; ++i)
                if (open[static_cast<size_t>(i)].unseen) to = i;
        } else {
            return false;
        }
        if (to < 0) {
            tell(e.ch == '0' ? "no session is waiting for you" : "no other session is open there");
            return true;
        }
        openLive(open[static_cast<size_t>(to)].id);
        return true;
    }

    // The sheet names them, so Alt-2 doesn't have to be counted out.
    void helpOpenSessions(components::HelpSheet& h) const {
        const auto open = model_->openRows();
        if (!model_->live || open.size() < 2) return;
        h.group("Open sessions");
        for (size_t i = 0; i < open.size() && i < 9; ++i) {
            const auto& r = open[i];
            h.key("Alt-" + std::to_string(i + 1), r.title.empty() ? "New session" : r.title,
                  r.front ? "this one" : homeui::liveMark(r, 0).word);
        }
        h.key("Alt-n / p", "Next, previous").key("Alt-0", "The one that waits for you");
    }

    void openLive(const std::string& id) {
        model_->cmdPalette.open = model_->cmdPalette.closing = false;
        model_->closeModalFocus("palette");
        model_->helpVisible = false;
        model_->closeModalFocus("help");
        if (model_->live && model_->live->show(id)) model_->requestRoute(PendingRoute::Agent);
    }

    void tell(const std::string& what) {
        model_->dashboard.flashNotice(what);
        chat::Notification n;
        n.id = "live";
        n.source = "session";
        n.severity = "info";
        n.title = what;
        n.lifetimeMs = 2200;
        model_->notificationStack.push(std::move(n));
    }

    // The palette lists what is open above everything else.
    std::vector<components::CmdItem> withSessions(std::vector<components::CmdItem> items) const {
        std::vector<components::CmdItem> out;
        int running = 0, number = 0;
        for (const auto& r : model_->openRows()) {
            ++number;
            running += isBusy(r.state);
            if (r.front || !model_->live) continue;
            out.push_back({"live.show:" + r.id, r.title.empty() ? "New session" : r.title,
                           homeui::liveMark(r, 0).word + ", " + r.agent, "OPEN",
                           number < 10 ? "Alt-" + std::to_string(number) : ""});
        }
        if (running && model_->live)
            out.push_back({"live.stop_all", "Stop every running turn",
                           std::to_string(running) + " running, the sessions stay", "OPEN", ""});
        out.insert(out.end(), std::make_move_iterator(items.begin()), std::make_move_iterator(items.end()));
        return out;
    }

    bool sessionAction(const std::string& id) {
        if (!model_->live || id.rfind("live.", 0) != 0) return false;
        if (id == "live.stop_all") {
            const int n = model_->live->stopAll();
            tell("stopping " + std::to_string(n) + (n == 1 ? " turn" : " turns"));
        } else {
            openLive(id.substr(std::string("live.show:").size()));
        }
        return true;
    }

    // ── "?": while the sheet is up it reads every key first ──
    bool helpFirst(const inkcell::KeyEvent& event) {
        if (!model_->helpVisible) return false;
        const auto act = components::helpKey(event);
        if (act == components::HelpKey::Scrolled) return true;
        model_->helpVisible = false;
        model_->closeModalFocus("help");
        return act == components::HelpKey::Close;
    }
    void showHelp() {
        model_->helpVisible = true;
        model_->helpOpenedAtMs = model::DashboardState::nowMs();
        components::helpState() = {};
        model_->openModalFocus("help");
    }

    // ── ask card: any scene can show one, a question doesn't wait for a page ──
    bool askKey(const inkcell::KeyEvent& event) {
        if (!model_->askActive) return false;
        const auto was = chat::handleAskCardKey(model_->askDialog, event);
        if (was == chat::AskKey::Cancelled || was == chat::AskKey::Completed) closeAsk();
        else if (was == chat::AskKey::Handled) bridge().touchAsk();
        return true;
    }

    bool askMouse(const inkcell::KeyEvent& event) {
        if (!model_->askActive) return false;
        const auto was = chat::handleAskCardMouse(model_->askDialog, event);
        if (was == chat::AskKey::Cancelled || was == chat::AskKey::Completed) closeAsk();
        else if (was == chat::AskKey::Handled) bridge().touchAsk();
        return true;
    }

    bool on_mouse(const inkcell::KeyEvent& event) override { return askMouse(event); }

    void closeAsk() {
        const auto& ask = model_->askDialog;
        if (ask.cancelled) bridge().cancelAsk(ask.ask, ask.results);
        else bridge().completeAsk(ask.results, ask.ask);
        model_->askActive = false;
        model_->closeModalFocus("ask");
        if (model_->status == "waiting human input")
            model_->status = model_->running ? "agent running" : "ready";
    }

    // Draws the card when the page is done, whichever way draw() returns.
    struct AskOverlay {
        const BaseScene& scene;
        inkcell::Surface& surface;
        ~AskOverlay() { scene.drawAskOverlay(surface); }
    };
    AskOverlay askOverlay(inkcell::Surface& surface) const { return {*this, surface}; }

    // Over a page that has no composer to take the place of.
    void drawAskOverlay(inkcell::Surface& surface) const {
        if (!model_->askActive) return;
        const auto b = surface.bounds();
        const int h = chat::askCardHeight(model_->askDialog, b.w, std::max(1, b.h * 3 / 4));
        chat::drawAskCard(surface, {b.x, b.bottom() - h, b.w, h}, model_->askDialog,
                          bridge().askLeftMs());
        drawAskHelp(surface);
    }

    void drawAskHelp(inkcell::Surface& surface) const {
        if (model_->askActive && model_->askDialog.help)
            chat::drawHelpOverlay(surface, surface.bounds(), chat::askHelp(model_->askDialog));
    }

    // ── the file behind a manifest page ──
    // True when it is another file than last time, or the same with other content.
    bool fileMoved(const std::string& path) {
        std::error_code ec;
        const auto at = std::filesystem::last_write_time(path, ec);
        const auto stamp = ec ? 0 : static_cast<long long>(at.time_since_epoch().count());
        if (path == filePath_ && stamp == fileStamp_) return false;
        filePath_ = path;
        fileStamp_ = stamp;
        fileIssues_ = path.empty() ? std::vector<ManifestIssue>{} : ManifestCheck::file(path);
        return true;
    }

    // `E` opens it in the operator's editor, at the line that is wrong if one is.
    bool editKey(const inkcell::KeyEvent& event, const std::string& path) {
        if (event.code != inkcell::KeyCode::Character || event.ctrl() || event.ch != 'E' || model_->composer.focused)
            return false;
        return openInEditor(*model_, path, fileIssues_.empty() ? 0 : fileIssues_.front().line);
    }

    // What is wrong with the file, on the row that a page keeps free under its
    // header. Nothing when it is fine.
    void drawFileIssue(inkcell::Surface& surface, inkcell::Rect page) const {
        if (fileIssues_.empty()) return;
        const auto& i = fileIssues_.front();
        const auto st = i.error ? theme::red() : theme::amber();
        std::string text = (i.line > 0 ? "line " + std::to_string(i.line) + "  " : std::string()) + i.text;
        if (fileIssues_.size() > 1) text += "  (+" + std::to_string(fileIssues_.size() - 1) + ")";
        theme::inkFit(surface, page.x, page.y + 2, page.w, text, st);
    }

    std::string filePath_;
    long long fileStamp_ = -1;
    std::vector<ManifestIssue> fileIssues_;

    virtual std::string name() const = 0;
    virtual void handle(const inkcell::Action&) {}

    inkcell::Rect bodyRect(inkcell::Surface& surface) const {
        auto p = layout::page(surface);
        return {p.x, p.y + 7 + model_->transitionInset(), p.w, std::max(1, p.h - 10 - model_->transitionInset())};
    }

    void drawCommon(inkcell::Surface& surface) const {
        surface.clear(theme::base_bg());
        views::topbar(surface, cfg_, *model_, name());
    }
};

}  // namespace leviathan::ui::scenes
