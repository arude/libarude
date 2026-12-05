///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The private half of arude/sqlite/: the implementations of database,
/// statement, transaction and savepoint, which hold SQLiteCpp's objects, and
/// translated(), which turns SQLiteCpp's exceptions into
/// arude::sqlite::exception_t. Shared by the source files because database
/// builds the others' implementations: prepare() makes a statement, begin() a
/// transaction, begin_savepoint() a savepoint.
///
/// Under src/ rather than include/, so SQLiteCpp stays out of every installed
/// header; CMakeLists.txt puts src/ on the library's private include path.
///
#pragma once

#include "arude/sqlite/database.hpp"
#include "arude/sqlite/savepoint.hpp"
#include "arude/sqlite/statement.hpp"
#include "arude/sqlite/transaction.hpp"

#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Exception.h>
#include <SQLiteCpp/Savepoint.h>
#include <SQLiteCpp/Statement.h>
#include <SQLiteCpp/Transaction.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <source_location>
#include <string_view>
#include <type_traits>
#include <utility>

namespace arude::sqlite
{

///
/// What a database holds: the connection, and what it was opened with.
/// A passive holder, so its members are public: the invariants are SQLiteCpp's
/// and database's, and an accessor per member would only repeat them.
///
class database::impl_t final
{
public: // Structors
  ///
  /// \param open The connection, moved in.
  /// \param from The file it was opened from; empty for one in memory.
  ///
  impl_t(SQLite::Database&& open, std::filesystem::path from);

public: // Variables
  ///
  /// The connection. Statements and transactions refer to it, which is safe
  /// across a move of the database: this object stays where it is.
  ///
  SQLite::Database connection;

  ///
  /// \see database::path()
  ///
  std::filesystem::path path;

  ///
  /// \see database::busy_timeout()
  ///
  std::chrono::milliseconds busy_timeout{0};
};

///
/// What a statement holds.
/// A passive holder, for the reason database::impl_t is.
///
class statement::impl_t final
{
public: // Structors
  ///
  /// \param prepared The statement, moved in.
  ///
  explicit impl_t(SQLite::Statement&& prepared);

public: // Variables
  ///
  /// The compiled statement.
  ///
  SQLite::Statement compiled;
};

///
/// What a transaction holds.
/// A passive holder, for the reason database::impl_t is.
///
class transaction::impl_t final
{
public: // Variables
  ///
  /// The transaction while it is active, and nothing once it has ended.
  /// SQLite::Transaction rolls back from its dtor unless it was committed,
  /// including after its own rollback(): emptied straight after either, the
  /// second rollback finds no transaction and fails quietly, rather than
  /// running later and catching one begun since.
  ///
  std::optional<SQLite::Transaction> active;
};

///
/// What a savepoint holds.
/// A passive holder, for the reason database::impl_t is.
///
class savepoint::impl_t final
{
public: // Variables
  ///
  /// The savepoint while it is active, and nothing once it has ended.
  /// SQLite::Savepoint rolls back and releases from its dtor unless it was
  /// released; emptied straight after either ending, it never runs that
  /// late.
  ///
  std::optional<SQLite::Savepoint> active;
};

} // namespace arude::sqlite

namespace arude::sqlite::detail
{

///
/// Folds a SQLite result code into the error arude::sqlite reports.
///
/// \param code A primary or extended result code, or SQLiteCpp's -1 for an
///        error it found itself, which is always a misuse of its interface.
/// \return The error.
///
[[nodiscard]] auto error_of(int code) -> sqlite_error;

///
/// Throws exception_t for an exception SQLiteCpp threw.
/// The message says what failed and on what, then gives SQLite's own text and
/// its extended result code.
///
/// \param error What SQLiteCpp threw.
/// \param action What failed, as "cannot prepare".
/// \param subject What it failed on, as the SQL; empty if nothing.
/// \param loc The location to report.
/// \throws exception_t Always.
///
[[noreturn]] auto rethrow(
  const SQLite::Exception& error, std::string_view action, std::string_view subject, std::source_location loc) -> void;

///
/// Calls call, translating a SQLite::Exception it throws through rethrow().
/// Anything else it throws passes through unchanged.
///
/// \tparam Call A callable taking no arguments.
/// \param action What call does, as rethrow() takes it.
/// \param subject What it works on, as rethrow() takes it.
/// \param loc The location to report.
/// \param call What to call.
/// \return What call returns.
///
template<typename Call>
auto translated(
  const std::string_view action, const std::string_view subject, const std::source_location loc, Call&& call)
  -> std::invoke_result_t<Call>
{
  try
  {
    return std::invoke(std::forward<Call>(call));
  }
  catch(const SQLite::Exception& error)
  {
    rethrow(error, action, subject, loc);
  }
}

} // namespace arude::sqlite::detail
