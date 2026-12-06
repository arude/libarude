///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::detail::debugger, the Debug Adapter Protocol behind
/// arude::script::debug_session.
///
#pragma once

#include "arude/detail/move_only_function.hpp"
#include "script/debug/debug_pause.hpp"
#include "script/detail/debug_hook.hpp"

#include <json/value.h>
#include <lauxlib.h>
#include <lua.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <expected>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace arude::script::detail
{

///
/// The Debug Adapter Protocol, spoken for one client: what a context it is
/// attached to tells it, and the requests the client sends.
///
/// Two threads meet here. The client's requests arrive through receive() on
/// the transport's thread, which answers what needs no Lua at once. A
/// breakpoint stops the context's own thread inside Lua's hook, where it
/// waits for the requests that need Lua, such as stackTrace and evaluate,
/// and answers them, until one tells it to go on. Messages go out through
/// the send function from either thread, one at a time, never after close().
///
class debugger final : public debug_hook
{
public: // Typedefs
  ///
  /// Sends one message, the JSON text without its framing.
  ///
  using send_t = arude::detail::move_only_function_t<void(std::string message)>;

public: // Structors
  ///
  /// Ctor.
  /// \param send Where messages go.
  ///
  explicit debugger(send_t send);

public: // Methods
  ///
  /// Takes one request from the client. Call it from one thread at a time,
  /// never the context's.
  /// \param message The JSON text, without its framing.
  ///
  auto receive(std::string_view message) -> void;

  ///
  /// Ends the session: nothing more is sent, and a thread held at a
  /// breakpoint goes on. It can then be detached at leisure.
  ///
  auto close() -> void;

private: // Typedefs
  ///
  /// How a step that is under way ends.
  ///
  enum class step_mode : std::uint8_t
  {
    none, ///< No step is under way.
    in,   ///< At the next line anywhere.
    over, ///< At the next line in the same function or the one it returns to.
    out   ///< At the next line in the function it returns to.
  };

  ///
  /// One breakpoint, as the client set it.
  ///
  struct breakpoint final
  {
    int id = 0;                ///< What the client knows it by.
    int line = 0;              ///< Its line.
    std::string condition;     ///< Stops only where this holds; empty for always.
    std::string hit_condition; ///< Stops only on the hits this allows, such as ">= 3"; empty for every hit.
    std::string log_message;   ///< Logs this rather than stopping, if set.
    std::uint64_t hits = 0;    ///< How often its condition has held.
  };

  ///
  /// A step under way.
  ///
  struct step_state final
  {
    step_mode mode = step_mode::none; ///< How it ends.
    lua_State* thread = nullptr;      ///< The thread it began on.
    int thread_ref = LUA_NOREF;       ///< What keeps that thread alive, unless it is the main thread.
    int depth = 0;                    ///< How many frames that thread had.
    std::uint64_t calls = 0;          ///< The context's outermost calls when it began.
  };

  ///
  /// Work done in a protected call on a held thread.
  ///
  using protected_work_t = std::function<void(lua_State& state)>;

private: // Virtuals
  ///
  /// \copydoc debug_hook::do_events
  ///
  [[nodiscard]] auto do_events() const -> int override;

  ///
  /// \copydoc debug_hook::do_event
  ///
  auto do_event(lua_State& state, lua_Debug& debug) -> void override;

  ///
  /// \copydoc debug_hook::do_error
  ///
  auto do_error(lua_State& state) -> void override;

  ///
  /// \copydoc debug_hook::do_output
  ///
  auto do_output(std::string_view channel, std::string_view message) -> void override;

private: // Methods
  ///
  /// Decides whether to stop at a line, and stops.
  /// \param state The thread.
  /// \param debug What the hook was given.
  ///
  auto on_line(lua_State& state, lua_Debug& debug) -> void;

  ///
  /// Checks the breakpoints at a line: their conditions and hit counts, and
  /// the logpoints' messages, which are sent.
  /// \param state The thread.
  /// \param debug What the hook was given.
  /// \return The breakpoints to stop for; none to go on.
  ///
  [[nodiscard]] auto check_breakpoints(lua_State& state, lua_Debug& debug) -> std::vector<int>;

  ///
  /// \param path A file, as setBreakpoints keys it.
  /// \param line A line in it.
  /// \return Copies of the breakpoints set there.
  ///
  [[nodiscard]] auto breakpoints_at(const std::string& path, int line) -> std::vector<breakpoint>;

  ///
  /// Says whether a breakpoint's condition holds in the innermost frame. One
  /// that fails holds, and says why on the debug console.
  /// \param pause The pause.
  /// \param condition The condition.
  /// \return Whether to go on checking the breakpoint.
  ///
  [[nodiscard]] auto condition_holds(debug_pause& pause, const std::string& condition) -> bool;

  ///
  /// Counts a hit of a breakpoint.
  /// \param path Its file, as setBreakpoints keys it.
  /// \param id The breakpoint.
  /// \return Its hits so far, this one included.
  ///
  [[nodiscard]] auto count_hit(const std::string& path, int id) -> std::uint64_t;

  ///
  /// \param state The thread running a line.
  /// \return Whether the step under way ends there. A step that cannot end
  ///         any more, because the call it began in has returned, is dropped.
  ///
  [[nodiscard]] auto step_ends(lua_State& state) -> bool;

  ///
  /// Begins a step, inside a protected call on the held thread.
  /// \param pause The pause.
  /// \param mode How it ends.
  ///
  auto begin_step(const debug_pause& pause, step_mode mode) -> void;

  ///
  /// Drops the step under way, if there is one.
  /// \param state A thread of the context.
  ///
  auto end_step(lua_State& state) -> void;

  ///
  /// Holds a thread, telling the client, and answers its requests until one
  /// says to go on.
  /// \param state The thread.
  /// \param base The level of its first frame, inside a protected call.
  /// \param reason Why: "breakpoint", "step", "pause" or "exception".
  /// \param text What the client shows, such as an error's message.
  /// \param hit_breakpoints The breakpoints it stopped for.
  ///
  auto stop(
    lua_State& state,
    int base,
    std::string_view reason,
    const std::string& text,
    const std::vector<int>& hit_breakpoints) -> void;

  ///
  /// Answers a request that needs the held thread.
  /// \param pause The pause.
  /// \param request The request.
  ///
  auto answer_held(debug_pause& pause, const Json::Value& request) -> void;

  ///
  /// Answers stackTrace.
  /// \param pause The pause.
  /// \param state The held thread.
  /// \param arguments The request's arguments.
  /// \return The response's body.
  ///
  [[nodiscard]] auto stack_trace_body(debug_pause& pause, lua_State& state, const Json::Value& arguments)
    -> Json::Value;

  ///
  /// Answers continue, next, stepIn or stepOut, beginning the step asked
  /// for; the caller then lets the thread go on.
  /// \param pause The pause.
  /// \param command The request's command.
  /// \return The response's body.
  ///
  [[nodiscard]] auto go_on(const debug_pause& pause, std::string_view command) -> Json::Value;

  ///
  /// Answers setBreakpoints.
  /// \param request The request.
  ///
  auto set_breakpoints(const Json::Value& request) -> void;

  ///
  /// Answers disconnect: every breakpoint goes, and a held thread goes on.
  /// \param request The request.
  ///
  auto disconnect(const Json::Value& request) -> void;

  ///
  /// Finds the file on disk a chunk came from, on the context's thread.
  /// \param state A thread of the context.
  /// \param source The chunk's name, as Lua keeps it.
  /// \return The file's path, as setBreakpoints keys it; empty if it came
  ///         from none.
  ///
  [[nodiscard]] auto path_of_chunk(lua_State& state, std::string_view source) -> std::string;

  ///
  /// \param state A thread of the context.
  /// \param source A chunk's name, as Lua keeps it.
  /// \return The protocol's Source for it.
  ///
  [[nodiscard]] auto source_of(lua_State& state, std::string_view source) -> Json::Value;

  ///
  /// Sends a successful response.
  /// \param request The request answered.
  /// \param body The response's body.
  ///
  auto respond(const Json::Value& request, Json::Value body) -> void;

  ///
  /// Sends a failed response.
  /// \param request The request answered.
  /// \param message Why it failed.
  ///
  auto fail(const Json::Value& request, std::string_view message) -> void;

  ///
  /// Sends an event.
  /// \param name The event.
  /// \param body Its body.
  ///
  auto emit(std::string_view name, Json::Value body) -> void;

  ///
  /// Sends a message, numbered, unless the session has ended.
  /// \param message The message, without its seq.
  ///
  auto send_message(Json::Value message) -> void;

  ///
  /// Runs work in a protected call on a thread, through detail::protect(),
  /// so that an error in it, such as running out of memory, cannot escape
  /// into the script.
  /// \param state The thread.
  /// \param work The work.
  /// \return Whether it ran through; the error's message if not.
  ///
  [[nodiscard]] static auto protect(lua_State& state, protected_work_t work) -> std::expected<void, std::string>;

private: // Variables
  send_t send_;
  std::mutex send_mutex_;
  std::int64_t sequence_ = 0;
  std::atomic<bool> closed_{false};

  std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<Json::Value> held_requests_;
  bool held_ = false;
  bool resume_ = false;
  std::map<std::string, std::vector<breakpoint>, std::less<>> breakpoints_;
  int next_breakpoint_ = 1;

  std::atomic<bool> has_breakpoints_{false};
  std::atomic<bool> break_on_error_{false};
  std::atomic<bool> pause_requested_{false};
  std::atomic<bool> stepping_{false};
  std::atomic<bool> paths_stale_{false};

  // The context's thread alone.
  bool busy_ = false;
  evaluation_clock clock_;
  step_state step_;
  std::map<std::string, std::string, std::less<>> chunk_paths_;
};

} // namespace arude::script::detail
