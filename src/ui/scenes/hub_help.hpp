#pragma once
// What the "?" sheet says on the hub. Read top down it narrows nothing: first
// the highlighted thing, then the page it is on, then what works everywhere.
// Each branch here mirrors one branch of hub_keys.hpp; a key added there
// belongs here in the same change, because nothing else on screen names it.

#include "src/ui/components/help_sheet.hpp"

namespace leviathan::ui::scenes {

inline void MainScene::openHelp() {
    model_->helpVisible = true;
    model_->helpOpenedAtMs = model::DashboardState::nowMs();
    components::helpState() = {};
}

inline components::HelpSheet MainScene::helpSheet() const {
    using S = model::DashboardSection;
    const auto& d = model_->dashboard;
    components::HelpSheet h;

    // ── Typing ── (F1, since ? is a letter here)
    if (d.homePrompt) {
        h.title = "Prompt";
        h.about = "to " + activeName();
        h.key("Enter", "Send", "starts a session and opens the chat").key("Shift+Enter", "New line")
            .key("Esc", "Leave", "the text stays").key("Ctrl-U", "Clear").key("F1", "This sheet");
        return h;
    }
    if (d.searchMode || d.manifestImportMode || !d.renameSessionId.empty() || !d.describeSessionId.empty()) {
        const bool search = d.searchMode, import = d.manifestImportMode, name = !d.renameSessionId.empty();
        h.title = search ? "Search" : import ? "Import a module" : name ? "Session name" : "Session description";
        h.key("Enter", search ? "Keep the filter" : import ? "Copy it in" : "Save",
              import ? "a folder or one file, into your manifests" : "")
            .key("Esc", search ? "Clear and leave" : "Cancel").key("Backspace", "Delete a letter");
        if (!search) h.key("Ctrl-U", "Clear");
        h.key("F1", "This sheet");
        return h;
    }

    // ── Views over the page ──
    if (model_->sessionTreeOpen) {
        h.title = "Session tree";
        h.about = "forks and sub-agents";
        h.key("j / k", "Move").key("g / G", "First, last").key("Enter", "Open the session")
            .key("y", "Copy its id").key("r", "Read again").key("Esc / q / t", "Close");
        return h;
    }
    if (model_->gitGraphOpen || model_->manifestDebugOpen) {
        h.title = model_->gitGraphOpen ? "Git" : "Manifest check";
        h.about = model_->gitGraphOpen ? "nothing here changes the repository" : "what the loader made of this file";
        h.key("j / k", "Scroll").key("PgUp / PgDn", "Scroll a page").key("g / G", "Top, end")
            .key("y", "Copy it all").key("r", "Read again")
            .key(model_->gitGraphOpen ? "Esc / q / Ctrl-G" : "Esc / q / I", "Close");
        return h;
    }

    // ── The highlighted thing ──
    const std::string taken = takenKeys(d.section);
    auto module = [&](const catalog::ManifestEntry& m) {
        h.title = m.name;
        h.about = m.kind;
        h.group("");
        if (m.kind == "agent" && m.launchable) h.key("Enter", "Start a chat with it");
        else if (m.kind == "agent") h.key("Enter", "Why it cannot start");
        else h.key("Enter", "Open its page");
        if (d.section == S::Workflows) h.key("r", "Run it here");
        if (d.section == S::Relics) h.key("p", "Check its health now");
        h.key("E", "Edit the file", "in your editor; saving is enough").key("I", "Check the file", "parsing, ownership, git");
        if (d.section != S::Workflows)
            h.key("e", "Copy out", "to ./exported-manifests/").key("d d", "Archive", "moves it to .trash");
    };
    switch (d.section) {
        case S::Home: {
            const int c = d.homeCursor, n = model::DashboardState::kHomeActionN;
            const auto recent = homeui::recentIdx(d, model_->activeSessionId);
            h.title = "Home";
            if (c >= n && c - n < static_cast<int>(recent.size())) {
                const auto& s = d.sessions[static_cast<size_t>(recent[static_cast<size_t>(c - n)])];
                h.title = s.title.empty() ? s.id : s.title;
                h.about = "session";
                h.key("Enter", "Open it");
            } else if (c >= 0 && c < n) {
                h.title = homeui::kHomeActions[c];
                h.key("Enter", homeui::kHomeActions[c]);
            }
            h.group("Home").key("i", "Write a prompt").key("j / k", "Move").key("g / G", "First, last")
                .key("n", "New session").key("r", "Resume", "the latest session or workflow");
            if (model_->running || model_->workflowRun.isLive()) h.key("x", "Stop", "what is running");
            h.key("/", "Search sessions").key("H", "Layout", "Bridge, Tape, Quiet");
            break;
        }
        case S::Sessions: {
            const auto* s = d.selectedSession();
            h.title = s ? (s->title.empty() ? s->id : s->title) : "Sessions";
            h.about = s ? "session" : "";
            if (s) {
                h.key("Enter", "Open it");
                h.key("r / N", "Rename").key("i", "Describe").key("f", "Fork", "a copy to take elsewhere")
                    .key("*", d.favoriteSessionIds.count(s->id) ? "Unstar" : "Star", "starred sessions stay on top")
                    .key("y", "Copy its id").key("e", "Export").key("t", "Family tree", "forks and sub-agents");
                if (d.showArchivedSessions) h.key("V", "Restore");
                else h.key("V V", "Archive", "can be restored");
                h.key("d d", "Delete", "for good; not while its turn runs");
                if (isBusy(model_->liveState(s->id))) h.key("x / X / K", "Stop the turn", "the session stays");
            }
            h.group("Sessions").key("j / k", "Move").key("g / G", "First, last").key("/", "Search")
                .key("n", "New session")
                .key("u", d.showSubSessions ? "Hide sub-agents" : "Show sub-agents")
                .key("v", d.showArchivedSessions ? "Back to active" : "Show the archive");
            break;
        }
        case S::Settings:
            settingsKeys(h);
            break;
        case S::Evals:
            h.title = "Evals";
            if (const auto* e = d.selectedEval()) { h.title = e->relPath; h.about = e->kind; }
            h.key("Enter", "Load it again").key("y", "Copy its path").key("PgUp / PgDn", "Scroll the preview")
                .key("Home / End", "Top, end");
            h.group("Evals").key("j / k", "Move").key("f", "Filter by kind").key("r", "Scan again");
            break;
        default: {
            const bool all = d.section == S::Manifests;
            const auto* m = d.selectedManifest();
            h.title = model::sectionDisplayName(d.section);
            if (m) module(*m);
            if (all && workflowSelectionActive()) {
                h.group("Canvas").key("Tab", "List, canvas").key("h j k l", "Move around", "once it has focus")
                    .key("[ / ]", "Previous, next step").key(".", "Centre").key("z", "Full size");
            }
            h.group(model::sectionDisplayName(d.section)).key("j / k", "Move").key("g / G", "First, last");
            if (all) h.key("/", "Search").key("0-9", "Show one kind").key("f", "Next kind").key("r", "Resume", "the last workflow");
            if (d.section != S::Workflows)
                h.key("v", d.manifestTree ? "Flat list" : "Ownership tree").key("i", "Import a module");
            else if (model_->workflowRun.isLive())
                h.key("x / Esc", "Stop the run");
            if (!d.searchQuery.empty() || !d.tagFilter.empty() || !d.manifestFilter.empty()) h.key("Esc", "Clear the filter");
            break;
        }
    }

    helpOpenSessions(h);
    h.group("Go to");
    for (const auto& it : dockItems())
        if (taken.find(it.key[0]) == std::string::npos) h.key(it.key, it.label);
    h.key("c", "Chat").key("Ctrl-J / K", "Previous, next page");
    h.group("Anywhere").key("Ctrl-P", "Commands", "or Space twice").key("Ctrl-G", "Git");
    if (d.section != S::Settings) h.key("R", "Read everything again");
    h.key("T", "Theme").key("b", "Background on, off");
    h.key("z", model_->zenMode ? "Show the bars" : "Hide the bars").key("q", "Quit");
    return h;
}

// The keys of the row under the cursor, by what it holds.
inline void MainScene::settingsKeys(components::HelpSheet& h) const {
    using settings::Kind;
    if (uiPrefShadow().settingsClassic) {
        h.title = "Settings";
        h.key("j / k", "Move").key("h / l", "Change the value", "or step into a section")
            .key("[ / ]", "Change it faster").key("Enter", "Switch, pick or type").key("r", "Back to default")
            .key("u", "Back to saved").key("/", "Search").key("Tab", "Sections, rows").key("H", "Back to sections");
        return;
    }
    const auto& p = model_->settingsPage;
    const auto* it = p.selected();
    if (p.mode() == settings::Mode::Pick && it) {
        h.title = it->label;
        h.key("j / k", "Try the next one", "it applies as you move").key("Enter", "Keep it").key("Esc", "Back to what it was");
        return;
    }
    if (p.mode() == settings::Mode::Edit && it) {
        h.title = it->label;
        h.key("Enter", "Keep it").key("Esc", "Leave it as it was").key("Left / Right", "Move in the text").key("Home / End", "Start, end");
        return;
    }
    if (p.mode() == settings::Mode::Search) {
        h.title = "Search the settings";
        h.key("Enter", "Go to what it found").key("Esc", "Clear it");
        return;
    }
    if (p.onSections()) {
        h.title = p.section();
        h.key("j / k", "Next, previous section").key("l / Enter", "Go into it").key("g / G", "First, last");
    } else if (it) {
        h.title = it->label;
        h.about = it->section;
        if (!it->is_enabled()) h.about += ", not in use right now";
        else if (it->kind == Kind::Bool) h.key("Enter", "Switch it").key("h / l", "Off, on");
        else if (it->kind == Kind::Enum)
            h.key("h / l", "Previous, next value").key("[ / ]", "First, last value")
                .key("Enter", it->options.size() > 3 ? "Pick from a list" : "Next value");
        else if (it->kind == Kind::Float) h.key("h / l", "Less, more").key("[ / ]", "Much less, much more").key("Enter", "Type a number");
        else if (it->kind == Kind::Path) h.key("Enter", "Type it");
        else if (it->kind == Kind::Action) h.key("Enter", it->action_label, it->confirm_action ? "press twice" : "");
        if (settings::Page::hasDefault(*it)) h.key("r", "As on a fresh install");
        if (it->kind != Kind::Info && it->kind != Kind::Action) h.key("u", "As it was when leviathan started");
    }
    h.group("Settings");
    if (!p.onSections()) h.key("j / k", "Move").key("g / G", "First, last").key("H", "Back to the sections");
    h.key("Tab", p.onSections() ? "To the rows" : "To the sections").key("/", "Search everything");
    if (!p.query().empty()) h.key("Esc", "Leave the search");
}

}  // namespace leviathan::ui::scenes
