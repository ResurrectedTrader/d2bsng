#include "CoreFunctions.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

#include <sqlite3.h>

#include <Windows.h>

#include <WinInet.h>
#pragma comment(lib, "wininet.lib")

#include "api/classes/io/JSDirectory.h"
#include "api/classes/scripting/JSScript.h"
#include "api/core/Convert.h"
#include "api/core/Error.h"
#include "api/core/Extract.h"
#include "api/core/Function.h"
#include "components/dde/DdeService.h"
#include "components/events/DelayedEvent.h"
#include "components/events/EventDispatch.h"
#include "components/script/ScriptEngine.h"
#include "config/AppConfig.h"
#include "config/Version.h"
#include "game/Console.h"
#include "game/GameHelpers.h"
#include "speedhack/Speedhack.h"
#include "utils/threadutils.h"
#include "utils/utils.h"

namespace d2bs::runtime::api::globals {

using namespace d2bs::runtime::api;

enum class PacketBuildResult : uint8_t {
    // The packet is in `out`.
    Built,
    // Refused with a warning and false already set.
    Refused,
    // Longer than the caller's limit; nothing was copied.
    TooLong,
    // Converting a size or value threw; its exception is pending.
    ConversionThrew,
};

// getPacket / sendPacket build the script's packet into `out`: one ArrayBuffer or TypedArray, or (size, value) pairs,
// each adding the value's low `size` bytes (1 to 4) little endian.
static PacketBuildResult BuildPacketFromArgs(const v8::FunctionCallbackInfo<v8::Value>& args, size_t maxLength,
                                             std::vector<uint8_t>& out) {
    auto* isolate = args.GetIsolate();

    if (!core::config::GetAppConfig().enableUnsupported.load()) {
        error::WarnAndReturnFalse(args, "Packet API requires EnableUnsupported = true in d2bs.ini");
        return PacketBuildResult::Refused;
    }

    if (args.Length() >= 1 && args[0]->IsObject()) {
        v8::Local<v8::Object> obj = args[0].As<v8::Object>();
        std::shared_ptr<v8::BackingStore> backingStore;
        size_t byteOffset = 0;
        size_t length = 0;

        if (obj->IsArrayBuffer()) {
            backingStore = obj.As<v8::ArrayBuffer>()->GetBackingStore();
            length = backingStore->ByteLength();
        } else if (obj->IsTypedArray()) {
            auto typedArray = obj.As<v8::TypedArray>();
            backingStore = typedArray->Buffer()->GetBackingStore();
            length = typedArray->ByteLength();
            byteOffset = typedArray->ByteOffset();
        } else {
            error::WarnAndReturnFalse(args, "invalid ArrayBuffer parameter");
            return PacketBuildResult::Refused;
        }
        if (args.Length() != 1) {
            error::WarnAndReturnFalse(args, "invalid packet format");
            return PacketBuildResult::Refused;
        }
        if (length > maxLength) {
            return PacketBuildResult::TooLong;
        }
        const auto* start = static_cast<const uint8_t*>(backingStore->Data()) + byteOffset;
        out.assign(start, start + length);
        return PacketBuildResult::Built;
    }

    if (args.Length() == 0 || args.Length() % 2 != 0) {
        error::WarnAndReturnFalse(args, "invalid packet format");
        return PacketBuildResult::Refused;
    }
    const auto context = isolate->GetCurrentContext();
    for (int32_t i = 0; i < args.Length(); i += 2) {
        // Read as a number, not ToUint32, so 1.5 or 2^32 + 1 is refused rather than wrapped to a valid size.
        double width = 0;
        if (!args[i]->NumberValue(context).To(&width)) {
            return PacketBuildResult::ConversionThrew;
        }
        if (width != 1 && width != 2 && width != 3 && width != 4) {
            error::WarnAndReturnFalse(args, "invalid packet format");
            return PacketBuildResult::Refused;
        }
        const auto size = static_cast<size_t>(width);
        if (size > maxLength - out.size()) {
            return PacketBuildResult::TooLong;
        }
        uint32_t value = 0;
        if (!args[i + 1]->Uint32Value(context).To(&value)) {
            return PacketBuildResult::ConversionThrew;
        }
        for (size_t b = 0; b < size; b++) {
            out.push_back(static_cast<uint8_t>(value >> (8 * b)));
        }
    }
    return PacketBuildResult::Built;
}

// Resolve an include path: looks in libs/ subdirectory only. A library found once is not looked up on disk again,
// since scripts include() their dependencies over and over.
// Kept by the name the script passed, for the script base it was found under: a hit skips resolving the name again.
static std::filesystem::path FindIncludePath(const std::string& relativePath) {
    static std::mutex foundMutex;
    static std::wstring foundBase;
    static std::unordered_map<std::string, std::filesystem::path> found;
    const std::wstring base = core::config::GetAppConfig().GetScriptPaths().basePath.native();
    {
        const std::scoped_lock lock(foundMutex);
        if (base != foundBase) {
            found.clear();
            foundBase = base;
        }
        if (const auto it = found.find(relativePath); it != found.end()) {
            return it->second;
        }
    }
    auto resolved = core::config::GetPathRelScript("libs/" + relativePath);
    if (resolved.empty() || !std::filesystem::exists(resolved)) {
        return {};
    }
    const std::scoped_lock lock(foundMutex);
    if (base == foundBase) {
        found.emplace(relativePath, resolved);
    }
    return resolved;
}

// Resolve a script path: direct path only (matching d2bs reference behavior)
static std::filesystem::path FindScriptPath(const std::string& relativePath) {
    auto resolved = core::config::GetPathRelScript(relativePath);
    if (!resolved.empty() && std::filesystem::exists(resolved))
        return resolved;
    return {};
}

// Shared implementation for stringToEUC and utf8ToEuc:
// Convert UTF-8 string to ANSI (system codepage) encoding.
static void ConvertToEuc(const v8::FunctionCallbackInfo<v8::Value>& args) {
    auto* isolate = args.GetIsolate();

    if (args.Length() == 0 || args[0]->IsNullOrUndefined()) {
        args.GetReturnValue().SetNull();
        return;
    }

    // Convert: UTF-8 -> wide string -> ANSI (system codepage) -> UTF-8 for V8
    std::string str = convert::ToString(isolate, args[0]);
    std::wstring wide = utils::ToWStr(str);
    std::string ansi = utils::ToStr(wide, CP_ACP);
    args.GetReturnValue().Set(convert::ToJS(isolate, ansi));
}

// setTimeout(callback, delay, ...args) / setInterval: the extra arguments go to the callback. A fraction is cut to
// whole milliseconds, and a negative or NaN delay runs at once.
static void StartTimer(const v8::FunctionCallbackInfo<v8::Value>& args, bool isRepeating) {
    auto* isolate = args.GetIsolate();
    args.GetReturnValue().SetNull();

    const std::string name = isRepeating ? "setInterval" : "setTimeout";
    if (!args[0]->IsFunction()) {
        error::ThrowError(isolate, name + ": the callback must be a function");
        return;
    }
    if (!args[1]->IsNumber()) {
        error::ThrowError(isolate,
                          name + (isRepeating ? ": the period must be a number" : ": the delay must be a number"));
        return;
    }

    auto* script = script::ScriptEngine::Instance().GetScript(isolate);
    if (!script)
        return;

    constexpr double MAX_DELAY_MS = 0x7FFFFFFF;
    const double delay = convert::To<double>(isolate, args[1]);
    const auto delayMs = static_cast<uint32_t>(delay > 0 ? std::min(delay, MAX_DELAY_MS) : 0.0);

    std::vector<v8::Global<v8::Value>> callbackArgs;
    callbackArgs.reserve(args.Length() - 2);
    for (int32_t i = 2; i < args.Length(); ++i) {
        callbackArgs.emplace_back(isolate, args[i]);
    }

    auto event = std::make_shared<events::DelayedEvent>(v8::Global<v8::Function>(isolate, args[0].As<v8::Function>()),
                                                        std::move(callbackArgs), delayMs, isRepeating);
    script->AddDelayedEvent(event);
    script->PostEvent(event, delayMs);
    args.GetReturnValue().Set(event->EventId());
}

// clearTimeout and clearInterval: a timer of either kind, of any script.
static void ClearTimer(const v8::FunctionCallbackInfo<v8::Value>& args) {
    auto* isolate = args.GetIsolate();
    args.GetReturnValue().SetNull();

    if (args[0]->IsNullOrUndefined()) {
        return;
    }
    if (!args[0]->IsNumber()) {
        error::ThrowError(isolate, "clearTimeout/clearInterval: the id must be a number");
        return;
    }

    const auto id = convert::To<uint32_t>(isolate, args[0]);
    auto* self = script::ScriptEngine::Instance().GetScript(isolate);
    if (self && self->RemoveDelayedEvent(id)) {
        return;
    }
    script::ScriptEngine::Instance().ForEachScript(
        [id](const std::shared_ptr<script::Script>& script) { script->RemoveDelayedEvent(id); });
}

void RegisterCoreFunctions(v8::Isolate* isolate, v8::Local<v8::ObjectTemplate> global) {
    /// @description Prints each argument to the console as its own Info-level message.
    /// @signature print(...args: any)
    /// @param args {any} - zero or more values; each is stringified and emitted separately
    /// @returns {null}
    function::Register(
        isolate, global, "print", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            // Identify the originating script/isolate by short name - same
            // value the per-script logger is named after; cheaper than going
            // through the logger when we're not actually logging via spdlog.
            auto* script = script::ScriptEngine::Instance().GetScript(isolate);
            std::string name = script ? script->GetName() : "js";
            const auto source = (script != nullptr && script->GetMode() == script::ScriptMode::Console)
                                    ? game::console::MessageSource::ConsolePrint
                                    : game::console::MessageSource::Print;

            // Unusual but deliberate: emit one message per argument rather than
            // joining them with a space. Matches reference/d2bs my_print
            // (JSCore.cpp:49) -
            // scripts that rely on per-arg log lines would otherwise break.
            for (int32_t i = 0; i < args.Length(); ++i) {
                if (!args[i]->IsNullOrUndefined()) {
                    game::console::OnMessage({
                        .source = source,
                        .name = name,
                        .level = game::console::MessageLevel::Info,
                        .text = convert::ToString(isolate, args[i]),
                    });
                }
            }

            args.GetReturnValue().SetNull();
        });

    /// @description Pauses the calling script for the given milliseconds while still processing its events.
    /// @signature delay(ms: number)
    /// @param ms {number} - milliseconds to wait; clamped to a minimum of 1
    /// @returns {undefined}
    function::Register(
        isolate, global, "delay", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            if (!error::CheckArgCount(args, 1, "delay")) {
                return;
            }
            auto* isolate = args.GetIsolate();

            // Clamp to at least 1ms so events are always processed
            // ToUint32 follows ECMAScript ToUint32: NaN/undefined/arrays -> 0
            uint32_t ms = std::max(convert::To<uint32_t>(isolate, args[0]), 1U);
            auto* script = script::ScriptEngine::Instance().GetScript(isolate);
            if (script) {
                // Snapshot the JS stack at this yield only when the console's
                // Stacktraces panel has this script selected (mode != Off) -
                // otherwise it's a full stack walk on every delay(). On the
                // script's own thread here, so it's synchronous, no interrupt.
                if (script->GetStackCaptureMode() != script::StackCaptureMode::Off) {
                    script->RefreshLastStackTrace();
                }
                script->ExecuteEvents(std::chrono::milliseconds(ms));
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            }
        });

    /// @description Loads and runs a libs/ script file into the current script's scope, once.
    /// @signature include(file: string)
    /// @param file {string} - path relative to the libs/ subdirectory
    /// @returns {boolean} - true on success (or if already included); false if the file is not found under libs/, fails
    /// to compile or throws (the error is reported; with the includeReturnsFalse compatibility flag off it is also
    /// rethrown), or there is no current script
    /// @throws {TypeError} - file is missing or not a string ("file must be a string")
    function::Register(
        isolate, global, "include", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            args.GetReturnValue().SetFalse();

            if (!error::CheckArgCount(args, 1, "include")) {
                return;
            }

            if (!error::CheckIsString(args, 0, "file")) {
                return;
            }

            std::string file = convert::ToString(isolate, args[0]);
            auto absPath = FindIncludePath(file);
            if (absPath.empty()) {
                return;
            }

            auto* script = script::ScriptEngine::Instance().GetScript(isolate);
            if (!script) {
                return;
            }

            args.GetReturnValue().Set(script->Include(absPath));
        });

    /// @description Reports whether a libs/ file has already been included by the current script.
    /// @signature isIncluded(file: string)
    /// @param file {string} - path relative to the libs/ subdirectory
    /// @returns {boolean} - true if the file is already included; false otherwise
    /// @throws {TypeError} - file is missing or not a string ("file must be a string")
    function::Register(
        isolate, global, "isIncluded", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            args.GetReturnValue().SetFalse();

            if (!error::CheckArgCount(args, 1, "isIncluded")) {
                return;
            }

            if (!error::CheckIsString(args, 0, "file")) {
                return;
            }

            std::string file = convert::ToString(isolate, args[0]);
            auto absPath = FindIncludePath(file);
            if (absPath.empty()) {
                return;
            }

            auto* script = script::ScriptEngine::Instance().GetScript(isolate);
            if (!script) {
                return;
            }

            args.GetReturnValue().Set(script->IsIncluded(absPath));
        });

    /// @description Starts a new independent script on its own thread, forwarding any extra arguments to it.
    /// @signature load(file: string, ...args: any)
    /// @param file {string} - script path relative to the script base path
    /// @param args {any} - optional serializable values forwarded to the new script
    /// @returns {D2BSScript|boolean|null} - the started script on success (a running copy of the same file is stopped
    /// and replaced, also when a script loads its own file); false if the file is not found or there is no current
    /// script; null if the script failed to start. Truthy and falsy as legacy d2bs's true / false.
    /// @throws {Error} - if an extra argument cannot be serialized
    function::Register(
        isolate, global, "load", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            args.GetReturnValue().SetFalse();

            if (args.Length() < 1) {
                error::ThrowError(isolate, "load requires at least 1 argument");
                return;
            }

            if (!error::CheckIsString(args, 0, "file")) {
                return;
            }

            std::string file = convert::ToString(isolate, args[0]);

            auto absPath = FindScriptPath(file);
            if (absPath.empty()) {
                script::GetLogger(isolate)->warn("load: could not find file \"{}\"", file);
                return;
            }

            auto* currentScript = script::ScriptEngine::Instance().GetScript(isolate);
            if (!currentScript) {
                return;
            }

            auto mode = currentScript->GetMode();
            if (mode == script::ScriptMode::Console) {
                mode = (game::GetGameState() == game::GameState::InGame) ? script::ScriptMode::InGame
                                                                         : script::ScriptMode::OutOfGame;
            }

            std::vector<std::vector<uint8_t>> serializedArgs;
            for (int32_t i = 1; i < args.Length(); i++) {
                v8::ValueSerializer serializer(isolate);
                serializer.WriteHeader();
                if (!serializer.WriteValue(isolate->GetCurrentContext(), args[i]).FromMaybe(false)) {
                    error::ThrowError(isolate, "Failed to serialize argument for load()");
                    return;
                }
                auto [data, size] = serializer.Release();
                serializedArgs.emplace_back(data, data + size);
                std::free(data);  // NOLINT(cppcoreguidelines-no-malloc) - V8's ValueSerializer allocates with realloc()
            }

            auto newScript = script::ScriptEngine::Instance().StartScript(absPath, mode, std::move(serializedArgs));
            if (newScript) {
                auto scriptObj = classes::JSScript::Create(isolate, newScript.get());
                args.GetReturnValue().Set(scriptObj);
            } else {
                args.GetReturnValue().SetNull();
            }
        });

    /// @description Stops the current script or all scripts, terminating execution immediately.
    /// @signature stop(current?: number | boolean)
    /// @param current {number|boolean} - the number 1 or true stops only the current script; otherwise all scripts
    /// @returns {undefined}
    function::Register(
        isolate, global, "stop", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            bool stopCurrent = false;
            if (args.Length() > 0) {
                if (args[0]->IsNumber()) {
                    stopCurrent = convert::To<int32_t>(isolate, args[0]) == 1;
                } else if (args[0]->IsBoolean()) {
                    stopCurrent = convert::To<bool>(isolate, args[0]);
                }
            }

            if (stopCurrent) {
                auto* script = script::ScriptEngine::Instance().GetScript(isolate);
                if (script) {
                    script->Stop();
                    // TerminateExecution ensures code after stop() does not run (reference returns JS_FALSE for same
                    // effect).
                    isolate->TerminateExecution();
                }
            } else {
                script::ScriptEngine::Instance().StopAllScripts();
                isolate->TerminateExecution();
            }
        });

    /// @description Returns a monotonic millisecond timestamp for timing/elapsed measurements.
    /// @signature getTickCount()
    /// @returns {number} - a monotonically increasing millisecond counter; only differences are meaningful (not
    ///                     wall-clock time)
    function::Register(
        isolate, global, "getTickCount", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            // NOTE: reference uses GetTickCount(), we use std::chrono
            auto elapsed = std::chrono::steady_clock::now().time_since_epoch();
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
            args.GetReturnValue().Set(convert::ToJS(isolate, static_cast<double>(ms)));
        });

    /// @description Sets the speedhack time multiplier affecting the game's perceived clock speed.
    /// @signature setSpeed(multiplier: number)
    /// @param multiplier {number} - speed multiplier (e.g. 1.0 = normal, 2.0 = double)
    /// @returns {undefined}
    function::Register(
        isolate, global, "setSpeed", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            if (!error::CheckArgCount(args, 1, "setSpeed")) {
                return;
            }
            const auto multiplier = convert::To<float>(args.GetIsolate(), args[0]);
            core::speedhack::SetSpeed(multiplier);
        });

    /// @description Returns the current speedhack time multiplier.
    /// @signature getSpeed()
    /// @returns {number} - the current speed multiplier
    function::Register(
        isolate, global, "getSpeed", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            args.GetReturnValue().Set(convert::ToJS(args.GetIsolate(), core::speedhack::GetSpeed()));
        });

    /// @description Returns a pseudo-random integer, uniform over [low, high] with both ends included.
    /// @signature rand(low: number, high: number)
    /// @param low {number} - lower bound
    /// @param high {number} - upper bound
    /// @returns {number} - a random integer in [low, high]; high when it is not above low; 0 if args are invalid
    function::Register(
        isolate, global, "rand", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 2 || !args[0]->IsNumber() || !args[1]->IsNumber()) {
                args.GetReturnValue().Set(0);
                return;
            }

            // Thread-safe RNG, seeded once per thread
            static thread_local std::mt19937 rng{std::random_device{}()};

            int32_t low = convert::To<int32_t>(isolate, args[0]);
            int32_t high = convert::To<int32_t>(isolate, args[1]);

            if (high > low) {
                std::uniform_int_distribution dist(low, high);
                args.GetReturnValue().Set(dist(rng));
            } else {
                args.GetReturnValue().Set(high);
            }
        });

    /// @description Returns the D2BS version string, or prints it to the console when given any argument.
    /// @signature version()
    /// @returns {string} - the version string
    /// @signature version(any: any)
    /// @param any {any} - presence (value ignored) switches to print-to-console mode
    /// @returns {boolean} - true after printing
    function::Register(
        isolate, global, "version", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1) {
                // Return version string
                args.GetReturnValue().Set(convert::ToJS(isolate, D2BS_VERSION));
                return;
            }

            // Print version with D2 color codes matching reference:
            // \xff c4=gold, c1=red, c3=blue
            std::string versionMsg = "\xff"
                                     "c4D2BS\xff"
                                     "c1 \xff"
                                     "c3" +
                                     std::string(D2BS_VERSION);
            auto* script = script::ScriptEngine::Instance().GetScript(isolate);
            const auto source = (script != nullptr && script->GetMode() == script::ScriptMode::Console)
                                    ? game::console::MessageSource::ConsolePrint
                                    : game::console::MessageSource::Print;
            game::console::OnMessage({
                .source = source,
                .name = "d2bsng",
                .level = game::console::MessageLevel::Info,
                .text = versionMsg,
            });

            args.GetReturnValue().Set(true);
        });

    /// @description No-op kept for API compatibility. On d2bs it toggled SpiderMonkey's strict option, which only added
    /// warnings for dubious code; scripts opt into ES5 strict mode with a "use strict" directive.
    /// @signature js_strict()
    /// @returns {boolean} - true
    /// @signature js_strict(value: any)
    /// @param value {any} - ignored
    /// @returns {undefined}
    function::Register(
        isolate, global, "js_strict", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            if (args.Length() == 0) {
                args.GetReturnValue().Set(true);
            }
        });

    /// @description Logs the current JavaScript call stack plus the native thread stack at Info level.
    /// @signature stacktrace()
    /// @returns {boolean} - always true
    function::Register(
        isolate, global, "stacktrace", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            v8::Local<v8::StackTrace> stackTrace =
                v8::StackTrace::CurrentStackTrace(isolate, 50, v8::StackTrace::kDetailed);

            auto logger = script::GetLogger(isolate);
            logger->info("JavaScript Stack Trace:");

            for (int32_t i = 0; i < stackTrace->GetFrameCount(); ++i) {
                v8::Local<v8::StackFrame> frame = stackTrace->GetFrame(isolate, i);
                std::string functionName = convert::ToString(isolate, frame->GetFunctionName());
                std::string scriptName = convert::ToString(isolate, frame->GetScriptName());
                int32_t lineNumber = frame->GetLineNumber();
                int32_t column = frame->GetColumn();

                if (functionName.empty()) {
                    functionName = "<anonymous>";
                }
                if (scriptName.empty()) {
                    scriptName = "<unknown>";
                }

                logger->info("  at {} ({}:{}:{})", functionName, scriptName, lineNumber, column);
            }

            logger->info("Native stack trace:\n{}", utils::threads::GetThreadStacktrace());

            args.GetReturnValue().Set(true);
        });

    /// @description Prints each argument to the console as its own Debug-level message.
    /// @signature debugLog(...args: any)
    /// @param args {any} - zero or more values; each is stringified and emitted separately
    /// @returns {undefined}
    function::Register(
        isolate, global, "debugLog", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto* script = script::ScriptEngine::Instance().GetScript(isolate);
            std::string name = script ? script->GetName() : "js";
            const auto source = (script != nullptr && script->GetMode() == script::ScriptMode::Console)
                                    ? game::console::MessageSource::ConsolePrint
                                    : game::console::MessageSource::Print;

            // One message per argument, not space-joined - matches reference/d2bs
            // my_debugLog (JSCore.cpp:307). See the print() binding above for
            // the same rationale.
            for (int32_t i = 0; i < args.Length(); ++i) {
                if (!args[i]->IsNullOrUndefined()) {
                    game::console::OnMessage({
                        .source = source,
                        .name = name,
                        .level = game::console::MessageLevel::Debug,
                        .text = convert::ToString(isolate, args[i]),
                    });
                }
            }
        });

    /// @description Returns the current thread's handle (GetCurrentThread), despite the name.
    /// @signature getThreadPriority()
    /// @returns {number} - the current thread handle as a numeric value
    function::Register(
        isolate, global, "getThreadPriority", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            // Handles are pointer-sized: use double (exact up to 2^53) to avoid truncation on x64.
            args.GetReturnValue().Set(static_cast<double>(reinterpret_cast<uintptr_t>(GetCurrentThread())));
        });

    /// @description Converts a UTF-8 string to the system ANSI codepage (CP_ACP) encoding.
    /// @signature stringToEUC(text: string)
    /// @param text {string} - the input text
    /// @returns {string|null} - the ANSI-encoded string, or null if input is missing/null/undefined
    function::Register(
        isolate, global, "stringToEUC", +[](const v8::FunctionCallbackInfo<v8::Value>& args) { ConvertToEuc(args); });

    /// @description Performs a DDE (Dynamic Data Exchange) transaction; mode 0/1/2 selects the type.
    /// @signature sendDDE(mode: number, server: string, topic?: string, item?: string, data?: string)
    /// @param mode {number} - transaction type 0/1/2 (Request retrieves data); must be an integer
    /// @param server {string} - DDE server/service name
    /// @param topic {string} - optional DDE topic
    /// @param item {string} - optional DDE item
    /// @param data {string} - optional DDE data payload
    /// @returns {string|boolean} - for a Request (mode 0), the reply, or an empty string when the server could not be
    /// reached or gave none; false for the other modes
    /// @throws {Error} - fewer than 2 arguments ("sendDDE requires at least 2 arguments"), a mode that is not an
    /// integer ("sendDDE mode must be an integer"), or DDE cannot be initialised
    function::Register(
        isolate, global, "sendDDE", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            args.GetReturnValue().SetFalse();

            if (args.Length() < 2) {
                error::ThrowError(isolate, "sendDDE requires at least 2 arguments");
                return;
            }
            if (!args[0]->IsInt32()) {
                error::ThrowError(isolate, "sendDDE mode must be an integer");
                return;
            }
            const int32_t mode = args[0].As<v8::Int32>()->Value();
            // Reference: a missing argument or one that is not a string is sent as the empty name.
            const auto stringArg = [&](int32_t index) {
                return index < args.Length() && args[index]->IsString() ? convert::ToString(isolate, args[index])
                                                                        : std::string{};
            };
            const std::string server = stringArg(1);
            const std::string topic = stringArg(2);
            const std::string item = stringArg(3);
            const std::string data = stringArg(4);

            // JS `mode` 0/1/2 maps 1:1 to the Transaction enum values; any other mode sends nothing.
            if (mode < 0 || mode > static_cast<int32_t>(dde::Transaction::Evaluate)) {
                return;
            }
            auto txn = static_cast<dde::Transaction>(mode);

            // As reference/d2bs JSCore.cpp my_sendDDE: only a failure to set DDE up throws; a failed
            // connect or transaction is logged.
            const auto result = dde::DdeService::Instance().Send(txn, server, topic, item, data);
            if (!result) {
                error::ThrowError(isolate, "DDE Failed! Check the log for the error message.");
                return;
            }
            if (txn == dde::Transaction::Request) {
                args.GetReturnValue().Set(convert::ToJS(isolate, result->value_or(std::string{})));
            }
        });

    /// @description Broadcasts a message to all other scripts, firing their "scriptmsg" listeners.
    /// @signature scriptBroadcast(...args: any)
    /// @param args {any} - one or more values forwarded to other scripts' listeners
    /// @returns {null}
    function::Register(
        isolate, global, "scriptBroadcast", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1) {
                error::ThrowError(isolate, "You must specify something to broadcast");
                return;
            }

            events::ScriptBroadcastEventDispatch(args);
            args.GetReturnValue().SetNull();
        });

    /// @description Shows the d2bs developer console window.
    /// @signature showConsole()
    /// @returns {null}
    function::Register(
        isolate, global, "showConsole", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            game::console::Show();
            args.GetReturnValue().SetNull();
        });

    /// @description Hides the d2bs developer console window.
    /// @signature hideConsole()
    /// @returns {null}
    function::Register(
        isolate, global, "hideConsole", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            game::console::Hide();
            args.GetReturnValue().SetNull();
        });

    /// @description Returns the game window handle (HWND) as a number.
    /// @signature handler()
    /// @returns {number} - the game window handle as a numeric value
    function::Register(
        isolate, global, "handler", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto hwnd = reinterpret_cast<uintptr_t>(game::GetHwnd());
            args.GetReturnValue().Set(static_cast<double>(hwnd));
        });

    /// @description Loads an MPQ archive from the given path (skipped if the path fails validation).
    /// @signature loadMpq(path: string)
    /// @param path {string} - path to the MPQ file
    /// @returns {null}
    function::Register(
        isolate, global, "loadMpq", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            args.GetReturnValue().SetNull();
            auto* isolate = args.GetIsolate();

            if (!error::CheckArgCount(args, 1, "loadMpq")) {
                return;
            }

            std::string path = convert::ToString(isolate, args[0]);
            if (core::config::IsValidPath(path)) {
                game::LoadMpq(path);
            }
        });

    /// @description Passes packets to the client as if the server had sent them (requires EnableUnsupported in
    /// d2bs.ini). The packets are queued as given: the client reads each with its own size table, so a malformed one
    /// is the script's to avoid.
    /// @signature getPacket(buffer: ArrayBuffer | TypedArray)
    /// @param buffer {ArrayBuffer|TypedArray} - one or more whole packets back to back, as the only argument
    /// @signature getPacket(...sizeValuePairs: number)
    /// @param sizeValuePairs {number} - alternating size and value entries: each size (1 to 4) is the number of bytes
    /// its value adds to the packet, little endian; the count must be even and at least 2
    /// @returns {boolean} - true when the packets were passed to the game's incoming packet queue; false outside a game
    /// (no game session, or the client is at the menu), and false with a warning when the packet API is disabled or
    /// the input is refused: a bad buffer object, a buffer with other arguments, an odd or zero pair count, a size
    /// other than 1 to 4, or an empty packet
    /// @throws {*} - whatever a size or value throws while it is converted
    function::Register(
        isolate, global, "getPacket", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            std::vector<uint8_t> packet;
            switch (BuildPacketFromArgs(args, std::numeric_limits<size_t>::max(), packet)) {
                case PacketBuildResult::Built:
                    break;
                case PacketBuildResult::ConversionThrew:
                    return;
                default:
                    args.GetReturnValue().SetFalse();
                    return;
            }
            if (packet.empty()) {
                error::WarnAndReturnFalse(args, "getPacket: the packet is empty");
                return;
            }
            args.GetReturnValue().Set(game::ReceiveGamePacket(packet));
        });

    /// @description Sends a packet to the server (requires EnableUnsupported in d2bs.ini). The packet must be 1 to
    /// 516 bytes long.
    /// @signature sendPacket(buffer: ArrayBuffer | TypedArray)
    /// @param buffer {ArrayBuffer|TypedArray} - the packet's bytes, as the only argument
    /// @signature sendPacket(...sizeValuePairs: number)
    /// @param sizeValuePairs {number} - alternating size and value entries: each size (1 to 4) is the number of bytes
    /// its value adds to the packet, little endian; the count must be even and at least 2
    /// @returns {boolean} - true when the game took the packet; false when it did not (outside a game, or a
    /// gamepacketsent listener blocked it, with no warning), and false with a warning when the packet API is disabled
    /// or the input is refused: a bad buffer object, a buffer with other arguments, an odd or zero pair count, a size
    /// other than 1 to 4, or a packet that is empty or longer than 516 bytes
    /// @throws {*} - whatever a size or value throws while it is converted
    function::Register(
        isolate, global, "sendPacket", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            std::vector<uint8_t> packet;
            switch (BuildPacketFromArgs(args, game::MAX_GAME_PACKET_SIZE, packet)) {
                case PacketBuildResult::Built:
                    break;
                case PacketBuildResult::TooLong:
                    packet.clear();
                    break;
                case PacketBuildResult::ConversionThrew:
                    return;
                default:
                    args.GetReturnValue().SetFalse();
                    return;
            }
            if (packet.empty()) {
                error::WarnAndReturnFalse(
                    args, std::format("sendPacket: a packet must be 1 to {} bytes", game::MAX_GAME_PACKET_SIZE));
                return;
            }
            args.GetReturnValue().Set(game::SendGamePacket(packet));
        });

    /// @description Returns the machine's public IP via a blocking HTTP request to api.ipify.org.
    /// @signature getIP()
    /// @returns {string} - the public IP address, or an empty string on failure
    function::Register(
        isolate, global, "getIP", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            HINTERNET hInternet = InternetOpenA("d2bs", INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
            if (!hInternet) {
                args.GetReturnValue().Set(convert::ToJS(isolate, ""));
                return;
            }

            HINTERNET hUrl = InternetOpenUrlA(hInternet, "http://api.ipify.org", nullptr, 0, INTERNET_FLAG_RELOAD, 0);
            if (!hUrl) {
                InternetCloseHandle(hInternet);
                args.GetReturnValue().Set(convert::ToJS(isolate, ""));
                return;
            }

            std::array<char, 64> buffer = {};
            DWORD bytesRead = 0;
            InternetReadFile(hUrl, buffer.data(), static_cast<DWORD>(buffer.size()) - 1, &bytesRead);
            buffer.at(bytesRead) = '\0';

            InternetCloseHandle(hUrl);
            InternetCloseHandle(hInternet);

            args.GetReturnValue().Set(convert::ToJS(isolate, std::string(buffer.data())));
        });

    /// @description Sends a low-level mouse click to the game window at the given screen coordinates.
    /// @signature sendClick(x: number, y: number)
    /// @param x {number} - screen x coordinate
    /// @param y {number} - screen y coordinate
    /// @returns {null}
    function::Register(
        isolate, global, "sendClick", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            if (!error::CheckArgCount(args, 2, "sendClick")) {
                return;
            }

            auto p = extract::Point(args, 0).value_or(game::Point::Zero);
            // Port owns the full sequence - timing, mouse-down/up ordering,
            // and any port-specific ceremony (see src/<port>/game for impl).
            game::SendClick(p);
            args.GetReturnValue().SetNull();
        });

    /// @description Sends a low-level keypress (virtual key code) to the game window.
    /// @signature sendKey(key: number)
    /// @param key {number} - virtual key code
    /// @returns {null}
    function::Register(
        isolate, global, "sendKey", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (!error::CheckArgCount(args, 1, "sendKey")) {
                return;
            }

            uint32_t key = convert::To<uint32_t>(isolate, args[0]);
            // Port owns the full sequence - key-down/up pair, any prompt
            // juggling, and any port-specific timing (see src/<port>/game).
            game::SendKey(key);
            args.GetReturnValue().SetNull();
        });

    /// @description Converts a UTF-8 string to the system ANSI codepage (CP_ACP) encoding (same as stringToEUC).
    /// @signature utf8ToEuc(text: string)
    /// @param text {string} - the input text
    /// @returns {string|null} - the ANSI-encoded string, or null if input is missing/null/undefined
    function::Register(
        isolate, global, "utf8ToEuc", +[](const v8::FunctionCallbackInfo<v8::Value>& args) { ConvertToEuc(args); });

    /// @description Returns the SQLite library version string.
    /// @signature sqlite_version()
    /// @returns {string} - the SQLite version string (e.g. "3.x.y")
    function::Register(
        isolate, global, "sqlite_version", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            args.GetReturnValue().Set(convert::ToJS(isolate, sqlite3_libversion()));
        });

    /// @description Returns the number of bytes of memory currently in use by SQLite.
    /// @signature sqlite_memusage()
    /// @returns {number} - bytes of memory currently allocated by SQLite
    function::Register(
        isolate, global, "sqlite_memusage", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            args.GetReturnValue().Set(convert::ToJS(isolate, static_cast<double>(sqlite3_memory_used())));
        });

    /// @description Opens (creating if needed) a directory relative to the script base path.
    /// @signature dopen(path: string)
    /// @param path {string} - directory path relative to the script base path
    /// @returns {Folder} - a Folder handle for the opened/created directory
    /// @throws {Error} - if the path is invalid, or the directory cannot be created (e.g. parent does not exist)
    function::Register(
        isolate, global, "dopen", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();

            if (!error::CheckArgCount(args, 1, "dopen")) {
                return;
            }

            if (!args[0]->IsString()) {
                error::ThrowTypeError(isolate, "dopen() requires a string path argument");
                return;
            }

            std::string path = convert::ToString(isolate, args[0]);

            auto fullPath = core::config::GetPathRelScript(path);
            if (fullPath.empty()) {
                auto msg = "Invalid path: " + path;
                error::ThrowError(isolate, msg);
                return;
            }

            // Attempt to create the directory (like _wmkdir in reference).
            // create_directory fails if parent doesn't exist, matching reference ENOENT behavior.
            std::error_code ec;
            std::filesystem::create_directory(fullPath, ec);
            if (ec) {
                auto msg = "Couldn't get directory " + path + ", path '" + fullPath.string() + "' not found";
                error::ThrowError(isolate, msg);
                return;
            }

            auto dirObj = classes::JSDirectory::CreateInstance(isolate, context, std::filesystem::path(path));
            if (dirObj.IsEmpty())
                return;
            args.GetReturnValue().Set(dirObj);
        });

    /// @description Looks up a single running Script by the given selector.
    /// @signature getScript()
    /// @signature getScript(current: boolean)
    /// @param current {boolean} - true selects the current script; false selects the first script
    /// @signature getScript(threadId: number)
    /// @param threadId {number} - native thread ID to match
    /// @signature getScript(path: string)
    /// @param path {string} - script path/name to match (slashes normalized to backslashes)
    /// @returns {D2BSScript|null} - the selected script, or null if none is found
    function::Register(
        isolate, global, "getScript", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto& engine = script::ScriptEngine::Instance();

            args.GetReturnValue().SetNull();

            std::shared_ptr<script::Script> targetScript;

            if (args.Length() == 0) {
                // No arguments: return first script
                auto scripts = engine.GetAllScripts();
                if (!scripts.empty()) {
                    targetScript = scripts[0];
                }
            } else if (args[0]->IsBoolean()) {
                if (args[0]->BooleanValue(isolate)) {
                    // true: return current script (same-thread, wrap in shared_ptr is not needed)
                    auto* current = engine.GetScript(isolate);
                    if (current) {
                        auto scriptObj = classes::JSScript::Create(isolate, current);
                        if (!scriptObj.IsEmpty()) {
                            args.GetReturnValue().Set(scriptObj);
                        }
                    }
                    return;
                }
                // false: return first script in list
                auto scripts = engine.GetAllScripts();
                if (!scripts.empty()) {
                    targetScript = scripts.front();
                }
            } else if (args[0]->IsNumber()) {
                // Number: find by native thread ID
                auto targetId = convert::To<uint32_t>(isolate, args[0]);
                for (auto& script : engine.GetAllScripts()) {
                    if (script->GetNativeThreadId() == targetId) {
                        targetScript = script;
                        break;
                    }
                }
            } else if (args[0]->IsString()) {
                // String: find by path/name (convert / to \ for Windows)
                std::string pathStr = convert::ToString(isolate, args[0]);
                std::ranges::replace(pathStr, '/', '\\');
                targetScript = engine.GetScriptByPath(std::filesystem::path(pathStr));
            }

            if (targetScript) {
                auto scriptObj = classes::JSScript::Create(isolate, targetScript.get());
                if (!scriptObj.IsEmpty()) {
                    args.GetReturnValue().Set(scriptObj);
                }
            }
        });

    /// @description Returns an array of Script objects, one for every currently running script.
    /// @signature getScripts()
    /// @returns {D2BSScript[]} - array of all running script objects
    function::Register(
        isolate, global, "getScripts", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();
            auto context = isolate->GetCurrentContext();
            auto& engine = script::ScriptEngine::Instance();

            auto scripts = engine.GetAllScripts();
            auto array = v8::Array::New(isolate, static_cast<int32_t>(scripts.size()));

            uint32_t index = 0;
            for (auto& script : scripts) {
                auto scriptObj = classes::JSScript::Create(isolate, script.get());
                if (!scriptObj.IsEmpty()) {
                    array->Set(context, index++, scriptObj).Check();
                }
            }

            args.GetReturnValue().Set(array);
        });

    /// @description Schedules a callback to run once after a delay on the calling script. A fractional delay is cut
    /// to whole milliseconds; a negative or NaN delay runs the callback at once.
    /// @signature setTimeout(callback: function, ms: number, ...args: any)
    /// @param callback {function} - the function to invoke after the delay
    /// @callback callback(...args) - invoked with the extra arguments given to setTimeout; return value ignored
    /// @param ms {number} - delay in milliseconds before the callback runs
    /// @param args {any} - zero or more values passed on to the callback
    /// @returns {number} - the timer ID for use with clearTimeout
    /// @throws {Error} - if the callback is not a function, or the delay is missing or not a number
    function::Register(
        isolate, global, "setTimeout",
        +[](const v8::FunctionCallbackInfo<v8::Value>& args) { StartTimer(args, /*isRepeating=*/false); });

    /// @description Cancels a timer created by setTimeout or setInterval, by its ID. Any script's timer can be
    /// cancelled.
    /// @signature clearTimeout(id?: number|null)
    /// @param id {number|null} - the timer ID returned by setTimeout or setInterval; null or undefined does nothing
    /// @returns {null}
    /// @throws {Error} - if the ID is neither a number nor null or undefined
    function::Register(
        isolate, global, "clearTimeout", +[](const v8::FunctionCallbackInfo<v8::Value>& args) { ClearTimer(args); });

    /// @description Schedules a callback to run repeatedly on the calling script until the timer is cleared or the
    /// script ends. A period of 0 (or a negative or NaN one) repeats every millisecond. A call never starts while the
    /// previous one is still running (for example inside delay()), and periods missed meanwhile give one call.
    /// @signature setInterval(callback: function, ms: number, ...args: any)
    /// @param callback {function} - the function to invoke on each interval
    /// @callback callback(...args) - invoked with the extra arguments given to setInterval; return value ignored
    /// @param ms {number} - interval in milliseconds between invocations
    /// @param args {any} - zero or more values passed on to the callback
    /// @returns {number} - the timer ID for use with clearInterval
    /// @throws {Error} - if the callback is not a function, or the period is missing or not a number
    function::Register(
        isolate, global, "setInterval",
        +[](const v8::FunctionCallbackInfo<v8::Value>& args) { StartTimer(args, /*isRepeating=*/true); });

    /// @description Cancels a timer created by setInterval or setTimeout, by its ID. Any script's timer can be
    /// cancelled.
    /// @signature clearInterval(id?: number|null)
    /// @param id {number|null} - the timer ID returned by setInterval or setTimeout; null or undefined does nothing
    /// @returns {null}
    /// @throws {Error} - if the ID is neither a number nor null or undefined
    function::Register(
        isolate, global, "clearInterval", +[](const v8::FunctionCallbackInfo<v8::Value>& args) { ClearTimer(args); });

    /// @description Cancels every timer of the calling script, including an interval whose callback is running.
    /// @signature clearAllTimers()
    /// @returns {number} - how many timers were cancelled
    function::Register(
        isolate, global, "clearAllTimers", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* script = script::ScriptEngine::Instance().GetScript(args.GetIsolate());
            args.GetReturnValue().Set(script ? script->ClearAllDelayedEvents() : 0U);
        });

    /// @description Registers an event handler for a named event on the calling script. A function already listening
    /// to that event is not added again, so it runs once per event and one removeEventListener() call removes it.
    /// @signature addEventListener(eventName: string, callback: function)
    /// @param eventName {string} - the event name to listen for (non-empty)
    /// @param callback {function} - the handler to invoke when the event fires; its arguments depend on the event name
    ///                              (see the events documentation)
    /// @returns {undefined}
    /// @throws {Error} - if the event name is empty
    function::Register(
        isolate, global, "addEventListener", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            // Reference: silently no-ops if args are missing/wrong type (no JS_ReportError)
            if (args.Length() < 2 || !args[0]->IsString() || !args[1]->IsFunction()) {
                return;
            }

            std::string eventName = convert::ToString(isolate, args[0]);

            if (eventName.empty()) {
                error::ThrowError(isolate, "Event name is invalid!");
                return;
            }

            auto* script = script::ScriptEngine::Instance().GetScript(isolate);
            if (!script)
                return;

            script->RegisterEvent(eventName, args[1].As<v8::Function>());
        });

    /// @description Unregisters an event handler for a named event on the calling script.
    /// @signature removeEventListener(eventName: string, callback: function)
    /// @param eventName {string} - the event name (non-empty)
    /// @param callback {function} - the same handler reference passed to addEventListener
    /// @returns {undefined}
    /// @throws {Error} - if the event name is empty
    function::Register(
        isolate, global, "removeEventListener", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            // Reference: silently no-ops if args are missing/wrong type (no JS_ReportError)
            if (args.Length() < 2 || !args[0]->IsString() || !args[1]->IsFunction()) {
                return;
            }

            std::string eventName = convert::ToString(isolate, args[0]);

            if (eventName.empty()) {
                error::ThrowError(isolate, "Event name is invalid!");
                return;
            }

            auto* script = script::ScriptEngine::Instance().GetScript(isolate);
            if (!script)
                return;

            script->UnregisterEvent(eventName, args[1].As<v8::Function>());
        });

    /// @description Removes all registered handlers for a single named event on the calling script.
    /// @signature clearEvent(eventName: string)
    /// @param eventName {string} - the event whose handlers should all be removed
    /// @returns {undefined}
    function::Register(
        isolate, global, "clearEvent", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* isolate = args.GetIsolate();

            if (args.Length() < 1 || !args[0]->IsString()) {
                return;
            }

            std::string eventName = convert::ToString(isolate, args[0]);

            auto* script = script::ScriptEngine::Instance().GetScript(isolate);
            if (!script)
                return;

            script->ClearEvent(eventName);
        });

    /// @description Removes all registered event handlers (for every event name) on the calling script. Timers keep
    /// running: they stop with clearTimeout(), clearInterval(), clearAllTimers() or the end of their script.
    /// @signature clearAllEvents()
    /// @returns {undefined}
    function::Register(
        isolate, global, "clearAllEvents", +[](const v8::FunctionCallbackInfo<v8::Value>& args) {
            auto* script = script::ScriptEngine::Instance().GetScript(args.GetIsolate());
            if (!script)
                return;

            script->ClearAllEvents();
        });
}

}  // namespace d2bs::runtime::api::globals
