///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::detail::debug_pause, what a debugger sees of a thread it
/// holds, with the passive types it answers in.
///
#pragma once

#include "arude/noncopyable.hpp"

#include <lauxlib.h>
#include <lua.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace arude::script::detail
{

///
/// When the debugger's own evaluation must stop. Set while it runs a script's
/// code, a condition or a getter, on a thread of its own: the count hook
/// raises an error on that thread once the deadline has passed. The
/// context's own deadline is suspended meanwhile, so this is the only limit.
///
struct evaluation_clock final
{
  std::optional<std::chrono::steady_clock::time_point> deadline; ///< Unset while nothing is evaluated.
};

///
/// One variable, as the debugger shows it.
///
struct debug_variable final
{
  std::string name;        ///< Its name, or its key as Lua would write it: [1], ["two words"].
  std::string value;       ///< Its value, written out.
  std::string type;        ///< Its type, or a bound class's name.
  int reference = 0;       ///< What variables() expands it with; 0 if nothing does.
  std::size_t indexed = 0; ///< How many of its children are the sequence 1 to n.
};

///
/// One frame of the call stack.
///
struct debug_frame final
{
  std::string name;   ///< The function's name, as far as Lua knows it.
  std::string source; ///< The chunk's name as Lua keeps it, "@" or "=" first; empty for a C function.
  int line = 0;       ///< The line running; 0 for a C function.
};

///
/// One scope of a frame: its locals, its upvalues, its globals, or what they
/// read through to.
///
struct debug_scope final
{
  std::string name;  ///< "Locals", "Upvalues", "Globals" or "Addon", or "Shared".
  int reference = 0; ///< What variables() lists it with.
};

///
/// Which children variables() lists.
///
enum class variable_filter : std::uint8_t
{
  all,     ///< Every child.
  indexed, ///< The sequence 1 to n alone.
  named    ///< Everything but that sequence.
};

///
/// What a debugger sees of a thread it holds: its frames, their variables,
/// and expressions evaluated in them. The references it hands out stay valid
/// for as long as it lives, which is one pause.
///
/// Every member is called on the context's thread, inside a protected call
/// on the held thread, which is what the frames are counted from: base is
/// the level of the first frame shown, as a protected function sees it. A
/// script's own code, such as a getter or a __tostring, runs on a thread of
/// its own, under the evaluation clock, so that it can neither stop the held
/// thread nor run for ever.
///
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): the copy members come deleted from arude::noncopyable.
class debug_pause final : public noncopyable
{
public: // Constants
  ///
  /// How long one evaluation may run.
  ///
  static constexpr auto evaluation_limit = std::chrono::milliseconds{1000};

  ///
  /// The most children a table or object shows.
  ///
  static constexpr auto max_children = std::size_t{10000};

public: // Structors / Operators
  ///
  /// Ctor. Touches nothing in Lua.
  /// \param thread The thread held.
  /// \param base The level of the first frame shown.
  /// \param clock The clock the debugger's count hook reads.
  ///
  debug_pause(lua_State& thread, int base, evaluation_clock& clock);

  ///
  /// Releases the values its references keep.
  ///
  ~debug_pause() noexcept;

  debug_pause(debug_pause&&) = delete;
  auto operator=(debug_pause&&) -> debug_pause& = delete;

public: // Accessors
  ///
  /// \return The thread held.
  ///
  [[nodiscard]] auto thread() const -> lua_State&;

  ///
  /// \return The level of the first frame shown.
  ///
  [[nodiscard]] auto base() const -> int;

public: // Methods
  ///
  /// \return The frames, innermost first.
  ///
  [[nodiscard]] auto frames() -> std::vector<debug_frame>;

  ///
  /// Lists a frame's scopes: its locals; its function's upvalues, if it has
  /// any; its environment, "Addon" for an addon's code and "Globals" for
  /// the rest; and "Shared", what the environment reads through to.
  /// \param frame A frame, counted from 0 for the innermost.
  /// \return Its scopes; none for a frame that is not there.
  ///
  [[nodiscard]] auto scopes(int frame) -> std::vector<debug_scope>;

  ///
  /// Lists what a reference stands for: a scope's variables, or a table's or
  /// an object's children. A bound object's properties are read through
  /// their getters, and a table or object with a __pairs is listed through
  /// it. Children come in order: the sequence, other numbers, names, then
  /// the rest.
  /// \param reference A reference this pause handed out.
  /// \param filter Which children.
  /// \param start How many to skip.
  /// \param count How many to list at most; 0 for all.
  /// \return The variables; none for a reference it did not hand out.
  ///
  [[nodiscard]] auto variables(int reference, variable_filter filter, std::size_t start, std::size_t count)
    -> std::vector<debug_variable>;

  ///
  /// Evaluates an expression, or runs statements, in a frame: its locals and
  /// upvalues are visible and assignable, and its globals are its own
  /// environment's, so the sandbox holds.
  /// \param frame The frame, counted from 0.
  /// \param expression The expression or statements.
  /// \return The result, its name empty; several are written out together.
  ///         Or what went wrong.
  ///
  [[nodiscard]] auto evaluate(int frame, std::string_view expression) -> std::expected<debug_variable, std::string>;

  ///
  /// Assigns a variable the value of an expression evaluated in the frame
  /// it belongs to, or the innermost frame for a child. A child is assigned
  /// as a script would assign it, so a bound object's setter runs.
  /// \param reference The reference the variable was listed under.
  /// \param name Its name, as listed.
  /// \param expression The value.
  /// \return The variable as it is now; or what went wrong.
  ///
  [[nodiscard]] auto set_variable(int reference, std::string_view name, std::string_view expression)
    -> std::expected<debug_variable, std::string>;

  ///
  /// Says whether a breakpoint's condition holds.
  /// \param frame The frame, counted from 0.
  /// \param expression The condition.
  /// \return Whether its value is neither nil nor false; or what went wrong.
  ///
  [[nodiscard]] auto is_true(int frame, std::string_view expression) -> std::expected<bool, std::string>;

  ///
  /// Writes a logpoint's message, each {expression} in it replaced by its
  /// value: a string as it is, anything else written out.
  /// \param frame The frame, counted from 0.
  /// \param message The message.
  /// \return The message written.
  ///
  [[nodiscard]] auto interpolate(int frame, std::string_view message) -> std::string;

  ///
  /// Writes out the value at an index, as variables show it.
  /// \param index Its index on the held thread.
  /// \return It, written out.
  ///
  [[nodiscard]] auto describe(int index) -> std::string;

private: // Typedefs
  ///
  /// What a reference stands for.
  ///
  enum class container_kind : std::uint8_t
  {
    locals,   ///< A frame's locals.
    upvalues, ///< A frame's function's upvalues.
    value     ///< A table or an object.
  };

  ///
  /// One reference.
  ///
  struct container final
  {
    container_kind kind = container_kind::value; ///< What it stands for.
    int level = 0;                               ///< The frame's level, for locals and upvalues.
  };

private: // Methods
  ///
  /// Makes a variable of the value on top of the held thread, which stays.
  /// \param name Its name.
  /// \return The variable, with a reference if it has children.
  ///
  [[nodiscard]] auto make_variable(std::string name) -> debug_variable;

  ///
  /// Keeps the value on top of the held thread, which stays, under a new
  /// reference.
  /// \param kind What the reference stands for.
  /// \param level The frame's level, for locals and upvalues.
  /// \return The reference.
  ///
  [[nodiscard]] auto add_container(container_kind kind, int level) -> int;

  ///
  /// Pushes the value a reference keeps.
  /// \param reference The reference.
  ///
  auto push_container_value(int reference) -> void;

  ///
  /// Calls the function below its arguments on top of the held thread, on a
  /// thread of its own and under the evaluation clock.
  /// \param arguments How many arguments are above it.
  /// \param results How many results to leave, or LUA_MULTRET for all.
  /// \return How many results it left in their place; or what went wrong,
  ///         with nothing left.
  ///
  [[nodiscard]] auto call_isolated(int arguments, int results) -> std::expected<int, std::string>;

  ///
  /// Evaluates an expression in a frame and leaves its results on the held
  /// thread.
  /// \param frame The frame, counted from 0.
  /// \param expression The expression or statements.
  /// \param results How many results to leave, or LUA_MULTRET for all.
  /// \return How many it left; or what went wrong, with nothing left.
  ///
  [[nodiscard]] auto evaluate_to_stack(int frame, std::string_view expression, int results)
    -> std::expected<int, std::string>;

  ///
  /// Lists the children of the value a reference keeps.
  /// \param reference The reference.
  /// \param filter Which children.
  /// \param start How many to skip.
  /// \param count How many at most; 0 for all.
  /// \return The children.
  ///
  [[nodiscard]] auto children(int reference, variable_filter filter, std::size_t start, std::size_t count)
    -> std::vector<debug_variable>;

  ///
  /// Assigns a child of the value a reference keeps the value on top of the
  /// held thread, which is popped.
  /// \param reference The reference.
  /// \param name The child's name, as listed.
  /// \return The child as it is now; or what went wrong.
  ///
  [[nodiscard]] auto assign_child(int reference, std::string_view name) -> std::expected<debug_variable, std::string>;

private: // Variables
  lua_State* thread_ = nullptr;
  int base_ = 0;
  evaluation_clock* clock_ = nullptr;
  std::vector<container> containers_;
  int values_ = LUA_NOREF;
};

} // namespace arude::script::detail
