#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — GenericOpenAI Provider
// ONE implementation for all OpenAI-compatible APIs.
// DeepSeek, OpenRouter, Groq, Together, Fireworks, Zen, NVIDIA — all here.
// No more 18 separate classes. Just configs.
// =============================================================================

#include <curl/curl.h>
#include <json/json.h>

#include <atomic>
#include <chrono>
#include <ctime>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "../core/provider.hpp"
#include "sse_parser.hpp"

namespace leviathan::providers {

// ---------------------------------------------------------------------------
// Provider preset — just a config struct, no code duplication
// ---------------------------------------------------------------------------
struct OpenAIProviderConfig {
    std::string name;
    std::string baseUrl;
    std::string apiKeyEnvVar;           // e.g. "DEEPSEEK_API_KEY"
    std::string defaultApiKeyFallback;  // e.g. "public" for zen
    std::string defaultModel;
    std::map<std::string, std::string> extraHeaders;
    bool supportsTools = true;  // native function calling
    bool supportsTopK = true;   // some providers (Groq) reject top_k
    std::string chatEndpoint = "/chat/completions";
    std::string modelsEndpoint = "/models";
    std::string reasoningEffort;  // OpenAI/Codex reasoning models: low|medium|high|xhigh
    int defaultMaxTokens = 65536;
    std::string apiMode = "chat-completions";  // chat-completions | openai-codex-responses | anthropic-messages

    std::string resolveApiKey() const {
        auto readShellSecret = [](const char* var) -> std::string {
            const char* home = std::getenv("HOME");
            if (!home || !home[0]) return "";
            std::ifstream f(std::string(home) + "/.config/zsh/secrets.zsh");
            if (!f.good()) return "";
            std::string line;
            const std::string key = std::string(var) + "=";
            while (std::getline(f, line)) {
                size_t p = line.find(key);
                if (p == std::string::npos) continue;
                std::string pre = line.substr(0, p);
                bool ok = pre.empty();
                if (!ok) {
                    while (!pre.empty() && (pre.back() == ' ' || pre.back() == '\t')) pre.pop_back();
                    ok = pre == "export" || pre == "typeset -x" || pre == "declare -x";
                }
                if (!ok) continue;
                std::string v = line.substr(p + key.size());
                while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r')) v.pop_back();
                if (v.size() >= 2 && ((v.front() == '"' && v.back() == '"') ||
                                      (v.front() == '\'' && v.back() == '\'')))
                    v = v.substr(1, v.size() - 2);
                return v;
            }
            return "";
        };
        auto readPiAuthToken = [](const std::vector<std::string>& providers) -> std::string {
            const char* home = std::getenv("HOME");
            if (!home || !home[0]) return "";
            std::ifstream f(std::string(home) + "/.pi/agent/auth.json");
            if (!f.good()) return "";
            Json::Value root;
            Json::CharReaderBuilder reader;
            std::string errs;
            if (!Json::parseFromStream(reader, f, &root, &errs)) return "";
            for (const auto& prov : providers) {
                if (!root.isMember(prov) || !root[prov].isObject()) continue;
                const auto& o = root[prov];
                if (o.isMember("access") && o["access"].isString() &&
                    !o["access"].asString().empty())
                    return o["access"].asString();
                if (o.isMember("key") && o["key"].isString() &&
                    !o["key"].asString().empty())
                    return o["key"].asString();
                if (o.isMember("access_token") && o["access_token"].isString() &&
                    !o["access_token"].asString().empty())
                    return o["access_token"].asString();
            }
            return "";
        };
        if (name == "anthropic" || apiKeyEnvVar == "ANTHROPIC_API_KEY") {
            const char* ak = std::getenv("ANTHROPIC_API_KEY");
            if (ak && ak[0]) return ak;
            const char* at = std::getenv("ANTHROPIC_AUTH_TOKEN");
            if (at && at[0]) return at;
            std::string tok = readPiAuthToken({"anthropic", "claude"});
            if (!tok.empty()) return tok;
            tok = readShellSecret("ANTHROPIC_API_KEY");
            if (!tok.empty()) return tok;
            return "";
        }
        if (name == "gemini" || name == "google" || name == "google-gemini" ||
            apiKeyEnvVar == "GEMINI_API_KEY") {
            const char* gk = std::getenv("GEMINI_API_KEY");
            if (gk && gk[0]) return gk;
            const char* gg = std::getenv("GOOGLE_API_KEY");
            if (gg && gg[0]) return gg;
            std::string tok = readPiAuthToken({"gemini", "google"});
            if (!tok.empty() && tok.find("ya29.") == std::string::npos) return tok;
            tok = readShellSecret("GEMINI_API_KEY");
            if (!tok.empty()) return tok;
            tok = readShellSecret("GOOGLE_API_KEY");
            if (!tok.empty()) return tok;
            return "";
        }
        if (!apiKeyEnvVar.empty()) {
            // OpenCode ships two distinct credentials: OPENCODE_API_KEY (Zen
            // free tier) and OPENCODE_GO_API_KEY (Go subscription). The Go
            // preset must prefer its own scoped key when both are exported,
            // otherwise an expired/rotated Zen key shadows a healthy Go key.
            auto envSet = [](const char* name) -> std::string {
                const char* v = std::getenv(name);
                return (v && v[0]) ? std::string(v) : std::string();
            };
            if (apiKeyEnvVar == "OPENCODE_GO_API_KEY") {
                std::string goKey = envSet("OPENCODE_GO_API_KEY");
                if (!goKey.empty())
                    return goKey;
                std::string legacy = envSet("OPENCODE_API_KEY");
                if (!legacy.empty())
                    return legacy;
            }
            const char* env = std::getenv(apiKeyEnvVar.c_str());
            if (env && env[0])
                return env;
        }
        if (apiKeyEnvVar == "OPENAI_API_KEY") {
            const char* home = std::getenv("HOME");
            if (home && home[0]) {
                // First-class pi auth store. `pi /login openai-codex` refreshes
                // and persists credentials here; Leviathan should reuse that
                // working credential instead of an older ~/.codex token.
                {
                    std::ifstream f(std::string(home) + "/.pi/agent/auth.json");
                    if (f.good()) {
                        Json::Value root;
                        Json::CharReaderBuilder reader;
                        std::string errs;
                        if (Json::parseFromStream(reader, f, &root, &errs) &&
                            root.isMember("openai-codex") && root["openai-codex"].isObject()) {
                            const Json::Value& codex = root["openai-codex"];
                            if (codex.isMember("access") && codex["access"].isString())
                                return codex["access"].asString();
                            if (codex.isMember("key") && codex["key"].isString())
                                return codex["key"].asString();
                            if (codex.isMember("access_token") && codex["access_token"].isString())
                                return codex["access_token"].asString();
                        }
                    }
                }

                // Legacy/official Codex CLI store.
                std::ifstream f(std::string(home) + "/.codex/auth.json");
                if (f.good()) {
                    Json::Value root;
                    Json::CharReaderBuilder reader;
                    std::string errs;
                    if (Json::parseFromStream(reader, f, &root, &errs)) {
                        if (root.isMember("OPENAI_API_KEY") && root["OPENAI_API_KEY"].isString())
                            return root["OPENAI_API_KEY"].asString();
                        if (root.isMember("tokens") && root["tokens"].isObject() &&
                            root["tokens"].isMember("access_token") &&
                            root["tokens"]["access_token"].isString())
                            return root["tokens"]["access_token"].asString();
                    }
                }
            }
        }
        if (apiKeyEnvVar == "XAI_API_KEY") {
            const char* token = std::getenv("XAI_AUTH_TOKEN");
            if (token && token[0])
                return token;

            auto tokenExpired = [](const Json::Value& obj) -> bool {
                if (!obj.isObject() || !obj.isMember("expires"))
                    return false;
                // pi stores expires as unix ms; some paths use seconds.
                double exp = 0;
                if (obj["expires"].isNumeric())
                    exp = obj["expires"].asDouble();
                else if (obj["expires"].isString()) {
                    try {
                        exp = std::stod(obj["expires"].asString());
                    } catch (...) {
                        return false;
                    }
                } else
                    return false;
                if (exp > 1e12) exp /= 1000.0;  // ms → s
                // 60s skew — don't use a token about to die mid-stream.
                const double now = static_cast<double>(std::time(nullptr));
                return exp > 0 && exp < (now + 60.0);
            };
            auto readTokenObject = [&](const Json::Value& obj) -> std::string {
                if (!obj.isObject())
                    return "";
                if (tokenExpired(obj))
                    return "";  // try next provider key (xai-auth expired → xai)
                // pi auth.json API-key entries use { type:"api_key", key:"..." }.
                if (obj.isMember("key") && obj["key"].isString())
                    return obj["key"].asString();
                // pi OAuth entries, including pi-xai-oauth, use access/refresh.
                if (obj.isMember("access") && obj["access"].isString())
                    return obj["access"].asString();
                // Grok CLI and older guesses use access_token/token.
                if (obj.isMember("access_token") && obj["access_token"].isString())
                    return obj["access_token"].asString();
                if (obj.isMember("token") && obj["token"].isString())
                    return obj["token"].asString();
                return "";
            };

            const char* home = std::getenv("HOME");
            if (home && home[0]) {
                // First-class pi global auth storage. This is where /login xai-auth
                // persists OAuth credentials for the pi-xai-oauth extension.
                {
                    std::ifstream f(std::string(home) + "/.pi/agent/auth.json");
                    if (f.good()) {
                        Json::Value root;
                        Json::CharReaderBuilder reader;
                        std::string errs;
                        if (Json::parseFromStream(reader, f, &root, &errs)) {
                            // Prefer non-expired. xai-auth often goes stale while
                            // sibling `xai` entry is still live (live 403 dump).
                            for (const char* provider : {"xai", "x-ai", "xai-auth", "grok"}) {
                                if (!root.isMember(provider))
                                    continue;
                                std::string access = readTokenObject(root[provider]);
                                if (!access.empty())
                                    return access;
                            }
                        }
                    }
                }

                // Reuse the official Grok CLI OAuth bearer when present, mirroring
                // pi-xai-oauth's secondary credential discovery path.
                std::ifstream f(std::string(home) + "/.grok/auth.json");
                if (f.good()) {
                    Json::Value root;
                    Json::CharReaderBuilder reader;
                    std::string errs;
                    if (Json::parseFromStream(reader, f, &root, &errs)) {
                        const std::string oidcScope =
                            "https://auth.x.ai::b1a00492-073a-47ea-816f-4c329264a828";
                        const std::string legacyScope = "https://accounts.x.ai/sign-in";
                        if (root.isMember(oidcScope)) {
                            std::string access = readTokenObject(root[oidcScope]);
                            if (!access.empty())
                                return access;
                        }
                        if (root.isMember(legacyScope)) {
                            std::string access = readTokenObject(root[legacyScope]);
                            if (!access.empty())
                                return access;
                        }
                        if (root.isMember("access_token") && root["access_token"].isString())
                            return root["access_token"].asString();
                        if (root.isMember("token") && root["token"].isString())
                            return root["token"].asString();
                    }
                }
            }
        }
        return defaultApiKeyFallback;
    }
};

// ---------------------------------------------------------------------------
// GenericOpenAIClient — the ONE client class
// ---------------------------------------------------------------------------
// Context window for a known provider/model pair, 0 when unknown. Reads the
// static catalog tables only — safe to call from a draw path.
int providerKnownContextWindow(const std::string& provider, const std::string& modelId);

// Raw Anthropic usage parts (input excludes cache), see applyAnthropicUsage.
struct AnthropicUsage {
    long long input = 0, cacheRead = 0, cacheCreate = 0;
};

class GenericOpenAIClient : public ILlmProvider {
   public:
    explicit GenericOpenAIClient(const OpenAIProviderConfig& cfg);

    // ILlmProvider interface
    std::string generate(const ChatMessages& msgs) override;
    void generateStream(const ChatMessages& msgs, StreamCallback cb) override;

    void setModel(const std::string& model) override {
        // Preserve the provider's configured default when an empty model is
        // passed (happens when --model is omitted and no manifest sets one).
        // Otherwise buildRequestBody would send "model":"" and the API 401s.
        if (!model.empty())
            model_ = model;
    }
    void setTemperature(double t) override {
        temperature_ = t;
    }
    void setMaxTokens(int n) override {
        maxTokens_ = n;
    }
    void setThinkingLevel(const std::string& level) override {
        thinkingLevel_ = level;
    }
    void setTopP(double p) override {
        topP_ = p;
    }
    void setTopK(int k) override {
        topK_ = k;
    }
    void setPresencePenalty(double p) override {
        presencePenalty_ = p;
    }
    void setFrequencyPenalty(double p) override {
        frequencyPenalty_ = p;
    }
    void setQuietLogs(bool q) override {
        quietLogs_ = q;
    }
    void setRetryCallback(RetryCallback cb) override {
        retryCb_ = cb;
    }
    void setRetryPolicy(int maxRetries, int initialBackoffMs,
                        int maxBackoffMs, double multiplier) override {
        maxRetries_ = std::max(0, std::min(maxRetries, 50));
        if (initialBackoffMs > 0) retryBaseDelayMs_ = initialBackoffMs;
        if (maxBackoffMs > 0) retryMaxDelayMs_ = maxBackoffMs;
        if (multiplier > 0.0) retryMultiplier_ = multiplier;
    }
    // Upper bound on total time spent sleeping between retries of one request.
    void setRetryBudgetMs(int ms) override { retryBudgetMs_ = std::max(0, ms); }
    void setPromptCacheKey(const std::string& key) override { promptCacheKey_ = key; }
    // Manifest-configurable stream stall cutoff (runtime.throttling). 0 = off.
    void setStreamStallTimeoutSec(int sec) override {
        streamStallTimeoutSec_ = sec;
    }
    void abortGeneration() override {
        abortGeneration_.store(true, std::memory_order_release);
    }
    bool generationAborted() const override {
        return abortGeneration_.load(std::memory_order_acquire);
    }
    std::string getModel() const override {
        return model_;
    }
    double getTemperature() const override {
        return temperature_;
    }
    int getMaxTokens() const override {
        return maxTokens_;
    }
    std::string providerName() const override {
        return config_.name;
    }

    // Model discovery
    std::vector<ModelInfo> listModels() override;
    static ModelInfo modelInfoFromJson(const OpenAIProviderConfig& cfg, const Json::Value& m);

    // Stream diagnostics — see provider.hpp
    StreamStats lastStreamStats() const override {
        return lastStats_;
    }

   private:
    OpenAIProviderConfig config_;
    std::string apiKey_;
    std::string model_;
    double temperature_ = 0.7;
    double topP_ = 0.95;
    std::string thinkingLevel_;
    int topK_ = 40;
    double presencePenalty_ = 0.0;
    double frequencyPenalty_ = 0.0;
    int maxTokens_ = 8192;
    int streamStallTimeoutSec_ = 0;  // runtime.throttling; 0 = off
    std::string promptCacheKey_;     // per-session cache routing hint (SubQ)
    std::atomic<bool> abortGeneration_{false};

    // HTTP
    Json::Value buildRequestBody(const ChatMessages& msgs, bool stream) const;
    // Only providers that document the field get it: strict OpenAI-compatible
    // gateways may reject unknown body keys with a 400.
    void applyPromptCacheKey(Json::Value& body) const {
        if (!promptCacheKey_.empty() && config_.name == "subq")
            body["prompt_cache_key"] = promptCacheKey_;
    }
    std::string httpPost(const std::string& url, const Json::Value& body,
                         StreamCallback cb = nullptr, bool stream = false);

    // SSE parsing
    static size_t writeCb(void* ptr, size_t sz, size_t nmemb, void* userdata);
    static size_t headerCb(char* buf, size_t sz, size_t nmemb, void* userdata);
    static size_t streamCb(void* ptr, size_t sz, size_t nmemb, void* userdata);
    static int abortCheckCb(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal,
                            curl_off_t ulnow);

    struct StreamCtx {
        StreamCallback cb;
        SseParser sse;
        std::string lastErrorBody;  // non-SSE body / provider error event payloads
        bool codexResponses = false;
        bool anthropicMessages = false;
        bool codexSawTextDelta = false;
        bool anyContent = false;   // true if any non-thinking token reached cb
        std::string finishReason;  // last finish_reason seen in SSE deltas
        long httpStatus = 0;       // HTTP status of the streaming response
        // Streaming stall detection: last time a chunk arrived. A model that is
        // connected but dribbles zero bytes for a long window is stalled (the
        // "spinner spins forever" hang). Free models legitimately pause seconds
        // between tokens, so the cutoff is generous and manifest-configurable.
        std::chrono::steady_clock::time_point lastChunk{std::chrono::steady_clock::now()};
        std::chrono::steady_clock::time_point lastHeartbeat{std::chrono::steady_clock::now()};
        // stallTimeoutSec: 0 = no progress-based cutoff (LOW_SPEED governs);
        // >0 = abort if zero bytes arrive for this many seconds.
        int stallTimeoutSec = 0;
        std::atomic<bool>* abortFlag = nullptr;
        long long promptTokens = 0;
        long long completionTokens = 0;
        long long cachedTokens = 0;
        long long totalTokens = 0;
        AnthropicUsage anthUsage;
        long retryAfterMs = 0;  // from the Retry-After response header
        int bodyMode = 0;  // 0 undecided, 1 SSE, 2 JSON body
    };
    static void processSseData(StreamCtx* ctx, const std::string& data);

    mutable StreamStats lastStats_;
    bool finalDelivered_ = false;  // isFinal already sent for the current call

    // Model cache
    mutable std::vector<ModelInfo> cachedModels_;
    mutable bool modelsFetched_ = false;
    mutable std::unordered_map<std::string, bool> modelTopKSupport_;
    // Transport retries (timeout / recv / 429). Free tiers flake often.
    int maxRetries_ = 6;
    int retryBaseDelayMs_ = 10000;
    int retryMaxDelayMs_ = 120000;
    int retryBudgetMs_ = 45000;  // total provider-level waiting per request
    double retryMultiplier_ = 2.0;
    bool quietLogs_ = false;
    RetryCallback retryCb_;

    static std::string resolveCodexAccountId(const std::string& token);
};

// ===========================================================================
// PRESET CONFIGS — Add providers here, not by subclassing
// ===========================================================================

// DeepSeek — first-class, native
inline OpenAIProviderConfig deepseekConfig() {
    return {"deepseek",
            "https://api.deepseek.com/v1",
            "DEEPSEEK_API_KEY",
            "",
            "deepseek-chat",
            {
                {"X-Title", "Leviathan-LEVIATHAN"},
            },
            true,
            true,
            "/chat/completions",
            "/models",
            "",
            65536,
            "chat-completions"};
}

// OpenRouter
inline OpenAIProviderConfig openrouterConfig() {
    return {"openrouter",
            "https://openrouter.ai/api/v1",
            "OPENROUTER_API_KEY",
            "",
            "google/gemma-4-31b-it:free",
            {
                {"HTTP-Referer", "https://github.com/Trafexofive/leviathan"},
                {"X-Title", "Leviathan-LEVIATHAN"},
            },
            true,
            false,  // OpenRouter is model-specific; direct runs omit top_k unless /models says it
                    // is supported.
            "/chat/completions",
            "/models",
            "",
            4096,
            "chat-completions"};
}

// OpenAI Codex subscription/API surface
inline OpenAIProviderConfig codexConfig() {
    OpenAIProviderConfig cfg{"openai-codex",
                             "https://chatgpt.com/backend-api",
                             "OPENAI_API_KEY",
                             "",
                             "gpt-5.5",
                             {},
                             true,
                             false,
                             "/codex/responses",
                             "",
                             "high",
                             65536,
                             "openai-codex-responses"};
    cfg.reasoningEffort = "high";
    cfg.defaultMaxTokens = 65536;
    return cfg;
}

// xAI / Grok — OpenAI-compatible API. API keys use XAI_API_KEY; if absent,
// we also accept XAI_AUTH_TOKEN or a bearer from ~/.grok/auth.json for parity
// with pi-xai-oauth's Grok CLI credential discovery.
inline OpenAIProviderConfig xaiConfig() {
    return {"xai",
            "https://api.x.ai/v1",
            "XAI_API_KEY",
            "",
            "grok-4.5",
            {
                {"X-Title", "Leviathan-LEVIATHAN"},
            },
            true,
            false,
            "/chat/completions",
            "/models",
            "",
            131072,
            "chat-completions"};
}

// Groq — does NOT support top_k
inline OpenAIProviderConfig groqConfig() {
    return {"groq",
            "https://api.groq.com/openai/v1",
            "GROQ_API_KEY",
            "",
            "llama-3.3-70b-versatile",
            {},
            true,   // supportsTools
            false,  // supportsTopK — Groq rejects top_k
            "/chat/completions",
            "/models",
            "",
            65536,
            "chat-completions"};
}

// OpenCode Zen (free tier)
// OpenCode Zen — FREE tier (anonymous, Bearer "public")
// Only the "-free"-suffixed models work here. Paid model IDs (kimi-k2.6,
// deepseek-v4-flash, etc.) live on the /go/ paid-sub endpoint (opencode-go).
// Verified working free models (2026-06-17):
//   deepseek-v4-flash-free  (default — fast, matches go-sub default)
//   mimo-v2.5-free
//   north-mini-code-free
// Promotions that have ended (401 "Free promotion has ended"):
//   minimax-m3-free, qwen3.6-plus-free, nemotron-3-ultra-free (flaky)
// Note: the no-auth /models listing is the only one that surfaces -free IDs;
// the authenticated listing hides them.
inline OpenAIProviderConfig zenConfig() {
    return {"zen",
            "https://opencode.ai/zen/v1",
            "",
            "public",
            "deepseek-v4.1-flash-free",
            {
                {"X-Title", "Leviathan-LEVIATHAN"},
                {"HTTP-Referer", "https://github.com/Trafexofive/leviathan"},
            },
            true,
            false,  // supportsTopK — opencode upstream rejects top_k
            "/chat/completions",
            "/models",
            "high",
            65536,
            "chat-completions"};
}

// OpenCode Go (paid subscription tier — $10/mo)
// Requires API key from https://opencode.ai/auth
// Supports: deepseek-v4-flash, deepseek-v4-pro, qwen3.7-max, kimi-k2.7, glm-5.2, etc.
inline OpenAIProviderConfig opencodeGoConfig() {
    return {"opencode-go",
            "https://opencode.ai/zen/go/v1",
            "OPENCODE_GO_API_KEY",  // falls back to OPENCODE_API_KEY
            "",
            "deepseek-v4.1-flash",
            {
                {"X-Title", "Leviathan-LEVIATHAN"},
                {"HTTP-Referer", "https://github.com/Trafexofive/leviathan"},
            },
            true,
            false,  // supportsTopK — opencode upstream rejects top_k (unsupported_parameter)
            "/chat/completions",
            "/models",
            "high",
            65536,
            "chat-completions"};
}

// SubQ — Subquadratic Savant 4M-context chat model (Contextmaxxing).
// API: https://api.subq.ai/v1, key: SUBQ_API_KEY. Savant requires temperature
// 1 (or omitted; enforced in buildRequestBody) and rejects reasoning_effort=none.
inline OpenAIProviderConfig subqConfig() {
    return {"subq",
            "https://api.subq.ai/v1",
            "SUBQ_API_KEY",
            "",
            "subq-savant-1.4",
            {
                {"X-Title", "Leviathan-LEVIATHAN"},
                {"HTTP-Referer", "https://github.com/Trafexofive/leviathan"},
            },
            true,
            false,  // supportsTopK — SubQ rejects top_k
            "/chat/completions",
            "/models",
            "",
            65536,
            "chat-completions"};
}

// Together AI
inline OpenAIProviderConfig togetherConfig() {
    return {"together",
            "https://api.together.xyz/v1",
            "TOGETHER_API_KEY",
            "",
            "meta-llama/Llama-3.3-70B-Instruct-Turbo",
            {},
            true,
            true,
            "/chat/completions",
            "/models",
            "",
            65536,
            "chat-completions"};
}

// Fireworks
inline OpenAIProviderConfig fireworksConfig() {
    return {"fireworks",
            "https://api.fireworks.ai/inference/v1",
            "FIREWORKS_API_KEY",
            "",
            "accounts/fireworks/models/llama-v3p1-70b-instruct",
            {},
            true,
            true,
            "/chat/completions",
            "/models",
            "",
            65536,
            "chat-completions"};
}

// SambaNova
inline OpenAIProviderConfig sambanovaConfig() {
    return {"sambanova",
            "https://api.sambanova.ai/v1",
            "SAMBANOVA_API_KEY",
            "",
            "DeepSeek-R1",
            {},
            true,
            false,
            "/chat/completions",
            "/models",
            "",
            65536,
            "chat-completions"};
}

// Cerebras
inline OpenAIProviderConfig cerebrasConfig() {
    return {"cerebras",
            "https://api.cerebras.ai/v1",
            "CEREBRAS_API_KEY",
            "",
            "llama3.1-405b",
            {},
            true,
            false,
            "/chat/completions",
            "/models",
            "",
            65536,
            "chat-completions"};
}

// Hyperbolic
inline OpenAIProviderConfig hyperbolicConfig() {
    return {"hyperbolic",
            "https://api.hyperbolic.xyz/v1",
            "HYPERBOLIC_API_KEY",
            "",
            "deepseek-r1",
            {},
            true,
            false,
            "/chat/completions",
            "/models",
            "",
            65536,
            "chat-completions"};
}

// LLM7
inline OpenAIProviderConfig llm7Config() {
    return {"llm7",
            "https://api.llm7.io/v1",
            "",
            "public",
            "deepseek-r1",
            {},
            true,
            false,
            "/chat/completions",
            "/models",
            "",
            65536,
            "chat-completions"};
}

// NVIDIA NIM
inline OpenAIProviderConfig nvidiaConfig() {
    return {"nvidia",
            "https://integrate.api.nvidia.com/v1",
            "NVIDIA_API_KEY",
            "",
            "nvidia/nemotron-3.5-lightning-30b-a3b",
            {},
            true,
            false,
            "/chat/completions",
            "/models",
            "",
            65536,
            "chat-completions"};
}

// Ollama — local OpenAI-compatible server (no API key; any bearer accepted).
// Serves Ornith-1.5-9B (and any local model) from http://localhost:11434.
// Default model is the fast 32K-context variant; override per-agent via
// cognitive_engine.primary.model = ornith-1.5:9b-full (64K ctx).
inline std::string localBaseUrl(const char* env, const char* def) {
    const char* v = std::getenv(env);
    return v && *v ? v : def;
}

inline OpenAIProviderConfig ollamaConfig() {
    return {"ollama",
            localBaseUrl("OLLAMA_BASE_URL", "http://localhost:11434/v1"),
            "",
            "ollama",
            "ornith-1.5:9b-fast",
            {},
            true,
            true,
            "/chat/completions",
            "/models",
            "",
            8192,
            "chat-completions"};
}

inline OpenAIProviderConfig ollamaCloudConfig() {
    return {"ollama-cloud",
            "https://ollama.com/v1",
            "OLLAMA_API_KEY",
            "",
            "beam",
            {},
            true,
            true,
            "/chat/completions",
            "/models",
            "",
            8192,
            "chat-completions"};
}

// llama.cpp — local OpenAI-compatible server (llama-server, no API key needed).
// Serves Ornith-1.5-9B Q4_K_M via the official server-cuda image on :8080/v1.
// Tuned flags (flash-attn, q8_0 KV, 32K ctx) — the fast local path that
// replaces ollama as the primary local backend.
inline OpenAIProviderConfig llamacppConfig() {
    return {"llamacpp",
            localBaseUrl("LLAMACPP_BASE_URL", "http://localhost:8080/v1"),
            "",
            "sk-no-key-required",
            "ornith-1.5-9b",
            {},
            true,
            true,
            "/chat/completions",
            "/models",
            "",
            8192,
            "chat-completions"};
}

inline OpenAIProviderConfig anthropicConfig() {
    OpenAIProviderConfig cfg;
    cfg.name = "anthropic";
    cfg.baseUrl = "https://api.anthropic.com";
    cfg.apiKeyEnvVar = "ANTHROPIC_API_KEY";
    cfg.defaultModel = "claude-sonnet-5-5";
    cfg.supportsTools = true;
    cfg.supportsTopK = false;
    cfg.chatEndpoint = "/v1/messages";
    cfg.modelsEndpoint = "/v1/models";
    cfg.defaultMaxTokens = 32000;
    cfg.apiMode = "anthropic-messages";
    cfg.extraHeaders["anthropic-version"] = "2023-06-01";
    return cfg;
}

inline OpenAIProviderConfig geminiConfig() {
    OpenAIProviderConfig cfg;
    cfg.name = "gemini";
    cfg.baseUrl = "https://generativelanguage.googleapis.com/v1beta/openai";
    cfg.apiKeyEnvVar = "GEMINI_API_KEY";
    cfg.defaultModel = "gemini-3.5-flash";
    cfg.supportsTools = true;
    cfg.supportsTopK = false;
    cfg.chatEndpoint = "/chat/completions";
    cfg.modelsEndpoint = "/models";
    cfg.defaultMaxTokens = 65536;
    cfg.apiMode = "chat-completions";
    return cfg;
}

}  // namespace leviathan::providers
