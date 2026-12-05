///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::sqlite::database: opening, running SQL, the connection's state, and
/// how SQLite's failures are reported.
///

#include "arude/sqlite/database.hpp"
#include "arude/sqlite/sqlite_error.hpp"
#include "arude/sqlite/statement.hpp"
#include "arude/sqlite/transaction.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/helpers/write_text.hpp"
#include "test/sqlite/helpers/sqlite_test.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace database_test
{
namespace
{

///
/// \param db A database with a table named t, of one column.
/// \return How many rows t holds.
///
auto count_rows(arude::sqlite::database& db) -> std::int64_t
{
  auto query = db.prepare("SELECT count(*) FROM t");
  REQUIRE(query.step());
  return query.get<std::int64_t>(0);
}

} // namespace
} // namespace database_test

SCENARIO("a database opens in memory", "[sqlite][database]")
{
  GIVEN("a database in memory")
  {
    auto db = arude::sqlite::database::open_in_memory();

    THEN("it has no file and starts empty")
    {
      REQUIRE(db.path().empty());
      REQUIRE_FALSE(db.table_exists("t"));
      REQUIRE(db.last_insert_rowid() == 0);
    }

    WHEN("SQL of several statements is executed")
    {
      db.execute("CREATE TABLE t (v INTEGER); INSERT INTO t VALUES (1); INSERT INTO t VALUES (2);");

      THEN("every statement ran, in order")
      {
        REQUIRE(db.table_exists("t"));
        REQUIRE(db.table_exists("T")); // SQLite matches names without regard to ASCII case.
        REQUIRE(database_test::count_rows(db) == 2);
        REQUIRE(db.last_insert_rowid() == 2);
        REQUIRE(db.changes() == 1);
      }
    }

    WHEN("an UPDATE changes several rows")
    {
      db.execute("CREATE TABLE t (v INTEGER); INSERT INTO t VALUES (1), (2), (3); UPDATE t SET v = v + 1;");

      THEN("changes() counts them")
      {
        REQUIRE(db.changes() == 3);
      }
    }
  }

  GIVEN("two databases in memory")
  {
    auto first = arude::sqlite::database::open_in_memory();
    auto second = arude::sqlite::database::open_in_memory();

    WHEN("a table is made in one")
    {
      first.execute("CREATE TABLE t (v INTEGER)");

      THEN("the other does not see it")
      {
        REQUIRE(first.table_exists("t"));
        REQUIRE_FALSE(second.table_exists("t"));
      }
    }
  }
}

SCENARIO("a database opens from a file", "[sqlite][database]")
{
  const auto dir = test_helpers::temp_directory{"arude_sqlite_database_file"};
  const auto file = dir.file("app.db");

  GIVEN("no file yet")
  {
    THEN("open_mode::create makes it, and says where it is")
    {
      const auto db = arude::sqlite::database::open(file);
      REQUIRE(std::filesystem::exists(file));
      REQUIRE(db.path() == file);
    }

    THEN("open_mode::read_write and read_only refuse to make it")
    {
      for(const auto mode : {arude::sqlite::open_mode::read_write, arude::sqlite::open_mode::read_only})
      {
        REQUIRE(
          sqlite_test::error_of([&]() -> void { std::ignore = arude::sqlite::database::open(file, mode); }) ==
          arude::sqlite::sqlite_error::cannot_open);
      }
      REQUIRE_FALSE(std::filesystem::exists(file));
    }

    THEN("a directory that does not exist cannot hold it")
    {
      REQUIRE(
        sqlite_test::error_of([&]() -> void { std::ignore = arude::sqlite::database::open(dir.file("no/app.db")); }) ==
        arude::sqlite::sqlite_error::cannot_open);
    }
  }

  GIVEN("a file written by one connection")
  {
    {
      auto db = arude::sqlite::database::open(file);
      db.execute("CREATE TABLE t (v INTEGER); INSERT INTO t VALUES (42);");
    }

    THEN("another connection reads it back")
    {
      auto db = arude::sqlite::database::open(file, arude::sqlite::open_mode::read_write);
      REQUIRE(database_test::count_rows(db) == 1);
    }

    THEN("a read-only connection reads it, and cannot write")
    {
      auto db = arude::sqlite::database::open(file, arude::sqlite::open_mode::read_only);
      REQUIRE(database_test::count_rows(db) == 1);
      REQUIRE(
        sqlite_test::error_of([&]() -> void { db.execute("INSERT INTO t VALUES (1)"); }) ==
        arude::sqlite::sqlite_error::read_only);
    }
  }

  GIVEN("a file that is not a database")
  {
    test_helpers::write_text(file, "This is not a database, and it is long enough for SQLite to look at its header.");

    THEN("opening succeeds, and the first query reports it")
    {
      auto db = arude::sqlite::database::open(file);
      REQUIRE(
        sqlite_test::error_of([&]() -> void { std::ignore = db.table_exists("t"); }) ==
        arude::sqlite::sqlite_error::cannot_open);
    }
  }
}

SCENARIO("a database reports what SQLite refuses", "[sqlite][database]")
{
  auto db = arude::sqlite::database::open_in_memory();
  db.execute("CREATE TABLE t (v INTEGER UNIQUE NOT NULL)");

  GIVEN("SQL that does not parse")
  {
    THEN("execute() and prepare() report invalid SQL")
    {
      REQUIRE(
        sqlite_test::error_of([&]() -> void { db.execute("SELEC 1"); }) == arude::sqlite::sqlite_error::invalid_sql);
      REQUIRE(
        sqlite_test::error_of([&]() -> void { std::ignore = db.prepare("SELEC 1"); }) ==
        arude::sqlite::sqlite_error::invalid_sql);
    }

    THEN("the message names the SQL and SQLite's reason, and the caller's line")
    {
      const auto line = std::source_location::current().line() + 1;
      const auto error = sqlite_test::caught([&]() -> void { std::ignore = db.prepare("SELECT * FROM missing"); });
      REQUIRE(error.has_value());
      if(!error.has_value())
      {
        return; // Unreachable after the REQUIRE, which clang-tidy cannot see.
      }
      REQUIRE(error->str().starts_with("arude::sqlite: cannot prepare 'SELECT * FROM missing': "));
      REQUIRE(error->str().contains("no such table: missing"));
      REQUIRE(error->where().line() == line);
      REQUIRE(std::string_view{error->where().file_name()}.contains("test_database.cpp"));
    }
  }

  GIVEN("a statement that breaks a constraint")
  {
    db.execute("INSERT INTO t VALUES (1)");

    THEN("it is reported as one, with the extended code in the message")
    {
      const auto error = sqlite_test::caught([&]() -> void { db.execute("INSERT INTO t VALUES (1)"); });
      REQUIRE(error.has_value());
      if(!error.has_value())
      {
        return; // Unreachable after the REQUIRE, which clang-tidy cannot see.
      }
      REQUIRE(error->data() == arude::sqlite::sqlite_error::constraint);
      REQUIRE(error->str().contains("UNIQUE constraint failed"));
      REQUIRE(error->str().contains("(code 2067)")); // SQLITE_CONSTRAINT_UNIQUE.
    }

    THEN("a NOT NULL is a constraint too")
    {
      REQUIRE(
        sqlite_test::error_of([&]() -> void { db.execute("INSERT INTO t VALUES (NULL)"); }) ==
        arude::sqlite::sqlite_error::constraint);
    }
  }

  GIVEN("a value too big for SQLite")
  {
    THEN("zeroblob() beyond SQLITE_MAX_LENGTH is out of range")
    {
      REQUIRE(
        sqlite_test::error_of([&]() -> void { db.execute("SELECT zeroblob(2000000000)"); }) ==
        arude::sqlite::sqlite_error::out_of_range);
    }
  }

  GIVEN("a rowid that is not an integer")
  {
    db.execute("CREATE TABLE keyed (k INTEGER PRIMARY KEY)");

    THEN("SQLite's datatype mismatch is a type mismatch")
    {
      REQUIRE(
        sqlite_test::error_of([&]() -> void { db.execute("INSERT INTO keyed VALUES ('not a number')"); }) ==
        arude::sqlite::sqlite_error::type_mismatch);
    }
  }

  GIVEN("a table dropped while a statement is still reading it")
  {
    db.execute("INSERT INTO t VALUES (1)");
    auto reading = db.prepare("SELECT v FROM t");
    REQUIRE(reading.step());

    THEN("the table is locked, which is reported as busy")
    {
      REQUIRE(
        sqlite_test::error_of([&]() -> void { db.execute("DROP TABLE t"); }) == arude::sqlite::sqlite_error::busy);
    }
  }
}

SCENARIO("a corrupt database is reported as an I/O error", "[sqlite][database]")
{
  const auto dir = test_helpers::temp_directory{"arude_sqlite_database_corrupt"};
  const auto file = dir.file("app.db");

  GIVEN("a database whose table page has been overwritten")
  {
    {
      auto db = arude::sqlite::database::open(file);
      db.execute("PRAGMA page_size = 4096; CREATE TABLE t (v INTEGER); INSERT INTO t VALUES (1);");
    }
    // Page 1 holds the schema and page 2 the table, so garbage over page 2
    // leaves a file that opens and names the table but cannot read it.
    {
      static constexpr auto page_size = std::streamoff{4096};
      auto stream = std::fstream{file, std::ios::in | std::ios::out | std::ios::binary};
      stream.seekp(page_size);
      const auto garbage = std::string(static_cast<std::size_t>(page_size), '\xff');
      stream.write(garbage.data(), page_size);
    }

    THEN("reading the table reports it")
    {
      auto db = arude::sqlite::database::open(file);
      REQUIRE(db.table_exists("t"));
      REQUIRE(
        sqlite_test::error_of([&]() -> void { db.execute("SELECT * FROM t"); }) ==
        arude::sqlite::sqlite_error::io_error);
    }
  }
}

SCENARIO("a database backs up into a file", "[sqlite][database]")
{
  const auto dir = test_helpers::temp_directory{"arude_sqlite_database_backup"};
  const auto file = dir.file("copy.db");
  auto db = arude::sqlite::database::open_in_memory();
  db.execute("CREATE TABLE t (v INTEGER); INSERT INTO t VALUES (1), (2);");

  GIVEN("no file yet")
  {
    db.backup_to(file);

    THEN("the file holds the whole database")
    {
      auto copy = arude::sqlite::database::open(file, arude::sqlite::open_mode::read_only);
      REQUIRE(database_test::count_rows(copy) == 2);
    }
  }

  GIVEN("a file holding another database")
  {
    {
      auto other = arude::sqlite::database::open(file);
      other.execute("CREATE TABLE other (v INTEGER)");
    }
    db.backup_to(file);

    THEN("the copy replaces it")
    {
      auto copy = arude::sqlite::database::open(file);
      REQUIRE(copy.table_exists("t"));
      REQUIRE_FALSE(copy.table_exists("other"));
    }
  }

  GIVEN("a file another connection is writing")
  {
    auto other = arude::sqlite::database::open(file);
    other.execute("CREATE TABLE other (v INTEGER)");
    auto work = other.begin(arude::sqlite::transaction_mode::immediate);

    THEN("the copy is busy")
    {
      REQUIRE(sqlite_test::error_of([&]() -> void { db.backup_to(file); }) == arude::sqlite::sqlite_error::busy);
    }
  }

  GIVEN("a directory that does not exist")
  {
    THEN("the file cannot be opened")
    {
      REQUIRE(
        sqlite_test::error_of([&]() -> void { db.backup_to(dir.file("no/copy.db")); }) ==
        arude::sqlite::sqlite_error::cannot_open);
    }
  }
}

SCENARIO("a database has a busy timeout", "[sqlite][database]")
{
  auto db = arude::sqlite::database::open_in_memory();

  THEN("it starts at zero")
  {
    REQUIRE(db.busy_timeout() == std::chrono::milliseconds{0});
  }

  WHEN("it is set")
  {
    db.busy_timeout(std::chrono::milliseconds{250});

    THEN("it reads back")
    {
      REQUIRE(db.busy_timeout() == std::chrono::milliseconds{250});
    }
  }

  WHEN("it is set below zero")
  {
    db.busy_timeout(std::chrono::milliseconds{-5});

    THEN("it is zero, which is what SQLite makes of it")
    {
      REQUIRE(db.busy_timeout() == std::chrono::milliseconds{0});
    }
  }

  WHEN("it is set beyond what SQLite takes")
  {
    const auto error = sqlite_test::error_of(
      [&]() -> void { db.busy_timeout(std::chrono::milliseconds{std::chrono::milliseconds::rep{INT_MAX} + 1}); });

    THEN("it is refused, and unchanged")
    {
      REQUIRE(error == arude::sqlite::sqlite_error::out_of_range);
      REQUIRE(db.busy_timeout() == std::chrono::milliseconds{0});
    }
  }
}

SCENARIO("a locked database is reported as busy", "[sqlite][database]")
{
  const auto dir = test_helpers::temp_directory{"arude_sqlite_database_busy"};
  auto writer = arude::sqlite::database::open(dir.file("app.db"));
  writer.execute("CREATE TABLE t (v INTEGER)");
  auto other = arude::sqlite::database::open(dir.file("app.db"));

  GIVEN("one connection holding the write lock")
  {
    auto work = writer.begin(arude::sqlite::transaction_mode::immediate);

    THEN("another cannot take it, nor write")
    {
      REQUIRE(
        sqlite_test::error_of(
          [&]() -> void { std::ignore = other.begin(arude::sqlite::transaction_mode::immediate); }) ==
        arude::sqlite::sqlite_error::busy);
      REQUIRE(
        sqlite_test::error_of([&]() -> void { other.execute("INSERT INTO t VALUES (1)"); }) ==
        arude::sqlite::sqlite_error::busy);
    }

    THEN("another can take it once it is released")
    {
      work.commit();
      auto taken = other.begin(arude::sqlite::transaction_mode::immediate);
      REQUIRE(taken.active());
    }
  }
}

SCENARIO("a database moves", "[sqlite][database]")
{
  // Each target is declared ahead of the statement, so that it is destroyed
  // after it: a database must outlive what was prepared on it.
  GIVEN("a statement prepared on a database that is then moved into a new one")
  {
    auto target = std::optional<arude::sqlite::database>{};
    {
      auto db = arude::sqlite::database::open_in_memory();
      db.execute("CREATE TABLE t (v INTEGER)");
      auto insert = db.prepare("INSERT INTO t VALUES (7)");
      target.emplace(std::move(db));

      THEN("the statement still runs on the connection")
      {
        REQUIRE(insert.execute() == 1);
      }
    }
    REQUIRE(database_test::count_rows(*target) == 1);
  }

  GIVEN("a statement prepared on a database that is then move-assigned over another")
  {
    auto target = arude::sqlite::database::open_in_memory();
    {
      auto db = arude::sqlite::database::open_in_memory();
      db.execute("CREATE TABLE t (v INTEGER)");
      auto insert = db.prepare("INSERT INTO t VALUES (7)");
      target = std::move(db);

      THEN("the statement still runs on the connection, now the target's")
      {
        REQUIRE(insert.execute() == 1);
      }
    }
    REQUIRE(target.table_exists("t"));
    REQUIRE(database_test::count_rows(target) == 1);
  }
}
