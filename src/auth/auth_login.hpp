#pragma once
// Signing in and out. signIn() blocks and tells how far it is, which is all the
// command line needs; Login runs it beside an interface.

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "src/auth/auth_providers.hpp"
#include "src/auth/auth_store.hpp"

namespace leviathan::auth {

struct Progress {
    enum class Stage { Starting, Waiting, Done, Failed };
    Stage stage = Stage::Starting;
    std::string url;       // the page to open, on any machine
    std::string code;      // what it asks for, or shows to compare
    int64_t deadline = 0;  // the code is good until then
    std::string note;      // something passing while it waits: the network is away
    std::string error;     // Failed: why, in words
    std::string warning;   // Done, but: the provider won't serve this account
    Account account;       // Done
};

using Show = std::function<void(const Progress&)>;

// Device flow: shows an address and a code, waits for the yes in a browser
// anywhere, and keeps the account. Works over SSH as it is.
Progress signIn(const Provider& p, const Show& show, const Cancel& cancel);

// Gives the sign-in back to the provider and forgets it. False only when it is
// still there; `said` is what to tell either way.
bool signOut(const std::string& provider, std::string& said);

// Opens a browser on this machine, unless there is none to open: over SSH, or
// without a display.
bool openPage(const std::string& url);

// For each provider who is signed in, from where the key comes and until when.
std::vector<std::string> status();

// One sign-in under way beside the interface. Dropping it stops it. `changed` is
// called from its thread and may only wake somebody up.
class Login {
   public:
    Login(const Provider& p, std::function<void()> changed);
    ~Login() { stop(); }
    Login(const Login&) = delete;
    Login& operator=(const Login&) = delete;

    const Provider& provider() const { return provider_; }
    Progress progress() const;
    void stop();

   private:
    struct Shared {
        mutable std::mutex mu;
        Progress now;
        std::function<void()> changed;
        std::atomic<bool> stop{false};
    };
    Provider provider_;
    std::shared_ptr<Shared> shared_;
};

}  // namespace leviathan::auth
