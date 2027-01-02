#pragma once
// What a step reads, and so what it waits for. The checker, the runner, the
// dry run and the graph on the page all ask here.
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "expr.hpp"
#include "definition.hpp"

namespace leviathan::workflows {

enum class Place {
    Input,   // read before the step runs
    Script,  // pasted into code
    Params,  // with:, env:
    Prompt,  // goes to a model or a person
    After,   // read when it has run: until, retry.when, write, remember
    Output,  // return and set
};

struct Reading {
    std::string source;  // the expression or text it stands in
    Ref ref;
    Place place;
    bool raw = false;
};
using ReadFn = std::function<void(const Reading&)>;
// A step's own readings, without those of the steps it holds.
void readingsOf(const Step& s, const ReadFn& fn, const std::function<void(const std::string&)>& badExpr = {});
// With them.
void allReadingsOf(const Step& s, const ReadFn& fn);

// `text` as an expression: `a.b == c`, or `${a.b}` around the whole of it.
std::string exprText(const std::string& text);

struct Waits {
    std::vector<int> on;      // indexes in the block
    std::set<int> demanded;   // named in needs: a skipped one skips this step
};
std::vector<Waits> waitsOf(const Block& b);
// A step that waits for itself through others, by name, or empty.
std::string cycleIn(const Block& b, const std::vector<Waits>& w);

// Names of the steps visible from outside `s`: its own, and those of its groups
// unless it runs them once per item.
void visibleNames(const Step& s, std::set<std::string>& out);

}  // namespace leviathan::workflows
