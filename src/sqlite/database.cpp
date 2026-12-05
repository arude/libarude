///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/sqlite/database.hpp"

#include "arude/pimpl_owner.hpp"
#include "arude/sqlite/savepoint.hpp"
#include "arude/sqlite/sqlite_error.hpp"
#include "arude/sqlite/statement.hpp"
#include "arude/sqlite/transaction.hpp"
#include "sqlite/detail/impl.hpp"

#include <SQLiteCpp/Backup.h>
#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Exception.h>
#include <SQLiteCpp/Savepoint.h>
#include <SQLiteCpp/Statement.h>
#include <SQLiteCpp/Transaction.h>

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

namespace arude::sqlite
{
namespace
{

///
/// \return SQLiteCpp's flags for reading, writing and creating the file.
///         They are ints, so they are combined as unsigned, as bits should be.
///
auto read_write_create() -> int
{
  return static_cast<int>(static_cast<unsigned>(SQLite::OPEN_READWRITE) | static_cast<unsigned>(SQLite::OPEN_CREATE));
}

///
/// \param mode How to open the file.
/// \return SQLiteCpp's flags for it.
///
auto flags_of(const open_mode mode) -> int
{
  switch(mode)
  {
  case open_mode::read_only: return SQLite::OPEN_READONLY;
  case open_mode::read_write: return SQLite::OPEN_READWRITE;
  case open_mode::create: break;
  }
  return read_write_create();
}

///
/// \param mode When the transaction takes its lock.
/// \return SQLiteCpp's name for it.
///
auto behavior_of(const transaction_mode mode) -> SQLite::TransactionBehavior
{
  switch(mode)
  {
  case transaction_mode::immediate: return SQLite::TransactionBehavior::IMMEDIATE;
  case transaction_mode::exclusive: return SQLite::TransactionBehavior::EXCLUSIVE;
  case transaction_mode::deferred: break;
  }
  return SQLite::TransactionBehavior::DEFERRED;
}

} // namespace

///
///
database::~database() = default;

///
///
database::database(database&& other) noexcept = default;

///
///
auto database::operator=(database&& other) noexcept -> database& = default;

///
///
auto database::open(const std::filesystem::path& path, const open_mode mode, const std::source_location loc) -> database
{
  return detail::translated(
    "cannot open",
    path.string(),
    loc,
    [&] -> database { return database{std::make_unique<impl_t>(SQLite::Database{path, flags_of(mode)}, path)}; });
}

///
///
auto database::open_in_memory(const std::source_location loc) -> database
{
  return detail::translated(
    "cannot open",
    ":memory:",
    loc,
    [] -> database
    {
      return database{
        std::make_unique<impl_t>(SQLite::Database{":memory:", read_write_create()}, std::filesystem::path{})};
    });
}

///
///
auto database::path() const -> const std::filesystem::path&
{
  return impl().path;
}

///
///
auto database::busy_timeout() const -> std::chrono::milliseconds
{
  return impl().busy_timeout;
}

///
///
auto database::busy_timeout(const std::chrono::milliseconds timeout, const std::source_location loc) -> void
{
  if(timeout.count() > INT_MAX)
  {
    throw exception_t{
      std::format("arude::sqlite: a busy timeout of {} is longer than SQLite can wait.", timeout),
      sqlite_error::out_of_range,
      loc};
  }
  // SQLite takes zero or less alike, as no waiting at all.
  const auto clamped = std::chrono::milliseconds{std::max(timeout.count(), std::chrono::milliseconds::rep{0})};
  detail::translated(
    "cannot set the busy timeout",
    {},
    loc,
    [&] -> void { impl().connection.setBusyTimeout(static_cast<int>(clamped.count())); });
  impl().busy_timeout = clamped;
}

///
///
auto database::last_insert_rowid() const -> std::int64_t
{
  return impl().connection.getLastInsertRowid();
}

///
///
auto database::changes() const -> std::size_t
{
  return static_cast<std::size_t>(impl().connection.getChanges());
}

///
///
auto database::table_exists(const std::string_view name, const std::source_location loc) const -> bool
{
  // Not SQLiteCpp's tableExists(), which compares the name exactly: SQLite
  // resolves a table's name without regard to ASCII case, so a table that
  // "SELECT * FROM T" finds has to count as existing under that name too.
  return detail::translated(
    "cannot look for table",
    name,
    loc,
    [&] -> bool
    {
      auto query = SQLite::Statement{
        impl().connection, "SELECT count(*) FROM sqlite_schema WHERE type = 'table' AND name = ?1 COLLATE NOCASE"};
      query.bind(1, std::string{name});
      query.executeStep();
      return query.getColumn(0).getInt64() > 0;
    });
}

///
///
auto database::execute(const std::string_view sql, const std::source_location loc) -> void
{
  detail::translated("cannot execute", sql, loc, [&] -> void { impl().connection.exec(std::string{sql}); });
}

///
///
auto database::prepare(const std::string_view sql, const std::source_location loc) -> statement
{
  return detail::translated(
    "cannot prepare",
    sql,
    loc,
    [&] -> statement
    { return statement{std::make_unique<statement::impl_t>(SQLite::Statement{impl().connection, std::string{sql}})}; });
}

///
///
auto database::begin(const transaction_mode mode, const std::source_location loc) -> transaction
{
  auto begun = std::make_unique<transaction::impl_t>();
  detail::translated(
    "cannot begin a transaction",
    {},
    loc,
    [&] -> void { begun->active.emplace(impl().connection, behavior_of(mode)); });
  return transaction{std::move(begun)};
}

///
///
auto database::begin_savepoint(const std::string_view name, const std::source_location loc) -> savepoint
{
  auto begun = std::make_unique<savepoint::impl_t>();
  detail::translated(
    "cannot begin savepoint", name, loc, [&] -> void { begun->active.emplace(impl().connection, std::string{name}); });
  return savepoint{std::move(begun)};
}

///
///
auto database::backup_to(const std::filesystem::path& path, const std::source_location loc) -> void
{
  detail::translated(
    "cannot back up to",
    path.string(),
    loc,
    [&] -> void
    {
      auto destination = SQLite::Database{path, read_write_create()};
      auto copy = SQLite::Backup{destination, impl().connection};
      // Every page in one step. SQLiteCpp throws for most failures, but hands
      // back busy and locked, which a caller stepping a page at a time would
      // retry; with no retry here, they fail too.
      const auto result = copy.executeStep();
      if(result != SQLITE_DONE)
      {
        throw SQLite::Exception{sqlite3_errstr(result), result};
      }
    });
}

///
///
database::database(std::unique_ptr<impl_t> impl)
  : pimpl_owner{std::move(impl)}
{
}

} // namespace arude::sqlite
