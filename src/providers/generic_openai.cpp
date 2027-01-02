#include <cmath>
// =============================================================================
// agent-lib-LEVIATHAN — GenericOpenAI Client Implementation
// =============================================================================

#include "generic_openai.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <iostream>
#include <regex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <atomic>

#include "error_text.hpp"
#include "rate_gate.hpp"
#include "../core/run_control.hpp"  // runIsActive / g_running

namespace leviathan::providers {

// Parse OpenAI-compatible usage objects (chat completions + responses API).
static bool parseUsageJson(const Json::Value& u, long long& prompt, long long& completion,
                           long long& cached, long long& total) {
    if (!u.isObject()) return false;
    bool any = false;
    auto take = [&](const char* key, long long& out) {
        if (u.isMember(key) && u[key].isNumeric()) {
            out = u[key].asInt64();
            any = true;
        }
    };
    take("prompt_tokens", prompt);
    take("completion_tokens", completion);
    take("input_tokens", prompt);
    take("output_tokens", completion);
    take("total_tokens", total);
    if (u.isMember("prompt_tokens_details") && u["prompt_tokens_details"].isObject()) {
        const auto& d = u["prompt_tokens_details"];
        if (d.isMember("cached_tokens") && d["cached_tokens"].isNumeric()) {
            cached = d["cached_tokens"].asInt64();
            any = true;
        }
    }
    if (u.isMember("input_tokens_details") && u["input_tokens_details"].isObject()) {
        const auto& d = u["input_tokens_details"];
        if (d.isMember("cached_tokens") && d["cached_tokens"].isNumeric()) {
            cached = d["cached_tokens"].asInt64();
            any = true;
        }
    }
    // DeepSeek reports cache hits at the top level; prompt_tokens already
    // includes them (cached is a subset of prompt, same as OpenAI).
    if (u.isMember("prompt_cache_hit_tokens") && u["prompt_cache_hit_tokens"].isNumeric()) {
        cached = u["prompt_cache_hit_tokens"].asInt64();
        any = true;
    }
    if (total == 0) total = prompt + completion;
    return any;
}

// Anthropic reports input_tokens EXCLUDING cache reads/creation, and repeats
// cumulative fields across message_start / message_delta. Track each part by
// assignment (never +=) and derive the normalized numbers: prompt = all input
// incl. cache, cached = the cache-read subset, so cost math clamps correctly.
static void applyAnthropicUsage(const Json::Value& u, AnthropicUsage& a, long long& prompt,
                                long long& completion, long long& cached, long long& total) {
    if (!u.isObject()) return;
    auto num = [&](const char* k, long long& out) {
        if (u.isMember(k) && u[k].isNumeric()) out = u[k].asInt64();
    };
    num("input_tokens", a.input);
    num("cache_read_input_tokens", a.cacheRead);
    num("cache_creation_input_tokens", a.cacheCreate);
    num("output_tokens", completion);
    prompt = a.input + a.cacheRead + a.cacheCreate;
    cached = a.cacheRead;
    total = prompt + completion;
}

static std::string generateOpenCodeSessionId() {
    static std::atomic<uint64_t> counter{0};
    auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    auto c = counter.fetch_add(1, std::memory_order_relaxed);
    char buf[128];
    snprintf(buf, sizeof(buf), "leviathan-%llx-%llx", (unsigned long long)now, (unsigned long long)c);
    return buf;
}

static bool sleepInterruptible(std::chrono::milliseconds total) {
    auto deadline = std::chrono::steady_clock::now() + total;
    while (g_running && std::chrono::steady_clock::now() < deadline) {
        auto remaining = deadline - std::chrono::steady_clock::now();
        auto step = std::min(std::chrono::duration_cast<std::chrono::milliseconds>(remaining),
                             std::chrono::milliseconds(100));
        if (step.count() > 0)
            std::this_thread::sleep_for(step);
    }
    return g_running;
}

static std::string base64UrlDecode(std::string input) {
    for (char& c : input) {
        if (c == '-')
            c = '+';
        else if (c == '_')
            c = '/';
    }
    while (input.size() % 4)
        input.push_back('=');

    static const std::string chars =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int val = 0;
    int valb = -8;
    for (unsigned char c : input) {
        if (c == '=')
            break;
        int idx = chars.find(c);
        if (idx == (int)std::string::npos)
            continue;
        val = (val << 6) + idx;
        valb += 6;
        if (valb >= 0) {
            out.push_back(char((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

std::string GenericOpenAIClient::resolveCodexAccountId(const std::string& token) {
    const char* home = std::getenv("HOME");
    if (home && home[0]) {
        // Prefer pi's refreshed OpenAI Codex OAuth store when present.
        {
            std::ifstream f(std::string(home) + "/.pi/agent/auth.json");
            if (f.good()) {
                Json::Value root;
                Json::CharReaderBuilder reader;
                std::string errs;
                if (Json::parseFromStream(reader, f, &root, &errs) &&
                    root.isMember("openai-codex") && root["openai-codex"].isObject()) {
                    const Json::Value& codex = root["openai-codex"];
                    if (codex.isMember("accountId") && codex["accountId"].isString())
                        return codex["accountId"].asString();
                    if (codex.isMember("account_id") && codex["account_id"].isString())
                        return codex["account_id"].asString();
                }
            }
        }

        // Legacy Codex CLI store.
        std::ifstream f(std::string(home) + "/.codex/auth.json");
        if (f.good()) {
            Json::Value root;
            Json::CharReaderBuilder reader;
            std::string errs;
            if (Json::parseFromStream(reader, f, &root, &errs) && root.isMember("tokens") &&
                root["tokens"].isObject() && root["tokens"].isMember("account_id") &&
                root["tokens"]["account_id"].isString()) {
                return root["tokens"]["account_id"].asString();
            }
        }
    }

    size_t first = token.find('.');
    size_t second = first == std::string::npos ? std::string::npos : token.find('.', first + 1);
    if (first == std::string::npos || second == std::string::npos || second <= first + 1) {
        throw std::runtime_error(
            "openai-codex auth token is not a JWT and no account_id was found in "
            "~/.codex/auth.json");
    }

    std::string payload = base64UrlDecode(token.substr(first + 1, second - first - 1));
    Json::Value root;
    Json::CharReaderBuilder reader;
    std::string errs;
    std::istringstream ss(payload);
    if (!Json::parseFromStream(reader, ss, &root, &errs)) {
        throw std::runtime_error("failed to parse openai-codex JWT payload: " + errs);
    }
    const std::string claim = "https://api.openai.com/auth";
    if (root.isMember(claim) && root[claim].isObject() &&
        root[claim].isMember("chatgpt_account_id") &&
        root[claim]["chatgpt_account_id"].isString()) {
        return root[claim]["chatgpt_account_id"].asString();
    }
    throw std::runtime_error("failed to extract chatgpt_account_id from openai-codex token");
}

// ---------------------------------------------------------------------------
// Constructor
// ---------------------------------------------------------------------------
GenericOpenAIClient::GenericOpenAIClient(const OpenAIProviderConfig& cfg)
    : config_(cfg),
      apiKey_(cfg.resolveApiKey()),
      model_(cfg.defaultModel),
      maxTokens_(cfg.defaultMaxTokens) {
}

// ---------------------------------------------------------------------------
// Build OpenAI-compatible JSON request body
// ---------------------------------------------------------------------------
Json::Value GenericOpenAIClient::buildRequestBody(const ChatMessages& msgs, bool stream) const {
    if (config_.apiMode == "anthropic-messages") {
        Json::Value body;
        body["model"] = model_;
        body["max_tokens"] = maxTokens_;
        body["stream"] = stream;
        if (temperature_ >= 0.0 && temperature_ <= 1.0) body["temperature"] = temperature_;
        if (topP_ > 0.0 && topP_ < 1.0) body["top_p"] = topP_;
        if (topK_ > 0) body["top_k"] = topK_;
        std::string system;
        Json::Value msgsJ(Json::arrayValue);
        bool anyMessage = false;
        for (const auto& m : msgs) {
            if (m.role == ChatRole::SYSTEM) {
                if (!system.empty()) system += "\n\n";
                system += m.content;
                continue;
            }
            std::string role = (m.role == ChatRole::ASSISTANT) ? "assistant" : "user";
            std::string text = m.content;
            if (m.role == ChatRole::TOOL) {
                role = "user";
                text = "[tool result " + (m.name.empty() ? std::string("tool") : m.name) +
                       (m.toolCallId.empty() ? "" : " #" + m.toolCallId) + "] " + text;
            }
            if (text.empty()) continue;
            Json::Value item;
            item["role"] = role;
            item["content"] = text;
            msgsJ.append(item);
            anyMessage = true;
        }
        if (!anyMessage) {
            Json::Value item;
            item["role"] = "user";
            item["content"] = "Continue.";
            msgsJ.append(item);
        }
        if (!system.empty()) body["system"] = system;
        body["messages"] = msgsJ;
        return body;
    }
    if (config_.apiMode == "openai-codex-responses") {
        Json::Value body;
        body["model"] = model_;
        body["store"] = false;
        body["stream"] = true;
        body["text"]["verbosity"] = "low";
        body["include"].append("reasoning.encrypted_content");
        body["tool_choice"] = "auto";
        body["parallel_tool_calls"] = true;
        {
            std::string effort = config_.reasoningEffort.empty()
                                     ? "high"
                                     : config_.reasoningEffort;
            body["reasoning"]["effort"] = effort;
            body["reasoning"]["summary"] = "auto";
        }

        std::string instructions;
        Json::Value input(Json::arrayValue);
        for (const auto& m : msgs) {
            if (m.role == ChatRole::SYSTEM) {
                if (!instructions.empty())
                    instructions += "\n\n";
                instructions += m.content;
                continue;
            }

            if (m.role == ChatRole::ASSISTANT) {
                Json::Value item;
                item["type"] = "message";
                item["role"] = "assistant";
                item["status"] = "completed";
                Json::Value part;
                part["type"] = "output_text";
                part["text"] = m.content;
                part["annotations"] = Json::arrayValue;
                item["content"].append(part);
                input.append(item);
            } else if (m.role == ChatRole::TOOL) {
                Json::Value item;
                item["type"] = "function_call_output";
                item["call_id"] = m.toolCallId;
                item["output"] = m.content;
                input.append(item);
            } else {
                Json::Value item;
                item["role"] = "user";
                Json::Value part;
                part["type"] = "input_text";
                part["text"] = m.content;
                item["content"].append(part);
                input.append(item);
            }
        }
        body["instructions"] = instructions.empty() ? "You are a helpful assistant." : instructions;
        if (input.empty()) {
            Json::Value fallback;
            fallback["role"] = "user";
            fallback["content"][0]["type"] = "input_text";
            fallback["content"][0]["text"] = "Continue from the embedded system/history prompt.";
            input.append(fallback);
        }
        body["input"] = input;
        return body;
    }

    Json::Value body;
    body["model"] = model_;
    if (config_.name == "subq") {
        // SubQ Savant: temperature must be 1 (or omitted) — never send custom.
        body["temperature"] = 1.0;
    } else {
        body["temperature"] = temperature_;
    }
    body["top_p"] = topP_;
    bool allowTopK = config_.supportsTopK;
    auto topKIt = modelTopKSupport_.find(model_);
    if (topKIt != modelTopKSupport_.end())
        allowTopK = topKIt->second;
    if (topK_ > 0 && allowTopK && config_.name != "gemini")
        body["top_k"] = topK_;
    // Test-time compute / reasoning — default to high for OpenAI-compatible
    // providers that support it. Gemini AI Studio's OpenAI compat endpoint
    // rejects unknown reasoning_effort on some models; omit it there.
    const bool local = config_.name == "ollama" || config_.name == "llamacpp";
    if (local) {
        // Ollama answers 400 when a model that cannot think is sent an effort,
        // so say nothing unless the operator chose a level.
        const bool off = thinkingLevel_ == "none" || thinkingLevel_ == "off";
        if (config_.name == "llamacpp") {
            // llama-server has no effort scale; its templates take a switch.
            if (!thinkingLevel_.empty())
                body["chat_template_kwargs"]["enable_thinking"] = !off;
        } else if (!thinkingLevel_.empty()) {
            body["reasoning_effort"] = off ? "none" : thinkingLevel_ == "minimal" ? "low" : thinkingLevel_;
        }
    } else if (config_.name != "gemini") {
        std::string effort =
            config_.reasoningEffort.empty() ? "high" : config_.reasoningEffort;
        if (config_.name == "subq" && effort == "none") effort = "minimal";
        body["reasoning_effort"] = effort;
    }
    if (presencePenalty_ != 0.0)
        body["presence_penalty"] = presencePenalty_;
    if (frequencyPenalty_ != 0.0)
        body["frequency_penalty"] = frequencyPenalty_;
    body["max_tokens"] = maxTokens_;
    body["stream"] = stream;

    Json::Value messages(Json::arrayValue);
    bool anyUserOrAssistant = false;
    for (const auto& m : msgs) {
        // Drop whitespace-only content — some gateways treat "" as empty chat.
        if (m.content.find_first_not_of(" \t\n\r") == std::string::npos &&
            m.role != ChatRole::TOOL)
            continue;
        Json::Value msg;
        msg["role"] = ChatMessage::roleName(m.role);
        msg["content"] = m.content;
        if (m.role == ChatRole::TOOL) {
            msg["tool_call_id"] = m.toolCallId;
            msg["name"] = m.name;
        }
        if (m.role == ChatRole::USER || m.role == ChatRole::ASSISTANT)
            anyUserOrAssistant = true;
        messages.append(msg);
    }
    if (!anyUserOrAssistant || messages.empty()) {
        Json::Value msg;
        msg["role"] = "user";
        msg["content"] =
            "Continue from system context. Emit the next step or a final answer.";
        messages.append(msg);
    }
    body["messages"] = messages;

    return body;
}

// ---------------------------------------------------------------------------
// Non-streaming generate
// ---------------------------------------------------------------------------
std::string GenericOpenAIClient::generate(const ChatMessages& msgs) {
    if (config_.apiMode == "openai-codex-responses") {
        std::string out;
        generateStream(msgs, [&](const std::string& token, bool) { out += token; });
        return out;
    }

    Json::Value body = buildRequestBody(msgs, false);
    applyPromptCacheKey(body);
    std::string response = httpPost(config_.baseUrl + config_.chatEndpoint, body);

    Json::Value root;
    Json::CharReaderBuilder reader;
    std::string errs;
    std::istringstream ss(response);
    if (!Json::parseFromStream(reader, ss, &root, &errs)) {
        throw std::runtime_error("Failed to parse JSON response: " + errs);
    }

    if (root.isMember("error")) {
        std::string errMsg = "unknown error";
        auto& err = root["error"];
        if (err.isObject() && err.isMember("message"))
            errMsg = err["message"].asString();
        else if (err.isString())
            errMsg = err.asString();
        lastStats_.anyContent = false;
        lastStats_.finishReason = "error";
        lastStats_.lastError = errMsg;
        throw std::runtime_error("API error: " + errMsg);
    }

    if (root.isMember("usage")) {
        if (config_.apiMode == "anthropic-messages") {
            AnthropicUsage au;
            applyAnthropicUsage(root["usage"], au, lastStats_.promptTokens,
                                lastStats_.completionTokens, lastStats_.cachedTokens,
                                lastStats_.totalTokens);
        } else {
            parseUsageJson(root["usage"], lastStats_.promptTokens,
                           lastStats_.completionTokens, lastStats_.cachedTokens,
                           lastStats_.totalTokens);
        }
    }
    if (config_.apiMode == "anthropic-messages") {
        std::string content;
        if (root.isMember("content") && root["content"].isArray()) {
            for (const auto& blk : root["content"]) {
                if (blk.isObject() && blk.get("type", "").asString() == "text" &&
                    blk.isMember("text") && blk["text"].isString()) {
                    if (!content.empty()) content += "\n";
                    content += blk["text"].asString();
                }
            }
        }
        lastStats_.anyContent = !content.empty();
        std::string stop = root.get("stop_reason", "").asString();
        lastStats_.finishReason = stop.empty() ? (content.empty() ? "empty" : "stop") : stop;
        lastStats_.lastError.clear();
        return content;
    }
    auto& choices = root["choices"];
    if (choices.size() > 0) {
        auto& msg = choices[0]["message"];
        std::string content = msg["content"].asString();
        lastStats_.anyContent = !content.empty();
        if (choices[0].isMember("finish_reason") && !choices[0]["finish_reason"].isNull())
            lastStats_.finishReason = choices[0]["finish_reason"].asString();
        else
            lastStats_.finishReason = content.empty() ? "empty" : "stop";
        lastStats_.lastError.clear();
        return content;
    }

    lastStats_.anyContent = false;
    lastStats_.finishReason = "empty";
    lastStats_.lastError.clear();
    return "";
}

// ---------------------------------------------------------------------------
// Streaming generate
// ---------------------------------------------------------------------------
void GenericOpenAIClient::generateStream(const ChatMessages& msgs, StreamCallback cb) {
    abortGeneration_.store(false, std::memory_order_release);
    lastStats_ = StreamStats{};
    Json::Value body = buildRequestBody(msgs, true);
    // Ask OpenAI-compatible gateways that support it to include the usage
    // object in the final streamed chunk (cost/token accounting).
    // gemini: Google's OpenAI-compat docs (aistudio.google.com/docs/openai)
    // show stream_options={'include_usage': True} and read chunk.usage.
    if (config_.apiMode != "anthropic-messages" &&
        (config_.name == "deepseek" || config_.name == "openrouter" ||
         config_.name == "subq" || config_.name == "opencode-go" ||
         config_.name == "gemini" || config_.name == "ollama" ||
         config_.name == "llamacpp")) {
        body["stream_options"] = Json::Value(Json::objectValue);
        body["stream_options"]["include_usage"] = true;
    }
    applyPromptCacheKey(body);
    httpPost(config_.baseUrl + config_.chatEndpoint, body, cb, true);
    if (cb && !lastStats_.anyContent && !finalDelivered_) {
        // Ensure the consumer's parser/loop sees a final flush even when the
        // upstream never emitted any content. Without this, an empty response
        // (refusal, content_filter, dead model) leaves the agent loop with no
        // observable signal and it silently completes the turn.
        cb("", true);
    }
}

// ---------------------------------------------------------------------------
// HTTP POST (shared between streaming and non-streaming)
// ---------------------------------------------------------------------------
auth::Credential GenericOpenAIClient::signer(const std::string& url, const std::string& refused) const {
    const auth::Provider* p = auth::provider(config_.name);
    if (!p) {
        auth::Credential c;
        c.key = apiKey_;
        return c;
    }
    auth::Credential now = auth::forRequest(config_.name, config_.apiKeyEnvVar, config_.defaultApiKeyFallback, refused,
                                            [this] { return generationAborted() || !g_running; });
    if (!now.own) return now;
    if (!auth::ownAddress(*p, url)) throw std::runtime_error("the " + p->label + " sign-in is not for " + auth::hostOf(url));
    if (now.problem.empty()) return now;
    if (generationAborted() || !g_running) throw std::runtime_error("cancelled");
    // "CURL error" is what the harness knows as passing, and tries again.
    if (now.passing) throw ProviderError("CURL error: the " + p->label + " sign-in couldn't be renewed: " + now.problem, 0, false);
    throw ProviderError("HTTP 401 — the " + p->label + " sign-in is over: " + now.problem + ". Sign in again with /login " + p->word + " or leviathan login " + p->word, 401, false);
}

std::string GenericOpenAIClient::httpPost(const std::string& url, const Json::Value& body,
                                          StreamCallback cb, bool stream) {
    // Serialize body once (doesn't change across retries)
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    std::string bodyStr = Json::writeString(writer, body);

    // One retry policy for both failure classes: at most maxRetries_ retries
    // AND at most retryBudgetMs_ of total waiting. Running out of either means
    // "retries exhausted": the error is typed so the harness fails over
    // instead of multiplying the wait with its own retries.
    int waitedMs = 0;
    auto nextWaitMs = [&](int retry, long retryAfterMs) {
        int w = static_cast<int>(std::min<double>(
            static_cast<double>(retryBaseDelayMs_) * std::pow(retryMultiplier_, retry),
            static_cast<double>(retryMaxDelayMs_)));
        if (retryAfterMs > 0) w = static_cast<int>(std::min<long>(retryAfterMs, 1L << 30));
        return std::max(w, 100);
    };
    auto announceRetry = [&](RetrySignal::Kind kind, long status, int attempt, int waitMs,
                             const std::string& reason, bool shared = false) {
        if (retryCb_) {
            RetrySignal rs;
            rs.kind = kind;
            rs.attempt = attempt;
            rs.maxAttempts = maxRetries_;
            rs.httpStatus = status;
            rs.curlError = kind == RetrySignal::Kind::Network ? reason : std::string();
            rs.backoffMs = waitMs;
            rs.reason = reason;
            rs.shared = shared;
            retryCb_(rs);
        } else if (!quietLogs_) {
            // Headless: nobody installed a callback, so say it on stderr.
            std::cerr << "[LEVIATHAN:RETRY] "
                      << (kind == RetrySignal::Kind::Http ? "http=" + std::to_string(status)
                                                          : std::string("net"))
                      << " attempt=" << attempt << "/" << maxRetries_ << " wait=" << waitMs
                      << "ms reason=" << reason << "\n";
        }
    };

    // Another session on this key may have been refused a moment ago. Wait along
    // with it rather than collect a refusal of our own; that costs no retry, but
    // it does count against the same budget.
    auth::Credential signedBy = signer(url);
    std::string key = signedBy.key;
    bool renewed = false;
    // A renewed token is still the same account, and the same limit.
    const std::string route = providers::RateGate::route(
        config_.baseUrl, model_, signedBy.own && signedBy.oauth ? "account:" + config_.name : key);
    auto waitMyTurn = [&] {
        for (;;) {
            const auto slot = providers::RateGate::instance().slot(
                route, std::chrono::milliseconds(std::max(0, retryBudgetMs_ - waitedMs)));
            const int ms = static_cast<int>(slot.wait.count());
            if (ms <= 0) return;
            if (ms >= 1000) announceRetry(RetrySignal::Kind::Http, 429, 0, ms, "rate limited in another session", true);
            if (!sleepInterruptible(slot.wait)) throw std::runtime_error("cancelled during retry backoff");
            waitedMs += ms;
            if (!providers::RateGate::instance().stale(route, slot)) return;
        }
    };

    for (int retry = 0; retry <= maxRetries_; retry++) {
        waitMyTurn();
        if (retry) key = (signedBy = signer(url)).key;
        CURL* curl = curl_easy_init();
        if (!curl)
            throw std::runtime_error("Failed to initialize CURL");

        std::string responseBuffer;
        // Track whether any real payload reached the consumer. A retry after
        // that point would re-stream into a live parser (duplicate text and
        // duplicate executed actions), so it is only safe while this is false.
        // Empty heartbeat calls (cb("", false)) do not count.
        bool delivered = false;
        finalDelivered_ = false;
        StreamCallback guardedCb = cb;
        if (cb) {
            guardedCb = [this, &delivered, cb](const std::string& tok, bool isFinal) {
                if (!tok.empty() || isFinal) delivered = true;
                if (isFinal) finalDelivered_ = true;
                cb(tok, isFinal);
            };
        }
        StreamCtx ctx{guardedCb,
                      {},
                      {},
                      config_.apiMode == "openai-codex-responses",
                      config_.apiMode == "anthropic-messages",
                      false,
                      /*anyContent=*/false,
                      /*finishReason=*/{},
                      /*httpStatus=*/0};
        ctx.stallTimeoutSec = streamStallTimeoutSec_;
        // SubQ Savant can spend minutes reasoning before the first visible
        // content chunk (encrypted reasoning isn't streamed as text). Keep the
        // transport alive longer than the generic 45s stall window; the UI
        // still surfaces silence as "stalled" after its own threshold.
        if (config_.name == "subq" && model_.find("savant") != std::string::npos)
            ctx.stallTimeoutSec = std::max(ctx.stallTimeoutSec, 300);
        ctx.abortFlag = &abortGeneration_;

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, bodyStr.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)bodyStr.size());
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 120L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);

        struct curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, "Content-Type: application/json");
        if (config_.apiMode == "anthropic-messages") {
            bool oauth = key.rfind("sk-ant-oat", 0) == 0;
            if (oauth) {
                std::string authHeader = "Authorization: Bearer " + key;
                headers = curl_slist_append(headers, authHeader.c_str());
                headers = curl_slist_append(
                    headers, "anthropic-beta: claude-code-20250219,oauth-2025-04-20");
            } else {
                std::string keyHeader = "x-api-key: " + key;
                headers = curl_slist_append(headers, keyHeader.c_str());
            }
        } else {
            std::string authHeader = "Authorization: Bearer " + key;
            headers = curl_slist_append(headers, authHeader.c_str());
        }
        if (config_.apiMode == "openai-codex-responses") {
            std::string accountHeader = "chatgpt-account-id: " + resolveCodexAccountId(key);
            headers = curl_slist_append(headers, "Accept: text/event-stream");
            headers = curl_slist_append(headers, "OpenAI-Beta: responses=experimental");
            headers = curl_slist_append(headers, accountHeader.c_str());
            headers = curl_slist_append(headers, "originator: pi");
            headers = curl_slist_append(headers, "User-Agent: pi (linux; leviathan)");
        }
        for (const auto& [k, v] : config_.extraHeaders) {
            std::string h = k + ": " + v;
            headers = curl_slist_append(headers, h.c_str());
        }
        if (config_.name == "opencode-go") {
            std::string sess = "x-opencode-session: " + generateOpenCodeSessionId();
            headers = curl_slist_append(headers, sess.c_str());
        }
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCb);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &ctx);

        if (stream) {
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, streamCb);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
            curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, abortCheckCb);
            curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);
            curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
            // Stream timeouts — free/slow models (opencode flash, etc.) routinely
            // pause >4s between tokens and run well past 30s per generation.
            // The OLD knobs (LOW_SPEED 4s@200B + TIMEOUT_MS 30s) killed live
            // turns with "CURL error: Timeout was reached" while the operator
            // touched nothing. Ctrl-C still aborts via abortCheckCb/g_running.
            //
            // No total wall-clock cap (0). Low-speed trips on a dead pipe.
            // Align with streamStallTimeoutSec when set (default 45); else 90.
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 0L);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 0L);
            long lowSpeed =
                ctx.stallTimeoutSec > 0 ? static_cast<long>(ctx.stallTimeoutSec) : 90L;
            if (lowSpeed < 15L) lowSpeed = 15L;
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, lowSpeed);
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
        } else {
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCb);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &responseBuffer);
        }

        CURLcode res = curl_easy_perform(curl);
        if (stream && res == CURLE_OK) {
            // Peer closed without the trailing blank line: flush the last event
            // (usage / finish_reason often live there).
            std::vector<SseEvent> tail;
            ctx.sse.finish(tail);
            for (const auto& ev : tail) processSseData(&ctx, ev.data);
        }
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        ctx.httpStatus = httpCode;
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res != CURLE_OK) {
            bool isRetryable =
                (res == CURLE_RECV_ERROR || res == CURLE_SEND_ERROR || res == CURLE_PARTIAL_FILE ||
                 res == CURLE_GOT_NOTHING || res == CURLE_OPERATION_TIMEDOUT);
            // Mid-stream failure after bytes reached the consumer: surface it
            // ("CURL error: ..." is classified transient by the harness, which
            // knows whether an action already ran) instead of replaying.
            bool netExhausted = false;
            if (isRetryable && !delivered) {
                int waitMs = nextWaitMs(retry, 0);
                if (retry < maxRetries_ && waitedMs + waitMs <= retryBudgetMs_) {
                    announceRetry(RetrySignal::Kind::Network, 0, retry + 1, waitMs,
                                  curl_easy_strerror(res));
                    if (!sleepInterruptible(std::chrono::milliseconds(waitMs)))
                        throw std::runtime_error("cancelled during retry backoff");
                    waitedMs += waitMs;
                    continue;
                }
                netExhausted = true;
            }
            lastStats_.anyContent = false;
            lastStats_.finishReason = "curl_error";
            lastStats_.lastError = curl_easy_strerror(res);
            lastStats_.httpStatus = httpCode;
            // Generation cut: leftover thinking after a completed action batch.
            // abortCheckCb → ABORTED_BY_CALLBACK; writeCb return 0 → WRITE_ERROR.
            if (generationAborted() &&
                (res == CURLE_ABORTED_BY_CALLBACK || res == CURLE_WRITE_ERROR)) {
                lastStats_.finishReason = "generation_cut";
                lastStats_.anyContent = ctx.anyContent || lastStats_.anyContent;
                lastStats_.httpStatus = httpCode;
                return stream ? std::string() : responseBuffer;
            }
            // Stream stall (progress guard) also aborts via ABORTED_BY_CALLBACK
            // or WRITE_ERROR, but it is NOT an operator cancel. Distinct retryable
            // class so the harness retries / falls back instead of lying
            // "cancelled by operator" when the model just went silent mid-thought.
            if ((res == CURLE_ABORTED_BY_CALLBACK || res == CURLE_WRITE_ERROR) &&
                ctx.finishReason == "stream_stall") {
                lastStats_.finishReason = "stream_stall";
                lastStats_.anyContent = ctx.anyContent;
                lastStats_.lastError = "stream stall: no bytes for " +
                                       std::to_string(ctx.stallTimeoutSec) + "s";
                throw std::runtime_error(lastStats_.lastError);
            }
            // Operator stop (Ctrl-X) trips XFERINFO abort — not a transport failure.
            if (res == CURLE_ABORTED_BY_CALLBACK || !g_running) {
                throw std::runtime_error("cancelled");
            }
            throw ProviderError(std::string("CURL error: ") + curl_easy_strerror(res), 0,
                                netExhausted);
        }

        if (httpCode >= 400) {
            std::string errorBody =
                stream ? (ctx.lastErrorBody.empty() ? ctx.sse.pending() : ctx.lastErrorBody)
                       : responseBuffer;
            bool isRetryable =
                (httpCode == 429) || httpCode == 502 || httpCode == 503 || httpCode == 504 ||
                (httpCode == 413 && errorBody.find("rate_limit_exceeded") != std::string::npos);

            // Revoked, or out of date sooner than it said: once, with a new one.
            const bool refused = auth::refusesToken(config_.name, httpCode, errorBody);
            if (refused && !delivered && !renewed) {
                renewed = true;
                auth::Credential next = signer(url, key);
                if (!next.key.empty() && next.key != key) {
                    signedBy = next;
                    key = next.key;
                    --retry;
                    continue;
                }
            }

            const std::string errMsg = extractProviderError(errorBody);
            bool httpExhausted = false;
            long askedMs = 0;
            if (isRetryable && !delivered) {
                // Gemini says it in the body: "retryDelay": "38s".
                if (ctx.retryAfterMs <= 0) ctx.retryAfterMs = retryDelayMs(errorBody);
                askedMs = ctx.retryAfterMs;
                int waitMs = nextWaitMs(retry, ctx.retryAfterMs);
                if (httpCode == 429 || httpCode == 413)
                    providers::RateGate::instance().refused(route, std::chrono::milliseconds(waitMs));
                if (retry < maxRetries_ && waitedMs + waitMs <= retryBudgetMs_) {
                    announceRetry(RetrySignal::Kind::Http, httpCode, retry + 1, waitMs, errMsg);
                    if (!sleepInterruptible(std::chrono::milliseconds(waitMs)))
                        throw std::runtime_error("cancelled during retry backoff");
                    waitedMs += waitMs;
                    continue;
                }
                httpExhausted = true;
            }
            lastStats_.anyContent = ctx.anyContent;
            lastStats_.finishReason = "http_" + std::to_string(httpCode);
            lastStats_.lastError = errMsg;
            lastStats_.httpStatus = httpCode;
            std::string text = "HTTP " + std::to_string(httpCode) + " — " + errMsg;
            if (httpExhausted && askedMs > 0) text += " (asks to wait " + waitText(askedMs) + ")";
            if (httpExhausted)
                text += " (provider retries exhausted after " + std::to_string(waitedMs) + "ms)";
            if (const auth::Provider* p = refused ? auth::provider(config_.name) : nullptr)
                text += ". Sign in with /login " + p->word + " or leviathan login " + p->word;
            throw ProviderError(text, httpCode, httpExhausted);
        }
        // Streams that just end (no [DONE], no message_stop) still owe the
        // consumer one terminal flush.
        if (stream && cb && !finalDelivered_) ctx.cb("", true);
        lastStats_.anyContent = ctx.anyContent;
        lastStats_.finishReason = ctx.finishReason.empty() ? std::string("stop") : ctx.finishReason;
        lastStats_.httpStatus = httpCode;
        // HTTP 200 carrying an error (JSON error body, Anthropic `error` event,
        // Codex response.failed) is not a normal stop: report the provider's
        // message so the harness shows the real reason for the empty turn.
        if (stream && !ctx.lastErrorBody.empty() &&
            (ctx.finishReason == "error" || !ctx.anyContent)) {
            lastStats_.finishReason = "error";
            lastStats_.lastError = extractProviderError(ctx.lastErrorBody);
        }
        lastStats_.promptTokens = ctx.promptTokens;
        lastStats_.completionTokens = ctx.completionTokens;
        lastStats_.cachedTokens = ctx.cachedTokens;
        lastStats_.totalTokens = ctx.totalTokens;
        return responseBuffer;
    }  // retry loop
    throw std::runtime_error("max retries exceeded");
}

// Retry-After (delta-seconds form) so a 429 that says "come back in 60s" is
// honored, or recognized as longer than our whole budget.
size_t GenericOpenAIClient::headerCb(char* buf, size_t sz, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<StreamCtx*>(userdata);
    size_t n = sz * nmemb;
    std::string line(buf, n);
    for (auto& ch : line) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (line.rfind("retry-after:", 0) == 0) {
        try {
            double secs = std::stod(line.substr(12));
            if (secs >= 0 && secs < 86400) ctx->retryAfterMs = static_cast<long>(secs * 1000);
        } catch (...) {
        }
    }
    return n;
}

// ---------------------------------------------------------------------------
// CURL write callback (non-streaming)
// ---------------------------------------------------------------------------
size_t GenericOpenAIClient::writeCb(void* ptr, size_t sz, size_t nmemb, void* userdata) {
    auto* buf = static_cast<std::string*>(userdata);
    size_t total = sz * nmemb;
    buf->append(static_cast<char*>(ptr), total);
    return total;
}

// ---------------------------------------------------------------------------
// One complete SSE event payload -> consumer callback + usage/finish state
// ---------------------------------------------------------------------------
void GenericOpenAIClient::processSseData(StreamCtx* ctx, const std::string& data) {
    // Check for [DONE] signal
    if (data == "[DONE]") {
        ctx->cb("", true);
        return;
    }

    // Parse JSON
    Json::Value root;
    Json::CharReaderBuilder reader;
    std::string errs;
    std::istringstream ss(data);
    if (!Json::parseFromStream(reader, ss, &root, &errs))
        return;

    // Usage may arrive on any chunk (often the final chunk with empty
    // choices). Capture before the choices empty-check returns.
    if (!ctx->anthropicMessages && root.isMember("usage"))
        parseUsageJson(root["usage"], ctx->promptTokens, ctx->completionTokens,
                       ctx->cachedTokens, ctx->totalTokens);
    if (root.isMember("response") && root["response"].isObject() &&
        root["response"].isMember("usage"))
        parseUsageJson(root["response"]["usage"], ctx->promptTokens,
                       ctx->completionTokens, ctx->cachedTokens, ctx->totalTokens);

    if (ctx->anthropicMessages) {
        std::string type = root.get("type", "").asString();
        if (type == "message_start" && root.isMember("message") &&
            root["message"].isObject() && root["message"].isMember("usage")) {
            applyAnthropicUsage(root["message"]["usage"], ctx->anthUsage, ctx->promptTokens,
                                ctx->completionTokens, ctx->cachedTokens, ctx->totalTokens);
        } else if (type == "content_block_delta" && root.isMember("delta") &&
                   root["delta"].isObject()) {
            const auto& d = root["delta"];
            std::string dtype = d.get("type", "").asString();
            std::string text;
            bool thinking = false;
            if (dtype == "text_delta") {
                text = d.get("text", "").asString();
            } else if (dtype == "thinking_delta") {
                text = d.get("thinking", "").asString();
                thinking = true;
            }
            if (!text.empty()) {
                if (!thinking) ctx->anyContent = true;
                ctx->cb(thinking ? std::string("\x01") + text : text, false);
            }
        } else if (type == "message_delta") {
            if (root.isMember("delta") && root["delta"].isObject()) {
                const auto& d = root["delta"];
                std::string stop = d.get("stop_reason", "").asString();
                if (!stop.empty()) ctx->finishReason = stop;
            }
            if (root.isMember("usage"))
                applyAnthropicUsage(root["usage"], ctx->anthUsage, ctx->promptTokens,
                                    ctx->completionTokens, ctx->cachedTokens, ctx->totalTokens);
        } else if (type == "message_stop") {
            ctx->cb("", true);
        } else if (type == "error" || root.isMember("error")) {
            ctx->lastErrorBody += data;
            ctx->finishReason = "error";
        }
        return;
    }
    if (ctx->codexResponses) {
        std::string type =
            root.isMember("type") && root["type"].isString() ? root["type"].asString() : "";
        if (type == "response.created" && root.isMember("response") &&
            root["response"].isObject() && root["response"].isMember("id") &&
            root["response"]["id"].isString()) {
            return;
        }

        // Capture finish_reason from response lifecycle events so empty
        // codex streams still surface a meaningful reason.
        if (root.isMember("response") && root["response"].isObject()) {
            const Json::Value& resp = root["response"];
            if (resp.isMember("status") && resp["status"].isString())
                ctx->finishReason = resp["status"].asString();
            if (resp.isMember("incomplete_details") && resp["incomplete_details"].isObject() &&
                resp["incomplete_details"].isMember("reason") &&
                resp["incomplete_details"]["reason"].isString())
                ctx->finishReason = resp["incomplete_details"]["reason"].asString();
        }

        if ((type == "response.output_text.delta" || type == "response.refusal.delta") &&
            root.isMember("delta") && root["delta"].isString()) {
            std::string codexDelta = root["delta"].asString();
            if (!codexDelta.empty())
                ctx->anyContent = true;
            ctx->codexSawTextDelta = true;
            ctx->cb(codexDelta, false);
        } else if (type == "response.content_part.added" && root.isMember("part") &&
                   root["part"].isObject()) {
            const Json::Value& part = root["part"];
            std::string text;
            if (part.isMember("type") && part["type"].asString() == "output_text" &&
                part.isMember("text") && part["text"].isString()) {
                text = part["text"].asString();
            } else if (part.isMember("type") && part["type"].asString() == "refusal" &&
                       part.isMember("refusal") && part["refusal"].isString()) {
                text = part["refusal"].asString();
            }
            if (!text.empty()) {
                ctx->anyContent = true;
                ctx->codexSawTextDelta = true;
                ctx->cb(text, false);
            }
        } else if (!ctx->codexSawTextDelta && type == "response.output_text.done" &&
                   root.isMember("text") && root["text"].isString() &&
                   !root["text"].asString().empty()) {
            ctx->anyContent = true;
            ctx->cb(root["text"].asString(), false);
        } else if (!ctx->codexSawTextDelta && type == "response.content_part.done" &&
                   root.isMember("part") && root["part"].isObject()) {
            const Json::Value& part = root["part"];
            std::string text;
            if (part.isMember("type") && part["type"].asString() == "output_text" &&
                part.isMember("text") && part["text"].isString()) {
                text = part["text"].asString();
            } else if (part.isMember("type") && part["type"].asString() == "refusal" &&
                       part.isMember("refusal") && part["refusal"].isString()) {
                text = part["refusal"].asString();
            }
            if (!text.empty()) {
                ctx->anyContent = true;
                ctx->cb(text, false);
            }
        } else if (!ctx->codexSawTextDelta && type == "response.output_item.done" &&
                   root.isMember("item") && root["item"].isObject()) {
            const Json::Value& item = root["item"];
            if (item.isMember("type") && item["type"].asString() == "message" &&
                item.isMember("content") && item["content"].isArray()) {
                std::string text;
                for (const auto& p : item["content"]) {
                    if (!p.isObject() || !p.isMember("type"))
                        return;
                    std::string partType = p["type"].asString();
                    if (partType == "output_text" && p.isMember("text") && p["text"].isString())
                        text += p["text"].asString();
                    else if (partType == "refusal" && p.isMember("refusal") &&
                             p["refusal"].isString())
                        text += p["refusal"].asString();
                }
                if (!text.empty()) {
                    ctx->anyContent = true;
                    ctx->cb(text, false);
                }
            }
        } else if (type == "response.completed" || type == "response.done" ||
                   type == "response.failed" || type == "response.cancelled" ||
                   type == "response.incomplete") {
            if (type == "response.failed") {
                ctx->lastErrorBody += data;
                ctx->finishReason = "error";
            }
            ctx->cb("", true);
        } else if (type == "error" || root.isMember("error")) {
            ctx->lastErrorBody += data;
        }
        return;
    }

    auto& choices = root["choices"];
    if (choices.size() == 0)
        return;

    auto& delta = choices[0]["delta"];

    // Reasoning and content are independent fields: gateways (vLLM, llama.cpp,
    // several OpenRouter backends) send "content":"" next to the reasoning text.
    auto textOf = [&](const char* key) -> std::string {
        return delta.isMember(key) && delta[key].isString() ? delta[key].asString()
                                                            : std::string();
    };
    std::string reasoning = textOf("reasoning_content");
    if (reasoning.empty()) reasoning = textOf("reasoning");
    // Some providers (SubQ) put an encrypted reasoning token in this field
    // instead of text: one long whitespace-free base64 run. It is not a
    // thought and must not be painted as one. Streamed plaintext reasoning
    // arrives in short or space-bearing chunks, so it never matches.
    auto isOpaqueBlob = [](const std::string& s) {
        if (s.size() < 64) return false;
        for (unsigned char c : s)
            if (!(std::isalnum(c) || c == '+' || c == '/' || c == '=' || c == '.' ||
                  c == '_' || c == '-'))
                return false;
        return true;
    };
    if (isOpaqueBlob(reasoning)) reasoning.clear();
    const std::string content = textOf("content");

    if (choices[0].isMember("finish_reason") && !choices[0]["finish_reason"].isNull()) {
        std::string fr = choices[0]["finish_reason"].asString();
        if (!fr.empty()) ctx->finishReason = fr;
    }
    // Thinking tokens carry an SOH prefix for downstream routing. anyContent
    // only counts visible tokens so a reasoning-only reply still surfaces as
    // empty to the agent loop. isFinal is never set per chunk: the stream
    // terminator ([DONE] / EOF) delivers it exactly once.
    if (!reasoning.empty()) ctx->cb(std::string("\x01") + reasoning, false);
    if (!content.empty()) {
        ctx->anyContent = true;
        ctx->cb(content, false);
    }
}

// ---------------------------------------------------------------------------
// CURL write callback (streaming SSE)
// ---------------------------------------------------------------------------
size_t GenericOpenAIClient::streamCb(void* ptr, size_t sz, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<StreamCtx*>(userdata);
    if (ctx->abortFlag && ctx->abortFlag->load(std::memory_order_acquire)) {
        ctx->finishReason = "generation_cut";
        return 0;
    }
    size_t total = sz * nmemb;

    // Progress-based stall guard: if the stream sends NO bytes for a long
    // window, abort (return 0) so the harness can surface a stall instead of
    // spinning forever. This catches the "connected but frozen" hang even
    // though LOW_SPEED (90s@1B) lets a 1-byte trickle pass forever. Free models
    // that pause a few seconds between tokens are untouched — only TRUE silence
    // (zero bytes past the cutoff) aborts. Ctrl-C still works via abortCheckCb.
    auto now = std::chrono::steady_clock::now();
    if (ctx->stallTimeoutSec > 0 &&
        now - ctx->lastChunk > std::chrono::seconds(ctx->stallTimeoutSec)) {
        // Abort the transfer (return 0). The next progress tick also checks
        // this (abortCheckCb) so a lone stall with no new data aborts too.
        ctx->finishReason = "stream_stall";
        return 0;  // libcurl aborts the transfer on 0 return from WRITEFUNCTION
    }
    ctx->lastChunk = now;

    const char* bytes = static_cast<const char*>(ptr);
    // A non-SSE body (JSON error object returned at HTTP 200 or 4xx) is kept
    // whole so its message can be reported; decided on the first non-blank byte.
    if (ctx->bodyMode == 0) {
        for (size_t i = 0; i < total; ++i) {
            char ch = bytes[i];
            if (ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t') continue;
            ctx->bodyMode = (ch == '{' || ch == '[') ? 2 : 1;
            break;
        }
    }
    if (ctx->bodyMode == 2) {
        ctx->lastErrorBody.append(bytes, total);
        return total;
    }
    std::vector<SseEvent> events;
    ctx->sse.feed(bytes, total, events);
    for (const auto& ev : events)
        processSseData(ctx, ev.data);
    return total;
}

// ── CURL progress callback: abort transfer when g_running becomes false, or
// when a manifest-configured stream stall (no bytes for N seconds) elapses. ──
int GenericOpenAIClient::abortCheckCb(void* clientp, curl_off_t, curl_off_t, curl_off_t,
                                      curl_off_t) {
    if (clientp) {
        auto* ctx = static_cast<StreamCtx*>(clientp);
        if (ctx->abortFlag && ctx->abortFlag->load(std::memory_order_acquire)) {
            ctx->finishReason = "generation_cut";
            return 1;
        }
    }
    if (!g_running)
        return 1;  // abort
    if (clientp) {
        auto* ctx = static_cast<StreamCtx*>(clientp);
        auto now = std::chrono::steady_clock::now();
        if (ctx->stallTimeoutSec > 0 &&
            now - ctx->lastChunk > std::chrono::seconds(ctx->stallTimeoutSec)) {
            ctx->finishReason = "stream_stall";
            return 1;  // abort — stream silent past cutoff
        }
        // Heartbeat while waiting on first/next token so the TUI can keep
        // the spinner honest (phase "waiting on model") without fake tools.
        if (ctx->cb && now - ctx->lastHeartbeat > std::chrono::seconds(2)) {
            ctx->lastHeartbeat = now;
            try {
                ctx->cb("", false);
            } catch (...) {
            }
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Model listing
// ---------------------------------------------------------------------------
static int knownContextWindow(const std::string& provider, const std::string& modelId,
                              int fallback) {
    static const std::unordered_map<std::string, int> opencodeGo = {
        {"subq-savant-1.4-free", 4000000},  // SubQ Savant 4M (free lane on opencode-go)
        {"subq-savant-1.4", 4000000},
        {"subq-savant-latest", 4000000},
        {"deepseek-v4.1-flash", 1000000},  // live go catalog
        {"deepseek-v4-pro", 1000000},  // live go catalog
        {"glm-5.3", 1000000},  // live go catalog
        {"glm-5.3-flash", 1000000},  // live go catalog
        {"grok-4.7", 500000},  // live go catalog
        {"muse-spark-1.2-contributor", 1048576},  // live go catalog
        {"muse-spark-1.3-contributor", 1048576},  // live go catalog
        {"gpt-5.6-luna", 1050000},  // live go catalog
        {"gpt-6-luna", 1050000},  // live go catalog
        {"claude-haiku-5-5", 1000000},  // live go catalog
        {"hy3", 256000},  // live go catalog
        {"hy4", 1048576},  // live go catalog
        {"hy4-preview", 1048576},  // live go catalog
        {"hy4-flash-free", 1048576},  // live go catalog
        {"kimi-k3", 1048576},  // live go catalog
        {"kimi-k3.1-pro", 1048576},  // live go catalog
        {"mimo-v2.6-flash", 1048576},  // live go catalog
        {"mimo-v2.6-pro", 1048576},  // live go catalog
        {"minimax-m3", 1000000},  // live go catalog
        {"minimax-m3.1-flash", 1000000},  // live go catalog
        {"beam-free", 1048576},  // live go catalog
        {"iceman-contributor-free", 262144},  // live go catalog
        {"qwen3.8-max", 1000000},  // live go catalog
        {"qwen3.8-flash", 1000000},  // live go catalog
        {"qwen4-max", 1000000},  // live go catalog
        {"longcat-2.5", 1000000},  // live go catalog
        {"step-5-preview", 1000000},  // live go catalog
        {"jev-1.14", 64000},  // live go catalog
        {"gemini-4-argon", 1048576},  // live go catalog
        {"gemini-decision-1", 262144},  // live go catalog
        {"gpt-6-luna-decision", 1050000},  // live go catalog
        {"glm-5.2", 1000000},
        {"glm-5.1", 200000},
        {"glm-5", 204800},
        {"kimi-k2.7-code", 262144},
        {"kimi-k2.6", 262144},
        {"kimi-k2.5", 262144},
        {"deepseek-v4-pro", 1000000},
        {"deepseek-v4-flash", 1000000},
        {"qwen3.7-max", 1000000},
        {"qwen3.7-plus", 1000000},
        {"qwen3.6-plus", 1000000},
        {"qwen3.5-plus", 1000000},
        {"mimo-v2-pro", 1048576},
        {"mimo-v2-omni", 262144},
        {"mimo-v2.5-pro", 1048576},
        {"mimo-v2.5", 1048576},
        {"minimax-m3", 512000},
        {"minimax-m2.7", 204800},
        {"minimax-m2.5", 204800},
        {"deepseek-v4-flash-free", 1000000},
        {"ox-alpha-free", 1000000},  // Ox Alpha Free (Unlimited) — models.dev/opencode-go
        {"mimo-v2.5-free", 1048576},
        {"qwen3.6-plus-free", 1000000},
        {"minimax-m3-free", 512000},
        {"nemotron-3-ultra-free", 1000000},
        {"north-mini-code-free", 256000},
        {"hy3-preview", 256000},
        // Zen free-tier non-suffixed models (from models.dev)
        {"claude-fable-5", 1000000},
        {"claude-opus-4-8", 1000000},
        {"claude-opus-4-7", 1000000},
        {"claude-opus-4-6", 1000000},
        {"claude-opus-4-5", 1000000},
        {"claude-opus-4-1", 1000000},
        {"claude-sonnet-4-6", 1000000},
        {"claude-sonnet-4-5", 1000000},
        {"claude-sonnet-4", 200000},
        {"claude-haiku-4-5", 200000},
        {"gemini-3.5-flash", 1048576},
        {"gemini-3.1-pro", 1048576},
        {"gemini-3-flash", 1048576},
        {"gpt-5.5", 1050000},
        {"gpt-5.5-pro", 1050000},
        {"gpt-5.4", 400000},
        {"gpt-5.4-pro", 400000},
        {"gpt-5.4-mini", 400000},
        {"gpt-5.4-nano", 400000},
        {"gpt-5.3-codex-spark", 400000},
        {"gpt-5.3-codex", 400000},
        {"gpt-5.2", 400000},
        {"gpt-5.2-codex", 400000},
        {"gpt-5.1", 400000},
        {"gpt-5.1-codex-max", 400000},
        {"gpt-5.1-codex", 400000},
        {"gpt-5.1-codex-mini", 400000},
        {"gpt-5", 400000},
        {"gpt-5-codex", 400000},
        {"gpt-5-nano", 400000},
        {"grok-build-0.1", 256000},
        {"big-pickle", 65536},
    };

    static const std::unordered_map<std::string, int> openrouter = {
        {"nvidia/nemotron-3-ultra-550b-a55b:free", 1000000},
        {"nvidia/nemotron-3-ultra-550b-a55b", 1000000},
        {"nvidia/nemotron-3-ultra-550b-a55b-20260604", 1000000},
        {"nvidia/nemotron-3-super-120b-a12b:free", 1000000},
        {"nvidia/nemotron-3-super-120b-a12b", 1000000},
        {"nvidia/nemotron-3-super-120b-a12b-20230311", 1000000},
    };

    static const std::unordered_map<std::string, int> xai = {
        {"grok-4.5", 500000},
        {"grok-4.3", 1000000},
        {"grok-build", 512000},
        {"grok-composer-2.5-fast", 200000},
        {"grok-4.20-0309-reasoning", 2000000},
        {"grok-4.20-0309-non-reasoning", 2000000},
        {"grok-4.20-multi-agent-0309", 2000000},
    };

    std::string key = modelId;
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    if (provider == "opencode-go" || provider == "opencode" || provider == "zen") {
        auto it = opencodeGo.find(key);
        if (it != opencodeGo.end())
            return it->second;
    }
    if (provider == "openrouter") {
        auto it = openrouter.find(key);
        if (it != openrouter.end())
            return it->second;
    }
    if (provider == "xai") {
        auto it = xai.find(key);
        if (it != xai.end())
            return it->second;
    }
    if (provider == "subq") {
        if (key.rfind("subq-savant", 0) == 0) return 4000000;
    }
    return fallback;
}

// Public bridge to the static tables above. Lets callers that must not do
// network I/O (the chat footer, per frame) resolve a model's advertised window.
int providerKnownContextWindow(const std::string& provider, const std::string& modelId) {
    return knownContextWindow(provider, modelId, 0);
}

static int intMember(const Json::Value& root, const std::string& key) {
    if (!root.isMember(key))
        return 0;
    const Json::Value& v = root[key];
    if (v.isNumeric())
        return v.asInt();
    if (v.isString()) {
        try {
            return std::stoi(v.asString());
        } catch (...) {
            return 0;
        }
    }
    return 0;
}

static int parseModelContextWindow(const Json::Value& m, int fallback) {
    // Three catalog shapes in the wild:
    //   context_length            — generic OpenAI-compatible listings
    //   top_provider.context_length — OpenRouter
    //   limit.context              — opencode / opencode-go (and v2 catalogs)
    // Missing limit.context silently collapsed every opencode model to the
    // fallback (64K), which made ctx-economy trigger at a fraction of the real
    // window and quietly strangled long sessions.
    int context = intMember(m, "context_length");
    if (context <= 0 && m.isMember("top_provider") && m["top_provider"].isObject())
        context = intMember(m["top_provider"], "context_length");
    if (context <= 0 && m.isMember("limit") && m["limit"].isObject())
        context = intMember(m["limit"], "context");
    return context > 0 ? context : fallback;
}

static bool arrayContainsString(const Json::Value& arr, const std::string& needle) {
    if (!arr.isArray())
        return false;
    for (const auto& item : arr) {
        if (item.isString() && item.asString() == needle)
            return true;
    }
    return false;
}

static bool parseModelSupportsTopK(const Json::Value& m, bool providerSupportsTopK) {
    if (!m.isMember("supported_parameters"))
        return providerSupportsTopK;
    return arrayContainsString(m["supported_parameters"], "top_k");
}

std::vector<ILlmProvider::ModelInfo> GenericOpenAIClient::listModels() {
    if (modelsFetched_)
        return cachedModels_;
    if (config_.apiMode == "openai-codex-responses") {
        cachedModels_.push_back({"gpt-5.5", "GPT-5.5", 272000, false});
        modelsFetched_ = true;
        return cachedModels_;
    }

    CURL* curl = curl_easy_init();
    if (!curl)
        return {};

    std::string response;
    std::string url = config_.baseUrl + config_.modelsEndpoint;
    std::string key;
    try {
        key = signer(url).key;
    } catch (const std::exception&) {
        curl_easy_cleanup(curl);
        return {};
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);

    struct curl_slist* headers = nullptr;
    if (!key.empty()) {
        std::string auth = "Authorization: Bearer " + key;
        headers = curl_slist_append(headers, auth.c_str());
    }
    for (const auto& [k, v] : config_.extraHeaders) {
        std::string h = k + ": " + v;
        headers = curl_slist_append(headers, h.c_str());
    }
    if (config_.name == "opencode-go") {
        std::string sess = "x-opencode-session: " + generateOpenCodeSessionId();
        headers = curl_slist_append(headers, sess.c_str());
    }
    if (headers)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    CURLcode res = curl_easy_perform(curl);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK)
        return {};

    Json::Value root;
    Json::CharReaderBuilder reader;
    std::string errs;
    std::istringstream ss(response);
    if (!Json::parseFromStream(reader, ss, &root, &errs))
        return {};

    if (root.isMember("error"))
        return {};
    Json::Value& data = (root.isObject() && root.isMember("data")) ? root["data"] : root;
    if (!data.isArray())
        return {};

    for (auto& m : data) {
        if (!m.isObject() || !m.isMember("id") || !m["id"].isString())
            continue;
        ModelInfo info = modelInfoFromJson(config_, m);
        modelTopKSupport_[info.id] = info.supportsTopK;
        cachedModels_.push_back(info);
    }

    modelsFetched_ = true;
    return cachedModels_;
}

ILlmProvider::ModelInfo GenericOpenAIClient::modelInfoFromJson(const OpenAIProviderConfig& cfg,
                                                               const Json::Value& m) {
    if (!m.isObject() || !m.isMember("id") || !m["id"].isString()) {
        ModelInfo empty;
        empty.id.clear();
        return empty;
    }

    ModelInfo info;
    info.id = m["id"].asString();
    info.name = (m.isMember("name") && m["name"].isString()) ? m["name"].asString() : info.id;
    int fallbackContext = cfg.name == "openai-codex" ? 272000 : 65536;
    int parsedContext = parseModelContextWindow(m, fallbackContext);
    info.contextWindow = knownContextWindow(cfg.name, info.id, parsedContext);
    auto endsWith = [](const std::string& s, const char* suf) {
        const size_t n = std::char_traits<char>::length(suf);
        return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
    };
    // OpenRouter uses `:free`. OpenCode Go uses `-free` (ox-alpha-free).
    info.isFree = (info.id.find(":free") != std::string::npos ||
                   endsWith(info.id, "-free") ||
                   info.name.find(":free") != std::string::npos ||
                   info.name.find("Free (Unlimited)") != std::string::npos);
    if (!info.isFree && m.isMember("pricing") && m["pricing"].isObject()) {
        auto zeroish = [](const Json::Value& v) {
            if (v.isString())
                return v.asString() == "0" || v.asString() == "0.0";
            if (v.isNumeric())
                return v.asDouble() == 0.0;
            return false;
        };
        bool promptFree = m["pricing"].isMember("prompt") && zeroish(m["pricing"]["prompt"]);
        bool completionFree =
            m["pricing"].isMember("completion") && zeroish(m["pricing"]["completion"]);
        info.isFree = promptFree && completionFree;
    }
    info.supportsTopK = parseModelSupportsTopK(m, cfg.supportsTopK);
    return info;
}

}  // namespace leviathan::providers
