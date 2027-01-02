#pragma once
// Hybrid spend/cost model for chat footer + money cap.
//
// Pricing is per 1M tokens. Providers on a flat subscription / free tier
// (opencode-go, local ollama/llamacpp, *-free/:free models) have zero marginal
// cost -> cost stays $0 but token counters still track usage (quota hybrid).
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <set>
#include <string>

#include "src/core/price_book.hpp"

namespace leviathan {

// Unknown is not Free: an unknown model reads $0 but the money cap can never
// trip for it, so callers surface that explicitly (see markUnpricedWarned).
enum class PriceKind { Unknown, Free, Metered };

struct ModelPricing {
    double inputPerM = 0.0;
    double outputPerM = 0.0;
    double cachedPerM = 0.0;
    bool known = false;  // true when metered per-token pricing is known
    PriceKind kind = PriceKind::Unknown;
};

inline ModelPricing pricingFor(const std::string& provider, const std::string& model) {
    if (UserPrice p; PriceBook::instance().find(provider, model, p)) {
        const bool paid = p.input > 0 || p.output > 0;
        return {p.input, p.output, p.cached, paid, paid ? PriceKind::Metered : PriceKind::Free};
    }
    auto contains = [&](const char* s) {
        return model.find(s) != std::string::npos;
    };
    ModelPricing free_;
    free_.kind = PriceKind::Free;
    // Flat subscription / free / local routes: marginal cost 0, tokens tracked.
    // subq: list rates exist (docs/RESEARCH.md) but the preview is free.
    if (provider == "opencode-go" || provider == "ollama" || provider == "llamacpp" ||
        provider == "subq")
        return free_;
    if (contains(":free") || contains("-free")) return free_;
    // Metered models (values mirror pi models.json, $/1M tokens). Keyed by
    // provider too: these are DeepSeek-direct rates, not a gateway's.
    if (provider == "deepseek") {
        if (contains("deepseek-v4-pro")) return {1.74, 3.48, 0.145, true, PriceKind::Metered};
        if (contains("deepseek-v4-flash")) return {0.14, 0.28, 0.028, true, PriceKind::Metered};
    }
    return {};  // Unknown
}

inline PriceKind pricingKindFor(const std::string& provider, const std::string& model) {
    return pricingFor(provider, model).kind;
}

// True exactly once per provider/model: lets the caller warn once that the
// money cap cannot be enforced for an unpriced model.
inline bool markUnpricedWarned(const std::string& provider, const std::string& model) {
    static std::mutex mu;
    static std::set<std::string> seen;
    std::lock_guard<std::mutex> l(mu);
    return seen.insert(provider + "/" + model).second;
}

inline double estimateCostUsd(const std::string& provider, const std::string& model,
                              long long promptTokens, long long completionTokens,
                              long long cachedTokens) {
    ModelPricing p = pricingFor(provider, model);
    if (!p.known) return 0.0;
    long long cached = std::max(0LL, std::min(cachedTokens, promptTokens));
    long long fresh = std::max(0LL, promptTokens - cached);
    return (static_cast<double>(fresh) * p.inputPerM +
            static_cast<double>(cached) * p.cachedPerM +
            static_cast<double>(completionTokens) * p.outputPerM) /
           1000000.0;
}

// What every agent in this process has spent since it started, children
// included, and the cap they share (0 = none). The per-session cap is on the
// agent; whichever is reached first stops the turn.
struct AppSpend {
    std::atomic<double> usd{0.0};
    std::atomic<double> capUsd{0.0};
    void add(double d) {
        double was = usd.load();
        while (!usd.compare_exchange_weak(was, was + d)) {}
    }
    bool reached() const { return capUsd.load() > 0.0 && usd.load() >= capUsd.load(); }
};
inline AppSpend& appSpend() {
    static AppSpend s;
    return s;
}

inline std::string formatUsd(double usd) {
    char buf[40];
    if (usd < 0.0) usd = 0.0;
    if (usd >= 100.0)
        std::snprintf(buf, sizeof(buf), "$%.2f", usd);
    else if (usd >= 1.0)
        std::snprintf(buf, sizeof(buf), "$%.3f", usd);
    else
        std::snprintf(buf, sizeof(buf), "$%.4f", usd);
    return buf;
}

inline std::string formatTokensShort(long long n) {
    if (n < 0) n = 0;
    char buf[32];
    if (n < 1000)
        std::snprintf(buf, sizeof(buf), "%lld", n);
    else if (n < 1000000)
        std::snprintf(buf, sizeof(buf), "%.1fk", static_cast<double>(n) / 1000.0);
    else
        std::snprintf(buf, sizeof(buf), "%.2fM", static_cast<double>(n) / 1000000.0);
    return buf;
}

}  // namespace leviathan
