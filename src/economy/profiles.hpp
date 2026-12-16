#pragma once
// Compaction profiles as data (B2.1).
//
// applyProfile() in compaction.hpp = shared baseline (baselinePolicyForKey)
// + one row of this table. Adding a profile = one row. Trigger values of 0
// mean "only fill when the manifest left them unset" (explicit manifest
// triggers always win, matching historical precedence).
//
// NOTE: "balanced" is the historical fall-through for unknown/empty names
// inside the engine; unknown profile NAMES are rejected at manifest load
// by validateCompactionConfig (A1.4/B3.1), so the fall-through only serves
// hand-built configs in tests/tools.

#include <string>
#include <utility>
#include <vector>

#include "../core/types.hpp"

namespace cortex::mk3::compaction {

struct ProfileDef {
    const char* name;
    double triggerPct = 0;        // 0 = leave unset
    int triggerTokens = 0;        // 0 = leave unset
    int defaultKeepLast = -1;     // -1 = leave baseline
    bool archiveEnabled = false;
    const char* outputMode = "";  // "" = leave (defaulted to summarize_rules)
    // Full-policy tag overrides applied after the shared baseline.
    std::vector<std::pair<const char*, CompactionTagPolicy>> tagOverrides;
};

inline const std::vector<ProfileDef>& profileTable() {
    static const std::vector<ProfileDef> table = {
        {"trim", 0.80, 72000, -1, false, "summarize_rules",
         {{"thought", CompactionTagPolicy{"none", 0, 0, true}},
          {"action", CompactionTagPolicy{"tail", 8, 800, true}},
          {"result", CompactionTagPolicy{"tail", 8, 600, true}},
          {"response", CompactionTagPolicy{"tail", 3, 2400, true}},
          {"agent", CompactionTagPolicy{"tail", 8, 2000, true}},
          {"system", CompactionTagPolicy{"tail", 8, 800, true}}}},
        {"light", 0.85, 0, -1, false, "",
         {{"thought", CompactionTagPolicy{"tail", 2, 800, true}},
          {"result", CompactionTagPolicy{"tail", 24, 1000, true}},
          {"agent", CompactionTagPolicy{"tail", 24, 4000, true}},
          {"system", CompactionTagPolicy{"tail", 24, 1200, true}}}},
        {"balanced", 0.65, 60000, -1, true, "", {}},
        {"aggressive", 0.50, 40000, 4, false, "",
         {{"thought", CompactionTagPolicy{"none", 0, 0, true}},
          {"action", CompactionTagPolicy{"tail", 6, 600, true}},
          {"result", CompactionTagPolicy{"tail", 6, 600, true}},
          {"response", CompactionTagPolicy{"tail", 2, 2000, true}},
          {"agent", CompactionTagPolicy{"tail", 6, 2000, true}},
          {"system", CompactionTagPolicy{"tail", 6, 600, true}}}},
        {"archive_first", 0.60, 0, -1, true, "summarize_rules", {}},
    };
    return table;
}

inline const ProfileDef* findProfile(const std::string& lowerName) {
    for (const auto& p : profileTable())
        if (lowerName == p.name) return &p;
    return nullptr;
}

}  // namespace cortex::mk3::compaction
