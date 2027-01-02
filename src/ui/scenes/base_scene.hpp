#pragma once

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "inkcell/scene.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "src/ui/components/help_sheet.hpp"
#include "src/ui/model/inkcell_app_model.hpp"
#include "src/ui/theme/glass.hpp"
#include "src/ui/views/shell_views.hpp"

namespace leviathan::ui::scenes {

class BaseScene : public inkcell::Scene {
   public:
    BaseScene(InkcellAppConfig cfg, AgentBridge& bridge, std::shared_ptr<ShellModel> model)
        : cfg_(std::move(cfg)), bridge_(bridge), model_(std::move(model)) {}

    void on_enter() override { model_->routeTo(name()); }

    void on_tick(inkcell::Tick t) override {
        model_->tickRoute();
        if (!t.clock) return;
        if (model_->running || model_->routeTicks > 0) t.clock->mark();
        else if (model_->cmdPalette.active()) t.clock->mark();
    }

    void update(inkcell::Tick, inkcell::Action action) override {
        model_->drain(bridge_);
        if (bridge_.askPending() && model_->askDialog.done()) closeAsk();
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
    AgentBridge& bridge_;
    std::shared_ptr<ShellModel> model_;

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
        else if (was == chat::AskKey::Handled) bridge_.touchAsk();
        return true;
    }

    bool askMouse(const inkcell::KeyEvent& event) {
        if (!model_->askActive) return false;
        const auto was = chat::handleAskCardMouse(model_->askDialog, event);
        if (was == chat::AskKey::Cancelled || was == chat::AskKey::Completed) closeAsk();
        else if (was == chat::AskKey::Handled) bridge_.touchAsk();
        return true;
    }

    bool on_mouse(const inkcell::KeyEvent& event) override { return askMouse(event); }

    void closeAsk() {
        const auto& ask = model_->askDialog;
        if (ask.cancelled) bridge_.cancelAsk(ask.ask, ask.results);
        else bridge_.completeAsk(ask.results, ask.ask);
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
                          bridge_.askLeftMs());
        drawAskHelp(surface);
    }

    void drawAskHelp(inkcell::Surface& surface) const {
        if (model_->askActive && model_->askDialog.help)
            chat::drawHelpOverlay(surface, surface.bounds(), chat::askHelp(model_->askDialog));
    }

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
