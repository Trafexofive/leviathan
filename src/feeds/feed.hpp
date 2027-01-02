#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — Feed Sovereign Class
// Single-responsibility: a Feed owns its name, poll function, caching,
// manifest metadata, and result formatting.
// =============================================================================

#include <json/json.h>

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace leviathan::feeds {

// ── Feed result ──
struct FeedResult {
    std::string name;
    std::string summary;
    std::string json;
    bool ok = true;
};

// ── Poll function signatures ──
using FeedFn = std::function<FeedResult()>;

// What one poll gets to see.
struct FeedContext {
    Json::Value params;   // schema defaults, then the import's `with:`, then the caller's
    Json::Value agent;    // what context_status says about the asking agent; null without one
    Json::Value& memory;  // this feed's own notes, kept from poll to poll
    bool turn = false;    // polled for a turn; false when somebody asked for it
};
using FeedPollFn = std::function<FeedResult(const FeedContext&)>;

// ── Feed tool handler signature — receives params (Json::Value), returns
// a result (Json::Value). Used to reconfigure the feed resource itself
// (pin/unpin, watchdog url list, etc.) — distinct from a poll.
using FeedToolFn = std::function<Json::Value(const Json::Value&)>;
class Feed;
// The same for a tool that works on the feed it was called on.
using FeedSelfToolFn = std::function<Json::Value(const Json::Value&, Feed&)>;

// How an agent's import sets a feed up: `{use: watch, as: build_log, with: {…}}`.
struct FeedSetup {
    Json::Value with{Json::objectValue};
    int every = -1;             // seconds an answer stays good; -1 keeps the feed's own
    bool onlyChanges = false;   // show: changed
    size_t maxChars = 6000;     // what one turn may carry of it
    bool operator==(const FeedSetup& o) const {
        return with == o.with && every == o.every && onlyChanges == o.onlyChanges && maxChars == o.maxChars;
    }
};

// ── Feed tool descriptor — exposed to the model via the <feeds> prompt block
struct FeedToolSpec {
    std::string name;
    std::string description;
    std::string inputSchema;   // compact JSON schema
    std::string outputSchema;  // compact JSON schema
};

// ═══════════════════════════════════════════════════════════════════════════
// Feed — sovereign class for one feed source
// ═══════════════════════════════════════════════════════════════════════════
class Feed {
   public:
    // ── Constructors ──

    /// Default — creates an invalid feed
    Feed() = default;

    /// Construct with name + poll function
    Feed(const std::string& name, FeedFn pollFn) : Feed(name, ignoreContext(std::move(pollFn))) {
    }
    Feed(const std::string& name, FeedPollFn pollFn)
        : name_(name), label_(name), base_(name), pollFn_(std::move(pollFn)) {
    }

    /// Construct with name + poll function + initial poll
    Feed(const std::string& name, FeedFn pollFn, bool pollImmediate) : Feed(name, std::move(pollFn)) {
        if (pollImmediate) {
            refresh();
        }
    }

    // ── Move constructor/assignment ──
    Feed(Feed&& other) noexcept {
        *this = std::move(other);
    }

    Feed& operator=(Feed&& other) noexcept {
        if (this != &other) {
            name_ = std::move(other.name_);
            label_ = std::move(other.label_);
            base_ = std::move(other.base_);
            pollFn_ = std::move(other.pollFn_);
            latest_ = std::move(other.latest_);
            lastPoll_ = other.lastPoll_;
            intervalSecs_ = other.intervalSecs_;
            isolated_ = other.isolated_;
            remembers_ = other.remembers_;
            taken = other.taken;
            schema_ = std::move(other.schema_);
            setup_ = std::move(other.setup_);
            memory_ = std::move(other.memory_);
            tools_ = std::move(other.tools_);
            specs_ = std::move(other.specs_);
        }
        return *this;
    }

    // ── No copying (mutex-protected state) ──
    Feed(const Feed&) = delete;
    Feed& operator=(const Feed&) = delete;

    // ── Accessors ──

    const std::string& name() const noexcept {
        return name_;
    }
    /// What the model calls it: the import's `as`, or the name.
    const std::string& label() const noexcept {
        return label_;
    }
    /// The feed it was set up from.
    const std::string& base() const noexcept {
        return base_;
    }
    bool hasPollFn() const noexcept {
        return pollFn_ != nullptr;
    }
    bool isValid() const noexcept {
        return !name_.empty() && pollFn_ != nullptr;
    }

    // ── Setup ──

    /// JSON schema of the parameters. `default` fills in, `import_only: true`
    /// marks what an agent's import decides and the model may not.
    void setSchema(const std::string& schema) {
        Json::CharReaderBuilder r;
        std::string errs;
        std::istringstream ss(schema);
        schema_ = Json::Value();
        if (!schema.empty() && !Json::parseFromStream(r, ss, &schema_, &errs))
            schema_ = Json::Value();
    }

    const Json::Value& schema() const { return schema_; }

    void setDefault(const std::string& param, const Json::Value& value) {
        schema_["properties"][param]["default"] = value;
    }

    /// Why these parameters do not fit; empty when they do. Without declared
    /// properties anything fits.
    std::string refuse(const Json::Value& params, bool fromModel) const {
        const Json::Value& props = properties();
        if (!params.isObject() || props.empty())
            return {};
        for (const auto& key : params.getMemberNames()) {
            if (key == "action" && !props.isMember(key))
                continue;  // a workflow's feed step
            if (!props.isMember(key)) {
                std::string known;
                for (const auto& k : props.getMemberNames())
                    if (!fromModel || !props[k].get("import_only", false).asBool())
                        known += (known.empty() ? "" : ", ") + k;
                return "feed " + label_ + " has no parameter " + key +
                       (known.empty() ? std::string() : "; known: " + known);
            }
            if (fromModel && props[key].get("import_only", false).asBool())
                return "feed " + label_ + ": " + key + " is set where the agent imports the feed";
        }
        return {};
    }

    /// The schema the model gets: without what only an import may set.
    std::string modelSchema() const {
        Json::Value s = schema_;
        if (!s.isObject() || !s["properties"].isObject())
            return {};
        for (const auto& key : s["properties"].getMemberNames())
            if (s["properties"][key].get("import_only", false).asBool())
                s["properties"].removeMember(key);
        return s["properties"].empty() ? std::string() : compact(s);
    }

    void configure(FeedSetup setup) {
        setup_ = std::move(setup);
        if (setup_.every >= 0)
            intervalSecs_ = setup_.every;
    }
    const FeedSetup& setup() const { return setup_; }

    /// A feed that remembers what it said last belongs to one agent.
    void setRemembers(bool v) { remembers_ = v; }
    bool remembers() const { return remembers_; }

    /// Taken by an agent, and forgetful again once that agent is gone.
    bool taken = false;
    void forget() {
        std::lock_guard<std::mutex> one(pollMu_);
        memory_ = Json::Value(Json::objectValue);
        shownText_.clear();
        taken = false;
    }

    /// The manifest behind this feed changed: take over what it reads and how,
    /// keep what this agent set up and remembers. Waits for a running poll.
    void redefine(const Feed& fresh) {
        std::lock_guard<std::mutex> one(pollMu_);
        pollFn_ = fresh.pollFn_;
        schema_ = fresh.schema_;
        isolated_ = fresh.isolated_;
        {
            std::scoped_lock lock(toolsMu_, fresh.toolsMu_);
            tools_ = fresh.tools_;
        }
        {
            std::scoped_lock lock(specsMu_, fresh.specsMu_);
            specs_ = fresh.specs_;
        }
        std::lock_guard<std::mutex> lock(cacheMu_);
        if (setup_.every < 0) intervalSecs_ = fresh.intervalSecs_;
        latest_.reset();
        step_ = 0;
    }

    /// The same source under another name, with nothing polled yet.
    Feed derive(const std::string& name, const std::string& label, FeedSetup setup) const {
        Feed f(name, pollFn_);
        f.label_ = label;
        f.base_ = base_;
        f.intervalSecs_ = intervalSecs_;
        f.isolated_ = isolated_;
        f.remembers_ = remembers_;
        f.schema_ = schema_;
        {
            std::lock_guard<std::mutex> lock(toolsMu_);
            f.tools_ = tools_;
        }
        {
            std::lock_guard<std::mutex> lock(specsMu_);
            f.specs_ = specs_;
        }
        f.configure(std::move(setup));
        return f;
    }

    // ── Polling ──

    /// Poll the feed, update cache, return result. `given` goes over the
    /// parameters it was set up with. An answer to a one-off question is not
    /// kept: the next turn must not show it as the feed's own. `step` names the
    /// turn it is polled for, 0 when somebody asked.
    FeedResult poll(const Json::Value& given = {}, const Json::Value& agent = {}, size_t step = 0) {
        std::lock_guard<std::mutex> one(pollMu_);
        FeedResult r;
        r.name = label_;
        if (!pollFn_) {
            r.ok = false;
            r.summary = "no poll function";
            return r;
        }
        FeedContext ctx{merged(given), agent, memory_, step != 0};
        try {
            r = pollFn_(ctx);
        } catch (const std::exception& e) {
            r = {label_, std::string("poll error: ") + e.what(), "{}", false};
        } catch (...) {
            r = {label_, "poll error: unknown", "{}", false};
        }
        r.name = label_;

        if (!given.isObject() || given.empty()) {
            std::lock_guard<std::mutex> lock(cacheMu_);
            latest_ = r;
            lastPoll_ = std::chrono::steady_clock::now();
            if (step)
                step_ = step;
        }

        return r;
    }

    /// What a turn shows of an answer. `step` names the turn: asking twice for
    /// one turn gives the same text.
    std::string render(const FeedResult& r, size_t step) {
        std::lock_guard<std::mutex> one(pollMu_);
        std::string text = r.summary;
        if (setup_.maxChars > 0 && text.size() > setup_.maxChars) {
            size_t cut = setup_.maxChars;
            while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
                --cut;
            text = text.substr(0, cut) + "\n… " + std::to_string(text.size() - cut) + " more characters";
        }
        if (!setup_.onlyChanges || text.empty())
            return text;
        if (text == shownText_ && step != shownStep_)
            return "unchanged; ask this feed to read it again";
        shownText_ = text;
        shownStep_ = step;
        return text;
    }

    /// Get cached result (if available), otherwise poll
    FeedResult get() {
        {
            std::lock_guard<std::mutex> lock(cacheMu_);
            if (latest_.has_value()) {
                return latest_.value();
            }
        }
        return poll();
    }

    /// Poll and cache fresh data
    FeedResult refresh() {
        return poll();
    }

    /// Get cached result without polling (returns empty if never polled)
    FeedResult cached() const {
        std::lock_guard<std::mutex> lock(cacheMu_);
        if (latest_.has_value())
            return latest_.value();
        return {label_, "", "{}", false};
    }

    // ── Tools — reconfigure the feed resource itself (pin/unpin, watchdog, …) ──

    /// Register a tool handler. Multiple tools per feed are allowed.
    void registerTool(const std::string& name, FeedToolFn handler) {
        std::lock_guard<std::mutex> lock(toolsMu_);
        tools_[name] = [fn = std::move(handler)](const Json::Value& p, Feed&) { return fn(p); };
    }
    void registerTool(const std::string& name, FeedSelfToolFn handler) {
        std::lock_guard<std::mutex> lock(toolsMu_);
        tools_[name] = std::move(handler);
    }

    /// Register a tool descriptor (prompt-side metadata only).
    void registerToolSpec(const FeedToolSpec& spec) {
        std::lock_guard<std::mutex> lock(specsMu_);
        specs_[spec.name] = spec;
    }

    /// Check if a tool is registered.
    bool hasTool(const std::string& name) const {
        std::lock_guard<std::mutex> lock(toolsMu_);
        return tools_.count(name) > 0;
    }

    /// Call a tool. Returns {success, output, error} Json::Value.
    Json::Value callTool(const std::string& name, const Json::Value& params) {
        FeedSelfToolFn fn;
        {
            std::lock_guard<std::mutex> lock(toolsMu_);
            auto it = tools_.find(name);
            if (it == tools_.end()) {
                Json::Value err;
                err["success"] = false;
                err["error"] = "feed " + label_ + " has no tool " + name;
                return err;
            }
            fn = it->second;
        }
        Json::Value result;
        try {
            result = fn(params, *this);
        } catch (const std::exception& e) {
            result["success"] = false;
            result["error"] = std::string("tool threw: ") + e.what();
        } catch (...) {
            result["success"] = false;
            result["error"] = "tool threw: unknown";
        }
        if (!result.isMember("success"))
            result["success"] = true;
        return result;
    }

    /// List registered tool specs (prompt-side metadata).
    std::vector<FeedToolSpec> toolSpecs() const {
        std::lock_guard<std::mutex> lock(specsMu_);
        std::vector<FeedToolSpec> out;
        out.reserve(specs_.size());
        for (const auto& [_, s] : specs_)
            out.push_back(s);
        return out;
    }

    /// Check if cache is fresh (polled within N seconds)
    bool isFresh(int maxAgeSecs = 5) const {
        std::lock_guard<std::mutex> lock(cacheMu_);
        if (!latest_.has_value())
            return false;
        auto age = std::chrono::steady_clock::now() - lastPoll_;
        return std::chrono::duration_cast<std::chrono::seconds>(age).count() < maxAgeSecs;
    }

    /// How long an answer stays good (interval_secs); 0 polls every turn.
    void setInterval(int secs) { intervalSecs_ = secs; }
    /// Due for this turn: the interval has passed, and the turn has no answer yet.
    bool due(size_t step = 0) const {
        {
            std::lock_guard<std::mutex> lock(cacheMu_);
            if (step && step == step_ && latest_)
                return false;
        }
        return intervalSecs_ <= 0 || !isFresh(intervalSecs_);
    }

    /// A feed that runs as its own process can be polled next to others.
    void setIsolated(bool v) { isolated_ = v; }
    bool isolated() const { return isolated_; }

    /// Clear the cache (forces next get() to poll)
    void clearCache() {
        std::lock_guard<std::mutex> lock(cacheMu_);
        latest_.reset();
    }

    // ── Formatting ──

    /// Format feed result into a Markdown snippet for prompt injection
    std::string formatForPrompt() const {
        std::lock_guard<std::mutex> lock(cacheMu_);
        if (!latest_.has_value() || !latest_->ok)
            return {};
        std::ostringstream ss;
        ss << "### " << name_ << "\n";
        if (!latest_->summary.empty())
            ss << latest_->summary << "\n";
        return ss.str();
    }

    /// Full result as JSON
    Json::Value toJson() const {
        std::lock_guard<std::mutex> lock(cacheMu_);
        Json::Value j;
        j["name"] = name_;
        if (!latest_.has_value()) {
            j["ok"] = false;
            j["summary"] = "not polled yet";
            return j;
        }
        j["ok"] = latest_->ok;
        j["summary"] = latest_->summary;
        // Parse and embed json field
        if (!latest_->json.empty()) {
            Json::Value parsed;
            Json::CharReaderBuilder r;
            std::string errs;
            std::istringstream ss(latest_->json);
            if (Json::parseFromStream(r, ss, &parsed, &errs)) {
                j["data"] = parsed;
            }
        }
        return j;
    }

    static std::string compact(const Json::Value& v) {
        Json::StreamWriterBuilder w;
        w["indentation"] = "";
        w["emitUTF8"] = true;
        return Json::writeString(w, v);
    }

   private:
    static FeedPollFn ignoreContext(FeedFn fn) {
        if (!fn)
            return nullptr;
        return [fn = std::move(fn)](const FeedContext&) { return fn(); };
    }

    const Json::Value& properties() const {
        static const Json::Value none(Json::objectValue);
        const Json::Value& p = schema_.isObject() ? schema_["properties"] : none;
        return p.isObject() ? p : none;
    }

    Json::Value merged(const Json::Value& given) const {
        Json::Value out(Json::objectValue);
        const Json::Value& props = properties();
        for (const auto& key : props.getMemberNames())
            if (props[key].isObject() && props[key].isMember("default"))
                out[key] = props[key]["default"];
        for (const Json::Value* layer : {&setup_.with, &given})
            if (layer->isObject())
                for (const auto& key : layer->getMemberNames())
                    out[key] = (*layer)[key];
        return out;
    }

    std::string name_;
    std::string label_;
    std::string base_;
    FeedPollFn pollFn_;
    Json::Value schema_;
    FeedSetup setup_;
    bool remembers_ = false;

    std::mutex pollMu_;  // one poll at a time: memory_ and what was shown last
    Json::Value memory_{Json::objectValue};
    std::string shownText_;
    size_t shownStep_ = 0;
    size_t step_ = 0;  // the turn latest_ was polled for

    mutable std::mutex cacheMu_;
    std::optional<FeedResult> latest_;
    std::chrono::steady_clock::time_point lastPoll_;
    int intervalSecs_ = 0;
    bool isolated_ = false;

    mutable std::mutex toolsMu_;
    std::map<std::string, FeedSelfToolFn> tools_;

    mutable std::mutex specsMu_;
    std::map<std::string, FeedToolSpec> specs_;
};

}  // namespace leviathan::feeds
