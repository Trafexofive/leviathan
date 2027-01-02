#pragma once
// What the operator typed into a secret card, in memory and nowhere else. The
// model gets a handle, {{secret:NAME}}; exec, web_fetch and relic calls fill it
// in when they run, and what comes back has the value taken out again.
//
// One vault per root agent. It hangs on the run control, as the file trail
// does, so a child agent uses the handles of the agent that started it.

#include <json/json.h>

#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "src/core/run_control.hpp"

namespace leviathan {

class SecretVault {
   public:
    // Below this a value is too common to take out of a text: "42" is anywhere.
    static constexpr size_t kShortest = 4;

    static std::string handle(const std::string& name) { return "{{secret:" + name + "}}"; }
    static std::string variable(const std::string& name) { return "LEVIATHAN_SECRET_" + name; }

    // Keeps it and returns its handle. The same id again is the newer value;
    // the older one is still taken out of results.
    std::string keep(const std::string& id, const std::string& value) {
        std::lock_guard<std::mutex> l(mu_);
        std::string name;
        for (char c : id) name += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
        if (name.empty()) name = "secret";
        const std::string base = name;
        for (int n = 2; ids_.count(name) && ids_[name] != id; ++n) name = base + "_" + std::to_string(n);
        ids_[name] = id;
        now_[name] = value;
        seen_.push_back({value, handle(name)});
        // "%2B" and "+" are the same secret: an address quotes it.
        if (const std::string q = quoted(value); q != value) seen_.push_back({q, handle(name)});
        // The longest first, for one that holds another.
        std::stable_sort(seen_.begin(), seen_.end(), [](const auto& a, const auto& b) { return a.first.size() > b.first.size(); });
        return handle(name);
    }

    void clear() {
        std::lock_guard<std::mutex> l(mu_);
        ids_.clear();
        now_.clear();
        seen_.clear();
    }
    bool empty() const {
        std::lock_guard<std::mutex> l(mu_);
        return now_.empty();
    }

    // The first handle in a text that is kept here, or that is not. "" for none.
    std::string firstIn(const std::string& s, bool known) const {
        std::lock_guard<std::mutex> l(mu_);
        for (size_t at = 0, end = 0; next(s, at, end); at = end) {
            const std::string name = s.substr(at + 9, end - at - 11);
            if ((now_.count(name) > 0) == known) return name;
        }
        return "";
    }
    std::string firstIn(const Json::Value& v, bool known) const {
        if (v.isString()) return firstIn(v.asString(), known);
        if (v.isArray() || v.isObject())
            for (const auto& x : v)
                if (const std::string n = firstIn(x, known); !n.empty()) return n;
        return "";
    }

    std::string fill(const std::string& s, bool address = false) const {
        std::lock_guard<std::mutex> l(mu_);
        std::string out;
        size_t from = 0;
        for (size_t at = 0, end = 0; next(s, at, end); at = end) {
            const auto it = now_.find(s.substr(at + 9, end - at - 11));
            if (it == now_.end()) continue;
            out += s.substr(from, at - from) + (address ? quoted(it->second) : it->second);
            from = end;
        }
        return out + s.substr(from);
    }
    void fill(Json::Value& v) const {
        if (v.isString()) v = fill(v.asString());
        else if (v.isArray() || v.isObject())
            for (auto& x : v) fill(x);
    }

    // For a shell the value goes into the environment and the command names the
    // variable, quoted for where it stands. No character of a secret is then
    // read as shell, and the command can be shown. `env` gets what is needed.
    std::string fillShell(const std::string& cmd, Json::Value& env, std::string& err) const {
        std::lock_guard<std::mutex> l(mu_);
        std::string out, in = "n";  // n plain, d "double", s 'single', b `backtick`; innermost last
        bool here = false;
        for (size_t i = 0; i < cmd.size();) {
            size_t at = i, end = 0;
            if (cmd.compare(i, 9, "{{secret:") == 0 && next(cmd, at, end) && at == i) {
                const std::string name = cmd.substr(at + 9, end - at - 11);
                if (now_.count(name)) {
                    if (here) {
                        err = handle(name) + " stands after a here-document (<<), where its quoting can't be told. Read $" +
                              variable(name) + " there, or in the program itself from its environment";
                        return cmd;
                    }
                    const std::string var = "${" + variable(name) + "}";
                    out += in.back() == 'd' ? var : in.back() == 's' ? "'\"" + var + "\"'" : "\"" + var + "\"";
                    env[variable(name)] = now_.at(name);
                    i = end;
                    continue;
                }
            }
            const char c = cmd[i], was = in.back();
            size_t n = 1;
            if (was == 's') {
                if (c == '\'') in.pop_back();
            } else if (c == '\\') n = 2;
            else if (c == '"') was == 'd' ? in.pop_back() : in.push_back('d');
            else if (c == '`') was == 'b' ? in.pop_back() : in.push_back('b');
            else if (c == '$' && i + 1 < cmd.size() && cmd[i + 1] == '(') in.push_back('n'), n = 2;
            else if (was != 'd') {
                if (c == '\'') in.push_back('s');
                else if (c == '(') in.push_back('n');
                else if (c == ')' && in.size() > 1) in.pop_back();
                else if (c == '<' && cmd.compare(i, 3, "<<<") == 0) n = 3;
                else if (c == '<' && cmd.compare(i, 2, "<<") == 0) here = true, n = 2;
                else if (c == '#' && (i == 0 || std::isspace(static_cast<unsigned char>(cmd[i - 1])))) {
                    const size_t nl = cmd.find('\n', i);
                    n = (nl == std::string::npos ? cmd.size() : nl) - i;
                }
            }
            out += cmd.substr(i, n);
            i += n;
        }
        // The variable by name works too, in a script or a here-document.
        for (const auto& [name, value] : now_)
            if (out.find(variable(name)) != std::string::npos) env[variable(name)] = value;
        return out;
    }

    // `growing`: a text still coming in. An end that could be the start of a
    // secret waits for the rest.
    std::string redact(std::string s, bool growing = false) const {
        std::lock_guard<std::mutex> l(mu_);
        return without(seen_, std::move(s), growing);
    }
    // The same with what is known now, for output that outlives the chat.
    std::function<std::string(std::string, bool)> cleaner() const {
        std::lock_guard<std::mutex> l(mu_);
        if (seen_.empty()) return [](std::string s, bool) { return s; };
        return [seen = seen_](std::string s, bool growing) { return without(seen, std::move(s), growing); };
    }
    void redact(Json::Value& v) const {
        if (v.isString()) v = redact(v.asString());
        else if (v.isArray() || v.isObject())
            for (auto& x : v) redact(x);
    }

   private:
    using Seen = std::vector<std::pair<std::string, std::string>>;  // what to look for, what to put there
    static std::string without(const Seen& seen, std::string s, bool growing) {
        for (const auto& [value, as] : seen) {
            if (value.size() < kShortest) continue;
            for (size_t at = s.find(value); at != std::string::npos; at = s.find(value, at + as.size())) s.replace(at, value.size(), as);
        }
        size_t hold = 0;
        if (growing)
            for (const auto& [value, as] : seen)
                if (value.size() >= kShortest)
                    for (size_t n = std::min(value.size() - 1, s.size()); n > hold; --n)
                        if (s.compare(s.size() - n, n, value, 0, n) == 0) hold = n;
        s.resize(s.size() - hold);
        return s;
    }
    // The next {{secret:NAME}} at or after `at`; `end` is past it.
    static bool next(const std::string& s, size_t& at, size_t& end) {
        for (at = s.find("{{secret:", at); at != std::string::npos; at = s.find("{{secret:", at + 1)) {
            end = at + 9;
            while (end < s.size() && (std::isalnum(static_cast<unsigned char>(s[end])) || s[end] == '_')) ++end;
            if (end > at + 9 && s.compare(end, 2, "}}") == 0) {
                end += 2;
                return true;
            }
        }
        return false;
    }
    static std::string quoted(const std::string& s) {
        static const char* hex = "0123456789ABCDEF";
        std::string out;
        for (char ch : s) {
            const auto c = static_cast<unsigned char>(ch);
            if (std::isalnum(c) || std::string("-._~").find(ch) != std::string::npos) out += ch;
            else out += {'%', hex[c >> 4], hex[c & 15]};
        }
        return out;
    }

    mutable std::mutex mu_;
    std::map<std::string, std::string> ids_, now_;  // by name: the card it came from, its value
    Seen seen_;
};

}  // namespace leviathan
