#pragma once

#include <cstdint>
#include <cstdlib>
#include <optional>
#include <vector>

#include <v8.h>

namespace d2bs::runtime::api::clone {

namespace detail {

// Refuses the objects that wrap a native (a Unit, a Room, ...), which V8 would otherwise copy as plain objects.
class Delegate : public v8::ValueSerializer::Delegate {
   public:
    explicit Delegate(v8::Isolate* isolate) : isolate_(isolate) {}

    void ThrowDataCloneError(v8::Local<v8::String> message) override {
        isolate_->ThrowException(v8::Exception::Error(message));
    }
    bool HasCustomHostObject(v8::Isolate* /*isolate*/) override { return true; }
    v8::Maybe<bool> IsHostObject(v8::Isolate* /*isolate*/, v8::Local<v8::Object> object) override {
        return v8::Just(object->IsApiWrapper());
    }

   private:
    v8::Isolate* isolate_;
};

}  // namespace detail

// Copies the arguments from `first` on for another script, one blob each. nullopt with the exception pending when one
// cannot be copied. Copying can run script (getters).
inline std::optional<std::vector<std::vector<uint8_t>>> Args(const v8::FunctionCallbackInfo<v8::Value>& args,
                                                             int32_t first) {
    auto* isolate = args.GetIsolate();
    std::vector<std::vector<uint8_t>> blobs;
    for (int32_t i = first; i < args.Length(); i++) {
        detail::Delegate delegate(isolate);
        v8::ValueSerializer serializer(isolate, &delegate);
        serializer.WriteHeader();
        const bool isCopied = serializer.WriteValue(isolate->GetCurrentContext(), args[i]).FromMaybe(false);
        auto [data, size] = serializer.Release();
        if (isCopied) {
            blobs.emplace_back(data, data + size);
        }
        std::free(data);  // NOLINT(cppcoreguidelines-no-malloc) - V8's ValueSerializer allocates with realloc()
        if (!isCopied) {
            return std::nullopt;
        }
    }
    return blobs;
}

}  // namespace d2bs::runtime::api::clone
