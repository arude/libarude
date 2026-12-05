///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::sqlite::statement: binding parameters, stepping through rows,
/// reading columns as checked C++ types, and running a statement again.
///

#include "arude/sqlite/database.hpp"
#include "arude/sqlite/sqlite_error.hpp"
#include "arude/sqlite/statement.hpp"
#include "test/sqlite/helpers/sqlite_test.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace statement_test
{
namespace
{

///
/// Binds value to a SELECT of its one parameter, and steps to the row.
///
/// \param db The database to prepare on.
/// \param value The value to bind.
/// \return The statement, on its one row.
///
auto echo(arude::sqlite::database& db, const arude::sqlite::bindable_c auto& value) -> arude::sqlite::statement
{
  auto query = db.prepare("SELECT ?1, typeof(?1)");
  query.bind(1, value);
  REQUIRE(query.step());
  return query;
}

///
/// \param db The database to prepare on.
/// \param value The value to bind.
/// \return The SQLite type value was bound as, as typeof() names it.
///
auto type_bound(arude::sqlite::database& db, const arude::sqlite::bindable_c auto& value) -> std::string
{
  return echo(db, value).template get<std::string>(1);
}

///
/// \param text Characters.
/// \return The same, as bytes.
///
auto bytes_of(const std::string_view text) -> std::vector<std::byte>
{
  auto bytes = std::vector<std::byte>{};
  for(const auto c : text)
  {
    bytes.push_back(static_cast<std::byte>(c));
  }
  return bytes;
}

} // namespace
} // namespace statement_test

// What binds and what reads, at compile time.
static_assert(arude::sqlite::bindable_c<int>);
static_assert(arude::sqlite::bindable_c<const std::uint64_t&>);
static_assert(arude::sqlite::bindable_c<bool>);
static_assert(arude::sqlite::bindable_c<double>);
static_assert(arude::sqlite::bindable_c<const char*>);
static_assert(arude::sqlite::bindable_c<std::string>);
static_assert(arude::sqlite::bindable_c<std::string_view>);
static_assert(arude::sqlite::bindable_c<std::vector<std::byte>>);
static_assert(arude::sqlite::bindable_c<std::array<std::byte, 4>>);
static_assert(arude::sqlite::bindable_c<std::nullptr_t>);
static_assert(arude::sqlite::bindable_c<std::nullopt_t>);
static_assert(arude::sqlite::bindable_c<std::optional<std::string>>);
static_assert(!arude::sqlite::bindable_c<char>);
static_assert(!arude::sqlite::bindable_c<long double>);
static_assert(!arude::sqlite::bindable_c<std::vector<char>>);
static_assert(!arude::sqlite::bindable_c<std::optional<std::optional<int>>>);
static_assert(arude::sqlite::readable_c<std::int8_t>);
static_assert(arude::sqlite::readable_c<std::uint64_t>);
static_assert(arude::sqlite::readable_c<bool>);
static_assert(arude::sqlite::readable_c<float>);
static_assert(arude::sqlite::readable_c<std::string>);
static_assert(arude::sqlite::readable_c<std::vector<std::byte>>);
static_assert(arude::sqlite::readable_c<std::optional<double>>);
static_assert(!arude::sqlite::readable_c<std::string_view>);
static_assert(!arude::sqlite::readable_c<char>);
static_assert(!arude::sqlite::readable_c<std::optional<std::optional<int>>>);

SCENARIO("every bindable type binds as the SQLite type it stands for", "[sqlite][statement]")
{
  auto db = arude::sqlite::database::open_in_memory();

  THEN("integers and bool bind as INTEGER")
  {
    REQUIRE(statement_test::type_bound(db, 42) == "integer");
    REQUIRE(statement_test::type_bound(db, true) == "integer");
    REQUIRE(statement_test::type_bound(db, std::int8_t{-3}) == "integer");
    REQUIRE(statement_test::type_bound(db, std::numeric_limits<std::int64_t>::min()) == "integer");
    REQUIRE(
      statement_test::type_bound(db, static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) ==
      "integer");
  }

  THEN("float and double bind as REAL")
  {
    REQUIRE(statement_test::type_bound(db, 1.5) == "real");
    REQUIRE(statement_test::type_bound(db, 0.25F) == "real");
  }

  THEN("strings bind as TEXT, whatever holds them")
  {
    REQUIRE(statement_test::type_bound(db, "literal") == "text");
    REQUIRE(statement_test::type_bound(db, std::string{"string"}) == "text");
    REQUIRE(statement_test::type_bound(db, std::string_view{"view"}) == "text");
    const auto* const c_string = "pointer";
    REQUIRE(statement_test::type_bound(db, c_string) == "text");
    REQUIRE(statement_test::type_bound(db, std::string{}) == "text");
  }

  THEN("bytes bind as BLOB, even when there are none")
  {
    REQUIRE(statement_test::type_bound(db, statement_test::bytes_of("abc")) == "blob");
    REQUIRE(statement_test::type_bound(db, std::array{std::byte{1}, std::byte{2}}) == "blob");
    REQUIRE(statement_test::type_bound(db, std::vector<std::byte>{}) == "blob");
  }

  THEN("nullptr, std::nullopt, a null C string and an empty optional bind as NULL")
  {
    REQUIRE(statement_test::type_bound(db, nullptr) == "null");
    REQUIRE(statement_test::type_bound(db, std::nullopt) == "null");
    const char* const no_string = nullptr;
    REQUIRE(statement_test::type_bound(db, no_string) == "null");
    REQUIRE(statement_test::type_bound(db, std::optional<int>{}) == "null");
  }

  THEN("an optional with a value binds as the value")
  {
    REQUIRE(statement_test::type_bound(db, std::optional<int>{5}) == "integer");
    REQUIRE(statement_test::type_bound(db, std::optional<std::string>{"x"}) == "text");
  }

  THEN("an unsigned value beyond a 64-bit integer is refused")
  {
    auto query = db.prepare("SELECT ?");
    REQUIRE(
      sqlite_test::error_of([&]() -> void { query.bind(1, std::numeric_limits<std::uint64_t>::max()); }) ==
      arude::sqlite::sqlite_error::out_of_range);
  }

  THEN("a parameter that does not exist is out of range, for every type")
  {
    auto query = db.prepare("SELECT ?");
    for(const auto index : {0, 2})
    {
      REQUIRE(
        sqlite_test::error_of([&]() -> void { query.bind(index, 1); }) == arude::sqlite::sqlite_error::out_of_range);
      REQUIRE(
        sqlite_test::error_of([&]() -> void { query.bind(index, 1.0); }) == arude::sqlite::sqlite_error::out_of_range);
      REQUIRE(
        sqlite_test::error_of([&]() -> void { query.bind(index, "x"); }) == arude::sqlite::sqlite_error::out_of_range);
      REQUIRE(
        sqlite_test::error_of([&]() -> void { query.bind(index, std::vector<std::byte>{}); }) ==
        arude::sqlite::sqlite_error::out_of_range);
      REQUIRE(
        sqlite_test::error_of([&]() -> void { query.bind(index, nullptr); }) ==
        arude::sqlite::sqlite_error::out_of_range);
    }
  }
}

SCENARIO("every readable type reads the value it was given", "[sqlite][statement]")
{
  auto db = arude::sqlite::database::open_in_memory();

  THEN("integers round trip at their limits")
  {
    REQUIRE(
      statement_test::echo(db, std::numeric_limits<std::int64_t>::min()).get<std::int64_t>(0) ==
      std::numeric_limits<std::int64_t>::min());
    REQUIRE(
      statement_test::echo(db, std::numeric_limits<std::uint32_t>::max()).get<std::uint32_t>(0) ==
      std::numeric_limits<std::uint32_t>::max());
    REQUIRE(statement_test::echo(db, std::int8_t{-128}).get<std::int8_t>(0) == -128);
  }

  THEN("bool reads 0 and 1")
  {
    REQUIRE(statement_test::echo(db, true).get<bool>(0));
    REQUIRE_FALSE(statement_test::echo(db, false).get<bool>(0));
  }

  THEN("float and double read REAL, and INTEGER too")
  {
    REQUIRE(statement_test::echo(db, 2.5).get<double>(0) == 2.5);
    REQUIRE(statement_test::echo(db, 0.5F).get<float>(0) == 0.5F);
    REQUIRE(statement_test::echo(db, 3).get<double>(0) == 3.0);
  }

  THEN("text reads back whole, embedded NULs included")
  {
    const auto text = std::string{"a\0b", 3};
    REQUIRE(statement_test::echo(db, text).get<std::string>(0) == text);
    REQUIRE(statement_test::echo(db, std::string{}).get<std::string>(0).empty());
  }

  THEN("bytes read back as they were bound, an empty BLOB included")
  {
    const auto bytes = statement_test::bytes_of(std::string_view{"x\0y", 3});
    REQUIRE(statement_test::echo(db, bytes).get<std::vector<std::byte>>(0) == bytes);
    REQUIRE(statement_test::echo(db, std::vector<std::byte>{}).get<std::vector<std::byte>>(0).empty());
  }

  THEN("an optional reads NULL as nothing, and a value as itself")
  {
    REQUIRE_FALSE(statement_test::echo(db, nullptr).get<std::optional<int>>(0).has_value());
    REQUIRE(statement_test::echo(db, 9).get<std::optional<int>>(0) == 9);
    REQUIRE(statement_test::echo(db, nullptr).is_null(0));
    REQUIRE_FALSE(statement_test::echo(db, 9).is_null(0));
  }
}

SCENARIO("a column that does not hold what is asked for is reported", "[sqlite][statement]")
{
  auto db = arude::sqlite::database::open_in_memory();

  THEN("NULL is refused by every type but an optional")
  {
    auto row = statement_test::echo(db, nullptr);
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = row.get<int>(0); }) ==
      arude::sqlite::sqlite_error::null_value);
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = row.get<double>(0); }) ==
      arude::sqlite::sqlite_error::null_value);
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = row.get<std::string>(0); }) ==
      arude::sqlite::sqlite_error::null_value);
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = row.get<std::vector<std::byte>>(0); }) ==
      arude::sqlite::sqlite_error::null_value);
  }

  THEN("a value of another type is not converted")
  {
    auto text = statement_test::echo(db, "42");
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = text.get<int>(0); }) ==
      arude::sqlite::sqlite_error::type_mismatch);
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = text.get<double>(0); }) ==
      arude::sqlite::sqlite_error::type_mismatch);
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = text.get<std::vector<std::byte>>(0); }) ==
      arude::sqlite::sqlite_error::type_mismatch);
    auto number = statement_test::echo(db, 42);
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = number.get<std::string>(0); }) ==
      arude::sqlite::sqlite_error::type_mismatch);
  }

  THEN("an integer that does not fit the type asked for is out of range")
  {
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = statement_test::echo(db, 300).get<std::int8_t>(0); }) ==
      arude::sqlite::sqlite_error::out_of_range);
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = statement_test::echo(db, -1).get<unsigned>(0); }) ==
      arude::sqlite::sqlite_error::out_of_range);
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = statement_test::echo(db, 2).get<bool>(0); }) ==
      arude::sqlite::sqlite_error::out_of_range);
  }

  THEN("a column that does not exist is out of range")
  {
    auto row = statement_test::echo(db, 1);
    for(const auto column : {-1, 2})
    {
      REQUIRE(
        sqlite_test::error_of([&]() -> void { std::ignore = row.get<int>(column); }) ==
        arude::sqlite::sqlite_error::out_of_range);
      REQUIRE(
        sqlite_test::error_of([&]() -> void { std::ignore = row.is_null(column); }) ==
        arude::sqlite::sqlite_error::out_of_range);
      REQUIRE(
        sqlite_test::error_of([&]() -> void { std::ignore = row.column_name(column); }) ==
        arude::sqlite::sqlite_error::out_of_range);
    }
  }

  THEN("a column read with no row is a misuse")
  {
    auto query = db.prepare("SELECT 1");
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = query.get<int>(0); }) == arude::sqlite::sqlite_error::misuse);
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = query.is_null(0); }) == arude::sqlite::sqlite_error::misuse);
  }
}

SCENARIO("a statement steps through its rows", "[sqlite][statement]")
{
  auto db = arude::sqlite::database::open_in_memory();
  db.execute(
    "CREATE TABLE person (name TEXT NOT NULL, age INTEGER); "
    "INSERT INTO person VALUES ('Ada', 36), ('Bob', NULL), ('Cy', 17);");

  GIVEN("a query with a named parameter")
  {
    auto query = db.prepare("SELECT name, age AS years FROM person WHERE coalesce(age, 99) >= :min ORDER BY name");

    THEN("it describes itself")
    {
      REQUIRE(query.sql() == "SELECT name, age AS years FROM person WHERE coalesce(age, 99) >= :min ORDER BY name");
      REQUIRE(query.parameter_count() == 1);
      REQUIRE(query.parameter_index(":min") == 1);
      REQUIRE(query.column_count() == 2);
      REQUIRE(query.column_name(0) == "name");
      REQUIRE(query.column_name(1) == "years");
      REQUIRE_FALSE(query.has_row());
    }

    THEN("a name it does not have is out of range, to look up and to bind")
    {
      REQUIRE(
        sqlite_test::error_of([&]() -> void { std::ignore = query.parameter_index(":max"); }) ==
        arude::sqlite::sqlite_error::out_of_range);
      REQUIRE(
        sqlite_test::error_of([&]() -> void { query.bind(":max", 1); }) == arude::sqlite::sqlite_error::out_of_range);
    }

    WHEN("it is bound by name and stepped to the end")
    {
      query.bind(":min", 18);
      auto rows = std::vector<std::tuple<std::string, std::optional<int>>>{};
      while(query.step())
      {
        REQUIRE(query.has_row());
        rows.push_back(query.row<std::string, std::optional<int>>());
      }

      THEN("every matching row came, in order")
      {
        REQUIRE(
          rows == std::vector<std::tuple<std::string, std::optional<int>>>{
                    {"Ada",           36},
                    {"Bob", std::nullopt}
        });
        REQUIRE_FALSE(query.has_row());
      }

      THEN("stepping again without a reset is a misuse")
      {
        REQUIRE(
          sqlite_test::error_of([&]() -> void { std::ignore = query.step(); }) == arude::sqlite::sqlite_error::misuse);
      }

      THEN("after a reset it runs again, with the binding kept or replaced")
      {
        query.reset();
        REQUIRE(query.step());
        REQUIRE(query.get<std::string>(0) == "Ada");

        query.reset().bind(":min", 0);
        auto count = 0;
        while(query.step())
        {
          ++count;
        }
        REQUIRE(count == 3);
      }
    }
  }

  GIVEN("a row read by column name")
  {
    auto query = db.prepare("SELECT name, age AS years, name AS name FROM person WHERE name = 'Bob'");
    REQUIRE(query.step());

    THEN("each name finds its column, the first where two share one")
    {
      REQUIRE(query.column_index("name") == 0);
      REQUIRE(query.column_index("years") == 1);
      REQUIRE(query.get<std::string>("name") == "Bob");
      REQUIRE(query.is_null("years"));
      REQUIRE_FALSE(query.get<std::optional<int>>("years").has_value());
    }

    THEN("names are matched exactly, and one that is not there is out of range")
    {
      for(const auto missing : {std::string_view{"age"}, std::string_view{"NAME"}, std::string_view{}})
      {
        REQUIRE(
          sqlite_test::error_of([&]() -> void { std::ignore = query.column_index(missing); }) ==
          arude::sqlite::sqlite_error::out_of_range);
        REQUIRE(
          sqlite_test::error_of([&]() -> void { std::ignore = query.get<int>(missing); }) ==
          arude::sqlite::sqlite_error::out_of_range);
        REQUIRE(
          sqlite_test::error_of([&]() -> void { std::ignore = query.is_null(missing); }) ==
          arude::sqlite::sqlite_error::out_of_range);
      }
    }
  }

  GIVEN("a row read into the wrong number of values")
  {
    auto query = db.prepare("SELECT name, age FROM person");
    REQUIRE(query.step());

    THEN("it is a type mismatch, too few or too many")
    {
      REQUIRE(
        sqlite_test::error_of([&]() -> void { std::ignore = query.row<std::string>(); }) ==
        arude::sqlite::sqlite_error::type_mismatch);
      REQUIRE(
        sqlite_test::error_of([&]() -> void { std::ignore = query.row<std::string, int, int>(); }) ==
        arude::sqlite::sqlite_error::type_mismatch);
    }
  }

  GIVEN("bindings cleared")
  {
    auto query = db.prepare("SELECT ?");
    query.bind(1, 5).clear_bindings();

    THEN("the parameter is NULL again")
    {
      REQUIRE(query.step());
      REQUIRE(query.is_null(0));
    }
  }
}

SCENARIO("a statement executes and runs again", "[sqlite][statement]")
{
  auto db = arude::sqlite::database::open_in_memory();
  db.execute("CREATE TABLE t (k INTEGER PRIMARY KEY, v TEXT UNIQUE)");
  auto insert = db.prepare("INSERT INTO t (v) VALUES (?)");

  THEN("execute() counts the rows changed, and readies it to run again")
  {
    REQUIRE(insert.bind(1, "a").execute() == 1);
    REQUIRE(db.last_insert_rowid() == 1);
    REQUIRE(insert.bind(1, "b").execute() == 1);
    REQUIRE(db.last_insert_rowid() == 2);
    REQUIRE(db.prepare("UPDATE t SET v = v || '!'").execute() == 2);
  }

  THEN("a failed execute() leaves it ready to run again too")
  {
    insert.bind(1, "a").execute();
    REQUIRE(sqlite_test::error_of([&]() -> void { insert.execute(); }) == arude::sqlite::sqlite_error::constraint);
    REQUIRE(insert.bind(1, "c").execute() == 1);
  }

  THEN("execute() of a statement that returns rows is a misuse, and leaves it usable")
  {
    auto query = db.prepare("SELECT 1");
    REQUIRE(sqlite_test::error_of([&]() -> void { query.execute(); }) == arude::sqlite::sqlite_error::misuse);
    REQUIRE(query.step());
    REQUIRE(query.get<int>(0) == 1);
  }

  THEN("a step that fails is reported, and so is the reset after it")
  {
    insert.bind(1, "a").execute();
    REQUIRE(
      sqlite_test::error_of([&]() -> void { std::ignore = insert.step(); }) == arude::sqlite::sqlite_error::constraint);
    REQUIRE(sqlite_test::error_of([&]() -> void { insert.reset(); }) == arude::sqlite::sqlite_error::constraint);
    REQUIRE(insert.bind(1, "d").execute() == 1);
  }

  THEN("a moved statement runs as the original would have")
  {
    auto moved = std::move(insert);
    REQUIRE(moved.bind(1, "e").execute() == 1);

    auto assigned = db.prepare("SELECT 1");
    assigned = std::move(moved);
    REQUIRE(assigned.bind(1, "f").execute() == 1);
  }
}
