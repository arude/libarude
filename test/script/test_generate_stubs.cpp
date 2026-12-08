///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude/script/generate_stubs.hpp: the Lua Language Server stubs written
/// from what a context binds.
///

#include "arude/script/bind.hpp"
#include "arude/script/context.hpp"
#include "arude/script/generate_stubs.hpp"

// Lua's header comes first, in a block of its own, as bind.hpp has it.
#include <lua.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>
#include <string>

namespace
{

///
/// An enum with an enumerator that is a reserved word in Lua.
///
enum class edge : std::uint8_t
{
  begin,
  end
};

///
/// An aggregate that crosses as a table.
///
struct point final
{
  double x = 0.0;
  double y = 0.0;
};

///
/// A class that crosses as userdata.
///
class counter final
{
public:
  ///
  /// \param step How much to add.
  /// \return The new count.
  ///
  auto add(int step) -> int;

  ///
  /// \return The count.
  ///
  [[nodiscard]] auto count() const -> int;

private:
  int count_ = 0;
};

///
///
auto counter::add(const int step) -> int
{
  count_ += step;
  return count_;
}

///
///
auto counter::count() const -> int
{
  return count_;
}

} // namespace

///
/// point crosses as a table.
///
template<>
inline constexpr bool arude::script::converts_as_table<point> = true;

SCENARIO("generate_stubs() writes Lua Language Server stubs for what is bound", "[script][stubs]")
{
  GIVEN("a context with a module of every kind of element")
  {
    auto volume = 5;
    auto lua = arude::script::context::create();
    arude::script::module(lua, "demo")
      .doc("A module for the stubs.\nIts second line.")
      .enumeration<edge>("edge")
      .aggregate<point>("point")
      .doc("A point in the plane.")
      .type<counter>(
        "counter",
        [](arude::script::type_builder<counter>& type) -> void
        {
          type.property("count", &counter::count).doc("How far it has counted.");
          type.function("add", &counter::add).params("step").doc("Adds to the count.");
        })
      .function("length", [](const point& at) -> double { return at.x + at.y; })
      .doc("The length of a point's sides.")
      .params("at")
      .function("unnamed", [](const int value) -> int { return value; })
      .function("raw", [](lua_State* const state) -> int { return lua_gettop(state); })
      .params("first: string", "...")
      .returns("integer")
      .function("old", [] -> void {})
      .deprecated(7, "demo.length")
      .property(
        "volume", [&volume] -> int { return volume; }, [&volume](const int value) -> void { volume = value; })
      .doc("How loud.")
      .property("peak", [] -> double { return 1.0; })
      .deprecated(9)
      .value("greeting", std::string{"hello"})
      .value("limit", std::numeric_limits<double>::infinity());
    const auto stubs = arude::script::generate_stubs(lua.bindings());

    THEN("the file is a meta file, and declares the error object")
    {
      REQUIRE(stubs.starts_with("---@meta\n"));
      REQUIRE(stubs.contains("---@class arude.error\n---@field code string"));
      REQUIRE(stubs.contains("---@class arude.signal\nlocal object = {}\n"));
      REQUIRE(stubs.contains("---@class arude.connection\n---@field connected boolean"));
    }

    THEN("a module is a class with its properties as fields")
    {
      REQUIRE(stubs.contains(
        "\n---A module for the stubs.\n---Its second line.\n---@class demo\n"
        "---@field volume integer How loud.\n"
        "---@field peak number Read-only. Deprecated: removed at API level 9.\n"
        "demo = {}\n"));
      REQUIRE(stubs.contains("\n---@class arude.log\narude.log = {}\n"));
    }

    THEN("a function has its parameters and results")
    {
      REQUIRE(stubs.contains(
        "\n---The length of a point's sides.\n---@param at demo.point\n---@return number\n"
        "function demo.length(at) end\n"));
      REQUIRE(stubs.contains("---@param arg1 integer\n---@return integer\nfunction demo.unnamed(arg1) end\n"));
      REQUIRE(stubs.contains(
        "---@param first string\n---@param ... any\n---@return integer\nfunction demo.raw(first, ...) end\n"));
    }

    THEN("a deprecated element says so, and what replaces it")
    {
      REQUIRE(stubs.contains(
        "---Deprecated: removed at API level 7; use demo.length instead.\n---@deprecated\nfunction demo.old() end\n"));
    }

    THEN("a value has its type and its value, written as Lua")
    {
      REQUIRE(stubs.contains("---@type string\ndemo.greeting = \"hello\"\n"));
      REQUIRE(stubs.contains("---@type number\ndemo.limit = math.huge\n"));
    }

    THEN("an enumeration is an enum, quoting a name Lua reserves")
    {
      REQUIRE(stubs.contains("---@enum demo.edge\ndemo.edge = {\n  begin = 0,\n  [\"end\"] = 1,\n}\n"));
    }

    THEN("an aggregate is a class of fields, and a type has its methods too")
    {
      REQUIRE(stubs.contains("---A point in the plane.\n---@class demo.point\n---@field x number\n"));
      REQUIRE(stubs.contains(
        "do\n---@class demo.counter\n---@field count integer How far it has counted. Read-only.\n"
        "local object = {}\n---Adds to the count.\n---@param step integer\n---@return integer\n"
        "function object:add(step) end\nend\n"));
    }

    THEN("the parts of arude written in Lua come from their annotations")
    {
      REQUIRE(stubs.contains("---@param separator string?\n---@return string\nfunction arude.string.join("));
    }
  }
}
