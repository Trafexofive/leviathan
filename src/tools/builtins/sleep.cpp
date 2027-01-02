// src/tools/builtins/sleep.cpp — bounded native sleep builtin
#include "sleep.hpp"
#include "common.hpp"

#include <chrono>
#include <cmath>
#include <thread>

namespace leviathan::tools::builtins {

// "250ms", "2s", "1.5m", or a bare number of seconds. Negative: not a duration.
static double parseMs(const std::string& raw, double unit) {
    std::string s = askLower(askTrim(raw));
    const size_t cut = s.find_first_not_of("0123456789.+-e");
    const std::string suffix = cut == std::string::npos ? "" : askTrim(s.substr(cut));
    if (cut != std::string::npos) s = s.substr(0, cut);
    double n = 0;
    if (!askNumber(Json::Value(askTrim(s)), n)) return -1;
    if (suffix == "ms") return n;
    if (suffix == "s" || suffix == "sec" || suffix == "secs" || suffix == "seconds") return n * 1000;
    if (suffix == "m" || suffix == "min" || suffix == "minutes") return n * 60000;
    return suffix.empty() ? n * unit : -1;
}

static std::string shown(double ms) {
    if (ms < 1000) return std::to_string(static_cast<int>(ms)) + " ms";
    return askText(Json::Value(std::round(ms / 100) / 10)) + " s";
}

std::string sleep(const Json::Value& p) {
    return sleepStreaming(p, {});
}

std::string sleepStreaming(const Json::Value& p,
                           const std::function<void(const std::string&, bool)>& stream) {
    double ms = 1000;
    const std::string inMs = argStr(p, {"ms", "milliseconds"}), other = argStr(p, {"seconds", "duration"});
    if (!inMs.empty()) ms = parseMs(inMs, 1);
    else if (!other.empty()) ms = parseMs(other, 1000);
    if (ms < 0)
        return jsonErr("\"" + (inMs.empty() ? other : inMs) +
                       "\" is no duration. Use seconds: 2, ms: 250 or duration: \"2s\"");
    const int maxMs = std::clamp(argInt(p, {"max_ms"}, 30000), 1, 300000);
    if (ms > maxMs)
        return jsonErr(shown(ms) + " is over the limit of " + shown(maxMs) +
                       " (max_ms, up to 300000). A bare number is seconds");

    const auto start = std::chrono::steady_clock::now();
    const auto elapsed = [&] {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };
    int ticks = 0;
    bool stopped = false;
    for (double left; (left = ms - elapsed()) > 0;) {
        if (!runIsActive()) {
            stopped = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(std::min(left, 50.0)));
        if (stream && ms >= 2000 && elapsed() >= (ticks + 1) * 1000.0 && elapsed() < ms)
            stream(std::to_string(++ticks) + " of " + shown(ms) + "\n", false);
    }

    Json::Value r;
    r["success"] = !stopped;
    r["requested_ms"] = static_cast<int>(ms);
    r["elapsed_ms"] = static_cast<Json::Int64>(elapsed());
    r["reason"] = argStr(p, {"reason"});
    r["output"] = (stopped ? "stopped after " : "slept ") + shown(elapsed());
    if (stopped) r["error"] = "stopped by the operator";
    return jsonStr(r);
}

}  // namespace leviathan::tools::builtins
