#pragma once
// Hub keyboard routing — out-of-line MainScene::on_key.

#include <sys/stat.h>
#include <unistd.h>

#include "inkcell/key.hpp"
#include "src/ui/model/settings_table.hpp"
#include "src/ui/chat/chat_io.hpp"

namespace leviathan::ui::scenes {

inline bool MainScene::on_key(const inkcell::KeyEvent& event) {
    using inkcell::KeyCode;
    if (askKey(event)) return true;
    auto& dash = model_->dashboard;

    // Settings is a widget-owned surface. Dispatch here, before the global
    // shortcuts below, so no hub key can shadow text entry or row editing
    // inside the page. Previously "s" cycled the shader and digits 0-9 picked
    // shaders while Settings was open, which collided with typing.
    // Ctrl chords belong to global chrome (ctrl-j/ctrl-k drive the nav pill),
    // never to the settings page. SettingsPage's sidebar branch matches a bare
    // 'j'/'k' and does not test ctrl(), so dispatching blindly made ctrl-j move
    // the settings section instead of the pill.
    if (dash.section == model::DashboardSection::Settings && !event.ctrl() &&
        !model_->cmdPalette.open) {
        if (!model_->settingsPageReady) {
            model::initSettingsPage(model_->settingsPage, *model_);
            model_->settingsPageReady = true;
        }
        if (event.code == KeyCode::Escape &&
            model_->settingsPage.on_key(event)) {
            return true;
        }
        if (model_->settingsPage.on_key(event)) return true;
    }

    // Palette has priority when open / closing input sink
    if (model_->cmdPalette.open && !model_->cmdPalette.closing) {
        std::string action;
        if (components::handleCmdPaletteKey(model_->cmdPalette, event, &action)) {
            if (!action.empty()) runPaletteAction(action);
            return true;
        }
    }

    // Ctrl-P opens palette
    if (event.code == KeyCode::Character && event.ctrl() &&
        (event.ch == 'p' || event.ch == 'P')) {
        model_->cmdPalette.toggle(components::hubCommands());
        return true;
    }

    // ── Session tree overlay (Sessions page t) ──
    auto refreshSessionTree = [&]() {
        auto info = model::buildSessionTree(model_->activeSessionId);
        model_->sessionTreeLines = std::move(info.lines);
        model_->sessionTreeIds = std::move(info.ids);
        if (model_->sessionTreeSel >= static_cast<int>(model_->sessionTreeLines.size()))
            model_->sessionTreeSel = std::max(0, static_cast<int>(model_->sessionTreeLines.size()) - 1);
    };
    if (model_->sessionTreeOpen) {
        const int total = static_cast<int>(model_->sessionTreeLines.size());
        if (event.code == KeyCode::Escape ||
            (event.code == KeyCode::Character && !event.ctrl() &&
             (event.ch == 'q' || event.ch == 'Q' || event.ch == 't' || event.ch == 'T'))) {
            model_->sessionTreeOpen = false;
            model_->sessionTreeFlash.clear();
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() &&
            (event.ch == 'j' || event.ch == 'J' || event.ch == 'k' || event.ch == 'K')) {
            if (total > 0) {
                int ns = model_->sessionTreeSel + ((event.ch == 'j' || event.ch == 'J') ? 1 : -1);
                model_->sessionTreeSel = std::max(0, std::min(total - 1, ns));
            }
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() &&
            (event.ch == 'g' || event.ch == 'G')) {
            model_->sessionTreeSel = event.ch == 'g' ? 0 : std::max(0, total - 1);
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() &&
            (event.ch == 'r' || event.ch == 'R')) {
            refreshSessionTree();
            model_->sessionTreeFlash = "refreshed";
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() &&
            (event.ch == 'y' || event.ch == 'Y')) {
            const int idx = model_->sessionTreeSel;
            if (idx >= 0 && idx < static_cast<int>(model_->sessionTreeIds.size())) {
                const std::string id = model_->sessionTreeIds[static_cast<size_t>(idx)];
                auto copied = chat::copyText(id, "/tmp/leviathan-yank.txt");
                model_->sessionTreeFlash = copied.copied ? "yanked " + id
                                                         : ("saved " + copied.destination);
            }
            return true;
        }
        if (event.code == KeyCode::Enter) {
            const int idx = model_->sessionTreeSel;
            if (idx >= 0 && idx < static_cast<int>(model_->sessionTreeIds.size())) {
                const std::string id = model_->sessionTreeIds[static_cast<size_t>(idx)];
                for (int i = 0; i < static_cast<int>(dash.sessions.size()); ++i) {
                    if (dash.sessions[static_cast<size_t>(i)].id == id) {
                        dash.sessionIndex = i;
                        model_->sessionTreeOpen = false;
                        resumeSelectedSession();
                        return true;
                    }
                }
                model_->sessionTreeFlash = "session hidden/filtered: " + id + " (u show subs / v archived)";
            }
            return true;
        }
        return true;
    }

    // ── Git graph overlay (Ctrl-G / palette) ──
    auto openGitGraph = [&]() {
        auto info = model::buildGitGraph();
        model_->gitGraphOpen = true;
        model_->gitGraphScroll = 0;
        model_->gitGraphMaxScroll = 0;
        model_->gitGraphFlash.clear();
        model_->gitGraphLines = std::move(info.lines);
    };
    if (model_->gitGraphOpen) {
        if (event.code == KeyCode::Escape ||
            (event.code == KeyCode::Character && !event.ctrl() &&
             (event.ch == 'q' || event.ch == 'Q')) ||
            (event.code == KeyCode::Character && event.ctrl() &&
             (event.ch == 'g' || event.ch == 'G'))) {
            model_->gitGraphOpen = false;
            model_->gitGraphFlash.clear();
            return true;
        }
        if (event.code == KeyCode::PageDown ||
            (event.code == KeyCode::Character && !event.ctrl() &&
             (event.ch == ' ' || event.ch == 'j' || event.ch == 'J'))) {
            model_->gitGraphScroll = std::min(
                model_->gitGraphMaxScroll,
                model_->gitGraphScroll + (event.code == KeyCode::PageDown ? 12 : 1));
            model_->gitGraphFlash.clear();
            return true;
        }
        if (event.code == KeyCode::PageUp ||
            (event.code == KeyCode::Character && !event.ctrl() &&
             (event.ch == 'k' || event.ch == 'K'))) {
            model_->gitGraphScroll = std::max(
                0, model_->gitGraphScroll - (event.code == KeyCode::PageUp ? 12 : 1));
            model_->gitGraphFlash.clear();
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() &&
            (event.ch == 'g' || event.ch == 'G')) {
            model_->gitGraphScroll = (event.ch == 'g') ? 0 : model_->gitGraphMaxScroll;
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() &&
            (event.ch == 'y' || event.ch == 'Y')) {
            std::string report = "LEVIATHAN git graph report\n";
            for (const auto& l : model_->gitGraphLines) report += l + "\n";
            auto copied = chat::copyText(report, "/tmp/leviathan-git-graph.txt");
            model_->gitGraphFlash = copied.copied ? "copied report" : ("saved " + copied.destination);
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() &&
            (event.ch == 'r' || event.ch == 'R')) {
            auto info = model::buildGitGraph();
            model_->gitGraphLines = std::move(info.lines);
            model_->gitGraphScroll = 0;
            model_->gitGraphFlash = "refreshed";
            return true;
        }
        return true;
    }
    if (event.code == KeyCode::Character && event.ctrl() &&
        (event.ch == 'g' || event.ch == 'G')) {
        openGitGraph();
        return true;
    }

    // ── Manifest debug overlay (I on manifest pages) ──
    if (model_->manifestDebugOpen) {
        const int total = static_cast<int>(model_->manifestDebugLines.size());
        if (event.code == KeyCode::Escape ||
            (event.code == KeyCode::Character && !event.ctrl() &&
             (event.ch == 'q' || event.ch == 'I'))) {
            model_->manifestDebugOpen = false;
            model_->manifestDebugFlash.clear();
            return true;
        }
        if (event.code == KeyCode::PageDown ||
            (event.code == KeyCode::Character && !event.ctrl() &&
             (event.ch == ' ' || event.ch == 'j' || event.ch == 'J'))) {
            model_->manifestDebugScroll = std::min(
                model_->manifestDebugMaxScroll,
                model_->manifestDebugScroll +
                    (event.code == KeyCode::PageDown ? 12 : 1));
            model_->manifestDebugFlash.clear();
            return true;
        }
        if (event.code == KeyCode::PageUp ||
            (event.code == KeyCode::Character && !event.ctrl() &&
             (event.ch == 'k' || event.ch == 'K'))) {
            model_->manifestDebugScroll =
                std::max(0, model_->manifestDebugScroll -
                                (event.code == KeyCode::PageUp ? 12 : 1));
            model_->manifestDebugFlash.clear();
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() &&
            (event.ch == 'g' || event.ch == 'G')) {
            model_->manifestDebugScroll = (event.ch == 'g') ? 0 : model_->manifestDebugMaxScroll;
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() &&
            (event.ch == 'y' || event.ch == 'Y')) {
            std::string report = model_->manifestDebugTitle + "\n" + model_->manifestDebugPath + "\n";
            for (const auto& l : model_->manifestDebugLines) report += l + "\n";
            auto copied = chat::copyText(report, "/tmp/leviathan-manifest-debug.txt");
            model_->manifestDebugFlash = copied.copied ? "copied report" : ("saved " + copied.destination);
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() &&
            (event.ch == 'r' || event.ch == 'R')) {
            const auto* sel = dash.selectedManifest();
            if (sel) {
                auto info = model::buildManifestDebug(*sel, dash.manifests, &dash.relicHealth);
                model_->manifestDebugTitle = "MANIFEST DEBUG · " + info.kind + " · " + info.name;
                model_->manifestDebugPath = info.path;
                model_->manifestDebugLines = std::move(info.lines);
                model_->manifestDebugScroll = 0;
                model_->manifestDebugFlash = "refreshed";
            }
            return true;
        }
        return true;
    }
    if (event.code == KeyCode::Character && !event.ctrl() && event.ch == 'E' &&
        (dash.section == model::DashboardSection::Manifests ||
         dash.section == model::DashboardSection::Tools ||
         dash.section == model::DashboardSection::Relics ||
         dash.section == model::DashboardSection::Feeds ||
         dash.section == model::DashboardSection::Workflows)) {
        const auto* sel = dash.selectedManifest();
        return openInEditor(*model_, sel ? sel->path : std::string());
    }
    if (event.code == KeyCode::Character && !event.ctrl() && event.ch == 'I' &&
        (dash.section == model::DashboardSection::Manifests ||
         dash.section == model::DashboardSection::Tools ||
         dash.section == model::DashboardSection::Relics ||
         dash.section == model::DashboardSection::Feeds ||
         dash.section == model::DashboardSection::Workflows)) {
        const auto* sel = dash.selectedManifest();
        if (!sel) {
            dash.flashNotice("no manifest selected");
            return true;
        }
        auto info = model::buildManifestDebug(*sel, dash.manifests, &dash.relicHealth);
        model_->manifestDebugOpen = true;
        model_->manifestDebugScroll = 0;
        model_->manifestDebugMaxScroll = 0;
        model_->manifestDebugFlash.clear();
        model_->manifestDebugTitle = "MANIFEST DEBUG · " + info.kind + " · " + info.name;
        model_->manifestDebugPath = info.path;
        model_->manifestDebugLines = std::move(info.lines);
        return true;
    }

    // ── Sessions rename / describe edit modes (r / i on Sessions) ──
    // ── Home prompt: the chat composer, one key earlier ───────────
    // Same buffer as the chat, so a half-written draft follows you there.
    if (dash.homePrompt) {
        if (event.code == KeyCode::Escape) {
            dash.homePrompt = false;
            return true;
        }
        if (event.code == KeyCode::Enter && !event.shift() && !event.ctrl()) {
            dash.homePrompt = false;
            submitHomePrompt();
            return true;
        }
        if (event.code == KeyCode::Character && event.ctrl() && event.ch == 'u') {
            model_->composer.value.clear();
            model_->composer.cursor = 0;
            return true;
        }
        if (event.code == KeyCode::Character && event.ctrl() && event.ch == 'c') {
            dash.homePrompt = false;
            return true;
        }
        model_->composer.handle_key(event);
        return true;
    }

    if (!dash.renameSessionId.empty() || !dash.describeSessionId.empty()) {
        const bool isDesc = dash.renameSessionId.empty();
        std::string& target = isDesc ? dash.describeSessionId : dash.renameSessionId;
        std::string& buf = isDesc ? dash.describeBuffer : dash.renameBuffer;
        const size_t maxLen = isDesc ? 160 : 80;
        if (event.code == KeyCode::Escape) {
            target.clear();
            buf.clear();
            return true;
        }
        if (event.code == KeyCode::Enter) {
            session::SessionManager sm;
            const std::string id = target;
            const bool ok = isDesc ? session::setSessionDescription(sm, id, buf)
                                   : sm.rename(id, buf);
            target.clear();
            buf.clear();
            if (ok) {
                dash.pendingSessionCursorId = id;
                dash.refreshSessions();
                dash.flashNotice(isDesc ? "description saved" : "session renamed");
            } else {
                dash.flashNotice(isDesc ? "description failed" : "rename failed");
            }
            return true;
        }
        if (event.code == KeyCode::Backspace) {
            while (!buf.empty() &&
                   (static_cast<unsigned char>(buf.back()) & 0xC0) == 0x80)
                buf.pop_back();
            if (!buf.empty()) buf.pop_back();
            return true;
        }
        if (event.code == KeyCode::Character && event.ctrl() && event.ch == 'u') {
            buf.clear();
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() && !event.alt())
            if (buf.size() < maxLen) buf.push_back(event.ch);
        return true;
    }

    // ── Manifest import modal (path input) ───────────────────────
    if (dash.manifestImportMode) {
        if (event.code == KeyCode::Escape) {
            dash.manifestImportMode = false;
            dash.manifestImportBuffer.clear();
            return true;
        }
        if (event.code == KeyCode::Enter) {
            const std::string path = dash.manifestImportBuffer;
            dash.manifestImportMode = false;
            dash.manifestImportBuffer.clear();
            if (path.empty()) {
                dash.flashNotice("import cancelled — empty path");
            } else {
                importManifestFromPath(path);
            }
            return true;
        }
        if (event.code == KeyCode::Backspace) {
            while (!dash.manifestImportBuffer.empty() &&
                   (static_cast<unsigned char>(dash.manifestImportBuffer.back()) & 0xC0) == 0x80)
                dash.manifestImportBuffer.pop_back();
            if (!dash.manifestImportBuffer.empty()) dash.manifestImportBuffer.pop_back();
            return true;
        }
        if (event.code == KeyCode::Character && event.ctrl() && event.ch == 'u') {
            dash.manifestImportBuffer.clear();
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() && !event.alt())
            if (dash.manifestImportBuffer.size() < 300)
                dash.manifestImportBuffer.push_back(event.ch);
        return true;
    }

    // ── Search mode ──────────────────────────────────────────────
    if (dash.searchMode) {
        if (event.code == KeyCode::Escape) {
            dash.searchMode = false;
            dash.searchQuery.clear();
            dash.refreshManifests();
            dash.refreshSessions(session::SessionManager(), model_->globalSessions);
            bumpNotice();
            return true;
        }
        if (event.code == KeyCode::Enter) {
            dash.searchMode = false;
            bumpNotice();
            return true;
        }
        if (event.code == KeyCode::Backspace) {
            if (!dash.searchQuery.empty()) dash.searchQuery.pop_back();
            dash.refreshManifests();
            dash.refreshSessions(session::SessionManager(), model_->globalSessions);
            bumpNotice();
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() && event.ch >= 32) {
            dash.searchQuery.push_back(static_cast<char>(event.ch));
            dash.refreshManifests();
            dash.refreshSessions(session::SessionManager(), model_->globalSessions);
            bumpNotice();
            return true;
        }
        return true;
    }

    // ── CWD inline edit mode (Settings · CWD · e) ─────────────────
    // Mirrors searchMode: char buffer, backspace, enter commits (~ expanded),
    // esc cancels. Only active when settings page is on the CWD row.
    if (dash.cwdEditMode) {
        if (event.code == KeyCode::Escape) {
            dash.cwdEditMode = false;
            dash.cwdEditBuffer.clear();
            bumpNotice();
            return true;
        }
        if (event.code == KeyCode::Enter) {
            dash.cwdEditMode = false;
            std::string raw = dash.cwdEditBuffer;
            dash.cwdEditBuffer.clear();
            // Empty buffer clears the setting (process CWD).
            if (raw.empty()) {
                model_->sessionCwd.clear();
                dash.flashNotice("cwd · cleared (process default)");
            } else {
                std::string resolved = expandHome(raw);
                // Validate before committing — operator can fix typos without
                // a surprise chdir to a non-existent path.
                struct stat st {};
                if (::stat(resolved.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                    model_->sessionCwd = resolved;
                    // Actually chdir now so Main/Sessions pages reflect the
                    // new CWD immediately. applySessionCwd also soft-kills any
                    // live session before the workspace switch.
                    std::string actual = applySessionCwd();
                    dash.flashNotice(actual.empty()
                                         ? std::string("cwd · invalid: ") + resolved
                                         : "cwd · " + actual);
                } else {
                    dash.flashNotice("cwd · invalid: " + resolved);
                }
            }
            persistUiPrefs(*model_);
            return true;
        }
        if (event.code == KeyCode::Backspace) {
            if (!dash.cwdEditBuffer.empty()) dash.cwdEditBuffer.pop_back();
            return true;
        }
        if (event.code == KeyCode::Character && !event.ctrl() && event.ch >= 32) {
            dash.cwdEditBuffer.push_back(static_cast<char>(event.ch));
            return true;
        }
        return true;
    }

    // Tab walks sections. It must NEVER park focus on the pill dock: the dock
    // is navigation, not a focus target, and hijacking Tab there made the
    // Settings section unreachable by keyboard. (Same rule the calendar
    // shell documents: "never hijack Tab to highlight the nav pill".)
    // ctrl-j / ctrl-k still move the dock cursor directly.
    // F1 opens the contextual help card (the calendar help card, hub edition).
    // ? toggles the same card (operator directive: help on ?, Settings via pill).
    if (event.code == KeyCode::Function && event.function == 1) {
        model_->helpVisible = !model_->helpVisible;
        if (model_->helpVisible) model_->helpOpenedAtMs = model::DashboardState::nowMs();
        return true;
    }
    if (model_->helpVisible) {
        if (event.code == KeyCode::Escape ||
            (event.code == KeyCode::Character && event.ch == 63)) {
            model_->helpVisible = false;
            return true;
        }
    }
    // Tab cycles CONTENT focus only. It must never move the section cursor
    // (ctrl-j / ctrl-k own the dock) and must never park focus on the pill:
    // while focus was Dock, the section keys below were unreachable, which is
    // why Settings felt untabbable. Forcing Content here is the whole fix.
    if (event.code == KeyCode::Tab) {
        dash.focus = model::DashboardFocus::Content;
        if (dash.section == model::DashboardSection::Manifests && workflowSelectionActive()) {
            dash.wfCanvasFocus = !dash.wfCanvasFocus;
            dash.flashNotice(dash.wfCanvasFocus ? "canvas focus · hjkl pan · [] node"
                                                : "list focus");
            return true;
        }
        return true;
    }

    // ── ctrl-j = prev · ctrl-k = next ────────────────────────────
    if (event.ctrl() && event.code == KeyCode::Character) {
        if (event.ch == 'j' || event.ch == 'J') {
            dash.moveNavigation(-1);
            bumpNotice();
            return true;
        }
        if (event.ch == 'k' || event.ch == 'K') {
            dash.moveNavigation(1);
            bumpNotice();
            return true;
        }
    }

    // When dock focused, plain j/k also cycle (no chord needed)
    if (dash.focus == model::DashboardFocus::Dock && !event.ctrl() &&
        event.code == KeyCode::Character) {
        if (event.ch == 'j' || event.ch == 'J') {
            dash.moveNavigation(-1);
            bumpNotice();
            return true;
        }
        if (event.ch == 'k' || event.ch == 'K') {
            dash.moveNavigation(1);
            bumpNotice();
            return true;
        }
    }

    if (event.code == KeyCode::Escape) {
        if (model_->workflowRun.isLive() || model_->workflowRun.isActive()) {
            model_->pendingStopWorkflow = true;
            model_->workflowRun.requestCancel();
            dash.flashNotice("stopping workflow…");
            return true;
        }
        if (dash.wfCanvasExpanded) {
            dash.wfCanvasExpanded = false;
            dash.flashNotice("canvas docked");
            return true;
        }
        if (dash.wfCanvasFocus) {
            dash.wfCanvasFocus = false;
            dash.flashNotice("list focus");
            return true;
        }
        if (dash.focus == model::DashboardFocus::Dock) {
            dash.focus = model::DashboardFocus::Content;
            return true;
        }
        if (!dash.searchQuery.empty()) {
            dash.searchQuery.clear();
            dash.refreshManifests();
            dash.flashNotice("search cleared");
            return true;
        }
        if (!dash.tagFilter.empty()) {
            dash.tagFilter.clear();
            dash.refreshManifests();
            dash.flashNotice("tag cleared");
            return true;
        }
        if (!dash.manifestFilter.empty()) {
            dash.manifestFilter.clear();
            dash.refreshManifests();
            dash.flashNotice("kind cleared");
            return true;
        }
        return true;
    }

    // Content list nav / settings option nav
    if (dash.focus == model::DashboardFocus::Content && !event.ctrl()) {
        const bool up = event.code == KeyCode::ArrowUp ||
                        (event.code == KeyCode::Character && (event.ch == 'k' || event.ch == 'K'));
        const bool down = event.code == KeyCode::ArrowDown ||
                          (event.code == KeyCode::Character && (event.ch == 'j' || event.ch == 'J'));
        const bool left = event.code == KeyCode::ArrowLeft ||
                          (event.code == KeyCode::Character && (event.ch == 'h' || event.ch == 'H'));
        const bool right = event.code == KeyCode::ArrowRight ||
                           (event.code == KeyCode::Character && (event.ch == 'l' || event.ch == 'L'));

        // Infinite canvas owns hjkl when focused (workflow selected).
        if (dash.section == model::DashboardSection::Manifests && dash.wfCanvasFocus &&
            workflowSelectionActive()) {
            const float pan = event.shift() ? 8.f : 3.f;
            if (left) {
                dash.wfCamX -= pan;
                return true;
            }
            if (right) {
                dash.wfCamX += pan;
                return true;
            }
            if (up) {
                dash.wfCamY -= pan;
                return true;
            }
            if (down) {
                dash.wfCamY += pan;
                return true;
            }
            if (event.code == KeyCode::Character && (event.ch == '[' || event.ch == 'p')) {
                dash.wfFocusNode = std::max(0, dash.wfFocusNode - 1);
                dash.wfAnimNodePending = true;
                return true;
            }
            if (event.code == KeyCode::Character && (event.ch == ']' || event.ch == 'n')) {
                ++dash.wfFocusNode;
                dash.wfAnimNodePending = true;
                return true;
            }
        }

        if (false) {
            // (settings handled at the top of on_key)
        } else {
            if (up) {
                if (dash.section == model::DashboardSection::Home) dash.moveHome(-1);
                else if (dash.section == model::DashboardSection::Sessions) dash.moveSession(-1);
                else if (dash.section == model::DashboardSection::Evals) dash.moveEval(-1);
                else if (dash.section == model::DashboardSection::Manifests ||
                         dash.section == model::DashboardSection::Tools ||
                         dash.section == model::DashboardSection::Relics ||
                         dash.section == model::DashboardSection::Feeds ||
                         dash.section == model::DashboardSection::Workflows)
                    dash.moveManifest(-1);
                return true;
            }
            if (down) {
                if (dash.section == model::DashboardSection::Home) dash.moveHome(1);
                else if (dash.section == model::DashboardSection::Sessions) dash.moveSession(1);
                else if (dash.section == model::DashboardSection::Evals) dash.moveEval(1);
                else if (dash.section == model::DashboardSection::Manifests ||
                         dash.section == model::DashboardSection::Tools ||
                         dash.section == model::DashboardSection::Relics ||
                         dash.section == model::DashboardSection::Feeds ||
                         dash.section == model::DashboardSection::Workflows)
                    dash.moveManifest(1);
                return true;
            }
        }
    }

    if (dash.section == model::DashboardSection::Evals) {
        if (event.code == KeyCode::PageDown) {
            dash.scrollEvalPreview(8);
            return true;
        }
        if (event.code == KeyCode::PageUp) {
            dash.scrollEvalPreview(-8);
            return true;
        }
        if (event.code == KeyCode::Home) {
            dash.evalPreviewScroll = 0;
            return true;
        }
        if (event.code == KeyCode::End) {
            dash.evalPreviewScroll = 100000;
            return true;
        }
    }
    if (event.code == KeyCode::Enter && dash.section == model::DashboardSection::Evals) {
        if (const auto* e = dash.selectedEval()) {
            dash.loadEvalPreview();
            dash.flashNotice("eval · " + e->kind + " · " + e->relPath + "  (" +
                             std::to_string(e->bytes) + "B)");
        }
        return true;
    }
    if (event.code == KeyCode::Enter && dash.section != model::DashboardSection::Settings) {
        activate();
        return true;
    }

    if (event.code == KeyCode::Character && !event.ctrl()) {
        // Leader-leader: space space → palette (not in search)
        if (event.ch == ' ') {
            if (model_->cmdPalette.noteSpace()) {
                model_->cmdPalette.show(components::hubCommands());
                return true;
            }
            // single space swallowed on hub (no type-ahead surface)
            return true;
        }
        model_->cmdPalette.clearLeader();

        // Manifests / Tools / Relics: v toggles the structured ownership tree.
        if ((dash.section == model::DashboardSection::Manifests ||
             dash.section == model::DashboardSection::Tools ||
             dash.section == model::DashboardSection::Relics ||
             dash.section == model::DashboardSection::Feeds) && event.ch == 'v' &&
            !event.ctrl()) {
            dash.manifestTree = !dash.manifestTree;
            dash.refreshManifests();
            dash.flashNotice(dash.manifestTree ? "tree view · on" : "tree view · off");
            persistUiPrefs(*model_);
            return true;
        }

        // Workflows: r runs the selected workflow in place (no page hop).
        if (dash.section == model::DashboardSection::Workflows && event.ch == 'r') {
            const auto* sel = dash.selectedManifest();
            std::string path = sel ? sel->path : std::string();
            std::string wname = sel ? sel->name : std::string();
            if (path.empty()) {
                auto all = catalog::discoverManifestsCached(dash.manifestDir);
                for (const auto& m : all)
                    if (m.kind == "workflow") { path = m.path; wname = m.name; break; }
            }
            if (path.empty()) {
                dash.flashNotice("no workflow selected");
                return true;
            }
            if (!model::workflowRunnablePath(path, wname)) {
                dash.flashNotice("workflow spec · not runnable");
                return true;
            }
            if (model_->workflowRun.isLive()) {
                dash.flashNotice("already running \u00b7 x stop (workflow page)");
                return true;
            }
            model_->pendingRunWorkflow = path;
            model_->activeWorkflowManifestPath = path;
            model_->activeWorkflowName = wname;
            dash.flashNotice("running " + wname + "\u2026");
            return true;
        }

        // Relics: 'p' forces a live health re-probe (cache TTL 2s).
        if (dash.section == model::DashboardSection::Relics && event.ch == 'p') {
            dash.relicHealthAtMs = 0;
            dash.flashNotice("probing relic health…", 1200);
            return true;
        }

        // Kind digits on Manifests — operable facets
        if (dash.section == model::DashboardSection::Manifests && event.ch >= '0' &&
            event.ch <= '9') {
            if (dash.applyKindDigit(event.ch - '0')) {
                bumpNotice();
                return true;
            }
        }
        switch (event.ch) {
            case '/':
                if (dash.section == model::DashboardSection::Manifests ||
                    dash.section == model::DashboardSection::Sessions ||
                    dash.section == model::DashboardSection::Home) {
                    if (dash.section == model::DashboardSection::Home)
                        dash.select(model::DashboardSection::Sessions);
                    dash.searchMode = true;
                    dash.focus = model::DashboardFocus::Content;
                    dash.notice = "search: "; dash.noticeExpireAtMs = 0;
                    return true;
                }
                break;
            case 'c':
            case 'C':
                // Chat route always — canvas center is '.' (no clash).
                model_->requestRoute(PendingRoute::Agent);
                return true;
            case '.':
                if (dash.section == model::DashboardSection::Manifests &&
                    workflowSelectionActive()) {
                    dash.wfAnimFramePending = true;  // animated frame in draw
                    dash.flashNotice("frame");
                    return true;
                }
                break;
            case 'o':
            case 'O':
                dash.select(model::DashboardSection::Home);
                model_->launchError.clear();
                bumpNotice();
                return true;
            case 'g':
            case 'G': {
                // Vim list jumps: g = top, G = bottom of the CURRENT list
                // (was hijacked as a Home-section jump on every page).
                const int dir = (event.ch == 'g') ? -1000000 : 1000000;
                if (dash.section == model::DashboardSection::Sessions)
                    dash.moveSession(dir);
                else if (dash.section == model::DashboardSection::Home)
                    dash.moveHome(dir);
                else
                    dash.moveManifest(dir);
                return true;
            }
            case 's':
            case 'S':
                // Sessions jump. No Settings-only meaning: shader lives on the
                // Field Shader row now, so one key means one thing.
                dash.select(model::DashboardSection::Sessions);
                model_->launchError.clear();
                bumpNotice();
                return true;
            case 'a':
            case 'A': {
                // "All" — leave kind pages / facet filters and show every
                // manifest (not the memorized filtered Manifests view).
                const bool fromKinds =
                    dash.section == model::DashboardSection::Manifests ||
                    dash.section == model::DashboardSection::Tools ||
                    dash.section == model::DashboardSection::Relics ||
                    dash.section == model::DashboardSection::Feeds;
                dash.select(model::DashboardSection::Manifests);
                if (fromKinds) {
                    dash.manifestFilter.clear();
                    dash.tagFilter.clear();
                    dash.searchQuery.clear();
                    dash.searchMode = false;
                    dash.manifestsFilterMemo.clear();
                    dash.manifestsTagMemo.clear();
                }
                dash.refreshManifests();
                model_->launchError.clear();
                bumpNotice();
                return true;
            }
            case 'm':
            case 'M':
                dash.select(model::DashboardSection::Manifests);
                dash.refreshManifests();
                model_->launchError.clear();
                bumpNotice();
                return true;
            case 'w':
            case 'W':
                // Workflows hub page (canvas lives here, not on manifest cards).
                dash.select(model::DashboardSection::Workflows);
                model_->launchError.clear();
                bumpNotice();
                return true;
            case 'l':
            case 'L':
                // Relics hub page (pill key · l for reLic — avoids clobbering R=refresh).
                dash.select(model::DashboardSection::Relics);
                model_->launchError.clear();
                bumpNotice();
                return true;
            case 'f':
            case 'F':
                if (dash.section == model::DashboardSection::Sessions) {
                    forkSelectedSession();
                    return true;
                }
                if (dash.section == model::DashboardSection::Evals) {
                    dash.cycleEvalFilter();
                    dash.flashNotice(dash.evalFilter.empty()
                                         ? "evals filter · all"
                                         : ("evals filter · " + dash.evalFilter));
                    return true;
                }
                if (dash.section == model::DashboardSection::Manifests) {
                    if (event.ch == 'F' && workflowSelectionActive()) {
                        dash.wfCanvasExpanded = !dash.wfCanvasExpanded;
                        dash.wfCanvasFocus = dash.wfCanvasExpanded;
                        dash.flashNotice(dash.wfCanvasExpanded ? "canvas expanded"
                                                              : "canvas docked");
                        return true;
                    }
                    dash.cycleManifestFilter();
                    bumpNotice();
                    return true;
                }
                // Elsewhere: Feeds pill page (f for Feeds; context keys keep
                // Sessions fork / Evals filter / Manifests facet semantics).
                dash.select(model::DashboardSection::Feeds);
                model_->launchError.clear();
                bumpNotice();
                return true;
            case 't':
                // Sessions: fork/subagent tree overlay. Elsewhere: Tools pill.
                if (dash.section == model::DashboardSection::Sessions) {
                    auto info = model::buildSessionTree(model_->activeSessionId);
                    model_->sessionTreeOpen = true;
                    model_->sessionTreeLines = std::move(info.lines);
                    model_->sessionTreeIds = std::move(info.ids);
                    model_->sessionTreeSel = 0;
                    model_->sessionTreeScroll = 0;
                    model_->sessionTreeFlash.clear();
                    return true;
                }
                dash.select(model::DashboardSection::Tools);
                model_->launchError.clear();
                bumpNotice();
                return true;
            case '?':
                // Help card for the current section (calendar pattern), not
                // a Settings jump. Settings stays on the pill (ctrl-j/k + enter).
                model_->helpVisible = !model_->helpVisible;
        if (model_->helpVisible) model_->helpOpenedAtMs = model::DashboardState::nowMs();
                return true;
            case 'b':
            case 'B':  // toggle field on/off (global)
                gfx::toggleFieldEnabled();
                if (dash.section == model::DashboardSection::Settings) dash.settingsFocus = model::settingsFirstFocus();
                persistUiPrefs(*model_);
                return true;
            case 'N':
                // Sessions: rename selected session (TUI naming).
                if (dash.section == model::DashboardSection::Sessions) {
                    if (const auto* sel = dash.selectedSession()) {
                        dash.renameSessionId = sel->id;
                        dash.renameBuffer = sel->title;
                    }
                    return true;
                }
                if (dash.section == model::DashboardSection::Home) createSession();
                return true;
            case 'n':
                if (dash.section == model::DashboardSection::Sessions ||
                    dash.section == model::DashboardSection::Home)
                    createSession();
                return true;

            case 'd':
            case 'D':
                if (dash.section == model::DashboardSection::Sessions) {
                    const auto* sel = dash.selectedSession();
                    const std::string id = sel ? sel->id : std::string();
                    if (!id.empty() && dash.pendingDeleteSessionId == id) {
                        dash.pendingDeleteSessionId.clear();
                        deleteSelectedSession();
                    } else if (!id.empty()) {
                        dash.pendingDeleteSessionId = id;
                        dash.flashNotice("press d again to delete " + id, 1500);
                    }
                    return true;
                }
                if (dash.section == model::DashboardSection::Manifests ||
                    dash.section == model::DashboardSection::Tools ||
                    dash.section == model::DashboardSection::Relics ||
                    dash.section == model::DashboardSection::Feeds) {
                    const auto* sel = dash.selectedManifest();
                    if (!sel) {
                        dash.flashNotice("no manifest selected");
                    } else if (dash.pendingManifestArchivePath == sel->path) {
                        dash.pendingManifestArchivePath.clear();
                        archiveSelectedManifest();
                        return true;
                    } else {
                        dash.pendingManifestArchivePath = sel->path;
                        dash.flashNotice("press d again to archive " + sel->name +
                                         " → .trash (recoverable)", 1800);
                    }
                    return true;
                }
                return true;
            case 'u':
            case 'U':
                // Sessions: toggle sub-agent session visibility (persisted).
                if (dash.section == model::DashboardSection::Sessions) {
                    const std::string keepId = dash.selectedSession() ? dash.selectedSession()->id : std::string();
                    dash.showSubSessions = !dash.showSubSessions;
                    dash.pendingSessionCursorId = keepId;
                    dash.refreshSessions();
                    dash.flashNotice(dash.showSubSessions ? "sub-agent sessions shown" : "sub-agent sessions hidden");
                    persistUiPrefs(*model_);
                }
                return true;
            case '*':
                // Sessions: star/unstar favorite (pinned first; persisted).
                if (dash.section == model::DashboardSection::Sessions) {
                    if (const auto* sel = dash.selectedSession()) {
                        const std::string id = sel->id;
                        auto& favs = dash.favoriteSessionIds;
                        const bool now = favs.count(id) == 0;
                        if (now) favs.insert(id); else favs.erase(id);
                        dash.pendingSessionCursorId = id;
                        dash.refreshSessions();
                        dash.flashNotice(now ? "starred session" : "unstarred session");
                        persistUiPrefs(*model_);
                    }
                }
                return true;
            case 'e':
            case 'E':
                if (dash.section == model::DashboardSection::Sessions) {
                    exportSelectedSession();
                } else if (dash.section == model::DashboardSection::Manifests ||
                           dash.section == model::DashboardSection::Tools ||
                           dash.section == model::DashboardSection::Relics ||
                           dash.section == model::DashboardSection::Feeds) {
                    exportSelectedManifest();
                } else {
                    dash.select(model::DashboardSection::Evals);
                    model_->launchError.clear();
                    bumpNotice();
                }
                return true;
            case 'k':  // alias — lowercase k for quick kill on Sessions
            case 'K':
                if (dash.section == model::DashboardSection::Sessions) killLiveSession();
                return true;
            case 'y':
            case 'Y':
                if (dash.section == model::DashboardSection::Sessions) {
                    if (const auto* sel = dash.selectedSession()) {
                        const std::string id = sel->id;
                        auto copied = chat::copyText(id, "/tmp/leviathan-yank.txt");
                        dash.yankBuffer = id;
                        dash.flashNotice(copied.copied
                                             ? ("yanked session " + id + " → clipboard")
                                             : ("yanked session " + id + " → " + copied.destination));
                    } else {
                        dash.flashNotice("no session selected");
                    }
                    return true;
                }
                if (dash.section == model::DashboardSection::Evals) {
                    if (const auto* sel = dash.selectedEval()) {
                        auto copied = chat::copyText(sel->path, "/tmp/leviathan-yank.txt");
                        dash.yankBuffer = sel->path;
                        dash.flashNotice(copied.copied
                                             ? ("yanked eval path " + sel->relPath)
                                             : ("yanked eval path → " + copied.destination));
                    }
                    return true;
                }
                if (!dash.yankBuffer.empty()) {
                    dash.flashNotice("yank: " + dash.yankBuffer);
                }
                return true;
            case 'r':
                if (dash.section == model::DashboardSection::Evals) {
                    dash.refreshEvals();
                    dash.flashNotice("evals refreshed");
                    return true;
                }
                if (dash.section == model::DashboardSection::Sessions) {
                    if (const auto* sel = dash.selectedSession()) {
                        dash.renameSessionId = sel->id;
                        dash.renameBuffer = sel->title;
                    }
                    return true;
                }
                if (dash.section == model::DashboardSection::Manifests) {
                    resumeLastWorkflow();
                    return true;
                }
                if (dash.section == model::DashboardSection::Home) {
                    const auto wf = model_->workflowRun.snapshot();
                    const bool wfExists = !wf.path.empty() ||
                                          wf.status != model::RunStatus::Idle;
                    if (wfExists && (model_->activeSessionId.empty() || wf.live)) {
                        resumeLastWorkflow();
                        return true;
                    }
                    const auto rec = homeui::recentIdx(dash, model_->activeSessionId);
                    if (!rec.empty()) {
                        int pick = rec[0];
                        if (!model_->activeSessionId.empty()) {
                            for (int idx : rec) {
                                if (dash.sessions[static_cast<size_t>(idx)].id ==
                                    model_->activeSessionId) {
                                    pick = idx;
                                    break;
                                }
                            }
                        }
                        dash.sessionIndex = pick;
                        resumeSelectedSession();
                        return true;
                    }
                    if (wfExists) {
                        resumeLastWorkflow();
                        return true;
                    }
                    dash.flashNotice("no session or workflow to resume");
                    return true;
                }
                break;
            case ',':
                dash.select(model::DashboardSection::Settings);
                model_->launchError.clear();
                bumpNotice();
                return true;
            case 'H':
                if (dash.section == model::DashboardSection::Home) {
                    dash.homeStyle = (dash.homeStyle + 1) % homeui::kHomeStyleN;
                    dash.flashNotice(std::string("layout: ") +
                                     homeui::homeStyleName(static_cast<homeui::HomeStyle>(dash.homeStyle)));
                    persistUiPrefs(*model_);
                    return true;
                }
                break;
            case 'i':
                if (dash.section == model::DashboardSection::Home) {
                    dash.homePrompt = true;
                    dash.focus = model::DashboardFocus::Content;
                    model_->composer.cursor = static_cast<int>(model_->composer.value.size());
                    return true;
                }
                if (dash.section == model::DashboardSection::Sessions) {
                    if (const auto* sel = dash.selectedSession()) {
                        dash.describeSessionId = sel->id;
                        dash.describeBuffer = sel->description;
                    }
                    return true;
                }
                if (dash.section == model::DashboardSection::Manifests ||
                    dash.section == model::DashboardSection::Tools ||
                    dash.section == model::DashboardSection::Relics ||
                    dash.section == model::DashboardSection::Feeds) {
                    dash.manifestImportMode = true;
                    dash.manifestImportBuffer.clear();
                    dash.flashNotice("import path: type a module dir/file, Enter to import, Esc cancel");
                    return true;
                }
                break;
            case 'x':
                if (dash.section == model::DashboardSection::Sessions) {
                    // 'x' shortcut — kill live session, mirroring
                    // Ctrl-X semantics. Doesn't conflict with workflow
                    // cancel because we're on the Sessions page.
                    killLiveSession();
                    return true;
                }
                if (dash.section == model::DashboardSection::Home && model_->running) {
                    if (model_->rootAgent)
                        model_->rootAgent->requestStop(RunStopKind::Operator);
                    else
                        requestRunStop(RunStopKind::Operator);
                    dash.flashNotice("stopping live turn…");
                    return true;
                }
                if (model_->workflowRun.isLive() || model_->workflowRun.isActive()) {
                    model_->pendingStopWorkflow = true;
                    model_->workflowRun.requestCancel();
                    dash.flashNotice("stopping workflow…");
                    return true;
                }
                break;
            case 'X':
                if (dash.section == model::DashboardSection::Sessions) killLiveSession();
                return true;
                break;
            case 'v':
                if (dash.section == model::DashboardSection::Sessions) {
                    dash.showArchivedSessions = !dash.showArchivedSessions;
                    dash.pendingArchiveSessionId.clear();
                    dash.pendingDeleteSessionId.clear();
                    dash.pendingSessionCursorId.clear();
                    dash.refreshSessions(session::SessionManager(), model_->globalSessions);
                    dash.flashNotice(dash.showArchivedSessions
                                         ? "archived sessions view · V restores · v toggles back"
                                         : "active sessions view");
                    bumpNotice();
                    return true;
                }
                return false;
            case 'V':
                if (dash.section == model::DashboardSection::Sessions) {
                    if (dash.showArchivedSessions) {
                        restoreSelectedSession();
                        return true;
                    }
                    if (const auto* sel = dash.selectedSession()) {
                        const std::string id = sel->id;
                        if (dash.pendingArchiveSessionId == id) {
                            dash.pendingArchiveSessionId.clear();
                            archiveSelectedSession();
                        } else {
                            dash.pendingArchiveSessionId = id;
                            dash.flashNotice("press V again to archive " + id +
                                             " (restorable · not deleted)", 1800);
                        }
                    } else {
                        dash.flashNotice("no session selected");
                    }
                    return true;
                }
                return false;
            case 'z':
            case 'Z':
                // Manifests + workflow selection: Z expands canvas (legacy).
                // Elsewhere / Settings: Z toggles zen (pill auto-hide).
                if (dash.section == model::DashboardSection::Manifests &&
                    workflowSelectionActive()) {
                    dash.wfCanvasExpanded = !dash.wfCanvasExpanded;
                    dash.wfCanvasFocus = true;
                    dash.flashNotice(dash.wfCanvasExpanded ? "infinite canvas"
                                                           : "canvas docked");
                    return true;
                }
                model_->zenMode = !model_->zenMode;
                // Turning zen ON must take effect now. Bumping nav activity here
                // marked the chrome "hot" for the whole hide window, so the toggle
                // looked like it did nothing for three seconds.
                if (model_->zenMode) {
                    dash.chromeHiddenNow = true;
                } else {
                    dash.bumpNavActivity();  // zen off: bring the chrome back
                }
                dash.flashNotice(model_->zenMode ? "zen on · pill auto-hides"
                                                 : "zen off · pill always up");
                persistUiPrefs(*model_);
                return true;
            case 'R':
                dash.refreshAll();
                dash.flashNotice("refreshed");
                return true;
            case 'T':
                theme::toggle();
                persistUiPrefs(*model_);
                return true;
            case 'q':
            case 'Q':
                model_->requestRoute(PendingRoute::Quit);
                return true;
        }
    }
    return false;
}


}  // namespace leviathan::ui::scenes
