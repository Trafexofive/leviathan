// ─────────────────────────────────────────────────────────────────────────────
// Feed Engine — polls system feeds and injects context into agent prompts
// Now delegates to sovereign Feed objects (src/feeds/feed.hpp).
// ─────────────────────────────────────────────────────────────────────────────
#pragma once
#include <json/json.h>

#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <vector>

#include "../manifest/mini_yaml.hpp"
#include "../manifest/yaml_json.hpp"
#include "../utils/process.hpp"
#include "feed.hpp"

namespace leviathan::feeds {

// ── Parsed manifest-side feed tool descriptor ────────────────────────────────
// Stored from feed.yml's `tools:` block. Distinct from FeedToolSpec, which is
// the prompt-side descriptor for C++-registered feed tools. These two
// sources are kept separate so manifest-declared tools that haven't been
// wired to a runtime handler are not advertised to the model as callable.
struct ManifestFeedTool {
    std::string name;
    std::string description;
    std::string runtime;    // optional — defaults to feed runtime
    std::string entrypoint; // optional — required for non-builtin tools
    std::string buildCommand;
    std::string buildCwd;
    std::string buildOutput;
    std::string inputSchema;   // optional JSON schema
    std::string outputSchema;
    std::string inputType = "json";  // json | text (text = raw action body)
    std::string textParam;           // field receiving text body (default input)
};

// ═══════════════════════════════════════════════════════════════════════════
// FeedEngine — orchestrates Feed objects, provides manifest loading
// ═══════════════════════════════════════════════════════════════════════════
class FeedEngine {
   public:
    static FeedEngine& instance() {
        static FeedEngine engine;
        return engine;
    }

    // ── Registration ──

    /// Register a Feed object (sovereign)
    bool registerFeed(Feed&& feed) {
        if (!feed.isValid())
            return false;
        std::unique_lock<std::shared_mutex> lock(mapMu_);
        if (feeds_.count(feed.name()))
            return false;  // dedup
        feeds_[feed.name()] = std::move(feed);
        return true;
    }

    /// Register a tool handler on an existing feed. Returns false if the feed
    /// is unknown. Backward-compatible — feeds without tools still poll.
    bool registerFeedTool(const std::string& feedName, const std::string& toolName,
                          FeedToolFn handler) {
        Feed* feed = at(feedName);
        if (!feed)
            return false;
        feed->registerTool(toolName, std::move(handler));
        return true;
    }

    /// Register a tool descriptor (prompt-side metadata) on an existing feed.
    bool registerFeedToolSpec(const std::string& feedName, const FeedToolSpec& spec) {
        Feed* feed = at(feedName);
        if (!feed)
            return false;
        feed->registerToolSpec(spec);
        return true;
    }

    /// Call a tool on a feed by name. Returns {success, output, error} or an
    /// error Json::Value if the feed or tool is unknown.
    Json::Value callFeedTool(const std::string& feedName, const std::string& toolName,
                             const Json::Value& params) {
        Feed* feed = at(feedName);
        if (!feed) {
            Json::Value err;
            err["success"] = false;
            err["error"] = "unknown feed: " + feedName;
            return err;
        }
        return feed->callTool(toolName, params);
    }

    /// Returns true if the feed has a registered tool with the given name.
    bool feedHasTool(const std::string& feedName, const std::string& toolName) const {
        const Feed* feed = at(feedName);
        return feed && feed->hasTool(toolName);
    }

    /// Snapshot of all registered tool specs, grouped by feed name. Useful for
    /// prompt injection so the model knows what it can reconfigure.
    std::map<std::string, std::vector<FeedToolSpec>> feedToolSpecs() const {
        std::map<std::string, std::vector<FeedToolSpec>> out;
        std::shared_lock<std::shared_mutex> lock(mapMu_);
        for (const auto& [name, feed] : feeds_) {
            auto specs = feed.toolSpecs();
            if (!specs.empty())
                out[name] = std::move(specs);
        }
        return out;
    }

    /// Register a feed by name + poll function (backward-compat convenience)
    void registerFeed(const std::string& name, FeedFn fn) {
        if (!has(name))
            registerFeed(Feed(name, std::move(fn), true));  // poll immediate
    }

    /// Check if a feed is registered
    bool has(const std::string& name) const {
        return at(name) != nullptr;
    }

    /// Get a feed by name (returns nullptr if not found). Feeds are never
    /// removed, so the pointer stays good.
    const Feed* getFeed(const std::string& name) const {
        return at(name);
    }
    Feed* getFeed(const std::string& name) {
        return at(name);
    }

    // ── Setting a feed up for an agent ──

    /// The feed `base` under the name `label`, set up as an import asks.
    /// Agents that want the same share one; a feed that remembers what it said
    /// gets one per agent. Returns its name here, "" when there is no `base`.
    std::string setUp(const std::string& base, const std::string& label, const FeedSetup& setup) {
        std::unique_lock<std::shared_mutex> lock(mapMu_);
        auto from = feeds_.find(base);
        if (from == feeds_.end())
            return {};
        const bool own = from->second.remembers();
        std::string key = label;
        for (int n = 2;; ++n) {
            auto it = feeds_.find(key);
            if (it == feeds_.end())
                it = feeds_.emplace(key, from->second.derive(key, label, setup)).first;
            Feed& f = it->second;
            if (f.label() == label && f.base() == base && f.setup() == setup && !(own && f.taken)) {
                f.taken = true;
                return key;
            }
            key = label + "@" + std::to_string(n);
        }
    }

    /// An agent loads its imports again: a feed it had may be given to it once
    /// more as it is. What is not taken again goes with release().
    void offer(const std::set<std::string>& names) {
        std::unique_lock<std::shared_mutex> lock(mapMu_);
        for (const auto& name : names)
            if (auto it = feeds_.find(name); it != feeds_.end()) it->second.taken = false;
    }

    /// An agent is gone: what its feeds remembered is nobody's.
    void release(const std::set<std::string>& names) {
        std::unique_lock<std::shared_mutex> lock(mapMu_);
        for (const auto& name : names) {
            auto it = feeds_.find(name);
            if (it != feeds_.end() && it->second.remembers())
                it->second.forget();
        }
    }

    // ── Polling ──

    /// Poll all feeds and return their results
    std::vector<FeedResult> pollAll() {
        std::vector<FeedResult> results;
        for (Feed* feed : all())
            results.push_back(feed->poll());
        return results;
    }

    /// What a turn needs: these feeds only, each polled when its interval has
    /// passed and read from its last answer otherwise. Scripts run together.
    std::vector<FeedResult> pollDue(const std::set<std::string>& names, const Json::Value& agent = {},
                                    size_t step = 0) {
        std::vector<FeedResult> results;
        std::vector<std::pair<size_t, std::future<FeedResult>>> running;
        for (Feed* feed : all()) {
            if (!names.count(feed->name()))
                continue;
            const bool due = feed->due(step);
            results.push_back(due ? FeedResult{} : feed->cached());
            if (!due)
                continue;
            if (feed->isolated())
                running.emplace_back(results.size() - 1, std::async(std::launch::async, [feed, &agent, step] {
                                         return feed->poll({}, agent, step);
                                     }));
            else
                results.back() = feed->poll({}, agent, step);
        }
        for (auto& [i, f] : running)
            results[i] = f.get();
        return results;
    }

    /// Poll a single feed by name. Returns empty result if not found.
    FeedResult pollOne(const std::string& name, bool forceFresh = false,
                       const Json::Value& given = {}, const Json::Value& agent = {}) {
        Feed* feed = at(name);
        if (!feed)
            return {name, "unknown feed", "{}", false};
        return forceFresh ? feed->poll(given, agent) : feed->get();
    }

    /// Get all cached results without polling
    std::vector<FeedResult> getAllCached() const {
        std::vector<FeedResult> results;
        std::shared_lock<std::shared_mutex> lock(mapMu_);
        for (const auto& [name, feed] : feeds_) {
            results.push_back(feed.cached());
        }
        return results;
    }

    /// List registered feed names
    std::vector<std::string> listFeeds() const {
        std::vector<std::string> names;
        std::shared_lock<std::shared_mutex> lock(mapMu_);
        for (const auto& [name, _] : feeds_)
            names.push_back(name);
        return names;
    }

    /// Feed count
    size_t count() const {
        return feeds_.size();
    }

    // ── Manifest loading ──

    struct ManifestResult {
        bool success = false;
        std::string name;
        std::string summary;
        std::string error;
        std::vector<ManifestFeedTool> tools;
    };

    /// A feed.yml, read and tried out, that no agent sees yet.
    struct Draft {
        ManifestResult mr;
        Feed feed;
        std::string path, yaml;
        bool builtin = false;  // the runtime answers; the file only describes it
        std::string inputSchema, outputSchema, inputType, textParam;
    };

    ManifestResult loadFeedManifest(const std::string& path, const Json::Value& with = {}) {
        return commit(draftFeedManifest(path, with), false);
    }

    /// The feed.yml behind a feed, "" for one that the runtime answers itself.
    std::string sourceOf(const std::string& name) const {
        std::shared_lock<std::shared_mutex> lock(defsMu_);
        const auto it = defs_.find(name);
        return it == defs_.end() ? std::string() : it->second.first;
    }

    /// True when `path` is the file behind a feed here and says something else now.
    bool changedOnDisk(const std::string& path) const {
        std::shared_lock<std::shared_mutex> lock(defsMu_);
        for (const auto& [name, def] : defs_)
            if (def.first == path) {
                std::ifstream f(path);
                return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()) !=
                       def.second;
            }
        return false;
    }

    /// Put a draft to use. A feed of that name stays as it is, unless `replace`:
    /// then it and every feed an agent set up from it read the new way.
    ManifestResult commit(Draft d, bool replace) {
        if (!d.mr.success) return d.mr;
        const std::string name = d.mr.name;
        if (std::unique_lock<std::shared_mutex> lock(defsMu_); replace || !defs_.count(name)) {
            auto put = [&](auto& map, const auto& value) {
                if (!value.empty()) map[name] = value;
                else if (replace) map.erase(name);
            };
            put(feedInputSchemas_, d.inputSchema);
            put(feedOutputSchemas_, d.outputSchema);
            put(feedInputTypes_, d.inputType);
            put(feedTextParams_, d.textParam);
            put(manifestFeedTools_, d.mr.tools);
            defs_[name] = {d.path, d.yaml};
        }
        if (!has(name)) {
            registerFeed(std::move(d.feed));
        } else if (replace && !d.builtin) {
            for (Feed* f : all())
                if (f->base() == name) f->redefine(d.feed);
        } else {
            registerManifestToolHandlers(*at(name), d.mr.tools, std::filesystem::path(d.path).parent_path());
        }
        return d.mr;
    }

    Draft draftFeedManifest(const std::string& path, const Json::Value& with = {}) {
        Draft d;
        d.path = path;
        ManifestResult& mr = d.mr;
        std::ifstream f(path);
        if (!f) {
            mr.error = "cannot read manifest";
            return d;
        }

        d.yaml.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        auto root = ManifestYaml::parse(d.yaml);
        std::string name = ManifestYaml::get(root, "name");
        std::string runtime = ManifestYaml::get(root, "runtime");
        std::string entrypoint = ManifestYaml::get(root, "entrypoint");
        std::string buildCommand;
        std::string buildCwd;
        std::string buildOutput;
        auto* build = ManifestYaml::find(root, "build");
        if (build) {
            buildCommand = ManifestYaml::get(*build, "command");
            buildCwd = ManifestYaml::get(*build, "cwd");
            buildOutput = ManifestYaml::get(*build, "output");
        }

        // Default off — empty output from a feed script is a real bug
        // surface, not a valid "nothing to report" state. Authors opt in
        // with `allow_empty: true` if their feed genuinely should be
        // considered successful when the script returns nothing.
        bool allowEmpty = false;
        std::string allowEmptyRaw = ManifestYaml::get(root, "allow_empty");
        if (!allowEmptyRaw.empty()) {
            std::string lower = allowEmptyRaw;
            std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
            allowEmpty = (lower == "true" || lower == "1" || lower == "yes");
        }

        if (name.empty()) {
            mr.error = "no name in manifest";
            return d;
        }
        if (runtime.empty())
            runtime = "builtin";

        // Feed-level schemas (parsed + retained for prompt/UI introspection).
        std::string feedInputSchema =
            yamlSchemaToString(ManifestYaml::find(root, "input_schema"));
        std::string feedOutputSchema =
            yamlSchemaToString(ManifestYaml::find(root, "output_schema"));
        std::string feedInputType =
            ManifestYaml::get(root, "input_type", "json");
        std::string feedTextParam = ManifestYaml::get(root, "text_param", "");

        // Parse the optional `tools:` block. Manifest-declared feed tools are
        // stored separately and are NOT advertised to the model until a runtime
        // handler exists for them. That keeps the prompt truthful and lets
        // callers distinguish "unknown feed tool" from "feed tool not yet wired".
        std::vector<ManifestFeedTool> tools;
        if (auto* toolsNode = ManifestYaml::find(root, "tools")) {
            for (const auto& entry : toolsNode->children) {
                ManifestFeedTool tool;
                // Block-style list items put the first `key: value` on the
                // item node itself (entry.key / entry.value), not as a
                // child — so `- name: foo` surfaces "foo" on entry.value.
                // Fall back to that so authors can write the conventional
                // shape without an extra child `name:` key.
                tool.name = ManifestYaml::get(entry, "name");
                if (tool.name.empty() && entry.key == "name")
                    tool.name = entry.value;
                tool.description = ManifestYaml::get(entry, "description");
                tool.inputSchema =
                    yamlSchemaToString(ManifestYaml::find(entry, "input_schema"));
                tool.outputSchema =
                    yamlSchemaToString(ManifestYaml::find(entry, "output_schema"));
                tool.inputType = ManifestYaml::get(entry, "input_type", feedInputType);
                tool.textParam = ManifestYaml::get(entry, "text_param", feedTextParam);
                tool.runtime = ManifestYaml::get(entry, "runtime", runtime);
                tool.entrypoint = ManifestYaml::get(entry, "entrypoint");
                if (auto* buildNode = ManifestYaml::find(entry, "build")) {
                    tool.buildCommand = ManifestYaml::get(*buildNode, "command");
                    tool.buildCwd = ManifestYaml::get(*buildNode, "cwd");
                    tool.buildOutput = ManifestYaml::get(*buildNode, "output");
                }
                if (!tool.name.empty())
                    tools.push_back(std::move(tool));
            }
        }

        mr.name = name;
        d.inputSchema = feedInputSchema;
        d.outputSchema = feedOutputSchema;
        d.inputType = feedInputType;
        d.textParam = feedTextParam;
        mr.tools = std::move(tools);

        // Resolve entrypoint relative to manifest
        std::filesystem::path scriptPath;
        std::filesystem::path manifestDir = std::filesystem::path(path).parent_path();
        if (!entrypoint.empty())
            scriptPath = manifestDir / entrypoint;
        std::filesystem::path buildDir = buildCwd.empty() ? manifestDir : manifestDir / buildCwd;
        std::filesystem::path buildArtifact = buildOutput.empty() ? std::filesystem::path() : manifestDir / buildOutput;

        if (runtime == "builtin") {
            // Builtin manifests still register a Feed so manifest-declared
            // tools can be wired onto it. The poll function is a no-op since
            // builtin feeds poll through their C++ registration path, not
            // through the manifest.
            d.builtin = true;
            d.feed = Feed(name, FeedFn([name] { return FeedResult{name, "", "{}", true}; }));
            d.feed.refresh();
            registerManifestToolHandlers(d.feed, mr.tools, manifestDir);
            mr.success = true;
            mr.summary = "builtin feed " + name;
            return d;
        }

        if (!ensureBuilt(buildCommand, buildDir.string(), buildArtifact.string())) {
            mr.error = "build failed for feed: " + name;
            return d;
        }

        // The script runs again on every poll, whatever it prints.
        Feed feed(name,
                  [name, runtime, scriptPath, toolPath = findCallTool(), buildCommand, buildDir,
                   buildArtifact, allowEmpty](const FeedContext& ctx) -> FeedResult {
                      if (!ensureBuilt(buildCommand, buildDir.string(), buildArtifact.string()))
                          return {name, "build failed", "{}", false};
                      return pollScript(name, runtime, scriptPath, toolPath, allowEmpty, ctx.params);
                  });
        feed.setSchema(feedInputSchema);
        const FeedResult first = feed.poll(with);
        if (!first.ok) {
            mr.error = first.summary;
            return d;
        }
        mr.success = true;
        mr.summary = first.summary;
        try {
            feed.setInterval(std::stoi(ManifestYaml::get(root, "interval_secs", "0")));
        } catch (...) {
        }
        feed.setIsolated(true);
        registerManifestToolHandlers(feed, mr.tools, manifestDir);
        d.feed = std::move(feed);
        return d;
    }

    /// Register a default invocation handler for each parsed manifest tool on
    /// the feed. C++-registered handlers win (they're tested and known good);
    /// manifest handlers are skipped when the name collides with a built-in.
    /// The handler invokes the tool's runtime + entrypoint, passing params as
    /// JSON via the FEED_TOOL_PARAMS env var. Stdout is parsed as JSON when
    /// possible; otherwise returned as raw `output`. Exit status drives
    /// `success` and populates `error` on non-zero.
    void registerManifestToolHandlers(Feed& feed,
                                      const std::vector<ManifestFeedTool>& tools,
                                      const std::filesystem::path& manifestDir) {
        for (const auto& tool : tools) {
            if (tool.name.empty())
                continue;
            if (feed.hasTool(tool.name))
                continue;  // C++-registered handler wins.

            feed.registerToolSpec({tool.name, tool.description, tool.inputSchema, tool.outputSchema});

            std::filesystem::path entrypointPath;
            if (!tool.entrypoint.empty())
                entrypointPath = manifestDir / tool.entrypoint;
            else
                entrypointPath = manifestDir / tool.name;

            std::string toolName = tool.name;
            std::string toolRuntime = tool.runtime;
            std::string toolBuildCommand = tool.buildCommand;
            std::string toolBuildCwd = tool.buildCwd;
            std::string toolBuildOutput = tool.buildOutput;

            feed.registerTool(
                tool.name,
                [toolName, toolRuntime, toolBuildCommand, toolBuildCwd, toolBuildOutput,
                 entrypointPath](const Json::Value& params) -> Json::Value {
                    if (!toolBuildCommand.empty()) {
                        std::filesystem::path bCwd = toolBuildCwd.empty()
                                                        ? entrypointPath.parent_path()
                                                        : std::filesystem::path(toolBuildCwd);
                        if (!ensureBuilt(toolBuildCommand, bCwd.string(),
                                         toolBuildOutput)) {
                            Json::Value err;
                            err["success"] = false;
                            err["error"] = "build failed for feed tool: " + toolName;
                            return err;
                        }
                    }
                    return runFeedTool(toolName, toolRuntime, entrypointPath, params);
                });
        }
    }

    /// Manifest-declared tools for a feed. Empty for feeds with no `tools:` block
    /// or for feeds loaded before this slice shipped.
    std::string feedInputSchema(const std::string& name) const {
        std::shared_lock<std::shared_mutex> lock(defsMu_);
        auto it = feedInputSchemas_.find(name);
        return it == feedInputSchemas_.end() ? std::string() : it->second;
    }
    std::string feedOutputSchema(const std::string& name) const {
        std::shared_lock<std::shared_mutex> lock(defsMu_);
        auto it = feedOutputSchemas_.find(name);
        return it == feedOutputSchemas_.end() ? std::string() : it->second;
    }
    std::string feedInputType(const std::string& name) const {
        std::shared_lock<std::shared_mutex> lock(defsMu_);
        auto it = feedInputTypes_.find(name);
        return it == feedInputTypes_.end() ? std::string("json") : it->second;
    }
    std::string feedTextParam(const std::string& name) const {
        std::shared_lock<std::shared_mutex> lock(defsMu_);
        auto it = feedTextParams_.find(name);
        return it == feedTextParams_.end() ? std::string() : it->second;
    }
    std::string feedToolInputType(const std::string& feed, const std::string& tool) const {
        for (const auto& t : feedManifestTools(feed))
            if (t.name == tool) return t.inputType.empty() ? std::string("json") : t.inputType;
        return "json";
    }
    std::string feedToolTextParam(const std::string& feed, const std::string& tool) const {
        for (const auto& t : feedManifestTools(feed))
            if (t.name == tool) return t.textParam;
        return {};
    }

    std::vector<ManifestFeedTool> feedManifestTools(const std::string& name) const {
        std::shared_lock<std::shared_mutex> lock(defsMu_);
        auto it = manifestFeedTools_.find(name);
        if (it == manifestFeedTools_.end())
            return {};
        return it->second;
    }

   private:
    Feed* at(const std::string& name) {
        std::shared_lock<std::shared_mutex> lock(mapMu_);
        auto it = feeds_.find(name);
        return it == feeds_.end() ? nullptr : &it->second;
    }
    const Feed* at(const std::string& name) const {
        return const_cast<FeedEngine*>(this)->at(name);
    }
    std::vector<Feed*> all() {
        std::vector<Feed*> out;
        std::shared_lock<std::shared_mutex> lock(mapMu_);
        for (auto& [_, feed] : feeds_)
            out.push_back(&feed);
        return out;
    }

    mutable std::shared_mutex mapMu_;  // the map, not the feeds: those stay put
    std::map<std::string, Feed> feeds_;
    mutable std::shared_mutex defsMu_;  // all of these: agents are built and changed while others run
    std::map<std::string, std::pair<std::string, std::string>> defs_;  // name → feed.yml, its text
    std::map<std::string, std::vector<ManifestFeedTool>> manifestFeedTools_;
    std::map<std::string, std::string> feedInputSchemas_;
    std::map<std::string, std::string> feedOutputSchemas_;
    std::map<std::string, std::string> feedInputTypes_;
    std::map<std::string, std::string> feedTextParams_;

    // ── Script execution helpers (kept for manifest loading) ──

    // Shared substrate for running feed scripts. All feed-side process
    // invocations go through this so per-call env, timeout, output caps,
    // and exit status are consistent across polls and tool calls.
    static process::Result runFeedScript(const std::string& runtime,
                                          const std::filesystem::path& entrypoint,
                                          std::map<std::string, std::string> extraEnv = {},
                                          int timeoutMs = 30000) {
        process::Spec spec;
        spec.shell = true;
        spec.command = runtimeCommand(runtime, entrypoint.string());
        spec.env = std::move(extraEnv);
        spec.timeoutMs = timeoutMs;
        spec.maxStdout = 1024 * 1024;
        spec.maxStderr = 64 * 1024;
        return process::run(spec);
    }

    // Feed poll view: returns trimmed stdout text. Empty string on timeout
    // (caller decides whether empty means "no data" or "error"). The child
    // sees the env additions but the parent process env is not mutated.
    // One run of a feed script. A JSON object is the feed's data and its keys
    // the summary; a JSON list is data too; anything else is text. CALL_TOOL
    // names the helper a script can use to call tools.
    static FeedResult pollScript(const std::string& name, const std::string& runtime,
                                 const std::filesystem::path& script,
                                 const std::string& callToolPath, bool allowEmpty,
                                 const Json::Value& params) {
        std::map<std::string, std::string> env;
        if (!params.empty())
            env["FEED_PARAMS"] = Feed::compact(params);
        if (!callToolPath.empty())
            env["CALL_TOOL"] = callToolPath;
        const process::Result pr = runFeedScript(runtime, script, std::move(env));
        auto trimmed = [](std::string s) {
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r'))
                s.pop_back();
            return s;
        };
        const std::string out = trimmed(pr.stdoutText);
        if (pr.timedOut)
            return {name, "feed script timed out", "{}", false};
        if (!pr.success()) {
            std::string err = trimmed(pr.stderrText);
            if (err.size() > 600)
                err = "..." + err.substr(err.size() - 600);
            return {name, "feed script failed" + (err.empty() ? std::string() : ": " + err), "{}", false};
        }
        if (out.empty())
            return allowEmpty ? FeedResult{name, "", "{}", true}
                              : FeedResult{name,
                                           "feed script returned empty output (set allow_empty: "
                                           "true to allow)",
                                           "{}", false};
        Json::Value p;
        Json::CharReaderBuilder r;
        r["failIfExtra"] = true;
        std::string errs;
        std::istringstream ss(out);
        if (!Json::parseFromStream(r, ss, &p, &errs) || !(p.isObject() || p.isArray())) {
            Json::StreamWriterBuilder w;
            w["indentation"] = "";
            return {name, out, Json::writeString(w, Json::Value(out)), true};
        }
        if (p.isArray())
            return {name, out, out, true};
        std::ostringstream sum;
        for (const auto& key : p.getMemberNames()) {
            if (sum.tellp() > 0)
                sum << "\n";
            Json::StreamWriterBuilder w;
            w["indentation"] = "";
            sum << key << ": " << (p[key].isString() ? p[key].asString() : Json::writeString(w, p[key]));
        }
        return {name, sum.str(), out, true};
    }

    // Feed tool view: passes params as FEED_TOOL_PARAMS env, parses stdout
    // as JSON when possible, otherwise returns it as raw `output`. Exit
    // status drives `success` and `error`. Timeout becomes a clean error
    // (no global setenv; no env leak between calls).
    static Json::Value runFeedTool(const std::string& toolName,
                                    const std::string& runtime,
                                    const std::filesystem::path& entrypoint,
                                    const Json::Value& params,
                                    int timeoutMs = 30000) {
        Json::StreamWriterBuilder w;
        w["indentation"] = "";
        std::map<std::string, std::string> env;
        env["FEED_TOOL_PARAMS"] = Json::writeString(w, params);

        process::Result pr = runFeedScript(runtime, entrypoint, std::move(env), timeoutMs);

        Json::Value result;
        if (pr.timedOut) {
            result["success"] = false;
            result["error"] = "feed tool timed out: " + toolName;
            return result;
        }

        std::string out = pr.stdoutText;
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r'))
            out.pop_back();

        Json::CharReaderBuilder reader;
        std::string errs;
        std::istringstream ss(out);
        Json::Value parsed;
        if (Json::parseFromStream(reader, ss, &parsed, &errs)) {
            if (!parsed.isMember("success"))
                parsed["success"] = (pr.exitCode == 0);
            if (pr.exitCode != 0 && !parsed.isMember("error"))
                parsed["error"] = "tool exit code " + std::to_string(pr.exitCode);
            return parsed;
        }

        result["success"] = (pr.exitCode == 0);
        result["output"] = out;
        if (pr.stdoutTruncated)
            result["stdout_truncated"] = true;
        if (pr.exitCode != 0)
            result["error"] = "tool exit code " + std::to_string(pr.exitCode);
        return result;
    }

    static bool ensureBuilt(const std::string& command, const std::string& cwd,
                            const std::string& output) {
        if (command.empty())
            return true;
        if (!output.empty() && std::filesystem::exists(output))
            return true;
        process::Spec spec;
        spec.shell = true;
        spec.command = command;
        spec.cwd = cwd;
        spec.timeoutMs = 120000;
        spec.maxStdout = 64 * 1024;
        spec.maxStderr = 64 * 1024;
        process::Result pr = process::run(spec);
        return pr.success() && (output.empty() || std::filesystem::exists(output));
    }

    static std::string runtimeCommand(const std::string& runtime, const std::string& entrypoint) {
        std::string rt = runtime.empty() ? "python3" : runtime;
        std::string ep = shellEscape(entrypoint);
        if (rt == "process" || rt == "binary" || rt == "exec" || rt == "direct")
            return ep;
        if (rt == "python")
            rt = "python3";
        return rt + " " + ep;
    }

    static std::string shellEscape(const std::string& input) {
        std::string out(1, '\'');
        for (char c : input) {
            if (c == '\'')
                out += "'\\''";
            else
                out += c;
        }
        out += '\'';
        return out;
    }

    static std::string findCallTool() {
        // Look for call-tool binary in same directory as leviathan
        std::filesystem::path binDir = std::filesystem::canonical("/proc/self/exe").parent_path();
        std::filesystem::path callTool = binDir / "call-tool";
        if (std::filesystem::exists(callTool))
            return callTool.string();
        // Fallback: look in current directory
        if (std::filesystem::exists("./call-tool"))
            return "./call-tool";
        return "call-tool";  // hope it's in PATH
    }
};

// ── Register all built-in feeds as sovereign Feed objects ──
void registerFeeds();

}  // namespace leviathan::feeds
