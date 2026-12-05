///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::sqlite::transaction: committing, rolling back, rolling back on
/// destruction, and a commit that fails.
///

#include "arude/sqlite/database.hpp"
#include "arude/sqlite/sqlite_error.hpp"
#include "arude/sqlite/statement.hpp"
#include "arude/sqlite/transaction.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/sqlite/helpers/sqlite_test.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <tuple>
#include <utility>

namespace transaction_test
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
} // namespace transaction_test

SCENARIO("a transaction lands its changes together or not at all", "[sqlite][transaction]")
{
  auto db = arude::sqlite::database::open_in_memory();
  db.execute("CREATE TABLE t (v INTEGER)");

  GIVEN("a transaction in each mode")
  {
    THEN("rows inserted in it stay once it is committed, and it is then inactive")
    {
      for(const auto mode :
          {arude::sqlite::transaction_mode::deferred,
           arude::sqlite::transaction_mode::immediate,
           arude::sqlite::transaction_mode::exclusive})
      {
        auto work = db.begin(mode);
        REQUIRE(work.active());
        db.execute("INSERT INTO t VALUES (1); INSERT INTO t VALUES (2);");
        work.commit();
        REQUIRE_FALSE(work.active());
        REQUIRE(transaction_test::count_rows(db) == 2);
        db.execute("DELETE FROM t");
      }
    }
  }

  GIVEN("rows inserted in a transaction that is rolled back")
  {
    auto work = db.begin();
    db.execute("INSERT INTO t VALUES (1)");
    work.rollback();

    THEN("the rows are gone, and it is no longer active")
    {
      REQUIRE_FALSE(work.active());
      REQUIRE(transaction_test::count_rows(db) == 0);
    }

    THEN("a new transaction begun while the old object lives is not touched by it")
    {
      {
        auto next = db.begin();
        db.execute("INSERT INTO t VALUES (2)");
        next.commit();
      }
      REQUIRE(transaction_test::count_rows(db) == 1);
    }
  }

  GIVEN("rows inserted in a transaction that goes out of scope")
  {
    {
      const auto work = db.begin();
      db.execute("INSERT INTO t VALUES (1)");
    }

    THEN("they are rolled back")
    {
      REQUIRE(transaction_test::count_rows(db) == 0);
    }
  }

  GIVEN("a transaction already active")
  {
    const auto work = db.begin();

    THEN("another cannot begin on the same connection")
    {
      REQUIRE(
        sqlite_test::error_of([&] -> void { std::ignore = db.begin(); }) == arude::sqlite::sqlite_error::invalid_sql);
    }
  }
}

SCENARIO("a transaction ends once", "[sqlite][transaction]")
{
  auto db = arude::sqlite::database::open_in_memory();
  db.execute("CREATE TABLE t (v INTEGER)");

  GIVEN("a committed transaction")
  {
    auto work = db.begin();
    work.commit();

    THEN("committing or rolling it back again is a misuse")
    {
      REQUIRE(sqlite_test::error_of([&] -> void { work.commit(); }) == arude::sqlite::sqlite_error::misuse);
      REQUIRE(sqlite_test::error_of([&] -> void { work.rollback(); }) == arude::sqlite::sqlite_error::misuse);
    }
  }

  GIVEN("a transaction moved into a new one")
  {
    auto work = db.begin();
    db.execute("INSERT INTO t VALUES (1)");
    auto moved = std::move(work);

    THEN("the new one is active and commits, and the old one is inactive")
    {
      REQUIRE(moved.active());
      REQUIRE_FALSE(
        work.active()); // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move): the point of the test.
      REQUIRE(sqlite_test::error_of([&] -> void { work.commit(); }) == arude::sqlite::sqlite_error::misuse);
      moved.commit();
      REQUIRE(transaction_test::count_rows(db) == 1);
    }
  }

  GIVEN("an active transaction with changes")
  {
    auto elsewhere = arude::sqlite::database::open_in_memory();
    elsewhere.execute("CREATE TABLE t (v INTEGER)");
    auto work = db.begin();
    db.execute("INSERT INTO t VALUES (1)");

    WHEN("a transaction on another database is move-assigned over it")
    {
      work = elsewhere.begin();

      THEN("its own was rolled back, and it now holds the other")
      {
        REQUIRE(transaction_test::count_rows(db) == 0);
        REQUIRE(work.active());
        elsewhere.execute("INSERT INTO t VALUES (1)");
        work.commit();
        REQUIRE(transaction_test::count_rows(elsewhere) == 1);
      }
    }
  }
}

SCENARIO("a commit that fails leaves the transaction active", "[sqlite][transaction]")
{
  const auto dir = test_helpers::temp_directory{"arude_sqlite_transaction_commit"};
  auto writer = arude::sqlite::database::open(dir.file("app.db"));
  writer.execute("CREATE TABLE t (v INTEGER); INSERT INTO t VALUES (0);");
  auto reader = arude::sqlite::database::open(dir.file("app.db"));

  GIVEN("a writer with changes, and a reader holding a shared lock")
  {
    auto work = writer.begin();
    writer.execute("INSERT INTO t VALUES (1)");

    auto reading = reader.begin();
    REQUIRE(transaction_test::count_rows(reader) == 1); // Takes the shared lock, kept to the end of the transaction.

    WHEN("the writer commits")
    {
      const auto error = sqlite_test::error_of([&] -> void { work.commit(); });

      THEN("it is busy, and still active")
      {
        REQUIRE(error == arude::sqlite::sqlite_error::busy);
        REQUIRE(work.active());
      }

      THEN("it commits once the reader lets go")
      {
        reading.rollback();
        work.commit();
        REQUIRE_FALSE(work.active());
        REQUIRE(transaction_test::count_rows(reader) == 2);
      }
    }
  }
}
