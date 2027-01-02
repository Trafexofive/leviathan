#pragma once
// Requests to a sign-in server. Plain and short on purpose: https only (or this
// machine), no redirects, a small answer, and nothing of it is ever logged.

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "src/auth/auth_text.hpp"

namespace leviathan::auth {

using Cancel = std::function<bool()>;
using Form = std::vector<std::pair<std::string, std::string>>;

struct Reply {
    long status = 0;     // 0: no answer
    std::string body;
    std::string trouble;  // why there was no answer, for people
    bool sent = false;    // the server may have acted on it, answer or not
    bool cancelled = false;
    bool ok() const { return status >= 200 && status < 300; }
    Json::Value json() const { return parseJson(body); }
    // "error" as OAuth has it, also where it is wrapped in an object.
    std::string error() const;
    // What the server says went wrong, or what HTTP says. One clean line.
    std::string said() const;
};

Reply httpGet(const std::string& url, const std::string& bearer, const Cancel& cancel = {}, int seconds = 15);
Reply httpForm(const std::string& url, const Form& form, const Cancel& cancel = {}, int seconds = 20);

// https on a real host, or http on this machine. Nothing with a user in it.
bool safeUrl(const std::string& url);
std::string hostOf(const std::string& url);

}  // namespace leviathan::auth
