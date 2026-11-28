#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

#include "game/Types.h"

// getStat(-2)'s ordering of Unit::GetDetailedStats, kept apart from JSUnit.cpp so js_tests can reach it without V8.
namespace d2bs::runtime::api::classes::detailed_stats {

// A stat entry whose subindex holds a skill id and level (skill << 6 | level), which getStat(-2) shows as a
// {skill, level} object: skill ids 8 and up (skill 8 from level 1).
inline bool IsSkillEntry(const game::StatEntry& entry) {
    constexpr uint16_t SKILL_SUBINDEX_FLOOR = 0x200;
    return entry.subIndex > SKILL_SUBINDEX_FLOOR;
}

// The sources overlap (an item's aggregate holds most of its magic stat list, every skill entry among them), so the
// entries are merged by stat and subindex, the last source keeping its value. Plain entries then come first, so on a
// stat that also holds plain entries the skill objects follow its highest plain subindex, where no later plain entry
// can overwrite them; each group keeps its source order.
inline std::vector<game::StatEntry> Merge(std::span<const game::StatEntry> entries) {
    std::vector<game::StatEntry> merged;
    for (const game::StatEntry& entry : entries) {
        const auto known = std::ranges::find_if(merged, [&entry](const game::StatEntry& m) {
            return m.statId == entry.statId && m.subIndex == entry.subIndex;
        });
        if (known == merged.end()) {
            merged.push_back(entry);
        } else {
            known->value = entry.value;
        }
    }
    std::ranges::stable_partition(merged, [](const game::StatEntry& e) { return !IsSkillEntry(e); });
    return merged;
}

}  // namespace d2bs::runtime::api::classes::detailed_stats
