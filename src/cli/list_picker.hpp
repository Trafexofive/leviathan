#pragma once
// Asks for one thing out of a list before there is a session. The page itself is
// ui/scenes/pick_scene.hpp; a build without a TUI prints the rows and takes a number.

#include "src/ui/model/pick_list.hpp"

#ifdef LEVIATHAN_NO_TUI
#include <iostream>
#else
#include "src/ui/scenes/pick_scene.hpp"
#endif

namespace leviathan::cli {

// The index of the row picked, or -1. stdout must be a terminal (the caller checks).
inline int pickFrom(const ui::PickList& list) {
#ifdef LEVIATHAN_NO_TUI
    if (list.rows.empty()) return -1;
    std::cout << list.title << "\n";
    for (size_t i = 0; i < list.rows.size(); ++i) {
        const auto& r = list.rows[i];
        std::cout << i + 1 << ") " << r.name << (r.about.empty() ? "" : "  " + r.about) << (r.aside.empty() ? "" : "  " + r.aside) << "\n";
    }
    std::cout << "Number (empty cancels): " << std::flush;
    std::string line;
    if (!std::getline(std::cin, line)) return -1;
    try {
        const int n = std::stoi(line);
        return n >= 1 && n <= static_cast<int>(list.rows.size()) ? n - 1 : -1;
    } catch (const std::exception&) {
        return -1;
    }
#else
    return ui::scenes::runPicker(list);
#endif
}

}  // namespace leviathan::cli
