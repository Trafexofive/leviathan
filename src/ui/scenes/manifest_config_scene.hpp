#pragma once
// Manifest config page — structured editor for one agent.yml.
//
// Fields are the loader's real knobs (engine/runtime/compaction/trim/
// context). Edits are in-memory until `s` (preview diff) + Enter (write):
// targeted line edits preserve comments/order, backup .bak-<ts> is kept,
// write is tmp+rename, and the result is validated by re-loading the temp
// file through ManifestLoader before it lands.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "base_scene.hpp"
#include "src/manifest/manifest_loader.hpp"
#include "src/manifest/mini_yaml.hpp"
#include "src/ui/chat/chat_view.hpp"
#include "src/ui/components/cmd_palette.hpp"
#include "src/ui/model/ui_prefs.hpp"

namespace leviathan::ui::scenes {

class ManifestConfigScene final : public BaseScene {
   public:
    using BaseScene::BaseScene;
    std::string name() const override { return "ManifestConfig"; }

    void on_enter() override {
        BaseScene::on_enter();
        model_->composer.focused = false;
        model_->timelineFocus = false;
        model_->helpVisible = false;
        preview_ = false;
        editing_ = false;
        sel_ = 0;
        loadFields();
        model_->status = "ready";
        model_->dashboard.notice = "manifest config · " + displayName();
    }

    bool on_key(const inkcell::KeyEvent& event) override {
        using inkcell::KeyCode;
        if (jumpKey(event)) return true;
        if (helpFirst(event)) return true;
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

        if (preview_) {
            if (event.code == KeyCode::Escape) {
                preview_ = false;
                return true;
            }
            if (event.code == KeyCode::Enter) {
                saveNow();
                preview_ = false;
                return true;
            }
            return true;  // swallow while previewing
        }

        if (editing_) {
            if (event.code == KeyCode::Escape) {
                editing_ = false;
                model_->composer.focused = false;
                return true;
            }
            if (event.code == KeyCode::Enter) {
                commitEdit();
                return true;
            }
            return model_->composer.handle_key(event);
        }

        if (event.code == KeyCode::Escape || event.code == KeyCode::Backspace ||
            (event.code == KeyCode::Character &&
             (event.ch == 'm' || event.ch == 'M'))) {
            model_->dashboard.select(model::DashboardSection::Manifests);
            model_->requestRoute(PendingRoute::Main);
            return true;
        }
        if (event.code == KeyCode::Character &&
            (event.ch == 'j' || event.ch == 'J') && !event.ctrl()) {
            if (!fields_.empty()) sel_ = std::min(sel_ + 1, static_cast<int>(fields_.size()) - 1);
            return true;
        }
        if (event.code == KeyCode::Character &&
            (event.ch == 'k' || event.ch == 'K') && !event.ctrl()) {
            sel_ = std::max(0, sel_ - 1);
            return true;
        }
        if (event.code == KeyCode::Home) { sel_ = 0; return true; }
        if (event.code == KeyCode::End) {
            if (!fields_.empty()) sel_ = static_cast<int>(fields_.size()) - 1;
            return true;
        }
        if (event.code == KeyCode::Character && event.ch == ' ' && !event.ctrl()) {
            cycleSelected();
            return true;
        }
        if (event.code == KeyCode::Enter ||
            (event.code == KeyCode::Character && (event.ch == 'e' || event.ch == 'E'))) {
            beginEdit();
            return true;
        }
        if (event.code == KeyCode::Character && event.ch == 's' && !event.ctrl()) {
            if (dirtyCount() == 0) {
                model_->dashboard.flashNotice("manifest config · no changes");
                return true;
            }
            preview_ = true;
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
        theme::stage(surface);
        theme::Glass glass(surface, surface.bounds());

        // App bar (matches ToolScene chrome).
        auto barBg = theme::panel_2();
        surface.fill({p.x, p.y, p.w, 2}, " ", barBg);
        auto onBar = [barBg](inkcell::Style st) { return st.with_bg(barBg.bg); };
        surface.text({p.x, p.y}, "LEVIATHAN", onBar(theme::cyan()));
        std::string sec = "  ·  CONFIG  ·  " + displayName();
        surface.text({p.x + 9, p.y},
                     inkcell::text::truncate(sec, std::max(1, p.w - 9)),
                     onBar(theme::italic_accent()));
        std::string sub = preview_ ? "save preview"
                          : editing_ ? "editing"
                          : model_->dashboard.notice;
        surface.text({p.x, p.y + 1}, inkcell::text::truncate(sub, p.w), onBar(theme::dim()));

        int y = p.y + 3;
        if (!path_.empty() && y < p.bottom()) {
            surface.text({p.x, y++},
                         inkcell::text::truncate(path_, p.w), theme::footer_dim());
        }
        if (y < p.bottom()) ++y;

        const int labelW = 34;
        for (int i = 0; i < static_cast<int>(fields_.size()) && y < p.bottom() - 3; ++i) {
            const auto& f = fields_[static_cast<size_t>(i)];
            const bool sel = (i == sel_);
            const bool dirty = f.value != f.original;
            auto rowBg = sel ? theme::panel_3() : theme::panel_bg();
            surface.fill({p.x, y, p.w, 1}, " ", rowBg);
            if (sel) surface.text({p.x, y}, "▌", theme::cyan().with_bg(rowBg.bg));
            if (f.group && sel) {
                surface.text({p.x + 2, y}, inkcell::text::truncate(f.label, p.w - 4),
                             theme::violet_soft().with_bg(rowBg.bg));
            } else if (!f.group) {
                std::string lab = (sel ? "› " : "  ") + f.label;
                surface.text({p.x + 2, y}, inkcell::text::truncate(lab, labelW),
                             (sel ? theme::bright() : theme::dim()).with_bg(rowBg.bg));
                std::string val = editing_ && sel ? model_->composer.value : f.value;
                if (val.empty()) val = "(unset)";
                auto vst = (sel ? theme::bright() : theme::text()).with_bg(rowBg.bg);
                if (dirty) vst.bold = true;
                surface.text({p.x + 2 + labelW, y},
                             inkcell::text::truncate(val, std::max(1, p.w - labelW - 4)), vst);
                if (dirty)
                    surface.text({p.x + p.w - 2, y}, "*", theme::amber().with_bg(rowBg.bg));
            }
            ++y;
        }

        // Selected field description + preview panel ride the bottom rows.
        int footY = p.bottom() - 2;
        if (preview_) {
            footY = std::max(p.y + 3, p.bottom() - 2 - static_cast<int>(previewLines().size()));
            surface.fill({p.x, footY, p.w, p.bottom() - footY}, " ", theme::panel_2());
            int py = footY;
            surface.text({p.x + 1, py++},
                         inkcell::text::truncate("What saving writes", p.w - 2),
                         theme::amber().with_bg(theme::panel_2().bg));
            for (const auto& l : previewLines()) {
                if (py >= p.bottom()) break;
                surface.text({p.x + 1, py++},
                             inkcell::text::truncate(l, p.w - 2),
                             theme::text().with_bg(theme::panel_2().bg));
            }
        } else if (sel_ >= 0 && sel_ < static_cast<int>(fields_.size()) && !fields_[static_cast<size_t>(sel_)].desc.empty()) {
            surface.text({p.x, footY},
                         inkcell::text::truncate(fields_[static_cast<size_t>(sel_)].desc, p.w),
                         theme::italic_dim());
        }
        (void)footY;

        if (model_->cmdPalette.open || model_->cmdPalette.closing) {
            glass.finish();
            components::drawCmdPalette(surface, surface.bounds(), model_->cmdPalette);
        }
        if (model_->helpVisible) {
            glass.finish();
            chat::drawHelpOverlay(surface, p,
                components::HelpSheet{"Agent settings", "", {}}
                    .key("j / k", "Move").key("Home / End", "First, last").key("Enter / e", "Change it")
                    .key("Space", "Switch").key("s", "Save").key("Ctrl-J / K", "Previous, next page")
                    .key("Ctrl-P", "Commands").key("Esc / m", "Back"),
                model::helpOpenElapsed(model_->helpOpenedAtMs));
        }
    }

   private:
    enum class FieldKind { Text, Int, Number, Bool, Enum };
    struct Field {
        std::string label;
        std::vector<std::string> chain;  // parent keys, last = leaf key
        FieldKind kind = FieldKind::Text;
        std::vector<std::string> options;  // Enum
        std::string value;
        std::string original;
        std::string desc;
        bool group = false;
    };

    std::string path_;
    std::vector<Field> fields_;
    int sel_ = 0;
    bool editing_ = false;
    bool preview_ = false;

    std::string displayName() const {
        if (name_.empty()) return "agent";
        return name_;
    }
    std::string name_;

    int dirtyCount() const {
        int n = 0;
        for (const auto& f : fields_)
            if (!f.group && f.value != f.original) ++n;
        return n;
    }

    std::vector<std::string> previewLines() const {
        std::vector<std::string> out;
        for (const auto& f : fields_) {
            if (f.group || f.value == f.original) continue;
            std::string key;
            for (auto& c : f.chain) key += (key.empty() ? "" : ".") + c;
            out.push_back(key + ": \"" + f.original + "\" → \"" + f.value + "\"");
        }
        return out;
    }

    static std::string getChain(const ManifestYaml::Node& root,
                                const std::vector<std::string>& chain) {
        const ManifestYaml::Node* cur = &root;
        for (size_t i = 0; i + 1 < chain.size(); ++i) {
            cur = ManifestYaml::find(*cur, chain[i].c_str());
            if (!cur) return {};
        }
        return ManifestYaml::get(*cur, chain.back().c_str());
    }

    void addGroup(const std::string& label) {
        Field f;
        f.label = label;
        f.group = true;
        fields_.push_back(std::move(f));
    }
    void addField(const std::string& label, std::vector<std::string> chain,
                  FieldKind kind, const ManifestYaml::Node& root,
                  const std::string& desc = {},
                  std::vector<std::string> options = {}) {
        Field f;
        f.label = label;
        f.chain = std::move(chain);
        f.kind = kind;
        f.options = std::move(options);
        f.desc = desc;
        f.value = getChain(root, f.chain);
        f.original = f.value;
        fields_.push_back(std::move(f));
    }

    void loadFields() {
        fields_.clear();
        path_ = model_->activeManifestConfigPath;
        name_.clear();
        if (path_.empty()) return;
        std::ifstream in(path_);
        if (!in) return;
        std::ostringstream ss;
        ss << in.rdbuf();
        auto root = ManifestYaml::parse(ss.str());
        name_ = ManifestYaml::get(root, "name");

        addGroup("ENGINE · cognitive_engine.primary");
        addField("Provider", {"cognitive_engine", "primary", "provider"}, FieldKind::Text, root,
                 "LLM provider id (opencode-go, deepseek, openrouter, …)");
        addField("Model", {"cognitive_engine", "primary", "model"}, FieldKind::Text, root);
        addField("Temperature", {"cognitive_engine", "primary", "parameters", "temperature"},
                 FieldKind::Number, root, "Sampling temperature (0..2)");
        addField("Max tokens", {"cognitive_engine", "primary", "parameters", "max_tokens"},
                 FieldKind::Int, root);
        addField("Thinking level", {"cognitive_engine", "primary", "thinking_level"},
                 FieldKind::Enum, root, "minimal|low|medium|high (empty = provider default)",
                 {"", "minimal", "low", "medium", "high"});
        addField("Fallback provider", {"cognitive_engine", "fallback", "provider"},
                 FieldKind::Text, root, "Fallback provider id");
        addField("Fallback model", {"cognitive_engine", "fallback", "model"},
                 FieldKind::Text, root, "Fallback model id");

        addGroup("RUNTIME");
        addField("Max iterations", {"runtime", "max_iterations"}, FieldKind::Int, root);
        addField("Max cost USD", {"runtime", "max_cost_usd"}, FieldKind::Number, root,
                 "Money cap in USD (0/empty = unlimited)");
        addField("Action timeout (sec)", {"runtime", "action_timeout_sec"}, FieldKind::Int, root,
                 "Per-action wall clock ceiling for delegated calls");
        addField("Completion policy", {"runtime", "completion_policy"}, FieldKind::Enum, root,
                 "Bare-text recovery: recover | promote | strict",
                 {"", "recover", "promote", "strict"});
        addField("Mode", {"runtime", "mode"}, FieldKind::Enum, root, "",
                 {"", "normal", "autonomous"});

        addGroup("COMPACTION · runtime.compaction");
        addField("Enabled", {"runtime", "compaction", "enabled"}, FieldKind::Bool, root);
        addField("Profile", {"runtime", "compaction", "profile"}, FieldKind::Enum, root, "",
                 {"", "none", "light", "balanced", "aggressive", "archive_first"});
        addField("Trigger tokens", {"runtime", "compaction", "trigger", "context_tokens"},
                 FieldKind::Text, root, "e.g. 190k or 60000");
        addField("Cooldown min turns", {"runtime", "compaction", "cooldown", "min_turns"},
                 FieldKind::Int, root);
        addField("Cooldown min seconds", {"runtime", "compaction", "cooldown", "min_seconds"},
                 FieldKind::Int, root);

        addGroup("TRIM · runtime.trim");
        addField("Enabled", {"runtime", "trim", "enabled"}, FieldKind::Bool, root);
        addField("Tail cap", {"runtime", "trim", "tail", "cap"}, FieldKind::Int, root);
        addField("Tail every turns", {"runtime", "trim", "tail", "every_turns"}, FieldKind::Int, root);
        addField("Trigger tokens", {"runtime", "trim", "trigger", "context_tokens"},
                 FieldKind::Text, root, "e.g. 72k or 72000");
        addField("Trigger pct", {"runtime", "trim", "trigger", "context_pct"},
                 FieldKind::Number, root, "0..1 fraction of model window");

        addGroup("CONTEXT · prompt paths (relative to manifest dir)");
        addField("Harness", {"context", "harness"}, FieldKind::Text, root);
        addField("System", {"context", "system"}, FieldKind::Text, root);
        addField("Persona", {"context", "persona"}, FieldKind::Text, root);
        addField("User", {"context", "user"}, FieldKind::Text, root);
    }

    void beginEdit() {
        if (fields_.empty() || sel_ < 0 || sel_ >= static_cast<int>(fields_.size())) return;
        Field& f = fields_[static_cast<size_t>(sel_)];
        if (f.group) return;
        if (f.kind == FieldKind::Bool || f.kind == FieldKind::Enum) {
            cycleSelected();
            return;
        }
        editing_ = true;
        model_->composer.value = f.value;
        model_->composer.cursor = static_cast<int>(f.value.size());
        model_->composer.focused = true;
    }

    void cycleSelected() {
        if (fields_.empty() || sel_ < 0 || sel_ >= static_cast<int>(fields_.size())) return;
        Field& f = fields_[static_cast<size_t>(sel_)];
        if (f.group) return;
        if (f.kind == FieldKind::Bool) {
            f.value = (f.value == "true") ? "false" : "true";
            return;
        }
        if (f.kind == FieldKind::Enum && !f.options.empty()) {
            int idx = 0;
            for (int i = 0; i < static_cast<int>(f.options.size()); ++i)
                if (f.options[static_cast<size_t>(i)] == f.value) idx = i;
            f.value = f.options[static_cast<size_t>((idx + 1) % static_cast<int>(f.options.size()))];
        }
    }

    bool validValue(const Field& f, std::string& err) const {
        if (f.kind == FieldKind::Int && !f.value.empty()) {
            try {
                std::stoi(f.value);
            } catch (...) {
                err = f.label + ": not an integer: \"" + f.value + "\"";
                return false;
            }
        }
        if (f.kind == FieldKind::Number && !f.value.empty()) {
            try {
                double d = std::stod(f.value);
                const std::string key = f.chain.empty() ? std::string() : f.chain.back();
                if (d < 0) {
                    err = f.label + ": must be >= 0";
                    return false;
                }
                if (key == "temperature" && d > 2.0) {
                    err = f.label + ": temperature out of range 0..2";
                    return false;
                }
                if ((key == "context_pct" || key == "trigger_context_pct") && d > 1.0) {
                    err = f.label + ": fraction out of range 0..1";
                    return false;
                }
            } catch (...) {
                err = f.label + ": not a number: \"" + f.value + "\"";
                return false;
            }
        }
        if (f.kind == FieldKind::Bool && !f.value.empty() && f.value != "true" && f.value != "false") {
            err = f.label + ": expected true/false";
            return false;
        }
        if (f.kind == FieldKind::Enum) {
            for (const auto& o : f.options)
                if (o == f.value) return true;
            err = f.label + ": invalid value \"" + f.value + "\"";
            return false;
        }
        return true;
    }

    void commitEdit() {
        editing_ = false;
        model_->composer.focused = false;
        if (fields_.empty() || sel_ < 0 || sel_ >= static_cast<int>(fields_.size())) return;
        Field& f = fields_[static_cast<size_t>(sel_)];
        std::string nv = model_->composer.value;
        std::string old = f.value;
        f.value = nv;
        std::string err;
        if (!validValue(f, err)) {
            f.value = old;  // revert on invalid; stay in page with the reason
            model_->dashboard.flashNotice("manifest config · " + err);
        }
        model_->composer.value.clear();
        model_->composer.cursor = 0;
    }

    // ── Targeted YAML scalar write-back ──────────────────────────────
    // Line-based: finds `key:` under the exact parent chain (by indent
    // stack) and rewrites only its value; everything else (comments,
    // order, unrelated keys) is preserved byte-for-byte.
    static int lineIndent(const std::string& l) {
        int n = 0;
        while (n < static_cast<int>(l.size()) && l[static_cast<size_t>(n)] == ' ') ++n;
        return n;
    }
    static bool parseKeyLine(const std::string& l, int& indent, std::string& key) {
        indent = lineIndent(l);
        size_t i = static_cast<size_t>(indent);
        if (i >= l.size() || l[i] == '#' || l[i] == '-') return false;
        size_t colon = l.find(':', i);
        if (colon == std::string::npos) return false;
        key = l.substr(i, colon - i);
        for (char& c : key)
            if (c == ' ') return false;
        return !key.empty();
    }
    static std::string formatYamlValue(const std::string& v) {
        if (v.empty()) return {};
        bool needsQuote = false;
        if (v.front() == ' ' || v.back() == ' ') needsQuote = true;
        for (char c : v) {
            if (c == ':' || c == '#' || c == '\n') needsQuote = true;
            if (static_cast<unsigned char>(c) < 0x20) needsQuote = true;
        }
        if (!needsQuote) return v;
        std::string out = "'";
        for (char c : v) {
            if (c == '\'') out += "''";
            else out += c;
        }
        return out + "'";
    }

    // Set `key` under `chain` (parents + leaf). Returns false only on
    // structural failure to locate/insert (caller treats as fatal).
    static bool yamlSetScalar(std::vector<std::string>& lines,
                              const std::vector<std::string>& chain,
                              const std::string& value) {
        if (chain.empty()) return false;
        const std::string& leaf = chain.back();
        int unit = 2;
        for (const auto& l : lines) {
            int ind = 0;
            std::string k;
            if (parseKeyLine(l, ind, k) && ind > 0) { unit = ind; break; }
        }
        std::vector<std::pair<int, std::string>> stack;
        int parentLine = -1;
        int parentIndent = -1;
        for (int li = 0; li < static_cast<int>(lines.size()); ++li) {
            const std::string& l = lines[static_cast<size_t>(li)];
            int ind = 0;
            std::string key;
            if (!parseKeyLine(l, ind, key)) continue;
            while (!stack.empty() && stack.back().first >= ind) stack.pop_back();
            std::vector<std::string> cur;
            for (auto& kv : stack) cur.push_back(kv.second);
            cur.push_back(key);
            if (cur == chain) {
                std::string nv = formatYamlValue(value);
                std::string comment;
                auto hash = l.find(" #", l.find(':'));
                if (hash != std::string::npos) comment = l.substr(hash);
                lines[static_cast<size_t>(li)] =
                    std::string(static_cast<size_t>(ind), ' ') + key + ":" +
                    (nv.empty() ? std::string() : " " + nv) + comment;
                return true;
            }
            // Track parent block extent for insertion.
            std::vector<std::string> parentChain(chain.begin(), chain.end() - 1);
            if (cur == parentChain) {
                parentLine = li;
                parentIndent = ind;
            }
            stack.push_back({ind, key});
        }
        if (parentLine < 0) return false;  // parent chain absent: refuse to invent structure silently
        int insertAt = static_cast<int>(lines.size());
        for (int li = parentLine + 1; li < static_cast<int>(lines.size()); ++li) {
            const std::string& l = lines[static_cast<size_t>(li)];
            if (l.find_first_not_of(' ') == std::string::npos) continue;
            if (lineIndent(l) <= parentIndent) { insertAt = li; break; }
            insertAt = li + 1;
        }
        std::string nl = std::string(static_cast<size_t>(parentIndent + unit), ' ') + leaf + ":";
        std::string nv = formatYamlValue(value);
        if (!nv.empty()) nl += " " + nv;
        lines.insert(lines.begin() + insertAt, nl);
        return true;
    }

    void saveNow() {
        // Validate all dirty fields first.
        for (const auto& f : fields_) {
            if (f.group || f.value == f.original) continue;
            std::string err;
            if (!validValue(f, err)) {
                model_->dashboard.flashNotice("manifest config · " + err);
                return;
            }
        }
        std::ifstream in(path_);
        if (!in) {
            model_->dashboard.flashNotice("manifest config · cannot read file");
            return;
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        std::string original = ss.str();
        std::vector<std::string> lines;
        {
            std::istringstream is(original);
            std::string l;
            while (std::getline(is, l)) lines.push_back(l);
        }
        for (const auto& f : fields_) {
            if (f.group || f.value == f.original) continue;
            if (!yamlSetScalar(lines, f.chain, f.value)) {
                std::string key;
                for (auto& c : f.chain) key += (key.empty() ? "" : ".") + c;
                model_->dashboard.flashNotice("manifest config · structure missing for " + key);
                return;
            }
        }
        std::string updated;
        for (auto& l : lines) updated += l + "\n";
        // Validate the new content by loading it from a temp sibling first.
        const std::string tmpPath = path_ + ".tmp-leviathan";
        {
            std::ofstream out(tmpPath, std::ios::trunc);
            if (!out) {
                model_->dashboard.flashNotice("manifest config · cannot write temp");
                return;
            }
            out << updated;
        }
        bool ok = true;
        std::string why;
        try {
            auto cfg = ManifestLoader::loadAgentConfig(tmpPath);
            if (cfg.name.empty()) { ok = false; why = "empty agent name after edit"; }
        } catch (const std::exception& e) {
            ok = false;
            why = e.what();
        }
        if (!ok) {
            std::error_code ec;
            std::filesystem::remove(tmpPath, ec);
            model_->dashboard.flashNotice("manifest config · invalid, not saved: " + why);
            return;
        }
        // Backup + atomic rename.
        auto stamp = std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count();
        std::error_code ec;
        std::filesystem::copy_file(path_, path_ + ".bak-" + std::to_string(stamp),
                                   std::filesystem::copy_options::overwrite_existing, ec);
        std::filesystem::rename(tmpPath, path_, ec);
        if (ec) {
            model_->dashboard.flashNotice("manifest config · rename failed: " + ec.message());
            return;
        }
        for (auto& f : fields_) f.original = f.value;
        model_->dashboard.flashNotice("manifest config · saved (backup kept)");
    }

