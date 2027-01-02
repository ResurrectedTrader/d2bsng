#pragma once

#include <memory>
#include <string_view>

namespace spdlog {
class logger;
}  // namespace spdlog
namespace v8 {
class Function;
class Isolate;
template <class T>
class Local;
class TryCatch;
}  // namespace v8

namespace d2bs::runtime::script {

/// Returns the per-script logger for isolate (or the current isolate if null). Falls back to a shared "js" logger
/// outside a script context.
std::shared_ptr<spdlog::logger> GetLogger(v8::Isolate* isolate = nullptr);

/// Reports an uncaught exception from a callback run for isolate's script (an event handler or a timer) the same way as
/// an uncaught error in the script body: logged with its file and line, and QuitOnError applies
/// (reference/d2bs/ScriptEngine.cpp reportError).
void ReportHandlerException(v8::Isolate* isolate, v8::TryCatch& tryCatch);

/// Whether isolate's script still has fn as a listener of the event and has not been told to stop.
bool IsListening(v8::Isolate* isolate, std::string_view eventName, v8::Local<v8::Function> fn);

}  // namespace d2bs::runtime::script
