#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "GameHelpers.h"
#include "game/GameLock.h"
#include "game/HandleCache.h"
#include "game/StashTab.h"
#include "game/Types.h"

namespace d2bs::game {

class Room;

// Identity-based handle for D2UnitStrc*.
// Stores (unitId, type, kind) as identity and resolves to a game pointer on demand
// with per-frame caching via HandleCache.
class Unit {
    uint32_t unitId_ = 0;
    UnitType type_ = UnitType::Player;
    UnitKind kind_ = UnitKind::Regular;
    HandleCache cache_;

    // Iteration cursor state (mutable, used by FindNext / FindNextInventoryItem).
    // Carries search domain, match criteria, and (for InventoryItem cursors) owner anchor.
    UnitCursorState cursor_;

    void* ResolvePtr() const;

    // Resolves under a read lock held for the result's lifetime; see Resolved.
    template <typename T>
    Resolved<T> Resolve() const {
        return Resolved<T>([this] { return ResolvePtr(); });
    }

   public:
    Unit() = default;
    explicit operator bool() const {
        GameReadLock guard;
        return ResolvePtr() != nullptr;
    }
    bool operator==(const Unit& other) const;

    // Extracts unitId/type from a raw D2UnitStrc pointer.
    static Unit FromPtr(void* p);

    // === Direct struct reads ===
    UnitType Type() const;
    uint32_t ClassId() const;
    uint32_t Mode() const;
    uint32_t Id() const;
    Act Act() const;
    UnitFlagEx FlagsEx() const;

    // === Position ===
    // Pos()/TargetPos() are in game coordinates (same convention as Room/Level
    // getters - see docs/coords.md).
    Position Pos() const;
    // Pos() with the fraction a moving unit (player, monster, missile) keeps in
    // its path's 16.16 fixed-point position, for drawing and smooth movement;
    // other units sit on whole coordinates. A float, so precise to about 1/500
    // of a coordinate at large coordinates - integer logic uses Pos().
    PointF PrecisePos() const;
    Position TargetPos() const;
    LevelId Area() const;

    // === Stats ===
    uint32_t Hp() const;
    uint32_t HpMax() const;
    uint32_t Mp() const;
    uint32_t MpMax() const;
    uint32_t Stamina() const;
    uint32_t StaminaMax() const;
    uint32_t CharLevel() const;
    int32_t GetStat(Stat stat, uint16_t sub = 0) const;
    bool HasState(State state) const;

    std::vector<StatEntry> GetAllStats() const;
    // Returns detailed stat list for getStat(-2): includes both base stats and stat-list stats.
    // Reference: InsertStatsToGenericObject iterates pUnit->pStats and D2COMMON_GetStatList(pUnit, NULL, 0x40).
    // Each (stat, subindex) appears once, holding the value of the last source that has it. Plain entries come
    // first and skill entries (subindex > 0x200: skill << 6 | level) after them, each group in source order.
    std::vector<StatEntry> GetDetailedStats() const;
    std::vector<StatListEntry> GetStatLists() const;

    // === Name ===
    std::string Name() const;
    std::string ItemFullName() const;

    // === Unit info ===
    uint32_t Direction() const;
    std::optional<uint16_t> SuperUniqueId() const;
    MonsterSpecType SpecType() const;
    uint32_t ItemCount() const;

    // Resolves the owning unit. Game-impl dispatches three ways on Type():
    //   Monster -> summoner via fn::GetMonsterOwner(unitId)
    //   Missile -> the caster the missile records, when it is in view
    //   Item    -> pItemData->pOwnerInventory->pOwner
    //   other   -> nullopt
    // Returns a fully resolved Unit handle or nullopt when no owner exists.
    std::optional<Unit> GetOwner() const;

    // === Item-specific ===
    std::string ItemCode() const;
    uint16_t PrefixNum() const;
    uint16_t SuffixNum() const;
    // Automagic affix id (D2ItemData wAutoAffix) - an inherent affix some items carry;
    // used for the game's normal-item transformcolor fallback in ItemColor.
    uint16_t AutoAffixNum() const;
    uint16_t RarePrefixNum() const;
    uint16_t RareSuffixNum() const;
    // Item prefix/suffix code arrays - fixed-size 3 slots matching D2's
    // `wMagicPrefix[3]` / `wMagicSuffix[3]` (D2MOO `ITEMS_MAX_MODS == 3`).
    // Empty slots are 0.
    static constexpr size_t MAX_AFFIX_SLOTS = 3;
    std::array<uint16_t, MAX_AFFIX_SLOTS> PrefixNums() const;
    std::array<uint16_t, MAX_AFFIX_SLOTS> SuffixNums() const;
    ItemQuality Quality() const;
    NodePage Node() const;
    ItemLocation ItemLocation() const;
    InventoryPage InventoryPage() const;
    // The stash tab holding this item; nullopt unless the item is in the local
    // player's stash.
    std::optional<StashTab> StashTab() const;
    // Item grid footprint (inventory xSize/ySize from item txt data).
    Size Size() const;
    uint32_t ItemType() const;
    std::string Description() const;
    BodyLocation BodyLocation() const;
    uint32_t ItemLevel() const;
    uint32_t LevelRequirement() const;
    uint32_t GfxIndex() const;
    ItemFlag ItemFlags() const;
    uint16_t ItemFormat() const;
    std::optional<uint32_t> FileIndex() const;
    uint32_t EarLevel() const;
    std::string ItemPlayerName() const;
    uint32_t ItemCost(ItemCostMode mode, uint32_t npcClassId, Difficulty difficulty) const;
    // Display name of a magic affix code (prefixes and suffixes share one code
    // space) in this item's affix tables; nullopt for code 0 or a code with no
    // name.
    std::optional<std::string> MagicAffixName(uint16_t code) const;

    // --- Framework-impl (defined in Common.cpp) ---
    std::string Prefix() const;
    std::string Suffix() const;
    // Empty slots are preserved as nullopt so JS scripts can index by slot -
    // reference parity, JSUnit.cpp:341-394 emits sparse arrays with
    // `JS_SetElement` only on non-zero codes.
    std::array<std::optional<std::string>, MAX_AFFIX_SLOTS> Prefixes() const;
    std::array<std::optional<std::string>, MAX_AFFIX_SLOTS> Suffixes() const;

    // === Object-specific ===
    uint32_t ObjType() const;
    bool IsLocked() const;

    // === Player-specific ===
    MoveMode RunWalk() const;
    uint32_t WeaponSwitch() const;

    // This player's current mercenary as the client's pet roster records it: the first
    // Mercenary record the player owns, passing over dead records unless `includeDead`,
    // resolved to its unit. The game finds its merc this way, never in the unit table: a
    // new hire's record goes to the head of the roster, while the replaced merc's record
    // stays behind it flagged dead and its unit can linger in the client's unit list.
    // nullopt when no record matches or its unit is not in the unit table, and, unless
    // includeDead, when the unit is not in a room (the client keeps its own merc's unit,
    // roomless, while it is out of view).
    std::optional<Unit> GetMerc(bool includeDead) const;

    // === Traversal ===
    // Each primitive returns nullopt when the chain is empty/exhausted, so the
    // standard loop pattern is
    //   for (auto u = First(); u; u = u->Next()) { ... }
    // where both sides are `std::optional<Unit>`.
    std::optional<Unit> GetFirstItem() const;
    std::optional<Unit> GetNextItem() const;
    // First unit of `type` in that hash table (walks buckets for first non-null).
    static std::optional<Unit> GetFirstInGame(UnitType type);
    // Next unit along the hash-chain (`pUnit->pListNext`). Distinct from pRoomNext.
    std::optional<Unit> GetNextInGame() const;
    std::string GetParentName() const;  // For objects: returns pObjectData->szOwner
    Room GetRoom() const;

    // === Framework-impl (defined inline in Finders.h) ===
    // Unified hash-table search. Reference parallel: GetUnit(name, classId, type, mode, unitId).
    static std::optional<Unit> FindFirst(const UnitCursorState& state);
    // Find next unit matching stored cursor. Returns new handle pointing to next match.
    std::optional<Unit> FindNext() const;
    // Walk this unit's inventory and return the first item matching `state`
    // (name / classId / mode / unitId, all optional). The returned handle is
    // stamped with kind=InventoryItem, owner = *this, and the cursor state so
    // FindNextInventoryItem() can resume with the same criteria. Reference
    // parallel: GetInvUnit(pOwner, ...).
    std::optional<Unit> FindFirstInventoryItem(const UnitCursorState& state = {}) const;
    // Find next inventory item matching stored cursor + owner. Returns new handle.
    std::optional<Unit> FindNextInventoryItem() const;
    // Bulk collect of this unit's inventory items via GetFirstItem/GetNextItem.
    // Empty vector on no inventory (binding emits JS `undefined` in that case).
    std::vector<Unit> GetItems() const;

    // === Cursor access (for getNext() to update iteration state from JS args) ===
    UnitCursorState& Cursor() { return cursor_; }
    const UnitCursorState& Cursor() const { return cursor_; }

    // === Kind/identity access (read-only - set at construction via factory methods) ===
    UnitKind Kind() const { return kind_; }

    // === Skill methods ===
    struct SkillInfo {
        Skill skillId;
        uint32_t baseLevel;
        uint32_t totalLevel;
    };
    std::string GetSkillName(Hand hand) const;
    // nullopt when the unit has no skill in that hand.
    std::optional<Skill> GetSkillId(Hand hand) const;
    std::vector<SkillInfo> GetAllSkills() const;
    // The skill the unit last used (its skill list's used-skill entry); nullopt
    // when there is none. Skill::Attack is a real answer.
    std::optional<Skill> LastUsedSkill() const;
    // Charge filter:
    //   nullopt -> non-charge skills only (IsCharge == 0).
    //   false   -> no filter (match any skill).
    //   true    -> charge-only skills (IsCharge == 1).
    std::optional<uint32_t> GetSkillLevel(Skill skill, bool includeExtraLevels,
                                          std::optional<bool> charge = std::nullopt) const;
    // The game's own use-state check for the unit's (non-charge) skill; Disabled when the unit does not have it.
    SkillUseState SkillState(Skill skill) const;

    // === Actions ===
    void Move(Position target) const;
    bool Interact() const;
    // Returns true on dispatch, false when `level` is not a valid waypoint
    // (levels.txt[level].Waypoint == 255) or the unit can't be resolved.
    bool TakeWaypoint(LevelId level) const;

    void Repair() const;
    bool UseMenu(uint16_t menuId) const;
    ClickResult EquipItem() const;
    void Overhead(const std::string& text) const;
    void Revive() const;
    bool Shop(ShopMode mode) const;
    bool SetSkill(Skill skill, Hand hand, std::optional<uint32_t> itemId) const;
    uint32_t GetMinionCount(uint32_t type) const;
    uint32_t GetRepairCost(uint32_t npcClassId) const;
    bool HasEnchant(uint32_t enchantId) const;

    // === Factory methods ===
    static Unit Player();
    static std::optional<Unit> Find(uint32_t id, std::optional<UnitType> type = std::nullopt);
    static std::optional<Unit> CursorItem();
    static std::optional<Unit> Selected();
    static std::optional<Unit> SelectedInventoryItem();
    static std::optional<Unit> InteractingNPC();
};

}  // namespace d2bs::game
