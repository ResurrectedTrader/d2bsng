#include "GameFunctions.h"

#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Windows.h>

#include "api/classes/game/JSArea.h"
#include "api/classes/game/JSControl.h"
#include "api/classes/game/JSParty.h"
#include "api/classes/game/JSPresetUnit.h"
#include "api/classes/game/JSRoom.h"
#include "api/classes/game/JSStashTab.h"
#include "api/classes/game/JSUnit.h"
#include "api/core/Convert.h"
#include "api/core/Error.h"
#include "api/core/Extract.h"
#include "api/core/Function.h"
#include "api/globals/TxtTableAccess.h"
#include "components/navigation/Pathfinder.h"
#include "components/script/ScriptEngine.h"
#include "config/AppConfig.h"
#include "game/Constants.h"
#include "game/Control.h"
#include "game/GameLock.h"
#include "game/GameThread.h"
// ReSharper disable once CppUnusedIncludeDirective - inline Find*/Get* defs (declared in the handle headers)
#include "game/Finders.h"
#include "game/GameHelpers.h"
#include "game/Level.h"
#include "game/Party.h"
#include "game/Room.h"
#include "game/Unit.h"
#include "utils/utils.h"

namespace d2bs::runtime::api::globals {

using namespace d2bs::runtime::api;
using namespace d2bs::runtime::api::classes;

namespace {

// Emit a JS array of {x, y} objects from a span of pathfinding positions.
v8::Local<v8::Array> PositionsToJS(v8::Isolate* isolate, v8::Local<v8::Context> context,
                                   std::span<const navigation::Position> points) {
    auto arr = v8::Array::New(isolate, static_cast<int32_t>(points.size()));
    for (size_t i = 0; i < points.size(); ++i) {
        v8::HandleScope innerScope(isolate);
        arr->Set(context, i, convert::ToJS(isolate, points[i])).Check();
    }
    return arr;
}

// Euclidean distance between two points (used by getDistance in all its arg shapes).
// Promoted out of the inline lambda so the algorithm lives in one place.
double Distance(game::Point a, game::Point b) {
    double dx = b.x - a.x;
    double dy = b.y - a.y;
    return std::abs(std::sqrt((dx * dx) + (dy * dy)));
}

}  // namespace

// NOLINTNEXTLINE(readability-function-size) - registration function, intentionally large
void RegisterGameFunctions(v8::Isolate* isolate, v8::Local<v8::ObjectTemplate> global) {
    /// @description Find the first game unit matching optional type/name/classId/mode/id criteria.
    /// @signature getUnit(special: number)
    /// @param special {number} - 100 = cursor item, 101 = selected unit (falls back to selected inventory item)
    /// @signature getUnit(type: UnitType, name?: string, mode?: number, unitId?: number)
    /// @param type {UnitType|number} - a UnitType value; out-of-range searches all types. Pass -1 (or omit) for no
    /// filter.
    /// @param name {string} - unit name filter. Pass -1 (or omit) for no filter.
    /// @param mode {number} - unit mode filter. Pass -1 (or omit) for no filter. Two special forms: if mode >= 100 and
    ///   the unit is an item, it filters by the item's inventory page matching (mode - 100) - 100=inventory,
    ///   101=equip, 102=trade, 103=cube, 104=stash, 105=belt; an item with no page (255) matches none. If bit 29 is
    ///   set (mode | 0x20000000), the low 28 bits are a bitmask: the unit matches when its mode equals any bit
    ///   position 0..27 that is set in mode (e.g. 0x20000003 matches modes 0 or 1).
    /// @param unitId {number} - specific unit id filter. Pass -1 (or omit) for no filter.
    /// @signature getUnit(type: UnitType, classId?: number, mode?: number, unitId?: number)
    /// @param classId {number} - class id filter (mutually exclusive with name). Pass -1 (or omit) for no filter.
    /// @returns {Unit|undefined} - matching unit, or undefined if not found
    function::Register(
        isolate, global, "getUnit", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            // Reference: if (argc < 1) return JS_TRUE; (returns undefined with no args)
            if (args.Length() < 1) {
                return;
            }

            // Special types handled via arg[0] only: ITEM_LOCATION_MODE_OFFSET (100) =
            // cursor item, 101 = selected unit. Remaining args are ignored on these paths
            // (matches reference).
            if (args[0]->IsNumber()) {
                uint32_t type = convert::To<uint32_t>(isolate, args[0]);
                if (type == game::ITEM_LOCATION_MODE_OFFSET) {
                    auto unit = game::Unit::CursorItem();
                    if (!unit) {
                        return;
                    }
                    args.GetReturnValue().Set(JSUnit::CreateInstance(isolate, context, *unit));
                    return;
                }
                if (type == game::ITEM_LOCATION_MODE_OFFSET + 1) {
                    auto unit = game::Unit::Selected();
                    // Reference lines 605-608: fall back to SelectedInventoryItem if no selected unit
                    if (!unit) {
                        unit = game::Unit::SelectedInventoryItem();
                    }
                    if (!unit) {
                        return;
                    }
                    args.GetReturnValue().Set(JSUnit::CreateInstance(isolate, context, *unit));
                    return;
                }
            }

            // Normal unit lookup: getUnit(type[, name/classId[, mode[, unitId]]])
            // Parsed linearly in arg order. IsUint32 (not IsNumber): scripts pass -1 to
            // mean "no filter" - IsUint32 rejects negative values, leaving optionals
            // nullopt. IsNumber would accept -1 and store 0xFFFFFFFF as engaged.
            game::UnitCursorState cursor;
            if (args[0]->IsUint32()) {
                auto rawType = convert::To<uint32_t>(isolate, args[0]);
                // Valid unit types are 0-5. Values outside this range trigger "search all types."
                if (rawType <= static_cast<uint32_t>(game::UnitType::Tile)) {
                    cursor.type = static_cast<game::UnitType>(rawType);
                }
            }
            if (args.Length() >= 2) {
                // arg[1] is string (name) OR uint32 (classId) - mutually exclusive.
                if (args[1]->IsString()) {
                    cursor.name = convert::ToString(isolate, args[1]);
                } else if (args[1]->IsUint32()) {
                    cursor.classId = convert::To<uint32_t>(isolate, args[1]);
                }
            }
            if (args.Length() >= 3 && args[2]->IsUint32()) {
                cursor.mode = convert::To<uint32_t>(isolate, args[2]);
            }
            if (args.Length() >= 4 && args[3]->IsUint32()) {
                cursor.unitId = convert::To<uint32_t>(isolate, args[3]);
            }

            // Reference calls GetUnit(szName, nClassId, nType, nMode, nUnitId) which searches
            // by all-optional cursor criteria; FindFirst stamps the cursor onto the result.
            auto unit = game::Unit::FindFirst(cursor);
            if (!unit) {
                return;
            }

            // Reference line 624: getUnit always uses PRIVATE_UNIT
            // Reference line 625: store search params, not live unit values (FindFirst already stamps).
            args.GetReturnValue().Set(JSUnit::CreateInstance(isolate, context, *unit));
        });

    /// @description Compute an A* path between two world coordinates on a level.
    /// @signature getPath(area: LevelId, srcX: number, srcY: number, dstX: number, dstY: number, reductionType?:
    /// number, radius?: number, reject?: function, reduce?: function, mutate?: function)
    /// @param area {LevelId} - level/area id (must be non-zero)
    /// @param srcX {number} - source x world coordinate
    /// @param srcY {number} - source y world coordinate
    /// @param dstX {number} - destination x world coordinate
    /// @param dstY {number} - destination y world coordinate
    /// @param reductionType {number} - path reduction mode (default 0): 0 = walk, 1 = teleport, 2 = none, 3 = callback
    /// (requires reject/reduce/mutate)
    /// @param radius {number} - spacing of a walk or teleport path's points (default 20); 1 to 100 for teleport
    /// @param reject {function} - rejects a point; required when reductionType == 3
    /// @param reduce {function} - reduces the point list; required when reductionType == 3
    /// @param mutate {function} - mutates a point; required when reductionType == 3
    /// @callback reject(x: number, y: number) -> {boolean} - return true to drop this point from the path; asked at
    /// most once per point of a search, and never about a point outside the act's levels
    /// @callback reduce(path: Array<{x: number, y: number}>) -> {Array<{x: number, y: number}>} - return the reduced
    /// point list
    /// @callback mutate(x: number, y: number) -> {[number, number]} - return the mutated point as a positional [x, y]
    /// array; a result that is not an object keeps the point
    /// @returns {Array<{x:number,y:number}>} - array of path positions, empty when there is no path or the start or end
    /// lies outside the current act's levels. With reductionType 3 the callbacks are called with getPath's own `this`,
    /// and the path is empty when the game or the act changes while one runs.
    /// @throws {Error} - area is 0 (invalid level)
    /// @throws {Error} - the level is not loaded: it is not in the player's current act ("Level not loaded")
    /// @throws {RangeError} - reductionType is outside 0-3
    /// @throws {RangeError} - reductionType is 1 and radius is outside 1-100
    /// @throws {Error} - reductionType is 3 but reject/reduce/mutate functions are missing ("getPath reduction type 3
    /// needs reject, reduce and mutate functions")
    /// @throws {*} - whatever a reject, reduce or mutate callback throws: it ends the search, and getPath rethrows it
    /// @throws {TypeError} - mutate returned an object whose [0] or [1] is not a number in the 32-bit integer range
    function::Register(
        isolate, global, "getPath", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            // Delegates to d2bs::pathfinding::FindPath after parsing and validating args.
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            if (args.Length() < 5) {
                error::ThrowTypeError(isolate, "getPath requires at least 5 arguments");
                return;
            }

            const auto area = convert::To<game::LevelId>(isolate, args[0]);
            auto src = extract::Position(args, 1).value_or(game::Position::Zero);
            auto dst = extract::Position(args, 3).value_or(game::Position::Zero);
            uint32_t reductionType = 0;
            uint32_t radius = 20;
            if (args.Length() > 5) {
                reductionType = convert::To<uint32_t>(isolate, args[5]);
            }
            if (args.Length() > 6) {
                radius = convert::To<uint32_t>(isolate, args[6]);
            }

            if (area == game::LevelId::None) {
                error::ThrowError(isolate, "Invalid level passed to getPath");
                return;
            }

            if (reductionType > static_cast<uint32_t>(navigation::ReductionType::JSCallback)) {
                error::ThrowRangeError(isolate, "reductionType must be 0-3");
                return;
            }

            // The teleport search scans (2 * radius + 1)^2 offsets for its jump targets.
            constexpr uint32_t MAX_TELEPORT_RADIUS = 100;
            if (reductionType == static_cast<uint32_t>(navigation::ReductionType::Teleport) &&
                (radius == 0 || radius > MAX_TELEPORT_RADIUS)) {
                error::ThrowRangeError(isolate, "getPath teleport radius must be 1-100");
                return;
            }

            if (reductionType == static_cast<uint32_t>(navigation::ReductionType::JSCallback) &&
                (args.Length() < 10 || !args[7]->IsFunction() || !args[8]->IsFunction() || !args[9]->IsFunction())) {
                error::ThrowError(isolate, "getPath reduction type 3 needs reject, reduce and mutate functions");
                return;
            }

            // Reference: a level outside the loaded act throws as getCollision does.
            if (!game::Level::Get(area)) {
                error::ThrowError(isolate, "Level not loaded");
                return;
            }

            auto context = isolate->GetCurrentContext();

            navigation::PathRequest request;
            request.areaId = area;
            request.start = src;
            request.end = dst;
            request.reduction = static_cast<navigation::ReductionType>(reductionType);
            request.radius = static_cast<int32_t>(radius);
            std::stop_token scriptToken;
            if (auto* script = script::ScriptEngine::Instance().GetScript(isolate)) {
                scriptToken = script->GetStopToken();
            }
            // The search ends on the script's stop, and for reduction type 3 also once a callback throws or the game
            // moves on under it.
            std::stop_source searchStop;
            const std::stop_callback forwardStop(scriptToken, [&searchStop] { searchStop.request_stop(); });
            request.cancelToken = searchStop.get_token();

            // Set once the search must end: every later callback then returns at once, without running script.
            bool isStopped = false;
            // Set when a callback threw: its exception is rethrown to getPath's caller instead of a path.
            bool hasThrown = false;

            std::vector<navigation::Position> path;
            if (reductionType == static_cast<uint32_t>(navigation::ReductionType::JSCallback)) {
                auto rejectFunc = args[7].As<v8::Function>();
                auto reduceFunc = args[8].As<v8::Function>();
                auto mutateFunc = args[9].As<v8::Function>();
                const v8::Local<v8::Value> receiver = args.This();

                // A callback runs script without the game lock, so the game can move on during it. The search reads
                // only its own copy of the level's collision, except to load a level it walks into, so it ends (with
                // no path) once the game or the act it started in is gone rather than mix in another one's levels.
                const uint32_t mapSeed = game::GetMapSeed();
                const auto act = game::Unit::Player().Act();
                auto stop = [&searchStop, &isStopped] {
                    isStopped = true;
                    searchStop.request_stop();
                };
                // True when the call went through and the search may go on.
                auto finishCall = [&](v8::TryCatch& tryCatch, bool hasResult) -> bool {
                    if (!hasResult || tryCatch.HasCaught()) {
                        hasThrown = true;
                        stop();
                        tryCatch.ReThrow();
                        return false;
                    }
                    if (game::GetMapSeed() != mapSeed || game::Unit::Player().Act() != act) {
                        stop();
                        return false;
                    }
                    return true;
                };

                // reject's answer for each point it was asked about: as in d2bs it is asked at most once per point.
                std::unordered_map<uint64_t, bool> verdicts;
                request.jsReject = [&, isolate, context, rejectFunc, receiver](navigation::Position p) -> bool {
                    // A blocked point: a stopped search drains without calling script again.
                    if (isStopped) {
                        return true;
                    }
                    const uint64_t key = (static_cast<uint64_t>(p.x) << 32U) | p.y;
                    if (const auto known = verdicts.find(key); known != verdicts.end()) {
                        return known->second;
                    }
                    v8::HandleScope scope(isolate);
                    v8::TryCatch tryCatch(isolate);
                    std::array<v8::Local<v8::Value>, 2> argv = {convert::ToJS(isolate, p.x),
                                                                convert::ToJS(isolate, p.y)};
                    v8::Local<v8::Value> result;
                    if (!finishCall(tryCatch,
                                    rejectFunc->Call(context, receiver, argv.size(), argv.data()).ToLocal(&result))) {
                        return true;
                    }
                    const bool isBlocked = result->BooleanValue(isolate);
                    verdicts.emplace(key, isBlocked);
                    return isBlocked;
                };

                request.jsReduce =
                    [&, isolate, context, reduceFunc,
                     receiver](const std::vector<navigation::Position>& path) -> std::vector<navigation::Position> {
                    if (isStopped) {
                        return {};
                    }
                    v8::HandleScope scope(isolate);
                    v8::TryCatch tryCatch(isolate);

                    auto pathArr = PositionsToJS(isolate, context, path);

                    std::array<v8::Local<v8::Value>, 1> argv = {pathArr};
                    v8::Local<v8::Value> result;
                    if (!finishCall(tryCatch,
                                    reduceFunc->Call(context, receiver, argv.size(), argv.data()).ToLocal(&result))) {
                        return {};
                    }
                    if (!result->IsArray()) {
                        return path;
                    }

                    auto resultArr = result.As<v8::Array>();
                    std::vector<navigation::Position> reduced;
                    reduced.reserve(resultArr->Length());
                    for (uint32_t i = 0; i < resultArr->Length(); i++) {
                        v8::Local<v8::Value> elem;
                        if (!resultArr->Get(context, i).ToLocal(&elem)) {
                            finishCall(tryCatch, false);
                            return {};
                        }
                        if (auto pt = extract::Position(isolate, elem))
                            reduced.push_back(*pt);
                    }
                    // Reading an element's x and y can run a getter that throws.
                    if (!finishCall(tryCatch, true)) {
                        return {};
                    }
                    return reduced;
                };

                request.jsMutate = [&, isolate, context, mutateFunc,
                                    receiver](navigation::Position p) -> navigation::Position {
                    if (isStopped) {
                        return p;
                    }
                    v8::HandleScope scope(isolate);
                    v8::TryCatch tryCatch(isolate);
                    std::array<v8::Local<v8::Value>, 2> argv = {convert::ToJS(isolate, p.x),
                                                                convert::ToJS(isolate, p.y)};
                    v8::Local<v8::Value> result;
                    if (!finishCall(tryCatch,
                                    mutateFunc->Call(context, receiver, argv.size(), argv.data()).ToLocal(&result))) {
                        return p;
                    }
                    // A result that isn't an object keeps the point.
                    if (!result->IsObject()) {
                        return p;
                    }
                    auto point = result.As<v8::Object>();
                    // The element reads can run getters and the conversions valueOf, both script.
                    auto readCoord = [&](uint32_t index, int32_t& out) -> bool {
                        v8::Local<v8::Value> elem;
                        double value = 0;
                        if (!point->Get(context, index).ToLocal(&elem) || !elem->NumberValue(context).To(&value)) {
                            return false;
                        }
                        // A double outside int32 range (the infinities included) has no defined cast.
                        if (std::isnan(value) || value <= -2147483649.0 || value >= 2147483648.0) {
                            error::ThrowTypeError(
                                isolate,
                                "getPath mutate must return [x, y] with two numbers in the 32-bit integer range");
                            return false;
                        }
                        out = static_cast<int32_t>(value);
                        return true;
                    };
                    int32_t x = 0;
                    int32_t y = 0;
                    if (!finishCall(tryCatch, readCoord(0, x) && readCoord(1, y))) {
                        return p;
                    }
                    return {.x = static_cast<uint32_t>(x), .y = static_cast<uint32_t>(y)};
                };
                // The callbacks hold references into this scope, so the search runs inside it.
                path = navigation::FindPath(request);
            } else {
                path = navigation::FindPath(request);
            }

            // The callback's exception is pending for getPath's caller.
            if (hasThrown) {
                return;
            }
            args.GetReturnValue().Set(PositionsToJS(isolate, context, path));
        });

    /// @description Read the collision flag at a world coordinate. A position outside the given level is read from
    /// the level of the current act that covers it.
    /// @signature getCollision(levelId: LevelId, x: number, y: number)
    /// @param levelId {LevelId} - level id
    /// @param x {number} - world x coordinate
    /// @param y {number} - world y coordinate
    /// @returns {CollisionFlag} - collision flags at the cell, or All (0xFFFF) if no room contains the position
    /// @throws {Error} - the level is not loaded
    function::Register(
        isolate, global, "getCollision", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            if (args.Length() < 3 || !args[0]->IsUint32() || !args[1]->IsUint32() || !args[2]->IsUint32()) {
                error::ThrowTypeError(isolate, "Invalid arguments.");
                return;
            }

            const auto levelId = convert::To<game::LevelId>(isolate, args[0]);
            auto pos = extract::Position(args, 1).value();  // strict IsUint32 above guarantees this

            bool isLevelLoaded = false;
            auto collision = game::CollisionFlag::None;
            {
                game::GameReadLock lock;
                if (auto level = game::Level::Get(levelId)) {
                    isLevelLoaded = true;
                    collision = navigation::CollisionAt(*level, pos);
                }
            }
            if (!isLevelLoaded) {
                error::ThrowError(isolate, "Level not loaded");
                return;
            }
            args.GetReturnValue().Set(std::to_underlying(collision));
        });

    /// @description Get the player's mercenary HP as a percentage (0-100).
    /// @signature getMercHP()
    /// @returns {number} - Merc HP as a percent (0-100; 0 while the merc lies dead in view, or with no max HP);
    /// undefined if there is no player or no merc in view; false if the game was not ready.
    function::Register(
        isolate, global, "getMercHP", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }
            // One lock across the player test and the merc reads, so they all see the same frame.
            game::GameReadLock lock;
            // Reference: global version always uses player unit
            auto player = game::Unit::Player();
            if (!player)
                return;
            // The current merc dead or alive, as long as it is in a room: d2bs walks the loaded rooms, where a dead
            // merc lies until the game removes it.
            auto merc = player.GetMerc(true);
            if (!merc || !merc->GetRoom())
                return;
            // The merc's own mode: its dead mode (12) is a player's kick, so the owner's mode says nothing here.
            if (merc->Mode() == std::to_underlying(game::MonsterMode::Dead)) {
                args.GetReturnValue().Set(0);
                return;
            }
            // A hireling's Hp() is the game's HP percent scaled to max HP and rounded down, so rounding back up
            // recovers that percent (exactly whenever max HP is at least 100).
            const uint32_t maxHp = merc->HpMax();
            args.GetReturnValue().Set(maxHp > 0 ? ((100 * merc->Hp()) + maxHp - 1) / maxHp : 0U);
        });

    /// @description Get the current cursor type.
    /// @signature getCursorType(mode?: number)
    /// @param mode {number} - 1 = shop cursor, otherwise regular cursor (default 0)
    /// @returns {number} - cursor type id
    function::Register(
        isolate, global, "getCursorType", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            int32_t type = 0;
            if (args.Length() > 0) {
                type = convert::To<int32_t>(isolate, args[0]);
            }

            // type 1 = shop mode (check for shop-specific cursor), 0 = regular cursor
            bool isShop = (type == 1);
            args.GetReturnValue().Set(game::GetCursorType(isShop));
        });

    /// @description Look up a skill id by name, case-insensitively: the 1.14d skill names while the legacySkillNames
    /// compatibility flag is on, else the game's skills.txt names.
    /// @signature getSkillByName(name: string)
    /// @param name {string} - skill name
    /// @returns {Skill|undefined} - skill id, or undefined if not found
    function::Register(
        isolate, global, "getSkillByName", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1 || !args[0]->IsString()) {
                return;
            }

            std::string name = convert::ToString(isolate, args[0]);
            auto skillId = game::GetSkillByName(name);
            if (!skillId) {
                return;
            }
            args.GetReturnValue().Set(std::to_underlying(*skillId));
        });

    /// @description Resolve a skill's localized name from its id (skills.txt -> skilldesc -> locale string).
    /// @signature getSkillById(skillId: Skill)
    /// @param skillId {Skill} - skill id
    /// @returns {string} - localized skill name, or "Unknown" on lookup failure
    function::Register(
        isolate, global, "getSkillById", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1 || !args[0]->IsNumber()) {
                args.GetReturnValue().Set(convert::ToJS(isolate, "Unknown"));
                return;
            }

            int32_t skillId = convert::To<int32_t>(isolate, args[0]);

            // Chain: skills table -> skilldesc row -> locale string ID -> localized name
            static_assert(std::variant_size_v<game::TxtValue> == 3,
                          "TxtValue alternatives changed - review the get_if<int64_t> assumption below");
            auto descCell = game::GetTxtValue("skills", skillId, "skilldesc");
            if (auto* descRow = std::get_if<int64_t>(&descCell); descRow != nullptr && *descRow > 0) {
                auto strCell = game::GetTxtValue("skilldesc", static_cast<uint32_t>(*descRow), "str name");
                if (auto* strId = std::get_if<int64_t>(&strCell); strId != nullptr && *strId > 0) {
                    auto name = game::GetLocaleString(static_cast<uint16_t>(*strId));
                    if (!name.empty()) {
                        args.GetReturnValue().Set(convert::ToJS(isolate, name));
                        return;
                    }
                }
            }
            // Fallback: return "Unknown" (matching reference behavior)
            args.GetReturnValue().Set(convert::ToJS(isolate, "Unknown"));
        });

    /// @description Get a localized game string by its numeric locale string id.
    /// @signature getLocaleString(localeId: number)
    /// @param localeId {number} - locale string id (lower 16 bits used)
    /// @returns {string|undefined} - the localized string (may be empty), or undefined if missing arg
    function::Register(
        isolate, global, "getLocaleString", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1 || !args[0]->IsNumber()) {
                args.GetReturnValue().SetUndefined();
                return;
            }

            uint16_t localeId = convert::To<uint16_t>(isolate, args[0]);
            std::string text = game::GetLocaleString(localeId);
            args.GetReturnValue().Set(convert::ToJS(isolate, text));
        });

    /// @description Measure the pixel size of a text string in a given game font.
    /// @signature getTextSize(text: string, font: number, asObject?: boolean)
    /// @param text {string} - the text to measure
    /// @param font {number} - game font id
    /// @param asObject {boolean} - true returns {width, height}, false/omitted returns [width, height]
    /// @returns {Array<number>|{width:number,height:number}|false} - size as array or object, false on bad arg types
    function::Register(
        isolate, global, "getTextSize", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            if (args.Length() < 2) {
                error::ThrowTypeError(isolate, "getTextSize requires at least 2 arguments");
                return;
            }

            if (!args[0]->IsString() || !args[1]->IsNumber()) {
                args.GetReturnValue().SetFalse();
                return;
            }

            std::string text = convert::ToString(isolate, args[0]);
            uint32_t font = convert::To<uint32_t>(isolate, args[1]);

            bool asObject = false;
            if (args.Length() > 2 && args[2]->IsBoolean()) {
                asObject = args[2]->BooleanValue(isolate);
            }

            auto size = game::GetTextSize(text, font);

            if (asObject) {
                args.GetReturnValue().Set(convert::ToJS(isolate, size));
            } else {
                auto arr = v8::Array::New(isolate, 2);
                arr->Set(context, 0, convert::ToJS(isolate, static_cast<int32_t>(size.width))).Check();
                arr->Set(context, 1, convert::ToJS(isolate, static_cast<int32_t>(size.height))).Check();
                args.GetReturnValue().Set(arr);
            }
        });

    /// @description Query whether a UI flag is set.
    /// @signature getUIFlag(flag: UiFlag)
    /// @param flag {UiFlag} - UI flag id
    /// @returns {boolean|undefined} - true if the flag is set, undefined if missing arg
    function::Register(
        isolate, global, "getUIFlag", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1 || !args[0]->IsNumber()) {
                return;
            }

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            const auto flag = convert::To<game::UiFlag>(isolate, args[0]);
            args.GetReturnValue().Set(game::GetUIFlag(flag));
        });

    /// @description Query trade-related info by mode.
    /// @signature getTradeInfo(mode: TradeInfoMode)
    /// @param mode {TradeInfoMode} - which trade value to read
    /// @returns {number|string|null|false} - id for modes 0/2, name-or-null for mode 1, false otherwise
    function::Register(
        isolate, global, "getTradeInfo", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            args.GetReturnValue().SetFalse();

            if (args.Length() < 1) {
                return;
            }

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            // Reference line 948: must be an integer argument
            if (!args[0]->IsNumber()) {
                return;
            }

            auto mode = convert::To<game::TradeInfoMode>(isolate, args[0]);
            switch (mode) {
                case game::TradeInfoMode::RecentTradeId:
                    // Reference: INT_TO_JSVAL(*p_D2CLIENT_RecentTradeId)
                    args.GetReturnValue().Set(game::GetRecentTradeId());
                    break;
                case game::TradeInfoMode::RecentTradeName: {
                    // Reference: returns name string or null
                    auto info = d2bs::game::GetTradeInfo(game::TradeInfoMode::RecentTradeName);
                    if (info) {
                        args.GetReturnValue().Set(convert::ToJS(isolate, *info));
                    } else {
                        args.GetReturnValue().SetNull();
                    }
                    break;
                }
                case game::TradeInfoMode::RecentTradeId2:
                    // Reference: INT_TO_JSVAL(*p_D2CLIENT_RecentTradeId)
                    args.GetReturnValue().Set(game::GetRecentTradeId());
                    break;
                default:
                    break;
            }
        });

    /// @description Check whether a waypoint is active/known.
    /// @signature getWaypoint(waypointId: number)
    /// @param waypointId {number} - waypoint id (values > 40 are clamped to 0)
    /// @returns {boolean} - true if the waypoint is set
    function::Register(
        isolate, global, "getWaypoint", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1 || !args[0]->IsNumber()) {
                args.GetReturnValue().SetFalse();
                return;
            }

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            uint32_t waypointId = convert::To<uint32_t>(isolate, args[0]);
            // Clamp waypointId > MAX_WAYPOINT_ID to 0 (matching reference behavior)
            if (waypointId > game::MAX_WAYPOINT_ID) {
                waypointId = 0;
            }
            args.GetReturnValue().Set(game::HasWaypoint(waypointId) != 0);
        });

    /// @description Get a Room object by level, by coordinates, or for the player's current level.
    /// @signature getRoom()
    /// @signature getRoom(levelId: LevelId)
    /// @param levelId {LevelId} - level id; 0 returns the player's current room, else the level's first room
    /// @signature getRoom(x: number, y: number)
    /// @param x {number} - world x coordinate (must be non-zero); searches the player's level
    /// @param y {number} - world y coordinate (must be non-zero)
    /// @signature getRoom(levelId: LevelId, x: number, y: number)
    /// @returns {Room|undefined} - the matching Room; falls back to the level's first room if no coordinate match
    /// @throws {Error} - the game is not ready
    function::Register(
        isolate, global, "getRoom", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::ThrowError(isolate, "Game not ready");
                return;
            }

            const bool isLevelForm =
                args.Length() >= 3 && args[0]->IsNumber() && args[1]->IsNumber() && args[2]->IsNumber();
            std::optional<game::Position> coords;
            if (args.Length() >= 2) {
                coords = extract::Position(args, isLevelForm ? 1 : 0);
            }

            game::Room room;
            {
                game::GameReadLock lock;

                if (args.Length() == 0) {
                    // No args: return the level's first room2 (pRoom2First), not the player's current room2.
                    // Reference: D2CLIENT_GetPlayerUnit()->pPath->pRoom1->pRoom2->pLevel->pRoom2First
                    auto player = game::Unit::Player();
                    if (!player) {
                        return;
                    }
                    auto playerRoom = player.GetRoom();
                    if (!playerRoom) {
                        return;
                    }
                    auto level = playerRoom.GetLevel();
                    if (!level) {
                        return;
                    }
                    room = level.GetFirstRoom();
                } else if (args.Length() == 1 && args[0]->IsNumber()) {
                    // getRoom(levelId): get first room of the level, or player's room if 0
                    const auto levelId = convert::To<game::LevelId>(isolate, args[0]);
                    if (levelId == game::LevelId::None) {
                        // Reference: levelId==0 returns player's current room
                        auto player = game::Unit::Player();
                        if (!player) {
                            return;
                        }
                        room = player.GetRoom();
                    } else {
                        auto level = game::Level::Get(levelId);
                        if (!level) {
                            return;
                        }
                        room = level->GetFirstRoom();
                    }
                } else if (args.Length() >= 2) {
                    // getRoom(x, y) or getRoom(levelId, x, y): find room at coordinates
                    const auto pos = coords.value_or(game::Position::Zero);
                    std::optional<game::Level> level;

                    if (isLevelForm) {
                        // getRoom(levelId, x, y)
                        level = game::Level::Get(convert::To<game::LevelId>(isolate, args[0]));
                        if (!level) {
                            return;
                        }
                    } else {
                        // getRoom(x, y): search from player's room
                        auto player = game::Unit::Player();
                        if (!player) {
                            return;
                        }
                        auto playerRoom = player.GetRoom();
                        if (!playerRoom) {
                            return;
                        }
                        auto pRoomLevel = playerRoom.GetLevel();
                        if (!pRoomLevel) {
                            return;
                        }
                        level = pRoomLevel;
                    }

                    // Reference line 530: zero coordinates return undefined
                    if (pos.x == 0 || pos.y == 0)
                        return;

                    if (auto match = level->FindRoomAt(pos)) {
                        room = *match;
                    } else {
                        // Reference lines 561-567: if no room matched coordinates, fall back to level's first room
                        room = level->GetFirstRoom();
                    }
                }
            }

            if (!room) {
                return;
            }

            auto obj = JSRoom::CreateInstance(isolate, context, room);
            if (obj.IsEmpty())
                return;
            args.GetReturnValue().Set(obj);
        });

    /// @description Get a Party (roster) member, the first member, or one matched by name / id / unit.
    /// @signature getParty()
    /// @signature getParty(name: string)
    /// @param name {string} - player name to search for
    /// @signature getParty(unitId: number)
    /// @param unitId {number} - unit id to search for
    /// @signature getParty(unit: Unit)
    /// @param unit {Unit} - a player Unit, matched by its unit id; any other unit gives undefined
    /// @returns {Party|undefined} - the matching Party member, or undefined if not found
    function::Register(
        isolate, global, "getParty", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            // No args: return first party member
            if (args.Length() == 0) {
                auto firstOpt = game::Party::GetFirst();
                if (!firstOpt) {
                    return;
                }
                auto obj = JSParty::CreateInstance(isolate, context, *firstOpt);
                if (obj.IsEmpty())
                    return;
                args.GetReturnValue().Set(obj);
                return;
            }

            // Search by name (string arg) or unit ID (number arg)
            std::optional<game::Party> found;
            if (args[0]->IsString()) {
                std::string name = convert::ToString(isolate, args[0]);
                found = game::Party::FindByName(name);
            } else if (args[0]->IsNumber()) {
                uint32_t unitId = convert::To<uint32_t>(isolate, args[0]);
                found = game::Party::FindById(unitId);
            } else if (args[0]->IsObject()) {
                // If a unit object is passed, match by its unit ID
                auto unitObj = args[0].As<v8::Object>();
                if (JSUnit::IsInstance(isolate, unitObj)) {
                    const auto unitData = JSUnit::Unwrap(isolate, unitObj);
                    // Unit ids are per type, so only a player Unit names a roster entry.
                    if (unitData && unitData->Type() != game::UnitType::Player) {
                        return;
                    }
                    if (unitData && *unitData) {
                        found = game::Party::FindById(unitData->Id());
                    } else {
                        error::ThrowError(isolate, "Unable to get Unit");
                        return;
                    }
                }
            }

            if (!found) {
                return;
            }
            auto obj = JSParty::CreateInstance(isolate, context, *found);
            if (obj.IsEmpty())
                return;
            args.GetReturnValue().Set(obj);
        });

    /// @description Find the first preset unit in a level, optionally filtered by type and class id.
    /// @signature getPresetUnit(areaId: LevelId, type?: UnitType|number, classId?: number)
    /// @param areaId {LevelId} - level/area id
    /// @param type {UnitType|number} - unit type to match; pass -1 or omit to match any type.
    /// @param classId {number} - unit class id to match; pass -1 or omit to match any class.
    /// @returns {PresetUnit|false} - the first matching preset unit, or false if none
    /// @throws {Error} - the level cannot be accessed
    function::Register(
        isolate, global, "getPresetUnit", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            if (args.Length() < 1) {
                args.GetReturnValue().SetFalse();
                return;
            }

            const auto areaId = convert::To<game::LevelId>(isolate, args[0]);
            std::optional<game::UnitType> nType;
            std::optional<uint32_t> nClassId;
            if (args.Length() > 1 && args[1]->IsUint32()) {
                nType = convert::To<game::UnitType>(isolate, args[1]);
            }
            if (args.Length() > 2 && args[2]->IsUint32()) {
                nClassId = convert::To<uint32_t>(isolate, args[2]);
            }

            bool isLevelLoaded = false;
            std::optional<game::PresetUnitInfo> match;
            {
                game::GameReadLock lock;
                if (auto level = game::Level::Get(areaId)) {
                    isLevelLoaded = true;
                    match = level->FindFirstPresetUnit(nType, nClassId);
                }
            }
            if (!isLevelLoaded) {
                error::ThrowError(isolate, "getPresetUnit failed, couldn't access the level!");
                return;
            }
            if (!match) {
                args.GetReturnValue().SetFalse();
                return;
            }

            auto obj = JSPresetUnit::CreateInstance(isolate, context, *match);
            if (obj.IsEmpty()) {
                error::ThrowError(isolate, "Failed to create PresetUnit object");
                return;
            }
            args.GetReturnValue().Set(obj);
        });

    /// @description Get all preset units in a level as an array, optionally filtered by type and class id.
    /// @signature getPresetUnits(areaId: LevelId, type?: UnitType|number, classId?: number)
    /// @param areaId {LevelId} - level/area id
    /// @param type {UnitType|number} - unit type to match; pass -1 or omit to match any type.
    /// @param classId {number} - unit class id to match; pass -1 or omit to match any class.
    /// @returns {Array<PresetUnit>|false} - array of matching preset units (possibly empty), or false if no args
    /// @throws {Error} - the level cannot be accessed
    function::Register(
        isolate, global, "getPresetUnits", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            if (args.Length() < 1) {
                args.GetReturnValue().SetFalse();
                return;
            }

            const auto areaId = convert::To<game::LevelId>(isolate, args[0]);
            std::optional<game::UnitType> nType;
            std::optional<uint32_t> nClassId;
            if (args.Length() > 1 && args[1]->IsUint32()) {
                nType = convert::To<game::UnitType>(isolate, args[1]);
            }
            if (args.Length() > 2 && args[2]->IsUint32()) {
                nClassId = convert::To<uint32_t>(isolate, args[2]);
            }

            bool isLevelLoaded = false;
            std::vector<game::PresetUnitInfo> allPresets;
            {
                game::GameReadLock lock;
                if (auto level = game::Level::Get(areaId)) {
                    isLevelLoaded = true;
                    allPresets = level->GetPresetUnits(nType, nClassId);
                }
            }
            if (!isLevelLoaded) {
                error::ThrowError(isolate, "getPresetUnits failed, couldn't access the level!");
                return;
            }

            auto array = v8::Array::New(isolate, static_cast<int32_t>(allPresets.size()));
            for (size_t i = 0; i < allPresets.size(); ++i) {
                auto obj = JSPresetUnit::CreateInstance(isolate, context, allPresets[i]);
                if (obj.IsEmpty()) {
                    error::ThrowError(isolate, "Failed to build preset unit object");
                    return;
                }
                array->Set(context, i, obj).Check();
            }

            args.GetReturnValue().Set(array);
        });

    /// @description Get an Area object for a level, defaulting to the player's current area.
    /// @signature getArea(areaId?: LevelId)
    /// @param areaId {LevelId} - area/level id (non-negative); omitted uses the player's current area
    /// @returns {Area|false|undefined} - the Area object, false if the level is not loaded, undefined if no player
    /// @throws {Error} - the game is not ready
    /// @throws {Error} - areaId is negative
    function::Register(
        isolate, global, "getArea", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::ThrowError(isolate, "Game not ready");
                return;
            }

            auto areaId = game::LevelId::None;
            if (args.Length() >= 1) {
                if (!args[0]->IsNumber()) {
                    error::ThrowError(isolate, "Invalid parameter passed to getArea!");
                    return;
                }
                int32_t signedId = convert::To<int32_t>(isolate, args[0]);
                if (signedId < 0) {
                    error::ThrowError(isolate, "Invalid parameter passed to getArea!");
                    return;
                }
                areaId = static_cast<game::LevelId>(signedId);
            } else {
                // Default: use player's current area
                game::GameReadLock lock;
                auto player = game::Unit::Player();
                if (!player) {
                    return;
                }
                areaId = player.Area();
            }

            auto level = game::Level::Get(areaId);
            if (!level) {
                args.GetReturnValue().SetFalse();
                return;
            }

            auto obj = JSArea::CreateInstance(isolate, context, game::Level(areaId));
            if (obj.IsEmpty())
                return;
            args.GetReturnValue().Set(obj);
        });

    /// @description Read game data (.txt) table cells. With a column, returns that one cell; without a column,
    /// returns an object mapping every column name to its value for the row. Tables, by index (the name or the index
    /// selects one): 0 items, 1 monstats, 2 skilldesc, 3 skills, 4 objects, 5 missiles, 6 monstats2, 7 itemstatcost,
    /// 8 levels, 9 leveldefs, 10 lvlmaze, 11 lvlsub, 12 lvlwarp, 13 lvlprest, 14 lvltypes, 15 charstats, 16 setitems,
    /// 17 uniqueitems, 18 sets, 19 itemtypes, 20 runes, 21 cubemain, 22 gems, 23 experience, 24 pettable,
    /// 25 superuniques, 26 monlvl, 27 affixes, 28 properties, 29 npc; "belts" is read by name only. In monlvl the row
    /// is the monster level and the columns are MonLvl.txt's 30 value columns, for example "L-DM(H)".
    /// @signature getBaseStat(table: string|number, row: number, column: string|number)
    /// @signature getBaseStat(table: string|number, row: number)
    /// @param table {string|number} - table name, or index into the known table-name list
    /// @param row {number} - row index in the table's load order, not a value of any id column
    /// @param column {string|number} - column name, or index into the resolved table's columns; omit for the whole row
    /// @returns {number|string|object|undefined} - the cell value; a {column: value} object when column is omitted;
    /// undefined if unresolved, the row is out of range, or the cell is empty
    function::Register(
        isolate, global, "getBaseStat", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            if (args.Length() < 2) {
                return;
            }
            auto table = ResolveTableArg(isolate, args[0]);
            if (!table) {
                return;
            }
            uint32_t row = convert::To<uint32_t>(isolate, args[1]);
            // No column arg (or explicit undefined) -> whole-row object.
            if (args.Length() < 3 || args[2]->IsUndefined()) {
                args.GetReturnValue().Set(BuildTxtRow(isolate, isolate->GetCurrentContext(), *table, row));
                return;
            }
            args.GetReturnValue().Set(ResolveTxtCell(isolate, *table, row, args[2]));
        });

    /// @description Lists the tabs of your stash as StashTab objects, personal tabs first, then shared. Vanilla LoD
    /// has a single personal tab; a paged stash reports every page, including empty trailing ones. `getItems()` /
    /// `getItem()` only ever see the tab that is shown; the other tabs are reached through `StashTab.items`.
    /// @signature getStashTabs()
    /// @returns {StashTab[]} - one entry per tab; empty when not in a game
    function::Register(
        isolate, global, "getStashTabs", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();
            const auto tabs = game::GetStashTabs();
            auto arr = v8::Array::New(isolate, static_cast<int32_t>(tabs.size()));
            uint32_t i = 0;
            for (const auto& tab : tabs) {
                auto obj = JSStashTab::CreateInstance(isolate, context, tab);
                if (obj.IsEmpty()) {
                    error::ThrowError(isolate, "Failed to build stash tab array");
                    return;
                }
                arr->Set(context, i++, obj).Check();
            }
            args.GetReturnValue().Set(arr);
        });

    /// @description Find the first UI control matching optional position/size filters; menu state only.
    /// @signature getControl(type?: ControlType, x?: number, y?: number, xsize?: number, ysize?: number)
    /// @param type {ControlType} - control type filter
    /// @param x {number} - x position filter
    /// @param y {number} - y position filter
    /// @param xsize {number} - width filter
    /// @param ysize {number} - height filter
    /// @returns {Control|undefined} - the matching control, or undefined if not in menu state / no match
    function::Register(
        isolate, global, "getControl", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            // Reference JSControl.cpp line 295: controls only exist in menu state
            if (game::GetGameState() != game::GameState::Menu) {
                return;
            }

            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            std::optional<game::ControlType> type;
            std::optional<uint32_t> x;
            std::optional<uint32_t> y;
            std::optional<uint32_t> xsize;
            std::optional<uint32_t> ysize;

            if (args.Length() > 0 && args[0]->IsUint32()) {
                type = convert::To<game::ControlType>(isolate, args[0]);
            }
            if (args.Length() > 1 && args[1]->IsUint32()) {
                x = convert::To<uint32_t>(isolate, args[1]);
            }
            if (args.Length() > 2 && args[2]->IsUint32()) {
                y = convert::To<uint32_t>(isolate, args[2]);
            }
            if (args.Length() > 3 && args[3]->IsUint32()) {
                xsize = convert::To<uint32_t>(isolate, args[3]);
            }
            if (args.Length() > 4 && args[4]->IsUint32()) {
                ysize = convert::To<uint32_t>(isolate, args[4]);
            }

            auto ctrl = game::Control::Find(type, x, y, xsize, ysize);
            if (!ctrl) {
                return;
            }

            auto obj = JSControl::CreateInstance(isolate, context, *ctrl);
            if (obj.IsEmpty())
                return;
            args.GetReturnValue().Set(obj);
        });

    /// @description Get all current UI controls as an array; menu state only.
    /// @signature getControls()
    /// @returns {Array<Control>|undefined} - all controls (possibly empty), or undefined if not in menu state
    function::Register(
        isolate, global, "getControls", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            // Reference JSControl.cpp line 328: controls only exist in menu state
            if (game::GetGameState() != game::GameState::Menu) {
                return;
            }

            auto* isolate = args.GetIsolate();

            // One read lock for the whole walk: collapses the per-control
            // accessor locks to free recursive re-entries and pins a
            // consistent control-list snapshot for its duration.
            std::vector<game::Control> controls;
            {
                game::GameReadLock lock;
                if (auto firstCtrl = game::Control::GetFirst()) {
                    for (auto ctrl = *firstCtrl; ctrl; ctrl = ctrl.GetNext()) {
                        controls.push_back(ctrl);
                    }
                }
            }

            auto array = v8::Array::New(isolate);
            auto context = isolate->GetCurrentContext();
            uint32_t idx = 0;
            for (const auto& ctrl : controls) {
                auto obj = JSControl::CreateInstance(isolate, context, ctrl);
                if (obj.IsEmpty())
                    continue;
                array->Set(context, idx++, obj).Check();
            }

            args.GetReturnValue().Set(array);
        });

    /// @description Test a PvP/relationship flag between two players in the roster; they do not need to be in view.
    /// @signature getPlayerFlag(unitId1: number, unitId2: number, flag: RosterFlag)
    /// @param unitId1 {number} - first player's unit id
    /// @param unitId2 {number} - second player's unit id
    /// @param flag {RosterFlag} - relationship flag mask to test
    /// @returns {boolean} - flag test result; false on bad args
    function::Register(
        isolate, global, "getPlayerFlag", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            args.GetReturnValue().SetFalse();

            if (args.Length() != 3 || !args[0]->IsNumber() || !args[1]->IsNumber() || !args[2]->IsNumber()) {
                return;
            }

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            uint32_t unitId1 = convert::To<uint32_t>(isolate, args[0]);
            uint32_t unitId2 = convert::To<uint32_t>(isolate, args[1]);
            const auto flag = convert::To<game::RosterFlag>(isolate, args[2]);

            // Roster ids, not loaded units: a party member out of view still has a roster entry.
            args.GetReturnValue().Set(game::TestPvpFlag(unitId1, unitId2, flag));
        });

    /// @description Get the NPC the player is currently interacting with.
    /// @signature getInteractedNPC()
    /// @returns {Unit|false} - the interacting NPC, or false if none
    function::Register(
        isolate, global, "getInteractedNPC", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            auto npc = game::Unit::InteractingNPC();
            if (!npc) {
                args.GetReturnValue().SetFalse();
                return;
            }

            args.GetReturnValue().Set(JSUnit::CreateInstance(isolate, context, *npc));
        });

    /// @description Check whether NPC dialog text is currently scrolling/displaying.
    /// @signature getIsTalkingNPC()
    /// @returns {boolean} - true if dialog text is scrolling
    function::Register(
        isolate, global, "getIsTalkingNPC", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            // Check if NPC dialog text is currently scrolling (not just interacting)
            args.GetReturnValue().Set(game::IsScrollingText());
        });

    /// @description Get the current NPC dialog menu lines; each line's handler() clicks it (matched by text).
    /// @signature getDialogLines()
    /// @returns {Array<{text:string,selectable:boolean,handler:function}>|undefined} - dialog lines, or undefined if
    /// none
    /// @throws {Error} - a line's handler() is invoked but that dialog line is no longer clickable
    function::Register(
        isolate, global, "getDialogLines", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            auto lines = game::GetDialogLines();
            if (lines.empty()) {
                return;
            }

            // Reference: each line has .text, .selectable, and .handler (a callable function)
            auto array = v8::Array::New(isolate, static_cast<int32_t>(lines.size()));
            for (size_t i = 0; i < lines.size(); ++i) {
                v8::HandleScope innerScope(isolate);
                // Each line gets its own handler that captures the line index via the data parameter
                auto handlerTpl = v8::FunctionTemplate::New(
                    isolate,
                    +[](const v8::FunctionCallbackInfo<v8::Value>& handlerArgs) {
                        // The line text was baked into the FunctionTemplate's Data slot
                        // when the closure was constructed (see Data arg below). Matching
                        // by text rather than index makes the call robust to dialog
                        // churn - a different dialog opened in the meantime won't accept
                        // the click unless it has a line with the same text.
                        auto* iso = handlerArgs.GetIsolate();
                        const std::string text = convert::ToString(iso, handlerArgs.DataV2().As<v8::Value>());
                        try {
                            if (!game::SelectDialogLineByText(text)) {
                                // Reference parallel: my_clickDialog at JSGame.cpp:223.
                                error::ThrowError(iso, "That dialog is not currently clickable.");
                            }
                        } catch (const game::GameThread::Cancelled&) {
                            iso->TerminateExecution();
                        }
                    },
                    convert::ToJS(isolate, lines[i].text));
                auto handlerFunc = handlerTpl->GetFunction(context).ToLocalChecked();

                auto obj = v8::Object::New(isolate);
                obj->Set(context, convert::ToJS(isolate, "text"), convert::ToJS(isolate, lines[i].text)).Check();
                obj->Set(context, convert::ToJS(isolate, "selectable"), convert::ToJS(isolate, lines[i].isSelectable))
                    .Check();
                obj->Set(context, convert::ToJS(isolate, "handler"), handlerFunc).Check();
                array->Set(context, i, obj).Check();
            }

            args.GetReturnValue().Set(array);
        });

    /// @description Simulate a map click at a unit's location or at world coordinates.
    /// @signature clickMap(clickType: number, shift: number|boolean, unit: Unit)
    /// @param clickType {number} - click type: 0 / 1 / 2 = left button down / held / up, 3 / 4 / 5 = right button
    /// down / held / up
    /// @param shift {number|boolean} - whether shift is held (coerced to bool)
    /// @param unit {Unit} - target Unit
    /// @signature clickMap(clickType: number, shift: number|boolean, x: number, y: number)
    /// @param x {number} - target x coordinate
    /// @param y {number} - target y coordinate
    /// @returns {boolean} - true if the click dispatched, false on bad args / invalid target
    function::Register(
        isolate, global, "clickMap", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            // Reference signature: clickMap(clickType, shift, x, y)
            //                    or clickMap(clickType, shift, unitObj)
            if (args.Length() < 3) {
                args.GetReturnValue().SetFalse();
                return;
            }

            uint32_t clickType = convert::To<uint32_t>(isolate, args[0]);
            bool shift = false;
            if (args[1]->IsNumber() || args[1]->IsBoolean()) {
                shift = convert::To<bool>(isolate, args[1]);
            }

            // Unit object overload: clickMap(clickType, shift, unitObj)
            if (args.Length() == 3 && args[2]->IsObject()) {
                auto unitObj = args[2].As<v8::Object>();
                if (JSUnit::IsInstance(isolate, unitObj)) {
                    // ClickMapAt waits on the game thread, so it runs on a copy after the lock is dropped.
                    game::Unit unit;
                    {
                        const auto unitData = JSUnit::Unwrap(isolate, unitObj);
                        if (!unitData || !*unitData) {
                            args.GetReturnValue().SetFalse();
                            return;
                        }
                        unit = *unitData;
                    }
                    // Pass the unit to the unit-overload of ClickMapAt
                    args.GetReturnValue().Set(d2bs::game::ClickMapAt(clickType, shift, unit));
                    return;
                }
                args.GetReturnValue().SetFalse();
                return;
            }

            // Coordinate overload: clickMap(clickType, shift, x, y)
            if (args.Length() >= 4 && args[2]->IsNumber() && args[3]->IsNumber()) {
                auto pos = extract::Point(args, 2).value_or(game::Point::Zero);
                args.GetReturnValue().Set(d2bs::game::ClickMapAt(clickType, shift, pos));
                return;
            }

            args.GetReturnValue().SetFalse();
        });

    /// @description Equip an item, click a body slot, click an item by handle, or click a container grid slot.
    /// @signature clickItem(item: Unit)
    /// @param item {Unit} - item Unit; equipped into the player body slot its data points to
    /// @signature clickItem(clickType: number, bodyLoc: BodyLocation)
    /// @param clickType {number} - 0 = player body slot, 4 = merc body slot; any other value is a no-op that returns
    /// true
    /// @param bodyLoc {BodyLocation} - body location id
    /// @signature clickItem(clickType: number, item: Unit)
    /// @signature clickItem(button: ClickButton, x: number, y: number, location: ItemLocation)
    /// @param button {ClickButton} - click button id
    /// @param x {number} - container grid x
    /// @param y {number} - container grid y
    /// @param location {ItemLocation} - item container/location id
    /// @returns {boolean|null} - true/null/false per shape (false while a trade is open); throws "Object is not an
    /// item!" for item-by-handle on a non-item
    /// @throws {Error} - item-by-handle shape is used on a unit that is not an item
    function::Register(
        isolate, global, "clickItem", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            // clickItem overloads (from ref JSGame.cpp:357-661):
            //   (item:unit)                 -- click the player body slot that the item's
            //                                  pItemData->BodyLocation points to
            //   (0, bodyLoc:int)            -- click player body slot directly
            //   (4, bodyLoc:int)            -- click merc body slot (bodyLoc in {1,3,4})
            //   (clickType:int, unit)       -- click an item by handle (inv/stash/cube/belt/
            //                                  cursor/merc-owned dispatch)
            //   (button, x, y, location)    -- grid-coord click in a container
            //
            // Per-shape rval table (matches ref for non-transaction paths; if a transaction
            // is open, the abstraction returns TransactionInProgress and we emit null/true
            // following the shape's normal mapping instead of ref's false -- we don't try
            // to achieve exact transaction-state parity for invalid argshapes):
            //                         Dispatched  Transaction  Invalid  NotAnItem
            //   PlayerBodySlotByItem       null       see note    null      null
            //   PlayerBodySlot             null       see note    null      n/a
            //   MercBodySlot               true       null         null      n/a
            //   ItemByHandle               true       null         null      throw
            //   ContainerGrid              true       null         null      n/a
            //   Unrecognized               n/a        n/a          n/a       n/a  (always true)

            enum class Shape : uint8_t {
                PlayerBodySlotByItem,  // (item)                       ref case A
                PlayerBodySlot,        // (0, bodyLoc)                 ref case B, clickType==0
                MercBodySlot,          // (4, bodyLoc)                 ref case B, clickType==4
                ItemByHandle,          // (clickType, unit)            ref case C
                ContainerGrid,         // (button, x, y, location)     ref case D
                Unrecognized,
            };

            Shape shape = Shape::Unrecognized;
            if (args.Length() == 1 && args[0]->IsObject()) {
                shape = Shape::PlayerBodySlotByItem;
            } else if (args.Length() == 2 && args[0]->IsNumber() && args[1]->IsNumber()) {
                // Ref only acts on clickType 0 (player body) and 4 (merc body). Other
                // values (1, 2, 3, 5+) fall through to ref's generic rval=true path --
                // route them to Unrecognized so we don't dispatch a spurious body click.
                uint32_t clickType = convert::To<uint32_t>(isolate, args[0]);
                if (clickType == 0) {
                    shape = Shape::PlayerBodySlot;
                } else if (clickType == 4) {
                    shape = Shape::MercBodySlot;
                }
            } else if (args.Length() == 2 && args[0]->IsNumber() && args[1]->IsObject()) {
                shape = Shape::ItemByHandle;
            } else if (args.Length() == 4 && args[0]->IsNumber() && args[1]->IsNumber() && args[2]->IsNumber() &&
                       args[3]->IsNumber()) {
                shape = Shape::ContainerGrid;
            }

            using game::ClickResult;

            if (shape == Shape::Unrecognized) {
                // Ref falls through to rval=true at line 658 for unrecognized shapes.
                args.GetReturnValue().Set(true);
                return;
            }

            // Shape-specific dispatch. Invalid wrappers short-circuit with the shape's
            // natural failure rval (null or throw), skipping the abstraction entirely.
            ClickResult result = ClickResult::InvalidTarget;

            switch (shape) {
                case Shape::PlayerBodySlotByItem: {
                    auto obj = args[0].As<v8::Object>();
                    if (!JSUnit::IsInstance(isolate, obj)) {
                        args.GetReturnValue().SetNull();  // ref case A returns null here.
                        return;
                    }
                    // EquipItem waits on the game thread, so it runs on a copy after the lock is dropped.
                    game::Unit item;
                    {
                        const auto data = JSUnit::Unwrap(isolate, obj);
                        if (!data || !*data) {
                            args.GetReturnValue().SetNull();  // ref case A returns null here too.
                            return;
                        }
                        item = *data;
                    }
                    result = item.EquipItem();
                    break;
                }
                case Shape::PlayerBodySlot: {
                    auto slot = convert::To<game::BodyLocation>(isolate, args[1]);
                    result = d2bs::game::ClickBodyLocation(slot, game::InventoryOwner::Player);
                    break;
                }
                case Shape::MercBodySlot: {
                    auto slot = convert::To<game::BodyLocation>(isolate, args[1]);
                    result = d2bs::game::ClickBodyLocation(slot, game::InventoryOwner::Mercenary);
                    break;
                }
                case Shape::ItemByHandle: {
                    auto obj = args[1].As<v8::Object>();
                    if (!JSUnit::IsInstance(isolate, obj)) {
                        // Ref case C line 458-461: private-type fail returns null (no throw).
                        args.GetReturnValue().SetNull();
                        return;
                    }
                    // ClickItem waits on the game thread, so it runs on a copy after the lock is dropped.
                    game::Unit item;
                    {
                        const auto data = JSUnit::Unwrap(isolate, obj);
                        if (!data || !*data) {
                            // Ref case C line 467-470: findUnit-fail / dwType-mismatch throws.
                            error::ThrowError(isolate, "Object is not an item!");
                            return;
                        }
                        item = *data;
                    }
                    auto button = convert::To<game::ClickButton>(isolate, args[0]);
                    result = d2bs::game::ClickItem(button, item);
                    break;
                }
                case Shape::ContainerGrid: {
                    auto button = convert::To<game::ClickButton>(isolate, args[0]);
                    auto gridPos = extract::Position(args, 1).value_or(game::Position::Zero);
                    auto location = convert::To<game::ItemLocation>(isolate, args[3]);
                    result = d2bs::game::ClickContainerSlot(button, gridPos, location);
                    break;
                }
                case Shape::Unrecognized:
                    break;  // handled by the early return above.
            }

            // Transaction dialog blocks all shapes with false (matches ref for the cases
            // we reach this point -- valid argshapes + valid wrapper).
            if (result == ClickResult::TransactionInProgress) {
                args.GetReturnValue().SetFalse();
                return;
            }

            // Per-shape rval mapping.
            switch (shape) {
                case Shape::PlayerBodySlotByItem:
                case Shape::PlayerBodySlot:
                    // Ref never upgrades initial null to true in these shapes.
                    // NotAnItem from the abstraction (non-item unit in shape A) also maps
                    // to null -- ref case A has undefined behavior for non-items; null is
                    // the safe observable match.
                    args.GetReturnValue().SetNull();
                    break;
                case Shape::MercBodySlot:
                case Shape::ContainerGrid:
                    if (result == ClickResult::Dispatched) {
                        args.GetReturnValue().Set(true);
                    } else {
                        args.GetReturnValue().SetNull();
                    }
                    break;
                case Shape::ItemByHandle:
                    // ref case C line 469: THROW_ERROR for non-items.
                    if (result == ClickResult::NotAnItem) {
                        error::ThrowError(isolate, "Object is not an item!");
                        return;
                    }
                    if (result == ClickResult::Dispatched) {
                        args.GetReturnValue().Set(true);
                    } else {
                        args.GetReturnValue().SetNull();
                    }
                    break;
                case Shape::Unrecognized:
                    break;  // handled by the early return above.
            }
        });

    /// @description Perform a party action (invite/leave/loot/hostile) on a party member.
    /// @signature clickParty(party: Party, mode: PartyMode)
    /// @param party {Party} - the target party member object; for Leave, any player still in the game (the action
    /// leaves your own party)
    /// @param mode {PartyMode} - party action mode
    /// @returns {boolean} - true if the action dispatched, false on bad args or no-op conditions
    function::Register(
        isolate, global, "clickParty", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            if (args.Length() < 2) {
                args.GetReturnValue().SetFalse();
                return;
            }

            if (!args[0]->IsObject() || !args[1]->IsNumber()) {
                args.GetReturnValue().SetFalse();
                return;
            }

            auto partyObj = args[0].As<v8::Object>();
            if (!JSParty::IsInstance(isolate, partyObj)) {
                args.GetReturnValue().SetFalse();
                return;
            }
            auto mode = convert::To<game::PartyMode>(isolate, args[1]);

            // ClickPartyMember and LeaveParty can wait on the game thread, so they run on a copy after the lock is
            // dropped.
            game::Party party;
            {
                const auto partyData = JSParty::Unwrap(isolate, partyObj);
                if (!partyData || !*partyData) {
                    args.GetReturnValue().SetFalse();
                    return;
                }

                // Mode range check (reference supports modes 0-5)
                if (mode > game::PartyMode::HostileAlt) {
                    args.GetReturnValue().SetFalse();
                    return;
                }

                auto player = game::Unit::Player();

                // Reference JSGame.cpp:1104 - AllowLoot is a no-op in non-hardcore games.
                if (mode == game::PartyMode::AllowLoot && !HasFlag(game::GetCharFlags(), game::CharFlag::Hardcore)) {
                    args.GetReturnValue().SetFalse();
                    return;
                }

                // Resolve the player's roster entry once for the party-id checks below.
                // Reference reads `mypUnit->wPartyId`; we obtain it via the same roster walk.
                std::optional<uint16_t> playerPartyId;
                if (player) {
                    if (auto playerRoster = game::Party::FindById(player.Id())) {
                        playerPartyId = playerRoster->PartyId();
                    }
                }
                // Reference JSGame.cpp:1108 - Invite no-ops if both are already in the same party.
                if (mode == game::PartyMode::Invite && partyData->PartyId() != game::NO_PARTY_ID && playerPartyId &&
                    *playerPartyId == partyData->PartyId()) {
                    args.GetReturnValue().SetFalse();
                    return;
                }

                // The game acts on the target's party state, not the mode, and halts on this one.
                if (mode == game::PartyMode::Invite && partyData->PartyState() == game::PartyState::InParty) {
                    args.GetReturnValue().SetFalse();
                    return;
                }

                // Leaving depends on the player's own party, whichever player still in the game was passed.
                if (mode == game::PartyMode::Leave && (!playerPartyId || *playerPartyId == game::NO_PARTY_ID)) {
                    args.GetReturnValue().SetFalse();
                    return;
                }

                // Reference JSGame.cpp:1124 refuses a self-click only after the Leave branch, so
                // clickParty(<own roster entry>, Leave) leaves the party.
                if (mode != game::PartyMode::Leave && player && partyData->Id() == player.Id()) {
                    args.GetReturnValue().SetFalse();
                    return;
                }
                party = *partyData;
            }

            if (mode == game::PartyMode::Leave) {
                game::LeaveParty();
            } else {
                d2bs::game::ClickPartyMember(party, mode);
            }
            args.GetReturnValue().Set(true);
        });

    /// @description Send one or more chat messages, one per argument.
    /// @signature say(...messages: any)
    /// @param messages {any} - zero or more values; each is stringified and sent as a chat line (null/undefined values
    /// skipped)
    /// @returns {boolean} - always true
    function::Register(
        isolate, global, "say", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            // Reference: no early return for zero args - loop simply doesn't execute, returns true
            for (int32_t i = 0; i < args.Length(); ++i) {
                if (args[i]->IsNullOrUndefined())
                    continue;
                std::string text = convert::ToString(isolate, args[i]);
                game::Say(text);
            }
            args.GetReturnValue().Set(true);
        });

    /// @description Prints a message to the in-game message area (the scrolling text in the top-left of the screen),
    /// optionally colored.
    /// @signature printGameString(text: string, color?: number)
    /// @param text {string} - the text to display (coerced to a string)
    /// @param color {number} - optional D2 message color code (default 0)
    /// @returns {boolean} - true if a message was printed; false if no text argument was provided
    function::Register(
        isolate, global, "printGameString", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1 || args[0]->IsNullOrUndefined()) {
                args.GetReturnValue().Set(false);
                return;
            }
            std::string text = convert::ToString(isolate, args[0]);
            int32_t color = args.Length() > 1 ? convert::To<int32_t>(isolate, args[1]) : 0;
            game::PrintGameString(text, color);
            args.GetReturnValue().Set(true);
        });

    /// @description Play an in-game sound by id.
    /// @signature playSound(soundId: number)
    /// @param soundId {number} - game sound id
    /// @returns {boolean} - true if played, false if missing/non-numeric arg
    function::Register(
        isolate, global, "playSound", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1 || !args[0]->IsNumber()) {
                args.GetReturnValue().SetFalse();
                return;
            }

            uint32_t soundId = convert::To<uint32_t>(isolate, args[0]);
            game::PlayGameSound(soundId);
            args.GetReturnValue().Set(true);
        });

    /// @description Exit the current game back to the menu (does not terminate the process).
    /// @signature quit()
    /// @returns {boolean} - always false
    function::Register(
        isolate, global, "quit", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            // Reference line 1022: JS_SET_RVAL(cx, vp, JSVAL_FALSE)
            if (game::IsInGame()) {
                game::ExitGame();
            }
            args.GetReturnValue().SetFalse();
        });

    /// @description Exit the current game and then terminate the entire process immediately.
    /// @signature quitGame()
    /// @returns {boolean} - false (unreachable; process terminates first)
    function::Register(
        isolate, global, "quitGame", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            // Reference line 1010: JS_SET_RVAL(cx, vp, JSVAL_FALSE)
            if (game::IsInGame()) {
                game::ExitGame();
            }
            TerminateProcess(GetCurrentProcess(), 0);
            args.GetReturnValue().SetFalse();
        });

    /// @description Trigger the Horadric Cube transmute action.
    /// @signature transmute()
    /// @returns {null} - null
    function::Register(
        isolate, global, "transmute", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            game::Transmute();
            args.GetReturnValue().SetNull();
        });

    /// @description Swap the weapon switch, or query the current switch state.
    /// @signature weaponSwitch(query?: number)
    /// @param query {number} - 0/omitted performs the swap, non-zero returns the current switch state
    /// @returns {boolean|number} - true if swapped (false in classic D2), or the current switch state when querying
    function::Register(
        isolate, global, "weaponSwitch", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            int32_t nParameter = 0;
            if (args.Length() > 0) {
                nParameter = convert::To<int32_t>(isolate, args[0]);
            }

            if (nParameter != 0) {
                // Return current weapon switch state
                args.GetReturnValue().Set(game::GetWeaponSwitch());
            } else {
                // Reference JSGame.cpp:1243 - classic D2 has no weapon switch.
                if (!HasFlag(game::GetCharFlags(), game::CharFlag::Expansion)) {
                    args.GetReturnValue().SetFalse();
                    return;
                }
                game::SwapWeapon();
                args.GetReturnValue().Set(true);
            }
        });

    /// @description Spend unallocated stat points on an attribute.
    /// @signature useStatPoint(stat: Stat, count?: number)
    /// @param stat {Stat} - stat/attribute id
    /// @param count {number} - number of points to spend (default 1)
    /// @returns {undefined} - no return value
    function::Register(
        isolate, global, "useStatPoint", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            if (args.Length() < 1) {
                error::ThrowTypeError(isolate, "useStatPoint requires at least 1 argument");
                return;
            }

            const auto stat = convert::To<game::Stat>(isolate, args[0]);
            uint16_t count = 1;
            if (args.Length() > 1) {
                count = convert::To<uint16_t>(isolate, args[1]);
            }
            game::UseStatPoint(stat, count);
        });

    /// @description Spend unallocated skill points on a skill.
    /// @signature useSkillPoint(skill: Skill|number, count?: number)
    /// @param skill {Skill|number} - skill id
    /// @param count {number} - number of points to spend (default 1)
    /// @returns {undefined} - no return value
    function::Register(
        isolate, global, "useSkillPoint", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            if (args.Length() < 1) {
                error::ThrowTypeError(isolate, "useSkillPoint requires at least 1 argument");
                return;
            }

            const auto skill = convert::To<game::Skill>(isolate, args[0]);
            uint16_t count = 1;
            if (args.Length() > 1) {
                count = convert::To<uint16_t>(isolate, args[1]);
            }
            game::UseSkillPoint(skill, count);
        });

    /// @description Capture a screenshot of the game.
    /// @signature takeScreenshot()
    /// @returns {undefined} - no return value
    function::Register(
        isolate, global, "takeScreenshot",
        +[](const v8::FunctionCallbackInfo<v8::Value>& args) { game::TakeScreenshot(); });

    /// @description Copy a string to the Windows clipboard as Unicode text (CF_UNICODETEXT; Windows synthesizes
    /// CF_TEXT for ANSI readers), so non-ASCII text survives.
    /// @signature copy(text: string)
    /// @param text {string} - text to place on the clipboard
    /// @returns {boolean} - true when the clipboard took the text; false when it could not be opened or set
    /// @throws {TypeError} - text is missing ("copy requires 1 argument") or not a string ("copy requires a string
    /// argument")
    function::Register(
        isolate, global, "copy", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1) {
                error::ThrowTypeError(isolate, "copy requires 1 argument");
                return;
            }
            if (!args[0]->IsString()) {
                error::ThrowTypeError(isolate, "copy requires a string argument");
                return;
            }
            args.GetReturnValue().SetFalse();

            const auto string = args[0].As<v8::String>();
            const auto length = static_cast<uint32_t>(string->Length());
            HGLOBAL hText = GlobalAlloc(GMEM_MOVEABLE, (static_cast<size_t>(length) + 1) * sizeof(wchar_t));
            if (hText == nullptr) {
                return;
            }
            auto* pText = static_cast<uint16_t*>(GlobalLock(hText));
            if (pText == nullptr) {
                GlobalFree(hText);
                return;
            }
            string->Write(isolate, 0, length, pText, v8::String::WriteFlags::kNullTerminate);
            GlobalUnlock(hText);

            // An owner window is required: EmptyClipboard after OpenClipboard(nullptr) leaves no owner and
            // SetClipboardData fails.
            if (OpenClipboard(static_cast<HWND>(game::GetHwnd())) == 0) {
                GlobalFree(hText);
                return;
            }
            EmptyClipboard();
            const bool isSet = SetClipboardData(CF_UNICODETEXT, hText) != nullptr;
            CloseClipboard();
            // The system owns the handle only once SetClipboardData succeeds.
            if (!isSet) {
                GlobalFree(hText);
            }
            args.GetReturnValue().Set(isSet);
        });

    /// @description Read Unicode text from the Windows clipboard (CF_UNICODETEXT).
    /// @signature paste()
    /// @returns {string} - clipboard text; an empty string when the clipboard holds no text or cannot be opened
    function::Register(
        isolate, global, "paste", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            args.GetReturnValue().SetEmptyString();

            if (OpenClipboard(nullptr) == 0) {
                return;
            }
            // The handle is valid only while the clipboard is open, so the string is built before CloseClipboard.
            HANDLE hData = GetClipboardData(CF_UNICODETEXT);
            const auto* pText = hData != nullptr ? static_cast<const wchar_t*>(GlobalLock(hData)) : nullptr;
            if (pText != nullptr) {
                // Bounded by the handle size: another process's clipboard text need not be terminated.
                const std::wstring text(pText, wcsnlen(pText, GlobalSize(hData) / sizeof(wchar_t)));
                GlobalUnlock(hData);
                v8::Local<v8::String> result;
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) - wchar_t and uint16_t are UTF-16 here
                if (v8::String::NewFromTwoByte(isolate, reinterpret_cast<const uint16_t*>(text.data()),
                                               v8::NewStringType::kNormal, static_cast<int32_t>(text.size()))
                        .ToLocal(&result)) {
                    args.GetReturnValue().Set(result);
                }
            }
            CloseClipboard();
        });

    /// @description Send an inter-process WM_COPYDATA message to another window/game instance.
    /// @signature sendCopyData(windowClass: string|null, hwndOrName: number|string, mode: number, data: string)
    /// @param windowClass {string|null} - target window class name, or null/undefined for none
    /// @param hwndOrName {number|string} - target window handle (number) or window name (string)
    /// @param mode {number} - IPC mode id
    /// @param data {string} - data payload (empty unless a string is passed)
    /// @returns {boolean} - true if the IPC send succeeded, false otherwise
    function::Register(
        isolate, global, "sendCopyData", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 4) {
                args.GetReturnValue().SetFalse();
                return;
            }

            // arg0: window class name (string or null)
            std::string windowClassName;
            if (!args[0]->IsNullOrUndefined() && args[0]->IsString()) {
                windowClassName = convert::ToString(isolate, args[0]);
            }

            // arg1: HWND (number) or window name (string)
            uintptr_t hwnd = 0;
            std::string windowName;
            if (args[1]->IsNumber()) {
                // Handles are pointer-sized: read as double to avoid truncation on x64.
                hwnd = convert::To<uintptr_t>(isolate, args[1]);
            } else if (args[1]->IsString()) {
                windowName = convert::ToString(isolate, args[1]);
            }

            // arg2: mode ID, arg3: data
            uint32_t modeId = convert::To<uint32_t>(isolate, args[2]);
            std::string data;
            if (args[3]->IsString()) {
                data = convert::ToString(isolate, args[3]);
            }

            args.GetReturnValue().Set(game::SendIPC(modeId, data, hwnd, windowClassName, windowName));
        });

    /// @description Check whether a virtual key is currently down (GetAsyncKeyState).
    /// @signature keystate(vk: number)
    /// @param vk {number} - Windows virtual-key code
    /// @returns {boolean} - true if the key is currently pressed
    function::Register(
        isolate, global, "keystate", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1 || !args[0]->IsNumber()) {
                args.GetReturnValue().SetFalse();
                return;
            }

            int32_t vk = convert::To<int32_t>(isolate, args[0]);
            args.GetReturnValue().Set(!!GetAsyncKeyState(vk));
        });

    /// @description Get the current mouse cursor coordinates, in the same screen space drawables use (getScreenSize()),
    /// optionally converted to game (world) coordinates.
    /// @signature getMouseCoords(toWorld?: boolean, asObject?: boolean)
    /// @param toWorld {boolean} - true converts the screen position to game coordinates (default false)
    /// @param asObject {boolean} - true returns {x, y}, false/omitted returns [x, y] (default false)
    /// @returns {Array<number>|{x:number,y:number}} - mouse coords as array or object
    function::Register(
        isolate, global, "getMouseCoords", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            bool toWorld = false;
            if (args.Length() > 0) {
                toWorld = convert::To<bool>(isolate, args[0]);
            }
            bool asObject = false;
            if (args.Length() > 1) {
                asObject = convert::To<bool>(isolate, args[1]);
            }

            auto mouse = game::GetMousePos();
            auto p = mouse.ToPoint();

            if (toWorld) {
                p = d2bs::game::AbsScreenToMap(p);
            }

            if (asObject) {
                args.GetReturnValue().Set(convert::ToJS(isolate, p));
            } else {
                auto arr = v8::Array::New(isolate, 2);
                arr->Set(context, 0, convert::ToJS(isolate, p.x)).Check();
                arr->Set(context, 1, convert::ToJS(isolate, p.y)).Check();
                args.GetReturnValue().Set(arr);
            }
        });

    /// @description Convert game (world) coordinates - a unit's or a room's position - to the screen point the
    /// automap draws them at. Despite the name, the input is not a screen position.
    /// @signature screenToAutomap(point: {x:number,y:number})
    /// @param point {object} - a {x, y} object in game coordinates
    /// @signature screenToAutomap(x: number, y: number)
    /// @param x {number} - game x coordinate
    /// @param y {number} - game y coordinate
    /// @returns {{x:number,y:number}} - the automap's screen point, in the space drawables use
    function::Register(
        isolate, global, "screenToAutomap", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1) {
                error::ThrowTypeError(isolate, "screenToAutomap requires at least 1 argument");
                return;
            }

            // Strict: reject non-numeric input (string->int coercion silently corrupted coords).
            auto p = game::Point::Zero;
            if (args.Length() == 1 && args[0]->IsObject()) {
                auto extracted = extract::Point(isolate, args[0]);
                if (!extracted) {
                    error::ThrowTypeError(isolate, "Input has an x or y, but they aren't the correct type!");
                    return;
                }
                p = *extracted;
            } else if (args.Length() >= 2 && args[0]->IsNumber() && args[1]->IsNumber()) {
                p = extract::Point(args, 0).value_or(p);
            } else {
                error::ThrowTypeError(isolate, "Invalid arguments for screenToAutomap");
                return;
            }

            p = game::ScreenToAutomap(p).ToPoint();

            args.GetReturnValue().Set(convert::ToJS(isolate, p));
        });

    /// @description Convert automap coordinates to screen coordinates.
    /// @signature automapToScreen(point: {x:number,y:number})
    /// @param point {object} - a {x, y} object
    /// @signature automapToScreen(x: number, y: number)
    /// @param x {number} - automap x coordinate
    /// @param y {number} - automap y coordinate
    /// @returns {{x:number,y:number}} - converted screen coordinates
    function::Register(
        isolate, global, "automapToScreen", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1) {
                error::ThrowTypeError(isolate, "automapToScreen requires at least 1 argument");
                return;
            }

            // Strict: reject non-numeric input (string->int coercion silently corrupted coords).
            auto p = game::Point::Zero;
            if (args.Length() == 1 && args[0]->IsObject()) {
                auto extracted = extract::Point(isolate, args[0]);
                if (!extracted) {
                    error::ThrowTypeError(isolate, "Input has an x or y, but they aren't the correct type!");
                    return;
                }
                p = *extracted;
            } else if (args.Length() >= 2 && args[0]->IsNumber() && args[1]->IsNumber()) {
                p = extract::Point(args, 0).value_or(p);
            } else {
                error::ThrowTypeError(isolate, "Invalid arguments for automapToScreen");
                return;
            }

            p = d2bs::game::AutomapToScreen(p);

            args.GetReturnValue().Set(convert::ToJS(isolate, p));
        });

    /// @description Compute the Euclidean distance between two points, units, or the player and a target.
    /// @signature getDistance(x1: number, y1: number, x2: number, y2: number)
    /// @param x1 {number} - first point x
    /// @param y1 {number} - first point y
    /// @param x2 {number} - second point x
    /// @param y2 {number} - second point y
    /// @signature getDistance(obj: Unit|{x:number,y:number})
    /// @param obj {Unit|object} - distance from the player to this Unit (uses its position) or {x, y} object
    /// @signature getDistance(x: number, y: number)
    /// @param x {number} - a coordinate x; distance from the player to (x, y)
    /// @param y {number} - a coordinate y
    /// @signature getDistance(a: Unit|{x:number,y:number}, b: Unit|{x:number,y:number})
    /// @param a {Unit|object} - first object
    /// @param b {Unit|object} - second object
    /// @signature getDistance(obj: Unit|{x:number,y:number}, x: number, y: number)
    /// @signature getDistance(x: number, y: number, obj: Unit|{x:number,y:number})
    /// @returns {number} - the distance, or 0 if no args / a point is unresolved
    function::Register(
        isolate, global, "getDistance", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            args.GetReturnValue().Set(0.0);

            if (args.Length() < 1) {
                return;
            }

            // Helper: extract a Point from an object -- either JSUnit or plain {x, y}
            auto getObjectPoint = [&](v8::Local<v8::Object> obj) -> std::optional<game::Point> {
                if (JSUnit::IsInstance(isolate, obj)) {
                    const auto unitData = JSUnit::Unwrap(isolate, obj);
                    if (!unitData || !*unitData) {
                        return std::nullopt;
                    }
                    return unitData->Pos().ToPoint();
                }
                return extract::Point(isolate, obj);
            };

            auto getPlayerPoint = []() -> std::optional<game::Point> {
                game::GameReadLock lock;
                auto player = game::Unit::Player();
                if (!player) {
                    return std::nullopt;
                }
                return player.Pos().ToPoint();
            };

            // (x1, y1, x2, y2) -- pure coordinate distance
            if (args.Length() == 4 && args[0]->IsNumber() && args[1]->IsNumber() && args[2]->IsNumber() &&
                args[3]->IsNumber()) {
                auto p1 = extract::Point(args, 0).value_or(game::Point::Zero);
                auto p2 = extract::Point(args, 2).value_or(game::Point::Zero);
                args.GetReturnValue().Set(Distance(p1, p2));
                return;
            }

            // (obj) -- distance from player to object (JSUnit or {x,y})
            if (args.Length() == 1 && args[0]->IsObject()) {
                auto p2 = getObjectPoint(args[0].As<v8::Object>());
                if (p2) {
                    if (auto p1 = getPlayerPoint()) {
                        args.GetReturnValue().Set(Distance(*p1, *p2));
                        return;
                    }
                }
            }

            if (args.Length() == 2) {
                // (x, y) -- distance from player to point
                if (args[0]->IsNumber() && args[1]->IsNumber()) {
                    auto p1 = getPlayerPoint();
                    if (!p1) {
                        return;
                    }
                    auto p2 = extract::Point(args, 0).value_or(game::Point::Zero);
                    args.GetReturnValue().Set(Distance(*p1, p2));
                    return;
                }
                // (obj, obj) -- distance between two objects
                if (args[0]->IsObject() && args[1]->IsObject()) {
                    auto p1 = getObjectPoint(args[0].As<v8::Object>());
                    auto p2 = getObjectPoint(args[1].As<v8::Object>());
                    if (p1 && p2) {
                        args.GetReturnValue().Set(Distance(*p1, *p2));
                        return;
                    }
                }
            }

            if (args.Length() == 3) {
                // (obj, x, y) -- distance from object to coords
                if (args[0]->IsObject() && args[1]->IsNumber() && args[2]->IsNumber()) {
                    auto p1 = getObjectPoint(args[0].As<v8::Object>());
                    if (p1) {
                        auto p2 = extract::Point(args, 1).value_or(game::Point::Zero);
                        args.GetReturnValue().Set(Distance(*p1, p2));
                        return;
                    }
                }
                // (x, y, obj) -- distance from coords to object
                if (args[0]->IsNumber() && args[1]->IsNumber() && args[2]->IsObject()) {
                    auto p2 = getObjectPoint(args[2].As<v8::Object>());
                    if (p2) {
                        auto p1 = extract::Point(args, 0).value_or(game::Point::Zero);
                        args.GetReturnValue().Set(Distance(p1, *p2));
                        return;
                    }
                }
            }
        });

    /// @description Perform a gold action through the game's gold dialog: drop, move to the trade window, or move
    /// between carried gold and the stash (stash panel open).
    /// @signature gold(amount?: number, mode?: GoldActionMode)
    /// @param amount {number} - gold amount (default 0); a negative amount does nothing
    /// @param mode {GoldActionMode} - drop, move to the trade window, or deposit into / withdraw from the stash
    /// (default Drop, as in the reference)
    /// @returns {undefined} - no return value
    function::Register(
        isolate, global, "gold", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            uint32_t nGold = 0;
            auto nMode = game::GoldActionMode::Drop;
            if (args.Length() > 0 && args[0]->IsNumber()) {
                if (args[0].As<v8::Number>()->Value() < 0) {
                    return;
                }
                nGold = convert::To<uint32_t>(isolate, args[0]);
            }
            if (args.Length() > 1 && args[1]->IsNumber()) {
                nMode = convert::To<game::GoldActionMode>(isolate, args[1]);
            }
            d2bs::game::GoldAction(nMode, nGold);
        });

    /// @description Play a Windows system beep (MessageBeep).
    /// @signature beep(beepId?: number)
    /// @param beepId {number} - MessageBeep type id (default 0)
    /// @returns {boolean} - always true
    function::Register(
        isolate, global, "beep", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            int32_t beepId = 0;
            if (args.Length() > 0 && args[0]->IsNumber()) {
                beepId = convert::To<int32_t>(args.GetIsolate(), args[0]);
            }
            MessageBeep(static_cast<UINT>(beepId));
            args.GetReturnValue().Set(true);
        });

    /// @description Submit the item currently held on the cursor (e.g. to an NPC for socketing or imbue).
    /// @signature submitItem()
    /// @returns {boolean} - true if the item was submitted, false if no cursor item
    function::Register(
        isolate, global, "submitItem", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            auto cursorItem = game::Unit::CursorItem();
            if (!cursorItem) {
                args.GetReturnValue().SetFalse();
                return;
            }

            args.GetReturnValue().Set(d2bs::game::SubmitItem(*cursorItem));
        });

    /// @description Create a fresh Unit handle referring to the same game unit as an existing Unit object.
    /// @signature copyUnit(unit: Unit)
    /// @param unit {Unit} - the Unit object to copy
    /// @returns {Unit|undefined} - a new Unit handle, or undefined if the arg is not a valid Unit
    function::Register(
        isolate, global, "copyUnit", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            if (!error::CheckArgCount(args, 1, "copyUnit")) {
                return;
            }

            if (!args[0]->IsObject()) {
                return;
            }

            auto unitObj = args[0].As<v8::Object>();
            if (!JSUnit::IsInstance(isolate, unitObj)) {
                return;
            }

            const game::Unit copy = *JSUnit::Unwrap(isolate, unitObj);
            args.GetReturnValue().Set(JSUnit::CreateInstance(isolate, context, copy));
        });

    /// @description Accept a trade, or query trade state by mode.
    /// @signature acceptTrade(mode?: AcceptTradeQueryMode)
    /// @param mode {AcceptTradeQueryMode} - the state to query; omit (or any other value) to accept
    /// @returns {boolean|number} - query result (bool or id) for query modes, else the accept result (bool)
    function::Register(
        isolate, global, "acceptTrade", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            if (args.Length() > 0) {
                auto mode = convert::To<game::AcceptTradeQueryMode>(isolate, args[0]);
                if (mode == game::AcceptTradeQueryMode::IsAccepted) {
                    // Reference: BOOLEAN_TO_JSVAL(*p_D2CLIENT_bTradeAccepted)
                    args.GetReturnValue().Set(game::IsTradeAccepted());
                    return;
                }
                if (mode == game::AcceptTradeQueryMode::RecentTradeId) {
                    // Reference: INT_TO_JSVAL(*p_D2CLIENT_RecentTradeId)
                    args.GetReturnValue().Set(game::GetRecentTradeId());
                    return;
                }
                if (mode == game::AcceptTradeQueryMode::IsBlocked) {
                    // Reference: BOOLEAN_TO_JSVAL(*p_D2CLIENT_bTradeBlock)
                    args.GetReturnValue().Set(game::IsTradeBlocked());
                    return;
                }
            }

            args.GetReturnValue().Set(game::AcceptTrade());
        });

    /// @description Click OK in the trade window.
    /// @signature tradeOk()
    /// @returns {undefined} - no return value; throws Error if not in a state to click OK
    /// @throws {Error} - not in a proper state to click OK in the trade window
    function::Register(
        isolate, global, "tradeOk", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            if (!game::TradeOK()) {
                error::ThrowError(isolate, "Not in proper state to click ok to trade.");
            }
        });

    /// @description Check collision between two units against a mask.
    /// @signature checkCollision(unit1: Unit, unit2: Unit, mask: CollisionFlag)
    /// @param unit1 {Unit} - first unit object
    /// @param unit2 {Unit} - second unit object
    /// @param mask {CollisionFlag} - collision mask
    /// @returns {number|undefined} - collision result, or undefined on invalid args / unresolved units
    function::Register(
        isolate, global, "checkCollision", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            if (args.Length() < 3) {
                return;
            }

            if (!args[0]->IsObject() || !args[1]->IsObject()) {
                return;
            }

            auto unitObj1 = args[0].As<v8::Object>();
            auto unitObj2 = args[1].As<v8::Object>();

            if (!JSUnit::IsInstance(isolate, unitObj1) || !JSUnit::IsInstance(isolate, unitObj2)) {
                return;
            }

            const auto mask = convert::To<game::CollisionFlag>(isolate, args[2]);
            const auto unitData1 = JSUnit::Unwrap(isolate, unitObj1);
            const auto unitData2 = JSUnit::Unwrap(isolate, unitObj2);
            if (!unitData1 || !*unitData1 || !unitData2 || !*unitData2) {
                return;
            }
            args.GetReturnValue().Set(d2bs::game::CheckUnitCollision(*unitData1, *unitData2, mask));
        });

    /// @description Teleport/move a monster NPC to a position; requires enableUnsupported = true in config.
    /// @signature moveNPC(unit: Unit, x: number, y: number)
    /// @param unit {Unit} - the monster/NPC unit to move (must be a monster type)
    /// @param x {number} - destination x coordinate
    /// @param y {number} - destination y coordinate
    /// @returns {undefined} - no return value; throws Error on a non-monster unit or bad args
    /// @throws {Error} - the unit is not a monster type
    function::Register(
        isolate, global, "moveNPC", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!game::WaitForGameReady(core::config::GetAppConfig().gameReadyTimeout)) {
                error::WarnAndReturnFalse(args, "Game not ready");
                return;
            }

            if (!core::config::GetAppConfig().enableUnsupported.load()) {
                error::WarnAndReturnFalse(args, "moveNPC requires enableUnsupported = true in config");
                return;
            }

            if (args.Length() < 3) {
                error::ThrowError(isolate, "moveNPC requires 3 arguments");
                return;
            }

            if (!args[0]->IsObject()) {
                error::ThrowError(isolate, "moveNPC requires a unit object as first argument");
                return;
            }

            auto unitObj = args[0].As<v8::Object>();
            if (!JSUnit::IsInstance(isolate, unitObj)) {
                error::ThrowError(isolate, "moveNPC requires a unit object as first argument");
                return;
            }

            auto pos = extract::Position(args, 1).value_or(game::Position::Zero);
            if (isolate->HasPendingException()) {
                return;
            }

            // MoveNPC waits on the game thread, so it runs after the lock is dropped.
            uint32_t unitId = 0;
            {
                const auto unitData = JSUnit::Unwrap(isolate, unitObj);
                if (!unitData || !*unitData) {
                    return;
                }

                // Reference line 1435: unit must be a monster/NPC (type 1)
                if (unitData->Type() != game::UnitType::Monster) {
                    error::ThrowError(isolate, "Invalid NPC passed to moveNPC!");
                    return;
                }
                unitId = unitData->Id();
            }

            d2bs::game::MoveNPC(unitId, pos);
        });

    /// @description The areas currently desecrated (terror zones), any number of them in the game's order; always
    /// empty on 1.14d, which has none.
    /// @signature getDesecratedZones()
    /// @returns {Array<{area:LevelId, waypointArea:LevelId, monsterLevel:number, source:DesecratedZoneSource,
    /// uniqueMod:number}>} - one entry per zone: the area, the area whose waypoint marks it, the monster level it
    /// raises the area to, what activated it, and the zone's configured always-unique modifier (a monumod.txt id, 0 =
    /// none).
    function::Register(
        isolate, global, "getDesecratedZones", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();
            const auto zones = game::GetDesecratedZones();
            auto arr = v8::Array::New(isolate, static_cast<int32_t>(zones.size()));
            uint32_t i = 0;
            for (const auto& zone : zones) {
                auto obj = v8::Object::New(isolate);
                obj->Set(context, convert::ToJS(isolate, "area"), convert::ToJS(isolate, std::to_underlying(zone.area)))
                    .Check();
                obj->Set(context, convert::ToJS(isolate, "waypointArea"),
                         convert::ToJS(isolate, std::to_underlying(zone.waypointArea)))
                    .Check();
                obj->Set(context, convert::ToJS(isolate, "monsterLevel"), convert::ToJS(isolate, zone.monsterLevel))
                    .Check();
                obj->Set(context, convert::ToJS(isolate, "source"),
                         convert::ToJS(isolate, std::to_underlying(zone.source)))
                    .Check();
                obj->Set(context, convert::ToJS(isolate, "uniqueMod"), convert::ToJS(isolate, zone.uniqueMod)).Check();
                arr->Set(context, i++, obj).Check();
            }
            args.GetReturnValue().Set(arr);
        });

    /// @description Reveal the player's current level on the automap.
    /// @signature revealLevel(drawPresets?: boolean)
    /// @param drawPresets {boolean} - true also reveals preset units (default false)
    /// @returns {boolean} - true when the level was revealed; false when the game was not ready (at the menu, or
    /// during an area or act load) and nothing was revealed
    function::Register(
        isolate, global, "revealLevel", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            args.GetReturnValue().SetFalse();

            if (!game::IsGameReady()) {
                return;
            }

            bool drawPresets = false;
            if (args.Length() == 1 && args[0]->IsBoolean()) {
                drawPresets = args[0]->BooleanValue(isolate);
            }

            auto levelNo = game::LevelId::None;
            {
                game::GameReadLock lock;
                auto player = game::Unit::Player();
                if (!player) {
                    return;
                }
                levelNo = player.Area();
            }
            // Outside the lock: RevealLevel waits on the game thread.
            args.GetReturnValue().Set(game::RevealLevel(levelNo, drawPresets));
        });
}

}  // namespace d2bs::runtime::api::globals
