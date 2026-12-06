///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Proves the Lua and LuaBridge3 that are fetched unless ARUDE_NO_SCRIPT is set
/// compile, link and run here, before anything in libarude is built on them,
/// and that Lua is built the way the scripting framework relies on: as C++, so
/// that a Lua error unwinds the C++ frames it crosses.
///

// Lua's headers come first, in a block of their own: LuaBridge3 expects them
// to have been included and does not include them itself.
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#include <catch2/catch_test_macros.hpp>
#include <LuaBridge/LuaBridge.h>

#include <memory>
#include <stdexcept>
#include <string_view>

namespace
{

///
/// Deleter closing a Lua state.
///
struct state_closer final
{
  ///
  /// Closes the state.
  /// \param state The state to close; never null.
  ///
  auto operator()(lua_State* state) const noexcept -> void;
};

///
///
auto state_closer::operator()(lua_State* state) const noexcept -> void
{
  lua_close(state);
}

///
/// A Lua state owned for the length of a test.
///
using state_uptr_t = std::unique_ptr<lua_State, state_closer>;

///
/// Sets a flag when destroyed, as evidence that the frame holding it was
/// unwound rather than jumped over.
///
class unwind_witness final
{
public:
  ///
  /// Ctor.
  /// \param unwound Set when this is destroyed; must outlive it.
  ///
  explicit unwind_witness(bool& unwound);

  unwind_witness(const unwind_witness&) = delete;
  unwind_witness(unwind_witness&&) = delete;

  ///
  /// Dtor, setting the flag.
  ///
  ~unwind_witness() noexcept;

  auto operator=(const unwind_witness&) -> unwind_witness& = delete;
  auto operator=(unwind_witness&&) -> unwind_witness& = delete;

private:
  bool* unwound_;
};

///
///
unwind_witness::unwind_witness(bool& unwound)
  : unwound_{&unwound}
{
}

///
///
unwind_witness::~unwind_witness() noexcept
{
  *unwound_ = true;
}

///
/// A C function that raises a Lua error while a witness is alive in its frame.
/// The flag the witness sets is the closure's one upvalue, as light userdata.
/// \param state The calling state.
/// \return Never returns normally; lua_error() raises.
///
auto raise_past_witness(lua_State* state) -> int
{
  const auto witness = unwind_witness{*static_cast<bool*>(lua_touserdata(state, lua_upvalueindex(1)))};
  lua_pushstring(state, "raised past a witness");
  return lua_error(state);
}

} // namespace

// The version the build fetched, so a change of Lua is a change of this test.
static_assert(LUA_VERSION_NUM == 505);

SCENARIO("Lua runs a chunk and hands back its result", "[script][lua]")
{
  GIVEN("a new Lua state")
  {
    const auto state = state_uptr_t{luaL_newstate()};
    REQUIRE(state != nullptr);

    WHEN("a chunk returning a sum is run")
    {
      const auto status = luaL_dostring(state.get(), "return 1 + 1");

      THEN("it succeeds and leaves the sum on the stack")
      {
        REQUIRE(status == LUA_OK);
        REQUIRE(lua_tointeger(state.get(), -1) == 2);
      }
    }
  }
}

SCENARIO("A Lua error unwinds the C++ frames it crosses", "[script][lua]")
{
  GIVEN("a C function that raises while an object with a dtor is alive")
  {
    const auto state = state_uptr_t{luaL_newstate()};
    auto unwound = false;
    lua_pushlightuserdata(state.get(), &unwound);
    lua_pushcclosure(state.get(), &raise_past_witness, 1);

    WHEN("it is called in protected mode")
    {
      const auto status = lua_pcall(state.get(), 0, 0, 0);

      THEN("the error is reported, and the object's dtor ran")
      {
        // With Lua compiled as C, lua_error() would longjmp over the frame and
        // the dtor would never run. This is what fails if the build ever stops
        // compiling Lua as C++.
        REQUIRE(status == LUA_ERRRUN);
        REQUIRE(std::string_view{lua_tostring(state.get(), -1)} == "raised past a witness");
        REQUIRE(unwound);
      }
    }
  }
}

SCENARIO("LuaBridge3 binds C++ functions into Lua", "[script][luabridge]")
{
  GIVEN("a state with a C++ function bound as a global")
  {
    const auto state = state_uptr_t{luaL_newstate()};
    luaL_openselectedlibs(state.get(), LUA_GLIBK, 0);
    luabridge::getGlobalNamespace(state.get())
      .addFunction("add", [](const int lhs, const int rhs) -> int { return lhs + rhs; })
      .addFunction("fail", [] -> void { throw std::runtime_error{"failed in C++"}; });

    WHEN("Lua calls the function")
    {
      const auto status = luaL_dostring(state.get(), "return add(2, 3)");

      THEN("it gets the C++ result")
      {
        REQUIRE(status == LUA_OK);
        REQUIRE(lua_tointeger(state.get(), -1) == 5);
      }
    }

    // LuaBridge3 turns a std::exception into a Lua error and nothing else.
    // arude::exception is not one unless ARUDE_EXCEPTION_RUNTIME_ERROR_BASE is
    // set, so the framework's binding layer has to translate it itself; see
    // docs/script-plan.md.
    WHEN("a bound function throws a std::exception and Lua calls it through pcall")
    {
      const auto status = luaL_dostring(state.get(), "local ok, err = pcall(fail) return ok, err");

      THEN("Lua sees an error carrying the exception's message")
      {
        REQUIRE(status == LUA_OK);
        REQUIRE_FALSE(lua_toboolean(state.get(), -2));
        REQUIRE(std::string_view{lua_tostring(state.get(), -1)}.contains("failed in C++"));
      }
    }
  }
}
