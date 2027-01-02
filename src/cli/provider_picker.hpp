#pragma once
// Interactive provider/model picker + explicit-model validation.
// Extracted from run.hpp (CLI overhaul P5); behavior unchanged.

#include <algorithm>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "src/cli/list_picker.hpp"
#include "src/providers/factory.hpp"

namespace leviathan::cli {

static bool endsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// ═══════════════════════════════════════════════════════════════════════
// Provider, then model, each picked from a page
// ═══════════════════════════════════════════════════════════════════════
static bool interactivePicker(std::string& outProvider, std::string& outModel, const std::string& why = "") {
    // ── Gather providers ──
    static const std::vector<std::pair<std::string, std::string>> providerInfo = {
        {"subq", "SubQ (Savant 4M · Snap)"},
        {"deepseek", "DeepSeek API"},
        {"openrouter", "OpenRouter"},
        {"xai", "xAI / Grok"},
        {"openai-codex", "OpenAI Codex"},
        {"groq", "Groq"},
        {"zen", "OpenCode Zen (free)"},
        {"opencode-go", "OpenCode Go ($10/mo)"},
        {"opencode", "OpenCode (alias→zen)"},
        {"together", "Together AI"},
        {"fireworks", "Fireworks AI"},
        {"sambanova", "SambaNova"},
        {"cerebras", "Cerebras"},
        {"hyperbolic", "Hyperbolic"},
        {"llm7", "LLM7"},
        {"nvidia", "NVIDIA"},
        {"ollama", "Ollama (local)"},
        {"llamacpp", "llama.cpp (local, fast)"},
    };
    auto avail = providers::availableProviders();
    std::vector<std::pair<std::string, std::string>> providers;
    std::set<std::string> listed;
    for (const auto& [name, desc] : providerInfo) {
        if (std::find(avail.begin(), avail.end(), name) != avail.end()) {
            providers.push_back({name, desc});
            listed.insert(name);
        }
    }
    for (const auto& name : avail)
        if (!listed.count(name)) providers.push_back({name, name});
    if (providers.empty()) {
        std::cerr << "No providers available.\n";
        return false;
    }

    // ── Provider selection (skip if already chosen) ──
    if (outProvider.empty()) {
        ui::PickList list{"Pick a provider", why, {}};
        for (const auto& [name, desc] : providers) list.rows.push_back({name, desc == name ? "" : desc});
        const int idx = cli::pickFrom(list);
        if (idx < 0)
            return false;
        outProvider = providers[(size_t)idx].first;
    }

    // ── Model selection ──
    auto provider = providers::createProvider(outProvider, "");
    if (!provider) {
        std::cerr << "Failed to create provider: " << outProvider << "\n";
        return false;
    }
    auto models = provider->listModels();
    if (outProvider == "openrouter") {
        std::vector<ILlmProvider::ModelInfo> freeOnly;
        for (auto& m : models)
            if (m.isFree)
                freeOnly.push_back(m);
        if (!freeOnly.empty())
            models = std::move(freeOnly);
    }
    if (models.empty()) {
        std::cerr << "No models available for " << outProvider
                  << ". Use --model to specify one.\n";
        return true;  // provider was selected, just no model list
    }

    ui::PickList list{"Pick a model", outProvider, {}};
    for (const auto& m : models)
        list.rows.push_back({m.name.empty() ? m.id : m.name, m.name.empty() || m.name == m.id ? "" : m.id,
                             (m.isFree ? "free   " : "") + (m.contextWindow > 0 ? std::to_string(m.contextWindow / 1000) + "K" : std::string())});
    const int midx = cli::pickFrom(list);
    if (midx < 0)
        return false;
    outModel = models[(size_t)midx].id;
    return true;
}

static bool validateExplicitModel(const std::string& providerName, const std::string& model,
                                  const std::shared_ptr<ILlmProvider>& provider) {
    if (model.empty())
        return true;

    auto models = provider->listModels();
    if (models.empty())
        return true;  // Provider cannot validate/catalog failed; defer to API.

    std::vector<std::string> suggestions;
    for (const auto& m : models) {
        if (m.id == model)
            return true;
        if (endsWith(m.id, "/" + model) || m.id.find(model) != std::string::npos) {
            if (suggestions.size() < 5)
                suggestions.push_back(m.id);
        }
    }

    std::cerr << "Error: model '" << model << "' is not listed for provider '" << providerName
              << "'.\n";
    if (!suggestions.empty()) {
        std::cerr << "Did you mean:\n";
        for (const auto& s : suggestions)
            std::cerr << "  " << s << "\n";
    }
    std::cerr << "Run 'leviathan list --provider " << providerName
              << "' to see valid model IDs.\n";
    return false;
}

}  // namespace leviathan::cli
