#pragma once
// One thing to pick out of a list: what scenes/pick_scene.hpp shows, and what the
// build without a TUI prints.

#include <string>
#include <vector>

namespace leviathan::ui {

struct PickRow { std::string name, about, aside; };
struct PickList {
    std::string title;  // what is being picked
    std::string about;  // why it is asked
    std::vector<PickRow> rows;
    int start = 0;
};

}  // namespace leviathan::ui
