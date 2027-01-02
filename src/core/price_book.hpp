#pragma once
// Model prices you set yourself: ~/.config/leviathan/prices, one per line.
//
//     # provider/model = input output [cached input], in dollars per million tokens
//     openrouter/some/model = 0.50 1.50 0.05
//     nvidia/* = 0 0
//
// A line here wins over what leviathan ships. `*` at the end matches the rest of
// the name; the longest match counts. Without a cached price, cached input costs
// the same as fresh. "0 0" is free. The file is read again when it changes.

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace leviathan {

struct UserPrice {
    double input = 0.0, output = 0.0, cached = 0.0;
};

class PriceBook {
   public:
    static PriceBook& instance() {
        static PriceBook b;
        return b;
    }

    static std::string defaultPath() {
        const auto env = [](const char* k) { const char* v = std::getenv(k); return std::string(v ? v : ""); };
        if (const auto p = env("LEVIATHAN_PRICES"); !p.empty()) return p;
        if (const auto p = env("XDG_CONFIG_HOME"); !p.empty()) return p + "/leviathan/prices";
        return env("HOME") + "/.config/leviathan/prices";
    }

    bool find(const std::string& provider, const std::string& model, UserPrice& out) {
        std::lock_guard<std::mutex> l(mu_);
        refresh(false);
        const std::string name = provider + "/" + model;
        size_t best = 0;
        bool hit = false;
        for (const auto& [key, price] : prices_) {
            const bool open = !key.empty() && key.back() == '*';
            if (open ? name.compare(0, key.size() - 1, key, 0, key.size() - 1) != 0 : name != key) continue;
            const size_t rank = open ? key.size() : key.size() + 1000;  // an exact name beats any pattern
            if (hit && rank < best) continue;
            best = rank, hit = true, out = price;
        }
        return hit;
    }

    // Lines that couldn't be read, said once each time the file changes.
    std::string takeProblem() {
        std::lock_guard<std::mutex> l(mu_);
        refresh(false);
        if (bad_.empty()) return {};
        std::string lines;
        for (const int n : bad_) lines += (lines.empty() ? "" : ", ") + std::to_string(n);
        const std::string s = std::string(bad_.size() == 1 ? "Line " : "Lines ") + lines + " of " + path_ +
                              " can't be read, so " + (bad_.size() == 1 ? "that price doesn't" : "those prices don't") +
                              " count and a money cap may not stop that model. "
                              "Write: provider/model = input output [cached input]";
        bad_.clear();
        return s;
    }

    // Write one line and leave the others, comments included, as they are.
    // No input and no output price takes the line out.
    bool set(const std::string& provider, const std::string& model, const UserPrice& p) {
        std::lock_guard<std::mutex> l(mu_);
        const std::string name = provider + "/" + model, path = target(defaultPath());
        std::ostringstream kept;
        {
            std::ifstream in(path);
            if (!in) kept << "# provider/model = input output [cached input], in dollars per million tokens\n";
            for (std::string line; std::getline(in, line);)
                if (nameOf(line) != name) kept << line << "\n";
        }
        if (p.input > 0 || p.output > 0) kept << name << " = " << p.input << " " << p.output << " " << p.cached << "\n";
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
        const std::string tmp = path + ".tmp";
        {
            std::ofstream out(tmp, std::ios::trunc);
            out << kept.str();
            if (!out.flush()) return false;
        }
        if (const auto was = std::filesystem::status(path, ec); !ec && std::filesystem::exists(was))
            std::filesystem::permissions(tmp, was.permissions(), ec);
        std::filesystem::rename(tmp, path, ec);
        refresh(true);
        return !ec;
    }

   private:
    static std::string trim(std::string s) {
        const auto ws = " \t\r";
        s.erase(0, std::min(s.size(), s.find_first_not_of(ws)));
        s.erase(s.find_last_not_of(ws) + 1);
        return s;
    }
    // The file behind a link, so that saving keeps the link (a dotfiles repo).
    static std::string target(std::filesystem::path p) {
        std::error_code ec;
        for (int i = 0; i < 16 && std::filesystem::is_symlink(p, ec); ++i) {
            const auto to = std::filesystem::read_symlink(p, ec);
            if (ec) break;
            p = to.is_absolute() ? to : p.parent_path() / to;
        }
        return p.string();
    }
    static std::string nameOf(const std::string& line) {
        const size_t eq = line.rfind('=');
        if (eq == std::string::npos) return {};
        const std::string name = trim(line.substr(0, eq));
        return name.empty() || name[0] == '#' ? std::string() : name;
    }
    void refresh(bool now) {
        const auto t = std::chrono::steady_clock::now();
        if (!now && read_ && t - looked_ < std::chrono::seconds(1)) return;
        looked_ = t;
        const std::string path = defaultPath();
        std::error_code ec;
        const auto stamp = std::filesystem::last_write_time(path, ec);
        if (!now && read_ && path == path_ && (ec ? gone_ : !gone_ && stamp == stamp_)) return;
        read_ = true, path_ = path, gone_ = bool(ec), stamp_ = stamp;
        prices_.clear();
        bad_.clear();
        std::ifstream in(path);
        int n = 0;
        for (std::string line; std::getline(in, line);) {
            ++n;
            if (const std::string t = trim(line); t.empty() || t[0] == '#') continue;
            const std::string name = nameOf(line);
            UserPrice p;
            std::istringstream nums(line.substr(line.rfind('=') + 1));
            bool ok = name.find('/') != std::string::npos && (nums >> p.input >> p.output) && p.input >= 0 && p.output >= 0;
            std::string more;
            if (ok && !(nums >> p.cached)) {
                ok = nums.eof();  // a third word that is no number
                p.cached = p.input;
            } else if (ok) {
                ok = p.cached >= 0 && !(nums >> more);
            }
            if (!ok) {
                bad_.push_back(n);
                continue;
            }
            prices_[name] = p;
        }
    }

    std::mutex mu_;
    std::map<std::string, UserPrice> prices_;
    std::vector<int> bad_;
    std::string path_;
    std::filesystem::file_time_type stamp_{};
    std::chrono::steady_clock::time_point looked_{};
    bool read_ = false, gone_ = true;
};

}  // namespace leviathan
