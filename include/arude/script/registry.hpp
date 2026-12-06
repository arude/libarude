///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::registry, which records everything bound into a context,
/// and the types it records it in: arude::script::element_kind,
/// arude::script::parameter, arude::script::deprecation,
/// arude::script::descriptor and arude::script::deprecated_use.
///
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <vector>

namespace arude::script
{

///
/// What a bound element is.
///
enum class element_kind : std::uint8_t
{
  module,      ///< A table of bound elements, such as player.
  function,    ///< A function in a module.
  property,    ///< A value read, and perhaps written, through C++ on each use.
  value,       ///< A value copied into Lua once: a constant, or an enumerator.
  enumeration, ///< A table of enumerator names to their values.
  aggregate,   ///< A C++ struct that crosses as a table, copied both ways.
  type,        ///< A C++ class that crosses as userdata.
  field,       ///< A field of an aggregate, or a property of a type.
  method,      ///< A member function of a type.
  signal       ///< A signal in a module's sigs, which scripts connect callbacks to.
};

///
/// One parameter of a bound function.
///
struct parameter final
{
  ///
  /// The name given with .params(), or empty.
  ///
  std::string name;

  ///
  /// The type, as Lua Language Server annotations spell it: "number",
  /// "string?", "player.track_info".
  ///
  std::string type;
};

///
/// When a deprecated element goes away, and what to use instead.
///
struct deprecation final
{
  ///
  /// The API level at which the element is removed.
  ///
  int removed_at = 0;

  ///
  /// What to use instead, such as "player.seek_to"; may be empty.
  ///
  std::string replacement;
};

///
/// Everything recorded about one bound element. It is never consulted while
/// scripts run: it feeds the generated Lua Language Server stubs, the API
/// documentation and, later, the remote interface.
///
struct descriptor final
{
  ///
  /// The full path from the global scope, such as "player.seek"; a member of
  /// a type is named after the type's path, "player.track.title".
  ///
  std::string path;

  ///
  /// What the element is.
  ///
  element_kind kind = element_kind::value;

  ///
  /// The type of a property, value or field, as annotations spell it; empty
  /// for the other kinds.
  ///
  std::string type;

  ///
  /// The value of a value, written as Lua source, such as "3" or "\"v1\"";
  /// empty for the other kinds.
  ///
  std::string literal;

  ///
  /// The parameters of a function or method, without the object of a method.
  ///
  std::vector<parameter> parameters;

  ///
  /// Whether a function or method takes any number of further arguments.
  ///
  bool variadic = false;

  ///
  /// The types of what a function or method returns, in order; empty for
  /// none.
  ///
  std::vector<std::string> results;

  ///
  /// Whether a property or field can be written from Lua.
  ///
  bool writable = false;

  ///
  /// The text given with .doc(), or empty.
  ///
  std::string doc;

  ///
  /// The C++ type behind an aggregate or type, as arude::type_name() spells
  /// it, or empty.
  ///
  std::string cpp_type;

  ///
  /// Set by .deprecated().
  ///
  std::optional<deprecation> deprecated;
};

///
/// One deprecated element that was used, with where it was first used.
///
struct deprecated_use final
{
  ///
  /// The element's path, such as "player.seek".
  ///
  std::string path;

  ///
  /// The API level at which it is removed.
  ///
  int removed_at = 0;

  ///
  /// Where a script used it first, as "file:line", or empty if that is not
  /// known.
  ///
  std::string where;
};

///
/// Everything bound into a context, in the order it was bound.
///
/// The binding builders of arude/script/bind.hpp fill it. It holds no Lua
/// and is read by C++ alone: arude::script::lua_stubs() writes the Lua
/// Language Server stubs from it.
///
/// Not thread-safe; it belongs to the context's thread.
///
class registry final
{
public: // Methods
  ///
  /// Records an element.
  /// \param element The element.
  /// \param loc The caller, reported by an exception.
  /// \return The element as recorded. The reference stays valid as long as
  ///         the registry.
  /// \throws exception_t script_error::invalid_path if an element of that
  ///         path is recorded already.
  ///
  auto add(descriptor element, std::source_location loc = std::source_location::current()) -> descriptor&;

  ///
  /// Looks up an element.
  /// \param path The element's path.
  /// \return The element, or nullptr if none has that path.
  ///
  [[nodiscard]] auto find(std::string_view path) -> descriptor*;

  ///
  /// Looks up an element, in a registry that cannot be changed.
  /// \param path The element's path.
  /// \return The element, or nullptr if none has that path.
  ///
  [[nodiscard]] auto find(std::string_view path) const -> const descriptor*;

  ///
  /// Returns every element, in the order they were recorded.
  /// \return The elements.
  ///
  [[nodiscard]] auto elements() const -> const std::deque<descriptor>&;

  ///
  /// Notes which Lua name a C++ type was bound under, with .type<T>(),
  /// .aggregate<T>() or .enumeration<E>().
  /// \param cpp_type The C++ type, as arude::type_name() spells it.
  /// \param lua_name The path it was bound under.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t script_error::invalid_path if the C++ type is bound
  ///         already.
  ///
  auto bind_type(std::string cpp_type, std::string lua_name, std::source_location loc = std::source_location::current())
    -> void;

  ///
  /// Looks up the Lua name of a bound C++ type.
  /// \param cpp_type The C++ type, as arude::type_name() spells it.
  /// \return The path it was bound under, or nothing if it is not bound.
  ///
  [[nodiscard]] auto lua_name(std::string_view cpp_type) const -> std::optional<std::string_view>;

  ///
  /// Notes that a script used a deprecated element. Only the first use of
  /// each element is kept.
  /// \param path The element's path.
  /// \param removed_at The API level at which it is removed.
  /// \param where Where the script used it, as "file:line"; may be empty.
  /// \return Whether this was the first use, which is the one to warn about.
  ///
  auto note_deprecated_use(std::string_view path, int removed_at, std::string where) -> bool;

  ///
  /// Returns the deprecated elements scripts have used, in the order of their
  /// first use.
  /// \return The uses.
  ///
  [[nodiscard]] auto deprecated_uses() const -> const std::vector<deprecated_use>&;

private: // Variables
  std::deque<descriptor> elements_;
  std::map<std::string, descriptor*, std::less<>> by_path_;
  std::map<std::string, std::string, std::less<>> lua_names_;
  std::vector<deprecated_use> deprecated_uses_;
};

} // namespace arude::script
