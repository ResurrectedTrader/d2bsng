#pragma once

#include <v8.h>
#include <cstdlib>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "BaseEvent.h"
#include "BlockableEvent.h"
#include "api/core/Convert.h"
#include "components/drawing/Drawable.h"
#include "components/script/Commands.h"
#include "components/script/ScriptEngine.h"
#include "components/script/ScriptTypes.h"
#include "game/Console.h"
#include "game/Types.h"

namespace d2bs::runtime::events {

// EVENT_NAME is the one place each event's script-visible name is written: Name() returns it, the
// dispatcher probes it via the type, and scripts/extract_api.py reads it for the API docs.

// ============================================================================
// Game State Events
// ============================================================================

/// @event Player current life (HP) changed, or first observed.
/// @param life {number} - the player's current life (HP)
class LifeEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {api::convert::ToJS(isolate, life)};
    }

   public:
    explicit LifeEvent(uint32_t life) : life(life) {}
    const uint32_t life;
    static constexpr std::string_view EVENT_NAME = "melife";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event Player mana changed or first observed.
/// @param mana {number} - the player's current mana
class ManaEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {api::convert::ToJS(isolate, mana)};
    }

   public:
    explicit ManaEvent(uint32_t mana) : mana(mana) {}
    const uint32_t mana;
    static constexpr std::string_view EVENT_NAME = "memana";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event A player unit id became current or changed.
/// @param unitId {number} - the assigned player unit id
class PlayerAssignEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {api::convert::ToJS(isolate, unitId)};
    }

   public:
    explicit PlayerAssignEvent(uint32_t unitId) : unitId(unitId) {}
    const uint32_t unitId;
    static constexpr std::string_view EVENT_NAME = "playerassign";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

// ============================================================================
// Input Events
// ============================================================================

/// @event A key was pressed (non-blocking notification).
/// @param key {number} - the virtual key code
class KeyDownEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {api::convert::ToJS(isolate, key)};
    }

   public:
    explicit KeyDownEvent(uint32_t key) : key(key) {}
    const uint32_t key;
    static constexpr std::string_view EVENT_NAME = "keydown";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event A key was released (non-blocking notification).
/// @param key {number} - the virtual key code
class KeyUpEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {api::convert::ToJS(isolate, key)};
    }

   public:
    explicit KeyUpEvent(uint32_t key) : key(key) {}
    const uint32_t key;
    static constexpr std::string_view EVENT_NAME = "keyup";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event A key was pressed.
/// @param key {number} - the virtual key code
/// @returns {boolean} - return true to block the key from the game
class KeyDownBlockerEvent : public BlockableEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {api::convert::ToJS(isolate, key)};
    }

   public:
    explicit KeyDownBlockerEvent(uint32_t key) : key(key) {}
    const uint32_t key;
    static constexpr std::string_view EVENT_NAME = "keydownblocker";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event A key was released.
/// @param key {number} - the virtual key code
/// @returns {boolean} - return true to block the key from the game
class KeyUpBlockerEvent : public BlockableEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {api::convert::ToJS(isolate, key)};
    }

   public:
    explicit KeyUpBlockerEvent(uint32_t key) : key(key) {}
    const uint32_t key;
    static constexpr std::string_view EVENT_NAME = "keyupblocker";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event Mouse button changed.
/// @param button {number} - the mouse button
/// @param x {number} - screen x
/// @param y {number} - screen y
/// @param up {number} - 1 on release, 0 on press
class MouseClickEvent : public BaseEvent {
   protected:
    // JS arg shape unchanged: (button:number, x:number, y:number, up:number 0/1).
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {
            api::convert::ToJS(isolate, static_cast<uint32_t>(button)),
            api::convert::ToJS(isolate, pos.x),
            api::convert::ToJS(isolate, pos.y),
            api::convert::ToJS(isolate, state == game::KeyState::Up ? 1 : 0),
        };
    }

   public:
    MouseClickEvent(game::ClickButton button, game::Position pos, game::KeyState state)
        : button(button), pos(pos), state(state) {}
    const game::ClickButton button;
    const game::Position pos;
    const game::KeyState state;
    static constexpr std::string_view EVENT_NAME = "mouseclick";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event Mouse moved.
/// @param x {number} - screen x
/// @param y {number} - screen y
class MouseMoveEvent : public BaseEvent {
   protected:
    // JS arg shape unchanged: (x:number, y:number).
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {api::convert::ToJS(isolate, pos.x), api::convert::ToJS(isolate, pos.y)};
    }

   public:
    explicit MouseMoveEvent(game::Position pos) : pos(pos) {}
    const game::Position pos;
    static constexpr std::string_view EVENT_NAME = "mousemove";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

// ============================================================================
// Communication Events
// ============================================================================

/// @event A chat message was received (non-blocking).
/// @param nick {string} - the sender's name
/// @param msg {string} - the message text
class ChatEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {
            api::convert::ToJS(isolate, sender),
            api::convert::ToJS(isolate, message),
        };
    }

   public:
    ChatEvent(std::string sender, std::string message) : sender(std::move(sender)), message(std::move(message)) {}
    const std::string sender;
    const std::string message;
    static constexpr std::string_view EVENT_NAME = "chatmsg";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event A chat message was received.
/// @param nick {string} - the sender's name
/// @param msg {string} - the message text
/// @returns {boolean} - return true to block the message
class ChatBlockerEvent : public BlockableEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {
            api::convert::ToJS(isolate, sender),
            api::convert::ToJS(isolate, message),
        };
    }

   public:
    ChatBlockerEvent(std::string sender, std::string message)
        : sender(std::move(sender)), message(std::move(message)) {}
    const std::string sender;
    const std::string message;
    static constexpr std::string_view EVENT_NAME = "chatmsgblocker";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event The local player submitted a chat line.
/// @param me {string} - the literal string "me"
/// @param msg {string} - the submitted text
class ChatInputEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {
            api::convert::ToJS(isolate, "me"),
            api::convert::ToJS(isolate, message),
        };
    }

   public:
    explicit ChatInputEvent(std::string message) : message(std::move(message)) {}
    const std::string message;
    static constexpr std::string_view EVENT_NAME = "chatinput";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event The local player submitted a chat line.
/// @param me {string} - the literal string "me"
/// @param msg {string} - the submitted text
/// @returns {boolean} - return true to block the message
class ChatInputBlockerEvent : public BlockableEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {
            api::convert::ToJS(isolate, "me"),
            api::convert::ToJS(isolate, message),
        };
    }

   public:
    explicit ChatInputBlockerEvent(std::string message) : message(std::move(message)) {}
    const std::string message;
    static constexpr std::string_view EVENT_NAME = "chatinputblocker";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event A whisper was received (non-blocking).
/// @param nick {string} - the sender's name
/// @param msg {string} - the message text
class WhisperEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {
            api::convert::ToJS(isolate, sender),
            api::convert::ToJS(isolate, message),
        };
    }

   public:
    WhisperEvent(std::string sender, std::string message) : sender(std::move(sender)), message(std::move(message)) {}
    const std::string sender;
    const std::string message;
    static constexpr std::string_view EVENT_NAME = "whispermsg";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event A whisper was received.
/// @param nick {string} - the sender's name
/// @param msg {string} - the message text
/// @returns {boolean} - return true to block the message
class WhisperBlockerEvent : public BlockableEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {
            api::convert::ToJS(isolate, sender),
            api::convert::ToJS(isolate, message),
        };
    }

   public:
    WhisperBlockerEvent(std::string sender, std::string message)
        : sender(std::move(sender)), message(std::move(message)) {}
    const std::string sender;
    const std::string message;
    static constexpr std::string_view EVENT_NAME = "whispermsgblocker";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

// ============================================================================
// Network Events
// ============================================================================

/// @event A game packet was received from the server.
/// @param packet {Uint8Array} - the raw packet bytes
/// @returns {boolean} - return true to block the packet
class GamePacketEvent : public BlockableEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        auto arrayBuffer = v8::ArrayBuffer::New(isolate, data.size());
        std::copy_n(data.data(), data.size(), static_cast<uint8_t*>(arrayBuffer->GetBackingStore()->Data()));
        return {v8::Uint8Array::New(arrayBuffer, 0, data.size())};
    }

   public:
    explicit GamePacketEvent(std::span<const uint8_t> data) : data(data.begin(), data.end()) {}
    const std::vector<uint8_t> data;
    static constexpr std::string_view EVENT_NAME = "gamepacket";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event A game packet is about to be sent to the server.
/// @param packet {Uint8Array} - the raw packet bytes
/// @returns {boolean} - return true to block the packet
class GamePacketSentEvent : public BlockableEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        auto arrayBuffer = v8::ArrayBuffer::New(isolate, data.size());
        std::copy_n(data.data(), data.size(), static_cast<uint8_t*>(arrayBuffer->GetBackingStore()->Data()));
        return {v8::Uint8Array::New(arrayBuffer, 0, data.size())};
    }

   public:
    explicit GamePacketSentEvent(std::span<const uint8_t> data) : data(data.begin(), data.end()) {}
    const std::vector<uint8_t> data;
    static constexpr std::string_view EVENT_NAME = "gamepacketsent";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event A realm (BNCS) packet was received.
/// @param packet {Uint8Array} - the raw packet bytes
/// @returns {boolean} - return true to block the packet
class RealmPacketEvent : public BlockableEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        auto arrayBuffer = v8::ArrayBuffer::New(isolate, data.size());
        std::copy_n(data.data(), data.size(), static_cast<uint8_t*>(arrayBuffer->GetBackingStore()->Data()));
        return {v8::Uint8Array::New(arrayBuffer, 0, data.size())};
    }

   public:
    explicit RealmPacketEvent(std::span<const uint8_t> data) : data(data.begin(), data.end()) {}
    const std::vector<uint8_t> data;
    static constexpr std::string_view EVENT_NAME = "realmpacket";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

// ============================================================================
// Game Action Events
// ============================================================================

/// @event A game lifecycle/roster event (packet 0x5A: player join/leave/relation).
/// @param mode {number} - the roster event mode
/// @param param1 {number} - first mode-specific parameter
/// @param param2 {number} - second mode-specific parameter
/// @param name1 {string} - first name (e.g. the affected player; the roster name for a player relation, "You" for
/// your own item box)
/// @param name2 {string} - second name (e.g. the related player; the monster or object name when one slew a player)
class GameActionEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {
            api::convert::ToJS(isolate, mode),   api::convert::ToJS(isolate, param1),
            api::convert::ToJS(isolate, param2), api::convert::ToJS(isolate, name1),
            api::convert::ToJS(isolate, name2),
        };
    }

   public:
    GameActionEvent(int32_t mode, uint32_t param1, uint32_t param2, std::string name1, std::string name2)
        : mode(mode), param1(param1), param2(param2), name1(std::move(name1)), name2(std::move(name2)) {}
    const int32_t mode;
    const uint32_t param1;
    const uint32_t param2;
    const std::string name1;
    const std::string name2;
    static constexpr std::string_view EVENT_NAME = "gameevent";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event An item add/remove/move action, or the result of buying from or selling to an NPC.
/// @param unitId {number} - the affected unit id
/// @param mode {number} - the action mode; for an NPC transaction 100 + the result (100 bought, 101 sold, 112 not
/// enough gold)
/// @param code {string} - the item code (empty for an NPC transaction)
/// @param isGlobal {boolean} - true for the global (0x9D) variant
class ItemActionEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {
            api::convert::ToJS(isolate, unitId),
            api::convert::ToJS(isolate, action),
            api::convert::ToJS(isolate, code),
            api::convert::ToJS(isolate, isGlobal),
        };
    }

   public:
    ItemActionEvent(uint32_t unitId, uint32_t action, std::string code, bool isGlobal)
        : unitId(unitId), action(action), code(std::move(code)), isGlobal(isGlobal) {}
    const uint32_t unitId;
    const uint32_t action;
    const std::string code;
    const bool isGlobal;
    static constexpr std::string_view EVENT_NAME = "itemaction";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

/// @event A WM_COPYDATA IPC message from another instance (reserved internal modes are not delivered).
/// @param mode {number} - the IPC mode
/// @param payload {string} - the message payload string
class CopyDataEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {
            // Scripts see the raw integer mode (matches reference CopyDataEvent surface).
            api::convert::ToJS(isolate, static_cast<uint32_t>(mode)),
            api::convert::ToJS(isolate, payload),
        };
    }

   public:
    CopyDataEvent(game::IpcMode mode, std::string payload) : mode(mode), payload(std::move(payload)) {}
    const game::IpcMode mode;
    const std::string payload;
    static constexpr std::string_view EVENT_NAME = "copydata";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

// ============================================================================
// Script IPC Event
// ============================================================================

/// @event Another script called scriptBroadcast(...) or this script's send(...); non-serializable values arrive as
/// undefined.
/// @param ...args {any} - the delivered values
class BroadcastEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        auto cx = isolate->GetCurrentContext();
        std::vector<v8::Local<v8::Value>> deserializedArgs;
        for (const auto& arg : values_) {
            auto deserializer = v8::ValueDeserializer(isolate, arg.data(), arg.size());
            if (deserializer.ReadHeader(cx).FromMaybe(false)) {
                v8::Local<v8::Value> jsArg;
                if (deserializer.ReadValue(cx).ToLocal(&jsArg)) {
                    deserializedArgs.push_back(jsArg);
                } else {
                    script::GetLogger(isolate)->critical("Failed to deserialize broadcast event argument");
                }
            } else {
                script::GetLogger(isolate)->critical("Failed to read broadcast event header");
            }
        }
        return deserializedArgs;
    }

   public:
    explicit BroadcastEvent(const v8::FunctionCallbackInfo<v8::Value>& args) {
        auto* isolate = args.GetIsolate();
        auto cx = isolate->GetCurrentContext();
        values_.reserve(args.Length());

        v8::ValueSerializer undefinedSerializer(isolate);
        undefinedSerializer.WriteHeader();
        undefinedSerializer.WriteValue(cx, v8::Undefined(isolate)).Check();
        auto [udData, udSize] = undefinedSerializer.Release();
        const std::vector<uint8_t> undefinedBlob(udData, udData + udSize);
        std::free(udData);  // NOLINT(cppcoreguidelines-no-malloc) - V8's ValueSerializer allocates with realloc()

        // Like the reference, a value that cannot be cloned arrives as undefined and the broadcast
        // still goes out; the sender sees no error.
        for (int32_t i = 0; i < args.Length(); i++) {
            v8::TryCatch tryCatch(isolate);
            v8::ValueSerializer serializer(isolate);
            serializer.WriteHeader();
            if (serializer.WriteValue(cx, args[i]).FromMaybe(false)) {
                auto [data, size] = serializer.Release();
                values_.emplace_back(data, data + size);
                std::free(data);  // NOLINT(cppcoreguidelines-no-malloc) - V8's ValueSerializer allocates with realloc()
                continue;
            }
            values_.push_back(undefinedBlob);
            if (tryCatch.HasTerminated()) {
                values_.resize(args.Length(), undefinedBlob);
                tryCatch.ReThrow();
                return;
            }
            tryCatch.Reset();
        }
    }

    static constexpr std::string_view EVENT_NAME = "scriptmsg";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }

   private:
    std::vector<std::vector<uint8_t>> values_;
};

// ============================================================================
// Render Event
// ============================================================================

/// @event A frame was rendered (in game and out of game). Fires at most once per frame, so handlers can move or
/// restyle drawables every frame. Handlers run on the script's own thread whenever its event loop runs (inside
/// delay()), so a change usually shows from the next frame. A script that falls behind fires once for all the frames
/// it missed rather than once per frame; render never fires inside its own handler, so a delay() there skips the frames
/// drawn meanwhile.
/// @param frame {number} - the number of the most recently rendered frame, counted from load; compare with the previous
/// call's to see how many frames were skipped
class RenderEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {api::convert::ToJS(isolate, static_cast<double>(frame))};
    }

   public:
    explicit RenderEvent(uint64_t frame) : frame(frame) {}
    const uint64_t frame;
    static constexpr std::string_view EVENT_NAME = "render";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

// ============================================================================
// Screen Hook Events
// ============================================================================

// The two events the game thread raises. It picks the drawable and keeps it
// alive, but never the handler: that is looked up on the owning script's thread
// when the event runs, so a handler cleared in between simply does not fire.

// The drawable's handler from the script that owns `isolate`; empty if it has none.
inline v8::Local<v8::Function> DrawableHandlerFor(v8::Isolate* isolate, const drawing::Drawable& drawable,
                                                  script::DrawableHandler which) {
    auto* script = script::ScriptEngine::Instance().GetScript(isolate);
    if (script == nullptr) {
        return {};
    }
    return script->GetDrawableHandler(drawable, which).FromMaybe(v8::Local<v8::Function>());
}

class ScreenHookClickEvent : public BlockableEvent {
   protected:
    // JS arg shape unchanged: (button:number, x:number, y:number).
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {api::convert::ToJS(isolate, static_cast<uint32_t>(button_)), api::convert::ToJS(isolate, pos_.x),
                api::convert::ToJS(isolate, pos_.y)};
    }

    // The handler belongs to the drawable, not to the script's listeners.
    [[nodiscard]] bool MayCall(v8::Isolate* /*isolate*/, v8::Local<v8::Function> /*fn*/) const override { return true; }

   public:
    ScreenHookClickEvent(std::shared_ptr<const drawing::Drawable> drawable, game::ClickButton button, game::Point pos)
        : drawable_(std::move(drawable)), button_(button), pos_(pos) {}

    void Execute(v8::Isolate* isolate, const std::vector<v8::Local<v8::Function>>& /*fns*/) override {
        v8::HandleScope scope(isolate);
        BlockableEvent::Execute(isolate, {DrawableHandlerFor(isolate, *drawable_, script::DrawableHandler::Click)});
    }

    static constexpr std::string_view EVENT_NAME = "ScreenHookClick";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }

   private:
    std::shared_ptr<const drawing::Drawable> drawable_;
    game::ClickButton button_;
    game::Point pos_;
};

class ScreenHookHoverEvent : public BaseEvent {
   protected:
    // JS arg shape unchanged: (x:number, y:number, entered:bool).  `entered` is
    // emitted as raw bool - documented JS API contract for the screen hook
    // hover callback, even after the bool->enum sweep of other fields.
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* isolate) const override {
        return {api::convert::ToJS(isolate, pos_.x), api::convert::ToJS(isolate, pos_.y),
                api::convert::ToJS(isolate, entered_)};
    }

    // The handler belongs to the drawable, not to the script's listeners.
    [[nodiscard]] bool MayCall(v8::Isolate* /*isolate*/, v8::Local<v8::Function> /*fn*/) const override { return true; }

   public:
    ScreenHookHoverEvent(std::shared_ptr<const drawing::Drawable> drawable, game::Point pos, bool entered)
        : drawable_(std::move(drawable)), pos_(pos), entered_(entered) {}

    void Execute(v8::Isolate* isolate, const std::vector<v8::Local<v8::Function>>& /*fns*/) override {
        v8::HandleScope scope(isolate);
        BaseEvent::Execute(isolate, {DrawableHandlerFor(isolate, *drawable_, script::DrawableHandler::Hover)});
    }

    static constexpr std::string_view EVENT_NAME = "ScreenHookHover";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }

   private:
    std::shared_ptr<const drawing::Drawable> drawable_;
    game::Point pos_;
    bool entered_;
};

// ============================================================================
// Console Evaluate Event
// ============================================================================

class EvaluateEvent : public BaseEvent {
   protected:
    std::vector<v8::Local<v8::Value>> MakeArgs(v8::Isolate* /*isolate*/) const override { return {}; }

   public:
    explicit EvaluateEvent(std::string code) : code(std::move(code)) {}
    const std::string code;

    void Execute(v8::Isolate* isolate, const std::vector<v8::Local<v8::Function>>& /*fns*/) override {
        v8::HandleScope scope(isolate);
        v8::TryCatch tryCatch(isolate);

        auto cx = isolate->GetCurrentContext();
        auto src = api::convert::ToJS(isolate, code);

        v8::ScriptOrigin origin(api::convert::ToJS(isolate, script::COMMAND_LINE_NAME));
        v8::Local<v8::Script> snippet;
        v8::Local<v8::Value> result;
        if (v8::Script::Compile(cx, src, &origin).ToLocal(&snippet) && snippet->Run(cx).ToLocal(&result)) {
            if (!result->IsUndefined()) {
                v8::String::Utf8Value resultStr(isolate, result);
                game::console::OnMessage({
                    .source = game::console::MessageSource::EvaluateResult,
                    .name = std::string{script::COMMAND_LINE_NAME},
                    .level = game::console::MessageLevel::Info,
                    .text = std::string(*resultStr, resultStr.length()),
                });
            }
        }
        if (tryCatch.HasCaught()) {
            auto message = tryCatch.Message();
            if (!message.IsEmpty()) {
                v8::String::Utf8Value errorStr(isolate, message->Get());
                game::console::OnMessage({
                    .source = game::console::MessageSource::EvaluateResult,
                    .name = std::string{script::COMMAND_LINE_NAME},
                    .level = game::console::MessageLevel::Error,
                    .text = std::string(*errorStr, errorStr.length()),
                });
            }
        }
    }

    static constexpr std::string_view EVENT_NAME = "Evaluate";
    [[nodiscard]] std::string_view Name() const override { return EVENT_NAME; }
};

}  // namespace d2bs::runtime::events
