#pragma once
// =============================================================================
// agent-lib-LEVIATHAN — Provider Factory
// Decoupled provider creation — no module should import provider headers directly.
// =============================================================================

#include <memory>
#include <string>

#include "../core/provider.hpp"
#include "generic_openai.hpp"

namespace leviathan::providers {

inline std::shared_ptr<ILlmProvider> createProvider(const std::string& name,
                                                    const std::string& overrideModel = "") {
    OpenAIProviderConfig cfg;

    if (name == "deepseek")
        cfg = deepseekConfig();
    else if (name == "openai-codex" || name == "codex-provider" || name == "codex")
        cfg = codexConfig();
    else if (name == "openrouter")
        cfg = openrouterConfig();
    else if (name == "xai" || name == "x-ai" || name == "xai-auth" || name == "grok")
        cfg = xaiConfig();
    else if (name == "groq")
        cfg = groqConfig();
    else if (name == "zen")
        cfg = zenConfig();
    else if (name == "together")
        cfg = togetherConfig();
    else if (name == "opencode-go")
        cfg = opencodeGoConfig();
    else if (name == "subq")
        cfg = subqConfig();
    else if (name == "anthropic" || name == "claude" || name == "claude-code")
        cfg = anthropicConfig();
    else if (name == "gemini" || name == "google" || name == "google-gemini")
        cfg = geminiConfig();
    else if (name == "opencode")
        cfg = zenConfig();  // opencode = zen (free tier)
    else if (name == "fireworks")
        cfg = fireworksConfig();
    else if (name == "sambanova")
        cfg = sambanovaConfig();
    else if (name == "cerebras")
        cfg = cerebrasConfig();
    else if (name == "hyperbolic")
        cfg = hyperbolicConfig();
    else if (name == "llm7")
        cfg = llm7Config();
    else if (name == "nvidia")
        cfg = nvidiaConfig();
    else if (name == "ollama")
        cfg = ollamaConfig();
    else if (name == "ollama-cloud")
        cfg = ollamaCloudConfig();
    else if (name == "llamacpp")
        cfg = llamacppConfig();
    else
        return nullptr;

    if (!overrideModel.empty())
        cfg.defaultModel = overrideModel;

    return std::make_shared<GenericOpenAIClient>(cfg);
}

inline std::vector<std::string> availableProviders() {
    return {"deepseek",     "openrouter",     "xai",       "x-ai",     "xai-auth",    "grok",
            "openai-codex", "codex-provider", "groq",      "zen",      "opencode-go", "opencode",
            "subq",         "anthropic",      "claude",    "gemini",   "google",
            "together",     "fireworks",      "sambanova", "cerebras", "hyperbolic",
            "llm7",         "nvidia",         "ollama",    "ollama-cloud", "llamacpp"};
}

inline std::string defaultProviderModel(const std::string& name) {
    if (name == "deepseek")
        return "deepseek-chat";
    if (name == "openrouter")
        return "google/gemma-4-31b-it:free";
    if (name == "xai" || name == "x-ai" || name == "xai-auth" || name == "grok")
        return "grok-4.5";
    if (name == "openai-codex" || name == "codex-provider" || name == "codex")
        return "gpt-5.5";
    if (name == "groq")
        return "llama-3.3-70b-versatile";
    if (name == "zen" || name == "opencode")
        return "deepseek-v4.1-flash-free";
    if (name == "together")
        return "meta-llama/Llama-3.3-70B-Instruct-Turbo";
    if (name == "opencode-go")
        return "deepseek-v4.1-flash";
    if (name == "subq")
        return "subq-savant-1.4";
    if (name == "anthropic" || name == "claude" || name == "claude-code")
        return "claude-sonnet-5-5";
    if (name == "gemini" || name == "google" || name == "google-gemini")
        return "gemini-3.5-flash";
    if (name == "fireworks")
        return "accounts/fireworks/models/llama-v3p1-70b-instruct";
    if (name == "sambanova")
        return "DeepSeek-R1";
    if (name == "cerebras")
        return "llama3.1-405b";
    if (name == "hyperbolic")
        return "deepseek-r1";
    if (name == "llm7")
        return "deepseek-r1";
    if (name == "nvidia")
        return "nvidia/nemotron-3.5-lightning-30b-a3b";
    if (name == "ollama")
        return "ornith-1.5:9b-fast";
    if (name == "ollama-cloud")
        return "beam";
    if (name == "llamacpp")
        return "ornith-1.5-9b";
    return "";
}

}  // namespace leviathan::providers
