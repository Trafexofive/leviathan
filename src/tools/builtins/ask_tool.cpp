// ask_tool stdin fallback — TTY only. TUI owns the real path via AgentBridge.
#include "ask_tool.hpp"
#include "common.hpp"

#include <cerrno>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <iostream>
#include <poll.h>
#include <unistd.h>

#include "../ask_protocol.hpp"

namespace leviathan::tools::builtins {

static std::string defaultForCard(const Json::Value& card) {
    if (card.isMember("defaultValue"))
        return card["defaultValue"].asString();
    if (card.isMember("default"))
        return card["default"].asString();
    return {};
}

// TTY stdin fallback must honor the same timeout_sec contract as the TUI
// bridge (default 120s) instead of blocking an agent turn forever.
static std::string readLineWithTimeout(
    const Json::Value& card, std::chrono::steady_clock::time_point deadline,
    bool& timedOut) {
    std::string answer;
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            timedOut = true;
            return {};
        }
        const auto rem =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
        const int ms = static_cast<int>(
            std::max<long long>(1, std::min<long long>(rem.count(), 1000)));
        // Prefer any already-buffered stdin (mock istringstream/tests or
        // non-TTY pipe data), otherwise poll the fd so a live TTY can time out.
        if (std::cin.rdbuf() && std::cin.rdbuf()->in_avail() <= 0) {
            struct pollfd pfd;
            pfd.fd = STDIN_FILENO;
            pfd.events = POLLIN;
            pfd.revents = 0;
            int pr = ::poll(&pfd, 1, ms);
            if (pr < 0) {
                if (errno == EINTR) continue;
                timedOut = true;
                return {};
            }
            if (pr == 0) continue;
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
                if (!(pfd.revents & POLLIN)) break;
            }
        }
        char ch = 0;
        if (!std::cin.get(ch)) break;
        if (ch == '\n')
            return answer.empty() ? defaultForCard(card) : answer;
        if (ch == '\r') continue;
        if (ch == '\b' || ch == 127) {
            if (!answer.empty()) answer.pop_back();
            continue;
        }
        answer.push_back(ch);
    }
    if (answer.empty()) return defaultForCard(card);
    return answer;
}

static std::string optionLabel(const Json::Value& opt) {
    if (opt.isString())
        return opt.asString();
    if (opt.isObject())
        return opt.get("label", opt.get("value", opt.get("id", ""))).asString();
    return {};
}

static std::string optionValue(const Json::Value& opt) {
    if (opt.isString())
        return opt.asString();
    if (opt.isObject())
        return opt.get("value", opt.get("id", opt.get("label", ""))).asString();
    return {};
}

std::string ask_tool(const Json::Value& p) {
    return askToolStreaming(p, {});
}

std::string askToolStreaming(const Json::Value& raw,
                             const std::function<void(const std::string&, bool)>& stream) {
    Json::Value p = tools::normalizeAskParams(raw);
    if (p.isMember("cards") && !p["cards"].isArray())
        return jsonErr("cards must be an array");

    const std::string title = p.get("title", "Agent asks").asString();
    const std::string message = p.get("message", "").asString();
    if (stream) {
        stream("ask_tool: " + title + "\n", false);
        if (!message.empty())
            stream(message + "\n", false);
    }
    std::cerr << "ask_tool: " << title << "\n";
    if (!message.empty())
        std::cerr << message << "\n";

    Json::Value results(Json::objectValue);
    const int timeoutSec = p.get("timeout_sec", 120).asInt() > 0
                               ? p.get("timeout_sec", 120).asInt()
                               : 120;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSec);
    bool timedOut = false;
    const Json::Value& cards = p["cards"];
    for (Json::ArrayIndex i = 0; i < cards.size(); ++i) {
        const auto& card = cards[i];
        if (!card.isObject())
            return jsonErr("card " + std::to_string(i) + " must be an object");
        std::string id = card.get("id", "").asString();
        if (id.empty())
            return jsonErr("card " + std::to_string(i) + " missing id");
        const std::string type = card.get("type", "text").asString();
        if (type == "note" || type == "info" || type == "section_header")
            continue;

        const std::string ct = card.get("title", id).asString();
        const std::string cm = card.get("message", "").asString();
        std::cerr << "[" << id << "] " << ct << "\n";
        if (!cm.empty())
            std::cerr << cm << "\n";
        if (stream) {
            stream("[" + id + "] " + ct + "\n", false);
            if (!cm.empty())
                stream(cm + "\n", false);
        }

        if (type == "choice" && card.isMember("options") && card["options"].isArray()) {
            for (Json::ArrayIndex o = 0; o < card["options"].size(); ++o) {
                std::cerr << "  " << (o + 1) << ") " << optionLabel(card["options"][o]) << "\n";
            }
        } else if (type == "confirm") {
            std::cerr << "  y/n\n";
        } else if (type == "type_confirm") {
            std::cerr << "  type exactly: " << card.get("confirmWord", "CONFIRM").asString()
                      << "\n";
        }

        std::cerr << "> " << std::flush;
        std::string line = readLineWithTimeout(card, deadline, timedOut);
        if (timedOut)
            return jsonStr(tools::askResult(
                false, false, true, Json::Value(Json::objectValue),
                "ask_tool timed out waiting for stdin input (" +
                    std::to_string(timeoutSec) + "s)"));

        if (type == "choice" && card.isMember("options")) {
            char* end = nullptr;
            long idx = std::strtol(line.c_str(), &end, 10);
            if (end && *end == '\0' && idx > 0 &&
                static_cast<Json::ArrayIndex>(idx) <= card["options"].size())
                line = optionValue(card["options"][static_cast<Json::ArrayIndex>(idx - 1)]);
        } else if (type == "confirm") {
            std::string s = line;
            for (char& c : s)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (s == "y" || s == "yes" || s == "true" || s == "1")
                results[id] = true;
            else
                results[id] = false;
            continue;
        } else if (type == "type_confirm") {
            const std::string word = card.get("confirmWord", "CONFIRM").asString();
            results[id] = (line == word);
            continue;
        }
        results[id] = line;
    }

    return jsonStr(tools::askResult(true, false, false, results));
}

}  // namespace leviathan::tools::builtins
