#pragma once
// Relic scene — dedicated inspect page for one relic.yml.
// Gold chrome: identity, endpoints, health, path. Esc/m → hub.

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <chrono>

#include <curl/curl.h>

#include "base_scene.hpp"
#include "src/manifest/mini_yaml.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "manifest_debug_action.hpp"
#include "src/ui/components/cmd_palette.hpp"
#include "src/ui/components/page_chrome.hpp"
#include "src/ui/model/section_help.hpp"
#include "src/ui/model/ui_prefs.hpp"
#include "src/relics/reliquary.hpp"

namespace leviathan::ui::scenes {

class RelicScene final : public BaseScene {
   public:
    using BaseScene::BaseScene;
    std::string name() const override { return "Relic"; }

    void on_enter() override {
        BaseScene::on_enter();
        model_->composer.focused = false;
        model_->timelineFocus = false;
        model_->helpVisible = false;
        reload();
        model_->status = "ready";
        if (!model_->pageKindList)
            model_->dashboard.notice = "relic · " + (name_.empty() ? "?" : name_);
    }

    void on_tick(inkcell::Tick t) override {
        BaseScene::on_tick(t);
        if (fileMoved(model_->activeRelicManifestPath)) reload();
    }

    bool on_key(const inkcell::KeyEvent& event) override {
        using inkcell::KeyCode;
        if (jumpKey(event)) return true;
        if (askKey(event)) return true;
        if (helpFirst(event)) return true;
        if (!model_->pageKindList && !model_->cmdPalette.open && editKey(event, model_->activeRelicManifestPath)) return true;
        if (!model_->pageKindList && event.code == KeyCode::Character && !event.ctrl() &&
            event.ch == 'I') {
            if (openManifestDebugForPath(model_.get(), model_->activeRelicManifestPath, "relic")) return true;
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
            const auto& items = model_->kindPageItems("relic");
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
                if (n > 0) model_->openKindItem("relic", model_->pageKindIndex);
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
            model_->dashboard.flashNotice("relic · refreshed");
            return true;
        }
        if (event.code == KeyCode::Character && event.ch == 'p' && !event.ctrl() &&
            !event.shift()) {
            if (epFocus_ >= 0 && epFocus_ < (int)endpoints_.size())
                probeOne(endpoints_[static_cast<size_t>(epFocus_)]);
            return true;
        }
        if (event.code == KeyCode::Character && event.ch == 'P' && !event.ctrl()) {
            for (auto& e : endpoints_) probeOne(e);
            model_->dashboard.flashNotice("relic · probed all endpoints");
            return true;
        }
        if (event.code == KeyCode::Character && (event.ch == 'j' || event.ch == 'J')) {
            if (!endpoints_.empty())
                epFocus_ = std::min(epFocus_ + 1, (int)endpoints_.size() - 1);
            return true;
        }
        if (event.code == KeyCode::Character && (event.ch == 'k' || event.ch == 'K')) {
            epFocus_ = std::max(epFocus_ - 1, 0);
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
            components::drawKindListPage(surface, p, *model_, "relic", "RELICS");
            if (model_->cmdPalette.open || model_->cmdPalette.closing) {
                glass.finish();
                components::drawCmdPalette(surface, surface.bounds(), model_->cmdPalette);
            }
            if (model_->helpVisible) {
                glass.finish();
                chat::drawHelpOverlay(surface, p,
                    model::manifestSceneHelpRegistry("relic", false),
                    "Relics", model::helpOpenElapsed(model_->helpOpenedAtMs));
            }
            return;
        }
        {
            components::PageChrome pc;
            pc.kind = "RELIC";
            pc.name = (name_.empty() ? "relic" : name_) +
                      (version_.empty() ? "" : "  v" + version_);
            pc.sub = category_.empty() ? (path_.empty() ? "manifest · relic" : "manifest · " + path_)
                                       : "relic · " + category_ +
                                             (path_.empty() ? "" : "  ·  " + path_);
            if (liveHealth_ == "healthy") {
                pc.status = "● healthy";
                pc.statusSt = theme::green();
            } else if (liveHealth_ == "down") {
                pc.status = "○ down";
                pc.statusSt = theme::red();
            } else if (liveHealth_ == "unregistered") {
                pc.status = "? manifest only";
                pc.statusSt = theme::amber();
            } else {
                pc.status = endpoints_.empty()
                                ? "○ no endpoints"
                                : "● " + std::to_string(endpoints_.size()) + " endpoints";
                pc.statusSt = theme::amber();
            }
            components::drawPageChrome(surface, p, *model_, pc);
            drawFileIssue(surface, p);
        }
        int y = p.y + 3;

        if (!summary_.empty()) {
            for (const auto& line : chat::wrapWordsLossless(summary_, p.w)) {
                if (y >= p.y + p.h - 8) break;
                surface.text({p.x, y++}, line, theme::text());
            }
        }
        y++;

        // Live health chip (registry truth, not endpoint-count fiction).
        {
            std::string htxt;
            auto hst = theme::amber();
            if (liveHealth_ == "healthy") { htxt = "● healthy (registry)"; hst = theme::green(); }
            else if (liveHealth_ == "down") { htxt = "○ down (registry)"; hst = theme::red(); }
            else if (liveHealth_ == "unregistered") { htxt = "? manifest only (not registered)"; }
            else { htxt = endpoints_.empty() ? "○ no endpoints parsed" : "● " + std::to_string(endpoints_.size()) + " endpoint(s)"; }
            surface.text({p.x, y++}, inkcell::text::truncate(htxt, p.w), hst);
        }
        y++;

        surface.text({p.x, y++}, "ENDPOINTS", theme::violet_soft());
        if (endpoints_.empty()) {
            surface.text({p.x, y++}, "  (none in relic.yml)", theme::italic_dim());
        } else {
            for (int i = 0; i < (int)endpoints_.size() && y < p.y + p.h - 4; ++i) {
                const auto& ep = endpoints_[static_cast<size_t>(i)];
                bool sel = (i == epFocus_);
                std::string left = (sel ? "› " : "  ");
                if (!ep.method.empty()) left += ep.method + " ";
                left += ep.url;
                std::string right = ep.probed
                    ? (ep.ok ? "✓ " : "✗ ") + ep.detail + " · " +
                          std::to_string(ep.ms) + "ms"
                    : std::string("unprobed");
                const int rw = (int)inkcell::text::display_width(right);
                surface.text({p.x, y},
                             inkcell::text::truncate(left, std::max(8, p.w - rw - 2)),
                             sel ? theme::bright() : theme::text());
                surface.text({p.x + p.w - rw - 1, y},
                             inkcell::text::truncate(right, rw),
                             ep.probed ? (ep.ok ? theme::green() : theme::red()) : theme::dim());
                ++y;
            }
        }

        if (!configRows_.empty()) {
            if (y < p.y + p.h - 3) ++y;
            if (y < p.y + p.h - 3) {
                surface.text({p.x, y++}, "CONFIG", theme::violet_soft());
                for (const auto& [k, v] : configRows_) {
                    if (y >= p.y + p.h - 3) break;
                    components::fieldLine(surface, p.x, y++, p.w, k, v);
                }
            }
        }
        if (y < p.y + p.h - 3) {
            y++;
            if (!path_.empty() && y < p.y + p.h - 2)
                surface.text({p.x, y++},
                             inkcell::text::truncate("path  " + path_, p.w), theme::dim());
            if (y < p.y + p.h - 1)
                {
                int probed = 0, failed = 0;
                for (const auto& e : endpoints_) {
                    if (!e.probed) continue;
                    ++probed;
                    if (!e.ok) ++failed;
                }
                std::string hint;
                if (probed > 0)
                    hint = "probed " + std::to_string(probed) + "/" +
                           std::to_string(endpoints_.size()) +
                           (failed ? " · " + std::to_string(failed) + " failed" : " · ok");
                if (!hint.empty())
                    surface.text({p.x, y}, inkcell::text::truncate(hint, p.w), theme::italic_dim());
            }
        }

        if (model_->cmdPalette.open || model_->cmdPalette.closing) {
            glass.finish();
            components::drawCmdPalette(surface, surface.bounds(), model_->cmdPalette);
        }
        if (model_->helpVisible) {
            glass.finish();
            chat::drawHelpOverlay(surface, p,
                model::manifestSceneHelpRegistry("relic", true),
                "Relic", model::helpOpenElapsed(model_->helpOpenedAtMs));
        }
    }

   private:
    void reload() {
        path_ = model_->activeRelicManifestPath;
        name_ = model_->activeRelicName;
        endpoints_.clear();
        summary_.clear();
        version_.clear();
        category_.clear();
        epFocus_ = 0;
        if (path_.empty()) return;

        std::ifstream in(path_);
        if (!in) return;
        std::ostringstream ss;
        ss << in.rdbuf();
        auto root = ManifestYaml::parse(ss.str());
        std::string n = ManifestYaml::get(root, "name");
        if (!n.empty()) name_ = n;
        version_ = ManifestYaml::get(root, "version");
        summary_ = ManifestYaml::get(root, "summary");
        if (summary_.empty()) summary_ = ManifestYaml::get(root, "description");
        category_ = ManifestYaml::get(root, "category");
        if (category_.empty()) category_ = "relic";

        auto* eps = ManifestYaml::find(root, "endpoints");
        if (eps) {
            for (const auto& child : eps->children) {
                Endpoint ep;
                ep.name = ManifestYaml::get(child, "name", child.key);
                ep.url = ManifestYaml::get(child, "url", child.value);
                if (ep.url.empty()) ep.url = child.key;
                ep.method = ManifestYaml::get(child, "method");
                if (!ep.url.empty()) endpoints_.push_back(ep);
            }
        }
        configRows_.clear();
        for (const char* key : {"type", "runtime", "image", "command", "kind"}) {
            const std::string v = ManifestYaml::get(root, key);
            if (!v.empty()) configRows_.push_back({key, v});
        }
        {
            const auto& hc = relics::Reliquary::instance().healthCheckAll();
            auto hit = hc.find(name_);
            liveHealth_ = hit == hc.end() ? "unregistered"
                                          : (hit->second ? "healthy" : "down");
        }
        // Mirror into dashboard cache for cards
        auto& r = model_->dashboard.relicRun;
        r.relicName = name_;
        r.endpoints.clear(); for (const auto& e : endpoints_) r.endpoints.push_back(e.url);
        r.endpoint = endpoints_.empty() ? std::string() : endpoints_.front().url;
        r.healthy = !endpoints_.empty();
        r.output = std::to_string(endpoints_.size()) + " endpoint(s)";
    }

    std::string path_;
    std::string name_;
    std::string version_;
    std::string summary_;
    std::string category_;
    struct Endpoint {
        std::string name;
        std::string url;
        std::string method;
        bool probed = false;
        bool ok = false;
        long ms = 0;
        std::string detail;
    };
    std::vector<Endpoint> endpoints_;
    std::vector<std::pair<std::string, std::string>> configRows_;
    std::string liveHealth_;  // healthy | down | unregistered | ""
    int epFocus_ = 0;

    static size_t discardCb(char*, size_t sz, size_t n, void*) { return sz * n; }

    void probeOne(Endpoint& ep) {
        const auto t0 = std::chrono::steady_clock::now();
        ep.probed = true;
        ep.ok = false;
        ep.detail.clear();
        auto done = [&]() {
            ep.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0)
                        .count();
        };
        if (ep.url.rfind("http://", 0) == 0 || ep.url.rfind("https://", 0) == 0) {
            CURL* c = curl_easy_init();
            if (!c) { ep.detail = "curl init failed"; done(); return; }
            char errbuf[CURL_ERROR_SIZE];
            curl_easy_setopt(c, CURLOPT_URL, ep.url.c_str());
            curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, discardCb);
            curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, 1500L);
            curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 1000L);
            curl_easy_setopt(c, CURLOPT_ERRORBUFFER, errbuf);
            errbuf[0] = 0;
            const CURLcode rc = curl_easy_perform(c);
            long code = 0;
            curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
            curl_easy_cleanup(c);
            if (rc == CURLE_OK) {
                ep.ok = code >= 200 && code < 400;
                ep.detail = std::to_string(code);
            } else {
                ep.detail = errbuf[0] ? errbuf : curl_easy_strerror(rc);
            }
            done();
            return;
        }
        ep.detail = "non-http endpoint (skipped)";
        done();
    }
};

}  // namespace leviathan::ui::scenes
