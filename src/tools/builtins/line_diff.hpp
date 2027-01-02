// src/tools/builtins/line_diff.hpp — the changed lines of an edit, for a person
// and a model to check: "12 - old" / "12 + new", with the unchanged gaps left out.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace leviathan::tools::builtins {

struct LineDiff {
    std::string text;
    int added = 0, removed = 0;
};

inline std::vector<std::string> linesOf(const std::string& s) {
    std::vector<std::string> out;
    for (size_t i = 0; i < s.size();) {
        const size_t nl = s.find('\n', i);
        out.push_back(s.substr(i, nl == std::string::npos ? nl : nl - i));
        if (nl == std::string::npos) break;
        i = nl + 1;
    }
    return out;
}

inline LineDiff lineDiff(const std::string& before, const std::string& after, int maxLines = 200) {
    const auto a = linesOf(before), b = linesOf(after);
    size_t head = 0, ta = a.size(), tb = b.size();
    while (head < ta && head < tb && a[head] == b[head]) ++head;
    while (ta > head && tb > head && a[ta - 1] == b[tb - 1]) --ta, --tb;
    const size_t n = ta - head, m = tb - head;

    LineDiff d;
    int shown = 0;
    size_t lastA = head;  // a gap in the old lines means a new hunk
    auto emit = [&](size_t no, char sign, const std::string& line, size_t at) {
        (sign == '+' ? d.added : d.removed) += 1;
        if (++shown > maxLines) return;
        if (at > lastA && shown > 1) d.text += "...\n";
        d.text += std::to_string(no + 1) + " " + sign + " " + line + "\n";
        lastA = sign == '-' ? at + 1 : at;
    };
    // Longest common subsequence of the middle. Past this size the whole middle
    // counts as replaced, which is what such an edit mostly is.
    if (n * m <= 4000000) {
        std::vector<uint32_t> len((n + 1) * (m + 1), 0);
        const size_t w = m + 1;
        for (size_t i = n; i-- > 0;)
            for (size_t j = m; j-- > 0;)
                len[i * w + j] = a[head + i] == b[head + j] ? len[(i + 1) * w + j + 1] + 1
                                                            : std::max(len[(i + 1) * w + j], len[i * w + j + 1]);
        size_t i = 0, j = 0;
        while (i < n || j < m) {
            if (i < n && j < m && a[head + i] == b[head + j]) ++i, ++j;
            else if (i < n && (j == m || len[(i + 1) * w + j] >= len[i * w + j + 1])) {
                emit(head + i, '-', a[head + i], head + i);
                ++i;
            } else {
                emit(head + j, '+', b[head + j], head + i);
                ++j;
            }
        }
    } else {
        for (size_t i = 0; i < n; ++i) emit(head + i, '-', a[head + i], head + i);
        for (size_t j = 0; j < m; ++j) emit(head + j, '+', b[head + j], head + n);
    }
    if (shown > maxLines) d.text += "... " + std::to_string(shown - maxLines) + " more changed lines\n";
    return d;
}

}  // namespace leviathan::tools::builtins
