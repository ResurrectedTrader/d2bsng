#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>

#include <v8.h>

#include "api/core/Convert.h"
#include "game/Types.h"

// Extraction utilities for taking C++ values out of V8 args / objects.
//
// Names drop the Extract prefix - the namespace carries the verb.
// Inside this namespace, function names shadow the type names, so uses of the
// types must be qualified (d2bs::game::Point etc.).

namespace d2bs::runtime::api::extract {

// ============================================================================
// From a v8::Value (object input, e.g. {x, y} or {width, height})
// ============================================================================

inline std::optional<game::Position> Position(v8::Isolate* isolate, v8::Local<v8::Value> val) {
    if (val.IsEmpty() || !val->IsObject())
        return std::nullopt;
    auto context = isolate->GetCurrentContext();
    auto obj = val.As<v8::Object>();
    v8::Local<v8::Value> xv;
    v8::Local<v8::Value> yv;
    if (!obj->Get(context, convert::ToJS(isolate, "x")).ToLocal(&xv))
        return std::nullopt;
    if (!obj->Get(context, convert::ToJS(isolate, "y")).ToLocal(&yv))
        return std::nullopt;
    if (!xv->IsNumber() || !yv->IsNumber())
        return std::nullopt;
    return game::Position{.x = convert::To<uint32_t>(isolate, xv), .y = convert::To<uint32_t>(isolate, yv)};
}

inline std::optional<game::Point> Point(v8::Isolate* isolate, v8::Local<v8::Value> val) {
    if (val.IsEmpty() || !val->IsObject())
        return std::nullopt;
    auto context = isolate->GetCurrentContext();
    auto obj = val.As<v8::Object>();
    v8::Local<v8::Value> xv;
    v8::Local<v8::Value> yv;
    if (!obj->Get(context, convert::ToJS(isolate, "x")).ToLocal(&xv))
        return std::nullopt;
    if (!obj->Get(context, convert::ToJS(isolate, "y")).ToLocal(&yv))
        return std::nullopt;
    if (!xv->IsNumber() || !yv->IsNumber())
        return std::nullopt;
    return game::Point{.x = convert::To<int32_t>(isolate, xv), .y = convert::To<int32_t>(isolate, yv)};
}

inline std::optional<game::Size> Size(v8::Isolate* isolate, v8::Local<v8::Value> val) {
    if (val.IsEmpty() || !val->IsObject())
        return std::nullopt;
    auto context = isolate->GetCurrentContext();
    auto obj = val.As<v8::Object>();
    v8::Local<v8::Value> wv;
    v8::Local<v8::Value> hv;
    if (!obj->Get(context, convert::ToJS(isolate, "width")).ToLocal(&wv))
        return std::nullopt;
    if (!obj->Get(context, convert::ToJS(isolate, "height")).ToLocal(&hv))
        return std::nullopt;
    if (!wv->IsNumber() || !hv->IsNumber())
        return std::nullopt;
    return game::Size{.width = convert::To<uint32_t>(isolate, wv), .height = convert::To<uint32_t>(isolate, hv)};
}

// ============================================================================
// From positional args (both args[idx] and args[idx+1] must be numeric)
// ============================================================================

// Positional overloads rely on convert::ToUint32/ToInt32 to coerce strings/booleans
// per V8 semantics - matching the pre-refactor behavior where scripts like
// `getPath(area, "10", "20", ...)` silently worked via implicit coercion.
// Only the arg-count bound is enforced here.
inline std::optional<game::Position> Position(const v8::FunctionCallbackInfo<v8::Value>& args, int idx) {
    if (args.Length() <= idx + 1)
        return std::nullopt;
    auto* isolate = args.GetIsolate();
    return game::Position{.x = convert::To<uint32_t>(isolate, args[idx]),
                          .y = convert::To<uint32_t>(isolate, args[idx + 1])};
}

inline std::optional<game::Point> Point(const v8::FunctionCallbackInfo<v8::Value>& args, int idx) {
    if (args.Length() <= idx + 1)
        return std::nullopt;
    auto* isolate = args.GetIsolate();
    return game::Point{.x = convert::To<int32_t>(isolate, args[idx]),
                       .y = convert::To<int32_t>(isolate, args[idx + 1])};
}

inline std::optional<game::Size> Size(const v8::FunctionCallbackInfo<v8::Value>& args, int idx) {
    if (args.Length() <= idx + 1)
        return std::nullopt;
    auto* isolate = args.GetIsolate();
    return game::Size{.width = convert::To<uint32_t>(isolate, args[idx]),
                      .height = convert::To<uint32_t>(isolate, args[idx + 1])};
}

// A preset type or class id filter: nullopt matches any (undefined, null, -1 and every value `>>> 0` makes 0).
inline std::optional<uint32_t> PresetFilter(const v8::FunctionCallbackInfo<v8::Value>& args, int idx) {
    constexpr uint32_t ANY = 0xFFFFFFFF;
    const auto value = convert::To<uint32_t>(args.GetIsolate(), args[idx]);
    return value == 0 || value == ANY ? std::nullopt : std::optional(value);
}

// ============================================================================
// Partial-update helpers for Drawable atomics.
//
// Read the current atomic, overlay per-arg IsNumber() writes, store back.
// Preserves "new Box(5) leaves y at its default" semantics: each arg is only
// applied if the corresponding args[idx]/args[idx+1] IsNumber().
// ============================================================================

// A drawable coordinate, fraction kept, clamped to +-2^24: a float holds every
// whole number up to there, and the clamp keeps the backends' rounding and
// fixed-point maths (x * 32) within int32.
inline float Coordinate(v8::Isolate* isolate, v8::Local<v8::Value> val) {
    constexpr double LIMIT = 1 << 24;
    const auto value = convert::To<double>(isolate, val);
    if (!std::isfinite(value)) {
        return 0.0F;  // as ToInt32, which the integer coordinates use, reads them
    }
    return static_cast<float>(std::clamp(value, -LIMIT, LIMIT));
}

inline void PointInto(const v8::FunctionCallbackInfo<v8::Value>& args, int idx, std::atomic<game::PointF>& out) {
    auto* isolate = args.GetIsolate();
    auto cur = out.load();
    if (args.Length() > idx && args[idx]->IsNumber())
        cur.x = Coordinate(isolate, args[idx]);
    if (args.Length() > idx + 1 && args[idx + 1]->IsNumber())
        cur.y = Coordinate(isolate, args[idx + 1]);
    out.store(cur);
}

inline void SizeInto(const v8::FunctionCallbackInfo<v8::Value>& args, int idx, std::atomic<game::Size>& out) {
    auto* isolate = args.GetIsolate();
    auto cur = out.load();
    if (args.Length() > idx && args[idx]->IsNumber())
        cur.width = convert::To<uint32_t>(isolate, args[idx]);
    if (args.Length() > idx + 1 && args[idx + 1]->IsNumber())
        cur.height = convert::To<uint32_t>(isolate, args[idx + 1]);
    out.store(cur);
}

}  // namespace d2bs::runtime::api::extract
