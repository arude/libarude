///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::sqlite::database, a connection to one SQLite database, and the two
/// enums that open it and begin a transaction on it: open_mode and
/// transaction_mode.
///
#pragma once

#include "arude/pimpl_owner.hpp"
#include "arude/sqlite/savepoint.hpp"
#include "arude/sqlite/statement.hpp"
#include "arude/sqlite/transaction.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <source_location>
#include <string_view>

namespace arude::sqlite
{

///
/// How database::open() treats the file.
///
enum class open_mode : std::uint8_t
{
  ///
  /// Read only; the file must exist.
  ///
  read_only,

  ///
  /// Read and write; the file must exist.
  ///
  read_write,

  ///
  /// Read and write, creating the file if it does not exist. Its directory
  /// must.
  ///
  create
};

///
/// When a transaction takes its lock, as SQLite's BEGIN DEFERRED, IMMEDIATE
/// and EXCLUSIVE.
///
enum class transaction_mode : std::uint8_t
{
  ///
  /// At the first read or write inside it. Two deferred transactions that both
  /// go on to write can deadlock, and one of them then fails as busy.
  ///
  deferred,

  ///
  /// At once, for writing: other connections may still read, and the busy
  /// timeout applies here rather than at the first write.
  ///
  immediate,

  ///
  /// At once, for writing; in a rollback-journal database other connections
  /// cannot read either. In WAL mode it is the same as immediate.
  ///
  exclusive
};

///
/// A connection to one SQLite database, in a file or in memory.
///
/// Opened through open() or open_in_memory(), and closed when it is destroyed.
/// SQL without parameters runs through execute(); anything with parameters or
/// results is prepared into a statement, and a transaction groups changes so
/// they land together or not at all:
///
/// ```cpp
/// auto db = arude::sqlite::database::open("app.db");
/// db.execute("CREATE TABLE IF NOT EXISTS person (id INTEGER PRIMARY KEY, name TEXT NOT NULL)");
///
/// auto work = db.begin();
/// auto insert = db.prepare("INSERT INTO person (name) VALUES (?)");
/// insert.bind(1, "Ada").execute();
/// insert.bind(1, "Grace").execute();
/// work.commit(); // Without this, both inserts are rolled back.
///
/// auto query = db.prepare("SELECT id, name FROM person ORDER BY name");
/// while(query.step())
/// {
///   const auto [id, name] = query.row<std::int64_t, std::string>();
/// }
/// ```
///
/// A database must outlive every statement and transaction made from it.
/// Moving it is fine: they refer to the connection, not to this object.
/// Destroyed with a statement still alive, the connection cannot close: a
/// debug build stops on SQLiteCpp's assertion, and a release build leaks it.
///
/// Not thread-safe. A database, and every statement and transaction made from
/// it, may be used from one thread at a time; give each thread a connection of
/// its own, and let SQLite's locking and the busy timeout arbitrate between
/// them.
///
/// SQLite itself is compiled into libarude, from the copy SQLiteCpp bundles,
/// and nothing of either is visible in this header.
///
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): the copy members come deleted from arude::noncopyable.
class database final : private pimpl_owner<database>
{
public: // Typedefs
  ///
  /// The implementation, defined in src/sqlite; incomplete everywhere else.
  ///
  class impl_t;

public: // Structors / Operators
  ///
  /// Closes the connection.
  ///
  ~database();

  ///
  /// Takes over other's connection; other may then only be destroyed or
  /// assigned to.
  ///
  /// \param other The database to move from.
  ///
  database(database&& other) noexcept;

  ///
  /// Closes this connection and takes over other's.
  ///
  /// \param other The database to move from.
  /// \return This database.
  ///
  auto operator=(database&& other) noexcept -> database&;

public: // Factories
  ///
  /// Opens the database in a file.
  ///
  /// \param path The file. A path SQLite reserves, such as ":memory:", is
  ///        taken as SQLite takes it; use open_in_memory() to say so.
  /// \param mode Whether to read only, read and write, or also create the file.
  /// \param loc The caller, reported by an exception.
  /// \return The open database.
  /// \throws exception_t sqlite_error::cannot_open if the file cannot be
  ///         opened as mode asks, or is not a database.
  ///
  [[nodiscard]] static auto open(
    const std::filesystem::path& path,
    open_mode mode = open_mode::create,
    std::source_location loc = std::source_location::current()) -> database;

  ///
  /// Opens a new, empty database that lives in memory and goes with the
  /// connection.
  ///
  /// \param loc The caller, reported by an exception.
  /// \return The open database.
  /// \throws exception_t If SQLite cannot allocate it.
  ///
  [[nodiscard]] static auto open_in_memory(std::source_location loc = std::source_location::current()) -> database;

public: // Accessors
  ///
  /// Returns the file the database was opened from.
  /// \return The path given to open(), or an empty path for open_in_memory().
  ///
  [[nodiscard]] auto path() const -> const std::filesystem::path&;

  ///
  /// Returns how long a statement waits for another connection's lock before
  /// it fails as busy.
  /// \return The timeout; zero, the default, fails at once.
  ///
  [[nodiscard]] auto busy_timeout() const -> std::chrono::milliseconds;

  ///
  /// Sets how long a statement waits for another connection's lock before it
  /// fails as busy.
  ///
  /// \param timeout The timeout; zero or less fails at once.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t sqlite_error::out_of_range if timeout is more than
  ///         SQLite can take, which is INT_MAX milliseconds.
  ///
  auto busy_timeout(std::chrono::milliseconds timeout, std::source_location loc = std::source_location::current())
    -> void;

  ///
  /// Returns the rowid of the last row inserted through this connection.
  /// \return The rowid, or 0 if nothing was ever inserted.
  ///
  [[nodiscard]] auto last_insert_rowid() const -> std::int64_t;

  ///
  /// Returns how many rows the last INSERT, UPDATE or DELETE through this
  /// connection changed. Other statements leave it as it was.
  /// \return The number of rows, not counting those triggers changed.
  ///
  [[nodiscard]] auto changes() const -> std::size_t;

  ///
  /// Reports whether a table of the given name exists.
  ///
  /// \param name The table, matched as SQLite matches names: without regard
  ///        to ASCII case.
  /// \param loc The caller, reported by an exception.
  /// \return Whether it exists.
  /// \throws exception_t If the schema cannot be read.
  ///
  [[nodiscard]] auto
  table_exists(std::string_view name, std::source_location loc = std::source_location::current()) const -> bool;

public: // Methods
  ///
  /// Runs SQL that takes no parameters and returns no rows.
  /// May hold several statements separated by semicolons, run in order; the
  /// first to fail stops the rest, and those before it keep their effect
  /// unless a transaction around them is rolled back.
  ///
  /// \param sql The statements.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t With the error SQLite reports for the first
  ///         statement that fails.
  ///
  auto execute(std::string_view sql, std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Compiles one statement, to bind parameters to and run.
  ///
  /// \param sql One statement. Text after it is ignored.
  /// \param loc The caller, reported by an exception.
  /// \return The statement, which must not outlive this database.
  /// \throws exception_t sqlite_error::invalid_sql if SQLite rejects it.
  ///
  [[nodiscard]] auto prepare(std::string_view sql, std::source_location loc = std::source_location::current())
    -> statement;

  ///
  /// Begins a transaction, which rolls back when it goes out of scope unless it
  /// was committed. SQLite does not nest transactions, so only one may be
  /// active on a connection at a time.
  ///
  /// \param mode When the transaction takes its lock.
  /// \param loc The caller, reported by an exception.
  /// \return The transaction, which must not outlive this database.
  /// \throws exception_t sqlite_error::invalid_sql if a transaction is
  ///         already active, or sqlite_error::busy if mode asks for a lock
  ///         another connection holds.
  ///
  [[nodiscard]] auto
  begin(transaction_mode mode = transaction_mode::deferred, std::source_location loc = std::source_location::current())
    -> transaction;

  ///
  /// Begins a savepoint, which rolls back to where it began when it goes out
  /// of scope unless it was released. Savepoints nest, inside a transaction
  /// or inside each other.
  ///
  /// \param name The savepoint's name, any text; SQLite quotes it.
  /// \param loc The caller, reported by an exception.
  /// \return The savepoint, which must not outlive this database.
  /// \throws exception_t sqlite_error::busy if beginning it starts a
  ///         transaction that cannot take its lock, or another error SQLite
  ///         reports.
  ///
  [[nodiscard]] auto begin_savepoint(std::string_view name, std::source_location loc = std::source_location::current())
    -> savepoint;

  ///
  /// Copies the whole database into a file.
  /// The copy is consistent, and replaces whatever database the file held.
  /// Copying an in-memory database this way is how it is saved; opening the
  /// file is how it is loaded again.
  ///
  /// \param path The file to copy into; created if it does not exist. Its
  ///        directory must.
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t sqlite_error::cannot_open if the file cannot be
  ///         opened for writing, sqlite_error::busy if another connection is
  ///         using it, or another error SQLite reports. The file may then hold
  ///         part of the copy.
  ///
  auto backup_to(const std::filesystem::path& path, std::source_location loc = std::source_location::current()) -> void;

private: // Structors
  ///
  /// Takes over an open connection.
  /// \param impl The connection.
  ///
  explicit database(std::unique_ptr<impl_t> impl);
};

} // namespace arude::sqlite
