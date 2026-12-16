#pragma once
// Feed scene — dedicated inspect page for one feed.yml.
// Silver chrome: identity, cadence/runtime fields, output schema, path.
// Ctrl-J/K cycles the active agent's manifest pages (see ShellModel).

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "base_scene.hpp"
#include "src/manifest/mini_yaml.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "src/ui/components/cmd_palette.hpp"
#include "src/ui/model/ui_prefs.hpp"

namespace cortex::mk3::ui::scenes {

class FeedScene final : public BaseScene {
   public:
    using BaseScene::BaseScene;
    std::string name() const override { return "Feed"; }

    void on_enter() override {
        BaseScene::on_enter();
        model_->composer.focused = false;
        model_->timelineFocus = false;
        model_->helpVisible = false;
        reload();
        model_->status = "ready";
        model_->dashboard.notice =
            "feed · " + (name_.empty() ? "?" : name_) + " · ctrl-j/k pages · m hub";
    }

    bool on_key(const inkcell::KeyEvent& event) override {
        using inkcell::KeyCode;
        if (model_->cmdPalette.open && !model_->cmdPalette.closing) {
            std::string action;
            if (components::handleCmdPaletteKey(model_->cmdPalette, event, &action)) {
                if (!action.empty()) {
                    if (action == "nav.main") model_->requestRoute(PendingRoute::Main);
                    else if (action == "sys.quit") model_->requestRoute(PendingRoute::Quit);
                }
                return true;
            }
        }
        if (event.code == KeyCode::Character && event.ctrl() &&
            (event.ch == 'p' || event.ch == 'P')) {
            model_->cmdPalette.toggle(components::hubCommands());
            return true;
        }
        if (event.ctrl() && event.code == KeyCode::Character &&
            (event.ch == 'j' || event.ch == 'J' || event.ch == 'k' || event.ch == 'K')) {
            if (model_->cycleManifestPage((event.ch == 'j' || event.ch == 'J') ? 1 : -1))
                return true;
        }
        if (event.code == KeyCode::Escape || event.code == KeyCode::Backspace ||
            (event.code == KeyCode::Character &&
             (event.ch == 'm' || event.ch == 'M'))) {
            model_->requestRoute(PendingRoute::Main);
            return true;
        }
        if (event.code == KeyCode::Enter ||
            (event.code == KeyCode::Character && (event.ch == 'r' || event.ch == 'R'))) {
            reload();
            model_->dashboard.flashNotice("feed · refreshed");
            return true;
        }
        if (event.code == KeyCode::Character && event.ch == '?') {
            model_->helpVisible = !model_->helpVisible;
            if (model_->helpVisible) model_->openModalFocus("help");
            else model_->closeModalFocus("help");
            return true;
        }
        return false;
    }

    void draw(inkcell::Surface& surface) const override {
        if (layout::render_min_size_notice(surface)) return;
        auto p = layout::page(surface);
        p.y += model_->routeEntryLift();
        surface.clear(theme::base_bg());
        views::topbar(surface, cfg_, *model_, name());

        int y = p.y + 4;
        std::string title = name_.empty() ? "feed" : name_;
        if (!version_.empty()) title += "  v" + version_;
        surface.text({p.x, y++}, inkcell::text::truncate(title, p.w), theme::bright());

        std::string meta = "FEED";
        if (!category_.empty()) meta += " · " + category_;
        surface.text({p.x, y++}, inkcell::text::truncate(meta, p.w), theme::kindAccent("feed", true));

        if (!summary_.empty()) {
            for (const auto& line : chat::wrapWordsLossless(summary_, p.w)) {
                if (y >= p.y + p.h - 6) break;
                surface.text({p.x, y++}, line, theme::text());
            }
        }
        if (y < p.y + p.h - 6) ++y;

        surface.text({p.x, y++}, "FIELDS", theme::violet_soft());
        if (rows_.empty()) {
            surface.text({p.x, y++}, "  (no scalar fields)", theme::italic_dim());
        } else {
            for (const auto& [k, v] : rows_) {
                if (y >= p.y + p.h - 3) break;
                components::fieldLine(surface, p.x, y++, p.w, k, v);
            }
        }
        if (y < p.y + p.h - 3) {
            ++y;
            if (!path_.empty() && y < p.y + p.h - 2)
                surface.text({p.x, y++},
                             inkcell::text::truncate("path  " + path_, p.w), theme::dim());
            if (y < p.y + p.h - 1)
                surface.text({p.x, y}, "↵ refresh · ctrl-j/k pages · m hub", theme::italic_dim());
        }

        if (model_->cmdPalette.open || model_->cmdPalette.closing)
            components::drawCmdPalette(surface, surface.bounds(), model_->cmdPalette);
        if (model_->helpVisible)
            chat::drawHelpOverlay(surface, p);
    }

   private:
    void reload() {
        path_ = model_->activeFeedManifestPath;
        name_.clear();
        version_.clear();
        summary_.clear();
        category_.clear();
        rows_.clear();
        if (path_.empty()) return;
        std::ifstream in(path_);
        if (!in) return;
        std::ostringstream ss;
        ss << in.rdbuf();
        auto root = ManifestYaml::parse(ss.str());
        name_ = ManifestYaml::get(root, "name");
        version_ = ManifestYaml::get(root, "version");
        summary_ = ManifestYaml::get(root, "summary");
        if (summary_.empty()) summary_ = ManifestYaml::get(root, "description");
        category_ = ManifestYaml::get(root, "category");
        for (const auto& child : root.children) {
            if (child.key.empty() || child.key == "kind" || child.key == "name" ||
                child.key == "version" || child.key == "summary" ||
                child.key == "description" || child.key == "category" ||
                child.key == "tags" || child.key == "output_schema")
                continue;
            if (!child.children.empty()) continue;  // scalars only
            std::string v = ManifestYaml::get(root, child.key.c_str());
            if (!v.empty()) rows_.push_back({child.key, v});
        }
        if (name_.empty())
            name_ = std::filesystem::path(path_).parent_path().filename().string();
    }

    std::string path_;
    std::string name_;
    std::string version_;
    std::string summary_;
    std::string category_;
    std::vector<std::pair<std::string, std::string>> rows_;
};

}  // namespace cortex::mk3::ui::scenes
