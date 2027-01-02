#pragma once
// Who leviathan is signed in as, and what a request is signed with.
//
// A sign-in is kept in ~/.config/leviathan/auth.json: only
// you can read it, and it is replaced whole, never written in place. A sign-in
// that runs out is renewed here. Every session and every leviathan on this
// machine shares the one renewal, because a refresh token works only once.
//
// The places leviathan always read still count: the environment, then pi, the
// Grok and Codex CLIs, secrets.zsh. They are read and never written.

#include <cstdint>
#include <string>
#include <vector>

#include "src/auth/auth_http.hpp"
#include "src/auth/auth_providers.hpp"

namespace leviathan::auth {

// One entry of auth.json.
struct Account {
    std::string provider;
    bool oauth = false;     // false: an API key
    std::string access;     // the token, or the key
    std::string refresh;
    std::string client;     // the OAuth client it was given to
    std::string who;        // an address or a name, when the provider says one
    int64_t expires = 0;    // unix seconds, 0: never, or not said
    int64_t lifetime = 0;   // seconds it was given for
    std::string ended;      // why it can't be renewed any more; "" while it is good
};

struct Credential {
    std::string key;       // "" for none
    std::string source;    // "leviathan", "XAI_API_KEY", "~/.grok/auth.json"
    std::string who;
    int64_t expires = 0;
    bool own = false;      // from auth.json
    bool oauth = false;
    bool expired = false;  // found, and of no use
    std::string problem;   // an own sign-in that can't be used, in words
    bool passing = false;  // the problem is one that goes away: no network
};

std::string storePath();  // ~/.config/leviathan/auth.json
int64_t now();

// ── auth.json ──
// `err` says what is wrong with the file; nothing is ever written over one that
// can't be read.
bool loadAccount(const std::string& provider, Account& out, std::string* err = nullptr);
bool saveAccount(const Account& a, std::string& err);
bool forgetAccount(const std::string& provider, std::string& err);

// ── what signs a request ──
// Everything there is outside auth.json, in the order it is used. The ones
// that ran out are marked.
std::vector<Credential> borrowed(const std::string& provider, const std::string& envVar);

// Looks, and never touches the network. Safe to call while drawing.
Credential lookup(const std::string& provider, const std::string& envVar, const std::string& fallback = "");

// The same for a request about to go: a sign-in that is about to run out is
// renewed first. `refused` is the token the provider just said no to.
Credential forRequest(const std::string& provider, const std::string& envVar, const std::string& fallback = "",
                      const std::string& refused = "", const Cancel& cancel = {});

// An address of the provider itself: the only kind that is opened for a sign-in
// or gets its token.
bool ownAddress(const Provider& p, const std::string& url);

// A provider that refuses a token says it in more ways than 401.
bool refusesToken(const std::string& provider, long status, const std::string& body);

}  // namespace leviathan::auth
