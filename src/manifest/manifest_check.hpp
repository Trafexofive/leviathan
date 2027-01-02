#pragma once
// What is wrong with a manifest file, line by line, before anything runs it.
//
// The loader is forgiving: a line it cannot read is skipped, a word where a
// number belongs is ignored or throws without a place. That is fine at start,
// and wrong when someone is editing: here every such line is said out loud.
// Reads the one file only. What an agent imports is ManifestLoader::scan().

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "mini_yaml.hpp"

namespace leviathan {

struct ManifestIssue {
    std::string file;
    int line = 0;  // 1-based; 0 = the file as a whole
    std::string text;
    bool error = true;  // false: it runs, and probably not as meant

    std::string where() const {
        const auto p = std::filesystem::path(file);
        // tool.yml says nothing, log_digest/tool.yml does.
        const std::string name = p.has_parent_path() ? (p.parent_path().filename() / p.filename()).string()
                                                     : p.string();
        return line > 0 ? name + ":" + std::to_string(line) : name;
    }
    std::string str() const { return where() + "  " + text; }
    bool operator==(const ManifestIssue& o) const { return file == o.file && text == o.text; }
};

class ManifestCheck {
   public:
    static std::string slurp(const std::string& path) {
        std::ifstream f(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }

    static std::vector<ManifestIssue> file(const std::string& path) { return text(path, slurp(path)); }

    // `yaml` as if it were the content of `path`, which is where its relative
    // paths start from.
    static std::vector<ManifestIssue> text(const std::string& path, const std::string& yaml) {
        ManifestCheck c{path, {}};
        std::vector<ManifestYaml::Problem> problems;
        const auto root = ManifestYaml::parse(yaml, &problems);
        for (auto& p : problems) c.add(p.line, p.text);
        if (!problems.empty()) return c.issues_;  // the rest would be guesswork
        if (root.children.empty()) {
            c.add(0, "the file is empty");
            return c.issues_;
        }
        const auto* kind = ManifestYaml::find(root, "kind");
        if (!kind || kind->value.empty()) {
            c.add(1, "no `kind:`; one of Agent, Tool, Feed, Relic, Workflow, Command");
            return c.issues_;
        }
        const std::string k = lower(kind->value);
        const auto* name = ManifestYaml::find(root, "name");
        if (!name || name->value.empty())
            c.add(name ? name->line : 1, "`name:` is missing");
        else if (name->value.find_first_of("[]{}\n") != std::string::npos)
            c.add(name->line, "`name:` has to be one word or phrase, not " + quoted(name->value));
        c.values(root, k);
        if (k == "tool" || k == "feed") c.script(root, k);
        if (k == "relic") c.relic(root);
        if (k == "workflow") {
            const auto* steps = ManifestYaml::find(root, "steps");
            if (!steps || steps->children.empty())
                c.add(steps ? steps->line : 1, "a workflow needs `steps:`");
        }
        std::stable_sort(c.issues_.begin(), c.issues_.end(),
                         [](const auto& a, const auto& b) { return a.line < b.line; });
        return c.issues_;
    }

    static std::string lower(std::string s) {
        for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    }

   private:
    std::string path_;
    std::vector<ManifestIssue> issues_;

    ManifestCheck(std::string path, std::vector<ManifestIssue> i) : path_(std::move(path)), issues_(std::move(i)) {}

    void add(int line, std::string text, bool error = true) {
        issues_.push_back({path_, line, std::move(text), error});
    }

    static std::string quoted(std::string v) {
        if (v.size() > 40) v = v.substr(0, 39) + "…";
        for (char& ch : v) if (ch == '\n') ch = ' ';
        return "`" + v + "`";
    }

    // The values that the runtime reads as something other than text. A path is
    // the keys joined with dots; a tier of the engine counts as `primary`.
    enum class Is { Whole, Number, Flag, Word };
    struct Rule {
        Is is;
        std::set<std::string> words;
    };
    static const std::map<std::string, Rule>& rules(const std::string& kind) {
        static const std::map<std::string, std::map<std::string, Rule>> all = {
            {"agent",
             {
                 {"cognitive_engine.primary.parameters.temperature", {Is::Number, {}}},
                 {"cognitive_engine.primary.parameters.top_p", {Is::Number, {}}},
                 {"cognitive_engine.primary.parameters.presence_penalty", {Is::Number, {}}},
                 {"cognitive_engine.primary.parameters.frequency_penalty", {Is::Number, {}}},
                 {"cognitive_engine.primary.parameters.max_tokens", {Is::Whole, {}}},
                 {"cognitive_engine.primary.parameters.top_k", {Is::Whole, {}}},
                 {"cognitive_engine.primary.thinking_level", {Is::Word, {"none", "minimal", "low", "medium", "high"}}},
                 {"cognitive_engine.thinking_level", {Is::Word, {"none", "minimal", "low", "medium", "high"}}},
                 {"cognitive_engine.thinking", {Is::Flag, {}}},
                 {"runtime.max_iterations", {Is::Whole, {}}},
                 {"runtime.history_cap", {Is::Whole, {}}},
                 {"runtime.action_timeout_sec", {Is::Whole, {}}},
                 {"runtime.action_timeout", {Is::Whole, {}}},
                 {"runtime.max_cost_usd", {Is::Number, {}}},
                 {"runtime.max_cost", {Is::Number, {}}},
                 {"runtime.mode", {Is::Word, {"normal", "autonomous", "auto"}}},
                 {"runtime.runtime_mode", {Is::Word, {"normal", "autonomous", "auto"}}},
                 {"runtime.completion_policy", {Is::Word, {"recover", "promote", "strict"}}},
                 {"runtime.on_bare_output", {Is::Word, {"recover", "promote", "strict"}}},
                 {"runtime.bare_promote_after", {Is::Whole, {}}},
                 {"runtime.no_session", {Is::Flag, {}}},
                 {"runtime.ephemeral", {Is::Flag, {}}},
                 {"runtime.dev_mode", {Is::Flag, {}}},
                 {"runtime.throttling.stall_timeout_sec", {Is::Whole, {}}},
                 {"runtime.compaction.enabled", {Is::Flag, {}}},
                 {"runtime.trim.enabled", {Is::Flag, {}}},
             }},
            {"tool",
             {
                 {"implementation.timeout", {Is::Whole, {}}},
                 {"implementation.timeout_sec", {Is::Whole, {}}},
                 {"implementation.input_type", {Is::Word, {"json", "text"}}},
                 {"timeout", {Is::Whole, {}}},
                 {"timeout_sec", {Is::Whole, {}}},
                 {"input_type", {Is::Word, {"json", "text"}}},
             }},
            {"feed",
             {
                 {"interval_secs", {Is::Whole, {}}},
                 {"allow_empty", {Is::Flag, {}}},
                 {"input_type", {Is::Word, {"json", "text"}}},
             }},
            {"relic",
             {
                 {"mode", {Is::Word, {"managed", "remote"}}},
                 {"port", {Is::Whole, {}}},
                 {"start_timeout", {Is::Whole, {}}},
             }},
        };
        static const std::map<std::string, Rule> none;
        const auto it = all.find(kind);
        return it == all.end() ? none : it->second;
    }

    // Keys that stand at the top of a manifest, to catch a misspelt one. A key
    // that looks like none of them is somebody's own and stays unmentioned.
    static const std::set<std::string>& topKeys(const std::string& kind) {
        static const std::map<std::string, std::set<std::string>> all = {
            {"agent", {"cognitive_engine", "context", "runtime", "import", "sandbox", "prompt_building"}},
            {"tool", {"implementation", "input_schema", "output_schema", "examples", "runtime", "entrypoint", "build"}},
            {"feed", {"runtime", "entrypoint", "build", "input_schema", "output_schema", "interval_secs", "allow_empty", "tools"}},
            {"relic", {"mode", "endpoints", "base_url", "headers", "port", "health_path", "compose_file", "env_file", "project_name", "start_timeout"}},
            {"workflow", {"steps", "import", "input_schema", "output_schema"}},
        };
        static const std::set<std::string> none;
        const auto it = all.find(kind);
        return it == all.end() ? none : it->second;
    }

    static int distance(const std::string& a, const std::string& b) {
        std::vector<int> row(b.size() + 1);
        for (size_t j = 0; j <= b.size(); ++j) row[j] = static_cast<int>(j);
        for (size_t i = 1; i <= a.size(); ++i) {
            int diag = row[0];
            row[0] = static_cast<int>(i);
            for (size_t j = 1; j <= b.size(); ++j) {
                const int up = row[j];
                row[j] = std::min({up + 1, row[j - 1] + 1, diag + (a[i - 1] != b[j - 1])});
                diag = up;
            }
        }
        return row[b.size()];
    }

    void misspelt(const ManifestYaml::Node& n, const std::set<std::string>& known, const std::string& at) {
        if (known.count(n.key)) return;
        for (const auto& k : known)
            if (k.size() > 3 && distance(n.key, k) <= (k.size() > 6 ? 2 : 1)) {
                add(n.line, "`" + at + n.key + "` is not a setting; did you mean `" + k + "`?", false);
                return;
            }
    }

    static bool isNumber(const std::string& v, bool whole) {
        size_t i = v.size() && (v[0] == '-' || v[0] == '+') ? 1 : 0, digits = 0, dots = 0;
        for (; i < v.size(); ++i) {
            if (std::isdigit(static_cast<unsigned char>(v[i]))) ++digits;
            else if (v[i] == '.' && !whole && !dots) ++dots;
            else return false;
        }
        return digits > 0 && digits < 10;
    }

    void values(const ManifestYaml::Node& root, const std::string& kind) {
        const auto& table = rules(kind);
        // The keys of a block that has rules, for the spelling.
        std::map<std::string, std::set<std::string>> blocks;
        for (const auto& [path, rule] : table)
            if (const auto dot = path.rfind('.'); dot != std::string::npos)
                blocks[path.substr(0, dot)].insert(path.substr(dot + 1));
        for (const auto& n : root.children) misspelt(n, topKeys(kind), "");
        walk(root, "", table, blocks);
    }

    void walk(const ManifestYaml::Node& parent, const std::string& prefix, const std::map<std::string, Rule>& table,
              const std::map<std::string, std::set<std::string>>& blocks) {
        for (const auto& n : parent.children) {
            if (n.isList) continue;
            std::string key = n.key;
            if (prefix == "cognitive_engine." && (key == "alt" || key == "fallback")) key = "primary";
            const std::string path = prefix + key;
            if (!prefix.empty())
                if (const auto b = blocks.find(prefix.substr(0, prefix.size() - 1)); b != blocks.end())
                    misspelt(n, b->second, prefix);
            if (!n.children.empty()) {
                walk(n, path + ".", table, blocks);
                continue;
            }
            const auto r = table.find(path);
            if (r == table.end() || n.value.empty()) continue;
            const std::string v = lower(n.value);
            switch (r->second.is) {
                case Is::Whole:
                    if (!isNumber(v, true)) add(n.line, "`" + n.key + "` wants a whole number, not " + quoted(n.value));
                    break;
                case Is::Number:
                    if (!isNumber(v, false)) add(n.line, "`" + n.key + "` wants a number, not " + quoted(n.value));
                    break;
                case Is::Flag:
                    if (!std::set<std::string>{"true", "false", "yes", "no", "on", "off", "1", "0"}.count(v))
                        add(n.line, "`" + n.key + "` is true or false, not " + quoted(n.value));
                    break;
                case Is::Word:
                    if (!r->second.words.count(v)) {
                        std::string list;
                        for (const auto& w : r->second.words) list += (list.empty() ? "" : ", ") + w;
                        add(n.line, "`" + n.key + "` is one of " + list + ", not " + quoted(n.value));
                    }
                    break;
            }
        }
    }

    // A tool or a feed that runs a program: the program has to be there.
    void script(const ManifestYaml::Node& root, const std::string& kind) {
        const auto* impl = kind == "tool" ? ManifestYaml::find(root, "implementation") : nullptr;
        const auto pick = [&](const char* key) -> const ManifestYaml::Node* {
            const auto* n = impl ? ManifestYaml::find(*impl, key) : nullptr;
            return n ? n : ManifestYaml::find(root, key);
        };
        const auto* runtime = pick("runtime");
        const auto* entry = pick("entrypoint");
        const bool builtin = !runtime || runtime->value.empty() || runtime->value == "builtin";
        if (!entry || entry->value.empty()) {
            if (!builtin)
                add(runtime->line, "`runtime: " + runtime->value + "` needs an `entrypoint:`");
            return;
        }
        if (builtin) {
            if (!runtime || runtime->value.empty())
                add(runtime ? runtime->line : entry->line, "an `entrypoint:` needs a `runtime:` to run it");
            return;
        }
        const auto* build = pick("build");
        if (build && !ManifestYaml::get(*build, "command").empty()) return;  // the build makes it
        std::error_code ec;
        if (!std::filesystem::is_regular_file(std::filesystem::path(path_).parent_path() / entry->value, ec))
            add(entry->line, "no file " + quoted(entry->value) + " here");
    }

    void relic(const ManifestYaml::Node& root) {
        const auto* mode = ManifestYaml::find(root, "mode");
        if (!mode || mode->value.empty()) add(mode ? mode->line : 1, "a relic needs a `mode:`");
        const auto* compose = ManifestYaml::find(root, "compose_file");
        std::error_code ec;
        if (compose && !compose->value.empty() &&
            !std::filesystem::is_regular_file(std::filesystem::path(path_).parent_path() / compose->value, ec))
            add(compose->line, "no file " + quoted(compose->value) + " here");
    }
};

}  // namespace leviathan
