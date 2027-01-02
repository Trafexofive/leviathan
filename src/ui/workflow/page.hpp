#pragma once
// Draws the workflow page: runs on the left, the steps in the middle, the
// selected one on the right. Nothing here reads files; View does.
#include <map>
#include <string>
#include <vector>

#include "inkcell/surface.hpp"
#include "src/ui/workflow/graph.hpp"
#include "src/ui/workflow/view.hpp"

namespace leviathan::ui::flow {

// What the eye follows from frame to frame.
struct Motion {
    struct Place { float x = 0, y = 0, w = 0, h = 0; };
    std::map<std::string, Place> cards;
    std::map<std::string, std::pair<Look, double>> looks;  // and since when
    float cam = 0;          // the first row shown
    double last = 0, shapeAt = -10, runAt = -10;
    float meter = 0;
    bool still = false;     // motion is off in Settings
    bool moving = false;    // something has not arrived yet
};

struct Page {
    View view;
    Motion motion;

    std::string notice;     // said for a moment, in the head line
    Graph graph;
    std::string graphKey;
    inkcell::Rect runsAt, graphAt, stepAt;  // from the last frame

    void draw(inkcell::Surface& s, inkcell::Rect r, double now);
    // A small still graph for a list's preview.
    void drawPreview(inkcell::Surface& s, inkcell::Rect r, double now);
    bool animating() const { return motion.moving || view.now.live(); }
    void setShape(Shape shape, double now);
    void step(int dx, int dy);       // moves the selection
    void items(int by);              // through a loop's items
    int pageRows() const { return std::max(1, stepAt.h - 4); }

   private:
    void drawHead(inkcell::Surface& s, inkcell::Rect r, double now);
    void drawRuns(inkcell::Surface& s, inkcell::Rect r, double now);
    void drawGraph(inkcell::Surface& s, inkcell::Rect r, double now, bool still);
    void drawTimeline(inkcell::Surface& s, inkcell::Rect r, double now);
    void drawOutline(inkcell::Surface& s, inkcell::Rect r, double now);
    void drawStep(inkcell::Surface& s, inkcell::Rect r, double now);
    void drawForm(inkcell::Surface& s, inkcell::Rect r, double now);
    void drawProblems(inkcell::Surface& s, inkcell::Rect r);
    void camera(int viewH, double now);
};

// Finished runs as bars: how long, and how it ended.
void drawHistory(inkcell::Surface& s, inkcell::Rect r, const std::vector<workflows::RunInfo>& runs, int selected = -1);
const char* markOf(Look l, double now);
inkcell::Style styleOf(Look l, bool soft = false);
Look lookOf(const workflows::RunInfo& r);
void lift(inkcell::Surface& s, inkcell::Rect r, float amount);  // brightens what is behind

}  // namespace leviathan::ui::flow
