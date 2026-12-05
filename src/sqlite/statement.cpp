///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/sqlite/statement.hpp"

#include "arude/pimpl_owner.hpp"
#include "arude/sqlite/sqlite_error.hpp"
#include "sqlite/detail/impl.hpp"

#include <SQLiteCpp/Column.h>
#include <SQLiteCpp/Statement.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace arude::sqlite
{
namespace
{

///
/// Checks that a column of the current row can be read.
///
/// \param compiled The statement.
/// \param column The column, from 0.
/// \param loc The caller, reported by an exception.
/// \throws exception_t sqlite_error::misuse if there is no current row, or
///         sqlite_error::out_of_range if column is not one of the statement's.
///
auto check_readable(const SQLite::Statement& compiled, const int column, const std::source_location loc) -> void
{
  if(!compiled.hasRow())
  {
    throw exception_t{
      std::format(
        "arude::sqlite: column {} read with no row from '{}'; step() to one first.", column, compiled.getQuery()),
      sqlite_error::misuse,
      loc};
  }
  if(column < 0 || column >= compiled.getColumnCount())
  {
    throw exception_t{
      std::format(
        "arude::sqlite: column {} read from '{}', which has {} column(s).",
        column,
        compiled.getQuery(),
        compiled.getColumnCount()),
      sqlite_error::out_of_range,
      loc};
  }
}

///
/// Reads a column of the current row that is to hold a value, not NULL.
///
/// \param compiled The statement.
/// \param column The column, from 0.
/// \param loc The caller, reported by an exception.
/// \return The column.
/// \throws exception_t As check_readable() does, or sqlite_error::null_value
///         if the column is NULL.
///
auto non_null_column(const SQLite::Statement& compiled, const int column, const std::source_location loc)
  -> SQLite::Column
{
  check_readable(compiled, column, loc);
  auto found = compiled.getColumn(column);
  if(found.isNull())
  {
    throw exception_t{
      std::format(
        "arude::sqlite: column {} of '{}' is NULL; read it as a std::optional to accept that.",
        column,
        compiled.getQuery()),
      sqlite_error::null_value,
      loc};
  }
  return found;
}

///
/// Reports a column holding a value of another type than the one asked for.
///
/// \param compiled The statement.
/// \param column The column, from 0.
/// \param wanted The SQLite type that was asked for.
/// \param loc The caller, reported by an exception.
/// \throws exception_t sqlite_error::type_mismatch, always.
///
[[noreturn]] auto mismatch(
  const SQLite::Statement& compiled, const int column, const std::string_view wanted, const std::source_location loc)
  -> void
{
  throw exception_t{
    std::format("arude::sqlite: column {} of '{}' does not hold {}.", column, compiled.getQuery(), wanted),
    sqlite_error::type_mismatch,
    loc};
}

} // namespace

///
///
statement::~statement() = default;

///
///
statement::statement(statement&& other) noexcept = default;

///
///
auto statement::operator=(statement&& other) noexcept -> statement& = default;

///
///
auto statement::sql() const -> std::string_view
{
  return impl().compiled.getQuery();
}

///
///
auto statement::parameter_count() const -> int
{
  return impl().compiled.getBindParameterCount();
}

///
///
auto statement::parameter_index(const std::string_view name, const std::source_location loc) const -> int
{
  const auto index = impl().compiled.getIndex(std::string{name}.c_str());
  if(index == 0)
  {
    throw exception_t{
      std::format("arude::sqlite: '{}' has no parameter named '{}'.", sql(), name), sqlite_error::out_of_range, loc};
  }
  return index;
}

///
///
auto statement::column_count() const -> int
{
  return impl().compiled.getColumnCount();
}

///
///
auto statement::column_name(const int column, const std::source_location loc) const -> std::string
{
  if(column < 0 || column >= column_count())
  {
    throw exception_t{
      std::format("arude::sqlite: column {} named from '{}', which has {} column(s).", column, sql(), column_count()),
      sqlite_error::out_of_range,
      loc};
  }
  return impl().compiled.getColumnName(column);
}

///
///
auto statement::column_index(const std::string_view name, const std::source_location loc) const -> int
{
  for(auto column = 0; column < column_count(); ++column)
  {
    if(impl().compiled.getColumnName(column) == name)
    {
      return column;
    }
  }
  throw exception_t{
    std::format("arude::sqlite: '{}' has no column named '{}'.", sql(), name), sqlite_error::out_of_range, loc};
}

///
///
auto statement::has_row() const -> bool
{
  return impl().compiled.hasRow();
}

///
///
auto statement::is_null(const int column, const std::source_location loc) const -> bool
{
  check_readable(impl().compiled, column, loc);
  return impl().compiled.isColumnNull(column);
}

///
///
auto statement::is_null(const std::string_view name, const std::source_location loc) const -> bool
{
  return is_null(column_index(name, loc), loc);
}

///
///
auto statement::step(const std::source_location loc) -> bool
{
  return detail::translated("cannot step", sql(), loc, [&]() -> bool { return impl().compiled.executeStep(); });
}

///
///
auto statement::execute(const std::source_location loc) -> std::size_t
{
  auto& compiled = impl().compiled;
  auto changed = 0;
  try
  {
    changed = detail::translated("cannot execute", sql(), loc, [&]() -> int { return compiled.exec(); });
  }
  catch(...)
  {
    // Reset on failure as well, so the statement is ready to run again rather
    // than stuck. What SQLite reports from the reset is the failure already
    // being thrown.
    std::ignore = compiled.tryReset();
    throw;
  }
  std::ignore = compiled.tryReset();
  return static_cast<std::size_t>(changed);
}

///
///
auto statement::reset(const std::source_location loc) -> statement&
{
  detail::translated("cannot reset", sql(), loc, [&]() -> void { impl().compiled.reset(); });
  return *this;
}

///
///
auto statement::clear_bindings(const std::source_location loc) -> statement&
{
  detail::translated("cannot clear the bindings of", sql(), loc, [&]() -> void { impl().compiled.clearBindings(); });
  return *this;
}

///
///
statement::statement(std::unique_ptr<impl_t> impl)
  : pimpl_owner{std::move(impl)}
{
}

///
///
auto statement::bind_integer(const int index, const std::int64_t value, const std::source_location loc) -> void
{
  detail::translated("cannot bind to", sql(), loc, [&]() -> void { impl().compiled.bind(index, value); });
}

///
///
auto statement::bind_real(const int index, const double value, const std::source_location loc) -> void
{
  detail::translated("cannot bind to", sql(), loc, [&]() -> void { impl().compiled.bind(index, value); });
}

///
///
auto statement::bind_text(const int index, const std::string_view value, const std::source_location loc) -> void
{
  detail::translated("cannot bind to", sql(), loc, [&]() -> void { impl().compiled.bind(index, std::string{value}); });
}

///
///
auto statement::bind_blob(const int index, const std::span<const std::byte> value, const std::source_location loc)
  -> void
{
  // SQLite binds NULL for a null pointer, whatever the size, and an empty
  // range may well have one. Any other pointer with a size of zero is an empty
  // BLOB, which is what was asked for.
  static constexpr auto empty = std::byte{0};
  const auto* const data = value.empty() ? &empty : value.data();
  detail::translated(
    "cannot bind to",
    sql(),
    loc,
    [&]() -> void { impl().compiled.bind64(index, data, static_cast<std::uint64_t>(value.size())); });
}

///
///
auto statement::bind_null(const int index, const std::source_location loc) -> void
{
  detail::translated("cannot bind to", sql(), loc, [&]() -> void { impl().compiled.bind(index); });
}

///
///
auto statement::integer_at(const int column, const std::source_location loc) const -> std::int64_t
{
  const auto found = non_null_column(impl().compiled, column, loc);
  if(!found.isInteger())
  {
    mismatch(impl().compiled, column, "an INTEGER", loc);
  }
  return found.getInt64();
}

///
///
auto statement::real_at(const int column, const std::source_location loc) const -> double
{
  const auto found = non_null_column(impl().compiled, column, loc);
  if(!found.isFloat() && !found.isInteger())
  {
    mismatch(impl().compiled, column, "a REAL or an INTEGER", loc);
  }
  return found.getDouble();
}

///
///
auto statement::text_at(const int column, const std::source_location loc) const -> std::string
{
  const auto found = non_null_column(impl().compiled, column, loc);
  if(!found.isText())
  {
    mismatch(impl().compiled, column, "TEXT", loc);
  }
  return found.getString();
}

///
///
auto statement::blob_at(const int column, const std::source_location loc) const -> std::vector<std::byte>
{
  const auto found = non_null_column(impl().compiled, column, loc);
  if(!found.isBlob())
  {
    mismatch(impl().compiled, column, "a BLOB", loc);
  }
  // An empty BLOB comes back as a null pointer, which a span of size zero
  // may hold.
  const auto bytes =
    std::span{static_cast<const std::byte*>(found.getBlob()), static_cast<std::size_t>(found.getBytes())};
  return {bytes.begin(), bytes.end()};
}

} // namespace arude::sqlite
