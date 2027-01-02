#pragma once
// leviathan login [provider] [--no-browser], leviathan logout <provider>

#include <unistd.h>

#include <iostream>
#include <string>

#include "src/auth/auth_login.hpp"

namespace leviathan::cli {

inline std::string signInNames() {
    std::string s;
    for (const auto& p : auth::providers()) s += (s.empty() ? "" : ", ") + p.word;
    return s;
}

inline int cmdLogin(int argc, char* argv[]) {
    std::string name;
    bool browser = true;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--no-browser") browser = false;
        else if (!a.empty() && a[0] != '-' && name.empty()) name = a;
        else {
            std::cerr << "usage: leviathan login [provider] [--no-browser]\n"
                         "Without a provider it shows who is signed in. Providers: " << signInNames() << "\n";
            return a == "-h" || a == "--help" ? 0 : 2;
        }
    }
    if (name.empty()) {
        for (const auto& line : auth::status()) std::cout << line << "\n";
        return 0;
    }
    const auth::Provider* p = auth::provider(name);
    if (!p) {
        std::cerr << "no sign-in for " << name << " yet, only for: " << signInNames() << "\n";
        return 2;
    }
    bool shown = false;
    std::string note;
    const auto r = auth::signIn(*p, [&](const auth::Progress& now) {
        if (now.stage != auth::Progress::Stage::Waiting) return;
        if (!shown) {
            shown = true;
            std::cout << "Open this page on any device, and say yes there:\n\n  " << now.url << "\n\nIt shows the code "
                      << now.code << ". Waiting..." << std::endl;
            if (browser) auth::openPage(now.url);
        } else if (now.note != note && !now.note.empty()) {
            std::cout << now.note << ", still trying" << std::endl;
        }
        note = now.note;
    }, {});
    if (r.stage == auth::Progress::Stage::Failed) {
        std::cerr << "Not signed in: " << r.error << "\n";
        return 1;
    }
    std::cout << "Signed in to " << p->label << (r.account.who.empty() ? "" : " as " + r.account.who) << ".\n";
    if (!r.warning.empty()) std::cout << r.warning << "\n";
    std::cout << "Start with: leviathan --provider=" << p->id << " --model=" << p->model << "\n";
    return 0;
}

inline int cmdLogout(int argc, char* argv[]) {
    const std::string name = argc == 3 ? argv[2] : "";
    if (name.empty() || name[0] == '-') {
        std::cerr << "usage: leviathan logout <provider>\n";
        return name == "-h" || name == "--help" ? 0 : 2;
    }
    std::string said;
    const bool ok = auth::signOut(name, said);
    (ok ? std::cout : std::cerr) << said << "\n";
    return ok ? 0 : 1;
}

}  // namespace leviathan::cli
