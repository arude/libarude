///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::sqlite::savepoint: releasing, rolling back, rolling back on
/// destruction, nesting, and a release that fails.
///

#include "arude/sqlite/database.hpp"
#include "arude/sqlite/savepoint.hpp"
#include "arude/sqlite/sqlite_error.hpp"
#include "arude/sqlite/statement.hpp"
#include "arude/sqlite/transaction.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/sqlite/helpers/sqlite_test.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <tuple>
#include <utility>

namespace savepoint_test
{
namespace
{

///
/// \param db A database with a table named t.
/// \return How many rows t holds.
///
auto count_rows(arude::sqlite::database& db) -> std::int64_t
{
  auto query = db.prepare("SELECT count(*) FROM t");
  REQUIRE(query.step());
  return query.get<std::int64_t>(0);
}

} // namespace
} // namespace savepoint_test

SCENARIO("a savepoint keeps or undoes part of a transaction", "[sqlite][savepoint]")
{
  auto db = arude::sqlite::database::open_in_memory();
  db.execute("CREATE TABLE t (v INTEGER)");
  auto work = db.begin();
  db.execute("INSERT INTO t VALUES (1)");

  GIVEN("a savepoint that goes out of scope")
  {
    {
      auto attempt = db.begin_savepoint("attempt");
      REQUIRE(attempt.active());
      db.execute("INSERT INTO t VALUES (2)");
    }

    THEN("what was done since it began is undone, and the rest commits")
    {
      REQUIRE(savepoint_test::count_rows(db) == 1);
      work.commit();
      REQUIRE(savepoint_test::count_rows(db) == 1);
    }
  }

  GIVEN("a savepoint that is released")
  {
    auto attempt = db.begin_savepoint("attempt");
    db.execute("INSERT INTO t VALUES (2)");
    attempt.release();

    THEN("its changes join the transaction, and it is no longer active")
    {
      REQUIRE_FALSE(attempt.active());
      work.commit();
      REQUIRE(savepoint_test::count_rows(db) == 2);
    }

    THEN("they go if the transaction is rolled back")
    {
      work.rollback();
      REQUIRE(savepoint_test::count_rows(db) == 0);
    }
  }

  GIVEN("a savepoint that is rolled back")
  {
    auto attempt = db.begin_savepoint("attempt");
    db.execute("INSERT INTO t VALUES (2)");
    attempt.rollback();

    THEN("its changes are undone, it is no longer active, and the transaction goes on")
    {
      REQUIRE_FALSE(attempt.active());
      REQUIRE(savepoint_test::count_rows(db) == 1);
      db.execute("INSERT INTO t VALUES (3)");
      work.commit();
      REQUIRE(savepoint_test::count_rows(db) == 2);
    }

    THEN("ending it again is a misuse")
    {
      REQUIRE(sqlite_test::error_of([&]() -> void { attempt.release(); }) == arude::sqlite::sqlite_error::misuse);
      REQUIRE(sqlite_test::error_of([&]() -> void { attempt.rollback(); }) == arude::sqlite::sqlite_error::misuse);
    }
  }

  GIVEN("savepoints nested inside each other")
  {
    auto outer = db.begin_savepoint("outer");
    db.execute("INSERT INTO t VALUES (2)");
    auto inner = db.begin_savepoint("inner");
    db.execute("INSERT INTO t VALUES (3)");

    THEN("releasing the inner one and rolling back the outer undoes both")
    {
      inner.release();
      outer.rollback();
      REQUIRE(savepoint_test::count_rows(db) == 1);
    }

    THEN("rolling back the inner one keeps the outer one's changes")
    {
      inner.rollback();
      outer.release();
      REQUIRE(savepoint_test::count_rows(db) == 2);
    }
  }

  GIVEN("a name SQL would need quoted")
  {
    auto odd = db.begin_savepoint("it's; DROP TABLE t");
    db.execute("INSERT INTO t VALUES (2)");

    THEN("it is quoted, and works as any other")
    {
      odd.rollback();
      REQUIRE(savepoint_test::count_rows(db) == 1);
    }
  }
}

SCENARIO("a savepoint outside a transaction is one", "[sqlite][savepoint]")
{
  auto db = arude::sqlite::database::open_in_memory();
  db.execute("CREATE TABLE t (v INTEGER)");

  GIVEN("a savepoint begun with no transaction")
  {
    auto attempt = db.begin_savepoint("attempt");
    db.execute("INSERT INTO t VALUES (1)");

    THEN("a transaction cannot begin beside it")
    {
      REQUIRE(
        sqlite_test::error_of([&]() -> void { std::ignore = db.begin(); }) == arude::sqlite::sqlite_error::invalid_sql);
    }

    THEN("releasing it commits")
    {
      attempt.release();
      auto work = db.begin(); // Only possible once nothing is active.
      work.rollback();
      REQUIRE(savepoint_test::count_rows(db) == 1);
    }
  }
}

SCENARIO("a savepoint moves", "[sqlite][savepoint]")
{
  auto db = arude::sqlite::database::open_in_memory();
  db.execute("CREATE TABLE t (v INTEGER)");
  auto elsewhere = arude::sqlite::database::open_in_memory();
  elsewhere.execute("CREATE TABLE t (v INTEGER)");

  GIVEN("a savepoint moved into a new one")
  {
    auto attempt = db.begin_savepoint("attempt");
    db.execute("INSERT INTO t VALUES (1)");
    auto moved = std::move(attempt);

    THEN("the new one is active and releases, and the old one is inactive")
    {
      REQUIRE(moved.active());
      REQUIRE_FALSE(
        attempt.active()); // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move): the point of the test.
      moved.release();
      REQUIRE(savepoint_test::count_rows(db) == 1);
    }
  }

  GIVEN("an active savepoint with changes")
  {
    auto attempt = db.begin_savepoint("attempt");
    db.execute("INSERT INTO t VALUES (1)");

    WHEN("a savepoint on another database is move-assigned over it")
    {
      attempt = elsewhere.begin_savepoint("other");

      THEN("its own was rolled back, and it now holds the other")
      {
        REQUIRE(savepoint_test::count_rows(db) == 0);
        elsewhere.execute("INSERT INTO t VALUES (1)");
        attempt.release();
        REQUIRE(savepoint_test::count_rows(elsewhere) == 1);
      }
    }
  }
}

SCENARIO("a release that fails leaves the savepoint active", "[sqlite][savepoint]")
{
  const auto dir = test_helpers::temp_directory{"arude_sqlite_savepoint_release"};
  auto writer = arude::sqlite::database::open(dir.file("app.db"));
  writer.execute("CREATE TABLE t (v INTEGER); INSERT INTO t VALUES (0);");
  auto reader = arude::sqlite::database::open(dir.file("app.db"));

  GIVEN("an outermost savepoint with changes, and a reader holding a shared lock")
  {
    auto attempt = writer.begin_savepoint("attempt");
    writer.execute("INSERT INTO t VALUES (1)");

    auto reading = reader.begin();
    REQUIRE(savepoint_test::count_rows(reader) == 1);

    WHEN("the savepoint is released, which commits")
    {
      const auto error = sqlite_test::error_of([&]() -> void { attempt.release(); });

      THEN("it is busy, and still active")
      {
        REQUIRE(error == arude::sqlite::sqlite_error::busy);
        REQUIRE(attempt.active());
      }

      THEN("it releases once the reader lets go")
      {
        reading.rollback();
        attempt.release();
        REQUIRE(savepoint_test::count_rows(reader) == 2);
      }
    }
  }
}
