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
#include "src/feeds/feed_engine.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "manifest_debug_action.hpp"
#include "src/ui/components/cmd_palette.hpp"
#include "src/ui/components/page_chrome.hpp"
#include "src/ui/model/section_help.hpp"
#include "src/ui/model/ui_prefs.hpp"

namespace leviathan::ui::scenes {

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
        if (!model_->pageKindList)
            model_->dashboard.notice = "feed · " + (name_.empty() ? "?" : name_);
    }

    void on_tick(inkcell::Tick t) override {
        BaseScene::on_tick(t);
        if (!model_->pageKindList && fileMoved(model_->activeFeedManifestPath)) reload();
    }

    bool on_key(const inkcell::KeyEvent& event) override {
        using inkcell::KeyCode;
        if (jumpKey(event)) return true;
        if (askKey(event)) return true;
        if (helpFirst(event)) return true;
        if (!model_->pageKindList && !model_->cmdPalette.open && editKey(event, model_->activeFeedManifestPath)) return true;
        if (!model_->pageKindList && event.code == KeyCode::Character && !event.ctrl() &&
            event.ch == 'I') {
            if (openManifestDebugForPath(model_.get(), model_->activeFeedManifestPath, "feed")) return true;
        }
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
            if (model_->cycleManifestPage((event.ch == 'j' || event.ch == 'J') ? -1 : 1))
                return true;
        }
        if (model_->pageKindList) {
            const auto& items = model_->kindPageItems("feed");
            const int n = static_cast<int>(items.size());
            if (event.code == KeyCode::Backspace) {
                // Backspace walks the ring backward: kind list → chat page.
                model_->pageKindList = false;
                model_->requestRoute(PendingRoute::Agent);
                return true;
            }
            if (event.code == KeyCode::Escape ||
                (event.code == KeyCode::Character && (event.ch == 'm' || event.ch == 'M'))) {
                model_->pageKindList = false;
                model_->requestRoute(PendingRoute::Main);
                return true;
            }
            if (event.code == KeyCode::ArrowDown ||
                (event.code == KeyCode::Character && (event.ch == 'j' || event.ch == 'J') && !event.ctrl())) {
                if (n > 0) model_->pageKindIndex = std::min(model_->pageKindIndex + 1, n - 1);
                return true;
            }
            if (event.code == KeyCode::ArrowUp ||
                (event.code == KeyCode::Character && (event.ch == 'k' || event.ch == 'K') && !event.ctrl())) {
                if (n > 0) model_->pageKindIndex = std::max(model_->pageKindIndex - 1, 0);
                return true;
            }
            if (event.code == KeyCode::Enter) {
                if (n > 0) model_->openKindItem("feed", model_->pageKindIndex);
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == '?') {
                model_->helpVisible = !model_->helpVisible;
                if (model_->helpVisible) {
                    model_->helpOpenedAtMs = model::DashboardState::nowMs();
                    model_->openModalFocus("help");
                } else {
                    model_->closeModalFocus("help");
                }
                return true;
            }
            return true;
        }
        if (model_->detailFromKindList && event.code == KeyCode::Backspace &&
            !model_->composer.focused) {
            model_->detailFromKindList = false;
            model_->pageKindList = true;
            return true;
        }
        if (event.code == KeyCode::Escape || event.code == KeyCode::Backspace ||
            (event.code == KeyCode::Character &&
             (event.ch == 'm' || event.ch == 'M'))) {
            if (model_->detailFromKindList) {
                model_->detailFromKindList = false;
                model_->pageKindList = true;
                return true;
            }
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
            if (model_->helpVisible) {
                model_->helpOpenedAtMs = model::DashboardState::nowMs();
                model_->openModalFocus("help");
            } else model_->closeModalFocus("help");
            return true;
        }
        return false;
    }

    void draw(inkcell::Surface& surface) const override {
        const auto ask = askOverlay(surface);
        if (layout::render_min_size_notice(surface)) return;
        auto p = layout::page(surface);
        p.y += model_->routeEntryLift();
        theme::stage(surface);
        theme::Glass glass(surface, surface.bounds());
        if (model_->pageKindList) {
            components::drawKindListPage(surface, p, *model_, "feed", "FEEDS");
            if (model_->cmdPalette.open || model_->cmdPalette.closing) {
                glass.finish();
                components::drawCmdPalette(surface, surface.bounds(), model_->cmdPalette);
            }
            if (model_->helpVisible) {
                glass.finish();
                chat::drawHelpOverlay(surface, p,
                    model::manifestSceneHelpRegistry("feed", false),
                    "Feeds", model::helpOpenElapsed(model_->helpOpenedAtMs));
            }
            return;
        }
        {
            components::PageChrome pc;
            pc.kind = "FEED";
            pc.name = (name_.empty() ? "feed" : name_) +
                      (version_.empty() ? "" : "  v" + version_);
            pc.sub = category_.empty() ? (path_.empty() ? "manifest · feed" : "manifest · " + path_)
                                       : "feed · " + category_ +
                                             (path_.empty() ? "" : "  ·  " + path_);
            if (sampleKnown_) {
                pc.status = sampleOk_ ? "● polled" : "○ poll error";
                pc.statusSt = sampleOk_ ? theme::green() : theme::red();
            } else {
                pc.status = "○ no sample yet";
                pc.statusSt = theme::dim();
            }
            components::drawPageChrome(surface, p, *model_, pc);
            drawFileIssue(surface, p);
        }
        int y = p.y + 3;

        if (!summary_.empty()) {
            for (const auto& line : chat::wrapWordsLossless(summary_, p.w)) {
                if (y >= p.y + p.h - 9) break;
                surface.text({p.x, y++}, line, theme::text());
            }
        }
        if (y < p.y + p.h - 9) ++y;

        // Last cached sample (no forced poll from a paint).
        if (y < p.y + p.h - 8) {
            surface.text({p.x, y++}, "LAST SAMPLE", theme::violet_soft());
            if (!sampleKnown_) {
                surface.text({p.x + 2, y++}, "No sample yet",
                             theme::italic_dim());
            } else {
                int lines = 0;
                for (const auto& line :
                     chat::wrapWordsLossless(sampleSummary_, std::max(8, p.w - 2))) {
                    if (y >= p.y + p.h - 7 || lines >= 4) break;
                    surface.text({p.x + 2, y++},
                                 inkcell::text::truncate(line, std::max(4, p.w - 2)),
                                 sampleOk_ ? theme::text() : theme::red());
                    ++lines;
                }
            }
            if (y < p.y + p.h - 7) ++y;
        }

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
            (void)y;
        }

        if (model_->cmdPalette.open || model_->cmdPalette.closing) {
            glass.finish();
            components::drawCmdPalette(surface, surface.bounds(), model_->cmdPalette);
        }
        if (model_->helpVisible) {
            glass.finish();
            chat::drawHelpOverlay(surface, p,
                model::manifestSceneHelpRegistry("feed", true),
                "Feed", model::helpOpenElapsed(model_->helpOpenedAtMs));
        }
    }

   private:
    void reload() {
        path_ = model_->activeFeedManifestPath;
        name_.clear();
        version_.clear();
        summary_.clear();
        category_.clear();
        rows_.clear();
        sampleKnown_ = false;
        sampleOk_ = true;
        sampleSummary_.clear();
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
        // Read-only peek at the cached poll result (never forces a poll).
        for (const auto& r : feeds::FeedEngine::instance().getAllCached()) {
            if (r.name != name_) continue;
            sampleKnown_ = true;
            sampleOk_ = r.ok;
            sampleSummary_ = r.summary.empty() ? r.json : r.summary;
            break;
        }
    }

    std::string path_;
    std::string name_;
    std::string version_;
    std::string summary_;
    std::string category_;
    std::vector<std::pair<std::string, std::string>> rows_;
    bool sampleKnown_ = false;
    bool sampleOk_ = true;
    std::string sampleSummary_;
};

}  // namespace leviathan::ui::scenes
