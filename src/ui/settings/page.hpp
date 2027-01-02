#pragma once
// Settings: what is on the page and what the keys do to it. Drawing is view.hpp.
//
// The rows are declared once, in model/settings_page_model.hpp, through the
// same builder calls as inkcell's SettingsPage, so that page stays available
// (Settings, This page, Layout) without a second list to keep true. Every
// change is applied and saved as it is made; there is no Save step here.

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "inkcell/input/key.hpp"
#include "inkcell/text.hpp"
#include "inkcell/widgets/composite/settings_page.hpp"
#include "src/ui/theme/motion.hpp"

namespace leviathan::ui::settings {

using Item = inkcell::widgets::SettingItem;
using Kind = inkcell::widgets::SettingKind;
using Value = inkcell::YamlValue;

// Where a row lives on this page: section, then a heading inside it. Rows that
// are missing here keep the section they were declared with.
struct Place {
    const char* section;
    const char* group;
};
inline const std::vector<std::pair<std::string, Place>>& places() {
    static const std::vector<std::pair<std::string, Place>> k = {
        {"look.theme", {"Look", ""}},
        {"look.home", {"Look", "Home"}},
        {"look.home_logo", {"Look", "Home"}},
        {"session.start_page", {"Look", "Home"}},
        {"look.idle", {"Look", "Home"}},
        {"look.home_repo", {"Look", "In large windows"}},
        {"look.home_machine", {"Look", "In large windows"}},
        {"look.home_days", {"Look", "In large windows"}},
        {"look.home_agents", {"Look", "In large windows"}},
        {"look.dock_style", {"Look", "Bars"}},
        {"look.nav_pill", {"Look", "Bars"}},
        {"look.header", {"Look", "Bars"}},
        {"look.zen", {"Look", "Bars"}},
        {"look.pill_hide", {"Look", "Bars"}},
        {"look.hub_field", {"Background", ""}},
        {"look.shader", {"Background", ""}},
        {"look.see_through", {"Background", ""}},
        {"chat.field_bg", {"Background", ""}},
        {"look.field_intensity", {"Background", "Picture"}},
        {"look.field_resolution", {"Background", "Picture"}},
        {"look.field_motion", {"Background", "Movement"}},
        {"look.field_speed", {"Background", "Movement"}},
        {"look.field_interval", {"Background", "Movement"}},
        {"motion.level", {"Motion", ""}},
        {"fx.ripples", {"Motion", "Effects"}},
        {"fx.fresh_text", {"Motion", "Effects"}},
        {"fx.decoding", {"Motion", "Effects"}},
        {"fx.gliding_bar", {"Motion", "Effects"}},
        {"fx.smooth_scroll", {"Motion", "Effects"}},
        {"fx.fading_pages", {"Motion", "Effects"}},
        {"look.route_anim", {"Motion", "Parts"}},
        {"overlay.anim", {"Motion", "Parts"}},
        {"palette.animate", {"Motion", "Parts"}},
        {"chat.body_view", {"Chat", ""}},
        {"chat.live_follow", {"Chat", ""}},
        {"chat.thoughts", {"Chat", "Blocks"}},
        {"chat.block_colours", {"Chat", "Blocks"}},
        {"chat.fold_turns", {"Chat", "Blocks"}},
        {"chat.short_cards", {"Chat", "Blocks"}},
        {"chat.action_body", {"Chat", "Blocks"}},
        {"chat.result_body", {"Chat", "Blocks"}},
        {"chat.markdown", {"Chat", "Blocks"}},
        {"chat.raw_stream", {"Chat", "Blocks"}},
        {"chat.streaming_mode", {"Chat", "Blocks"}},
        {"chat.footer_style", {"Chat", "Footer"}},
        {"chat.footer_details", {"Chat", "Footer"}},
        {"chat.footer_others", {"Chat", "Footer"}},
        {"chat.footer_pane", {"Chat", "Footer"}},
        {"chat.footer_density", {"Chat", "Footer"}},
        {"chat.pad_x", {"Chat", "Spacing"}},
        {"chat.pad_y", {"Chat", "Spacing"}},
        {"chat.prompt_history_scope", {"Chat", "Prompt"}},
        {"cards.click", {"Cards", ""}},
        {"cards.command", {"Cards", "Enter On"}},
        {"cards.failed", {"Cards", "Enter On"}},
        {"cards.read", {"Cards", "Enter On"}},
        {"cards.edit", {"Cards", "Enter On"}},
        {"cards.search", {"Cards", "Enter On"}},
        {"cards.listing", {"Cards", "Enter On"}},
        {"cards.web", {"Cards", "Enter On"}},
        {"cards.artifact", {"Cards", "Enter On"}},
        {"cards.job", {"Cards", "Enter On"}},
        {"cards.question", {"Cards", "Enter On"}},
        {"cards.agent", {"Cards", "Enter On"}},
        {"cards.module", {"Cards", "Enter On"}},
        {"palette.width", {"Commands", "Size"}},
        {"palette.height", {"Commands", "Size"}},
        {"palette.max_rows", {"Commands", "Size"}},
        {"palette.density", {"Commands", "Size"}},
        {"palette.match", {"Commands", "Search"}},
        {"palette.case_sensitive", {"Commands", "Search"}},
        {"palette.highlight", {"Commands", "Search"}},
        {"palette.group", {"Commands", "Search"}},
        {"palette.history", {"Commands", "Search"}},
        {"palette.groups", {"Commands", "Rows"}},
        {"palette.keys", {"Commands", "Rows"}},
        {"palette.hints", {"Commands", "Rows"}},
        {"palette.detail", {"Commands", "Rows"}},
        {"palette.backdrop", {"Commands", "Rows"}},
        {"overlay.help_style", {"Key sheet", ""}},
        {"overlay.bg_dim", {"Key sheet", ""}},
        {"engine.provider", {"Model", "When a manifest names none"}},
        {"engine.model", {"Model", "When a manifest names none"}},
        {"engine.system_prompt", {"Model", "When a manifest names none"}},
        {"model.live_engine", {"Model", "This agent, now"}},
        {"model.thinking", {"Model", "This agent, now"}},
        {"model.max_tokens", {"Model", "This agent, now"}},
        {"model.temperature", {"Model", "This agent, now"}},
        {"engine.max_cost", {"Model", "Money"}},
        {"engine.max_cost_all", {"Model", "Money"}},
        {"model.spend", {"Model", "Money"}},
        {"model.spend_all", {"Model", "Money"}},
        {"model.price", {"Model", "Money"}},
        {"model.price_in", {"Model", "Money"}},
        {"model.price_out", {"Model", "Money"}},
        {"model.price_cached", {"Model", "Money"}},
        {"engine.retry_patience", {"Model", "When a provider is busy"}},
        {"ctx.trim_enabled", {"Context", "Trim"}},
        {"ctx.trim_filter", {"Context", "Trim"}},
        {"ctx.trim_tail", {"Context", "Trim"}},
        {"ctx.compaction_enabled", {"Context", "Compaction"}},
        {"ctx.compaction_profile", {"Context", "Compaction"}},
        {"ctx.compaction", {"Context", "Compaction"}},
        {"ctx.window", {"Context", "Right now"}},
        {"ctx.prompt_est", {"Context", "Right now"}},
        {"ctx.session_tokens", {"Context", "Right now"}},
        {"ctx.history_window", {"Context", "Right now"}},
        {"ctx.rows", {"Context", "Right now"}},
        {"session.cwd", {"Sessions", "Folder"}},
        {"session.remember_cwd", {"Sessions", "Folder"}},
        {"session.warn_shared_files", {"Sessions", "Folder"}},
        {"session.scope", {"Sessions", "List"}},
        {"session.sub_agents", {"Sessions", "List"}},
        {"session.default_agent", {"Sessions", "Agent"}},
        {"session.manifest_tree", {"Manifests", ""}},
        {"engine.manifest_dir", {"Manifests", "Folders"}},
        {"engine.manifest_dirs", {"Manifests", "Folders"}},
        {"voice.stt_provider", {"Voice", "Hearing"}},
        {"voice.stt_model", {"Voice", "Hearing"}},
        {"voice.tts_provider", {"Voice", "Speaking"}},
        {"voice.tts_model", {"Voice", "Speaking"}},
        {"voice.cli_hint", {"Voice", "Speaking"}},
        {"style.page", {"This page", ""}},
        {"style.show_inspector", {"This page", ""}},
        {"style.show_yaml", {"This page", ""}},
        {"style.show_defaults", {"This page", ""}},
        {"style.settings_layout", {"This page", "Classic page only"}},
        {"style.settings_toggle", {"This page", "Classic page only"}},
        {"style.settings_cycle", {"This page", "Classic page only"}},
        {"style.settings_highlight", {"This page", "Classic page only"}},
        {"dev.mode", {"Developer", ""}},
        {"dev.fps", {"Developer", ""}},
        {"dev.frame_log", {"Developer", "Logs"}},
        {"dev.key_log", {"Developer", "Logs"}},
        {"dev.build", {"Developer", "Build"}},
        {"dev.tools", {"Developer", "Build"}},
        {"dev.sub_agents", {"Developer", "Build"}},
        {"dev.prefs_path", {"Developer", "Files"}},
        {"dev.config_path", {"Developer", "Files"}},
        {"action.reload", {"Actions", ""}},
        {"action.revert", {"Actions", ""}},
        {"action.defaults", {"Actions", ""}},
        {"action.save", {"Actions", ""}},
    };
    return k;
}

// What the view remembers between frames: positions that travel.
struct ViewState {
    motion::Glide bar, nav;
    int scroll = 0;
    std::string shown;  // section or query the scroll belongs to
};

enum class Mode { Browse, Search, Edit, Pick };

class Page {
   public:
    // ── Declaring rows (inkcell SettingsPage's calls) ──────────────────
    class Builder {
       public:
        Builder(Page& p, size_t i) : p_(p), i_(i) {}
        Builder& desc(std::string d) { it().description = std::move(d); return *this; }
        Builder& unit(std::string u) { it().unit = std::move(u); return *this; }
        Builder& coarse(double c) { it().coarse_f = c; return *this; }
        Builder& confirm(bool v = true) { it().confirm_action = v; return *this; }
        Builder& enabled_if(std::function<bool()> f) { it().enabled_if = std::move(f); return *this; }
        Builder& visible_if(std::function<bool()> f) { it().visible_if = std::move(f); return *this; }
        Builder& on_change(std::function<void(const Value&)> f) { it().on_change = std::move(f); return *this; }
        Builder& bind(bool* v) { it().bind_bool = v; return *this; }
        Builder& bind(int* v) { it().bind_int = v; return *this; }
        Builder& bind(std::string* v) { it().bind_string = v; return *this; }

       private:
        Item& it() { return p_.items_[i_]; }
        Page& p_;
        size_t i_;
    };
    Page& title(const std::string&) { return *this; }
    Page& config_path(const std::string&) { return *this; }
    Page& auto_save(bool) { return *this; }
    Page& focus_sidebar(bool) { return *this; }

    Builder add_bool(std::string s, std::string k, std::string l, bool v) { return push(s, k, l, Kind::Bool, Value::make_bool(v)); }
    Builder add_enum(std::string s, std::string k, std::string l, std::vector<std::string> opts, std::string v) {
        auto b = push(s, k, l, Kind::Enum, Value::make_string(v.empty() && !opts.empty() ? opts.front() : v));
        items_.back().options = std::move(opts);
        return b;
    }
    Builder add_float(std::string s, std::string k, std::string l, double lo, double hi, double step, double v, int prec) {
        auto b = push(s, k, l, Kind::Float, Value::make_float(v));
        auto& it = items_.back();
        it.min_f = lo, it.max_f = hi, it.step_f = step, it.precision = prec;
        return b;
    }
    Builder add_path(std::string s, std::string k, std::string l, std::string v, bool dir = false) {
        auto b = push(s, k, l, Kind::Path, Value::make_string(std::move(v)));
        items_.back().is_dir = dir;
        return b;
    }
    Builder add_info(std::string s, std::string k, std::string l, std::function<std::string()> get) {
        auto b = push(s, k, l, Kind::Info, Value{});
        items_.back().info_getter = std::move(get);
        return b;
    }
    Builder add_action(std::string s, std::string k, std::string l, std::string run, std::function<void()> f) {
        auto b = push(s, k, l, Kind::Action, Value{});
        items_.back().action_label = std::move(run);
        items_.back().on_action = std::move(f);
        return b;
    }

    // Put the rows where places() says, in that order. Call once, after adding.
    void arrange() {
        std::map<std::string, size_t> rank;
        for (size_t i = 0; i < places().size(); ++i) rank[places()[i].first] = i;
        for (auto& it : items_) {
            const auto r = rank.find(it.key);
            if (r == rank.end()) continue;
            it.section = places()[r->second].second.section;
            it.tags = {places()[r->second].second.group};
        }
        // Sections in the order they first appear in places(), strangers last.
        std::map<std::string, size_t> first;
        for (size_t i = 0; i < places().size(); ++i) first.emplace(places()[i].second.section, i);
        auto key = [&](const Item& it) {
            const auto s = first.find(it.section);
            const auto r = rank.find(it.key);
            return std::make_pair(s == first.end() ? size_t{9999} : s->second, r == rank.end() ? size_t{9999} : r->second);
        };
        std::stable_sort(items_.begin(), items_.end(), [&](const Item& a, const Item& b) { return key(a) < key(b); });
        for (auto& it : items_) it.saved_value = it.value;
    }
    // What a fresh install has, read from a page built on fresh state.
    void defaultsFrom(const Page& fresh) {
        for (auto& it : items_)
            if (const Item* d = fresh.find(it.key)) it.default_value = d->value;
    }
    // Values only: no callback runs, nothing is saved.
    void readFrom(const Page& now) {
        for (auto& it : items_)
            if (const Item* v = now.find(it.key)) it.value = v->value;
    }
    void reset_all_to_defaults() {  // the widget's word for "as they were at launch"
        for (auto& it : items_) apply(it, it.saved_value);
    }
    void factory() {
        for (auto& it : items_)
            if (hasDefault(it)) apply(it, it.default_value);
    }

    // ── Reading ────────────────────────────────────────────────────────
    const std::vector<Item>& items() const { return items_; }
    const Item* find(const std::string& key) const {
        for (const auto& it : items_)
            if (it.key == key) return &it;
        return nullptr;
    }
    std::vector<std::string> sections() const {
        std::vector<std::string> out;
        for (const auto& it : items_)
            if (it.is_visible() && std::find(out.begin(), out.end(), it.section) == out.end()) out.push_back(it.section);
        return out;
    }
    std::string section() const {
        const auto s = sections();
        return s.empty() ? "" : s[static_cast<size_t>(std::max(0, std::min(section_, static_cast<int>(s.size()) - 1)))];
    }
    int sectionIndex() const { return section_; }
    bool searching() const { return !query_.empty() || mode_ == Mode::Search; }
    const std::string& query() const { return query_; }
    Mode mode() const { return mode_; }
    bool onSections() const { return onSections_ && mode_ == Mode::Browse && query_.empty(); }
    const std::string& editText() const { return edit_; }
    int editCursor() const { return editAt_; }
    int pickIndex() const { return pick_; }
    bool armed(const Item& it) const { return armed_ == it.key; }
    // Live rows describe the running agent: no default to go back to.
    static bool hasDefault(const Item& it) {
        return it.kind != Kind::Action && it.kind != Kind::Info && it.key.rfind("ctx.", 0) != 0 && it.key.rfind("model.", 0) != 0 &&
               it.key.rfind("engine.", 0) != 0 && it.key != "session.cwd";
    }
    static bool changed(const Item& it) { return hasDefault(it) && !it.value.equals(it.default_value); }
    int changedIn(const std::string& section) const {
        int n = 0;
        for (const auto& it : items_) n += (section.empty() || it.section == section) && it.is_visible() && changed(it);
        return n;
    }
    static std::string group(const Item& it) { return it.tags.empty() ? "" : it.tags.front(); }

    std::vector<size_t> rows() const {
        std::vector<size_t> out;
        const std::string sec = section(), q = lower(query_);
        for (size_t i = 0; i < items_.size(); ++i) {
            const auto& it = items_[i];
            if (!it.is_visible()) continue;
            if (q.empty() ? it.section != sec : !matches(it, q)) continue;
            out.push_back(i);
        }
        return out;
    }
    int cursor() const { return cursor_; }
    const Item* selected() const {
        const auto r = rows();
        if (r.empty()) return nullptr;
        return &items_[r[static_cast<size_t>(std::max(0, std::min(cursor_, static_cast<int>(r.size()) - 1)))]];
    }

    // What just moved, for the drawing side.
    struct Moved {
        std::string key;
        Value from;
        int64_t at = 0;
    };
    const Moved& moved() const { return moved_; }
    int64_t sectionAt() const { return sectionAt_; }

    // ── Keys ───────────────────────────────────────────────────────────
    // By its name here or the one it had on the page before.
    bool openSection(const std::string& name) {
        std::string want = lower(name);
        for (const auto& old : {std::pair<const char*, const char*>{"palette", "commands"}, {"session", "sessions"}, {"overlays", "key sheet"},
                                {"style", "this page"}, {"dev", "developer"}})
            if (want == old.first) want = old.second;
        const auto s = sections();
        for (size_t i = 0; i < s.size(); ++i)
            if (lower(s[i]) == want) {
                query_.clear();
                mode_ = Mode::Browse;
                goSection(static_cast<int>(i));
                setCursor(0);
                onSections_ = false;
                return true;
            }
        return false;
    }

    bool on_key(const inkcell::KeyEvent& ev) {
        using K = inkcell::KeyCode;
        if (mode_ == Mode::Search) return searchKey(ev);
        if (mode_ == Mode::Edit) return editKey(ev);
        if (mode_ == Mode::Pick) return pickKey(ev);
        const char c = ev.code == K::Character && !ev.ctrl() ? static_cast<char>(ev.ch) : 0;
        const bool up = ev.code == K::ArrowUp || c == 'k', down = ev.code == K::ArrowDown || c == 'j';
        const bool left = ev.code == K::ArrowLeft || c == 'h', right = ev.code == K::ArrowRight || c == 'l';
        const bool go = ev.code == K::Enter || c == ' ';
        if (c == '/') {
            mode_ = Mode::Search;
            query_.clear();
            setCursor(0);
            return true;
        }
        if (ev.code == K::Escape) {
            if (!query_.empty()) { query_.clear(); setCursor(0); return true; }
            return false;
        }
        if (ev.code == K::Tab || ev.code == K::BackTab) {
            if (query_.empty()) onSections_ = !onSections_;
            return true;
        }
        if (onSections_ && query_.empty()) {
            const int n = static_cast<int>(sections().size());
            if (n < 1) return false;
            if (up || down) { goSection((section_ + (down ? 1 : n - 1)) % n); return true; }
            if (c == 'g') { goSection(0); return true; }
            if (c == 'G') { goSection(n - 1); return true; }
            if (right || go) { onSections_ = false; setCursor(0); return true; }
            return false;
        }
        const auto r = rows();
        if (r.empty()) return false;
        const int n = static_cast<int>(r.size());
        cursor_ = std::max(0, std::min(cursor_, n - 1));
        if (up || down) { setCursor((cursor_ + (down ? 1 : n - 1)) % n); return true; }
        if (c == 'g' || ev.code == K::Home) { setCursor(0); return true; }
        if (c == 'G' || ev.code == K::End) { setCursor(n - 1); return true; }
        if (ev.code == K::PageUp) { setCursor(std::max(0, cursor_ - 8)); return true; }
        if (ev.code == K::PageDown) { setCursor(std::min(n - 1, cursor_ + 8)); return true; }
        if (c == 'H' && query_.empty()) { onSections_ = true; return true; }

        Item& it = items_[r[static_cast<size_t>(cursor_)]];
        const bool edits = left || right || go || c == '[' || c == ']' || c == 'r' || c == 'u';
        if (!edits) return false;
        if (!it.is_enabled()) return true;
        if (c == 'r') { if (hasDefault(it)) apply(it, it.default_value); return true; }
        if (c == 'u') { if (it.kind != Kind::Action && it.kind != Kind::Info) apply(it, it.saved_value); return true; }
        if (left || right || c == '[' || c == ']') {
            // Left on a row that has nothing to change steps back to the sections.
            if (!step(it, left || c == '[' ? -1 : 1, c == '[' || c == ']') && left && query_.empty()) onSections_ = true;
            return true;
        }
        return activate(it);
    }

   private:
    friend class Builder;
    std::vector<Item> items_;
    int section_ = 0, cursor_ = 0, pick_ = 0, editAt_ = 0;
    bool onSections_ = true;
    Mode mode_ = Mode::Browse;
    std::string query_, edit_, armed_;
    Value before_;  // what a picker goes back to on Esc
    Moved moved_;
    int64_t sectionAt_ = 0;

    Builder push(std::string s, std::string k, std::string l, Kind kind, Value v) {
        Item it;
        it.section = std::move(s), it.key = std::move(k), it.label = std::move(l), it.kind = kind;
        it.value = it.default_value = it.saved_value = std::move(v);
        items_.push_back(std::move(it));
        return Builder(*this, items_.size() - 1);
    }
    static std::string lower(std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }
    // Every word of the query somewhere in the row: label, words about it, values.
    static bool matches(const Item& it, const std::string& q) {
        std::string hay = it.label + " " + it.description + " " + it.key + " " + it.section + " " + group(it);
        for (const auto& o : it.options) hay += " " + o;
        hay = lower(hay);
        size_t i = 0;
        while (i < q.size()) {
            const size_t e = std::min(q.find(' ', i), q.size());
            if (e > i && hay.find(q.substr(i, e - i)) == std::string::npos) return false;
            i = e + 1;
        }
        return true;
    }
    void setCursor(int c) {
        cursor_ = c;
        armed_.clear();
    }
    void goSection(int i) {
        if (i == section_) return;
        section_ = i;
        setCursor(0);
        sectionAt_ = motion::now();
        motion::keepAlive(motion::ms(260));
    }
    void apply(Item& it, const Value& v) {
        if (it.kind == Kind::Action || it.kind == Kind::Info || v.equals(it.value)) return;
        moved_ = {it.key, it.value, motion::now()};
        motion::keepAlive(motion::ms(200));
        it.value = v;
        it.push_to_bound();
        if (it.on_change) it.on_change(v);
    }
    static int optionAt(const Item& it) {
        const std::string s = it.value.as_string();
        for (size_t i = 0; i < it.options.size(); ++i)
            if (it.options[i] == s) return static_cast<int>(i);
        return 0;
    }
    bool step(Item& it, int dir, bool coarse) {
        if (it.kind == Kind::Bool) {
            apply(it, Value::make_bool(dir > 0));
            return true;
        }
        if (it.kind == Kind::Enum && !it.options.empty()) {
            const int n = static_cast<int>(it.options.size()), at = optionAt(it);
            const int to = coarse ? (dir < 0 ? 0 : n - 1) : (at + dir + n) % n;
            apply(it, Value::make_string(it.options[static_cast<size_t>(to)]));
            return true;
        }
        if (it.kind == Kind::Float) {
            const double v = it.value.as_float() + dir * (coarse ? it.coarse_f : it.step_f);
            apply(it, Value::make_float(std::max(it.min_f, std::min(it.max_f, v))));
            return true;
        }
        return false;
    }
    bool activate(Item& it) {
        if (it.kind == Kind::Bool) {
            apply(it, Value::make_bool(!it.value.as_bool()));
        } else if (it.kind == Kind::Enum) {
            if (it.options.size() <= 3) return step(it, 1, false);
            mode_ = Mode::Pick;
            pick_ = optionAt(it);
            before_ = it.value;
        } else if (it.kind == Kind::Path || it.kind == Kind::Float) {
            mode_ = Mode::Edit;
            edit_ = it.value.as_string();
            editAt_ = static_cast<int>(edit_.size());
        } else if (it.kind == Kind::Action) {
            if (it.confirm_action && armed_ != it.key) { armed_ = it.key; return true; }
            armed_.clear();
            if (it.on_action) it.on_action();
        }
        return true;
    }
    Item* current() {
        const auto r = rows();
        if (r.empty()) return nullptr;
        return &items_[r[static_cast<size_t>(std::max(0, std::min(cursor_, static_cast<int>(r.size()) - 1)))]];
    }
    // Text entry, shared by the search field and a row being typed into.
    static bool type(std::string& s, int& at, const inkcell::KeyEvent& ev) {
        using K = inkcell::KeyCode;
        at = std::max(0, std::min(at, static_cast<int>(s.size())));
        auto cont = [&](int i) { return i > 0 && i < static_cast<int>(s.size()) && (static_cast<unsigned char>(s[static_cast<size_t>(i)]) & 0xC0) == 0x80; };
        if (ev.code == K::Backspace) {
            if (at > 0) {
                int from = at - 1;
                while (cont(from)) --from;
                s.erase(static_cast<size_t>(from), static_cast<size_t>(at - from));
                at = from;
            }
        } else if (ev.code == K::Delete) {
            if (at < static_cast<int>(s.size())) {
                int to = at + 1;
                while (cont(to)) ++to;
                s.erase(static_cast<size_t>(at), static_cast<size_t>(to - at));
            }
        } else if (ev.code == K::ArrowLeft) {
            if (at > 0) --at;
            while (cont(at)) --at;
        } else if (ev.code == K::ArrowRight) {
            if (at < static_cast<int>(s.size())) ++at;
            while (cont(at)) ++at;
        } else if (ev.code == K::Home) {
            at = 0;
        } else if (ev.code == K::End) {
            at = static_cast<int>(s.size());
        } else if (ev.code == K::Character && ev.ctrl() && ev.ch == 'u') {
            s.erase(0, static_cast<size_t>(at));
            at = 0;
        } else if (!ev.text.empty() && !ev.ctrl()) {
            s.insert(static_cast<size_t>(at), ev.text);
            at += static_cast<int>(ev.text.size());
        } else if (ev.code == K::Character && !ev.ctrl() && ev.ch >= 32) {
            s.insert(static_cast<size_t>(at), 1, static_cast<char>(ev.ch));
            ++at;
        } else {
            return false;
        }
        return true;
    }
    bool searchKey(const inkcell::KeyEvent& ev) {
        using K = inkcell::KeyCode;
        if (ev.code == K::Escape) { query_.clear(); mode_ = Mode::Browse; setCursor(0); return true; }
        if (ev.code == K::Enter || ev.code == K::ArrowDown || ev.code == K::ArrowUp || ev.code == K::Tab) {
            mode_ = Mode::Browse;
            return true;
        }
        int at = static_cast<int>(query_.size());
        type(query_, at, ev);
        setCursor(0);
        return true;
    }
    bool editKey(const inkcell::KeyEvent& ev) {
        using K = inkcell::KeyCode;
        Item* it = current();
        if (!it || ev.code == K::Escape) { mode_ = Mode::Browse; return true; }
        if (ev.code == K::Enter) {
            mode_ = Mode::Browse;
            if (it->kind == Kind::Float) {
                char* end = nullptr;
                const double v = std::strtod(edit_.c_str(), &end);
                if (end && end != edit_.c_str()) apply(*it, Value::make_float(std::max(it->min_f, std::min(it->max_f, v))));
            } else {
                apply(*it, Value::make_string(edit_));
            }
            return true;
        }
        type(edit_, editAt_, ev);
        return true;
    }
    // Moving through the list tries each value for real; Esc takes it back.
    bool pickKey(const inkcell::KeyEvent& ev) {
        using K = inkcell::KeyCode;
        Item* it = current();
        const int n = it ? static_cast<int>(it->options.size()) : 0;
        const char c = ev.code == K::Character && !ev.ctrl() ? static_cast<char>(ev.ch) : 0;
        if (n < 1 || ev.code == K::Escape || c == 'q') {
            if (it) apply(*it, before_);
            mode_ = Mode::Browse;
            return true;
        }
        if (ev.code == K::Enter || c == ' ') { mode_ = Mode::Browse; return true; }
        int to = pick_;
        if (ev.code == K::ArrowDown || c == 'j') to = (pick_ + 1) % n;
        else if (ev.code == K::ArrowUp || c == 'k') to = (pick_ + n - 1) % n;
        else if (ev.code == K::PageDown) to = std::min(n - 1, pick_ + 8);
        else if (ev.code == K::PageUp) to = std::max(0, pick_ - 8);
        else if (c == 'g' || ev.code == K::Home) to = 0;
        else if (c == 'G' || ev.code == K::End) to = n - 1;
        if (to != pick_) {
            pick_ = to;
            apply(*it, Value::make_string(it->options[static_cast<size_t>(to)]));
        }
        return true;
    }
};

}  // namespace leviathan::ui::settings
