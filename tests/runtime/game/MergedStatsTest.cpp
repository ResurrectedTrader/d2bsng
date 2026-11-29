#include <doctest/doctest.h>

#include <algorithm>
#include <vector>

#include "backends/lod114d/game/DetailedStats.h"

using d2bs::game::Stat;
using d2bs::game::StatEntry;

namespace {

constexpr auto SKILL_STAT = Stat::ItemChargedSkill;
constexpr auto PLAIN_STAT = Stat::Strength;

// GetDetailedStats over its sources, in order: each entry merged, then plain entries before skill entries.
std::vector<StatEntry> Merge(const std::vector<StatEntry>& sources) {
    std::vector<StatEntry> out;
    for (const StatEntry& entry : sources) {
        d2bs::game::detailed_stats::Merge(entry, out);
    }
    std::ranges::stable_partition(out, [](const StatEntry& e) { return !d2bs::game::detailed_stats::IsSkillEntry(e); });
    return out;
}

// skill << 6 | level, as the game packs a skill entry's subindex.
constexpr uint16_t SkillSub(uint16_t skill, uint16_t level) {
    return static_cast<uint16_t>((skill << 6U) | level);
}

}  // namespace

TEST_CASE("detailed_stats lists an entry two sources share once, with the last source's value") {
    const std::vector<StatEntry> sources = {
        {.statId = SKILL_STAT, .subIndex = SkillSub(54, 3), .value = 0x0505},
        {.statId = PLAIN_STAT, .subIndex = 0, .value = 10},
        {.statId = SKILL_STAT, .subIndex = SkillSub(54, 3), .value = 0x0504},
        {.statId = PLAIN_STAT, .subIndex = 0, .value = 12},
    };
    const auto merged = Merge(sources);
    REQUIRE(merged.size() == 2);
    CHECK(merged[0].statId == PLAIN_STAT);
    CHECK(merged[0].value == 12);
    CHECK(merged[1].statId == SKILL_STAT);
    CHECK(merged[1].subIndex == SkillSub(54, 3));
    CHECK(merged[1].value == 0x0504);
}

TEST_CASE("detailed_stats puts plain entries before skill entries, each in source order") {
    const std::vector<StatEntry> sources = {
        {.statId = SKILL_STAT, .subIndex = SkillSub(54, 3), .value = 1},
        {.statId = SKILL_STAT, .subIndex = 5, .value = 2},
        {.statId = SKILL_STAT, .subIndex = SkillSub(8, 1), .value = 3},
        {.statId = PLAIN_STAT, .subIndex = 0, .value = 4},
        {.statId = SKILL_STAT, .subIndex = SkillSub(8, 0), .value = 5},  // 0x200: not a skill entry
    };
    const auto merged = Merge(sources);
    REQUIRE(merged.size() == 5);
    CHECK(merged[0].value == 2);
    CHECK(merged[1].value == 4);
    CHECK(merged[2].value == 5);
    CHECK(merged[3].value == 1);
    CHECK(merged[4].value == 3);
}

TEST_CASE("detailed_stats keeps different subindexes of one stat apart") {
    const std::vector<StatEntry> sources = {
        {.statId = SKILL_STAT, .subIndex = SkillSub(54, 3), .value = 1},
        {.statId = SKILL_STAT, .subIndex = SkillSub(54, 4), .value = 2},
    };
    CHECK(Merge(sources).size() == 2);
    CHECK(Merge({}).empty());
}