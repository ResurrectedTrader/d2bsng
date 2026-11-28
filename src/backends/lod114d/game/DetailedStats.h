#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "game/Types.h"

// Unit::GetDetailedStats' merge, kept out of Unit.cpp so js_tests can reach it without the game.
namespace d2bs::game::detailed_stats {

// A stat entry whose subindex holds a skill id and level (skill << 6 | level): skill ids 8 and up (skill 8 from
// level 1).
inline bool IsSkillEntry(const StatEntry& entry) {
    constexpr uint16_t SKILL_SUBINDEX_FLOOR = 0x200;
    return entry.subIndex > SKILL_SUBINDEX_FLOOR;
}

// The sources overlap (an item's aggregate holds most of its magic stat list, every skill entry among them), so an
// entry whose stat and subindex are already listed overwrites that entry's value: the last source wins.
inline void Add(std::vector<StatEntry>& merged, const StatEntry& entry) {
    const auto known = std::ranges::find_if(
        merged, [&entry](const StatEntry& m) { return m.statId == entry.statId && m.subIndex == entry.subIndex; });
    if (known == merged.end()) {
        merged.push_back(entry);
    } else {
        known->value = entry.value;
    }
}

// Plain entries first, so on a stat that also holds plain entries the skill entries follow its highest plain
// subindex; each group keeps its source order.
inline void PutSkillsLast(std::vector<StatEntry>& merged) {
    std::ranges::stable_partition(merged, [](const StatEntry& e) { return !IsSkillEntry(e); });
}

}  // namespace d2bs::game::detailed_stats
