#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "game/Types.h"

// Unit::GetDetailedStats' merge step, kept out of Unit.cpp so js_tests can reach it without the game.
namespace d2bs::game::detailed_stats {

// A stat entry whose subindex holds a skill id and level (skill << 6 | level): skill ids 8 and up (skill 8 from
// level 1).
inline bool IsSkillEntry(const StatEntry& entry) {
    constexpr uint16_t SKILL_SUBINDEX_FLOOR = 0x200;
    return entry.subIndex > SKILL_SUBINDEX_FLOOR;
}

// The sources overlap (an item's aggregate holds most of its magic stat list, every skill entry among them), so an
// entry whose stat and subindex are already in `out` overwrites that entry's value: the last source wins.
inline void Merge(const StatEntry& entry, std::vector<StatEntry>& out) {
    const auto known = std::ranges::find_if(
        out, [&entry](const StatEntry& e) { return e.statId == entry.statId && e.subIndex == entry.subIndex; });
    if (known == out.end()) {
        out.push_back(entry);
    } else {
        known->value = entry.value;
    }
}

}  // namespace d2bs::game::detailed_stats
