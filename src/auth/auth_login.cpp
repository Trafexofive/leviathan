#include "src/auth/auth_login.hpp"

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <thread>

namespace leviathan::auth {

namespace {

bool plainCode(const std::string& c) {
    return !c.empty() && c.size() <= 32 && std::all_of(c.begin(), c.end(), [](unsigned char ch) {
        return std::isalnum(ch) || ch == '-';
    });
}

bool pause(int64_t ms, const Cancel& cancel) {
    for (; ms > 0; ms -= 50) {
        if (cancel && cancel()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min<int64_t>(ms, 50)));
    }
    return !(cancel && cancel());
}

int64_t seconds(const Json::Value& v, int64_t otherwise) {
    return v.isNumeric() && v.asDouble() > 0 ? static_cast<int64_t>(v.asDouble()) : otherwise;
}

}  // namespace

Progress signIn(const Provider& p, const Show& show, const Cancel& cancel) {
    Progress now_;
    const auto tell = [&] { if (show) show(now_); };
    const auto fail = [&](const std::string& why) {
        now_.stage = Progress::Stage::Failed;
        now_.error = why;
        tell();
        return now_;
    };
    tell();

    Form ask = {{"client_id", p.client}, {"scope", p.scope}};
    ask.insert(ask.end(), p.extra.begin(), p.extra.end());
    const Reply first = httpForm(endpoint(p.server + p.device), ask, cancel);
    if (!first.ok()) return fail(first.status ? p.label + " said: " + first.said() : first.trouble);
    const Json::Value d = first.json();
    const std::string device = str(d, "device_code");
    const std::string whole = str(d, "verification_uri_complete");
    now_.code = str(d, "user_code");
    now_.url = whole.empty() ? str(d, "verification_uri") : whole;
    if (device.empty() || !plainCode(now_.code) || !ownAddress(p, now_.url))
        return fail(p.label + "'s sign-in server gave an answer that makes no sense");
    now_.deadline = now() + std::min<int64_t>(seconds(d["expires_in"], 900), 3600);
    int64_t every = std::min<int64_t>(seconds(d["interval"], 5), 60) * 1000;
    if (!testServer().empty()) every = std::min<int64_t>(every, 200);
    now_.stage = Progress::Stage::Waiting;
    tell();

    const Form poll = {{"grant_type", "urn:ietf:params:oauth:grant-type:device_code"}, {"client_id", p.client}, {"device_code", device}};
    Json::Value got;
    for (;;) {
        if (!pause(every, cancel)) return fail("stopped");
        if (now() >= now_.deadline) return fail("nobody said yes before the code ran out");
        const Reply r = httpForm(endpoint(p.server + p.token), poll, cancel);
        if (r.cancelled) return fail("stopped");
        std::string note;
        if (r.ok()) {
            got = r.json();
            break;
        }
        const std::string e = r.error();
        if (e == "slow_down") every += testServer().empty() ? 5000 : 200;
        else if (e == "authorization_pending") {}
        else if (e == "access_denied" || e == "authorization_denied") return fail("you said no on " + p.label + "'s page");
        else if (e == "expired_token") return fail("nobody said yes before the code ran out");
        // The network, or a server having a moment: the code is still good.
        else if (r.status == 0 || r.status == 429 || r.status >= 500) note = (r.status ? p.label + " said: " : "") + r.said();
        else return fail(p.label + " said: " + r.said());
        if (note != now_.note) {
            now_.note = note;
            tell();
        }
    }

    Account a;
    a.provider = p.id;
    a.oauth = true;
    a.access = str(got, "access_token");
    a.refresh = str(got, "refresh_token");
    a.client = p.client;
    if (a.access.empty()) return fail(p.label + " said yes, and sent no token along");
    const Json::Value id = claims(str(got, "id_token")), token = claims(a.access);
    a.who = oneLine(str(id, "email").empty() ? str(token, "email") : str(id, "email"), 80);
    const int64_t life = seconds(got["expires_in"], 0);
    a.expires = life ? now() + life : seconds(token["exp"], 0);
    a.lifetime = a.expires ? std::max<int64_t>(0, a.expires - now()) : 0;
    std::string err;
    if (!saveAccount(a, err)) return fail("signed in, but not saved: " + err);
    now_.account = a;
    now_.note.clear();

    // Signed in is not served: say it now, not in the middle of a question.
    const Reply look = httpGet(endpoint(p.models), a.access, cancel, 10);
    if (look.status == 401 || look.status == 402 || look.status == 403)
        now_.warning = p.label + "'s API doesn't take this account: " + look.said();
    now_.stage = Progress::Stage::Done;
    tell();
    return now_;
}

bool signOut(const std::string& name, std::string& said) {
    const Provider* p = provider(name);
    const std::string id = canonical(name), label = p ? p->label : id;
    Account a;
    std::string err;
    if (!loadAccount(id, a, &err)) {
        said = err.empty() ? "not signed in to " + label : err;
        return err.empty();
    }
    // Forgotten first: what the provider says doesn't change that.
    if (!forgetAccount(id, err)) {
        said = "still signed in to " + label + ": " + err;
        return false;
    }
    said = "signed out of " + label;
    if (p && a.oauth && !p->revoke.empty() && !a.refresh.empty()) {
        const Reply r = httpForm(endpoint(p->server + p->revoke),
                                 {{"token", a.refresh}, {"token_type_hint", "refresh_token"}, {"client_id", a.client}}, {}, 5);
        if (!r.ok()) said += " here, but " + label + " couldn't be told (" + r.said() + ")";
    }
    return true;
}

bool openPage(const std::string& url) {
    const auto set = [](const char* var) { const char* v = std::getenv(var); return v && v[0]; };
    if (set("SSH_CONNECTION") || set("SSH_TTY") || !safeUrl(url)) return false;
#ifndef __APPLE__
    if (!set("DISPLAY") && !set("WAYLAND_DISPLAY")) return false;
#endif
    // Twice forked: nobody has to wait for the browser, and it has no terminal.
    const pid_t pid = ::fork();
    if (pid < 0) return false;
    if (pid == 0) {
        ::setsid();
        if (::fork() != 0) ::_exit(0);
        const int null = ::open("/dev/null", O_RDWR);
        for (int fd = 0; fd < 3; ++fd) ::dup2(null, fd);
#ifdef __APPLE__
        ::execlp("open", "open", url.c_str(), static_cast<char*>(nullptr));
#else
        ::execlp("xdg-open", "xdg-open", url.c_str(), static_cast<char*>(nullptr));
#endif
        ::_exit(127);
    }
    ::waitpid(pid, nullptr, 0);
    return true;
}

namespace {

std::string clock(int64_t when) {
    const time_t t = static_cast<time_t>(when);
    std::tm tm{};
    ::localtime_r(&t, &tm);
    char out[32];
    const int64_t away = std::llabs(when - now());
    std::strftime(out, sizeof out, away < 43200 ? "%H:%M" : "%b %e, %H:%M", &tm);
    return out;
}

std::string describe(const Account& a) {
    std::string s = a.who.empty() ? "signed in" : "signed in as " + a.who;
    if (!a.ended.empty()) return s + ", but that is over: " + a.ended;
    if (!a.expires) return s;
    const bool good = a.expires > now();
    if (a.refresh.empty()) return s + (good ? ", until " : ", ran out at ") + clock(a.expires);
    return s + (good ? ", good until " + clock(a.expires) + " and renews itself" : ", renews itself with the next message");
}

}  // namespace

std::vector<std::string> status() {
    std::vector<std::string> out;
    for (const auto& p : providers()) {
        Account a;
        std::string err, other;
        const bool own = loadAccount(p.id, a, &err);
        for (const auto& c : borrowed(p.id, p.env)) {
            if (!c.expired) {
                other = c.source + (c.expires ? ", good until " + clock(c.expires) : "");
                break;
            }
        }
        if (!err.empty()) out.push_back(p.label + ": " + err);
        else if (own) out.push_back(p.label + ": " + describe(a));
        if (own && !other.empty()) out.push_back(p.label + ": " + other + " is there too, and waits until you sign out");
        if (!own) out.push_back(p.label + ": " + (other.empty() ? "not signed in" : "not signed in, uses " + other));
    }
    return out;
}

Login::Login(const Provider& p, std::function<void()> changed) : provider_(p), shared_(std::make_shared<Shared>()) {
    shared_->changed = std::move(changed);
    // On its own: a request that hangs in a dead network must not hold up the
    // interface, or its exit.
    std::thread([p, s = shared_] {
        signIn(p, [&](const Progress& now) {
            // Told under the lock: after stop() nobody is called any more.
            std::lock_guard<std::mutex> l(s->mu);
            s->now = now;
            if (s->changed) s->changed();
        }, [&] { return s->stop.load(); });
    }).detach();
}

Progress Login::progress() const {
    std::lock_guard<std::mutex> l(shared_->mu);
    return shared_->now;
}

void Login::stop() {
    shared_->stop = true;
    std::lock_guard<std::mutex> l(shared_->mu);
    shared_->changed = nullptr;
}

}  // namespace leviathan::auth
