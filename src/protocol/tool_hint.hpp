#pragma once
// The error a model sees when it names a tool that does not exist. Cheap
// models mis-fill the action attrs in predictable ways (id written into
// name=, type/name merged, a near-miss spelling); the message names the exact
// fix for the one that applies instead of only listing what exists.

#include <algorithm>
#include <string>
#include <vector>

namespace leviathan::protocol {

inline size_t toolHintEditDistance(const std::string& a, const std::string& b) {
    std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        cur[0] = i;
        for (size_t j = 1; j <= b.size(); ++j)
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1,
                               prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1)});
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

// `id` is the action's id as parsed; ids the parser had to invent start with
// "__auto_", which is how "the model forgot id= and put it in name=" shows.
inline std::string toolNotAvailableMessage(const std::string& name, const std::string& id,
                                           const std::vector<std::string>& available,
                                           bool existsButNotImported = false) {
    std::string have;
    size_t n = 0;
    for (const auto& t : available) {
        if (n++) have += ", ";
        have += t;
        if (n >= 40) {
            have += ", …";
            break;
        }
    }
    if (existsButNotImported)
        return "tool not available: " + name +
               " (not imported by active manifest). available: [" + have + "]";
    const std::string form = "<action type=\"tool\" name=\"TOOL\" id=\"unique\">{...}</action>";
    if (name.rfind("__auto_action_", 0) == 0)
        return "action has no tool name. Set name= to one of the available tools: " + form +
               ". available: [" + have + "]";

    std::string best;
    size_t bestD = 3;  // accept distance <= 2
    for (const auto& t : available) {
        size_t d = toolHintEditDistance(name, t);
        if (d < bestD) {
            bestD = d;
            best = t;
        }
    }
    std::string msg = "`" + name + "` is not a tool";
    if (!best.empty()) {
        msg += "; did you mean `" + best + "`?";
    } else if (id.rfind("__auto_", 0) == 0) {
        msg += "; did you put the id in name=? name= takes the tool, id= takes the label: " +
               form + " (use id=\"" + name + "\" if that was your label)";
    } else {
        msg += "; name= must be one of the available tools: " + form;
    }
    msg += ". available: [" + have + "]";
    return msg;
}

}  // namespace leviathan::protocol
