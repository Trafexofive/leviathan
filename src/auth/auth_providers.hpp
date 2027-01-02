#pragma once
// Who you can sign in to. A provider that lets other apps sign in with a code
// (OAuth device flow, RFC 8628) is one row here; the store, the renewal,
// /login, /logout and the command line know it from that. One that needs
// another way in gets its own function next to signIn() in auth_login.cpp.
//
// Grok: the client and the flow that the integrations xAI announced itself use,
// OpenCode's for one. xAI documents no way to register an app of your own, so
// its page will name the Grok CLI as the one that asks.

#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace leviathan::auth {

struct Provider {
    std::string id;      // the name createProvider() knows
    std::string label;   // what people call it
    std::string word;    // what they type: /login grok
    std::string model;   // to start with after a sign-in
    std::string server;  // the OAuth server, without a slash at the end
    std::string device, token, revoke;  // its paths
    std::string client, scope;
    std::vector<std::pair<std::string, std::string>> extra;  // more fields for `device`
    std::string domain;  // its pages and its API are here or below; a token goes nowhere else
    std::string env;     // the variable with an API key for it
    std::string models;  // a cheap request that shows whether the token is any good
};

inline const std::vector<Provider>& providers() {
    static const std::vector<Provider> all = {
        {"xai", "Grok", "grok", "grok-4.5", "https://auth.x.ai", "/oauth2/device/code", "/oauth2/token", "/oauth2/revoke",
         "b1a00492-073a-47ea-816f-4c329264a828", "openid profile email offline_access grok-cli:access api:access",
         {{"referrer", "leviathan"}}, "x.ai", "XAI_API_KEY", "https://api.x.ai/v1/models"},
    };
    return all;
}

// The other names createProvider() takes, and what people type.
inline std::string canonical(std::string name) {
    for (char& c : name) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    for (const char* same : {"grok", "x-ai", "xai-auth"})
        if (name == same) return "xai";
    return name;
}

inline const Provider* provider(const std::string& name) {
    const std::string id = canonical(name);
    for (const auto& p : providers())
        if (p.id == id) return &p;
    return nullptr;
}

// LEVIATHAN_AUTH_TEST_URL moves the sign-in servers, and the APIs the tokens are
// for, to a fake one. Only on this machine: nothing in the environment can send
// a token elsewhere.
inline std::string testServer() {
    const char* v = std::getenv("LEVIATHAN_AUTH_TEST_URL");
    const std::string s = v ? v : "";
    return s.rfind("http://127.0.0.1:", 0) == 0 && s.size() > 17 &&
                   s.find_first_not_of("0123456789", 17) == std::string::npos ? s : "";
}
// "https://api.x.ai/v1" becomes "http://127.0.0.1:PORT/v1".
inline std::string endpoint(const std::string& real) {
    const std::string t = testServer();
    return t.empty() ? real : t + real.substr(std::min(real.size(), real.find('/', real.find("://") + 3)));
}

}  // namespace leviathan::auth
