///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude/script/bind.hpp: modules, functions, properties, values, enums,
/// aggregates and types, what is recorded about them, deprecation and path
/// parameters. Checks inside Lua are made with assert().
///

#include "arude/exception.hpp"
#include "arude/log.hpp"
#include "arude/script/bind.hpp"
#include "arude/script/context.hpp"
#include "arude/script/registry.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs.hpp"
#include "arude/script/vfs_backend.hpp"
#include "arude/type_name.hpp"
#include "test/helpers/log_recorder.hpp"

// Lua's header comes first, in a block of its own, as bind.hpp has it.
#include <lua.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace
{

///
/// How a player loops.
///
enum class loop_mode : std::uint8_t
{
  none,
  one,
  all
};

///
/// A failure a bound function reports through std::expected.
///
enum class load_error : std::uint8_t
{
  not_found,
  bad_format
};

///
/// An aggregate that crosses as a table.
///
struct track_info final
{
  std::string title;
  double length = 0.0;
  std::optional<int> year;
};

///
/// A class that crosses as userdata.
///
class playlist_item final
{
public:
  ///
  /// \param title The title.
  ///
  explicit playlist_item(std::string title);

  ///
  /// \return The title.
  ///
  [[nodiscard]] auto title() const -> std::string;

  ///
  /// \param title The new title.
  ///
  auto title(std::string title) -> void;

  ///
  /// \param times How often.
  /// \return The title, repeated.
  ///
  [[nodiscard]] auto repeat(int times) const -> std::string;

  // Public, to be bound as fields.
  // NOLINTBEGIN(cppcoreguidelines-non-private-member-variables-in-classes,misc-non-private-member-variables-in-classes)
  int rating = 3;
  int plays = 0;
  // NOLINTEND(cppcoreguidelines-non-private-member-variables-in-classes,misc-non-private-member-variables-in-classes)

private:
  std::string title_;
};

///
///
playlist_item::playlist_item(std::string title)
  : title_{std::move(title)}
{
}

///
///
auto playlist_item::title() const -> std::string
{
  return title_;
}

///
///
auto playlist_item::title(std::string title) -> void
{
  title_ = std::move(title);
}

///
///
auto playlist_item::repeat(const int times) const -> std::string
{
  auto text = std::string{};
  for(auto time = 0; time < times; ++time)
  {
    text.append(title_);
  }
  return text;
}

///
/// The object a module's member functions are bound to.
///
class player final
{
public:
  ///
  /// \param seconds Where to seek to.
  ///
  auto seek(double seconds) -> void;

  ///
  /// \return The position.
  ///
  [[nodiscard]] auto position() const -> double;

  ///
  /// \return The volume.
  ///
  [[nodiscard]] auto volume() const -> int;

  ///
  /// \param volume The new volume.
  ///
  auto volume(int volume) -> void;

private:
  double position_ = 0.0;
  int volume_ = 50;
};

///
///
auto player::seek(const double seconds) -> void
{
  position_ = seconds;
}

///
///
auto player::position() const -> double
{
  return position_;
}

///
///
auto player::volume() const -> int
{
  return volume_;
}

///
///
auto player::volume(const int volume) -> void
{
  volume_ = volume;
}

///
/// A tally whose members are noexcept, as the signature of each is read.
///
class tally final
{
public:
  ///
  /// \param amount What to add.
  ///
  auto add(int amount) noexcept -> void;

  ///
  /// \return The total.
  ///
  [[nodiscard]] auto total() const noexcept -> int;

private:
  int total_ = 0;
};

///
///
auto tally::add(const int amount) noexcept -> void
{
  total_ += amount;
}

///
///
auto tally::total() const noexcept -> int
{
  return total_;
}

///
/// \param value A number.
/// \return It doubled; a noexcept free function, bound by pointer.
///
auto doubled(const int value) noexcept -> int
{
  return value * 2;
}

///
/// A backend with no files that says whether it can be written.
///
class empty_backend final : public arude::script::vfs_backend
{
public:
  ///
  /// \param writable Whether it can be written.
  ///
  explicit empty_backend(bool writable);

private:
  ///
  /// \copydoc arude::script::vfs_backend::do_read
  ///
  [[nodiscard]] auto do_read(std::string_view relative) const
    -> std::expected<std::string, arude::script::script_error> override;

  ///
  /// \copydoc arude::script::vfs_backend::do_list
  ///
  [[nodiscard]] auto do_list(std::string_view relative) const
    -> std::expected<std::vector<arude::script::vfs_entry>, arude::script::script_error> override;

  ///
  /// \copydoc arude::script::vfs_backend::do_info
  ///
  [[nodiscard]] auto do_info(std::string_view relative) const
    -> std::expected<arude::script::vfs_info, arude::script::script_error> override;

  ///
  /// \copydoc arude::script::vfs_backend::do_is_writable
  ///
  [[nodiscard]] auto do_is_writable() const -> bool override;

  bool writable_;
};

///
///
empty_backend::empty_backend(const bool writable)
  : writable_{writable}
{
}

///
///
auto empty_backend::do_read([[maybe_unused]] const std::string_view relative) const
  -> std::expected<std::string, arude::script::script_error>
{
  return std::unexpected{arude::script::script_error::not_found};
}

///
///
auto empty_backend::do_list([[maybe_unused]] const std::string_view relative) const
  -> std::expected<std::vector<arude::script::vfs_entry>, arude::script::script_error>
{
  return std::unexpected{arude::script::script_error::not_found};
}

///
///
auto empty_backend::do_info([[maybe_unused]] const std::string_view relative) const
  -> std::expected<arude::script::vfs_info, arude::script::script_error>
{
  return std::unexpected{arude::script::script_error::not_found};
}

///
///
auto empty_backend::do_is_writable() const -> bool
{
  return writable_;
}

///
/// Runs code and returns the error it raised.
/// \param lua The context.
/// \param code The chunk.
/// \return The message.
///
auto error_of(arude::script::context& lua, const std::string_view code) -> std::string
{
  try
  {
    lua.run(code, "test");
  }
  catch(const arude::script::exception_t& ex)
  {
    return ex.str();
  }
  FAIL("the chunk raised no error");
  return {};
}

///
/// \param call A call.
/// \return The message of the exception_t it threw, or empty.
///
auto bind_error_of(auto&& call) -> std::string
{
  try
  {
    call();
  }
  catch(const arude::script::exception_t& ex)
  {
    return ex.str();
  }
  return {};
}

} // namespace

///
/// track_info crosses as a table.
///
template<>
inline constexpr bool arude::script::converts_as_table<track_info> = true;

SCENARIO("Functions bound into a module are called from Lua", "[script][bind]")
{
  GIVEN("a module of free functions and lambdas")
  {
    auto lua = arude::script::context::create();
    arude::script::module(lua, "math2")
      .function("add", [](const int a, const int b) -> int { return a + b; })
      .function("greet", [](const std::string& name) -> std::string { return "hello " + name; })
      .function("pair", [](const int value) -> std::tuple<int, int> { return {value, value * 2}; })
      .function("nothing", [] -> void {})
      .function("fail", [] -> int { throw arude::exception{"no such thing"}; })
      .function("fail_plain", [] -> int { throw std::runtime_error{"plain failure"}; });

    THEN("they take and return values as Lua does")
    {
      REQUIRE(lua.evaluate("math2.add(40, 2)") == "42");
      REQUIRE(lua.evaluate("math2.greet('lua')") == "\"hello lua\"");
      REQUIRE(lua.evaluate("math2.pair(4)") == "4, 8");
      REQUIRE(lua.evaluate("math2.nothing()").empty());
    }

    THEN("what they throw is a Lua error that pcall catches")
    {
      REQUIRE_NOTHROW(lua.run(
        "local ok, err = pcall(math2.fail); assert(not ok); assert(err:find('no such thing', 1, true), err)", "test"));
      REQUIRE_NOTHROW(lua.run(
        "local ok, err = pcall(math2.fail_plain); assert(not ok); assert(err:find('plain failure', 1, true), err)",
        "test"));
      REQUIRE(error_of(lua, "math2.add('x', 1)").contains("argument #1"));
    }

    THEN("the module is read-only, and lists its members")
    {
      REQUIRE(error_of(lua, "math2.add = nil").contains("cannot change 'add' in math2, which is read-only"));
      REQUIRE(error_of(lua, "math2.extra = 1").contains("cannot change 'extra'"));
      REQUIRE(error_of(lua, "rawset(math2, 'add', 1)").contains("read-only"));
      REQUIRE(lua.evaluate("getmetatable(math2)") == "false");
      REQUIRE(lua.evaluate("math2.missing") == "nil");
      REQUIRE_NOTHROW(lua.run(
        "local names = {} for name in pairs(math2) do names[#names + 1] = name end "
        "table.sort(names) assert(table.concat(names, ',') == 'add,fail,fail_plain,greet,nothing,pair')",
        "test"));
      REQUIRE(lua.evaluate("tostring(math2)").starts_with("\"math2: "));
    }
  }

  GIVEN("a module bound to an object")
  {
    auto lua = arude::script::context::create();
    auto host = player{};
    arude::script::module(lua, "player", host)
      .function("seek", &player::seek)
      .property("position", &player::position)
      .property(
        "volume",
        static_cast<int (player::*)() const>(&player::volume),
        static_cast<void (player::*)(int)>(&player::volume))
      .value("max_volume", 100)
      .value("name", std::string{"mpv"});

    THEN("member functions and properties reach the object")
    {
      lua.run("player.seek(12.5)", "test");
      REQUIRE(host.position() == 12.5);
      REQUIRE(lua.evaluate("player.position") == "12.5");
      lua.run("player.volume = 80", "test");
      REQUIRE(host.volume() == 80);
      REQUIRE(lua.evaluate("player.volume, player.max_volume, player.name") == "80, 100, \"mpv\"");
    }

    THEN("a property without a setter cannot be written")
    {
      REQUIRE(error_of(lua, "player.position = 1").contains("player.position is read-only"));
    }

    THEN("arude.inspect shows the module with its current values")
    {
      REQUIRE(lua.evaluate("arude.inspect(player)").contains("volume = 50"));
    }
  }
}

SCENARIO("Callables that are noexcept bind as the others do", "[script][bind]")
{
  GIVEN("a module of a noexcept free function, lambda and members")
  {
    auto lua = arude::script::context::create();
    auto host = tally{};
    arude::script::module(lua, "tally", host)
      .function("doubled", &doubled)
      .function("negated", [](const int value) noexcept -> int { return -value; })
      .function("add", &tally::add)
      .property("total", &tally::total);

    THEN("they are called from Lua")
    {
      REQUIRE(lua.evaluate("tally.doubled(21), tally.negated(5)") == "42, -5");
      lua.run("tally.add(3) tally.add(4)", "test");
      REQUIRE(host.total() == 7);
      REQUIRE(lua.evaluate("tally.total") == "7");
    }
  }
}

SCENARIO("Modules nest, and names are checked", "[script][bind]")
{
  GIVEN("a context")
  {
    auto lua = arude::script::context::create();

    WHEN("a nested module is bound")
    {
      arude::script::module(lua, "app.tools").function("twice", [](const int value) -> int { return value * 2; });

      THEN("its parents are created as modules")
      {
        REQUIRE(lua.evaluate("app.tools.twice(21)") == "42");
        REQUIRE(lua.bindings().find("app") != nullptr);
        REQUIRE(lua.bindings().find("app")->kind == arude::script::element_kind::module);
        REQUIRE(error_of(lua, "app.tools = nil").contains("read-only"));
      }

      THEN("opening it again adds to it")
      {
        arude::script::module(lua, "app.tools").value("version", 2);
        REQUIRE(lua.evaluate("app.tools.version") == "2");
      }
    }

    THEN("invalid and taken names are refused")
    {
      REQUIRE(bind_error_of([&lua] -> void { std::ignore = arude::script::module(lua, "bad name"); })
                .contains("not a valid module path"));
      REQUIRE(bind_error_of([&lua] -> void { std::ignore = arude::script::module(lua, "string"); })
                .contains("taken by something that is not a module"));
      REQUIRE(bind_error_of([&lua] -> void { std::ignore = arude::script::module(lua, "end"); })
                .contains("not a valid module path"));
      auto tools = arude::script::module(lua, "tools");
      tools.value("x", 1);
      REQUIRE(bind_error_of([&tools] -> void { tools.value("x", 2); }).contains("bound already"));
      REQUIRE(bind_error_of([&tools] -> void { tools.value("not valid", 2); }).contains("not a valid name"));
    }
  }
}

SCENARIO("std::expected becomes a value, or nil and an error object", "[script][bind]")
{
  GIVEN("functions returning std::expected")
  {
    auto lua = arude::script::context::create();
    arude::script::module(lua, "files")
      .function(
        "load",
        [](const std::string& name) -> std::expected<std::string, load_error>
        {
          if(name == "good")
          {
            return "content";
          }
          return std::unexpected{name == "bad" ? load_error::bad_format : load_error::not_found};
        })
      .function(
        "check",
        [](const bool ok) -> std::expected<void, std::string>
        {
          if(ok)
          {
            return {};
          }
          return std::unexpected{std::string{"not ok"}};
        });

    THEN("success returns the value")
    {
      REQUIRE(lua.evaluate("files.load('good')") == "\"content\", nil");
      REQUIRE(lua.evaluate("files.check(true)") == "true, nil");
    }

    THEN("failure returns nil and the error")
    {
      REQUIRE_NOTHROW(lua.run(
        "local text, err = files.load('missing') "
        "assert(text == nil) assert(err.code == 'not_found') assert(err.message == 'not found') "
        "assert(tostring(err) == 'not found')",
        "test"));
      REQUIRE(lua.evaluate("select(2, files.load('bad')).code") == "\"bad_format\"");
      REQUIRE(lua.evaluate("files.check(false)") == "nil, \"not ok\"");
    }
  }
}

SCENARIO("Enums, aggregates and types cross into Lua", "[script][bind]")
{
  GIVEN("a module with an enum, an aggregate and a type")
  {
    auto lua = arude::script::context::create();
    arude::script::module(lua, "media")
      .enumeration<loop_mode>("loop_mode")
      .aggregate<track_info>("track_info")
      .type<playlist_item>(
        "playlist_item",
        [](arude::script::type_builder<playlist_item>& type) -> void
        {
          type.property("title", static_cast<std::string (playlist_item::*)() const>(&playlist_item::title))
            .doc("Shown in the playlist.");
          type.property("rating", &playlist_item::rating);
          type.property("plays", &playlist_item::plays, arude::script::writable);
          type.function("repeat_title", &playlist_item::repeat).params("times");
        })
      .function(
        "next_mode",
        [](const loop_mode mode) -> loop_mode { return mode == loop_mode::all ? loop_mode::none : loop_mode::all; })
      .function("track", [] -> track_info { return {.title = "Song", .length = 3.5, .year = 1999}; })
      .function("length_of", [](const track_info& track) -> double { return track.length; })
      .function("item", [] -> playlist_item { return playlist_item{"first"}; });

    THEN("an enum is a read-only table of names, and its values are checked")
    {
      REQUIRE(lua.evaluate("media.loop_mode.all, media.loop_mode.none") == "2, 0");
      REQUIRE(lua.evaluate("media.next_mode(media.loop_mode.all)") == "0");
      REQUIRE(lua.evaluate("arude.enum.name(media.loop_mode, media.next_mode(0))") == "\"all\"");
      REQUIRE(error_of(lua, "media.next_mode(7)").contains("argument #1"));
      REQUIRE(error_of(lua, "media.loop_mode.all = 5").contains("read-only"));
    }

    THEN("an aggregate is a table, both ways")
    {
      REQUIRE_NOTHROW(lua.run(
        "local t = media.track() assert(t.title == 'Song') assert(t.length == 3.5) assert(t.year == 1999)", "test"));
      REQUIRE(lua.evaluate("media.length_of({title = 'x', length = 2.25})") == "2.25");
      REQUIRE(error_of(lua, "media.length_of({title = 'x'})").contains("argument #1"));
    }

    THEN("a type is userdata with its members")
    {
      REQUIRE(lua.evaluate("media.item().title") == "\"first\"");
      REQUIRE(lua.evaluate("media.item():repeat_title(2)") == "\"firstfirst\"");
      REQUIRE(lua.evaluate("media.item().rating") == "3");
      REQUIRE_NOTHROW(lua.run("local item = media.item() item.plays = 4 assert(item.plays == 4)", "test"));
      REQUIRE_FALSE(error_of(lua, "media.item().rating = 1").empty());
      REQUIRE_FALSE(error_of(lua, "media.item().title = 'x'").empty());
    }

    THEN("everything is recorded")
    {
      const auto& bindings = lua.bindings();
      REQUIRE(bindings.find("media.loop_mode")->kind == arude::script::element_kind::enumeration);
      REQUIRE(bindings.find("media.loop_mode.one")->literal == "1");
      REQUIRE(bindings.find("media.track_info.year")->type == "integer?");
      REQUIRE(bindings.find("media.playlist_item.title")->doc == "Shown in the playlist.");
      REQUIRE(bindings.find("media.playlist_item.plays")->writable);
      REQUIRE(bindings.find("media.playlist_item.repeat_title")->parameters.at(0).name == "times");
      REQUIRE(bindings.find("media.next_mode")->parameters.at(0).type == "media.loop_mode");
      REQUIRE(bindings.find("media.track")->results.at(0) == "media.track_info");
      REQUIRE(bindings.lua_name(arude::type_name<playlist_item>()) == "media.playlist_item");
    }
  }

  GIVEN("a function taking a class that is not bound")
  {
    auto lua = arude::script::context::create();

    THEN("binding it fails, naming the type")
    {
      REQUIRE(bind_error_of(
                [&lua] -> void
                {
                  arude::script::module(lua, "media")
                    .function("take", [](const playlist_item& item) -> std::string { return item.title(); });
                })
                .contains("playlist_item"));
    }
  }
}

SCENARIO("Documentation and parameters are recorded for the stubs", "[script][bind]")
{
  GIVEN("a documented function")
  {
    auto lua = arude::script::context::create();
    arude::script::module(lua, "docs")
      .doc("Documented things.")
      .function("scale", [](const double value, const double factor) -> double { return value * factor; })
      .doc("Scales a value.")
      .params("value", "factor");

    THEN("the registry holds it")
    {
      const auto* const scale = lua.bindings().find("docs.scale");
      REQUIRE(scale != nullptr);
      REQUIRE(scale->doc == "Scales a value.");
      REQUIRE(scale->parameters.size() == 2);
      REQUIRE(scale->parameters.at(1).name == "factor");
      REQUIRE(scale->parameters.at(1).type == "number");
      REQUIRE(scale->results == std::vector<std::string>{"number"});
      REQUIRE(lua.bindings().find("docs")->doc == "Documented things.");
    }

    THEN("too many names are refused")
    {
      auto docs = arude::script::module(lua, "docs");
      docs.function("one", [](const int value) -> int { return value; });
      REQUIRE(bind_error_of([&docs] -> void { docs.params("a", "b"); }).contains("more names"));
    }
  }

  GIVEN("a function written against Lua's C API")
  {
    auto lua = arude::script::context::create();
    arude::script::module(lua, "raw")
      .function(
        "count",
        [](lua_State* const state) -> int
        {
          lua_pushinteger(state, lua_gettop(state));
          return 1;
        })
      .params("...")
      .returns("integer")
      .function("throws", [](lua_State*) -> int { throw arude::exception{"raw failure"}; });

    THEN("it is called with its arguments, and what it throws is a Lua error")
    {
      REQUIRE(lua.evaluate("raw.count(1, 2, 3)") == "3");
      REQUIRE(error_of(lua, "raw.throws()").contains("raw failure"));
      REQUIRE(lua.bindings().find("raw.count")->variadic);
      REQUIRE(lua.bindings().find("raw.count")->results.at(0) == "integer");
    }
  }
}

SCENARIO("A deprecated element warns on its first use", "[script][bind]")
{
  GIVEN("a module with deprecated members")
  {
    const auto records = test_helpers::log_recorder{};
    {
      const auto session = arude::log_session::start(test_helpers::callback_log_config());
      auto lua = arude::script::context::create();
      arude::script::module(lua, "old")
        .function("seek", [](const double seconds) -> double { return seconds; })
        .deprecated(6, "old.seek_to")
        .property("level", [] -> int { return 1; })
        .deprecated(7)
        .type<playlist_item>(
          "item",
          [](arude::script::type_builder<playlist_item>& type) -> void
          { type.function("repeat_title", &playlist_item::repeat).deprecated(8); })
        .function("make_item", [] -> playlist_item { return playlist_item{"x"}; });
      lua.run(
        "old.seek(1) old.seek(2) local level = old.level local item = old.make_item() item:repeat_title(1)", "chunk");

      THEN("each is noted once, with where it was used")
      {
        const auto& uses = lua.bindings().deprecated_uses();
        REQUIRE(uses.size() == 3);
        REQUIRE(uses.at(0).path == "old.seek");
        REQUIRE(uses.at(0).removed_at == 6);
        REQUIRE(uses.at(0).where == "chunk:1");
        REQUIRE(uses.at(1).path == "old.level");
        REQUIRE(uses.at(2).path == "old.item.repeat_title");
      }
    }

    THEN("each first use is one warning on the channel lua")
    {
      const auto warnings = records.on("lua");
      REQUIRE(warnings.size() == 3);
      REQUIRE(warnings.at(0).level == arude::log_level::warn);
      REQUIRE(
        warnings.at(0).message ==
        "[deprecated] old.seek is deprecated and will be removed at API 6; use old.seek_to (chunk:1)");
    }
  }
}

SCENARIO("A path parameter is checked before the call", "[script][bind]")
{
  GIVEN("functions taking paths to read and to write")
  {
    auto lua = arude::script::context::create();
    lua.file_system().mount("addon", std::make_unique<empty_backend>(false));
    lua.file_system().mount("data", std::make_unique<empty_backend>(true));
    auto opened = std::string{};
    arude::script::module(lua, "host")
      .function("open", [&opened](const std::string& path) -> void { opened = path; })
      .path_param(1, arude::script::access::read)
      .function("save", [&opened](const int, const std::string& path) -> void { opened = path; })
      .path_param(2, arude::script::access::write);

    THEN("a path that may be used reaches the function")
    {
      lua.run("host.open('addon:/icons/play.svg')", "test");
      REQUIRE(opened == "addon:/icons/play.svg");
      lua.run("host.save(1, 'data:/notes.txt')", "test");
      REQUIRE(opened == "data:/notes.txt");
    }

    THEN("anything else is refused before the call")
    {
      opened.clear();
      REQUIRE(error_of(lua, "host.open('/etc/passwd')").contains("not a valid virtual path"));
      REQUIRE(error_of(lua, "host.open('music:/a.mp3')").contains("names no mount"));
      REQUIRE(error_of(lua, "host.open(42)").contains("a virtual path expected"));
      REQUIRE(error_of(lua, "host.save(1, 'addon:/x.txt')").contains("cannot be written"));
      REQUIRE(opened.empty());
    }
  }

  GIVEN("a value marked as a path")
  {
    auto lua = arude::script::context::create();
    auto host = arude::script::module(lua, "host");
    host.value("name", 1);

    THEN("that is refused")
    {
      REQUIRE(
        bind_error_of([&host] -> void { host.path_param(1, arude::script::access::read); }).contains("not a function"));
    }
  }
}
