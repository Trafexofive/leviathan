// ask_tool stdin fallback — TTY only. TUI owns the real path via AgentBridge.
#include "ask_tool.hpp"
#include "common.hpp"

#include <cerrno>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <iostream>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

#include "../ask_protocol.hpp"

namespace leviathan::tools::builtins {

// TTY stdin fallback must honor the same timeout_sec contract as the TUI
// bridge (default 120s) instead of blocking an agent turn forever.
static std::string readLineWithTimeout(std::chrono::steady_clock::time_point deadline,
                                       bool& timedOut, bool& closed) {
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
            if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) && !(pfd.revents & POLLIN)) {
                closed = true;
                return answer;
            }
        }
        char ch = 0;
        if (!std::cin.get(ch)) {
            closed = true;
            return answer;
        }
        if (ch == '\n') return answer;
        if (ch == '\r') continue;
        if (ch == '\b' || ch == 127) {
            if (!answer.empty()) answer.pop_back();
            continue;
        }
        answer.push_back(ch);
    }
}

// No echo while a secret is typed; back to normal on every way out.
class EchoOff {
   public:
    explicit EchoOff(bool on) : on_(on && ::tcgetattr(STDIN_FILENO, &was_) == 0) {
        if (!on_) return;
        termios t = was_;
        t.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        ::tcsetattr(STDIN_FILENO, TCSANOW, &t);
    }
    ~EchoOff() {
        if (!on_) return;
        ::tcsetattr(STDIN_FILENO, TCSANOW, &was_);
        std::cerr << "\n";
    }
    EchoOff(const EchoOff&) = delete;
    EchoOff& operator=(const EchoOff&) = delete;

   private:
    termios was_{};
    bool on_;
};

std::string ask_tool(const Json::Value& p) {
    return askToolStreaming(p, {});
}

std::string askToolStreaming(const Json::Value& raw,
                             const std::function<void(const std::string&, bool)>& stream) {
    const Json::Value p = tools::normalizeAskParams(raw);
    std::vector<tools::AskCard> cards;
    std::string bad;
    if (!tools::parseAskCards(p, cards, bad))
        return jsonStr(tools::askFailure("ask_tool: " + bad));

    auto say = [&](const std::string& line) {
        std::cerr << line << "\n";
        if (stream) stream(line + "\n", false);
    };
    say(p["title"].asString());
    if (!tools::askText(p["message"]).empty()) say(tools::askText(p["message"]));

    Json::Value results(Json::objectValue);
    const int timeoutSec = p["timeout_sec"].asInt();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSec);
    for (const auto& card : cards) {
        say("");
        if (!card.title.empty() && card.title != p["title"].asString()) say(card.title);
        if (!card.message.empty()) say(card.message);
        if (card.isNote()) continue;
        if (!card.help.empty()) say(card.help);
        for (size_t i = 0; i < card.options.size(); ++i) {
            const auto& o = card.options[i];
            say("  " + std::to_string(i + 1) + ") " + o.label +
                (o.description.empty() ? "" : "  " + o.description) +
                (o.disabled ? "  (not available)" : ""));
        }
        std::string how;
        if (card.type == "choice") how = card.allowOther ? "number, or your own answer" : "number";
        else if (card.type == "multi_choice") how = "numbers, like 1,3";
        else if (card.type == "ranker") how = "numbers in order, like 2,1,3";
        else if (card.type == "confirm") how = "y/n";
        else if (card.type == "type_confirm") how = "type " + card.confirmWord + " to go on";
        else if (card.type == "number") how = tools::askRange(card);
        else if (card.type == "key_value") how = "KEY=value, KEY=value";
        if (!card.defaultText().empty() && card.type != "secret" && card.type != "type_confirm")
            how += (how.empty() ? "" : "; ") + ("Enter for " + card.defaultText());

        for (;;) {
            std::cerr << (how.empty() ? "> " : "(" + how + ") > ") << std::flush;
            bool timedOut = false, closed = false;
            const std::string line = [&] {
                EchoOff quiet(card.type == "secret");
                return readLineWithTimeout(deadline, timedOut, closed);
            }();
            if (timedOut)
                return jsonStr(tools::askResult(false, false, true, results,
                                                "ask_tool timed out waiting for stdin input (" +
                                                    std::to_string(timeoutSec) + "s)"));
            // End of input is not an answer, whatever the default says.
            if (closed && line.empty()) return jsonStr(tools::askResult(false, true, false, results));
            Json::Value v;
            std::string err;
            if (tools::askAnswerFromText(card, line, v, err)) {
                results[card.id] = v;
                break;
            }
            say(err);
            if (closed) return jsonStr(tools::askResult(false, true, false, results));
        }
    }
    return jsonStr(tools::askResult(true, false, false, results));
}

}  // namespace leviathan::tools::builtins
