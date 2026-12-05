///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::sqlite::statement, one compiled SQL statement, and the concepts
/// naming what it binds and reads: bindable_c and readable_c.
///
#pragma once

#include "arude/pimpl_owner.hpp"
#include "arude/sqlite/sqlite_error.hpp"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <ranges>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// Only befriended here, to build a statement; the full type is in
// arude/sqlite/database.hpp, which includes this header.
namespace arude::sqlite
{

class database;

} // namespace arude::sqlite

namespace arude::sqlite::detail
{

///
/// Whether T is a std::optional.
/// \tparam T The type to test.
///
template<typename T>
inline constexpr auto is_optional_v = false;

///
/// \see is_optional_v
/// \tparam T The optional's value type.
///
template<typename T>
inline constexpr auto is_optional_v<std::optional<T>> = true;

///
/// An integer type SQLite's 64-bit INTEGER can stand for, range checked.
/// Every integer type std::in_range takes: not bool, which is handled on its
/// own, and not the character types, whose values are characters rather than
/// numbers.
///
/// \tparam T The type to test.
///
template<typename T>
concept integer_c = std::integral<T> &&
                    !std::same_as<T, bool> &&
                    !std::same_as<T, char> &&
                    !std::same_as<T, wchar_t> &&
                    !std::same_as<T, char8_t> &&
                    !std::same_as<T, char16_t> &&
                    !std::same_as<T, char32_t>;

///
/// A floating point type SQLite's REAL, a double, stands for. long double is
/// left out because it would not survive the trip.
///
/// \tparam T The type to test.
///
template<typename T>
concept real_c = std::same_as<T, float> || std::same_as<T, double>;

///
/// Contiguous bytes, bound as a BLOB.
/// \tparam T The type to test.
///
template<typename T>
concept byte_range_c = std::ranges::contiguous_range<T> &&
                       std::ranges::sized_range<T> &&
                       std::same_as<std::remove_cv_t<std::ranges::range_value_t<T>>, std::byte>;

///
/// A value statement::bind() takes, other than a std::optional of one.
/// \tparam T The type to test, without cv or reference.
///
template<typename T>
concept bindable_value_c = std::same_as<T, bool> ||
                           integer_c<T> ||
                           real_c<T> ||
                           std::same_as<T, std::nullptr_t> ||
                           std::same_as<T, std::nullopt_t> ||
                           std::convertible_to<const T&, std::string_view> ||
                           byte_range_c<const T>;

///
/// A type statement::get() reads, other than a std::optional of one.
/// \tparam T The type to test.
///
template<typename T>
concept readable_value_c = std::same_as<T, bool> ||
                           integer_c<T> ||
                           real_c<T> ||
                           std::same_as<T, std::string> ||
                           std::same_as<T, std::vector<std::byte>>;

} // namespace arude::sqlite::detail

namespace arude::sqlite
{

///
/// A value statement::bind() takes, and the SQLite type it is bound as.
///
/// | C++ | SQLite |
/// | --- | ------ |
/// | bool | INTEGER, 0 or 1 |
/// | an integer type other than the character types | INTEGER; std::uint64_t above INT64_MAX does not fit |
/// | float, double | REAL |
/// | anything convertible to std::string_view | TEXT; a null const char* is NULL |
/// | a contiguous range of std::byte | BLOB |
/// | std::nullptr_t, std::nullopt_t | NULL |
/// | std::optional of any of the above | the value, or NULL |
///
/// \tparam T The type to test; cv and reference are ignored.
///
template<typename T>
concept bindable_c = detail::bindable_value_c<std::remove_cvref_t<T>> ||
                     (detail::is_optional_v<std::remove_cvref_t<T>> &&
                      detail::bindable_value_c<typename std::remove_cvref_t<T>::value_type>);

///
/// A type statement::get() reads a column as, and the SQLite types it accepts.
///
/// | C++ | SQLite |
/// | --- | ------ |
/// | bool | INTEGER, 0 or 1 |
/// | an integer type other than the character types | INTEGER, in the type's range |
/// | float, double | REAL or INTEGER |
/// | std::string | TEXT |
/// | std::vector<std::byte> | BLOB |
/// | std::optional of any of the above | NULL as well |
///
/// SQLite is dynamically typed, and will convert between these on request;
/// this does not. A column holding a value of another type, or NULL for a type
/// that is not an optional, is reported rather than converted.
///
/// \tparam T The type to test.
///
template<typename T>
concept readable_c =
  detail::readable_value_c<T> || (detail::is_optional_v<T> && detail::readable_value_c<typename T::value_type>);

///
/// One compiled SQL statement, made by database::prepare().
///
/// Parameters are bound by index, counted from 1 as in SQL's ?1, or by name,
/// with its prefix, as in ":name". A binding stays until it is replaced or
/// cleared, so a statement can be run again with only what changed rebound.
/// Columns are counted from 0, as SQLite counts them.
///
/// A statement that changes rows runs through execute(), which also readies
/// it to run again. One that returns rows is stepped, a row at a time, and
/// reset() before it runs again:
///
/// ```cpp
/// auto query = db.prepare("SELECT name, email FROM person WHERE age >= :age");
/// query.bind(":age", 18);
/// while(query.step())
/// {
///   const auto name = query.get<std::string>(0);
///   const auto email = query.get<std::optional<std::string>>(1); // NULL becomes std::nullopt.
/// }
/// query.reset();
/// ```
///
/// Must not outlive the database it was prepared on. A moved-from statement
/// may only be destroyed or assigned to.
///
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): the copy members come deleted from arude::noncopyable.
class statement final : private pimpl_owner<statement>
{
  friend database;

public: // Typedefs
  ///
  /// The implementation, defined in src/sqlite; incomplete everywhere else.
  ///
  class impl_t;

public: // Structors / Operators
  ///
  /// Finalises the statement.
  ///
  ~statement();

  ///
  /// Takes over other's statement; other may then only be destroyed or
  /// assigned to.
  ///
  /// \param other The statement to move from.
  ///
  statement(statement&& other) noexcept;

  ///
  /// Finalises this statement and takes over other's.
  ///
  /// \param other The statement to move from.
  /// \return This statement.
  ///
  auto operator=(statement&& other) noexcept -> statement&;

public: // Accessors
  ///
  /// Returns the SQL the statement was prepared from.
  /// \return The text, valid as long as the statement is.
  ///
  [[nodiscard]] auto sql() const -> std::string_view;

  ///
  /// Returns how many parameters the statement has.
  /// \return The largest parameter index, which is the count unless the SQL
  ///         skips numbers, as "?1, ?3" does.
  ///
  [[nodiscard]] auto parameter_count() const -> int;

  ///
  /// Returns the index of a named parameter.
  ///
  /// \param name The name with its prefix, as in ":name", "@name" or "$name".
  /// \param loc The caller, reported by an exception.
  /// \return The index, from 1.
  /// \throws exception_t sqlite_error::out_of_range if the statement has no
  ///         parameter of that name.
  ///
  [[nodiscard]] auto
  parameter_index(std::string_view name, std::source_location loc = std::source_location::current()) const -> int;

  ///
  /// Returns how many columns a row of the statement has.
  /// \return The count, 0 for a statement that returns no rows.
  ///
  [[nodiscard]] auto column_count() const -> int;

  ///
  /// Returns a column's name, as the statement's AS clause or the table gives it.
  ///
  /// \param column The column, from 0.
  /// \param loc The caller, reported by an exception.
  /// \return The name.
  /// \throws exception_t sqlite_error::out_of_range if column is not one of
  ///         the statement's.
  ///
  [[nodiscard]] auto column_name(int column, std::source_location loc = std::source_location::current()) const
    -> std::string;

  ///
  /// Returns the index of the column of a given name.
  ///
  /// \param name The name, as column_name() gives it, matched exactly. Where
  ///        two columns share it, the first.
  /// \param loc The caller, reported by an exception.
  /// \return The column, from 0.
  /// \throws exception_t sqlite_error::out_of_range if no column has that name.
  ///
  [[nodiscard]] auto
  column_index(std::string_view name, std::source_location loc = std::source_location::current()) const -> int;

  ///
  /// Reports whether step() has a row ready to read.
  /// \return True between a step() that returned true and the next step(),
  ///         reset() or execute().
  ///
  [[nodiscard]] auto has_row() const -> bool;

  ///
  /// Reports whether a column of the current row is NULL.
  ///
  /// \param column The column, from 0.
  /// \param loc The caller, reported by an exception.
  /// \return Whether it is NULL.
  /// \throws exception_t sqlite_error::misuse if there is no current row, or
  ///         sqlite_error::out_of_range if column is not one of the statement's.
  ///
  [[nodiscard]] auto is_null(int column, std::source_location loc = std::source_location::current()) const -> bool;

  ///
  /// Reports whether the column of a given name is NULL in the current row.
  ///
  /// \param name The column's name, as column_index() takes it.
  /// \param loc The caller, reported by an exception.
  /// \return Whether it is NULL.
  /// \throws exception_t As column_index() and the overload by index do.
  ///
  [[nodiscard]] auto is_null(std::string_view name, std::source_location loc = std::source_location::current()) const
    -> bool;

  ///
  /// Reads a column of the current row.
  ///
  /// \tparam T The type to read it as; readable_c says which types take which
  ///         values.
  /// \param column The column, from 0.
  /// \param loc The caller, reported by an exception.
  /// \return The value.
  /// \throws exception_t sqlite_error::misuse if there is no current row,
  ///         sqlite_error::out_of_range if column is not one of the
  ///         statement's or its value does not fit T, sqlite_error::null_value
  ///         if it is NULL and T is not an optional, or
  ///         sqlite_error::type_mismatch if it holds another type.
  ///
  template<readable_c T>
  [[nodiscard]] auto get(int column, std::source_location loc = std::source_location::current()) const -> T;

  ///
  /// Reads the column of a given name from the current row.
  ///
  /// \tparam T The type to read it as, as the overload by index takes it.
  /// \param name The column's name, as column_index() takes it.
  /// \param loc The caller, reported by an exception.
  /// \return The value.
  /// \throws exception_t As column_index() and the overload by index do.
  ///
  template<readable_c T>
  [[nodiscard]] auto get(std::string_view name, std::source_location loc = std::source_location::current()) const -> T;

  ///
  /// Reads every column of the current row, in order.
  ///
  /// \tparam Ts The type of each column, as get() takes them.
  /// \param loc The caller, reported by an exception.
  /// \return The values.
  /// \throws exception_t sqlite_error::type_mismatch if the statement does not
  ///         return exactly one column per type, and whatever get() throws.
  ///
  template<readable_c... Ts>
  [[nodiscard]] auto row(std::source_location loc = std::source_location::current()) const -> std::tuple<Ts...>;

public: // Methods
  ///
  /// Binds a value to a parameter, replacing what was bound to it before.
  /// The value is copied, so it need not outlive the call.
  ///
  /// \param index The parameter, from 1.
  /// \param value The value; bindable_c says which types bind as what.
  /// \param loc The caller, reported by an exception.
  /// \return This statement, to bind the next.
  /// \throws exception_t sqlite_error::out_of_range if index is not one of
  ///         the statement's, or value does not fit a 64-bit integer.
  ///
  auto bind(int index, const bindable_c auto& value, std::source_location loc = std::source_location::current())
    -> statement&;

  ///
  /// Binds a value to a named parameter, replacing what was bound to it before.
  ///
  /// \param name The parameter, with its prefix, as in ":name".
  /// \param value The value, as the overload by index takes it.
  /// \param loc The caller, reported by an exception.
  /// \return This statement, to bind the next.
  /// \throws exception_t sqlite_error::out_of_range if the statement has no
  ///         parameter of that name, or value does not fit a 64-bit integer.
  ///
  auto
  bind(std::string_view name, const bindable_c auto& value, std::source_location loc = std::source_location::current())
    -> statement&;

  ///
  /// Runs the statement to its next row.
  ///
  /// \param loc The caller, reported by an exception.
  /// \return True with a row ready to read, false once there are no more.
  ///         The statement then needs a reset() to run again.
  /// \throws exception_t With the error SQLite reports, or
  ///         sqlite_error::misuse if the statement had already finished.
  ///
  [[nodiscard]] auto step(std::source_location loc = std::source_location::current()) -> bool;

  ///
  /// Runs a statement that returns no rows to completion, and resets it so it
  /// can run again. Its bindings are kept. Reset whether or not it succeeds.
  ///
  /// \param loc The caller, reported by an exception.
  /// \return How many rows an INSERT, UPDATE or DELETE changed. For any
  ///         other statement SQLite leaves the count where the last of those
  ///         left it, so it means nothing there.
  /// \throws exception_t With the error SQLite reports, or
  ///         sqlite_error::misuse if the statement returns rows, which step()
  ///         is for.
  ///
  auto execute(std::source_location loc = std::source_location::current()) -> std::size_t;

  ///
  /// Readies the statement to run again from the start. Bindings are kept.
  ///
  /// \param loc The caller, reported by an exception.
  /// \return This statement.
  /// \throws exception_t With the error SQLite reports for the run that was
  ///         reset, if it failed.
  ///
  auto reset(std::source_location loc = std::source_location::current()) -> statement&;

  ///
  /// Sets every parameter back to NULL.
  ///
  /// \param loc The caller, reported by an exception.
  /// \return This statement.
  /// \throws exception_t With the error SQLite reports.
  ///
  auto clear_bindings(std::source_location loc = std::source_location::current()) -> statement&;

private: // Structors
  ///
  /// Takes over a compiled statement.
  /// \param impl The statement.
  ///
  explicit statement(std::unique_ptr<impl_t> impl);

private: // Methods
  ///
  /// Binds an INTEGER.
  ///
  /// \param index The parameter, from 1.
  /// \param value The value.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t As bind() does.
  ///
  auto bind_integer(int index, std::int64_t value, std::source_location loc) -> void;

  ///
  /// Binds a REAL.
  ///
  /// \param index The parameter, from 1.
  /// \param value The value.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t As bind() does.
  ///
  auto bind_real(int index, double value, std::source_location loc) -> void;

  ///
  /// Binds TEXT, copying it.
  ///
  /// \param index The parameter, from 1.
  /// \param value The text, in UTF-8. Not retained.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t As bind() does.
  ///
  auto bind_text(int index, std::string_view value, std::source_location loc) -> void;

  ///
  /// Binds a BLOB, copying it.
  ///
  /// \param index The parameter, from 1.
  /// \param value The bytes. Not retained.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t As bind() does.
  ///
  auto bind_blob(int index, std::span<const std::byte> value, std::source_location loc) -> void;

  ///
  /// Binds NULL.
  ///
  /// \param index The parameter, from 1.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t As bind() does.
  ///
  auto bind_null(int index, std::source_location loc) -> void;

  ///
  /// Reads an INTEGER column of the current row.
  ///
  /// \param column The column, from 0.
  /// \param loc The caller, reported by an exception.
  /// \return The value.
  /// \throws exception_t As get() does.
  ///
  [[nodiscard]] auto integer_at(int column, std::source_location loc) const -> std::int64_t;

  ///
  /// Reads a REAL or INTEGER column of the current row.
  ///
  /// \param column The column, from 0.
  /// \param loc The caller, reported by an exception.
  /// \return The value.
  /// \throws exception_t As get() does.
  ///
  [[nodiscard]] auto real_at(int column, std::source_location loc) const -> double;

  ///
  /// Reads a TEXT column of the current row.
  ///
  /// \param column The column, from 0.
  /// \param loc The caller, reported by an exception.
  /// \return The text, every byte of it, embedded NULs included.
  /// \throws exception_t As get() does.
  ///
  [[nodiscard]] auto text_at(int column, std::source_location loc) const -> std::string;

  ///
  /// Reads a BLOB column of the current row.
  ///
  /// \param column The column, from 0.
  /// \param loc The caller, reported by an exception.
  /// \return The bytes.
  /// \throws exception_t As get() does.
  ///
  [[nodiscard]] auto blob_at(int column, std::source_location loc) const -> std::vector<std::byte>;
};

///
///
template<readable_c T>
auto statement::get(const int column, const std::source_location loc) const -> T
{
  if constexpr(detail::is_optional_v<T>)
  {
    if(is_null(column, loc))
    {
      return std::nullopt;
    }
    return get<typename T::value_type>(column, loc);
  }
  else if constexpr(std::same_as<T, bool>)
  {
    const auto value = integer_at(column, loc);
    if(value != 0 && value != 1)
    {
      throw exception_t{
        std::format("arude::sqlite: column {} holds {}, which is not a bool.", column, value),
        sqlite_error::out_of_range,
        loc};
    }
    return value == 1;
  }
  else if constexpr(detail::integer_c<T>)
  {
    const auto value = integer_at(column, loc);
    if(!std::in_range<T>(value))
    {
      throw exception_t{
        std::format("arude::sqlite: column {} holds {}, which does not fit the type asked for.", column, value),
        sqlite_error::out_of_range,
        loc};
    }
    return static_cast<T>(value);
  }
  else if constexpr(detail::real_c<T>)
  {
    return static_cast<T>(real_at(column, loc));
  }
  else if constexpr(std::same_as<T, std::string>)
  {
    return text_at(column, loc);
  }
  else
  {
    return blob_at(column, loc);
  }
}

///
///
template<readable_c T>
auto statement::get(const std::string_view name, const std::source_location loc) const -> T
{
  return get<T>(column_index(name, loc), loc);
}

///
///
template<readable_c... Ts>
auto statement::row(const std::source_location loc) const -> std::tuple<Ts...>
{
  static constexpr auto expected = static_cast<int>(sizeof...(Ts));
  if(column_count() != expected)
  {
    throw exception_t{
      std::format(
        "arude::sqlite: a row of {} column(s) was read into {} value(s) from '{}'.", column_count(), expected, sql()),
      sqlite_error::type_mismatch,
      loc};
  }
  return [&]<std::size_t... Columns>([[maybe_unused]] std::index_sequence<Columns...> columns) -> std::tuple<Ts...>
  { return std::tuple<Ts...>{get<Ts>(static_cast<int>(Columns), loc)...}; }(std::index_sequence_for<Ts...>{});
}

///
///
auto statement::bind(const int index, const bindable_c auto& value, const std::source_location loc) -> statement&
{
  using value_t = std::remove_cvref_t<decltype(value)>;
  if constexpr(detail::is_optional_v<value_t>)
  {
    if(value.has_value())
    {
      return bind(index, *value, loc);
    }
    bind_null(index, loc);
  }
  else if constexpr(std::same_as<value_t, std::nullptr_t> || std::same_as<value_t, std::nullopt_t>)
  {
    bind_null(index, loc);
  }
  else if constexpr(std::same_as<value_t, bool>)
  {
    bind_integer(index, value ? 1 : 0, loc);
  }
  else if constexpr(detail::integer_c<value_t>)
  {
    if(!std::in_range<std::int64_t>(value))
    {
      throw exception_t{
        std::format("arude::sqlite: {} does not fit a 64-bit integer, for parameter {}.", value, index),
        sqlite_error::out_of_range,
        loc};
    }
    bind_integer(index, static_cast<std::int64_t>(value), loc);
  }
  else if constexpr(detail::real_c<value_t>)
  {
    bind_real(index, static_cast<double>(value), loc);
  }
  else if constexpr(std::is_pointer_v<value_t>)
  {
    // A pointer that converts to std::string_view is a C string, and a null
    // one is no string at all; std::string_view would read through it.
    if(value == nullptr)
    {
      bind_null(index, loc);
    }
    else
    {
      bind_text(index, std::string_view{value}, loc);
    }
  }
  else if constexpr(std::convertible_to<const value_t&, std::string_view>)
  {
    bind_text(index, std::string_view{value}, loc);
  }
  else
  {
    bind_blob(index, std::as_bytes(std::span{value}), loc);
  }
  return *this;
}

///
///
auto statement::bind(const std::string_view name, const bindable_c auto& value, const std::source_location loc)
  -> statement&
{
  return bind(parameter_index(name, loc), value, loc);
}

} // namespace arude::sqlite
