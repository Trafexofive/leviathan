#pragma once
// Where everything on the graph goes. Three shapes of the same steps; the page
// moves each card from its place in one to its place in the next.
#include <map>
#include <string>
#include <vector>

#include "inkcell/core/geometry.hpp"
#include "src/ui/workflow/view.hpp"

namespace leviathan::ui::flow {

struct Node {
    enum class Kind { Card, Bar, Row, End };  // a step, a group's title, a line, input or output
    std::string path;
    const wf::Step* step = nullptr;
    Kind kind = Kind::Card;
    inkcell::Rect r;
    int depth = 0;
};

struct Region {  // what a loop or a guarded group covers
    inkcell::Rect r;
    std::string path;
};

struct Word {
    int x, y;
    std::string text;
    std::string path;  // takes this one's color
};

struct Line {
    enum { Up = 1, Down = 2, Left = 4, Right = 8 };
    int mask = 0;
    std::string to;  // lights up with this step
};

struct Graph {
    std::vector<Node> nodes;  // in reading order
    std::vector<Region> regions;
    std::vector<Word> words;
    std::map<std::pair<int, int>, Line> lines;  // y, x
    int w = 0, h = 0;
    const Node* find(const std::string& path) const;
    // The nearest node in a direction, or null at the edge.
    const Node* next(const std::string& from, int dx, int dy) const;
};

Graph layoutFlow(const wf::Definition& d, int width);
Graph layoutRows(const wf::Definition& d, int width);  // timeline and outline

// The few words under a step's name.
std::string aboutStep(const wf::Step& s);
std::string titleOf(const wf::Step& s);

}  // namespace leviathan::ui::flow
