#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — LLM Provider Interface
// Single clean interface. All providers implement this.
// =============================================================================

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#include "types.hpp"

namespace leviathan {

// How long one request may wait in all for a limited or failing provider, in
// seconds, when no other engine is left to try (config retry_patience).
inline std::atomic<int>& retryPatienceSec() {
    static std::atomic<int> sec{90};
    return sec;
}
// With another engine to go to, nobody waits longer than this.
inline constexpr int kFailoverPatienceSec = 45;


struct RetrySignal {
    enum class Kind { Network, Http };   // network = transient transport; http = HTTP code retry
    Kind kind = Kind::Network;
    int attempt = 0;          // 1-based
    int maxAttempts = 0;      // configured cap
    long httpStatus = 0;      // populated for Http
    std::string curlError;    // populated for Network
    int backoffMs = 0;        // wait before next attempt
    bool shared = false;      // refused to another session on the same key; this one waits along
    std::string reason;       // provider's own message, scrubbed + truncated
};

// Transport/API failure from a provider. what() keeps the legacy text the
// harness classifier matches ("HTTP 429 ...", "CURL error: ..."). The typed
// fields let the harness decide without parsing prose.
class ProviderError : public std::runtime_error {
   public:
    ProviderError(const std::string& what, long httpStatus, bool retriesExhausted)
        : std::runtime_error(what), http(httpStatus), exhausted(retriesExhausted) {}
    long http;       // 0 for transport errors
    // The provider already spent its whole retry budget on this failure;
    // retrying the same route again would multiply the wait. Fail over.
    bool exhausted;
};

// Severity: "info" | "warn" | "error". One signal per candidate retry sequence
// to dissolve noise; the bridge collapses by id.
using RetryCallback = std::function<void(const RetrySignal&)>;

class ILlmProvider {
   public:
    virtual ~ILlmProvider() = default;

    // Generate a complete response (non-streaming)
    virtual std::string generate(const ChatMessages& msgs) = 0;

    // Generate a streaming response
    virtual void generateStream(const ChatMessages& msgs, StreamCallback cb) = 0;

    // Optional observer hook: providers should call this BEFORE the per-attempt
    // backoff sleeps start, not during. Default is no-op.
    virtual void setRetryCallback(RetryCallback cb) {
        (void)cb;
    }

    // Provider transport retry policy (HTTP/network). Defaults preserve the
    // historical GenericOpenAI behavior; manifests can override per engine tier.
    virtual void setRetryPolicy(int maxRetries, int initialBackoffMs,
                                int maxBackoffMs, double multiplier) {
        (void)maxRetries; (void)initialBackoffMs; (void)maxBackoffMs; (void)multiplier;
    }

    // Upper bound on the time one request spends waiting between retries.
    virtual void setRetryBudgetMs(int /*ms*/) {}

    // Configuration
    virtual void setModel(const std::string& model) = 0;
    virtual void setTemperature(double t) = 0;
    virtual void setMaxTokens(int n) = 0;
    virtual void setTopP(double p) = 0;
    virtual void setTopK(int k) {
    }
    virtual void setPresencePenalty(double p) {
    }
    virtual void setFrequencyPenalty(double p) {
    }
    virtual void setQuietLogs(bool) {
    }
    // Manifest-configurable stream stall cutoff (runtime.throttling). 0 = off.
    virtual void setStreamStallTimeoutSec(int /*sec*/) {
    }
    // Session-scoped prompt-cache routing hint (SubQ prompt_cache_key: "send
    // the same key on every turn so the shared prompt prefix is more likely
    // to be served from cache"). Providers without such a hint ignore it.
    virtual void setPromptCacheKey(const std::string& /*key*/) {
    }

    // Operator's thinking_level ("" = not set, "none"/"off" = no reasoning).
    // Only local servers act on it; hosted presets keep their own default.
    virtual void setThinkingLevel(const std::string& /*level*/) {
    }

    // Getters
    virtual std::string getModel() const = 0;
    virtual double getTemperature() const = 0;
    virtual int getMaxTokens() const = 0;
    virtual std::string providerName() const = 0;

    // Model listing
    struct ModelInfo {
        std::string id;
        std::string name;
        int contextWindow = 272000;
        bool isFree = false;
        bool supportsTopK = true;
    };
    virtual std::vector<ModelInfo> listModels() {
        return {};
    }

    // Stream diagnostics — populated after each generateStream call so the
    // agent loop can distinguish a normal empty response from a model that
    // silently returned nothing (refusal, filter, or dead upstream).
    struct StreamStats {
        bool anyContent = false;
        std::string finishReason;
        std::string lastError;
        long httpStatus = 0;
        // Token usage (from provider response / final streaming usage chunk).
        long long promptTokens = 0;
        long long completionTokens = 0;
        long long cachedTokens = 0;  // cache-read subset of prompt tokens
        long long totalTokens = 0;
    };
    virtual StreamStats lastStreamStats() const {
        return {};
    }

    // Cut THIS generateStream only. Not Ctrl-X. Not g_hardKill.
    // After a completed action batch, leftover native thinking on the same
    // HTTP call is billed waste — abort curl, start the next ReAct iter.
    virtual void abortGeneration() {}
    virtual bool generationAborted() const { return false; }

};

using LlmProviderPtr = std::shared_ptr<ILlmProvider>;

}  // namespace leviathan
