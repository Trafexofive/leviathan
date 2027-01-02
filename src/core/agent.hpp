#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — Agent Runtime
// The core agent loop: prompt → LLM → parse → dispatch → loop
// =============================================================================

#include <json/json.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../core/provider.hpp"
#include "../economy/compaction.hpp"
#include "../manifest/manifest_check.hpp"
#include "file_trail.hpp"
#include "history_log.hpp"
#include "protocol_log.hpp"
#include "../core/run_control.hpp"
#include "../core/types.hpp"
#include "cost.hpp"
#include "../protocol/events.hpp"  // ProtocolEvent* PODs (foundation F1)
#include "../protocol/parser.hpp"
#include "../sandbox/policy.hpp"
#include "../session/manager.hpp"
#include "../tools/registry.hpp"
#include "../workflows/workflow.hpp"  // WorkflowResult (handleWorkflowDelegate)

namespace leviathan {

namespace dispatch { class ActionDispatcher; }
struct TurnEmitter;

// ProtocolAction / ProtocolResult / ProtocolEventKind / ProtocolEvent:
// defined in protocol/events.hpp (included above). Agent remains the runtime.

// Mutable stream state for one runLoop iteration (onEvent + post-stream).
struct ProtocolStreamState {
    std::string llmOutput;
    std::string actionTranscriptOutput;
    bool taskComplete = false;
    bool nonFinalProtocolRetry = false;
    std::string thoughtRawBuf;
    size_t thoughtEventIdx = static_cast<size_t>(-1);
    size_t runEpochStart = 0;
    // Once a thought segment is classified as symbol-dump / pure noise, stop
    // re-scanning and re-publishing on every token (O(n²) stall under nm floods).
    bool thoughtDroppedAsNoise = false;
};

// One generateStream retry budget (primary then fallback). Owned by runLoop.
struct StreamAttempt {
    ProtocolStreamState* st = nullptr;
    protocol::Parser* parser = nullptr;
    ChatMessages* msgs = nullptr;
    TurnEmitter* emit = nullptr;
    std::string* iterationRawOutput = nullptr;
    std::string* iterationRuntimeOutput = nullptr;
    std::string* rawOutput = nullptr;
    std::string* fullResponse = nullptr;
    size_t runEpochStart = 0;
    ILlmProvider::StreamStats stats;
    int attempt = 0;
    int maxAttempts = 1;
    bool aborted = false;
    // True when THIS generate was cut because native thinking dictated
    // tools as prose (no <action>). runLoop injects TOOL_PLAN harness.
    bool toolPlanCut = false;
};

// ── Pending tool execution (threaded popen, streams output live) ──
struct AgentPlanSubItem {
    std::string text;
    std::string status = "todo";
};

struct AgentPlanStep {
    std::string text;
    std::string status = "todo";
    std::vector<AgentPlanSubItem> subs;
};

struct AgentPlanState {
    std::string title;
    std::string summary;
    std::vector<AgentPlanStep> steps;
};

class Agent {
   public:
    Agent(AgentConfig cfg, LlmProviderPtr provider);
    ~Agent() { dropFeeds(); }

    // ---- Execution ----
    // source/sourceName let sub-agents label history as User vs Parent(agent).
    std::string prompt(const std::string& input, const std::string& sessionId = "",
                       bool ephemeral = false,
                       PromptSource source = PromptSource::Human,
                       const std::string& sourceName = "");
    std::string prompt(const std::string& input, StreamCallback onToken,
                       const std::string& sessionId = "", bool ephemeral = false,
                       PromptSource source = PromptSource::Human,
                       const std::string& sourceName = "");

    // Read-only snapshot of an agent (self or via parent inspect action).
    Json::Value inspectContext(int lastN = 20) const;

    // ---- Modes ----
    void setRaw(bool v) {
        raw_ = v;
    }
    void setVerbose(bool v) {
        verbose_ = v;
    }
    void setDevMode(bool v) {
        devMode_ = v;
        if (v) {
            // File dumps only (iterations.md / raw.md under .leviathan/dev).
            // NEVER auto-enable verbose_/raw_ — those print full prompts to
            // stderr and destroy the alt-screen TUI (looks like mashed text,
            // prompt leakage, overlapping blocks). Use -V / --raw explicitly
            // when you want terminal dumps (non-TUI).
            env_["__DEBUG_MODE__"] = "true";
            env_["__DEV_MODE__"] = "true";
        }
    }

    // TUI owns the terminal — suppress all agent std::cerr chatter.
    void setSilenceTerminal(bool v) { silenceTerminal_ = v; }
    bool silenceTerminal() const { return silenceTerminal_; }
    bool devMode() const { return devMode_; }
    // Last directory written by dumpSessionArtifacts (empty if none).
    const std::string& lastDevDumpDir() const { return lastDevDumpDir_; }
    // force=true writes dumps regardless of verbose/raw/dev_mode (slash /export-dump).
    void dumpSessionArtifacts(bool force = false) const;

    // ---- Output ────
    const std::string& rawLlOutput() const {
        return rawLlOutput_;
    }
    const std::string& responseOutput() const {
        return responseOutput_;
    }
    // Current agent-loop generation (1..cap) while prompt() is running; 0 idle.
    int liveIteration() const {
        return liveIteration_.load(std::memory_order_relaxed);
    }
    // Last generation this prompt() reached (survives idle; 0 never ran).
    int lastIteration() const {
        return lastLiveIteration_.load(std::memory_order_relaxed);
    }
    const std::string& thoughtOutput() const {
        return thoughtOutput_;
    }
    const std::string& lastPrompt() const {
        return lastPrompt_;
    }
    const std::vector<std::string>& iterationPrompts() const {
        return iterationPrompts_;
    }
    const std::vector<std::string>& iterationOutputs() const {
        return iterationOutputs_;
    }
    const std::vector<ProtocolAction>& protocolActions() const {
        return protocolActions_;
    }
    const std::vector<ProtocolResult>& protocolResults() const {
        return protocolResults_;
    }
    // Full multi-prompt transcript for this agent instance (User/Parent/Agent/System).
    // Survives across prompt() calls so sub-agent continuity is inspectable.
    // Same-thread reads only: prompt() may be growing it on another thread.
    const std::vector<std::string>& history() const { return history_.lines(); }
    // What the UI and the server read, safe while a turn runs.
    std::shared_ptr<const std::vector<std::string>> historySnapshot() const { return history_.snapshot(); }
    size_t historyCount() const { return history_.count(); }
    // Block-operator history editing (undo/redo snapshots, delete/move).
    void replaceHistory(std::vector<std::string> h) { history_ = std::move(h); }
    // Exact messages[] the provider would receive for ctx (no side effects
    // beyond what a real iteration does). Used by /prompts-style views and
    // the cache-contract regression test.
    ChatMessages previewChatPrompt(const AgentContext& ctx) const { return buildChatPrompt(ctx); }

    // Vet-fix: pre-seed history_ with a user prompt so the next saveSession
    // call lands at least one record. submitComposer invokes this so a TUI
    // that aborts between the user's keystroke and runAgentTurn's first
    // iteration still backs the typed text to disk. Idempotent: prompt()
    // detects the trailing-equal User: line and skips its own push.
    void seedUserPrompt(const std::string& text) {
        history_.push_back("User: " + text);
    }

    // Inject a System context line (shell escape results, operator notes).
    // Model-visible next turn; survives compaction as Chrome-adjacent context.
    void seedSystemLine(const std::string& text) {
        history_.push_back("System: " + text);
    }

    // Operator steering while a turn is live. Buffered and injected at the
    // soonest safe boundary (between loop iterations). Thread-safe.
    void queueSteer(std::string text) {
        if (text.empty()) return;
        std::lock_guard<std::mutex> lock(steerMu_);
        if (!pendingSteer_.empty()) pendingSteer_ += "\n\n";
        pendingSteer_ += std::move(text);
    }
    bool hasPendingSteer() const {
        std::lock_guard<std::mutex> lock(steerMu_);
        return !pendingSteer_.empty();
    }
    std::string takeSteer() {
        std::lock_guard<std::mutex> lock(steerMu_);
        std::string out;
        out.swap(pendingSteer_);
        return out;
    }

    std::vector<ProtocolEvent> protocolEvents() const {
        return protocol_.snapshot();
    }

    // Threaded tool execution: harvest completed tools, push results to protocolResults_

    // ---- Session ----
    void loadSession(const std::string& id);
    void saveSession(const std::string& id);
    void loadStateCheckpoint(const std::string& sessionId);
    void saveStateCheckpoint(const std::string& sessionId) const;
    void clearHistory();
    void undoLastInteraction();
    // Chat powers: drop the last user exchange from history + events.
    bool popLastExchange();
    // ToolScene entry: dispatch by name+params (context tools included).
    Json::Value executeToolByName(const std::string& name, const Json::Value& params);
    // Fleet status: one row per registered child (name/busy/provider/model/
    // history size). Busy is probed with try_lock — never blocks a runner.
    Json::Value fleetStatus();
    // Sub-agent action path (also exercised by delegate tests: prompt/list/
    // status/steer/cancel ops without needing a model call).
    Json::Value handleAgentDelegate(AgentContext& ctx,
                                    const protocol::ParsedAction& action,
                                    const std::string& instruction);
    // Per-spawn ephemeral child: same manifest scope as the named
    // sub-agent, but a fresh Agent object with an overridden engine.
    // Lets one fan-out mix models (e.g. free tier for scouts) without
    // mutating the shared registered child. No prompt() here — no model
    // call — so this is unit-testable without a provider round-trip.
    std::shared_ptr<Agent> buildEphemeralChild(const std::string& agentName,
                                               const std::string& model,
                                               const std::string& provider,
                                               std::string& err);

    // ---- Tool management ----
    void addTool(tools::Tool tool);
    void dropFeeds();
    // The feed this agent knows by that name (an import can rename one).
    std::string feedKey(const std::string& label) const;
    void addFeed(const std::string& name) {
        feeds_.insert(name);
    }
    std::vector<std::string> feedNames() const {
        return std::vector<std::string>(feeds_.begin(), feeds_.end());
    }
    void addRelic(const std::string& name) {
        relics_.insert(name);
    }
    std::vector<std::string> relicNames() const {
        return std::vector<std::string>(relics_.begin(), relics_.end());
    }

    void setAskToolHandler(std::function<Json::Value(const Json::Value& params)> handler) {
        askToolHandler_ = std::move(handler);
    }

    // Vet-fix: forward a retry observer through the provider AND through the
    // empty-response loop in prompt(). Wire one callback at the bridge
    // boundary (runAgentTurn) and both retry flavors get the same hook.
    void setRetryHandler(RetryCallback handler) {
        retryHandler_ = std::move(handler);
        if (provider_) provider_->setRetryCallback(retryHandler_);
    }

    // ---- Context management (pin / peek / unpin) ----
    // A pinned file lives in the system prompt indefinitely until unpin.
    // A peek file lives in the system prompt for `cycles` iterations, then evicts.
    // Path keys are canonicalised so `./x.cpp`, `x.cpp`, `src/../x.cpp` are equivalent.
    Json::Value contextPin(const std::string& path, bool force = false);
    Json::Value contextPeek(const std::string& path, int cycles = 1, bool force = false);
    Json::Value contextUnpin(const std::string& path);
    Json::Value contextStatus() const;
    Json::Value contextCompact(const Json::Value& params);
    Json::Value planTodo(const Json::Value& params);
    Json::Value applyPatch(const Json::Value& params);
    Json::Value contextYank(const Json::Value& params);
    Json::Value manifestSelf(const Json::Value& params);
    Json::Value manifestVcs(const Json::Value& params);
    Json::Value manifestReload(const Json::Value& params);
    std::string renderPlanXml() const;
    void tickContextCycles();                // called at end of each iteration
    Json::Value contextSnapshot() const;     // for debugging / introspection
    std::string renderSystemPrompt() const;  // testing hook — no LLM call
    Json::Value stateCheckpointJson() const;
    void loadStateCheckpointJson(const Json::Value& root);
    static constexpr size_t kContextSizeLimit = 65536;  // 64 KB per entry; override via force=true

    void removeTool(const std::string& name);
    Json::Value toggleBuiltin(const Json::Value& params, bool enable);
    int reloadManifests(bool backup);

    // ---- Following the manifest (agent_live.cpp) ----
    // An agent notices when a file it was made of changes: its agent.yml, its
    // prompts, and the manifests of the tools, feeds, relics, skills and
    // workflows it imports. A change that loads goes live whole, between two
    // steps; one that does not leaves the agent as it was and says which line.
    enum class ManifestPoll { Same, Waiting, Applied, Refused };
    struct ManifestNews {
        uint64_t seq = 0;  // moves when there is something to tell
        ManifestPoll state = ManifestPoll::Same;
        std::vector<std::string> changes;   // what went live, in words
        std::vector<ManifestIssue> issues;  // why the files on disk do not run
        std::string line() const;           // all of it in one line
    };
    // Called once the agent is loaded. `whole`: it also loads agents and workflows.
    void followManifest(bool whole);
    // From outside, while idle: does nothing during a run, which looks for
    // itself between steps. `settle` is the run's own way to call it, and waits
    // out a file that is being written. `force`: load again even when nothing
    // changed.
    ManifestPoll pollManifest(bool settle = false, bool force = false);
    void pollSubAgents();  // the idle ones
    ManifestNews manifestNews() const;
    // The same, once: false when this was asked for since the last news.
    bool takeManifestNews(ManifestNews& out);
    // The text of a followed file as it last ran; false when it is not one.
    bool manifestGood(const std::string& path, std::string& text) const;
    bool keepSubAgent(const std::string& manifestPath);
    // Where a change is put in place. An interface that reads the agent from
    // another thread runs it there, so that it never sees half of one. The
    // function may also refuse (false), and the change waits.
    using SafePoint = std::function<bool(const std::function<void()>&)>;
    static void setSafePoint(SafePoint f);
    void saveSessionTools();
    void loadSessionTools();
    bool hasTool(const std::string& name) const;
    std::vector<std::string> toolNames() const;
    const tools::Tool* findTool(const std::string& name) const;

    // ---- Sub-agents ----
    void addSubAgent(std::shared_ptr<Agent> agent);
    void removeSubAgent(const std::string& name);
    bool hasSubAgent(const std::string& name) const;
    Agent* getSubAgent(const std::string& name) const;
    void requestStop(RunStopKind k = RunStopKind::Operator);
    RunControl& runControl() { return runControl_; }
    // Files this agent and its children have written; the app clears it per turn.
    FileTrail& fileTrail() { return fileTrail_; }
    const RunControl& runControl() const { return runControl_; }
    void restorePrimaryIfFallback();
    std::vector<std::string> subAgentNames() const {
        std::vector<std::string> names;
        for (const auto& [name, _] : subAgents_)
            names.push_back(name);
        return names;
    }
    LlmProviderPtr provider() const { return provider_; }

    // Compaction UI / child fold-up (see compaction.hpp).
    const std::string& lastCompactNote() const { return lastCompactNote_; }
    int64_t lastCompactWallMs() const { return lastCompactWallMs_; }
    // Non-destructive: true for ~8s after a compact fires (footer badge).
    bool compactBadgeActive(int64_t nowMs) const {
        if (lastCompactWallMs_ <= 0 || nowMs <= 0) return false;
        return (nowMs - lastCompactWallMs_) < 8000;
    }
    std::string takeCompactUiPending() const {
        std::string s = lastCompactUiPending_;
        lastCompactUiPending_.clear();
        return s;
    }
    std::string lastEconomyCode() const { return lastEconomyCode_.load(std::memory_order_relaxed); }
    // Public so parent can fold child history after delegate return.
    void compactHistoryInPlaceIfConfigured();
    // 0-LLM trim then compaction. Persists truncates into history_ (not just drops).
    // force=true skips shouldTrigger (child fold-up / end-of-turn).
    bool applyCtxEconomyInPlace(int iteration = 0, bool force = false,
                                const std::string& sessionId = "") const;
    int estimatedPromptTokens() const;

    // Test seam: override failover tier provider construction (alt/fallback/
    // primary-revisit) so scripted end-to-end tests can exercise the ring.
    using FailoverProviderFactory =
        std::function<LlmProviderPtr(const std::string&, const std::string&)>;
    void setFailoverProviderFactory(FailoverProviderFactory f) {
        failoverProviderFactory_ = std::move(f);
    }
    LlmProviderPtr makeFailoverProvider(const std::string& provider,
                                        const std::string& model);

    // Hot-swap cognitive engine (slash /model). Keeps history/tools/session.
    void setProvider(LlmProviderPtr p, std::string providerName, std::string modelName) {
        if (!p) return;
        provider_ = std::move(p);
        if (!providerName.empty()) config_.provider = std::move(providerName);
        if (!modelName.empty()) {
            config_.model = modelName;
            provider_->setModel(config_.model);
        } else if (!config_.model.empty()) {
            provider_->setModel(config_.model);
        }
        provider_->setTemperature(config_.temperature);
        provider_->setThinkingLevel(config_.thinkingLevel);
        if (!lastCacheKey_.empty()) provider_->setPromptCacheKey(lastCacheKey_);
        provider_->setMaxTokens(config_.maxTokens > 0 ? config_.maxTokens
                                                      : provider_->getMaxTokens());
        if (retryHandler_) provider_->setRetryCallback(retryHandler_);
        if (silenceTerminal_) provider_->setQuietLogs(true);
        applyProviderRetryPolicy(config_.primaryRetry);
    }
    // Apply global provider retry defaults layered with a tier override to the
    // active provider (network/HTTP retry loop).
    void applyProviderRetryPolicy(const RetryOverride& ov);
    void setModelName(const std::string& modelName) {
        if (modelName.empty() || !provider_) return;
        config_.model = modelName;
        provider_->setModel(modelName);
    }

    // ── Live model / context knobs (slash commands) ─────────────────
    // These mutate the live AgentConfig; manifest persistence is NOT written
    // back to agent.yml (documented gap in docs/COMMANDS.md).
    void setThinkingLevel(const std::string& level) {
        config_.thinkingLevel = level == "off" ? std::string() : level;
        if (provider_) provider_->setThinkingLevel(level);
    }
    void setMaxTokens(int n) {
        config_.maxTokens = n > 0 ? n : 0;
        if (provider_ && n > 0) provider_->setMaxTokens(n);
    }
    void setTemperature(double t) {
        config_.temperature = t;
        if (provider_) provider_->setTemperature(t);
    }
    void setTrimEnabled(bool on) {
        config_.trim.configured = true;
        config_.trim.enabled = on;
    }
    void setTrimFilterEnabled(bool on) {
        config_.trim.configured = true;
        config_.trim.enabled = true;
        config_.trim.filterEnabled = on;
    }
    void setTrimTailCap(int n) {
        config_.trim.configured = true;
        config_.trim.tailCap = n > 0 ? n : 0;
    }
    void setCompactionProfile(const std::string& profile) {
        config_.compaction.configured = true;
        config_.compaction.profile = profile;
        config_.compaction.enabled = !profile.empty() && profile != "none";
        if (config_.compaction.enabled) compaction::applyProfile(config_.compaction);
    }
    void setCompactionEnabled(bool on) {
        config_.compaction.configured = true;
        config_.compaction.enabled = on;
        if (on && !config_.compaction.profile.empty())
            compaction::applyProfile(config_.compaction);
    }
    // Pin arbitrary inline text (selection / /pin <text>) as a context entry.
    // Mirrors contextPin's response shape; keyed by label + content hash.
    Json::Value contextPinText(const std::string& label, const std::string& content,
                               bool force = false) {
        Json::Value r;
        if (content.empty()) {
            r["success"] = false;
            r["error"] = "empty content";
            return r;
        }
        if (!force && content.size() > kContextSizeLimit) {
            r["success"] = false;
            r["error"] = "size " + std::to_string(content.size()) + " exceeds limit " +
                          std::to_string(kContextSizeLimit) + " (override with force: true)";
            return r;
        }
        const std::string key =
            "inline:" + (label.empty() ? std::string("text") : label) + ":" +
            std::to_string(std::hash<std::string>{}(content));
        PinnedEntry e;
        e.displayPath = label.empty() ? key : label;
        e.content = content;
        e.bytes = content.size();
        peeking_.erase(key);
        pinned_[key] = std::move(e);
        r["success"] = true;
        r["path"] = pinned_[key].displayPath;
        r["bytes"] = static_cast<Json::UInt64>(pinned_[key].bytes);
        r["mode"] = "pinned";
        r["pinned_count"] = static_cast<int>(pinned_.size());
        r["peek_count"] = static_cast<int>(peeking_.size());
        return r;
    }

    // ---- Sandbox ----
    void setSandboxPolicy(const sandbox::SandboxPolicy& policy) {
        sandboxPolicy_ = policy;
    }
    const sandbox::SandboxPolicy& sandboxPolicy() const {
        return sandboxPolicy_;
    }

    // ---- Environment ----
    void setEnv(const std::string& key, const std::string& val);
    std::string getEnv(const std::string& key, const std::string& def = "") const;

    // ---- Accessors ----
    const AgentConfig& config() const {
        return config_;
    }
    void setActionTimeoutSec(int sec) {
        if (sec > 0)
            config_.actionTimeoutSec = sec;
    }
    void setIterationCap(int cap) {
        config_.iterationCap = cap;
    }
    void setContextRewrite(bool on) {
        config_.rewrite.enabled = on;
    }
    void setMaxCostUsd(double usd) {
        config_.maxCostUsd = usd > 0.0 ? usd : 0.0;
    }
    double sessionCostUsd() const { return sessionCostUsd_; }
    double maxCostUsd() const { return config_.maxCostUsd; }
    bool budgetExceeded() const { return budgetExceeded_; }
    // Why no further generation may be paid for; empty while there is money.
    std::string moneyCapReached() {
        if (config_.maxCostUsd > 0.0 && sessionCostUsd_ >= config_.maxCostUsd) {
            budgetExceeded_ = true;
            return "spent " + formatUsd(sessionCostUsd_) + " >= cap " + formatUsd(config_.maxCostUsd) +
                   " — money cap reached; turn stopped.";
        }
        if (appSpend().reached())
            return "all sessions together spent " + formatUsd(appSpend().usd) + " >= cap " +
                   formatUsd(appSpend().capUsd) + " — shared money cap reached; turn stopped.";
        return {};
    }
    // Empty when the last prompt() ended with an answer (final response,
    // final action, or policy-promoted text). Otherwise "origin: detail" of
    // the failure that ended the turn (provider_error, empty_response,
    // thought_stall, stop_no_final, ...). Headless exit code reads this.
    const std::string& lastTurnFailure() const { return lastTurnFailure_; }
    long long sessionPromptTokens() const { return sessionPromptTokens_; }
    long long sessionCompletionTokens() const { return sessionCompletionTokens_; }
    long long sessionCachedTokens() const { return sessionCachedTokens_; }
    long long sessionTotalTokens() const {
        return sessionPromptTokens_ + sessionCompletionTokens_;
    }
    // Accumulate one generation's usage (called by runLoop after stream).
    void recordUsage(const ILlmProvider::StreamStats& s) {
        if (s.promptTokens <= 0 && s.completionTokens <= 0 && s.cachedTokens <= 0) return;
        long long pt = std::max(0LL, s.promptTokens);
        long long ct = std::max(0LL, s.completionTokens);
        long long ca = std::max(0LL, s.cachedTokens);
        sessionPromptTokens_ += pt;
        sessionCompletionTokens_ += ct;
        sessionCachedTokens_ += ca;
        // Only the turn's own thread adds; the UI reads along.
        const double usd = estimateCostUsd(config_.provider, config_.model, pt, ct, ca);
        sessionCostUsd_ = sessionCostUsd_ + usd;
        appSpend().add(usd);
        if (config_.maxCostUsd > 0.0 && sessionCostUsd_ >= config_.maxCostUsd)
            budgetExceeded_ = true;
    }
    const std::string& name() const {
        return config_.name;
    }
    session::SessionManager& sessionMgr() {
        return sessionMgr_;
    }

    // Set the prompt handler for workflow human-in-the-loop steps.
    using HumanPromptHandler = std::function<std::string(const std::string&, const std::string&, int)>;
    void setHumanPromptHandler(HumanPromptHandler h) { humanPromptHandler_ = std::move(h); }
    HumanPromptHandler getHumanPromptHandler() const { return humanPromptHandler_; }

    // Set the checkpoint handler for workflow checkpoint steps.
    using CheckpointHandler = std::function<void(const std::string&, const Json::Value&)>;
    void setCheckpointHandler(CheckpointHandler h) { checkpointHandler_ = std::move(h); }
    CheckpointHandler getCheckpointHandler() const { return checkpointHandler_; }

   private:
    // Core loop
    std::string runLoop(AgentContext& ctx);
    workflows::WorkflowResult handleWorkflowDelegate(
        AgentContext& ctx, const std::string& workflowName, const Json::Value& params);
    Json::Value handleActionExecute(AgentContext& ctx, dispatch::ActionDispatcher& d,
                                    std::string& iterationRuntimeOutput,
                                    bool finalizationTurn,
                                    const protocol::ParsedAction& action);
    void publishCleanThought(ProtocolStreamState& st, const std::string& rawAppend);
    void steerIncompleteGeneration(AgentContext& ctx, const std::string& iterationRaw,
                                   int workCap, bool& incompleteNoted,
                                   std::string& lastSalvage);
    void handleProtocolEvent(AgentContext& ctx, ProtocolStreamState& st,
                             const protocol::TokenEvent& ev);
    void streamUntilSettled(AgentContext& ctx, StreamAttempt& a);

    // Prompt building
    ChatMessages buildChatPrompt(const AgentContext& ctx) const;
    std::string buildSystemPrompt(const AgentContext& ctx) const;
    void appendTranscriptMessages(const AgentContext& ctx, ChatMessages& out) const;
    std::string buildDynamicContextPrompt() const;
    // Free-rewrite mode: transcript messages into out, <open_files> returned.
    std::string appendRewrittenTranscript(const AgentContext& ctx, ChatMessages& out,
                                          size_t reservedTokens) const;
    // compaction.trigger.mid_turn: token triggers checked between generations.
    void compactMidTurnIfNeeded(const AgentContext& ctx);
    // Tool dispatch
    Json::Value dispatchTool(const protocol::ParsedAction& action, bool streamLive = false,
                             const std::function<void()>& nudge = {});
    // Live tool-output streaming: upsert a partial RESULT event for an action.
    void pushPartialToolResult(const std::string& id, const std::string& toolName,
                               const std::string& text);
    Json::Value dispatchAskTool(const Json::Value& params);
    Json::Value executeScriptTool(const tools::Tool& tool, const Json::Value& params);
    // Session-scoped dev dump dir (~/.leviathan/dev/<id>/). Creates parents.
    std::string devDumpDirectory() const;

    // Output sanitization
    static std::string sanitize(const std::string& output);

    // Members
    AgentConfig config_;
    LlmProviderPtr provider_;
    session::SessionManager sessionMgr_;
    // mutable: trim/compact at user-turn boundaries (prompt / runLoop exit).
    mutable HistoryLog history_;
    mutable std::mutex steerMu_;
    std::string pendingSteer_;
    std::string systemPrompt_;
    std::string personaText_;                             // persona content (identity/values)
    std::string userText_;                                // operator context (USER.md)
    std::vector<std::string> contextFeeds_;               // accumulated from <context_feed> tags
    std::map<std::string, std::string> executedActions_;  // dedup: key → cached result JSON string
    // Serialize action side effects + mutable action results across async
    // parser futures (recursive: nested agent/workflow paths are separate Agents).
    std::recursive_mutex actionExecMu_;
    std::map<std::string, tools::Tool> tools_;
    std::set<std::string> feeds_;  // enabled feed names (from manifest import)
    std::set<std::string> disabledBuiltins_;
    std::set<std::string> relics_;  // enabled relic names (from manifest import)

    // ── Context entries (live in <pinned_context>/<ephemeral_context>) ──
    struct PinnedEntry {
        std::string displayPath;  // original path as requested by the LLM
        std::string content;
        size_t bytes = 0;
    };
    struct PeekEntry {
        std::string displayPath;
        std::string content;
        size_t bytes = 0;
        int cyclesRemaining = 0;
        int bornIteration = 0;  // iteration that asked for it; 0 = between turns
    };
    std::map<std::string, PinnedEntry> pinned_;
    AgentPlanState plan_;
    std::vector<Json::Value> planUndo_;
    std::map<std::string, PeekEntry> peeking_;
    bool raw_ = false;
    bool verbose_ = false;
    bool devMode_ = false;
    bool silenceTerminal_ = false;
    mutable std::string lastSessionId_;
    mutable std::string lastDevDumpDir_;
    bool bareTextReminded_ = false;  // one-time bare-text warning, persists across turns
    std::string rawLlOutput_;        // raw LLM stream (all tokens)
    std::string responseOutput_;     // sanitized response text
    std::atomic<int> liveIteration_{0};  // 1..cap while runLoop; 0 idle
    std::atomic<int> lastLiveIteration_{0};
    FileTrail fileTrail_;
    RunControl runControl_;
    std::string thoughtOutput_;      // thought content (hidden in FULL)
    std::string lastPrompt_;         // last built prompt for /prompts
    std::string cacheKeyFallback_;   // prompt_cache_key when no session id
    std::string lastCacheKey_;       // re-applied when the provider is swapped
    std::vector<std::string>
        iterationPrompts_;  // full system prompt per iteration (for /prompts toggle)
    std::vector<std::string> iterationOutputs_;  // LLM response + results per iteration
    std::vector<std::string> subAgentTraces_;    // delegated agent traces for parent dumps
    std::vector<ProtocolAction> protocolActions_;
    std::vector<ProtocolResult> protocolResults_;
    ProtocolLog protocol_;
    std::map<std::string, std::shared_ptr<Agent>> subAgents_;
    // Serialize prompt() on the same child; different names may overlap.
    std::mutex subAgentMuMapMu_;
    std::map<std::string, std::unique_ptr<std::mutex>> subAgentRunMus_;
    // Serialize child token forwarding: concurrent children share the
    // parent's ctx.onToken, and the TUI bridge is not thread-safe.
    std::mutex delegateTokenMu_;
    // Workflow integration: handlers for human-in-loop and checkpoint steps
    HumanPromptHandler humanPromptHandler_;
    CheckpointHandler checkpointHandler_;
    std::map<std::string, Json::Value>
        actionResults_;  // persistent results table for ${id.field} expansion
    std::map<std::string, std::string> env_;
    sandbox::SandboxPolicy sandboxPolicy_;
    std::function<Json::Value(const Json::Value& params)> askToolHandler_;
    RetryCallback retryHandler_;

    // ── Cached harness text (loaded once in constructor) ──
    mutable std::string harnessText_;

    // ── History window + compaction state (prompt-build only; session keeps full history_) ──
    // history_cap reclamps at most every maxTurnsPerCycle user turns (default 15).
    mutable size_t historyWindowStart_ = 0;
    mutable int historyCapAppliedAtUserTurn_ = -1000000;
    // -1 = never compacted (must NOT trip triggerTurns on first prompt).
    mutable int lastCompactAtUserTurn_ = -1;
    mutable int64_t lastCompactWallMs_ = 0;
    size_t midTurnFloor_ = 0;         // tokens left by the last mid-turn pass
    mutable int lastViewTokens_ = 0;  // size of the last rewrite-mode request
    mutable std::string lastCompactNote_;
    mutable std::string lastCompactArchive_;  // optional cold body from last compact
    // One-shot UI badge after a compact fires (prompt still keeps lastCompactNote_).
    mutable std::string lastCompactUiPending_;
    mutable std::atomic<const char*> lastEconomyCode_{""};  // TRIM | COMPACT | TAIL
    // One cognitive_engine.fallback attempt per top-level prompt().
    // Spend tracking (hybrid: metered $ + token counts for flat/free quotas).
    std::atomic<double> sessionCostUsd_{0.0};
    std::atomic<long long> sessionPromptTokens_{0};
    std::atomic<long long> sessionCompletionTokens_{0};
    std::atomic<long long> sessionCachedTokens_{0};
    std::atomic<bool> budgetExceeded_{false};
    std::string lastTurnFailure_;
    bool fallbackTriedThisTurn_ = false;
    bool fallbackSwappedThisTurn_ = false;
    // 0 = primary, 1 = alt, 2 = fallback. Reset at each top-level prompt.
    int engineTier_ = 0;
    bool altTriedThisTurn_ = false;
    // Failover rotation state (reset each top-level prompt):
    // primary -> alt -> primary revisit -> alt sticky -> fallback.
    bool primaryRevisitUsed_ = false;
    bool altStickyPhase_ = false;
    FailoverProviderFactory failoverProviderFactory_;

    struct Followed {
        long long stamp[4] = {0, 0, 0, 0};  // mtime, ns, size, inode; zeros = not there
        std::string text;
    };
    mutable std::mutex liveMu_;  // the rest of this block
    std::atomic<int> prompting_{0};
    bool following_ = false, followWhole_ = false;
    std::map<std::string, Followed> followed_;       // as the agent runs
    std::map<std::string, Followed> refused_;        // as it was last turned down
    std::vector<ManifestIssue> knownIssues_;         // there when it was loaded
    mutable std::mutex newsMu_;  // news_ alone; an interface asks for it while a change waits for it
    ManifestNews news_;
    uint64_t newsTaken_ = 0;
    std::chrono::steady_clock::time_point lastScan_{};
    AgentConfig loaded_;  // the config as the file gives it, without live overrides
    std::set<std::string> keptSubAgents_;
    void checkpointManifest(const std::string& label, Json::Value& into);
    ManifestPoll refuse(std::vector<ManifestIssue> why);
    std::vector<ManifestIssue> applyManifest();
    LlmProviderPtr fallbackSavedProvider_;
    std::string fallbackSavedProviderName_;
    std::string fallbackSavedModel_;
};

}  // namespace leviathan
