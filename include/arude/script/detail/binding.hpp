///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The compiled half of arude/script/bind.hpp: what its templates call that
/// needs no template, and so lives in src/script/detail/binding.cpp. Not for
/// use outside bind.hpp.
///
#pragma once

#include "arude/detail/move_only_function.hpp"
#include "arude/exec/joining_scope.hpp"
#include "arude/script/detail/mailbox.hpp"
#include "arude/script/registry.hpp"
#include "arude/script/vfs.hpp"
#include "arude/sigslot/scoped_connection.hpp"

#include <lauxlib.h>
#include <lua.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace arude::script::detail
{

///
/// Work to run in protected mode, given the state and its data.
///
using protected_body_t = void (*)(lua_State& state, void* data);

///
/// Returns the registry of the context that owns a state.
/// \param state A state a context opened.
/// \return The context's registry.
///
[[nodiscard]] auto registry_of(lua_State& state) -> registry&;

///
/// Runs work in protected mode, so that a Lua error inside it, running out of
/// memory included, becomes an exception rather than ending the process.
/// What the work leaves on the stack is dropped.
/// \param state The state.
/// \param body The work.
/// \param data What the work is given.
/// \param loc The caller, reported by an exception.
/// \throws exception_t script_error::memory or script_error::runtime for a
///         Lua error. A C++ exception the work throws is thrown again here,
///         after the protected call has ended.
///
auto run_protected(lua_State& state, protected_body_t body, void* data, std::source_location loc) -> void;

///
/// Runs a callable in protected mode; see run_protected().
/// \param state The state.
/// \param body The callable, given the state.
/// \param loc The caller, reported by an exception.
///
auto protect(lua_State& state, auto&& body, std::source_location loc) -> void;

///
/// Turns the exception being handled into one LuaBridge3 raises as a Lua
/// error: Lua's own errors pass unchanged, and anything else becomes a
/// std::runtime_error holding its arude::exception_report(). Call it only
/// from inside a catch block.
///
[[noreturn]] auto rethrow_for_lua() -> void;

///
/// Says whether a name can be a member of a module: a Lua name, which is
/// letters, digits and "_", not starting with a digit, and not a reserved
/// word.
/// \param name The name.
/// \return Whether it can.
///
[[nodiscard]] auto is_valid_name(std::string_view name) -> bool;

///
/// Writes a string as a Lua string literal, in double quotes, which Lua reads
/// back as the same bytes. Quotes, backslashes and control characters are
/// escaped; every other byte, UTF-8 included, is written as it is.
/// \param text The string.
/// \return The literal.
///
[[nodiscard]] auto lua_string_literal(std::string_view text) -> std::string;

///
/// Pushes the set of read-only tables: a table whose keys are every table
/// rawset() must refuse, created the first time. The context hands it to the
/// prelude, which adds what it freezes; every module is in it from its start.
/// \param state The state.
///
auto push_frozen_set(lua_State& state) -> void;

///
/// Pushes the internal table, created the first time: where C++ and the
/// embedded Lua hand each other what scripts must not reach, such as the
/// function that creates a bound signal. Scripts never see it.
/// \param state The state.
///
auto push_internal_table(lua_State& state) -> void;

///
/// Pushes a module, creating it and every module above it that does not exist
/// yet. A module is an empty, read-only table: reading a member finds it, or
/// calls its getter if it is a property; writing calls a property's setter
/// and is refused otherwise; pairs() lists the members with their values.
/// \param state The state.
/// \param path The module's path, with "." between the parts.
/// \throws exception_t script_error::invalid_path if a part is not a valid
///         name, or names something that is not a module.
///
auto push_module(lua_State& state, std::string_view path) -> void;

///
/// Pushes a new read-only table, which is a module that nothing holds yet.
/// \param state The state.
/// \param path What the table is called in messages.
///
auto push_sealed_table(lua_State& state, std::string_view path) -> void;

///
/// Pushes the table holding a module's plain members. Writing to it adds a
/// member without the checks add_member() makes; for the prelude, which adds
/// the parts of arude written in Lua.
/// \param state The state.
/// \param module Where the module is on the stack.
///
auto push_module_values(lua_State& state, int module) -> void;

///
/// Adds a member to a module, popping its value.
/// \param state The state, with the value on top.
/// \param module Where the module is on the stack.
/// \param name The member's name.
/// \param check_name Whether the name must be a Lua name; an enumerator, which
///        scripts may index with a string, need not be.
/// \throws exception_t script_error::invalid_path if the name is not valid,
///         or taken.
///
auto add_member(lua_State& state, int module, std::string_view name, bool check_name = true) -> void;

///
/// Adds a property to a module, popping its getter and, if it is writable,
/// its setter above it.
/// \param state The state, with the getter, and the setter if any, on top.
/// \param module Where the module is on the stack.
/// \param name The property's name.
/// \param writable Whether a setter is there.
/// \throws exception_t As add_member() does.
///
auto add_property(lua_State& state, int module, std::string_view name, bool writable) -> void;

///
/// Pushes a lua_CFunction wrapped so that what it throws becomes a Lua error,
/// as rethrow_for_lua() describes.
/// \param state The state.
/// \param function The function.
///
auto push_guarded(lua_State& state, lua_CFunction function) -> void;

///
/// Makes a member of a module warn on its first use that it is deprecated,
/// and note the use in the registry. The member's descriptor must carry the
/// deprecation already.
/// \param state The state.
/// \param module Where the module is on the stack.
/// \param name The member's name: a function or a property.
/// \param path The member's path.
///
auto deprecate_member(lua_State& state, int module, std::string_view name, std::string_view path) -> void;

///
/// Notes the use of a deprecated element and, on its first use, warns about
/// it. For the members of a type, whose functions cannot be wrapped later.
/// \param state The calling state.
/// \param path The element's path; its descriptor carries the deprecation.
///
auto note_deprecated_use(lua_State& state, std::string_view path) -> void;

///
/// Makes a function of a module check one of its arguments before the call:
/// that it is a virtual path the function may use as asked.
/// \param state The state.
/// \param module Where the module is on the stack.
/// \param name The function's name.
/// \param index The argument's position, from 1.
/// \param mode What the function uses the path for.
/// \throws exception_t script_error::invalid_path if the member is not a
///         function.
///
auto check_path_argument(lua_State& state, int module, std::string_view name, int index, access mode) -> void;

///
/// Pushes the hidden table bound types are registered in. Scripts never see
/// it; they meet bound types only as the objects functions return.
/// \param state The state.
///
auto push_type_table(lua_State& state) -> void;

///
/// Applies .params() to a descriptor: each name may carry a type after ": ",
/// which replaces the one read from the signature, and "..." marks a function
/// that takes any number of further arguments.
/// \param element The descriptor.
/// \param names The names.
/// \throws exception_t script_error::invalid_path if there are more names
///         than parameters, other than "...", or a name is not valid.
///
auto apply_params(descriptor& element, const std::vector<std::string_view>& names) -> void;

///
/// Pushes the error object a function returning a std::expected returns as
/// its second result: a table with code and message, which tostring() turns
/// into the message.
/// \param state The state.
/// \param code The error's name, such as "not_found".
/// \param message Readable text.
///
auto push_error(lua_State& state, std::string_view code, std::string_view message) -> void;

///
/// The Lua side of a bound signal or query, as the builder made it.
///
struct bound_signal final
{
  std::string path;        ///< The signal's path, as "player.sigs.closing".
  int deliver = LUA_NOREF; ///< The registry reference to its deliver function.
  std::string result_name; ///< What callbacks return, as annotations spell it; empty for nothing.
};

///
/// Logs, on the channel arude.script, that something failed with the
/// exception being handled.
/// \param what What failed, as "The answer to player.sigs.closing".
///
auto log_failure(std::string_view what) -> void;

///
/// Creates the Lua side of a bound signal: the signal object, added to the
/// module's sigs, and its deliver function, kept in the registry.
/// \param state The state.
/// \param module_path The path of the module the signal is bound in.
/// \param name The signal's name in the module's sigs.
/// \param push_emit Pushes what sig:emit() calls; empty for a signal scripts
///        cannot emit.
/// \param loc The binding's caller, reported by an exception.
/// \return The registry reference to the deliver function.
/// \throws exception_t script_error::invalid_path if the name is taken.
///
[[nodiscard]] auto create_bound_signal(
  lua_State& state,
  std::string_view module_path,
  std::string_view name,
  const std::function<void(lua_State&)>& push_emit,
  std::source_location loc) -> int;

///
/// Calls into Lua on the context's thread, under its time limit as run()
/// runs a chunk, and in protected mode. Never throws: a failure, running over
/// the time limit included, is reported through the context instead.
/// \param state The state.
/// \param where What is called, for the report, as "The delivery of
///        player.sigs.closing".
/// \param body The work, given the state.
/// \return Whether it finished without failing.
///
auto call_isolated(lua_State& state, std::string_view where, const std::function<void(lua_State&)>& body) -> bool;

///
/// Calls the Lua callbacks of a bound signal, on the context's thread and
/// under its time limit, as run() runs a chunk. Never throws: a failure of
/// the delivery itself, such as running over the time limit, is reported
/// through the context, as a failing callback is.
/// \param state The state.
/// \param deliver The registry reference create_bound_signal() returned.
/// \param path The signal's path, for the report.
/// \param push_arguments Pushes the signal's arguments, and returns how many.
/// \param before Asked before each callback; the delivery stops once it says
///        no. nullptr calls them all. Not const, since Lua holds it as a
///        void*; it is never changed.
/// \param after Handed each callback's result, which is on top of the stack.
///        nullptr drops them. Not const, for the same reason.
///
auto deliver_signal(
  lua_State& state,
  int deliver,
  std::string_view path,
  const std::function<int(lua_State&)>& push_arguments,
  std::function<bool()>* before,
  std::function<void(lua_State&)>* after) -> void;

///
/// Marks a bound signal deprecated: connecting to it notes the use, which
/// warns the first time.
/// \param state The state.
/// \param module_path The path of the module the signal is bound in.
/// \param name The signal's name in the module's sigs.
/// \param loc The binding's caller, reported by an exception.
///
auto deprecate_signal(lua_State& state, std::string_view module_path, std::string_view name, std::source_location loc)
  -> void;

///
/// Reports a script failure the context isolated, through the context.
/// \param state The state.
/// \param where What failed, as "A callback of player.sigs.closing".
/// \param message Why.
///
auto report_failure(lua_State& state, std::string_view where, std::string_view message) -> void;

///
/// Keeps a connection until the context goes, before its state is closed.
/// \param state The state.
/// \param connection The connection.
///
auto keep_connection(lua_State& state, sigslot::scoped_connection connection) -> void;

///
/// Returns the scope the work bound functions start runs in.
/// \param state The state of a context.
/// \return The scope, which the context stops and joins as it goes.
///
[[nodiscard]] auto operation_scope(lua_State& state) -> exec::joining_scope&;

///
/// Creates an arude.operation, leaving it on the stack. Must be called from a
/// C function Lua called, which a Lua error may leave.
/// \param state The state.
/// \return The registry reference to the function that completes it.
///
[[nodiscard]] auto create_operation(lua_State& state) -> int;

///
/// Pushes what an operation completed with, and returns how many values.
///
using push_results_t = arude::detail::move_only_function_t<int(lua_State&)>;

///
/// Completes an arude.operation from any thread: the completion is posted to
/// the context's thread, where the tasks awaiting it carry on. Dropped once
/// the context has gone.
///
class operation_completer final
{
public: // Structors
  ///
  /// Ctor.
  /// \param state The state the operation is in.
  /// \param complete The registry reference create_operation() returned.
  ///
  operation_completer(lua_State& state, int complete);

public: // Methods
  ///
  /// Completes the operation with results.
  /// \param push Pushes them, on the context's thread.
  ///
  auto succeed(push_results_t push) const -> void;

  ///
  /// Completes the operation with an error, which awaiting raises.
  /// \param message The error.
  ///
  auto fail(std::string message) const -> void;

private: // Methods
  ///
  /// Posts the completion.
  /// \param ok Whether the operation succeeded.
  /// \param push Pushes its results, or its error.
  ///
  auto post(bool ok, push_results_t push) const -> void;

private: // Variables
  std::weak_ptr<mailbox> mailbox_;
  int complete_;
};

///
/// Where an emission of a bound signal is delivered.
///
enum class signal_route : std::uint8_t
{
  direct, ///< At once, on the calling thread, which is the context's.
  post,   ///< Through the context's mailbox.
  refuse  ///< Not at all: a waiting emission on the GUI thread, logged.
};

///
/// Decides where an emission of a bound signal is delivered, and logs one it
/// refuses.
/// \param box The context's mailbox.
/// \param waits Whether the sender waits for the callbacks.
/// \param path The signal's path, for the log.
/// \return The route.
///
[[nodiscard]] auto route_emission(const mailbox& box, bool waits, std::string_view path) -> signal_route;

///
/// Logs that a waiting sender gave up on the Lua callbacks of a signal.
/// \param path The signal's path.
/// \param limit How long it waited.
///
auto note_signal_timeout(std::string_view path, std::chrono::milliseconds limit) -> void;

///
/// What a waiting sender and the delivery on the context's thread share: the
/// delivery says when it is done, and the sender says when it stopped waiting.
///
class signal_wait final
{
public: // Methods
  ///
  /// Waits until finish(), or until the limit has passed; in that case the
  /// delivery is told to call no further callbacks.
  /// \param limit How long, or std::nullopt to wait however long it takes.
  /// \return Whether finish() came in time.
  ///
  [[nodiscard]] auto wait(std::optional<std::chrono::milliseconds> limit) -> bool;

  ///
  /// \return Whether the sender has stopped waiting.
  ///
  [[nodiscard]] auto expired() const -> bool;

  ///
  /// Says the delivery is done, or will not happen.
  ///
  auto finish() -> void;

private: // Variables
  mutable std::mutex mutex_;
  std::condition_variable finished_;
  bool done_ = false;
  bool expired_ = false;
};

///
/// Finishes a signal_wait when it goes, so a delivery that is dropped before
/// it runs, by a context going away, releases its sender at once.
///
class wait_finisher final
{
public: // Structors / Operators
  ///
  /// Ctor.
  /// \param wait What to finish.
  ///
  explicit wait_finisher(std::shared_ptr<signal_wait> wait);

  ///
  /// Move ctor; the moved-from finisher finishes nothing.
  ///
  wait_finisher(wait_finisher&&) noexcept = default;

  ///
  /// Not copyable: it would finish twice.
  ///
  wait_finisher(const wait_finisher&) = delete;

  ///
  /// Dtor, finishing the wait.
  ///
  ~wait_finisher();

  ///
  /// Not move-assignable: nothing needs it.
  ///
  auto operator=(wait_finisher&&) -> wait_finisher& = delete;

  ///
  /// Not copyable.
  ///
  auto operator=(const wait_finisher&) -> wait_finisher& = delete;

private: // Variables
  std::shared_ptr<signal_wait> wait_;
};

///
///
auto protect(lua_State& state, auto&& body, const std::source_location loc) -> void
{
  using body_t = std::remove_reference_t<decltype(body)>;
  run_protected(
    state,
    [](lua_State& protected_state, void* const data) -> void { (*static_cast<body_t*>(data))(protected_state); },
    static_cast<void*>(&body),
    loc);
}

} // namespace arude::script::detail
