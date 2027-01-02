#pragma once
// Agent / Chat scene.
// Product chat surface: inkcell-native port of ReplSession composition
// (transcript + status + prompt), not the old experimental card UI.

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "base_scene.hpp"
#include "src/providers/factory.hpp"
#include "src/session/controller.hpp"
#include "src/session/manager.hpp"
#include "src/manifest/agent_catalog.hpp"
#include "src/core/cost.hpp"
#include "src/ui/chat/block_reader.hpp"
#include "src/ui/chat/chat_commands.hpp"
#include "src/ui/manifest_yaml_edit.hpp"
#include "src/ui/chat/chat_io.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "src/ui/scenes/chat_metrics.hpp"
#include "src/ui/scenes/agent_cards.hpp"
#include "src/ui/chat/composer_extras.hpp"
#include "src/ui/components/cmd_palette.hpp"
#include "src/ui/model/ui_prefs.hpp"
#include "src/ui/model/git_graph_model.hpp"
#include "src/ui/model/settings_page_model.hpp"
#include "src/ui/gfx/field_raster.hpp"

namespace leviathan::ui::scenes {

class AgentScene final : public BaseScene {
   public:
    using BaseScene::BaseScene;
    std::string name() const override { return "Chat"; }

    void on_enter() override {
        BaseScene::on_enter();
        // One-shot route-in pulse on the status line (via notification stack).
        // Resume / fresh / launch all land here; keep it short, no second surface.
        chat::Notification n;
        n.id = "route-in";
        n.source = "chat";
        n.severity = "info";
        n.lifetimeMs = metrics::kNoticeLongMs;
        if (!model_->activeSessionId.empty()) {
            std::string sid = model_->activeSessionId;
            if (sid.size() > 8) sid = sid.substr(sid.size() - 8);
            n.title = "session · " + sid;
        } else if (!model_->agentName.empty()) {
            n.title = "agent · " + model_->agentName;
        } else {
            n.title = "chat ready";
        }
        if (model_->failed) {
            n.severity = "error";
            n.title = "last turn failed";
            n.lifetimeMs = metrics::kNoticeStickyMs;
        } else if (model_->status == "cancelled") {
            n.severity = "warn";
            n.title = "last turn cancelled";
        }
        model_->notificationStack.push(std::move(n));
        // Idle with no sticky fail → ready label (failed/cancelled stay until next run).
        if (!model_->running && !model_->failed && model_->status != "cancelled" &&
            (model_->status.empty() || model_->status == "idle" || model_->status == "done"))
            model_->status = "ready";
    }

    void on_tick(inkcell::Tick t) override {
        BaseScene::on_tick(t);
        if (model_->contextAnalyzeReady.exchange(false, std::memory_order_acquire)) {
            std::vector<std::string> lines;
            std::string raw = model_->contextAnalyzeText;
            Json::Value root;
            Json::CharReaderBuilder rb;
            std::string errs;
            std::istringstream ss(raw);
            if (Json::parseFromStream(rb, ss, &root, &errs) && root.isObject()) {
                if (root.isMember("success") && !root["success"].asBool()) {
                    lines.push_back("failed: " + root.get("error", "unknown").asString());
                } else {
                    lines.push_back("mode      " + root.get("mode", "?").asString());
                    if (root.isMember("stats") && root["stats"].isObject()) {
                        const auto& st = root["stats"];
                        lines.push_back("context   " + st.get("bytes", 0).asString() + "B · " +
                                        st.get("lines", 0).asString() + " lines · ~" +
                                        st.get("approx_tokens", 0).asString() + " tok" +
                                        (st.get("truncated", false).asBool() ? " · truncated" : ""));
                    }
                    if (root.isMember("snap") && root["snap"].isObject()) {
                        const auto& sn = root["snap"];
                        lines.push_back("snap      " + sn.get("model", "subq-snap").asString());
                        if (sn.isMember("answers") && sn["answers"].isObject()) {
                            for (const auto& k : sn["answers"].getMemberNames()) {
                                const auto& a = sn["answers"][k];
                                if (a.isObject() && a.isMember("noul"))
                                    lines.push_back("  " + k + ": " + std::to_string(a["noul"].asDouble()));
                                else if (a.isObject() && a.isMember("choice"))
                                    lines.push_back("  " + k + ": " + a["choice"].asString());
                                else if (a.isObject() && a.isMember("score"))
                                    lines.push_back("  " + k + ": " + a["score"].asString());
                            }
                        }
                    }
                    if (root.isMember("llm") && root["llm"].isObject()) {
                        lines.push_back("llm       " + root["llm"].get("model", "?").asString());
                        std::string analysis = root["llm"].get("analysis", "").asString();
                        std::istringstream as(analysis);
                        std::string ln;
                        int n = 0;
                        while (std::getline(as, ln) && n < 16) { lines.push_back("  " + ln); ++n; }
                    }
                    if (root.isMember("warnings") && root["warnings"].isArray())
                        for (const auto& w : root["warnings"])
                            lines.push_back("warn      " + w.asString());
                }
            } else {
                lines.push_back(raw.substr(0, 600));
            }
            model_->appendNotice("context analyze", lines);
            model_->dashboard.flashNotice("context analyze done");
            if (!model_->running && t.clock) t.clock->mark();
        }
        if (!model_->running) return;
        if (!model_->atRoot()) {
            model_->refreshNested();
            return;
        }
        if (model_->pendingOps <= 0) return;
        // Parent still has in-flight children — rebuild so the compact well
        // reflects live act/res without waiting for a parent protocol event.
        using clock = std::chrono::steady_clock;
        const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                clock::now().time_since_epoch())
                                .count();
        if (now - model_->lastNestedRefreshMs < 200) return;
        model_->lastNestedRefreshMs = now;
        model_->markProjFull();
        model_->rebuildViews();
        if (t.clock) t.clock->mark();
    }

    // ── cards: Enter, clicks, the menu, the reader and the artifacts page ──

    cards::Card selectedCard() const { return cards::cardAt(model_->activeRows(), model_->selectedRow()); }

    void cardEnter() {
        const auto card = selectedCard();
        carddesk::perform(*model_, card, cards::defaultFor(card, model_->cardChoices));
    }

    void artifactDo(chat::ArtifactKey k) {
        auto& b = model_->artifactBrowser;
        const auto* e = b.current();
        if (!e) return;
        const std::string path = e->shown().path;
        auto copy = [&](const std::string& text, const std::string& what) {
            const auto c = chat::copyText(text, "/tmp/leviathan-yank.txt");
            carddesk::say(*model_, c.copied ? "copied " + what : "no clipboard, wrote " + c.destination, !c.copied);
        };
        if (k == chat::ArtifactKey::Open) carddesk::readShownArtifact(*model_);
        else if (k == chat::ArtifactKey::Editor) {
            carddesk::openEditor(*model_, {path, 0, 0});
            b.peekPath.clear();
        } else if (k == chat::ArtifactKey::YankPath) copy(path, path);
        else if (k == chat::ArtifactKey::YankText) copy(chat::readArtifact(path), "the text of " + e->name);
        else if (k == chat::ArtifactKey::Pipe) {
            const std::string text = chat::readArtifact(path);
            b.open = false;
            model_->pipeTextToComposer(text);
        }
    }

    // Keys of the pages a card opens. True when one of them took the key.
    bool cardKey(const inkcell::KeyEvent& event) {
        using inkcell::KeyCode;
        if (model_->cardMenu.open) {
            if (event.code == KeyCode::CtrlC) return false;
            const auto card = model_->cardMenu.card;
            carddesk::perform(*model_, card, chat::handleCardMenuKey(model_->cardMenu, event));
            return true;
        }
        if (model_->blockReader.open) {
            auto& r = model_->blockReader;
            if (r.searchMode || event.ctrl()) return false;
            if (r.help) {
                r.help = false;
                if (event.code == KeyCode::Escape || event.ch == '?') return true;
            }
            if (event.code == KeyCode::Character && event.ch == '?') {
                r.help = true;
                return true;
            }
            if (event.code == KeyCode::Enter) {
                carddesk::follow(*model_, chat::readerTarget(r));
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'E' && !r.path.empty()) {
                carddesk::openEditor(*model_, readerPlace(r));
                return true;
            }
            return false;
        }
        if (model_->artifactBrowser.open && !model_->contextCanvas.open) {
            const auto did = chat::handleArtifactKey(model_->artifactBrowser, event);
            if (did == chat::ArtifactKey::Ignored) {
                if (event.ctrl() && event.ch == 'a') model_->artifactBrowser.open = false;
                return event.code != KeyCode::CtrlC && event.ch != 'x';
            }
            artifactDo(did);
            return true;
        }
        return false;
    }

    static cards::Place readerPlace(const chat::BlockReaderState& r) {
        cards::Place p;
        p.path = r.path;
        const auto i = static_cast<size_t>(std::max(0, r.cursor));
        const int line = i < r.lineSource.size() ? r.lineSource[i] : 0;
        p.from = line + 1;
        if (r.diff) p.from = line < static_cast<int>(r.source.size()) ? cards::numbered(r.source[static_cast<size_t>(line)], "+-") : 0;
        return p;
    }

    inkcell::CommandRegistry readerHelp() const {
        const auto& r = model_->blockReader;
        inkcell::CommandRegistry reg;
        const auto to = chat::readerTarget(r);
        if (to.kind != cards::Target::None)
            addBlockHelp(reg, "Enter", "Go there", to.kind == cards::Target::File ? to.place.text() : to.name);
        if (!r.path.empty()) addBlockHelp(reg, "E", "Open in $EDITOR", readerPlace(r).text());
        addBlockHelp(reg, "h/j/k/l", "Move");
        addBlockHelp(reg, "w/b/e", "By word");
        addBlockHelp(reg, "u/d", "Half a page");
        addBlockHelp(reg, "g/G", "Top and end", r.refresh ? "at the end it follows new output" : "");
        addBlockHelp(reg, "/ n N", "Search", "next, previous");
        addBlockHelp(reg, "v/V", "Select", "characters / lines");
        addBlockHelp(reg, "y/Y", "Copy", "the selection or line / everything");
        addBlockHelp(reg, "p", "Put it in the prompt", "the selection, or everything");
        addBlockHelp(reg, "a", "Ask about it");
        addBlockHelp(reg, "i", r.showLineNumbers ? "Hide line numbers" : "Line numbers");
        addBlockHelp(reg, "`", r.wrap ? "Don't fold long lines" : "Fold long lines");
        addBlockHelp(reg, "Esc", "Back", r.back ? "to " + r.back->title : "to the chat");
        return reg;
    }

    void drawCardPages(inkcell::Surface& surface, inkcell::Rect p) const {
        if (model_->artifactBrowser.open && !model_->blockReader.open) {
            chat::drawArtifactBrowser(surface, p, model_->artifactBrowser);
            if (model_->artifactBrowser.help)
                chat::drawHelpOverlay(surface, p, chat::artifactHelp(model_->artifactBrowser), "ARTIFACTS");
        }
        if (model_->blockReader.open) {
            chat::drawBlockReader(surface, p, model_->blockReader);
            if (model_->blockReader.help) chat::drawHelpOverlay(surface, p, readerHelp(), "READER");
        }
        if (model_->contextCanvas.open) chat::drawContextCanvas(surface, p, model_->contextCanvas);
        if (model_->cardMenu.open) chat::drawCardMenu(surface, p, model_->cardMenu, cardRow());
        // These were pushed and never drawn: a yank or a failed open said nothing.
        if (const auto* n = model_->notificationStack.answer()) {
            const auto& c = model_->transcriptWrapCache;
            const bool page = model_->blockReader.open || model_->artifactBrowser.open || c.paintH < 1;
            chat::NotificationStack one;
            one.push(*n);
            chat::drawNotificationStrip(
                surface, page ? inkcell::Rect{p.x + 2, p.bottom() - 1, p.w - 4, 1}
                              : inkcell::Rect{c.paintX, c.paintY + c.paintH - 1, c.paintW, 1}, one);
        }
    }

    // The screen row of the selected card's first visible line.
    int cardRow() const {
        const auto& c = model_->transcriptWrapCache;
        for (int y = c.paintY; y < c.paintY + c.paintH; ++y)
            if (model_->blockAt(c.paintX, y) == model_->selectedBlock) return y;
        return c.paintY;
    }

    bool on_mouse(const inkcell::KeyEvent& ev) override {
        using inkcell::MouseButton;
        const bool wheel = ev.mouse_button == MouseButton::WheelUp || ev.mouse_button == MouseButton::WheelDown;
        const int by = ev.mouse_button == MouseButton::WheelUp ? -3 : 3;
        if (!wheel && !ev.mouse_press) return false;
        if (model_->cmdPalette.open) return true;
        if (model_->helpVisible) {
            if (!wheel) model_->helpVisible = false, model_->closeModalFocus("help");
            return true;
        }
        const auto& paint = model_->transcriptWrapCache;
        const bool overChat = ev.mouse_y >= paint.paintY && ev.mouse_y < paint.paintY + paint.paintH;
        if (model_->askActive && !(wheel && overChat)) return askMouse(ev);
        if (model_->cardMenu.open) {
            const auto card = model_->cardMenu.card;
            carddesk::perform(*model_, card, chat::handleCardMenuMouse(model_->cardMenu, ev));
            return true;
        }
        if (model_->contextCanvas.open) return true;
        if (model_->blockReader.open) {
            auto& r = model_->blockReader;
            const int page = std::max(1, r.body_rect.h);
            r.help = false;
            if (wheel) {
                // The view moves and takes the cursor along only when it must.
                r.scroll = std::max(0, std::min(r.scroll + by, static_cast<int>(r.lines.size()) - page));
                r.cursor = std::max(r.scroll, std::min(r.cursor, std::min(r.scroll + page, static_cast<int>(r.lines.size())) - 1));
                return true;
            }
            const int line = r.scroll + ev.mouse_y - r.body_rect.y;
            if (ev.mouse_button != MouseButton::Left || ev.mouse_y < r.body_rect.y ||
                line >= static_cast<int>(r.lines.size())) return true;
            r.cursor = line;
            r.cursorCol = 0;
            carddesk::follow(*model_, chat::readerTarget(r));
            return true;
        }
        if (model_->artifactBrowser.open) {
            artifactDo(chat::handleArtifactMouse(model_->artifactBrowser, ev));
            return true;
        }
        if (wheel) {
            if (by < 0) model_->transcriptView.stick_bottom = false;
            model_->transcriptView.scroll_by(by);
            return true;
        }
        if (!overChat) {
            if (ev.mouse_button == MouseButton::Left && ev.mouse_y >= paint.paintY + paint.paintH) model_->focusComposer();
            return true;
        }
        const int block = model_->blockAt(ev.mouse_x, ev.mouse_y);
        const bool right = ev.mouse_button == MouseButton::Right;
        if (block < 0 || (ev.mouse_button != MouseButton::Left && !right)) return true;
        if (!right && model_->cardClick == 2) return true;
        // Select without moving the page under the pointer.
        const auto view = model_->transcriptView;
        model_->focusTimeline();
        model_->selectedBlock = block;
        model_->markProjFull();
        model_->forceFullProject_ = true;
        model_->rebuildViews();
        model_->selectionNavPending = false;
        model_->transcriptView.offset = view.offset;
        model_->transcriptView.stick_bottom = view.stick_bottom;
        if (right) carddesk::perform(*model_, selectedCard(), "menu");
        else if (model_->cardClick == 0) cardEnter();
        return true;
    }

    // ------------------------------------------------------------------
    // on_key - the chat input contract. Order matters and is the whole
    // reason this reads as a wall: modal surfaces claim keys first, then
    // composer editing, then chat-level shortcuts, then delegation to the
    // shared timeline/scroll model. Any new key must be added at the
    // narrowest layer that owns it, or it will shadow a composer binding.
    // ------------------------------------------------------------------
    bool on_key(const inkcell::KeyEvent& event) override {
        using inkcell::KeyCode;

        if (model_->askActive) {
            // Ctrl-X stops the run from here too; the chat behind scrolls.
            if (event.code == KeyCode::Character && event.ctrl() && event.ch == 'x') {
                stopAgentLoop("ctrl-x");
                return true;
            }
            if ((event.code == KeyCode::ArrowUp || event.code == KeyCode::ArrowDown) && event.alt()) {
                model_->transcriptView.stick_bottom = false;
                model_->transcriptView.scroll_by(event.code == KeyCode::ArrowUp ? -3 : 3);
                return true;
            }
            return askKey(event);
        }

        // Command palette (ctrl-p / space×2 when not typing)
        if (model_->cmdPalette.open && !model_->cmdPalette.closing) {
            std::string action;
            if (components::handleCmdPaletteKey(model_->cmdPalette, event, &action)) {
                if (!model_->cmdPalette.open || model_->cmdPalette.closing)
                    model_->closeModalFocus("palette");
                if (!action.empty()) runPaletteAction(action);
                return true;
            }
        }
        if (event.code == KeyCode::Character && event.ctrl() &&
            (event.ch == 'p' || event.ch == 'P')) {
            model_->cmdPalette.toggle(components::chatCommands());
            if (model_->cmdPalette.open && !model_->cmdPalette.closing)
                model_->openModalFocus("palette");
            else
                model_->closeModalFocus("palette");
            return true;
        }

        // Help-overlay own Esc/?. Always closes first, regardless of focus rung.
        if (model_->helpVisible &&
            (event.code == KeyCode::Escape ||
             (event.code == KeyCode::Character && event.ch == '?'))) {
            model_->helpVisible = false;
            model_->closeModalFocus("help");
            return true;
        }

        if (cardKey(event)) return true;

        // Esc ladder (pi-like): never quit, never route to dashboard, never
        // drill-back. Esc only dismisses overlays / toggles focus rungs.
        // Navigation: `m` → main, Backspace/h → goBack (when not typing).
        if (event.code == KeyCode::Escape) {
            if (!model_->tabMatches.empty()) {
                model_->clearTabCompletion();
                return true;
            }
            if (model_->blockVisualMode != ShellModel::BlockVisualMode::None) {
                model_->blockVisualMode = ShellModel::BlockVisualMode::None;
                return true;  // keep selection; Esc again follows the ladder
            }
            if (model_->blockReader.open) {
                if (model_->blockReader.visual != chat::ReaderVisual::None) {
                    model_->blockReader.visual = chat::ReaderVisual::None;
                    return true;
                }
                chat::popBlockReader(model_->blockReader);
                return true;
            }
            // Only error/warn/sticky alerts consume Esc. Info pulses (route-in,
            // "no active turn") auto-expire and must not steal focus rungs.
            if (const auto* top = model_->notificationStack.top()) {
                if (top->severity == "error" || top->severity == "warn" ||
                    top->lifetimeMs <= 0) {
                    model_->notificationStack.dismissTop();
                    return true;
                }
            }
            if (model_->cmdPalette.open && !model_->cmdPalette.closing) {
                model_->cmdPalette.requestClose();
                model_->closeModalFocus("palette");
                return true;
            }
            if (model_->composer.focused) {
                // Composer owned focus — drop to timeline without stomp-scrolling.
                model_->focusTimeline();
                return true;
            }
            if (model_->timelineFocus) {
                // Return focus to composer; stay on this scene/agent path.
                model_->focusComposer();
                return true;
            }
            // Idle / no rung — still consume so Esc never becomes quit.
            return true;
        }

        // Context canvas overlay owns keys while open.
        if (model_->contextCanvas.open) {
            auto& cv = model_->contextCanvas;
            const int cols = std::max(1, cv.lastCols);
            auto clampCursor = [&]() {
                if (cv.cursor < 0) cv.cursor = 0;
                if (!cv.rows.empty() && cv.cursor >= (int)cv.rows.size())
                    cv.cursor = (int)cv.rows.size() - 1;
            };
            auto followCursor = [&]() {
                const int gx = cols > 0 ? cv.cursor / cols : 0;
                const int gy = cols > 0 ? cv.cursor % cols : 0;
                (void)gx;
                if (cv.cursor / cols < cv.panY) cv.panY = cv.cursor / cols;
                if (gy < cv.panX) cv.panX = gy;
                if (cv.cursor / cols >= cv.panY + 8) cv.panY = cv.cursor / cols - 7;
                if (gy >= cv.panX + cols) cv.panX = gy - cols + 1;
                if (cv.panX < 0) cv.panX = 0;
                if (cv.panY < 0) cv.panY = 0;
            };
            if (event.code == KeyCode::Escape ||
                (event.code == KeyCode::Character && event.ch == 'q' && !event.ctrl())) {
                // Sync canvas cursor back into the shared selection currency
                // (blockRowIndex domain) so Stream/Compact/Alt resume on the
                // same block the operator landed on in the canvas.
                for (int i = 0; i < static_cast<int>(model_->blockRowIndex.size()); ++i) {
                    if (model_->blockRowIndex[static_cast<size_t>(i)] == cv.cursor) {
                        model_->selectedBlock = i;
                        break;
                    }
                }
                cv.open = false;
                model_->rebuildViews();
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'r' && !event.ctrl()) {
                const int prevCursorRow = cv.cursor;
                cv.rows.assign(model_->activeRows().begin(), model_->activeRows().end());
                cv.cursor = std::max(0, std::min(prevCursorRow, (int)cv.rows.size() - 1));
                if (!cv.rows.empty() && cv.cursor < 0) cv.cursor = 0;
                followCursor();
                model_->dashboard.flashNotice("canvas refreshed");
                return true;
            }
            if (event.code == KeyCode::Character && !event.ctrl()) {
                bool handled = true;
                switch (event.ch) {
                    case 'h': cv.cursor -= 1; break;
                    case 'l': cv.cursor += 1; break;
                    case 'j': cv.cursor += cols; break;
                    case 'k': cv.cursor -= cols; break;
                    case 'g': cv.cursor = 0; break;
                    case 'G': cv.cursor = (int)cv.rows.size() - 1; break;
                    case '+': case '=': cv.zoom = std::min(3, cv.zoom + 1); break;
                    case '-': cv.zoom = std::max(1, cv.zoom - 1); break;
                    default: handled = false; break;
                }
                if (handled) { clampCursor(); followCursor(); return true; }
            }
            if (event.code == KeyCode::Enter) {
                if (cv.cursor >= 0 && cv.cursor < (int)cv.rows.size()) {
                    const auto& r = cv.rows[static_cast<size_t>(cv.cursor)];
                    chat::closeBlockReader(model_->blockReader);
                    std::string title = r.title.empty() ? std::string(timelineKindName(r.kind)) : r.title;
                    std::string body = r.body.empty() ? r.title : r.body;
                    cv.open = false;
                    chat::openBlockReader(model_->blockReader, title, body, model_->markdownBackend);
                }
                return true;
            }
            return true;  // modal
        }

        // Block reader owns keys while open (cursor / visual / yank / close).
        if (model_->blockReader.open) {
            auto& br = model_->blockReader;
            const int viewH = std::max(4, model_->transcriptView.viewport_h);
            // Search input mode: type query, Enter run, Esc cancel.
            if (br.searchMode) {
                if (event.code == KeyCode::Escape) {
                    br.searchMode = false;
                    br.searchQuery.clear();
                    return true;
                }
                if (event.code == KeyCode::Enter) {
                    br.lastSearch = br.searchQuery;
                    br.searchMode = false;
                    if (!chat::readerSearchStep(br, +1, viewH) && !br.lastSearch.empty()) {
                        chat::Notification n;
                        n.id = "reader-search";
                        n.source = "reader";
                        n.severity = "warn";
                        n.lifetimeMs = metrics::kNoticeNormalMs;
                        n.title = "no match: " + br.lastSearch;
                        model_->notificationStack.push(std::move(n));
                    }
                    return true;
                }
                if (event.code == KeyCode::Backspace) {
                    if (!br.searchQuery.empty()) br.searchQuery.pop_back();
                    return true;
                }
                if (event.code == KeyCode::Character && !event.ctrl() && event.ch >= 32 &&
                    event.ch < 127) {
                    br.searchQuery.push_back(static_cast<char>(event.ch));
                    return true;
                }
                return true;
            }
            // Esc: leave visual first, then close.
            if (event.code == KeyCode::Escape) {
                if (br.visual != chat::ReaderVisual::None) {
                    br.visual = chat::ReaderVisual::None;
                    return true;
                }
                chat::popBlockReader(br);
                return true;
            }
            if (event.code == KeyCode::Backspace) {
                chat::closeBlockReader(br);
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == '/' && !event.ctrl()) {
                br.searchMode = true;
                br.searchQuery.clear();
                br.visual = chat::ReaderVisual::None;
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'n' && !event.ctrl() &&
                !event.shift()) {
                if (!chat::readerSearchStep(br, +1, viewH)) {
                    chat::Notification n;
                    n.id = "reader-search";
                    n.source = "reader";
                    n.severity = "warn";
                    n.lifetimeMs = metrics::kNoticeBriefMs;
                    n.title = br.lastSearch.empty() ? "no search — press /" : "no more matches";
                    model_->notificationStack.push(std::move(n));
                }
                return true;
            }
            if (event.code == KeyCode::Character &&
                (event.ch == 'N' || (event.ch == 'n' && event.shift())) && !event.ctrl()) {
                if (!chat::readerSearchStep(br, -1, viewH)) {
                    chat::Notification n;
                    n.id = "reader-search";
                    n.source = "reader";
                    n.severity = "warn";
                    n.lifetimeMs = metrics::kNoticeBriefMs;
                    n.title = br.lastSearch.empty() ? "no search — press /" : "no more matches";
                    model_->notificationStack.push(std::move(n));
                }
                return true;
            }
            // Visual mode toggles
            if (event.code == KeyCode::Character && event.ch == 'v' && !event.ctrl() &&
                !event.shift()) {
                if (br.visual == chat::ReaderVisual::Char) {
                    br.visual = chat::ReaderVisual::None;
                } else {
                    br.visual = chat::ReaderVisual::Char;
                    br.selAnchor = br.cursor;
                    br.selAnchorCol = br.cursorCol;
                }
                return true;
            }
            if (event.code == KeyCode::Character &&
                (event.ch == 'V' || (event.ch == 'v' && event.shift())) && !event.ctrl()) {
                if (br.visual == chat::ReaderVisual::Line) {
                    br.visual = chat::ReaderVisual::None;
                } else {
                    br.visual = chat::ReaderVisual::Line;
                    br.selAnchor = br.cursor;
                    br.selAnchorCol = 0;
                }
                return true;
            }
            if (event.code == KeyCode::ArrowUp ||
                (event.code == KeyCode::Character && (event.ch == 'k' || event.ch == 'K') &&
                 !event.ctrl())) {
                chat::moveReaderCursor(br, -1, 0, viewH);
                return true;
            }
            if (event.code == KeyCode::ArrowDown ||
                (event.code == KeyCode::Character && (event.ch == 'j' || event.ch == 'J') &&
                 !event.ctrl())) {
                chat::moveReaderCursor(br, 1, 0, viewH);
                return true;
            }
            if (event.code == KeyCode::ArrowLeft ||
                (event.code == KeyCode::Character && event.ch == 'h' && !event.ctrl() &&
                 !event.shift())) {
                chat::moveReaderCursor(br, 0, -1, viewH);
                return true;
            }
            if (event.code == KeyCode::ArrowRight ||
                (event.code == KeyCode::Character && event.ch == 'l' && !event.ctrl())) {
                chat::moveReaderCursor(br, 0, 1, viewH);
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'w' && !event.ctrl()) {
                chat::readerWordForward(br, viewH);
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'b' && !event.ctrl()) {
                chat::readerWordBack(br, viewH);
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'e' && !event.ctrl()) {
                chat::readerWordEnd(br, viewH);
                return true;
            }
            if (event.code == KeyCode::PageUp ||
                (event.code == KeyCode::Character && event.ch == 'u' && !event.ctrl())) {
                chat::moveReaderCursor(br, -std::max(1, viewH / 2), 0, viewH);
                return true;
            }
            if (event.code == KeyCode::PageDown ||
                (event.code == KeyCode::Character && event.ch == 'd' && !event.ctrl())) {
                chat::moveReaderCursor(br, std::max(1, viewH / 2), 0, viewH);
                return true;
            }
            if (event.code == KeyCode::Home ||
                (event.code == KeyCode::Character && event.ch == 'g' && !event.shift() &&
                 !event.ctrl())) {
                br.cursor = 0;
                br.cursorCol = 0;
                chat::readerEnsureCursorVisible(br, viewH);
                return true;
            }
            if (event.code == KeyCode::End ||
                (event.code == KeyCode::Character && event.ch == 'G' && !event.ctrl())) {
                br.cursor = std::max(0, static_cast<int>(br.lines.size()) - 1);
                br.cursorCol = 0;
                chat::readerEnsureCursorVisible(br, viewH);
                return true;
            }
            if (event.code == KeyCode::Character && (event.ch == 'y' || event.ch == 'Y') &&
                !event.ctrl()) {
                std::string yank = chat::readerYankText(br);
                // yy on no visual with count? single y yanks selection or line.
                // Double-y (yy) yanks whole body when not in visual — use Y for whole.
                if (event.ch == 'Y' && br.visual == chat::ReaderVisual::None)
                    yank = br.body;
                auto copied = chat::copyText(yank, "/tmp/leviathan-yank.txt");
                chat::Notification n;
                n.id = "yank";
                n.source = "reader";
                n.lifetimeMs = metrics::kNoticeExtendedMs;
                n.severity = copied.copied ? "info" : "warn";
                n.title = copied.copied
                              ? (std::string("yanked ") + std::to_string(yank.size()) + "B")
                              : ("yank → " + copied.destination);
                model_->notificationStack.push(std::move(n));
                br.visual = chat::ReaderVisual::None;
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'i' && !event.ctrl()) {
                br.showLineNumbers = !br.showLineNumbers;
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == '`' && !event.ctrl()) {
                br.wrap = !br.wrap;
                br.wrapW = -1;  // force rewrap at new setting
                return true;
            }
            // Chat powers (reader): p pipe selection to composer, a ask
            // with the selection staged as context.
            if (event.code == KeyCode::Character && event.ch == 'p' && !event.ctrl() &&
                !event.shift()) {
                std::string text = br.visual != chat::ReaderVisual::None
                                       ? chat::readerYankText(br)
                                       : br.body;
                chat::closeBlockReader(br);
                if (!text.empty()) model_->pipeTextToComposer(text);
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'a' && !event.ctrl() &&
                !event.shift()) {
                std::string text = br.visual != chat::ReaderVisual::None
                                       ? chat::readerYankText(br)
                                       : br.body;
                chat::closeBlockReader(br);
                if (!text.empty()) {
                    model_->pendingAskContext = text;
                    model_->composer.value = "/ask ";
                    model_->composer.cursor = 5;
                    model_->focusComposer();
                }
                return true;
            }
            return true;  // swallow other keys while reader is up
        }

        // Vet-fix: Backspace is NEVER navigation while composer is focused
        // (`i` / interactive type mode). Operator hard rule after repeated
        // UX breakage: in type mode Backspace deletes glyphs only (handled
        // later by composer.handle_key). Navigation Backspace only when
        // composer is unfocused (timeline / selection mode).
        // Drilldown-aware when navigating: pop one level, else main.
        if (event.code == KeyCode::Backspace && !model_->askActive &&
            !model_->helpVisible && !model_->cmdPalette.open &&
            !model_->composer.focused) {
            if (!model_->atRoot()) {
                model_->goBack();
            } else {
                model_->requestRoute(PendingRoute::Main);
            }
            return true;
        }

        if (model_->helpVisible) {
            if (event.code == KeyCode::Escape ||
                (event.code == KeyCode::Character && event.ch == '?')) {
                model_->helpVisible = false;
                model_->closeModalFocus("help");
            }
            return true;
        }

        // Pi UX: 1st Ctrl-C cancels in-flight turn / ask; 2nd (when idle) exits.
        // Engine no longer hard-quits before the scene sees Ctrl-C.
        if (event.code == KeyCode::CtrlC) {
            if (model_->running || model_->askActive) {
                stopAgentLoop("ctrl-c");
            } else {
                model_->requestRoute(PendingRoute::Quit);
            }
            return true;  // always consume — never fall through to engine hard-quit
        }
        // Ctrl-X always means stop the loop (never quit) — explicit kill switch.
        if (event.code == KeyCode::Character && event.ctrl() &&
            (event.ch == 'x' || event.ch == 'X')) {
            stopAgentLoop("ctrl-x");
            return true;
        }
        // Global view toggles / transcript scroll that must work while typing.
        // (plain t/r only fire via keymap when the composer is unfocused).
        //
        // Fixed complementary bind (no mode toggle):
        //   j/k       → block select (history focus only)
        //   Ctrl-J/K  → fine transcript scroll ±1 (history + composer)
        //   ↑/↓       → fine transcript scroll ±1 (history focus)
        if (event.code == KeyCode::Character && event.ctrl()) {
            // Completion dropdown open: ctrl-j/k traverse rows (down/up).
            if (model_->composer.focused && !model_->tabMatches.empty() &&
                (event.ch == 'j' || event.ch == 'J' || event.ch == 'k' || event.ch == 'K')) {
                cycleCompletion((event.ch == 'j' || event.ch == 'J') ? 1 : -1);
                return true;
            }
            if (event.ch == 't' || event.ch == 'T') {
                model_->showThoughts = !model_->showThoughts;
                model_->markProjFull();
                model_->forceFullProject_ = true;
                model_->transcriptWrapCache.invalidate();
                ++model_->transcriptVersion;
                model_->rebuildViews();
                persistUiPrefs(*model_);
                return true;
            }
            // Ctrl-A: artifacts browser (when composer not focused; the
            // textarea keeps Ctrl-A = line-home while editing).
            // Ctrl-G: infinite context canvas (snapshot rows at open).
            if (event.ch == 'g' && event.ctrl()) {  // canvas toggle (no composer binding conflicts)
                auto& cv = model_->contextCanvas;
                if (cv.open) {
                    cv.open = false;
                } else {
                    { const auto& ar = model_->activeRows(); cv.rows.assign(ar.begin(), ar.end()); }
                    cv.open = true;
                    cv.panX = 0; cv.panY = 0;
                    cv.cursor = 0;
                    if (model_->selectedBlock >= 0 &&
                        model_->selectedBlock < (int)model_->blockRowIndex.size()) {
                        const int ri = model_->blockRowIndex[static_cast<size_t>(model_->selectedBlock)];
                        if (ri >= 0 && ri < (int)cv.rows.size()) cv.cursor = ri;
                    }
                }
                return true;
            }
            if (event.ch == 'a' && event.ctrl() && !model_->composer.focused) {
                chat::openArtifactBrowser(model_->artifactBrowser);
                return true;
            }
            // Ctrl-O: cycle stream → compact.
            // Ctrl-Shift-O: truncate bodies.
            if (event.ch == 'o' || event.ch == 'O') {
                if (event.shift()) {
                    model_->toggleTruncateBodies();
                    model_->dashboard.flashNotice(
                        model_->truncateBodies ? "bodies · truncated"
                                               : "bodies · full");
                } else {
                    model_->chatBodyMode = (model_->chatBodyMode + 1) % 4;
                    static const char* kNames[] = {"stream", "compact", "alt", "agent debug"};
                    model_->dashboard.flashNotice(
                        std::string("view · ") +
                        kNames[model_->chatBodyMode % 4] + "  (ctrl-o)");
                }
                persistUiPrefs(*model_);
                return true;
            }
            // Cycle chat footer pane (live / session / engine) under the prompt.
            if (event.ch == 'f' || event.ch == 'F') {
                model_->chatFooterPane = chat::nextFooterPane(model_->chatFooterPane, +1);
                persistUiPrefs(*model_);
                return true;
            }
            if (event.ch == 'r' || event.ch == 'R') {
                model_->showRaw = !model_->showRaw;
                model_->markProjFull();
                model_->rebuildViews();
                persistUiPrefs(*model_);
                return true;
            }
            // Manifest paging: Ctrl-J/K cycle Chat→Workflows→Tools→Relics→Feeds
            // of the ACTIVE agent (hub convention: j=prev, k=next). Falls
            // through to fine scroll when the ring has only Chat.
            if (event.ch == 'j' || event.ch == 'J' || event.ch == 'k' || event.ch == 'K') {
                if (model_->cycleManifestPage((event.ch == 'j' || event.ch == 'J') ? -1 : 1))
                    return true;
            }
            // Fine scroll when the composer is unfocused. While typing, Ctrl-K/U/W
            // belong to TextArea (kill-line / kill-to-bol / kill-word).
            if (event.ch == 'j' || event.ch == 'J') {
                model_->transcriptView.scroll_by(1);
                return true;
            }
            if ((event.ch == 'k' || event.ch == 'K') &&
                (!model_->composer.focused || model_->timelineFocus)) {
                model_->transcriptView.scroll_by(-1);
                return true;
            }
        }

        // Agent debug page scroll (bodyMode 3). Handled before timeline nav so
        // j/k/PgUp/PgDn move the debug window, not hidden block selection.
        // Alt view kind filter + filtered j/k navigation (bodyMode 2).
        if (model_->chatBodyMode == 2 && !model_->composer.focused) {
            auto visibleBlocks = [&]() {
                std::vector<int> out;
                const auto& rows = model_->activeRows();
                for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
                    const auto& r = rows[static_cast<size_t>(i)];
                    if (r.kind == TimelineKind::Thought && !model_->showThoughts) continue;
                    if (r.kind == TimelineKind::Stream && !model_->showRaw) continue;
                    if (r.kind == TimelineKind::Log && r.body.empty() && r.title.empty()) continue;
                    if (chat::altRowMatchesFilter(r, model_->altBlockFilter)) out.push_back(i);
                }
                if (out.empty() && model_->altBlockFilter != 0) {
                    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
                        const auto& r = rows[static_cast<size_t>(i)];
                        if (r.kind == TimelineKind::Thought && !model_->showThoughts) continue;
                        if (r.kind == TimelineKind::Stream && !model_->showRaw) continue;
                        out.push_back(i);
                    }
                }
                return out;
            };
            if (event.code == KeyCode::Character && !event.ctrl() &&
                (event.ch == 'f' || event.ch == 'F')) {
                model_->altBlockFilter = (model_->altBlockFilter + 1) % 7;
                model_->altInspectorScroll = 0;
                auto vis = visibleBlocks();
                if (!vis.empty()) model_->selectedBlock = vis.front();
                model_->markProjFull();
                model_->rebuildViews();
                model_->dashboard.flashNotice(
                    std::string("alt blocks · filter ") +
                    chat::altBlockFilterName(model_->altBlockFilter));
                return true;
            }
            if (event.code == KeyCode::Character && !event.ctrl() &&
                (event.ch == 'j' || event.ch == 'J' || event.ch == 'k' || event.ch == 'K')) {
                auto vis = visibleBlocks();
                if (!vis.empty()) {
                    int cur = 0;
                    for (int i = 0; i < static_cast<int>(vis.size()); ++i)
                        if (vis[static_cast<size_t>(i)] == model_->selectedBlock) { cur = i; break; }
                    const int next = (event.ch == 'j' || event.ch == 'J')
                                         ? std::min(static_cast<int>(vis.size()) - 1, cur + 1)
                                         : std::max(0, cur - 1);
                    model_->selectedBlock = vis[static_cast<size_t>(next)];
                    model_->altInspectorScroll = 0;
                    model_->markProjFull();
                    model_->rebuildViews();
                }
                return true;
            }
        }
        // Alt view inspector scroll (bodyMode 2): PgUp/PgDn only (j/k selects).
        if (model_->chatBodyMode == 2 && !model_->composer.focused &&
            (event.code == KeyCode::PageUp || event.code == KeyCode::PageDown)) {
            const int step = 8;
            if (event.code == KeyCode::PageUp)
                model_->altInspectorScroll = std::max(0, model_->altInspectorScroll - step);
            else
                model_->altInspectorScroll =
                    std::min(model_->altInspectorMaxScroll, model_->altInspectorScroll + step);
            model_->dashboard.bumpNavActivity();
            return true;
        }
        if (model_->chatBodyMode == 3 &&
            (model_->timelineFocus || !model_->composer.focused)) {
            auto scrollDebug = [&](int delta) {
                (void)delta;
                return true;
            };
            (void)scrollDebug;
            if (event.code == KeyCode::PageUp) {
                model_->agentDebugScroll = std::max(0, model_->agentDebugScroll - 8);
                model_->dashboard.bumpNavActivity();
                return true;
            }
            if (event.code == KeyCode::PageDown) {
                model_->agentDebugScroll =
                    std::min(model_->agentDebugMaxScroll, model_->agentDebugScroll + 8);
                model_->dashboard.bumpNavActivity();
                return true;
            }
            if (event.code == KeyCode::Character && !event.ctrl() &&
                (event.ch == 'g')) {
                model_->agentDebugScroll = 0;
                model_->dashboard.bumpNavActivity();
                return true;
            }
            if (event.code == KeyCode::Character && !event.ctrl() &&
                (event.ch == 'G')) {
                model_->agentDebugScroll = model_->agentDebugMaxScroll;
                model_->dashboard.bumpNavActivity();
                return true;
            }
            if (event.code == KeyCode::Character && !event.ctrl() &&
                (event.ch == 'k' || event.ch == 'K')) {
                model_->agentDebugScroll = std::max(0, model_->agentDebugScroll - 1);
                model_->dashboard.bumpNavActivity();
                return true;
            }
            if (event.code == KeyCode::Character && !event.ctrl() &&
                (event.ch == 'j' || event.ch == 'J')) {
                model_->agentDebugScroll =
                    std::min(model_->agentDebugMaxScroll, model_->agentDebugScroll + 1);
                model_->dashboard.bumpNavActivity();
                return true;
            }
        }
        if (model_->timelineFocus || !model_->composer.focused) {
            // Leader-leader only when composer doesn't own space
            if (event.code == KeyCode::Character && !event.ctrl() && event.ch == ' ') {
                if (model_->cmdPalette.noteSpace()) {
                    model_->cmdPalette.show(components::chatCommands());
                    model_->openModalFocus("palette");
                    return true;
                }
                return true;
            }
            if (event.code == KeyCode::Character && !event.ctrl())
                model_->cmdPalette.clearLeader();

            if (event.code == KeyCode::Character && (event.ch == 'm' || event.ch == 'M')) {
                model_->requestRoute(PendingRoute::Main);
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == '?') {
                model_->helpVisible = true;
                model_->helpOpenedAtMs = model::DashboardState::nowMs();
                model_->openModalFocus("help");
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'T') {
                theme::toggle();
                return true;
            }
            // Escape handled in the top ladder (no goBack / no main route).
            // Complementary binds — no sticky mode, no Tab toggle:
            //   j/k      block select (+ viewport follows selection)
            //   Ctrl-J/K fine scroll (global ctrl block; also while typing)
            //   ↑/↓      fine scroll
            //   PgUp/Dn  half-page · Home/End ends
            if (event.code == KeyCode::ArrowUp) {
                model_->transcriptView.scroll_by(-1);  // unlocks stick unless at end
                return true;
            }
            if (event.code == KeyCode::ArrowDown) {
                model_->transcriptView.scroll_by(1);
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'k' && !event.ctrl()) {
                model_->selectDelta(-1);
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'j' && !event.ctrl()) {
                model_->selectDelta(1);
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'z' && !event.ctrl()) {
                model_->toggleSelectedCollapsed();
                return true;
            }
            // gg = top block, G = bottom block (vim-ish; history/nav mode only)
            if (event.code == KeyCode::Character && event.ch == 'g' && !event.shift() &&
                !event.ctrl()) {
                // double-g: simple sticky — second g within same focus does edge
                static int64_t lastGms = 0;
                using clock = std::chrono::steady_clock;
                const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        clock::now().time_since_epoch())
                                        .count();
                if (now - lastGms < metrics::kRepeatedKeyGuardMs) {
                    model_->selectEdge(false);  // gg → top
                    lastGms = 0;
                } else {
                    lastGms = now;
                    // single g still refreshes nested (legacy)
                    model_->refreshNested();
                }
                return true;
            }
            if (event.code == KeyCode::Character && (event.ch == 'G') && !event.ctrl()) {
                model_->selectEdge(true);  // G → bottom
                return true;
            }
            // Shift-[ / Shift-] → skip 4 blocks (smooth via ensureSelectionVisible)
            if (event.code == KeyCode::Character && event.shift() && !event.ctrl() &&
                (event.ch == '{' || event.ch == '[')) {
                model_->selectDelta(-4);
                return true;
            }
            if (event.code == KeyCode::Character && event.shift() && !event.ctrl() &&
                (event.ch == '}' || event.ch == ']')) {
                model_->selectDelta(4);
                return true;
            }
            // v/V block visual modes (timeline focus; the copies inside the
            // reader branch belong to the reader overlay only).
            if (event.code == KeyCode::Character && event.ch == 'v' && !event.ctrl() &&
                !event.shift()) {
                if (model_->blockVisualMode == ShellModel::BlockVisualMode::Pick) {
                    model_->blockVisualMode = ShellModel::BlockVisualMode::None;
                } else {
                    model_->blockVisualMode = ShellModel::BlockVisualMode::Pick;
                    model_->blockVisualAnchor = model_->selectedBlock;
                    model_->toggleBlockSelection();
                }
                model_->markProjFull();
                model_->rebuildViews();
                model_->dashboard.flashNotice(
                    model_->blockVisualMode == ShellModel::BlockVisualMode::Pick
                        ? "visual pick · j/k toggle · Esc done"
                        : "visual off");
                return true;
            }
            if (event.code == KeyCode::Character &&
                (event.ch == 'V' || (event.ch == 'v' && event.shift())) && !event.ctrl()) {
                if (model_->blockVisualMode == ShellModel::BlockVisualMode::Range) {
                    model_->blockVisualMode = ShellModel::BlockVisualMode::None;
                } else {
                    model_->blockVisualMode = ShellModel::BlockVisualMode::Range;
                    model_->blockVisualAnchor = model_->selectedBlock;
                    model_->applyBlockVisualAfterMove();
                }
                model_->markProjFull();
                model_->rebuildViews();
                model_->dashboard.flashNotice(
                    model_->blockVisualMode == ShellModel::BlockVisualMode::Range
                        ? "visual range · j/k extend · Esc done"
                        : "visual off");
                return true;
            }
            // Z: collapse/expand all blocks of the selected block's kind.
            if (event.code == KeyCode::Character && event.ch == 'Z' && !event.ctrl()) {
                bool collapsed = model_->toggleCollapseAllOfSelectedKind();
                model_->dashboard.flashNotice(collapsed ? "collapsed all same-kind blocks · u undo"
                                                        : "expanded all same-kind blocks · u undo");
                return true;
            }
            // F → fork the active session (deep copy, same as /fork; hub
            // Sessions f does the same from the list).
            if (event.code == KeyCode::Character && event.ch == 'F' && !event.ctrl()) {
                forkActiveSession();
                return true;
            }
            // y → yank selected block body; Y → yank block REFERENCES
            // (stable block/action/ctx:// refs to paste into a prompt).
            if (event.code == KeyCode::Character && (event.ch == 'y' || event.ch == 'Y') &&
                !event.ctrl()) {
                const bool refs = (event.ch == 'Y');
                std::string body = refs ? model_->selectedBlocksRefs()
                                        : model_->selectedBlocksText();
                chat::Notification n;
                n.id = "yank";
                n.source = "yank";
                n.lifetimeMs = metrics::kNoticeMediumMs;
                if (body.empty()) {
                    n.severity = "info";
                    n.title = refs ? "nothing to reference" : "nothing to yank";
                } else {
                    auto copied = chat::copyText(body, "/tmp/leviathan-yank.txt");
                    n.severity = copied.copied ? "info" : "warn";
                    n.title = copied.copied
                                  ? ((refs ? "yanked refs " : "yanked ") +
                                     std::to_string(body.size()) + "B")
                                  : ("yank → " + copied.destination);
                }
                model_->notificationStack.push(std::move(n));
                return true;
            }
            // Block operators: x delete · J/K move down/up · u undo · U redo
            if (event.code == KeyCode::Character && !event.ctrl() &&
                (event.ch == 'x' || event.ch == 'J' || event.ch == 'K' ||
                 event.ch == 'u' || event.ch == 'U')) {
                chat::Notification n;
                n.id = "blockop";
                n.source = "chat";
                n.lifetimeMs = metrics::kNoticeMediumMs;
                if (event.ch == 'x') {
                    const size_t count = model_->blockOpTargetRowIndices().size();
                    if (model_->deleteSelectedBlocksOp()) {
                        n.severity = "info";
                        n.title = "deleted " + std::to_string(count) + " block(s) · u undo";
                    } else if (model_->running) {
                        n.severity = "warn";
                        n.title = "block op · turn live (stop first)";
                    } else {
                        n.severity = "warn";
                        n.title = "no block selected";
                    }
                } else if (event.ch == 'J' || event.ch == 'K') {
                    const int dir = event.ch == 'J' ? 1 : -1;
                    if (model_->moveSelectedBlocksOp(dir)) {
                        n.severity = "info";
                        n.title = dir > 0 ? "moved block(s) down · u undo"
                                          : "moved block(s) up · u undo";
                    } else if (model_->running) {
                        n.severity = "warn";
                        n.title = "block op · turn live (stop first)";
                    } else {
                        n.severity = "warn";
                        n.title = "cannot move further";
                    }
                } else if (event.ch == 'u') {
                    if (model_->undoBlockOp()) {
                        n.severity = "info";
                        n.title = "undo block op";
                    } else {
                        n.severity = "info";
                        n.title = "nothing to undo";
                    }
                } else {
                    if (model_->redoBlockOp()) {
                        n.severity = "info";
                        n.title = "redo block op";
                    } else {
                        n.severity = "info";
                        n.title = "nothing to redo";
                    }
                }
                model_->notificationStack.push(std::move(n));
                return true;
            }
            // Chat powers: multi-select blocks (Space), pop exchange
            // (Ctrl-Z), pipe selection to composer (p), ask (a).
            if (event.code == KeyCode::Character && event.ch == ' ' && !event.ctrl()) {
                model_->toggleBlockSelection();
                chat::Notification n;
                n.id = "select";
                n.source = "chat";
                n.lifetimeMs = metrics::kNoticeBriefMs;
                n.severity = "info";
                n.title = model_->selectedBlocks.empty()
                              ? std::string("selection cleared")
                              : (std::to_string(model_->selectedBlocks.size()) +
                                 " block(s) selected - p pipe, a/A ask text/refs, y/Y yank body/refs, x delete, J/K move");
                model_->notificationStack.push(std::move(n));
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'z' && event.ctrl() &&
                !model_->running) {
                Agent* ag = model_->atRoot() ? model_->rootAgent : model_->currentAgent();
                chat::Notification n;
                n.id = "pop";
                n.source = "chat";
                n.lifetimeMs = metrics::kNoticeMediumMs;
                if (ag && ag->popLastExchange()) {
                    n.severity = "info";
                    n.title = "popped last exchange";
                    model_->selectedBlocks.clear();
                    model_->rebuildViews();
                } else {
                    n.severity = "warn";
                    n.title = "nothing to pop";
                }
                model_->notificationStack.push(std::move(n));
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'p' && !event.ctrl() &&
                !event.shift()) {
                std::string body = model_->selectedBlocksText();
                if (!body.empty()) {
                    model_->pipeTextToComposer(body);
                    chat::Notification n;
                    n.id = "pipe";
                    n.source = "chat";
                    n.severity = "info";
                    n.lifetimeMs = metrics::kNoticeMediumMs;
                    n.title = "piped " + std::to_string(body.size()) + "B to composer";
                    model_->notificationStack.push(std::move(n));
                }
                return true;
            }
            if (event.code == KeyCode::Character &&
                (event.ch == 'a' || event.ch == 'A') && !event.ctrl()) {
                const bool refs = (event.ch == 'A');
                std::string body = refs ? model_->selectedBlocksRefs()
                                        : model_->selectedBlocksText();
                if (!body.empty()) {
                    model_->pendingAskContext = body;
                    model_->selectedBlocks.clear();
                    model_->composer.value = refs ? "/ask " : "/ask ";
                    model_->composer.cursor = 5;
                    model_->focusComposer();
                    model_->dashboard.flashNotice(
                        refs ? "ask staging · block references" : "ask staging · block text");
                }
                return true;
            }
            if (event.code == KeyCode::PageUp) {
                model_->transcriptView.scroll_by(-std::max(1, model_->transcriptView.viewport_h / 2));
                return true;
            }
            if (event.code == KeyCode::PageDown) {
                model_->transcriptView.scroll_by(std::max(1, model_->transcriptView.viewport_h / 2));
                return true;
            }
            if (event.code == KeyCode::Home) {
                model_->transcriptView.scroll_to_start();
                return true;
            }
            if (event.code == KeyCode::End) {
                model_->transcriptView.scroll_to_end();
                return true;
            }
            // P: pin selected block text into agent context (seeded System line).
            if (event.code == KeyCode::Character && event.ch == 'P' && !event.ctrl()) {
                std::string text = model_->selectedBlocksText();
                Agent* ag = model_->atRoot() ? model_->rootAgent : model_->currentAgent();
                if (text.empty() || !ag) {
                    model_->dashboard.flashNotice("pin · nothing selected");
                    return true;
                }
                ag->seedSystemLine("[pinned block]\n" + text);
                if (!model_->activeSessionId.empty()) ag->saveSession(model_->activeSessionId);
                model_->dashboard.flashNotice("pinned block to context");
                return true;
            }
            // e: peek elided body when the selected block carries a ctx:// address.
            if (event.code == KeyCode::Character && event.ch == 'e' && !event.ctrl() &&
                !event.shift()) {
                const TimelineRow* row = model_->selectedRow();
                std::string hay = row ? (row->title + "\n" + row->body) : std::string();
                std::string addr;
                if (auto at = hay.find("ctx://"); at != std::string::npos) {
                    size_t end = hay.find_first_of(" \t\r\n\"'`,;)", at);
                    addr = hay.substr(at, end == std::string::npos ? std::string::npos : end - at);
                }
                Agent* ag = model_->atRoot() ? model_->rootAgent : model_->currentAgent();
                if (addr.empty() || !ag) {
                    model_->dashboard.flashNotice("peek · no ctx:// address in block");
                    return true;
                }
                Json::Value prm(Json::objectValue);
                prm["path"] = addr;
                Json::Value res = ag->executeToolByName("context_peek", prm);
                std::string body = res.get("content", res.get("output", "")).asString();
                if (body.empty() || !res.get("success", false).asBool()) {
                    model_->dashboard.flashNotice("peek · " + res.get("error", "failed").asString());
                    return true;
                }
                chat::openBlockReader(model_->blockReader, addr, body, model_->markdownBackend);
                return true;
            }
            // X: export selection to the artifact store.
            if (event.code == KeyCode::Character && event.ch == 'X' && !event.ctrl()) {
                std::string text = model_->selectedBlocksText();
                Agent* ag = model_->atRoot() ? model_->rootAgent : model_->currentAgent();
                if (text.empty() || !ag) {
                    model_->dashboard.flashNotice("export · nothing selected");
                    return true;
                }
                Json::Value prm(Json::objectValue);
                prm["op"] = "put";
                prm["name"] = "block-export";
                prm["content"] = text;
                prm["content_type"] = "text/plain";
                Json::Value res = ag->executeToolByName("artifact", prm);
                model_->dashboard.flashNotice(
                    res.get("success", false).asBool()
                        ? ("exported · " + res.get("output", "artifact").asString())
                        : ("export failed · " + res.get("error", "?").asString()));
                return true;
            }
            if (event.code == KeyCode::Enter) {
                cardEnter();
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'o' && !event.ctrl()) {
                carddesk::perform(*model_, selectedCard(), "menu");
                return true;
            }
            if (event.code == KeyCode::Backspace ||
                (event.code == KeyCode::Character && (event.ch == 'h' || event.ch == 'H'))) {
                if (model_->goBack()) return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'i') {
                model_->focusComposer();
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'g') {
                model_->refreshNested();
                return true;
            }
            if (event.code == KeyCode::Character && event.ch == 'd') {
                model_->transcriptView.scroll_by(std::max(1, model_->transcriptView.viewport_h / 2));
                return true;
            }
            // Typing while in timeline focus: jump to composer and insert
            // THIS key ourselves — returning false here loses it (engine
            // already routed the key to the unfocused widget lane).
            if (event.code == KeyCode::Character && !event.ctrl() && !event.alt()) {
                model_->focusComposer();
                model_->composer.handle_key(event);
                refreshLiveCompletion();
                return true;
            }
            return false;
        }

        if (event.code == KeyCode::Escape) {
            model_->focusTimeline();
            return true;
        }
        // Pi-style: ? on an empty composer opens the contextual help sheet;
        // with text present it inserts a literal ? into the prompt.
        if (model_->composer.focused && event.code == KeyCode::Character &&
            event.ch == '?' && !event.ctrl() && !event.alt() &&
            model_->composer.value.empty()) {
            model_->helpVisible = true;
            model_->helpOpenedAtMs = model::DashboardState::nowMs();
            model_->openModalFocus("help");
            return true;
        }
        if (event.code == KeyCode::Tab) {
            if (chat::completeAtPath(*model_, false)) return true;
            completeSlashCommand(/*reverse=*/false);
            return true;
        }
        if (event.code == KeyCode::BackTab) {
            if (chat::completeAtPath(*model_, true)) return true;
            completeSlashCommand(/*reverse=*/true);
            return true;
        }
        // Multi-line prompt: Up/Down navigate logical lines inside the composer
        // when there is more than one line; only edge lines fall through to
        // prompt history (pi-like). Single-line keeps history on every Up/Down.
        if (event.code == KeyCode::ArrowUp) {
            if (!model_->tabMatches.empty()) {  // menu open → cycle options
                completeSlashCommand(/*reverse=*/true, /*fromArrows=*/true);
                return true;
            }
            model_->clearTabCompletion();
            auto [line, col] = model_->composer.cursor_line_col();
            (void)col;
            auto ls = model_->composer.lines();
            if (ls.size() > 1 && line > 0) {
                model_->composer.handle_key(event);
                return true;
            }
            model_->historyPrevious();
            return true;
        }
        if (event.code == KeyCode::ArrowDown) {
            if (!model_->tabMatches.empty()) {
                completeSlashCommand(/*reverse=*/false, /*fromArrows=*/true);
                return true;
            }
            model_->clearTabCompletion();
            auto [line, col] = model_->composer.cursor_line_col();
            (void)col;
            auto ls = model_->composer.lines();
            if (ls.size() > 1 && line + 1 < static_cast<int>(ls.size())) {
                model_->composer.handle_key(event);
                return true;
            }
            model_->historyNext();
            return true;
        }
        // Pi-style composer contract:
        //   Enter           → submit (or run /command)
        //   Shift+Enter     → newline
        //   Ctrl+Enter      → newline (Windows Terminal / fallback)
        // Requires inkcell keyboard_enhance (CSI-u / modifyOtherKeys) so
        // modified Enter is distinguishable from bare CR.
        if (event.code == KeyCode::Enter) {
            // Commit the highlighted completion BEFORE clearing its state.
            // The old order cleared tabMatches first, so Enter submitted the
            // raw prefix (or ran history) after Up/Down navigation.
            const bool hasSlashPick =
                !model_->tabMatches.empty() && model_->tabMatchIndex >= 0 &&
                model_->tabMatchIndex < static_cast<int>(model_->tabMatches.size());
            std::string slashPick;
            if (hasSlashPick)
                slashPick = model_->tabMatches[static_cast<size_t>(model_->tabMatchIndex)];
            model_->clearTabCompletion();
            if (event.shift() || event.ctrl()) {
                // Newline path — TextArea inserts '\n'.
                return model_->composer.handle_key(event);
            }
            if (hasSlashPick) {
                model_->composer.value = slashPick;
                model_->composer.cursor = static_cast<int>(slashPick.size());
            }
            if (runSlashCommand()) return true;
            if (chat::runBangCommand(*model_, model_->composer.value)) return true;
            model_->submitComposer();
            return true;
        }
        // PageUp/PageDown scroll the transcript without leaving the composer.
        // Home/End are LINE motions in the multi-line prompt (TextArea),
        // not transcript jumps — that was part of the unusable one-row UX.
        if (event.code == KeyCode::PageUp) {
            model_->transcriptView.scroll_by(-std::max(1, model_->transcriptView.viewport_h / 2));
            return true;
        }
        if (event.code == KeyCode::PageDown) {
            model_->transcriptView.scroll_by(std::max(1, model_->transcriptView.viewport_h / 2));
            return true;
        }
        if (event.code == KeyCode::Home || event.code == KeyCode::End) {
            model_->clearTabCompletion();
            return model_->composer.handle_key(event);
        }
        // Any normal edit invalidates the tab-cycle stem (readline behavior).
        if (event.code != KeyCode::Tab && event.code != KeyCode::BackTab)
            model_->clearTabCompletion();
        if (event.code == KeyCode::Paste) {
            int nlines = 1;
            for (char c : event.text)
                if (c == '\n') ++nlines;
            bool ok = model_->composer.handle_key(event);
            if (nlines >= 8) {
                chat::Notification n;
                n.id = "paste";
                n.source = "composer";
                n.severity = nlines > 200 ? "warn" : "info";
                n.lifetimeMs = metrics::kNoticeExtendedMs;
                n.title = std::to_string(nlines) + " lines pasted";
                model_->notificationStack.push(std::move(n));
            }
            return ok;
        }
        // Ctrl-U in the composer clears the whole draft (readline kill-line
        // semantics differ per line in TextArea; operator expects clear).
        if (model_->composer.focused && event.code == KeyCode::Character &&
            event.ctrl() && (event.ch == 'u' || event.ch == 'U')) {
            model_->composer.value.clear();
            model_->composer.cursor = 0;
            model_->composer.scroll_row = 0;
            model_->clearTabCompletion();
            return true;
        }
        if (model_->composer.focused && event.code == KeyCode::Backspace &&
            model_->composer.value.empty()) {
            // Empty composer Backspace must never bubble into "navigate back".
            return true;
        }
        if (model_->composer.handle_key(event)) {
            // Live slash + arg menu: typing '/' opens filtered command rows;
            // after the command token it completes args (history + hints).
            refreshLiveCompletion();
            return true;
        }
        return false;
    }

    // ------------------------------------------------------------------
    // draw - pure presentation. Reads the model, never mutates intent:
    // header strip, transcript body, composer, footer. Footer assembly
    // (buildFooter) is the only heavy part; everything else is layout.
    // ------------------------------------------------------------------
    void draw(inkcell::Surface& surface) const override {
if (layout::render_min_size_notice(surface, 44, 12)) return;
        // Claim bottom inset (page is inset(2)) — footer sits on the glass edge.
        auto p = chat::chatContentFrame(layout::page(surface));
        p.y += model_->routeEntryLift();
        {
            auto b = surface.bounds();
            if (p.bottom() < b.bottom()) p.h = b.bottom() - p.y;
        }

        chat::ChatSurfaceModel vm;
        vm.path = model_->breadcrumb();
        // Live agent identity — never paint frozen InkcellAppConfig. Session
        // resume used to leave cfg_ as stale opencode-go/flash while the
        // running Agent was x-ai/grok-4.5 (or whatever -m loaded).
        if (Agent* ident = model_->currentAgent() ? model_->currentAgent() : model_->rootAgent) {
            const auto& c = ident->config();
            vm.provider = !c.provider.empty() ? c.provider : model_->agentProvider;
            vm.model = !c.model.empty() ? c.model : model_->agentModel;
        } else {
            vm.provider = !model_->agentProvider.empty() ? model_->agentProvider : cfg_.provider;
            vm.model = !model_->agentModel.empty() ? model_->agentModel : cfg_.model;
        }
        vm.sessionId = model_->activeSessionId;
        vm.status = model_->status;
        {
            // Compact mode chips for the elevated status bar.
            std::string mode;
            if (model_->showRaw) mode = "raw";
            else mode = model_->showThoughts ? "think" : "clean";
            mode += model_->truncateBodies ? " · trunc" : " · full";
            if (model_->rootAgent && model_->rootAgent->config().compaction.enabled)
                mode += " · cpk";
            if (model_->uiDevMode) mode += " · dev";
            // Session identity strip — ends "who am I running" confusion.
            if (!model_->agentName.empty()) {
                mode += " · ";
                mode += model_->agentName;
            }
            if (!model_->activeManifestPath.empty()) {
                auto stem = std::filesystem::path(model_->activeManifestPath)
                                .parent_path()
                                .filename()
                                .string();
                if (stem.empty() || stem == ".")
                    stem = std::filesystem::path(model_->activeManifestPath).stem().string();
                if (!stem.empty() && stem != model_->agentName) {
                    mode += "/";
                    mode += stem;
                }
            }
            vm.mode = mode;
        }
        vm.running = model_->running;
        vm.failed = model_->failed;
        vm.inputFocused = model_->composer.focused && !model_->timelineFocus;
        vm.historyFocused = model_->timelineFocus || !model_->composer.focused;
        vm.showThoughts = model_->showThoughts;
        vm.bodyMode = model_->chatBodyMode;
        vm.agentDebugScroll = model_->agentDebugScroll;
        vm.agentDebugScrollWriteback = &model_->agentDebugScroll;
        vm.agentDebugMaxScrollWriteback = &model_->agentDebugMaxScroll;
        vm.altInspectorScroll = model_->altInspectorScroll;
        vm.altInspectorScrollWriteback = &model_->altInspectorScroll;
        vm.altInspectorMaxScrollWriteback = &model_->altInspectorMaxScroll;
        vm.altBlockFilter = model_->altBlockFilter;
        vm.agentDebugLines.clear();
        if (Agent* ag = model_->rootAgent) {
            const AgentConfig& c = ag->config();
            Json::Value cs = ag->contextStatus();
            auto sec = [&](const std::string& s) { vm.agentDebugLines.push_back("§ " + s); };
            auto line = [&](const std::string& s) { vm.agentDebugLines.push_back(s); };
            auto jval = [](const Json::Value& v) -> std::string {
                if (v.isString()) return v.asString();
                if (v.isBool()) return v.asBool() ? "true" : "false";
                if (v.isInt64() || v.isUInt64() || v.isInt() || v.isUInt())
                    return std::to_string(v.asInt64());
                if (v.isNumeric()) {
                    char buf[32];
                    std::snprintf(buf, sizeof(buf), "%.4g", v.asDouble());
                    return buf;
                }
                return "?";
            };
            sec("IDENTITY");
            line("name: " + c.name + " · agent: " + model_->agentName +
                 (model_->atRoot() ? "" : " (in child scope: " + model_->agentPath.back() + ")"));
            line("provider/model: " + c.provider + "/" + c.model +
                 " · require_thought=" + (c.requireThought ? std::string("on") : std::string("off")) +
                 (c.thinkingLevel.empty() ? "" : " level=" + c.thinkingLevel));
            line("sampling: temperature=" + std::to_string(c.temperature) +
                 " max_tokens=" + std::to_string(c.maxTokens) +
                 " action_timeout=" + std::to_string(c.actionTimeoutSec) + "s");
            sec("RUNTIME / AUTONOMY");
            line("mode: " + c.runtimeMode + " · completion_policy: " +
                 (c.completionPolicy.empty() ? std::string("(derived)") : c.completionPolicy) +
                 " · state: " + (model_->running ? "running" : "idle"));
            line("iteration: " + std::to_string(ag->liveIteration() > 0 ? ag->liveIteration()
                                                                        : ag->lastIteration()) +
                 "/" + std::to_string(c.iterationCap) +
                 " · stall_timeout=" + std::to_string(c.streamStallTimeoutSec) + "s" +
                 " · max_cost_usd=" + (c.maxCostUsd > 0 ? std::to_string(c.maxCostUsd)
                                                         : std::string("unlimited")));
            line("session: " + (model_->activeSessionId.empty() ? std::string("(none)")
                                                               : model_->activeSessionId) +
                 " · cost=$" + std::to_string(ag->sessionCostUsd()) +
                 " · tokens=" + std::to_string(ag->sessionTotalTokens()));
            sec("PROVIDER FAILOVER RING");
            line("primary: " + c.provider + "/" + c.model + " · retries=" +
                 std::to_string(c.providerMaxRetries) +
                 " · ring: primary → alt → primary revisit → sticky alt → fallback");
            line("alt: " + (c.altTier.provider.empty() ? std::string("(none)")
                                                       : c.altTier.provider + "/" + c.altTier.model) +
                 " · fallback: " +
                 (c.fallbackTier.provider.empty() ? std::string("(none)")
                                                  : c.fallbackTier.provider + "/" +
                                                        c.fallbackTier.model));
            sec("CONTEXT / ECONOMY");
            line("window: " + jval(cs.get("context_window", 0)) +
                 " · prompt~" + jval(cs.get("prompt_tokens_est", 0)) +
                 " · used% " + jval(cs.get("used_pct", 0)));
            line("history=" + jval(cs.get("history_lines", 0)) + "/" +
                 jval(cs.get("history_cap", 0)) +
                 " · tail_cap=" + jval(cs.get("tail_cap", 0)) +
                 " · pins=" + jval(cs.get("pins", 0)) +
                 " · peeks=" + jval(cs.get("peeks", 0)) +
                 " · protocol_events=" + jval(cs.get("protocol_events", 0)));
            line("trim=" + std::string(cs.get("trim_enabled", false).asBool() ? "on" : "off") +
                 " · compaction=" + std::string(cs.get("compaction_enabled", false).asBool() ? "on" : "off") +
                 " profile=" + cs.get("compaction_profile", "").asString() +
                 " · compact_arm~" + jval(cs.get("compact_arm_tokens", 0)));
            sec("RECENT EVENTS (protocol trace)");
            {
                auto evs = ag->protocolEvents();
                const int total = static_cast<int>(evs.size());
                const int from = std::max(0, total - 10);
                for (int i = from; i < total; ++i) {
                    const auto& ev = evs[static_cast<size_t>(i)];
                    std::string row = "#" + std::to_string(i + 1) + " ";
                    if (ev.kind == ProtocolEventKind::ACTION) {
                        row += "action " + ev.action.type + ":" + ev.action.name;
                        if (!ev.action.id.empty()) row += " #" + ev.action.id;
                    } else if (ev.kind == ProtocolEventKind::RESULT) {
                        row += std::string(ev.result.ok ? "result ok " : "result ERR ") +
                               ev.result.toolName;
                        if (!ev.result.id.empty()) row += " #" + ev.result.id;
                    } else if (ev.kind == ProtocolEventKind::THOUGHT) {
                        row += "thought";
                    } else if (ev.kind == ProtocolEventKind::STATUS) {
                        row += "status " + ev.text;
                    } else if (ev.kind == ProtocolEventKind::RESPONSE) {
                        row += "response";
                    } else {
                        row += "event";
                    }
                    if (row.size() > 110) row = row.substr(0, 108) + "…";
                    line(row);
                }
                if (total == 0) line("(no protocol events yet)");
                else if (total > 10) line("… " + std::to_string(total - 10) + " earlier omitted");
            }
            sec("TOOLS / IMPORTS (active manifest)");
            auto tools = ag->toolNames();
            std::string toolList;
            for (const auto& n : tools) {
                if (!toolList.empty()) toolList += ", ";
                toolList += n;
            }
            line("count=" + std::to_string(tools.size()) + ": " + toolList);
            auto subs = ag->subAgentNames();
            std::string subList;
            for (const auto& n : subs) {
                if (!subList.empty()) subList += ", ";
                subList += n;
            }
            line("subagents(" + std::to_string(subs.size()) + "): " +
                 (subList.empty() ? std::string("(none)") : subList));
            sec("MANIFEST / PROMPTS");
            line("manifest: " + (c.manifestPath.empty() ? std::string("(none)") : c.manifestPath));
            line("harness: " + (c.harnessPath.empty() ? std::string("(default)") : c.harnessPath));
            line("system: " + (c.systemPromptPath.empty() ? std::string("(inline/default)") : c.systemPromptPath));
            line("persona: " + (c.personaPath.empty() ? std::string("(default)") : c.personaPath));
            line("sandbox: " + (c.sandboxConfigured ? c.sandboxMode : std::string("off")) +
                 (c.sandboxImage.empty() ? "" : " image=" + c.sandboxImage));
            if (!model_->manifestPages.empty()) {
                std::string pages;
                for (const auto& pg : model_->manifestPages) {
                    if (!pages.empty()) pages += " → ";
                    pages += pg.name.empty() ? pg.kind : pg.name;
                }
                line("cycle pages (Ctrl-J/K): " + pages);
            }
        }
        vm.markdownBackend = model_->markdownBackend;
        vm.fieldEnabled = model_->chatFieldEnabled && gfx::fieldEnabled();
        vm.fieldVariant = gfx::themeVariantIndex();
        vm.fieldSeconds = vm.fieldEnabled ? gfx::nowSeconds() : 0.f;
        vm.timelineRows = &model_->activeRows();
        vm.selectedRow = model_->selectedBlock;
        vm.showRaw = model_->showRaw;
        vm.pendingOps = model_->pendingOps;
        vm.queuedSteer = 0;
        if (Agent* cur = model_->currentAgent()) {
            if (cur->hasPendingSteer()) vm.queuedSteer = 1;
        } else if (model_->rootAgent && model_->rootAgent->hasPendingSteer()) {
            vm.queuedSteer = 1;
        }
        if (!model_->pendingSteerBuffer.empty()) vm.queuedSteer += 1;
        vm.actionCount = model_->actionCount;
        vm.resultCount = model_->resultCount;
        vm.tokenBytes = model_->tokenBytes;
        vm.lastStreamBytes = model_->lastStreamBytes;
        {
            using clock = std::chrono::steady_clock;
            const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 clock::now().time_since_epoch())
                                 .count();
            vm.nowMs = static_cast<uint64_t>(now < 0 ? 0 : now);
            vm.lastTurnElapsedMs = model_->lastTurnElapsedMs;
            if (model_->running && model_->turnStartMs > 0)
                vm.turnElapsedMs = static_cast<int64_t>(now) - model_->turnStartMs;
            else
                vm.turnElapsedMs = model_->lastTurnElapsedMs;
        }
        vm.scrollOffset = model_->transcriptView.offset;
        vm.followBottom = model_->transcriptView.stick_bottom;
        vm.transcriptSource = &model_->transcriptView.lines;
        vm.transcriptVersion = model_->transcriptVersion;
        vm.transcriptCache = &model_->transcriptWrapCache;
        vm.input = model_->composer.value;
        vm.inputCursor = model_->composer.cursor;
        vm.inputMaxRows = 8;
        if (model_->askActive) {
            // Leave the footer and a few rows of chat in view when there's room.
            vm.ask = &model_->askDialog;
            vm.askRows = chat::askCardHeight(model_->askDialog, p.w,
                                             std::max(std::min(p.h, 12), p.h - 8));
            vm.askLeftMs = bridge_.askLeftMs();
        }
        // Keep composer scroll so the cursor line stays visible in the box.
        {
            const int promptH = chat::promptBoxHeight(vm, p.w);
            model_->composer.ensure_cursor_visible(std::max(1, promptH - 2));  // two rule rows
            vm.inputScrollRow = model_->composer.scroll_row;
        }
        // Classification/palette keys off the assistant label text. In a nested
        // sub-agent scope that label is the CHILD name — use it here too so
        // blocks get the same cyan/kind backgrounds as the parent chat.
        if (!model_->atRoot()) {
            if (Agent* cur = model_->currentAgent()) vm.agentName = cur->name();
            else vm.agentName = model_->agentPath.back();
        } else {
            vm.agentName = model_->agentName;
        }
        vm.scopeName = model_->atRoot() ? std::string() : model_->agentPath.back();
        // Transient readline completion listing — chrome only, never history.
        vm.completionMenu = model_->tabMatches;
        vm.completionDescriptions = model_->tabDescriptions;
        vm.completionKinds = model_->tabKinds;
        vm.completionSelected = model_->tabMatchIndex;
        // No keybind hint spam on the status bar — help overlay owns that.
        vm.hint.clear();

        // Tick expiry before paint; alert folds into status line (right).
        model_->notificationStack.tick();
        vm.notifications = &model_->notificationStack;
        // j/k selection snap writebacks (draw-side, real wrap spans).
        vm.selectionNavPending = &model_->selectionNavPending;
        vm.scrollOffsetWriteback = &model_->transcriptView.offset;
        vm.stickBottomWriteback = &model_->transcriptView.stick_bottom;
        vm.contentHWriteback = &model_->transcriptView.content_h;

        // Build cyclable footer (under prompt). No top header.
        chat::ChatFooterModel foot;
        foot.pane = model_->chatFooterPane;
        foot.footerDensity = model_->footerDensity;
        foot.running = vm.running;
        foot.failed = vm.failed;
        foot.inputFocused = vm.inputFocused;
        foot.nowMs = vm.nowMs;
        foot.turnElapsedMs = vm.turnElapsedMs;
        // Silence since last stream token — the "is it stuck" answer. 0 while
        // idle or mid-tool; grows only when a generate should be producing.
        if (model_->running && model_->pendingOps <= 0) {
            const int64_t activity = model_->lastTokenMs > 0
                                         ? model_->lastTokenMs
                                         : model_->turnStartMs;
            if (activity > 0)
                foot.silentSec = static_cast<int>(
                    (static_cast<int64_t>(vm.nowMs) - activity) / 1000);
        }
        foot.actionCount = vm.actionCount;
        foot.resultCount = vm.resultCount;
        foot.pendingOps = vm.pendingOps;
        foot.tokenBytes = vm.running ? vm.tokenBytes : (vm.tokenBytes > 0 ? vm.tokenBytes : vm.lastStreamBytes);
        foot.lastStreamBytes = vm.lastStreamBytes;
        if (Agent* ident = model_->currentAgent())
            foot.agentName = ident->name();
        else
            foot.agentName = model_->agentName;
        foot.provider = vm.provider;
        foot.model = vm.model;
        foot.sessionId = vm.sessionId;
        foot.path = vm.path;
        foot.themeName = theme::name();
        foot.bodyFmt = std::string("in:") + bodyRenderModeName(model_->actionBodyMode) +
                       " · out:" + bodyRenderModeName(model_->resultBodyMode) +
                       (model_->truncateBodies ? " · trunc" : " · full");
        if (!model_->activeManifestPath.empty()) {
            auto stem = std::filesystem::path(model_->activeManifestPath)
                            .parent_path().filename().string();
            if (stem.empty() || stem == ".")
                stem = std::filesystem::path(model_->activeManifestPath).stem().string();
            foot.manifestStem = stem;
        }
        // Context pressure + iteration + history from agent config.
        // Seed from the provider's advertised window so the meter is honest
        // before any manifest override lands. Falls through to the old 128k
        // placeholder only for genuinely unknown models.
        foot.ctxMaxTokens =
            providers::providerKnownContextWindow(
                nonempty(model_->agentProvider, cfg_.provider),
                nonempty(model_->agentModel, cfg_.model));
        if (foot.ctxMaxTokens <= 0) foot.ctxMaxTokens = metrics::kFallbackCtxWindow;
        foot.ctxCompactAt = metrics::kFallbackCompactAt;
        foot.ctxUsedTokens = std::max(0, vm.tokenBytes / 3);
        foot.iterCurrent = vm.actionCount;  // rough proxy; replaced below if agent is live
        foot.iterMax = 180;
        foot.historyUsed = 0;
        foot.historyMax = 1700;
        if (Agent* live = model_->currentAgent() ? model_->currentAgent()
                                                 : model_->rootAgent) {
            const auto& c = live->config();
            foot.trimEnabled = c.trim.configured || c.effectiveHistoryCap() > 0;
            foot.trimFilter = c.trim.filterEnabled;
            foot.compactEnabled = c.compaction.enabled;
            foot.compactProfile = c.compaction.profile;
            foot.tailCap = c.effectiveHistoryCap();
            foot.tailEvery = c.effectiveTailEveryTurns();
            {
                int win = 0;
                if (c.trim.modelContextTokens > 0) win = c.trim.modelContextTokens;
                if (c.compaction.modelContextTokens > win)
                    win = c.compaction.modelContextTokens;
                if (win > 0) foot.ctxMaxTokens = win;
            }
            auto armTokens = [&](int tokens, double pct) -> int {
                if (tokens > 0) return tokens;
                if (pct > 0.0 && foot.ctxMaxTokens > 0)
                    return static_cast<int>(pct * static_cast<double>(foot.ctxMaxTokens));
                return 0;
            };
            foot.trimArmTokens = armTokens(c.trim.triggerContextTokens, c.trim.triggerContextPct);
            foot.compactArmTokens =
                armTokens(c.compaction.triggerContextTokens, c.compaction.triggerContextPct);
            // Arm the nearest live trigger (trim first — it fires first).
            if (c.trim.filterEnabled && foot.trimArmTokens > 0)
                foot.ctxCompactAt = foot.trimArmTokens;
            else if (foot.compactArmTokens > 0)
                foot.ctxCompactAt = foot.compactArmTokens;
            foot.iterMax = c.iterationCap;
            foot.runtimeMode = c.runtimeMode.empty() ? "normal" : c.runtimeMode;
            foot.thinkingLevel = c.thinkingLevel.empty() ? "off" : c.thinkingLevel;
            foot.temperature = c.temperature;
            foot.topP = c.topP;
            foot.maxTokens = c.maxTokens;
            foot.costUsd = live->sessionCostUsd();
            foot.maxCostUsd = live->maxCostUsd();
            foot.totalTokens = live->sessionTotalTokens();
            foot.promptTokens = live->sessionPromptTokens();
            foot.cachedTokens = live->sessionCachedTokens();
            {
                const PriceKind pk = pricingKindFor(live->config().provider, live->config().model);
                foot.priceKind = pk == PriceKind::Free ? 1 : (pk == PriceKind::Metered ? 2 : 0);
            }
            foot.stateInComposer = true;
            foot.stallTimeoutSec = c.streamStallTimeoutSec > 0
                                       ? c.streamStallTimeoutSec
                                       : 45;
            int li = live->liveIteration();
            int lastI = live->lastIteration();
            foot.iterCurrent = li > 0 ? li : lastI;
            if (foot.iterCurrent <= 0) {
                // Restored child agents never ran in this process: recover the
                // last generation number from harness iteration tags in history
                // instead of showing a meaningless turn 0/cap.
                int best = 0;
                for (const auto& h : live->history()) {
                    size_t at = h.find("iteration=\"");
                    if (at != std::string::npos) {
                        std::string num = h.substr(at + 11, 6);
                        int v = 0;
                        for (char c : num) { if (c >= '0' && c <= '9') v = v * 10 + (c - '0'); else break; }
                        if (v > best) best = v;
                    }
                }
                foot.iterCurrent = best;
            }
            foot.historyMax = c.effectiveHistoryCap();
            foot.historyUsed = static_cast<int>(live->history().size());
            // Same estimator compact uses. Live stream bytes are NOT prompt tokens.
            foot.ctxUsedTokens = live->estimatedPromptTokens();
            if (foot.ctxMaxTokens <= 0) foot.ctxMaxTokens = metrics::kFallbackCtxWindow;
            // Flash COMPACTED ~8s after a real compact — never sticky forever.
            foot.compactedRecently =
                live->compactBadgeActive(static_cast<int64_t>(vm.nowMs));
            foot.lastEconomyCode = live->lastEconomyCode();
        }
        // Phase from live timeline tail.
        foot.phaseKey = "ready";
        foot.phaseDetail.clear();
        if (model_->failed) foot.phaseKey = "fail";
        else if (!model_->running && model_->status == "waiting human input")
            foot.phaseKey = "ask";
        else if (model_->running) {
            if (model_->status.rfind("cancel", 0) == 0) foot.phaseKey = "cancel";
            else {
                foot.phaseKey = "wait";  // default until we see structure
                // Children in flight beat a parent thought / stale tool verb.
                const auto& phaseRows = model_->activeRows();
                if (model_->pendingOps > 0) {
                    for (auto it = phaseRows.rbegin();
                         it != phaseRows.rend(); ++it) {
                        if (it->kind != TimelineKind::Action || it->actionId.empty()) continue;
                        if (!model_->pendingActionIds.count(it->actionId)) continue;
                        const bool child =
                            it->actionType == "agent" ||
                            (model_->rootAgent && !it->actionName.empty() &&
                             model_->rootAgent->hasSubAgent(it->actionName));
                        if (child) {
                            foot.phaseKey = "delegate";
                            foot.phaseDetail =
                                it->actionName.empty() ? "subagent" : it->actionName;
                            break;
                        }
                    }
                }
                // Open tools own the plate. Thought tokens still arriving
                // (native thinking while grep/read run) must NOT paint
                // "thinking" over 3 open cards — that's the hang lie.
                if (foot.phaseKey != "delegate" && model_->pendingOps <= 0) {
                    foot.phaseKey = "wait";
                    foot.phaseDetail.clear();
                } else if (foot.phaseKey != "delegate" && model_->pendingOps > 0) {
                    foot.phaseKey = "act";
                }
                int scanned = 0;
                for (auto it = phaseRows.rbegin();
                     it != phaseRows.rend() && scanned < 12 &&
                     foot.phaseKey != "delegate";
                     ++it, ++scanned) {
                    if (model_->pendingOps > 0 &&
                        (it->kind == TimelineKind::Thought ||
                         it->kind == TimelineKind::Response))
                        continue;
                    if (it->kind == TimelineKind::Thought) {
                        foot.phaseKey = "think";
                        break;
                    }
                    if (it->kind == TimelineKind::Response) {
                        foot.phaseKey = "reply";
                        break;
                    }
                    // Only paint tool verb if that action is still pending.
                    if (it->kind == TimelineKind::Action) {
                        if (!it->actionId.empty() &&
                            !model_->pendingActionIds.count(it->actionId)) {
                            continue;  // completed tool — keep scanning / stay on wait
                        }
                        const std::string& n = it->actionName;
                        if (it->actionType == "agent" ||
                            (model_->rootAgent && !n.empty() &&
                             model_->rootAgent->hasSubAgent(n))) {
                            foot.phaseKey = "delegate";
                            foot.phaseDetail = n.empty() ? "subagent" : n;
                            break;
                        }
                        foot.phaseKey = "act";
                        auto chip = [&](const std::string& body) -> std::string {
                            // basename of path= or first short token
                            auto p = body.find("\"path\"");
                            if (p == std::string::npos) p = body.find("path");
                            // try JSON path via simple scan
                            auto k = body.find("\"path\":");
                            if (k == std::string::npos) k = body.find("\"path\": ");
                            std::string s;
                            auto extract = [&](const char* key) {
                                std::string pat = std::string("\"") + key + "\":\"";
                                auto at = body.find(pat);
                                if (at == std::string::npos) return std::string();
                                at += pat.size();
                                auto end = body.find('"', at);
                                if (end == std::string::npos) return std::string();
                                return body.substr(at, end - at);
                            };
                            s = extract("path");
                            if (s.empty()) s = extract("command");
                            if (s.empty()) s = extract("pattern");
                            if (s.empty()) s = extract("query");
                            if (s.size() > 28) {
                                auto slash = s.find_last_of('/');
                                if (slash != std::string::npos) s = s.substr(slash + 1);
                                if (s.size() > 28) s = s.substr(0, 26) + "…";
                            }
                            return s;
                        };
                        std::string detail = chip(it->body);
                        if (n == "fs_read" || n == "read" || n.find("read") != std::string::npos) {
                            foot.phaseDetail = detail.empty() ? "reading" : ("reading " + detail);
                        } else if (n == "fs_write" || n == "write") {
                            foot.phaseDetail = detail.empty() ? "writing" : ("writing " + detail);
                        } else if (n == "exec" || n == "bash" || n == "shell") {
                            foot.phaseDetail = detail.empty() ? "running command" : ("exec " + detail);
                        } else if (n == "grep" || n == "search") {
                            foot.phaseDetail = detail.empty() ? "searching" : ("search " + detail);
                        } else if (n == "list" || n == "ls") {
                            foot.phaseDetail = detail.empty() ? "listing" : ("list " + detail);
                        } else if (n == "ask" || n.find("ask") != std::string::npos) {
                            foot.phaseKey = "ask";
                            foot.phaseDetail = "card";
                        } else if (!n.empty()) {
                            foot.phaseDetail = n;
                        }
                        break;
                    }
                    if (it->kind == TimelineKind::Result) {
                        // Just finished a tool — if no newer thought, still acting/recovering
                        if (!it->ok) {
                            foot.phaseKey = "act";
                            foot.phaseDetail = "recovering";
                        }
                        // keep scanning for thought/action above
                        continue;
                    }
                }
            }
        }
        // Session-pane prompt count (User rows). Occupancy `turn` uses iterCurrent.
        foot.turnCount = 0;
        for (const auto& r : model_->rootRows)
            if (r.kind == TimelineKind::User) ++foot.turnCount;

        // ── Instrument feed (footer was empty without this) ───────────
        foot.queuedSteer = vm.queuedSteer;
        foot.bodyMode = model_->chatBodyMode;
        foot.focusLine.clear();
        foot.openLine.clear();
        foot.lastResultLine.clear();
        foot.statusHint.clear();
        foot.childPending = 0;
        {
            const auto& rows = model_->activeRows();
            std::vector<std::string> openBits;
            openBits.reserve(8);
            for (const auto& r : rows) {
                if (r.kind != TimelineKind::Action || r.actionId.empty()) continue;
                if (!model_->pendingActionIds.count(r.actionId)) continue;
                std::string bit =
                    r.actionName.empty() ? r.actionType : r.actionName;
                if (bit.empty()) bit = "tool";
                bit += " #";
                bit += r.actionId;
                openBits.push_back(bit);
                if (r.actionType == "agent" ||
                    (model_->rootAgent && !r.actionName.empty() &&
                     model_->rootAgent->hasSubAgent(r.actionName)))
                    ++foot.childPending;
            }
            if (!openBits.empty()) {
                foot.openLine = std::to_string(openBits.size()) + " open: ";
                for (size_t i = 0; i < openBits.size() && i < 3; ++i) {
                    if (i) foot.openLine += ", ";
                    foot.openLine += openBits[i];
                }
                if (openBits.size() > 3) foot.openLine += "…";
                foot.focusLine = openBits.back();
            } else if (!foot.phaseDetail.empty() &&
                       (foot.phaseKey == "act" || foot.phaseKey == "delegate")) {
                foot.focusLine = foot.phaseDetail;
            }
            // Newest completed result / status for the truth row.
            for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
                if (it->kind == TimelineKind::Result) {
                    std::string line = it->ok ? "✓ " : "✗ ";
                    if (!it->actionName.empty())
                        line += it->actionName;
                    else
                        line += "result";
                    if (!it->actionId.empty()) {
                        line += " #";
                        line += it->actionId;
                    }
                    // First non-empty body line as payload teaser
                    std::string body = it->body;
                    auto nl = body.find('\n');
                    if (nl != std::string::npos) body = body.substr(0, nl);
                    // strip leading spaces
                    size_t b0 = body.find_first_not_of(" \t");
                    if (b0 != std::string::npos) body = body.substr(b0);
                    if (!body.empty() && body != "tree" && body != "list") {
                        if (body.size() > metrics::kBodyClampMax)
                        body = body.substr(0, metrics::kBodyClampKeep) + "…";
                        line += "  ·  ";
                        line += body;
                    } else if (!it->title.empty()) {
                        line += "  ·  ";
                        line += it->title;
                    }
                    foot.lastResultLine = line;
                    break;
                }
                if (it->kind == TimelineKind::Status) {
                    std::string s = it->body.empty() ? it->title : it->body;
                    auto nl = s.find('\n');
                    if (nl != std::string::npos) s = s.substr(0, nl);
                    if (s.size() > metrics::kStringClampMax)
                        s = s.substr(0, metrics::kStringClampKeep) + "…";
                    foot.statusHint = s;
                    // keep scanning for a Result if Status is older noise
                    if (foot.lastResultLine.empty() &&
                        (s.find('[') != std::string::npos || s.rfind("LIMIT", 0) == 0 ||
                         s.find("FALLBACK") != std::string::npos ||
                         s.find("RETRY") != std::string::npos ||
                         s.find("ALT") != std::string::npos ||
                         s.find("PRIMARY") != std::string::npos ||
                         s.find("TIMEOUT") != std::string::npos))
                        break;
                    continue;
                }
            }
            // Prefer fresh status over stale result when live fallback/timeout.
            if (!foot.statusHint.empty() &&
                (foot.statusHint.find("FALLBACK") != std::string::npos ||
                 foot.statusHint.find("RETRY") != std::string::npos ||
                 foot.statusHint.find("ALT") != std::string::npos ||
                 foot.statusHint.find("PRIMARY") != std::string::npos ||
                 foot.statusHint.find("TIMEOUT") != std::string::npos ||
                 foot.statusHint.find("CANCEL") != std::string::npos ||
                 foot.statusHint.find("403") != std::string::npos))
                foot.lastResultLine.clear();  // truth row shows statusHint
        }

        // Reserve: fixed 3-row footer + prompt + menu.
        int menuH = chat::completionMenuHeight(vm, p.w);
        const int promptH = chat::promptBoxHeight(vm, p.w);
        const int footerH = chat::chatFooterReserve(&foot, p.h, promptH, menuH);
        model_->transcriptView.viewport_h =
            std::max(1, p.h - footerH - promptH - menuH);  // prompt borders live in promptH
        // Keep scroll math in DISPLAY space (wrap total), not source-line count.
        if (model_->transcriptWrapCache.totalDisplayLines > 0)
            model_->transcriptView.content_h = model_->transcriptWrapCache.totalDisplayLines;
        if (model_->transcriptView.stick_bottom) model_->transcriptView.scroll_to_end();
        else model_->transcriptView.clamp();

        chat::drawChatSurface(surface, p, vm, &foot);

        // drawChatSurface refreshes wrap cache — publish height for next clamp/j/k.
        if (model_->transcriptWrapCache.totalDisplayLines > 0)
            model_->transcriptView.content_h = model_->transcriptWrapCache.totalDisplayLines;

        if (!model_->askActive && model_->helpVisible) {
            const int64_t elapsed =
                model_->helpOpenedAtMs > 0
                    ? (model::DashboardState::nowMs() - model_->helpOpenedAtMs)
                    : int64_t{100000};
            const TimelineRow* selRow = model_->timelineFocus ? model_->selectedRow() : nullptr;
            chat::drawHelpOverlay(surface, p, currentHelpRegistry(),
                                  selRow ? "HELP · BLOCK" : "HELP", elapsed);
        }
        // Palette above help/ask chrome
        components::drawCmdPalette(surface, p, model_->cmdPalette);
        drawCardPages(surface, p);
        drawAskHelp(surface);
    }

    void handleModelsCommand(const std::string& providerArg) {
        std::vector<std::string> lines;
        const std::string want = chat::trimCommandText(providerArg);
        bool any = false;
        for (const auto& p : providers::availableProviders()) {
            if (!want.empty() && p != want) continue;
            const std::string dm = providers::defaultProviderModel(p);
            lines.push_back(p + "  default " + (dm.empty() ? std::string("?") : dm));
            any = true;
        }
        if (!any)
            lines.push_back("unknown provider: " + want + " — try /models");
        model_->appendNotice("models", lines);
    }

    void handleModelCommand(const std::string& spec) {
        auto curProv = model_->agentProvider;
        auto curModel = model_->agentModel;
        if (model_->rootAgent) {
            const auto& c = model_->rootAgent->config();
            if (!c.provider.empty()) curProv = c.provider;
            if (!c.model.empty()) curModel = c.model;
        }
        if (spec.empty()) {
            std::vector<std::string> lines;
            lines.push_back("current  " + curProv + "/" + curModel);
            lines.push_back("usage    /model <provider>/<model>");
            lines.push_back("         /model <model>     (keeps provider)");
            lines.push_back("providers");
            for (const auto& p : providers::availableProviders())
                lines.push_back("  " + p + "  default=" + providers::defaultProviderModel(p));
            model_->appendNotice("model", lines);
            return;
        }
        if (model_->running) {
            model_->appendNotice("model", {"turn live — stop first (ctrl-x), then /model"});
            return;
        }
        if (!model_->rootAgent) {
            model_->appendNotice("model", {"no live agent"});
            return;
        }
        std::string prov = curProv;
        std::string mod = spec;
        size_t slash = spec.find('/');
        if (slash != std::string::npos) {
            prov = spec.substr(0, slash);
            mod = spec.substr(slash + 1);
        }
        if (prov.empty() || mod.empty()) {
            model_->appendNotice("model", {"expected /model provider/model or /model model"});
            return;
        }
        auto next = providers::createProvider(prov, mod);
        if (!next) {
            model_->appendNotice("model", {"unknown provider: " + prov,
                                           "try /model for the list"});
            return;
        }
        next->setQuietLogs(true);
        model_->rootAgent->setProvider(next, prov, mod);
        model_->agentProvider = prov;
        model_->agentModel = mod;
        // Persist onto the session so --continue keeps the switch.
        if (!model_->activeSessionId.empty()) {
            try {
                session::SessionManager sm;
                if (sm.exists(model_->activeSessionId)) {
                    auto s = sm.load(model_->activeSessionId);
                    s.provider = prov;
                    s.model = mod;
                    s.metadata["provider"] = prov;
                    s.metadata["model"] = mod;
                    sm.save(s);
                }
            } catch (...) {
            }
        }
        model_->appendNotice("model", {"switched → " + prov + "/" + mod});
    }

   private:
    void runPaletteAction(const std::string& id) {
        if (id.rfind("shell:", 0) == 0) {
            chat::runBangCommand(*model_, "!" + id.substr(6));
            return;
        }
        if (id == "nav.main") {
            model_->requestRoute(PendingRoute::Main);
            return;
        }
        if (id == "chat.thoughts") {
            model_->showThoughts = !model_->showThoughts;
            model_->markProjFull();
            model_->rebuildViews();
            persistUiPrefs(*model_);
            return;
        }
        if (id == "chat.scroll_down") {
            model_->transcriptView.scroll_by(1);
            return;
        }
        if (id == "chat.scroll_up") {
            model_->transcriptView.scroll_by(-1);
            return;
        }
        if (id == "chat.truncate") {
            model_->toggleTruncateBodies();
            persistUiPrefs(*model_);
            return;
        }
        if (id == "chat.raw") {
            model_->showRaw = !model_->showRaw;
            model_->markProjFull();
            model_->rebuildViews();
            persistUiPrefs(*model_);
            return;
        }
        if (id == "chat.git") {
            auto info = model::buildGitGraph();
            model_->gitGraphOpen = true;
            model_->gitGraphScroll = 0;
            model_->gitGraphMaxScroll = 0;
            model_->gitGraphFlash.clear();
            model_->gitGraphLines = std::move(info.lines);
            model_->requestRoute(PendingRoute::Main);
            return;
        }
        if (id == "chat.clear") {
            model_->clearTranscript();
            return;
        }
        if (id == "chat.stop") {
            stopAgentLoop("palette");
            return;
        }
        if (id == "act.theme") {
            theme::toggle();
            persistUiPrefs(*model_);
            return;
        }
        if (id == "sys.quit") {
            model_->requestRoute(PendingRoute::Quit);
            return;
        }
        if (id.rfind("slash:", 0) == 0) {
            model_->composer.value = id.substr(6);
            model_->composer.cursor = static_cast<int>(model_->composer.value.size());
            model_->composer.focused = true;
            runSlashCommand();
        }
    }

    bool slashDevMode() const {
        if (model_->uiDevMode) return true;
        if (model_->rootAgent && model_->rootAgent->devMode()) return true;
        if (const char* e = std::getenv("LEVIATHAN_DEV_MODE")) {
            std::string v = e;
            if (!(v.empty() || v == "0" || v == "false" || v == "FALSE"))
                return true;
        }
        return false;
    }

    bool runSlashCommand() {
        const std::string command = model_->composer.value;
        if (command.empty() || command[0] != '/') return false;

        // History: keep slash (+ args). No consecutive exact duplicate.
        model_->pushPromptHistory(chat::trimCommandText(command));

        // ── Composer command batching ────────────────────────────────
        // A prompt-box input may carry several /skill:x /prompt:y tags plus
        // free-text. Resolve each tag to its expanded body and submit the
        // composed prompt directly (unlike a single control slash which sets
        // composerReplacement for editing). Guards: skip batching for pure
        // control commands (quit/stop/theme/...) — those stay single-shot.
        if (chat::looksLikeCommandTag(command)) {
            auto dynamicCommands = chat::discoverDynamicChatCommands();
            auto batch = chat::parseComposerBatch(command, dynamicCommands);
            if (batch.anyCommand && batch.commands.size() > 0) {
                // TRUE batching intent = multiple tags, OR a single tag PLUS
                // free text. A lone '/skill:x' (no plain text) falls through to
                // the classic single-command path (edit body in composer first).
                const bool isPureSingle =
                    batch.commands.size() == 1 && batch.plainText.empty();
                const bool batchIntent =
                    !isPureSingle &&
                    !(batch.commands.size() == 1 && !batch.commands[0].command);
                if (batchIntent) {
                    // Unknown tags → report, don't silently drop.
                    if (!batch.allResolved) {
                        std::vector<std::string> lines;
                        for (const auto& t : batch.commands)
                            if (!t.resolved)
                                lines.push_back("unknown command: " + t.name);
                        lines.push_back("use /help for available commands");
                        model_->appendNotice("batch", lines);
                        model_->composer.value.clear();
                        model_->composer.cursor = 0;
                        model_->rebuildViews();
                        return true;
                    }
                    // Compose and submit as a real prompt if any text/expanded body.
                    std::string prompt = chat::composeBatchPrompt(batch);
                    if (!chat::trimCommandText(prompt).empty()) {
                        model_->composer.value = prompt;
                        model_->composer.cursor =
                            static_cast<int>(model_->composer.value.size());
                        model_->submitComposer();
                        // submitComposer consumed composer.value; surface the
                        // resolved tags so the operator sees what got loaded.
                        if (batch.commands.size() > 1 || !batch.plainText.empty()) {
                            std::string summary;
                            for (size_t i = 0; i < batch.commands.size(); ++i)
                                summary += (i ? " " : "") + batch.commands[i].name;
                            model_->appendNotice("batch",
                                                 {"loaded " + summary});
                        }
                        return true;
                    }
                }
            }
        }

        chat::ChatCommandContext ctx;
        ctx.activeSessionId = model_->activeSessionId;
        ctx.manifestPath = cfg_.manifestPath;
        ctx.harnessPath = cfg_.harnessPath;
        ctx.systemPromptPath = cfg_.systemPromptPath;
        ctx.personaPath = cfg_.personaPath;
        if (model_->rootAgent && !model_->rootAgent->config().userPath.empty())
            ctx.userPath = model_->rootAgent->config().userPath;
        ctx.toolCount = cfg_.toolCount;
        ctx.feedCount = cfg_.feedCount;
        ctx.relicCount = cfg_.relicCount;
        ctx.subAgentCount = cfg_.subAgentCount;
        ctx.devMode = slashDevMode();
        auto result = chat::executeChatCommand(command, ctx);
        if (!result.handled) return false;

        model_->composer.value.clear();
        model_->composer.cursor = 0;
        if (result.quit) model_->requestRoute(PendingRoute::Quit);
        if (result.stopLoop) stopAgentLoop("slash");
        if (result.continueLoop) {
            if (model_->running) {
                model_->appendNotice("continue", {"already running"});
            } else if (!model_->rootAgent) {
                model_->appendNotice("continue", {"no live agent"});
            } else if (model_->rootAgent->history().empty()) {
                model_->appendNotice("continue", {"nothing to continue — empty history"});
            } else {
                // Silent kick: empty prompt, no YOU row (agent skips User: push).
                if (model_->activeSessionId.empty()) {
                    model_->activeSessionId = session::mintSessionId();
                    session::activeSession().set(model_->activeSessionId,
                                                 session::activeSession().isEphemeral());
                }
                model_->pendingContinue = true;
                model_->status = "continuing";
            }
        }
        if (result.replayFirst) {
            std::string first;
            for (const auto& r : model_->rootRows) {
                if (r.kind == TimelineKind::User && !r.body.empty()) {
                    first = r.body;
                    break;
                }
            }
            if (first.empty() && !model_->promptHistory.empty()) {
                // Skip slash-only history entries.
                for (const auto& h : model_->promptHistory) {
                    if (!h.empty() && h[0] != '/') {
                        first = h;
                        break;
                    }
                }
            }
            if (first.empty() && model_->rootAgent) {
                for (const auto& h : model_->rootAgent->history()) {
                    if (h.rfind("User: ", 0) == 0) {
                        first = h.substr(6);
                        break;
                    }
                }
            }
            if (first.empty()) {
                model_->appendNotice("replay", {"no first prompt — nothing to rerun"});
            } else {
                if (model_->running) {
                    stopAgentLoop("replay");
                    model_->running = false;  // don't steer — arm a new turn
                }
                while (!model_->atRoot()) model_->goBack();
                if (model_->rootAgent) {
                    model_->rootAgent->clearHistory();
                    for (const auto& name : model_->rootAgent->subAgentNames()) {
                        if (Agent* ch = model_->rootAgent->getSubAgent(name))
                            ch->clearHistory();
                    }
                }
                model_->clearTranscript();
                model_->pendingSteerBuffer.clear();
                model_->pendingContinue = false;
                model_->composer.value = first;
                model_->composer.cursor = static_cast<int>(first.size());
                model_->submitComposer();
                model_->appendNotice("replay", {"wiped · replaying first prompt"});
            }
        }
        if (result.clearTranscript) model_->clearTranscript();
        bool prefsDirty = false;
        if (result.toggleThoughts) {
            model_->showThoughts = !model_->showThoughts;
            model_->markProjFull();
            model_->rebuildViews();
            prefsDirty = true;
        }
        if (result.toggleTruncate) {
            model_->toggleTruncateBodies();
            prefsDirty = true;
        }
        if (result.toggleRaw) {
            model_->showRaw = !model_->showRaw;
            prefsDirty = true;
        }
        if (result.toggleTheme) {
            if (result.themeName == "graphite") theme::set(theme::Variant::Graphite);
            else if (result.themeName == "neon") theme::set(theme::Variant::Neon);
            else theme::toggle();
            result.lines = {std::string("active theme: ") + theme::name()};
            prefsDirty = true;
        }
        if (prefsDirty) persistUiPrefs(*model_);
        if (result.showPrompts) showCapturedPrompts();
        if (result.dumpPrompts) {
            auto messages = chat::dumpPrompts(model_->rootAgent ? model_->rootAgent->iterationPrompts()
                                                                : std::vector<std::string>{});
            model_->appendNotice("dump prompt", messages);
        }
        if (result.exportChat) {
            std::ostringstream hdr;
            hdr << "# leviathan chat export\n"
                << "# agent=" << model_->agentName
                << " provider=" << model_->agentProvider
                << " model=" << model_->agentModel << "\n"
                << "# session=" << (model_->activeSessionId.empty() ? "(none)"
                                                                   : model_->activeSessionId)
                << "\n"
                << "# source=timeline rows (structured markdown, full bodies)\n";
            auto copied = chat::exportTimelineMarkdown(model_->rootRows, hdr.str());
            model_->appendNotice("export chat",
                                 {copied.copied ? "wrote " + copied.destination
                                                : "failed " + copied.destination});
        }
        if (result.exportDump) {
            if (!model_->rootAgent) {
                model_->appendNotice("export dump", {"no live agent — launch one first"});
            } else {
                model_->rootAgent->dumpSessionArtifacts(/*force=*/true);
                std::string dir = model_->rootAgent->lastDevDumpDir();
                model_->appendNotice(
                    "export dump",
                    {dir.empty() ? "dump wrote (path unknown — see .leviathan/dev/)"
                                 : ("wrote " + dir +
                                    " (iterations.md raw.md history.md protocol.md)"),
                     "no agent.yml runtime.dev_mode required"});
            }
        }
        if (result.openGitGraph) {
            auto info = model::buildGitGraph();
            model_->gitGraphOpen = true;
            model_->gitGraphScroll = 0;
            model_->gitGraphMaxScroll = 0;
            model_->gitGraphFlash.clear();
            model_->gitGraphLines = std::move(info.lines);
            model_->requestRoute(PendingRoute::Main);
            return true;
        }
        if (result.openArtifacts && result.artifactsArgs.empty()) {
            chat::openArtifactBrowser(model_->artifactBrowser);
        } else if (result.openArtifacts) {
            if (model_->suspendTui) model_->suspendTui();
            int rc = chat::launchArtFullscreen(result.artifactsArgs,
                                              /*manageScreen=*/!static_cast<bool>(model_->suspendTui));
            if (model_->resumeTui) model_->resumeTui();
            // Silent on success — no toast spam. Only surface real failures.
            if (rc != 0) {
                model_->appendNotice("artifacts",
                                     {"art exited " + std::to_string(rc),
                                      "need ~/.pi/agent/bin/art ?"});
            }
            model_->transcriptWrapCache.invalidate();
            ++model_->transcriptVersion;
            model_->markProjFull();
            model_->rebuildViews();
        }
        if (result.switchModel) {
            handleModelCommand(result.modelSpec);
        }
        if (result.listModels) {
            handleModelsCommand(result.modelsProviderArg);
        }
        // ── Slash command batch runtime handlers ───────────────────────
        auto noticeLines = [&](const std::string& title,
                               const std::vector<std::string>& lines) {
            model_->appendNotice(title, lines);
        };
        auto splitLinesCapped = [&](const std::string& body, int cap) {
            std::vector<std::string> ls = splitDisplayLines(body);
            if (static_cast<int>(ls.size()) > cap) {
                ls.resize(static_cast<size_t>(cap));
                ls.push_back("… (truncated)");
            }
            return ls;
        };
        auto persistConfigKey = [](const std::string& key, const std::string& value) {
            const char* xdg = std::getenv("XDG_CONFIG_HOME");
            const char* home = std::getenv("HOME");
            std::string dir = (xdg && xdg[0]) ? std::string(xdg) + "/leviathan"
                                              : std::string(home && home[0] ? home : ".") +
                                                    "/.config/leviathan";
            std::string path = dir + "/config";
            std::vector<std::string> lines;
            {
                std::ifstream in(path);
                std::string line;
                while (std::getline(in, line)) lines.push_back(line);
            }
            bool replaced = false;
            for (auto& line : lines) {
                if (line.rfind(key + "=", 0) == 0) {
                    line = key + "=" + value;
                    replaced = true;
                }
            }
            if (!replaced) lines.push_back(key + "=" + value);
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            std::ofstream out(path, std::ios::trunc);
            if (!out) return false;
            for (const auto& line : lines) out << line << "\n";
            return true;
        };
        if (result.newSession) {
            if (model_->running || bridge_.turnActive()) {
                noticeLines("new session", {model_->running ? "turn live — stop first (Ctrl-C / x)"
                                                            : "the last turn is still stopping, try again in a moment"});
            } else if (!result.newAgentArg.empty()) {
                auto agents = catalog::discoverAgents(model_->dashboard.manifestDir);
                std::string want = result.newAgentArg;
                std::string foundPath;
                for (const auto& a : agents)
                    if (a.name == want ||
                        std::filesystem::path(a.manifestPath).parent_path().filename() == want) {
                        foundPath = a.manifestPath;
                        break;
                    }
                if (foundPath.empty()) {
                    noticeLines("new session", {"unknown agent: " + want,
                                                "use /agents to list launchable agents"});
                } else {
                    if (model_->rootAgent) model_->rootAgent->clearHistory();
                    model_->clearTranscript();
                    std::string id = session::mintSessionId();
                    model_->activeSessionId = id;
                    session::activeSession().set(id, session::activeSession().isEphemeral());
                    model_->dashboard.armedSessionId.clear();
                    model_->pendingLaunchManifest = foundPath;
                    model_->pendingLaunchKeepsSession = true;
                    model_->requestRoute(PendingRoute::Agent);
                    noticeLines("new session",
                                {"armed " + id + " · launching " + want + "…"});
                }
            } else {
                if (model_->rootAgent) model_->rootAgent->clearHistory();
                model_->clearTranscript();
                model_->pendingSteerBuffer.clear();
                model_->pendingContinue = false;
                std::string id = session::mintSessionId();
                model_->activeSessionId = id;
                session::activeSession().set(id, session::activeSession().isEphemeral());
                model_->dashboard.armedSessionId = id;
                model_->dashboard.armedAgent = model_->agentName;
                model_->dashboard.armedModel = model_->agentModel;
                model_->dashboard.refreshSessions(session::SessionManager(),
                                                  model_->globalSessions);
                noticeLines("new session", {"armed " + id + " · " + model_->agentName});
                model_->markProjFull();
                model_->rebuildViews();
            }
        }
        if (result.statsCommand) {
            std::vector<std::string> L;
            L.push_back("session   " + (model_->activeSessionId.empty()
                                            ? std::string("(none)")
                                            : model_->activeSessionId));
            L.push_back("agent     " + model_->agentName + " · " + model_->agentProvider + "/" +
                        model_->agentModel);
            if (model_->rootAgent) {
                Agent* a = model_->rootAgent;
                L.push_back("tokens    total " + formatTokensShort(a->sessionTotalTokens()) +
                            " · prompt " + formatTokensShort(a->sessionPromptTokens()) +
                            " · completion " + formatTokensShort(a->sessionCompletionTokens()) +
                            " · cached " + formatTokensShort(a->sessionCachedTokens()));
                double cap = a->maxCostUsd();
                L.push_back("spend     " + formatUsd(a->sessionCostUsd()) +
                            (cap > 0.0 ? " / " + formatUsd(cap) : " · no cap"));
                L.push_back("history   " + std::to_string(a->history().size()) + " lines · " +
                            std::to_string(model_->rootRows.size()) + " timeline rows");
            } else {
                L.push_back("agent     no live agent");
            }
            {
                session::SessionManager sm;
                auto all = sm.list();
                size_t turns = 0;
                for (const auto& s : all) turns += s.turnCount;
                L.push_back("disk      " + std::to_string(all.size()) +
                            " sessions · " + std::to_string(turns) + " records");
            }
            noticeLines("stats", L);
        }
        if (result.doctorCommand) {
            std::vector<std::string> L;
            L.push_back(std::string("build     ") + "leviathan · " + model_->agentName);
            L.push_back(std::string("config    provider=") + cfg_.provider + " model=" +
                        cfg_.model + " · " + (model_->agentProvider.empty() ? "?" : model_->agentProvider) +
                        "/" + (model_->agentModel.empty() ? "?" : model_->agentModel));
            L.push_back(std::string("manifest  ") + (cfg_.manifestPath.empty() ? "(none)" : cfg_.manifestPath));
            L.push_back(std::string("harness   ") + (cfg_.harnessPath.empty() ? "(default)" : cfg_.harnessPath) +
                        (cfg_.harnessPath.empty() ||
                                 std::filesystem::exists(cfg_.harnessPath)
                             ? " ✓"
                             : " ✗ missing"));
            auto roots = catalog::manifestsSearchRoots(model_->dashboard.manifestDir);
            L.push_back("roots     " + std::to_string(roots.size()) + " manifests roots · " +
                        std::to_string(catalog::discoverManifests(model_->dashboard.manifestDir).size()) +
                        " modules");
            auto keyState = [](const char* k) {
                const char* v = std::getenv(k);
                return std::string(k) + (v && v[0] ? "=set" : "=unset");
            };
            L.push_back("keys      " + keyState("SUBQ_API_KEY") + " · " + keyState("GROQ_API_KEY") +
                        " · " + keyState("OPENCODE_API_KEY"));
            L.push_back(std::string("cwd       ") + model_->sessionCwd);
            L.push_back("next      /doctor checks env/manifests; dry-run: leviathan --dry-run run -p hi");
            noticeLines("doctor", L);
        }
        if (result.blockUndo) {
            if (model_->running) noticeLines("undo", {"turn live — stop first"});
            else if (model_->undoBlockOp()) noticeLines("undo", {"restored previous block state"});
            else noticeLines("undo", {"nothing to undo"});
        }
        if (result.blockRedo) {
            if (model_->running) noticeLines("redo", {"turn live — stop first"});
            else if (model_->redoBlockOp()) noticeLines("redo", {"re-applied block edit"});
            else noticeLines("redo", {"nothing to redo"});
        }
        if (result.expandBlocks) {
            auto& rows = model_->atRoot() ? model_->rootRows : model_->nestedRows;
            const std::string arg = result.expandArg.empty() ? std::string("all") : result.expandArg;
            if (arg == "block") {
                if (model_->selectedBlock >= 0 &&
                    model_->selectedBlock < static_cast<int>(model_->blockRowIndex.size())) {
                    int ri = model_->blockRowIndex[static_cast<size_t>(model_->selectedBlock)];
                    if (ri >= 0 && ri < static_cast<int>(rows.size()))
                        rows[static_cast<size_t>(ri)].collapsed =
                            !rows[static_cast<size_t>(ri)].collapsed;
                }
            } else {
                const bool collapse = (arg == "none");
                for (auto& r : rows) r.collapsed = collapse;
            }
            model_->markProjFull();
            model_->rebuildViews();
            noticeLines("expand", {arg == "block" ? "toggled selected block"
                                                   : (arg == "none" ? "collapsed all blocks"
                                                                    : "expanded all blocks")});
        }
        Agent* slashAg = model_->rootAgent;
        if (result.showContext) {
            std::vector<std::string> L;
            std::string carg = result.contextArg;
            while (!carg.empty() && std::isspace(static_cast<unsigned char>(carg.front())))
                carg.erase(carg.begin());
            while (!carg.empty() && std::isspace(static_cast<unsigned char>(carg.back())))
                carg.pop_back();
            auto writeContextDump = [&]() -> std::string {
                if (!slashAg) return {};
                Json::Value d(Json::objectValue);
                std::string sid = model_->activeSessionId.empty()
                                      ? std::string("current")
                                      : model_->activeSessionId;
                const auto& c = slashAg->config();
                d["session_id"] = model_->activeSessionId;
                d["agent"] = c.name;
                d["provider"] = c.provider;
                d["model"] = c.model;
                d["runtime_mode"] = c.runtimeMode;
                d["thinking_level"] = c.thinkingLevel;
                d["manifest_path"] = c.manifestPath;
                d["estimated_prompt_tokens"] = slashAg->estimatedPromptTokens();
                d["session_tokens"] = static_cast<Json::Int64>(slashAg->sessionTotalTokens());
                d["cost_usd"] = slashAg->sessionCostUsd();
                Json::Value hist(Json::arrayValue);
                for (const auto& h : slashAg->history()) hist.append(h);
                d["history"] = hist;
                Json::Value prompts(Json::arrayValue);
                for (const auto& pp : slashAg->iterationPrompts()) prompts.append(pp);
                d["iteration_prompts"] = prompts;
                Json::Value outs(Json::arrayValue);
                for (const auto& oo : slashAg->iterationOutputs()) outs.append(oo);
                d["iteration_outputs"] = outs;
                d["raw_llm_output"] = slashAg->rawLlOutput();
                d["response_output"] = slashAg->responseOutput();
                d["thought_output"] = slashAg->thoughtOutput();
                d["protocol_events"] = static_cast<Json::Int64>(slashAg->protocolEvents().size());
                std::string path = "/tmp/leviathan-context-" + sid + ".json";
                std::ofstream of(path, std::ios::trunc);
                if (!of) return {};
                Json::StreamWriterBuilder w;
                w["indentation"] = "  ";
                of << Json::writeString(w, d);
                of.close();
                return path;
            };
            if (carg.rfind("analyze", 0) == 0) {
                if (!slashAg) {
                    noticeLines("context", {"no live agent"});
                } else {
                    std::string rest = carg.substr(7);
                    while (!rest.empty() && std::isspace(static_cast<unsigned char>(rest.front())))
                        rest.erase(rest.begin());
                    std::string mode = "both";
                    auto sp = rest.find(' ');
                    std::string first = sp == std::string::npos ? rest : rest.substr(0, sp);
                    if (first == "snap" || first == "llm" || first == "both" || first == "offline") {
                        mode = first;
                        rest = sp == std::string::npos ? std::string() : rest.substr(sp + 1);
                    }
                    std::string path = writeContextDump();
                    std::string script = catalog::findShared(
                        "tools/context_analyze/probe_analyze.py",
                        model_->activeManifestPath);
                    if (path.empty()) {
                        noticeLines("context", {"analyze failed: cannot write context dump"});
                    } else if (script.empty()) {
                        noticeLines("context", {"analyze failed: tools/context_analyze/probe_analyze.py not found"});
                    } else {
                        std::string task;
                        for (const auto& h : slashAg->history()) {
                            if (h.rfind("User: ", 0) == 0) { task = h.substr(6); break; }
                        }
                        if (task.size() > 1200) task = task.substr(0, 1200);
                        Json::Value p(Json::objectValue);
                        p["context_file"] = path;
                        p["task"] = task.empty() ? std::string("audit current context") : task;
                        p["question"] = rest;
                        p["mode"] = mode;
                        std::string params = Json::writeString(Json::StreamWriterBuilder(), p);
                        model_->dashboard.flashNotice("context analyze · running (" + mode + ")…", 60000);
                        std::thread([m = model_, script, params]() {
                            process::Spec spec;
                            spec.argv = {"python3", script, params};
                            spec.timeoutMs = 120000;
                            spec.maxStdout = 256 * 1024;
                            spec.maxStderr = 64 * 1024;
                            process::Result pr = process::run(spec);
                            std::string out = pr.stdoutText;
                            if (out.empty() && !pr.stderrText.empty()) out = pr.stderrText;
                            m->contextAnalyzeText = std::move(out);
                            m->contextAnalyzeOk = pr.success();
                            m->contextAnalyzeReady.store(true, std::memory_order_release);
                            if (m->wakeHook) m->wakeHook();
                        }).detach();
                        noticeLines("context", {
                            "analyze started · mode=" + mode + " · " + path,
                            "result will arrive as a context analyze notice",
                        });
                    }
                }
                model_->rebuildViews();
                return true;
            }
            if (carg.rfind("dump", 0) == 0) {
                if (!slashAg) {
                    noticeLines("context", {"no live agent"});
                } else {
                    std::string path = writeContextDump();
                    if (path.empty()) {
                        noticeLines("context", {"dump failed: cannot write " + path});
                    } else {
                        size_t bytes = 0;
                        { std::ifstream f(path, std::ios::ate); bytes = f ? static_cast<size_t>(f.tellg()) : 0; }
                        noticeLines("context", {
                            "dumped → " + path + " (" + std::to_string(bytes) + "B)",
                            "analyze: /context analyze [both|snap|llm|offline] [question]",
                        });
                    }
                }
                model_->rebuildViews();
                return true;
            }
            if (!slashAg) {
                L.push_back("no live agent");
            } else {
                const auto& c = slashAg->config();
                int win = providers::providerKnownContextWindow(c.provider, c.model);
                if (c.trim.modelContextTokens > 0) win = c.trim.modelContextTokens;
                if (c.compaction.modelContextTokens > win)
                    win = c.compaction.modelContextTokens;
                L.push_back("agent     " + c.name + " · " + c.provider + "/" + c.model);
                L.push_back("session   " + (model_->activeSessionId.empty()
                                               ? std::string("(none)")
                                               : model_->activeSessionId));
                L.push_back("window    " + formatTokensShort(win) + " tok  ·  prompt ~" +
                            formatTokensShort(slashAg->estimatedPromptTokens()) + " tok");
                L.push_back("history   " + std::to_string(slashAg->history().size()) +
                            " lines  ·  cap " + std::to_string(c.effectiveHistoryCap()));
                L.push_back(std::string("trim      ") +
                            (c.trim.filterEnabled ? "filter" : (c.trim.enabled ? "tail" : "off")) +
                            "  ·  tail " + std::to_string(c.trim.tailCap > 0 ? c.trim.tailCap
                                                                          : c.historyCap));
                L.push_back(std::string("compact   ") +
                            (c.compaction.enabled ? "on " + c.compaction.profile : "off"));
                L.push_back("cost      " + formatUsd(slashAg->sessionCostUsd()) +
                            (c.maxCostUsd > 0 ? " / " + formatUsd(c.maxCostUsd) : "") +
                            "  ·  " + formatTokensShort(slashAg->sessionTotalTokens()) + " tok");
            }
            noticeLines("context", L);
        }
        if (result.compactCommand) {
            if (!slashAg) {
                noticeLines("compact", {"no live agent"});
            } else if (model_->running) {
                noticeLines("compact", {"turn live — stop first"});
            } else {
                std::string prof = result.compactProfile;
                if (!prof.empty()) {
                    if (prof != "light" && prof != "balanced" && prof != "aggressive" &&
                        prof != "off") {
                        noticeLines("compact", {"usage: /compact [light|balanced|aggressive|off]"});
                        model_->rebuildViews();
                        return true;
                    }
                    if (prof == "off") slashAg->setCompactionEnabled(false);
                    else slashAg->setCompactionProfile(prof);
                }
                bool fired = slashAg->applyCtxEconomyInPlace(0, true, model_->activeSessionId);
                std::string note = slashAg->lastCompactNote();
                noticeLines("compact", {fired ? "compaction/trim pass executed" : "nothing to compact",
                                        note.empty() ? "(no compaction note)" : note});
            }
        }
        if (result.trimCommand) {
            if (!slashAg) {
                noticeLines("trim", {"no live agent"});
            } else {
                std::string arg = result.trimArg;
                std::vector<std::string> L;
                const auto& c = slashAg->config();
                if (arg.empty()) {
                    L.push_back(std::string("state     ") +
                                (c.trim.filterEnabled ? "filter" : (c.trim.enabled ? "tail" : "off")));
                    L.push_back("tail_cap  " + std::to_string(c.trim.tailCap > 0 ? c.trim.tailCap
                                                                                 : c.historyCap));
                    L.push_back("usage: /trim [on|off|filter on|off|tokens <n>]");
                } else if (arg == "on") {
                    slashAg->setTrimEnabled(true);
                    L.push_back("trim enabled");
                } else if (arg == "off") {
                    slashAg->setTrimEnabled(false);
                    slashAg->setTrimFilterEnabled(false);
                    L.push_back("trim disabled");
                } else if (arg == "filter" || arg.rfind("filter ", 0) == 0) {
                    std::string v = arg.size() > 7 ? chat::trimCommandText(arg.substr(7)) : "on";
                    if (v == "on" || v.empty()) {
                        slashAg->setTrimFilterEnabled(true);
                        L.push_back("trim filter enabled");
                    } else if (v == "off") {
                        slashAg->setTrimFilterEnabled(false);
                        L.push_back("trim filter disabled");
                    } else {
                        L.push_back("usage: /trim filter on|off");
                    }
                } else if (arg.rfind("tokens ", 0) == 0) {
                    try {
                        int n = std::stoi(chat::trimCommandText(arg.substr(7)));
                        if (n > 0) {
                            slashAg->setTrimTailCap(n);
                            L.push_back("trim tail cap → " + std::to_string(n));
                        } else {
                            L.push_back("tokens must be > 0");
                        }
                    } catch (...) {
                        L.push_back("usage: /trim tokens <n>");
                    }
                } else {
                    L.push_back("usage: /trim [on|off|filter on|off|tokens <n>]");
                }
                noticeLines("trim", L);
            }
        }
        if (result.contextPin) {
            if (!slashAg) {
                noticeLines("pin", {"no live agent"});
            } else {
                std::string text = result.pinArg;
                if (text.empty()) text = model_->selectedBlocksText();
                if (text.empty()) {
                    noticeLines("pin", {"usage: /pin <file|text>  (or select blocks with v/V first)"});
                } else {
                    std::error_code ec;
                    Json::Value r = std::filesystem::is_regular_file(text, ec)
                                        ? slashAg->contextPin(text, true)
                                        : slashAg->contextPinText("slash-pin", text, true);
                    if (r.get("success", false).asBool()) {
                        noticeLines("pin", {"pinned " + std::to_string(r.get("bytes", 0).asUInt64()) +
                                            "B · " + std::to_string(r.get("pinned_count", 0).asInt()) +
                                            " pinned entries"});
                    } else {
                        noticeLines("pin", {"pin failed: " + r.get("error", "unknown").asString()});
                    }
                }
            }
        }
        if (result.contextUnpin) {
            if (!slashAg) {
                noticeLines("unpin", {"no live agent"});
            } else if (result.unpinArg.empty()) {
                noticeLines("unpin", {"usage: /unpin <label|id>"});
            } else {
                Json::Value r = slashAg->contextUnpin(result.unpinArg);
                if (r.get("success", false).asBool())
                    noticeLines("unpin", {"unpinned " + result.unpinArg});
                else
                    noticeLines("unpin", {"not found: " + result.unpinArg});
            }
        }
        if (result.contextPeek) {
            if (!slashAg) {
                noticeLines("peek", {"no live agent"});
            } else if (result.peekArg.empty()) {
                noticeLines("peek", {"usage: /peek <ctx://...|path>"});
            } else {
                Json::Value r = slashAg->contextPeek(result.peekArg, 1, true);
                std::string line = r.get("error", r.get("note", "")).asString();
                if (line.empty())
                    line = std::to_string(r.get("bytes", 0).asUInt64()) + "B of " + result.peekArg +
                           " go along with your next message";
                noticeLines("peek", {line});
            }
        }
        if (result.listRefs) {
            std::set<std::string> refs;
            if (!model_->selectedBlocks.empty() || model_->selectedBlock >= 0) {
                std::string selected = model_->selectedBlocksRefs();
                if (!selected.empty()) refs.insert(selected);
            }
            auto harvest = [&](const std::string& s) {
                size_t at = 0;
                while ((at = s.find("ctx://", at)) != std::string::npos) {
                    size_t end = s.find_first_of(" \t\r\n\"'`,;)]}", at);
                    refs.insert(s.substr(at, end == std::string::npos ? std::string::npos
                                                                      : end - at));
                    at += 6;
                }
            };
            for (const auto& r : model_->rootRows) {
                harvest(r.body);
                harvest(r.title);
            }
            std::vector<std::string> L(refs.begin(), refs.end());
            if (L.empty()) L.push_back("no ctx:// references in transcript");
            noticeLines("refs", L);
        }
        if (result.showCost) {
            std::vector<std::string> L;
            if (!slashAg) {
                L.push_back("no live agent");
            } else {
                const auto& c = slashAg->config();
                L.push_back("spent      " + formatUsd(slashAg->sessionCostUsd()));
                L.push_back("cap        " + (c.maxCostUsd > 0 ? formatUsd(c.maxCostUsd)
                                                              : std::string("(off)")));
                L.push_back("tokens     prompt " + formatTokensShort(slashAg->sessionPromptTokens()) +
                            " · completion " + formatTokensShort(slashAg->sessionCompletionTokens()) +
                            " · cached " + formatTokensShort(slashAg->sessionCachedTokens()));
                L.push_back("engine     " + c.provider + "/" + c.model);
            }
            model_->appendNotice("cost", L);
        }
        if (result.budgetCommand) {
            if (!slashAg) {
                noticeLines("budget", {"no live agent"});
            } else if (result.budgetArg.empty()) {
                double cap = slashAg->maxCostUsd();
                noticeLines("budget", {cap > 0 ? ("cap " + formatUsd(cap) + " · spent " +
                                                  formatUsd(slashAg->sessionCostUsd()))
                                               : std::string("cap off · spent " +
                                                             formatUsd(slashAg->sessionCostUsd())),
                                       "usage: /budget <usd>  (0 = off)"});
            } else {
                try {
                    double v = std::stod(result.budgetArg);
                    if (v < 0) v = 0;
                    slashAg->setMaxCostUsd(v);
                    persistConfigKey("max_cost", v > 0 ? result.budgetArg : "0");
                    noticeLines("budget", {v > 0 ? ("cap set " + formatUsd(v) + " (session + config)")
                                                 : std::string("cap off (session + config)")});
                } catch (...) {
                    noticeLines("budget", {"usage: /budget <usd>"});
                }
            }
        }
        if (result.cwdCommand) {
            std::error_code ec;
            if (result.cwdArg.empty()) {
                noticeLines("cwd", {std::filesystem::current_path(ec).string()});
            } else {
                std::string p = result.cwdArg;
                if (p == "~" || p.rfind("~/", 0) == 0) {
                    const char* home = std::getenv("HOME");
                    p = std::string(home ? home : "") + p.substr(1);
                }
                std::filesystem::path np(p);
                if (!std::filesystem::is_directory(np, ec)) {
                    noticeLines("cwd", {"not a directory: " + p});
                } else {
                    std::filesystem::current_path(np, ec);
                    if (ec) {
                        noticeLines("cwd", {"chdir failed: " + ec.message()});
                    } else {
                        model_->sessionCwd = std::filesystem::current_path().string();
                        noticeLines("cwd", {"cwd → " + model_->sessionCwd});
                    }
                }
            }
        }
        if (result.attachFile) {
            if (result.attachArg.empty()) {
                noticeLines("attach", {"usage: /attach <file>"});
            } else {
                std::string p = result.attachArg;
                if (p == "~" || p.rfind("~/", 0) == 0) {
                    const char* home = std::getenv("HOME");
                    p = std::string(home ? home : "") + p.substr(1);
                }
                std::ifstream in(p, std::ios::binary);
                if (!in) {
                    noticeLines("attach", {"cannot read: " + p});
                } else {
                    std::ostringstream ss;
                    ss << in.rdbuf();
                    std::string body = ss.str();
                    if (body.size() > 262144) body = body.substr(0, 262144) + "\n… (truncated)";
                    std::string block = "File: " + p + "\n```\n" + body + "\n```\n";
                    if (model_->composer.value.empty()) model_->composer.value = block;
                    else model_->composer.value += "\n" + block;
                    model_->composer.cursor =
                        static_cast<int>(model_->composer.value.size());
                    model_->focusComposer();
                    noticeLines("attach", {"staged " + std::to_string(body.size()) + "B in composer"});
                }
            }
        }
        if (result.askSubmit) {
            std::string q = result.askArg;
            bool refsOnly = false;
            if (q.rfind("--refs", 0) == 0) {
                refsOnly = true;
                q = chat::trimCommandText(q.substr(6));
            } else if (q.rfind("refs ", 0) == 0) {
                refsOnly = true;
                q = chat::trimCommandText(q.substr(5));
            }
            std::string ctxText;
            if (refsOnly) ctxText = model_->selectedBlocksRefs();
            else {
                ctxText = model_->pendingAskContext;
                if (ctxText.empty()) ctxText = model_->selectedBlocksText();
            }
            if (q.empty() && ctxText.empty()) {
                noticeLines("ask", {"usage: /ask <question>  (select blocks with v/V to attach context)"});
            } else {
                std::string prompt = "Answer the question using the selected context.\n\n";
                if (!ctxText.empty())
                    prompt += "<selected_context>\n" + ctxText + "\n</selected_context>\n\n";
                prompt += "Question: " +
                          (q.empty() ? std::string("Explain the selected context and highlight what matters.")
                                     : q);
                model_->pendingAskContext.clear();
                model_->selectedBlocks.clear();
                model_->composer.value = prompt;
                model_->composer.cursor = static_cast<int>(prompt.size());
                model_->submitComposer();
            }
        }
        if (result.summarizeCommand) {
            std::string text = model_->selectedBlocksText();
            if (text.empty()) text = model_->lastResponseBody();
            if (text.empty()) {
                noticeLines("summarize", {"nothing to summarize — select a block first"});
            } else {
                std::string prompt = "Summarize the following";
                if (!result.summarizeArg.empty()) prompt += " (" + result.summarizeArg + ")";
                prompt += ":\n\n" + text + "\n";
                model_->composer.value = prompt;
                model_->composer.cursor = static_cast<int>(prompt.size());
                model_->focusComposer();
                noticeLines("summarize", {"staged in composer — Enter to send"});
            }
        }
        if (result.switchProvider) {
            if (result.providerArg.empty()) {
                handleModelsCommand("");
            } else {
                std::string prov = result.providerArg;
                std::string spec = prov;
                if (prov.find('/') == std::string::npos) {
                    std::string dm = providers::defaultProviderModel(prov);
                    spec = dm.empty() ? prov : (prov + "/" + dm);
                }
                handleModelCommand(spec);
            }
        }
        if (result.thinkingCommand) {
            if (!slashAg) {
                noticeLines("thinking", {"no live agent"});
            } else if (result.thinkingArg.empty()) {
                std::string cur = slashAg->config().thinkingLevel;
                noticeLines("thinking", {"current: " + (cur.empty() ? std::string("off") : cur),
                                         "usage: /thinking [minimal|low|medium|high|off]"});
            } else {
                std::string v = result.thinkingArg;
                if (v != "minimal" && v != "low" && v != "medium" && v != "high" &&
                    v != "off") {
                    noticeLines("thinking", {"usage: /thinking [minimal|low|medium|high|off]"});
                } else {
                    slashAg->setThinkingLevel(v);
                    std::string mp = slashAg->config().manifestPath;
                    if (mp.empty()) mp = model_->activeManifestPath;
                    std::string perr = persistManifestScalar(
                        mp, {"cognitive_engine", "primary", "thinking_level"},
                        v == "off" ? std::string() : v);
                    if (perr.empty())
                        noticeLines("thinking", {"thinking level → " + v + " (live + manifest saved)"});
                    else
                        noticeLines("thinking", {"thinking level → " + v + " (live; manifest not updated: " + perr + ")"});
                }
            }
        }
        if (result.maxTokensCommand) {
            if (!slashAg) {
                noticeLines("max-tokens", {"no live agent"});
            } else if (result.maxTokensArg.empty()) {
                noticeLines("max-tokens", {std::to_string(slashAg->config().maxTokens),
                                           "usage: /max-tokens <n>  (0 = provider default)"});
            } else {
                try {
                    int n = std::stoi(result.maxTokensArg);
                    if (n < 0) n = 0;
                    slashAg->setMaxTokens(n);
                    std::string mp = slashAg->config().manifestPath;
                    if (mp.empty()) mp = model_->activeManifestPath;
                    std::string perr = persistManifestScalar(
                        mp, {"cognitive_engine", "primary", "parameters", "max_tokens"},
                        std::to_string(n));
                    noticeLines("max-tokens", {"max tokens → " + std::to_string(n) +
                                               (perr.empty() ? " (live + manifest saved)"
                                                             : " (live; manifest not updated: " + perr + ")")});
                } catch (...) {
                    noticeLines("max-tokens", {"usage: /max-tokens <n>"});
                }
            }
        }
        if (result.temperatureCommand) {
            if (!slashAg) {
                noticeLines("temperature", {"no live agent"});
            } else if (result.temperatureArg.empty()) {
                char b[32];
                std::snprintf(b, sizeof(b), "%.2f", slashAg->config().temperature);
                noticeLines("temperature", {b, "usage: /temperature <0..2>"});
            } else {
                try {
                    double v = std::stod(result.temperatureArg);
                    if (v < 0.0 || v > 2.0) {
                        noticeLines("temperature", {"range 0..2"});
                    } else {
                        slashAg->setTemperature(v);
                        std::string mp = slashAg->config().manifestPath;
                        if (mp.empty()) mp = model_->activeManifestPath;
                        char bs[32];
                        std::snprintf(bs, sizeof(bs), "%.2f", v);
                        std::string perr = persistManifestScalar(
                            mp, {"cognitive_engine", "primary", "parameters", "temperature"}, bs);
                        char b[160];
                        std::snprintf(b, sizeof(b), "temperature → %.2f (%s)", v,
                                      perr.empty() ? "live + manifest saved"
                                                   : "live; manifest not updated");
                        noticeLines("temperature", {b});
                    }
                } catch (...) {
                    noticeLines("temperature", {"usage: /temperature <0..2>"});
                }
            }
        }
        if (result.toolsCommand) {
            if (!slashAg) {
                noticeLines("tools", {"no live agent"});
            } else {
                std::string a = result.toolsArg;
                if (a.empty() || a == "list") {
                    auto names = slashAg->toolNames();
                    std::sort(names.begin(), names.end());
                    std::vector<std::string> L;
                    for (const auto& n : names) L.push_back(n);
                    if (L.empty()) L.push_back("(no tools imported)");
                    noticeLines("tools", L);
                } else if (a.rfind("run ", 0) == 0) {
                    std::string rest = chat::trimCommandText(a.substr(4));
                    std::string name = rest;
                    std::string paramsArg;
                    auto sp = rest.find(' ');
                    if (sp != std::string::npos) {
                        name = rest.substr(0, sp);
                        paramsArg = chat::trimCommandText(rest.substr(sp + 1));
                    }
                    if (name.empty()) {
                        noticeLines("tools", {"usage: /tools run <name> [json]"});
                    } else if (model_->running) {
                        noticeLines("tools", {"turn live — stop first"});
                    } else {
                        Json::Value params(Json::objectValue);
                        if (!paramsArg.empty()) {
                            Json::CharReaderBuilder rb;
                            std::string errs;
                            std::unique_ptr<Json::CharReader> r(rb.newCharReader());
                            Json::Value parsed;
                            if (r->parse(paramsArg.data(), paramsArg.data() + paramsArg.size(),
                                         &parsed, &errs) && parsed.isObject())
                                params = parsed;
                            else
                                params["input"] = paramsArg;
                        }
                        Json::Value res = slashAg->executeToolByName(name, params);
                        Json::StreamWriterBuilder wb;
                        wb["indentation"] = " ";
                        std::string out = Json::writeString(wb, res);
                        noticeLines("tool " + name, splitLinesCapped(out, 30));
                    }
                } else {
                    noticeLines("tools", {"usage: /tools [list|run <name> [json]]"});
                }
            }
        }
        if (result.agentsCommand) {
            std::vector<std::string> L;
            std::string a = result.agentsArg;
            if (a.rfind("launch ", 0) == 0) {
                std::string name = chat::trimCommandText(a.substr(7));
                std::string err;
                std::string path = catalog::resolveAgent(name, "", &err);
                if (path.empty()) {
                    noticeLines("agents", {"cannot resolve '" + name + "': " + err});
                } else if (model_->running) {
                    noticeLines("agents", {"live turn — stop before launching another agent"});
                } else {
                    model_->pendingLaunchManifest = path;
                    noticeLines("agents", {"launching " + name + " …"});
                }
            } else {
                if (slashAg) {
                    auto names = slashAg->subAgentNames();
                    std::sort(names.begin(), names.end());
                    for (const auto& n : names) L.push_back(n);
                }
                if (L.empty()) L.push_back("(no sub-agents imported)");
                noticeLines("agents", L);
            }
        }
        if (result.workflowsCommand) {
            std::string a = result.workflowsArg;
            auto all = catalog::discoverManifestsCached(model_->dashboard.manifestDir);
            std::vector<const catalog::ManifestEntry*> wfs;
            for (const auto& m : all)
                if (m.kind == "workflow") wfs.push_back(&m);
            if (a.rfind("run ", 0) == 0 || (!a.empty() && a != "list" &&
                                            a.find(' ') == std::string::npos)) {
                std::string name = a.rfind("run ", 0) == 0
                                       ? chat::trimCommandText(a.substr(4))
                                       : a;
                const catalog::ManifestEntry* hit = nullptr;
                for (const auto* m : wfs)
                    if (m->name == name || m->path == name) {
                        hit = m;
                        break;
                    }
                if (!hit && !wfs.empty() && a.rfind("run ", 0) != 0) hit = wfs.front();
                if (!hit) {
                    noticeLines("workflows", {"workflow not found: " + name});
                } else if (model_->workflowRun.isLive()) {
                    noticeLines("workflows", {"workflow already running"});
                } else {
                    model_->pendingRunWorkflow = hit->path;
                    model_->activeWorkflowManifestPath = hit->path;
                    model_->activeWorkflowName = hit->name;
                    model_->requestRoute(PendingRoute::Workflow);
                    noticeLines("workflows", {"running " + hit->name + " …"});
                }
            } else {
                std::vector<std::string> L;
                for (const auto* m : wfs) L.push_back(m->name + "  ·  " + m->relPath);
                if (L.empty()) L.push_back("(no workflows discovered)");
                L.push_back("usage: /workflows [list|run <name>]");
                noticeLines("workflows", L);
            }
        }
        if (result.relicsCommand) {
            std::string a = result.relicsArg;
            auto all = catalog::discoverManifestsCached(model_->dashboard.manifestDir);
            std::vector<const catalog::ManifestEntry*> rl;
            for (const auto& m : all)
                if (m.kind == "relic") rl.push_back(&m);
            auto find = [&](const std::string& name) -> const catalog::ManifestEntry* {
                for (const auto* m : rl)
                    if (m->name == name || m->path == name) return m;
                return nullptr;
            };
            if (a.rfind("probe ", 0) == 0 || a.rfind("open ", 0) == 0) {
                std::string name = chat::trimCommandText(a.substr(a.find(' ') + 1));
                const auto* hit = find(name);
                if (!hit) {
                    noticeLines("relics", {"relic not found: " + name});
                } else {
                    model_->activeRelicManifestPath = hit->path;
                    model_->activeRelicName = hit->name;
                    model_->requestRoute(PendingRoute::Relic);
                }
            } else {
                std::vector<std::string> L;
                for (const auto* m : rl) L.push_back(m->name + "  ·  " + m->relPath);
                if (L.empty()) L.push_back("(no relics discovered)");
                L.push_back("usage: /relics [list|probe <name>]");
                noticeLines("relics", L);
            }
        }
        if (result.feedsCommand) {
            std::string a = result.feedsArg;
            auto all = catalog::discoverManifestsCached(model_->dashboard.manifestDir);
            std::vector<const catalog::ManifestEntry*> fs;
            for (const auto& m : all)
                if (m.kind == "feed") fs.push_back(&m);
            auto find = [&](const std::string& name) -> const catalog::ManifestEntry* {
                for (const auto* m : fs)
                    if (m->name == name || m->path == name) return m;
                return nullptr;
            };
            if (a.rfind("sample ", 0) == 0 || a.rfind("open ", 0) == 0) {
                std::string name = chat::trimCommandText(a.substr(a.find(' ') + 1));
                const auto* hit = find(name);
                if (!hit) {
                    noticeLines("feeds", {"feed not found: " + name});
                } else {
                    model_->activeFeedManifestPath = hit->path;
                    model_->requestRoute(PendingRoute::Feed);
                }
            } else {
                std::vector<std::string> L;
                for (const auto* m : fs) L.push_back(m->name + "  ·  " + m->relPath);
                if (L.empty()) L.push_back("(no feeds discovered)");
                L.push_back("usage: /feeds [list|sample <name>]");
                noticeLines("feeds", L);
            }
        }
        if (result.settingsCommand) {
            std::string want = result.settingsArg;
            // trim + uppercase
            while (!want.empty() && std::isspace(static_cast<unsigned char>(want.front())))
                want.erase(want.begin());
            while (!want.empty() && std::isspace(static_cast<unsigned char>(want.back())))
                want.pop_back();
            for (char& c : want)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            if (!want.empty()) {
                // Rebuild the page so section_cursor_ starts at LOOK, then walk
                // to the requested section (SettingsPage owns its cursor).
                model_->settingsPage = inkcell::widgets::SettingsPage();
                model::initSettingsPage(model_->settingsPage, *model_);
                model_->settingsPageReady = true;
                static const char* kOrder[] = {"LOOK", "CHAT", "CONTEXT", "MODEL",
                                               "SESSION", "OVERLAYS", "VOICE", "STYLE",
                                               "KEYS", "DEV", "ACTIONS"};
                int idx = -1;
                for (int i = 0; i < static_cast<int>(sizeof(kOrder) / sizeof(kOrder[0])); ++i)
                    if (want == kOrder[i]) { idx = i; break; }
                if (idx < 0) {
                    noticeLines("settings", {std::string("unknown section: ") + want,
                                             "sections: LOOK CHAT CONTEXT MODEL SESSION OVERLAYS VOICE STYLE KEYS DEV ACTIONS"});
                } else {
                    for (int i = 0; i < idx; ++i) {
                        inkcell::KeyEvent ev(inkcell::KeyCode::Character, 'j');
                        model_->settingsPage.on_key(ev);
                    }
                }
            }
            model_->dashboard.select(model::DashboardSection::Settings);
            model_->requestRoute(PendingRoute::Main);
        }
        if (result.openHelp) {
            model_->helpVisible = true;
            model_->helpOpenedAtMs = model::DashboardState::nowMs();
            model_->openModalFocus("help");
        }
        if (result.toggleZen) {
            model_->zenMode = !model_->zenMode;
            model_->dashboard.chromeHiddenNow = model_->zenMode;
            if (!model_->zenMode) model_->dashboard.bumpNavActivity();
            model_->dashboard.flashNotice(model_->zenMode ? "zen on" : "zen off");
        }
        if (result.fieldCommand) {
            std::string a = result.fieldArg;
            std::istringstream iss(a);
            std::vector<std::string> tok;
            std::string w;
            while (iss >> w) tok.push_back(w);
            std::string sub = tok.empty() ? "" : tok[0];
            std::vector<std::string> L;
            if (sub == "on") {
                gfx::setFieldEnabled(true);
                L.push_back("field on");
            } else if (sub == "off") {
                gfx::setFieldEnabled(false);
                L.push_back("field off");
            } else if (sub == "next" || sub == "prev") {
                gfx::cycleField(sub == "next" ? 1 : -1);
                L.push_back(std::string("shader → ") + gfx::activeFieldName());
            } else if (sub == "shader" && tok.size() >= 2) {
                bool found = false;
                for (int i = 0; i < gfx::fieldCount(); ++i) {
                    const auto& sh = gfx::fieldShaders()[static_cast<size_t>(i)];
                    if (tok[1] == sh.id || tok[1] == sh.name || tok[1] == std::to_string(i)) {
                        gfx::setFieldIndex(i);
                        found = true;
                        break;
                    }
                }
                L.push_back(found ? (std::string("shader → ") + gfx::activeFieldName())
                                  : ("unknown shader: " + tok[1]));
            } else if (sub == "intensity" && tok.size() >= 2) {
                try { gfx::setFieldIntensityPct(std::stoi(tok[1])); L.push_back("intensity set"); }
                catch (...) { L.push_back("usage: /field intensity <50..200>"); }
            } else if (sub == "speed" && tok.size() >= 2) {
                try { gfx::setFieldSpeedPermille(std::stoi(tok[1])); L.push_back("speed set"); }
                catch (...) { L.push_back("usage: /field speed <500..2000>"); }
            } else if (sub == "interval" && tok.size() >= 2) {
                try { gfx::setFieldBucketMs(std::stoi(tok[1])); L.push_back("interval set"); }
                catch (...) { L.push_back("usage: /field interval <50..2000>"); }
            } else if (sub == "alpha" && tok.size() >= 2) {
                try { gfx::setFieldOverlayAlphaPct(std::stoi(tok[1])); L.push_back("overlay alpha set"); }
                catch (...) { L.push_back("usage: /field alpha <0..100>"); }
            } else {
                L.push_back(std::string("field   ") + (gfx::fieldEnabled() ? "on" : "off") +
                            " · shader " + gfx::activeFieldName() + " (" + gfx::activeFieldId() + ")");
                L.push_back("motion  intensity " + std::to_string(gfx::fieldIntensityPct()) +
                            "% · speed " + std::to_string(gfx::fieldSpeedPermille()) +
                            " · interval " + std::to_string(gfx::fieldBucketMs()) +
                            "ms · alpha " + std::to_string(gfx::fieldOverlayAlphaPct()) + "%");
                L.push_back("usage: /field [on|off|next|prev|shader <id|idx>|intensity <pct>|speed <permille>|interval <ms>|alpha <pct>]");
            }
            persistUiPrefs(*model_);
            noticeLines("field", L);
        }
        if (result.copyCommand) {
            std::string mode = result.copyMode;
            std::string text;
            if (mode == "selection") text = model_->selectedBlocksText();
            else if (mode == "all") text = chat::joinLines(model_->transcriptView.lines);
            else {
                mode = "last";
                text = model_->lastResponseBody();
            }
            if (text.empty()) {
                noticeLines("copy", {"nothing to copy (" + mode + ")"});
            } else {
                auto copied = chat::copyText(text, "/tmp/leviathan-copy.txt");
                noticeLines("copy", {copied.copied ? ("copied " + std::to_string(text.size()) +
                                                      "B (" + mode + ")")
                                                   : ("failed → " + copied.destination)});
            }
        }
        if (result.searchCommand) {
            if (result.searchQuery.empty()) {
                noticeLines("search", {"usage: /search <query>"});
            } else {
                std::string needle = result.searchQuery;
                std::string lowNeedle = needle;
                for (char& c : lowNeedle) c = static_cast<char>(std::tolower((unsigned char)c));
                std::vector<std::string> hits;
                const auto& lines = model_->transcriptView.lines;
                for (size_t i = 0; i < lines.size() && hits.size() < 12; ++i) {
                    std::string low = lines[i];
                    for (char& c : low) c = static_cast<char>(std::tolower((unsigned char)c));
                    if (low.find(lowNeedle) != std::string::npos)
                        hits.push_back(std::to_string(i + 1) + ": " +
                                       inkcell::text::truncate(lines[i], 100));
                }
                if (hits.empty()) hits.push_back("no matches for: " + needle);
                noticeLines("search", hits);
            }
        }
        if (result.reloadCommand) {
            std::string target = result.reloadTarget;
            if (target == "ui") {
                ::leviathan::ui::loadUiPrefs();
                noticeLines("reload", {"ui prefs reloaded"});
            } else {
                model_->dashboard.refreshManifests();
                if (slashAg) slashAg->reloadManifests(false);
                noticeLines("reload", {"manifests reloaded"});
            }
        }
        if (result.copyAll) {
            auto copied = chat::copyText(chat::joinLines(model_->transcriptView.lines), "/tmp/leviathan-cp-all.txt");
            model_->appendNotice("copy transcript", {copied.copied ? "wrote " + copied.destination
                                                                  : "failed " + copied.destination});
        }
        if (result.copyRaw) {
            std::string raw = model_->rootAgent ? model_->rootAgent->rawLlOutput() : model_->raw;
            auto copied = chat::copyText(raw, "/tmp/leviathan-cp-raw.txt");
            model_->appendNotice("copy raw", {copied.copied ? "wrote " + copied.destination
                                                           : "failed " + copied.destination});
        }
        if (result.explainSelection) {
            std::string text = model_->selectedBlocksText();
            if (text.empty()) text = model_->lastResponseBody();
            if (text.empty()) {
                model_->appendNotice("explain", {"nothing to explain — select a block first"});
            } else {
                model_->composer.value =
                    "Explain the following block or selection: what it does, "
                    "why it matters, and anything surprising.\n\n" + text + "\n";
                model_->composer.cursor = static_cast<int>(model_->composer.value.size());
                model_->focusComposer();
                model_->appendNotice("explain", {"staged in composer — Enter to send"});
            }
        }
        if (!result.composerReplacement.empty()) {
            model_->composer.value = result.composerReplacement;
            model_->composer.cursor = static_cast<int>(model_->composer.value.size());
        } else if (!result.lines.empty()) {
            model_->appendNotice(result.title, result.lines);
        }
        model_->rebuildViews();
        return true;
    }

    void showCapturedPrompts() {
        std::vector<std::string> lines;
        if (!model_->rootAgent || model_->rootAgent->iterationPrompts().empty()) {
            lines.push_back("no prompts captured — run a prompt first");
        } else {
            const auto& prompts = model_->rootAgent->iterationPrompts();
            for (size_t i = 0; i < prompts.size(); ++i) {
                lines.push_back("--- iteration " + std::to_string(i + 1) + " ---");
                auto promptLines = splitDisplayLines(prompts[i]);
                lines.insert(lines.end(), promptLines.begin(), promptLines.end());
            }
        }
        model_->appendNotice("prompts", lines);
    }

    void forkActiveSession() {
        auto sfx = [](const std::string& id) {
            return id.size() > 8 ? id.substr(id.size() - 8) : id;
        };
        const std::string src = model_->activeSessionId;
        if (src.empty()) {
            model_->appendNotice("fork", {"no active session to fork"});
            return;
        }
        if (model_->running) {
            model_->appendNotice("fork", {"turn live — stop (Ctrl-C / x) before fork"});
            return;
        }
        try {
            session::SessionManager sm;
            std::string newId = session::mintSessionId();
            auto title = std::string("fork of ") + sfx(src);
            Session fork = session::forkSession(sm, src, newId, title);
            model_->dashboard.refreshSessions(sm, model_->globalSessions);
            model_->dashboard.flashNotice("forked " + sfx(src) + " → " + sfx(fork.id) +
                                          " · resume from Sessions (f forks again)");
            model_->appendNotice("fork", {"forked " + sfx(src) + " → " + sfx(fork.id),
                                          "active session unchanged — resume the fork from Sessions"});
        } catch (const std::exception& e) {
            model_->appendNotice("fork", {std::string("fork failed: ") + e.what()});
        }
    }

    void stopAgentLoop(const char* reason) {
        if (model_->askActive) {
            model_->askDialog.cancelled = true;
            model_->askActive = false;
            model_->closeModalFocus("ask");
            bridge_.cancelAllAsks();
            chat::Notification n;
            n.id = "cancel";
            n.source = "cancel";
            n.severity = "warn";
            n.title = std::string("ask cancelled · ") + reason;
            n.lifetimeMs = metrics::kNoticeLongMs;
            model_->notificationStack.push(std::move(n));
        }
        if (model_->running) {
            model_->status = "cancelling";
            if (model_->rootAgent)
                model_->rootAgent->requestStop(RunStopKind::Operator);
            else
                requestRunStop(RunStopKind::Operator);
            // Optimistic UI settle — don't wait for TurnDone to drop sticky chips.
            // Must clear running here: if TurnDone is slow/lost, the next Enter
            // would take the steer path and never paint a YOU row.
            model_->running = false;
            model_->pendingActionIds.clear();
            model_->pendingOps = 0;
            model_->actionCount = 0;
            model_->resultCount = 0;
            chat::Notification n;
            n.id = "cancel";
            n.source = "cancel";
            n.severity = "warn";
            n.title = std::string("stopping · ") + reason;
            n.lifetimeMs = metrics::kNoticeLongMs;
            model_->notificationStack.push(std::move(n));
            // Keep transcript clean — status line + alert carry the signal.
        } else if (!model_->askActive) {
            chat::Notification n;
            n.id = "cancel";
            n.source = "cancel";
            n.severity = "info";
            n.title = "no active turn";
            n.lifetimeMs = metrics::kNoticeNormalMs;
            model_->notificationStack.push(std::move(n));
        }
    }

    // Completion state for the current composer value: command token rows
    // before the first space, argument rows (history + suggestions) after it.
    struct CompletionState {
        std::vector<chat::ChatCompletionItem> items;
        std::string stem;
        bool argMode = false;
    };

    CompletionState buildCompletionsFor(const std::string& value, int cursor) const {
        CompletionState st;
        if (value.empty() || value[0] != '/') return st;
        size_t sp = value.find(' ');
        int cur = std::max(0, std::min(cursor, static_cast<int>(value.size())));
        if (sp == std::string::npos || cur <= static_cast<int>(sp)) {
            std::string prefix = sp == std::string::npos ? value : value.substr(0, sp);
            st.items = chat::completeChatCommandItems(prefix, slashDevMode());
            st.stem = prefix;
            return st;
        }
        std::string cmd = value.substr(0, sp);
        std::string argPrefix =
            value.substr(sp + 1, static_cast<size_t>(std::max(0, cur - static_cast<int>(sp) - 1)));
        std::vector<chat::ChatCompletionItem> extra;
        auto addArg = [&](const std::string& v, const std::string& desc,
                          const std::string& kind = "arg") {
            if (!v.empty()) extra.push_back({v, desc.empty() ? v : desc, kind});
        };
        if (cmd == "/model" || cmd == "/models" || cmd == "/provider") {
            for (const auto& p : providers::availableProviders()) {
                addArg(p, "provider " + p, "provider");
                if (cmd != "/provider") {
                    std::string dm = providers::defaultProviderModel(p);
                    if (!dm.empty())
                        addArg(p + "/" + dm, dm + "  ·  default model", "model");
                }
            }
        } else if (cmd == "/theme") {
            addArg("graphite", "dark graphite palette", "theme");
            addArg("neon", "high-contrast neon palette", "theme");
        } else if (cmd == "/debug") {
            addArg("export-chat", "write transcript markdown", "debug");
            addArg("export-dump", "write full dev dump", "debug");
            addArg("prompts", "list resolved prompts", "debug");
            addArg("dump-prompt", "dump assembled harness prompt", "debug");
            addArg("copy-raw", "copy raw last protocol block", "debug");
        } else if (cmd == "/compact") {
            addArg("light", "minimal drop · keep most context", "profile");
            addArg("balanced", "default compaction profile", "profile");
            addArg("aggressive", "drop most old context", "profile");
            addArg("status", "show compaction state", "profile");
        } else if (cmd == "/trim") {
            addArg("on", "enable context trim", "toggle");
            addArg("off", "disable context trim", "toggle");
            addArg("filter", "cycle trim filter", "filter");
            addArg("tokens", "trim budget in tokens (e.g. tokens 8000)", "arg");
        } else if (cmd == "/thinking") {
            for (const char* lv : {"minimal", "low", "medium", "high", "off"})
                addArg(lv, std::string(lv) + " reasoning level", "level");
        } else if (cmd == "/field") {
            for (const char* v : {"on", "off", "next", "prev", "shader", "intensity", "speed",
                                  "interval", "alpha"})
                addArg(v, std::string("field ") + v, "field");
        } else if (cmd == "/context") {
            addArg("show", "show window, trim/compact state, tokens", "arg");
            addArg("dump", "export raw context JSON to /tmp", "arg");
            addArg("analyze", "analyze context: offline + Snap + LLM (optional question)", "arg");
        } else if (cmd == "/settings") {
            for (const char* s : {"LOOK", "CHAT", "CONTEXT", "MODEL", "SESSION", "OVERLAYS",
                                  "VOICE", "STYLE", "KEYS", "DEV", "ACTIONS"})
                addArg(s, std::string("open ") + s + " section", "section");
        } else if (cmd == "/session" || cmd == "/copy" || cmd == "/export" ||
                   cmd == "/summarize" || cmd == "/ask") {
            std::vector<std::pair<std::string, std::string>> subs;
            if (cmd == "/session")
                subs = {{"show", "show active session"}, {"id", "print bare session id"},
                        {"copy", "copy session id to clipboard"}, {"yank", "copy session id to clipboard"},
                        {"list", "list sessions"}, {"export", "export active session"}};
            else if (cmd == "/copy")
                subs = {{"last", "copy last response"}, {"all", "copy transcript"},
                        {"selection", "copy selected blocks"}};
            else if (cmd == "/export")
                subs = {{"chat", "export markdown"}, {"dump", "export dev dump"}};
            else if (cmd == "/summarize")
                subs = {{"selection", "summarize selected blocks"},
                        {"last", "summarize last response"}};
            else if (cmd == "/ask")
                subs = {{"--refs", "attach selected/yanked refs"},
                        {"--last", "ask about last response"}};
            for (const auto& [v, d] : subs) addArg(v, d, "sub");
        } else if (cmd == "/tools" || cmd == "/workflows" || cmd == "/relics" ||
                   cmd == "/feeds" || cmd == "/agents") {
            std::string kind = cmd.substr(1);
            if (kind == "agents") kind = "agent";
            if (!kind.empty() && kind.back() == 's') kind.pop_back();
            for (const auto& m : catalog::discoverManifestsCached(model_->dashboard.manifestDir)) {
                if (m.kind == kind) addArg(m.name, m.summary.empty() ? m.name : m.summary, kind);
            }
        }
        st.argMode = true;
        st.items = chat::completeChatArgItems(cmd, argPrefix, model_->promptHistory, extra);
        st.stem = cmd + " " + argPrefix;
        return st;
    }

    void applyCompletionItems(const CompletionState& st, int selectIndex) {
        model_->tabMatches.clear();
        model_->tabDescriptions.clear();
        model_->tabKinds.clear();
        for (const auto& it : st.items) {
            model_->tabMatches.push_back(it.value);
            model_->tabDescriptions.push_back(it.description);
            model_->tabKinds.push_back(it.kind);
        }
        model_->tabStem = st.stem;
        if (st.items.empty()) model_->tabMatchIndex = -1;
        else if (selectIndex < 0) model_->tabMatchIndex = 0;
        else model_->tabMatchIndex = selectIndex % static_cast<int>(st.items.size());
    }

    void refreshLiveCompletion() {
        auto st = buildCompletionsFor(model_->composer.value, model_->composer.cursor);
        if (st.items.empty()) {
            model_->clearTabCompletion();
            return;
        }
        applyCompletionItems(st, 0);
    }

    void cycleCompletion(int delta) {
        if (model_->tabMatches.empty()) return;
        const int n = static_cast<int>(model_->tabMatches.size());
        int idx = model_->tabMatchIndex;
        if (idx < 0) idx = delta >= 0 ? 0 : n - 1;
        else idx = ((idx + delta) % n + n) % n;
        model_->tabMatchIndex = idx;
        const std::string& pick = model_->tabMatches[static_cast<size_t>(idx)];
        model_->composer.value = pick;
        model_->composer.cursor = static_cast<int>(pick.size());
    }

    // Completion contract:
    //  - Tab: bash/readline-style completion only — extend to longest common
    //    prefix; single match completes (command gets trailing space). Never
    //    cycles rows. Remaining candidates stay listed in the dropdown.
    //  - Arrows / Ctrl-J/K / Shift-Tab: traverse dropdown selection.
    void completeSlashCommand(bool reverse, bool fromArrows = false) {
        std::string value = model_->composer.value;
        if (value.empty()) {
            value = "/";
            model_->composer.value = value;
            model_->composer.cursor = 1;
        }
        if (value[0] != '/') return;
        auto st = buildCompletionsFor(model_->composer.value, model_->composer.cursor);
        if (st.items.empty()) {
            model_->clearTabCompletion();
            return;
        }
        const bool navigating = fromArrows || reverse;
        if (navigating) {
            if (model_->tabMatches.empty() || model_->tabStem != st.stem)
                applyCompletionItems(st, -1);
            auto& matches = model_->tabMatches;
            const int n = static_cast<int>(matches.size());
            if (n <= 0) return;
            int idx;
            if (model_->tabMatchIndex < 0)
                idx = (fromArrows && !reverse) ? 0 : (reverse ? n - 1 : 0);
            else if (reverse)
                idx = (model_->tabMatchIndex - 1 + n) % n;
            else
                idx = (model_->tabMatchIndex + 1) % n;
            model_->tabMatchIndex = idx;
            const std::string& pick = matches[static_cast<size_t>(idx)];
            model_->composer.value = pick;
            model_->composer.cursor = static_cast<int>(pick.size());
            return;
        }
        // Tab: complete only, never cycle.
        if (model_->tabMatches.empty() || model_->tabStem != st.stem)
            applyCompletionItems(st, -1);
        auto& matches = model_->tabMatches;
        if (matches.size() == 1) {
            std::string pick = matches.front();
            if (!st.argMode && (pick.empty() || pick.back() != ' ')) pick += " ";
            model_->composer.value = pick;
            model_->composer.cursor = static_cast<int>(pick.size());
            model_->clearTabCompletion();
            // Completing a command to "/cmd " should immediately surface its
            // arg suggestions (providers/models/history) without another key.
            refreshLiveCompletion();
            return;
        }
        std::string lcp = chat::commonPrefixOf(matches);
        const std::string cur = model_->composer.value;
        if (lcp.size() > cur.size() && lcp.compare(0, cur.size(), cur) == 0) {
            model_->composer.value = lcp;
            model_->composer.cursor = static_cast<int>(lcp.size());
            auto st2 = buildCompletionsFor(lcp, static_cast<int>(lcp.size()));
            if (st2.items.size() == 1) {
                std::string pick = st2.items.front().value;
                if (!st2.argMode && (pick.empty() || pick.back() != ' ')) pick += " ";
                model_->composer.value = pick;
                model_->composer.cursor = static_cast<int>(pick.size());
                model_->clearTabCompletion();
                refreshLiveCompletion();
            } else if (!st2.items.empty()) {
                applyCompletionItems(st2, 0);
            }
            return;
        }
        // Already at LCP: keep the remaining options listed; no cycling.
        if (model_->tabMatchIndex < 0) model_->tabMatchIndex = 0;
    }

    void addBlockHelp(inkcell::CommandRegistry& reg, const std::string& key,
                      const std::string& title, const std::string& desc = {}) const {
        inkcell::Command c;
        c.id = "block." + key;
        c.category = "THIS VIEW";
        c.default_key = key;
        c.title = title;
        c.description = desc;
        c.visible = true;
        c.enabled = true;
        reg.add(c);
    }

    inkcell::CommandRegistry currentHelpRegistry() const {
        using inkcell::CommandRegistry;
        const TimelineRow* row = model_->timelineFocus ? model_->selectedRow() : nullptr;
        if (!row) {
            CommandRegistry reg;
            auto add = [&](const std::string& k, const std::string& title, const std::string& desc) {
                addBlockHelp(reg, k, title, desc);
            };
            if (model_->composer.focused) {
                add("Enter", "Send", "submit prompt or run slash command");
                add("Shift+Enter", "Newline", "insert a line break");
                add("Tab", "Complete", "slash/arg completion to LCP (no cycle)");
                add("↑/↓", "History / rows", "prompt history or completion row");
                add("Ctrl-J/K", "Menu / Page", "traverse completion rows or cycle pages");
                add("Ctrl-P", "Palette", "command palette");
                add("Ctrl-C / Ctrl-X", "Stop", "stop the running turn");
                add("Ctrl-O", "View", "cycle stream / compact / alt view");
                add("Ctrl-T", "Thoughts", "toggle thought rows");
                add("Ctrl-F", "Footer", "cycle footer pane");
                add("Esc", "Timeline", "focus transcript block selection");
                add("?", "Help", "this sheet");
            } else {
                add("j/k", "Move", "select previous / next block");
                add("g/G", "Ends", "first / last block");
                add("Enter", "Open", "what it does depends on the card");
                add("o", "More", "everything the card can do");
                add("z", "Collapse", "toggle selected block body");
                add("y", "Yank", "copy selected block(s) text");
                add("F", "Fork", "fork active session (deep copy; same as /fork)");
                add("p", "Pipe", "stage selected block(s) into composer");
                add("a", "Ask", "ask with selected block(s) as context");
                add("A", "Ask refs", "ask with stable block/action/ctx references");
                add("Space", "Pick", "toggle block in multi-selection");
                add("v", "Visual pick", "toggle-as-you-move selection");
                add("V", "Visual range", "grab contiguous block range");
                add("Ctrl-Z", "Pop exchange", "undo last exchange");
                add("Esc", "Composer", "return focus to the prompt box");
                add("?", "Help", "this sheet");
            }
            return reg;
        }
        CommandRegistry reg;
        auto kindName = [&]() -> std::string {
            switch (row->kind) {
                case TimelineKind::User: return "user prompt";
                case TimelineKind::Thought: return "thought";
                case TimelineKind::Action:
                    return row->actionName.empty() ? std::string("action")
                                                   : ("action · " + row->actionName);
                case TimelineKind::Result:
                    return row->actionName.empty() ? std::string("result")
                                                   : ("result · " + row->actionName);
                case TimelineKind::Response: return "response";
                case TimelineKind::Final: return "final response";
                case TimelineKind::Error: return "error";
                case TimelineKind::Status: return "status";
                case TimelineKind::Stream: return "raw stream";
                case TimelineKind::Log: return "shell log";
                case TimelineKind::Ledger: return "context ledger";
            }
            return "block";
        };
        // What this card does, in his words: Enter first, then the rest.
        {
            const auto card = selectedCard();
            const auto offers = cards::actionsFor(card);
            const std::string first = cards::defaultFor(card, model_->cardChoices);
            if (first == "menu") addBlockHelp(reg, "Enter", "Choose", "what to do with this " + kindName());
            for (const auto& a : offers)
                if (a.id == first) addBlockHelp(reg, "Enter", a.title, a.what.substr(0, a.what.find('\n')));
            for (const auto& a : offers)
                if (a.id != first) addBlockHelp(reg, std::string("o ") + a.key, a.title, a.what.substr(0, a.what.find('\n')));
        }
        addBlockHelp(reg, "j/k", "Move", "select previous / next block");
        addBlockHelp(reg, "g/G", "Ends", "first / last block");
        addBlockHelp(reg, "z", row->collapsed ? "Expand" : "Collapse", "toggle block body collapse");
        addBlockHelp(reg, "Z", "Collapse all", "collapse/expand all blocks of the same kind");
        addBlockHelp(reg, "y", "Yank", "copy selected block(s) text");
        addBlockHelp(reg, "Y", "Yank refs", "copy stable block/action/ctx:// references");
        addBlockHelp(reg, "F", "Fork", "fork active session (deep copy; same as /fork)");
        addBlockHelp(reg, "x", "Delete", "delete selected block(s) (u undo)");
        addBlockHelp(reg, "J/K", "Move", "move selected block(s) down / up (u undo)");
        addBlockHelp(reg, "u/U", "Undo/Redo", "undo / redo block operator edits");
        addBlockHelp(reg, "A", "Ask refs", "ask with stable block/action/ctx references");
        addBlockHelp(reg, "p", "Pipe", "stage selected block(s) into composer");
        addBlockHelp(reg, "a", "Ask", "ask with selected block(s) as context");
        addBlockHelp(reg, "Space", "Pick", "toggle block in multi-selection");
        addBlockHelp(reg, "v", "Visual pick", "toggle-as-you-move selection (Esc ends)");
        addBlockHelp(reg, "V", "Visual range", "grab contiguous block range");
        addBlockHelp(reg, "X", "Keep", "store the selected block(s) as an artifact");
        addBlockHelp(reg, "P", "Pin", "inject selected block into agent context");
        addBlockHelp(reg, "e", "Peek", "open ctx:// body when block elided");
        addBlockHelp(reg, "Ctrl-Z", "Pop", "undo last exchange (not while running)");
        addBlockHelp(reg, "Ctrl-J/K", "Scroll", "fine scroll transcript ±1");
        addBlockHelp(reg, "Esc", "Composer", "return focus to the prompt box");
        return reg;
    }

    void handle(const inkcell::Action& action) override {
        if (action.is("shell.focus_composer")) model_->focusComposer();
        else if (action.is("shell.focus_timeline")) model_->focusTimeline();
        else if (action.is("shell.toggle_raw")) {
            model_->showRaw = !model_->showRaw;
            model_->markProjFull();
            model_->rebuildViews();
        } else if (action.is("shell.toggle_thoughts")) {
            model_->showThoughts = !model_->showThoughts;
            model_->markProjFull();
            model_->rebuildViews();
        } else if (action.is("scroll.up")) model_->selectDelta(-1);
        else if (action.is("scroll.down")) model_->selectDelta(1);
        else if (action.is("history.enter")) cardEnter();
        else if (action.is("history.back")) model_->goBack();
    }
};

}  // namespace leviathan::ui::scenes
