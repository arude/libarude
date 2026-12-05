///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Guards the re-export list in src/arude.cppm. Nothing here includes an arude
/// header, deliberately: a module consumer must not have to, and a name missing
/// from the export list fails to compile here and nowhere else.
///

// Includes before imports, per docs/cpp-conventions.md. GCC rejects the other
// order, and Catch2 is a header library. Note that no arude header appears
// here: that a module consumer needs none is the thing being tested.
#include "test/module/header_consumer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <stdexec/execution.hpp>

// Asio is a third-party library, and a module consumer of the networking
// includes the parts of it it uses, an io_context here, as it would beside a
// header consumer. It is out of the sorted group because it is conditional.
#if !(defined ARUDE_NO_NET)
  #include <asio/io_context.hpp>
#endif // #if !(defined ARUDE_NO_NET)

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

import arude;

namespace module_test
{

///
/// Derived from the exported base, which is the only way to find out whether
/// the class itself came across rather than just the alias naming it.
///
class widget final : public arude::noncopyable
{};

///
/// Declared here rather than in a header, so the enum a module consumer
/// reflects on is one the module has never seen.
///
enum class colour
{
  red,
  green,
  blue
};

///
/// Single-bit values, for the bitwise operators the module re-exports.
///
enum class access : std::uint8_t
{
  read = 1U << 0U,
  write = 1U << 1U
};

///
/// Derived from the exported alias template, which is the only way to find out
/// whether the class template it names came across too.
/// The implementation is completed in this translation unit rather than in a
/// second one: what is under test here is the export, not the hiding, which
/// test/test_pimpl_owner.cpp covers.
///
class boxed final : private arude::pimpl_owner<boxed>
{
public:
  class impl_t;

  boxed();

  [[nodiscard]] auto value() const -> int;
};

class boxed::impl_t final
{
public:
  [[nodiscard]] auto value() const -> int;
};

///
///
auto boxed::impl_t::value() const -> int
{
  return 7;
}

///
///
boxed::boxed()
  : pimpl_owner{std::make_unique<impl_t>()}
{
}

///
///
auto boxed::value() const -> int
{
  return impl().value();
}

///
/// The bundle a module consumer announces through, declared here so that the
/// type the exported storage is instantiated with is one the module has never
/// seen.
///
struct bell_sigs final
{
  int rung = 0;
};

///
/// Derived from the exported signal_owner, which is the only way to find out
/// whether the class template the alias names came across.
///
class bell final : public arude::signal_owner<bell_sigs>
{};

///
/// Derived from the exported signal_relay, which reaches the owner through
/// arude::signal_owner_base: three exported names, and the pair only works if
/// all of them arrived.
///
class bell_ringer final : public arude::signal_relay<bell_ringer>
{
public: // Typedefs
  using sigs_t = bell_sigs;

  ///
  /// Ctor.
  /// \param owner The bell to announce through.
  ///
  explicit bell_ringer(bell& owner);

  ///
  /// Announces through the bell's bundle.
  ///
  auto ring() -> void;
};

///
///
bell_ringer::bell_ringer(bell& owner)
  : signal_relay{owner}
{
}

///
///
auto bell_ringer::ring() -> void
{
  ++sigs().rung;
}

} // namespace module_test

SCENARIO("the module exports the public interface", "[module]")
{
  GIVEN("nothing imported but arude")
  {
    THEN("the type aliases and concepts are reachable")
    {
      STATIC_REQUIRE(std::is_same_v<arude::exception_string_t, std::string>);
      STATIC_REQUIRE(arude::exception_user_data_c<int>);
      STATIC_REQUIRE(arude::exception_user_data_c<void>);
      STATIC_REQUIRE(std::is_same_v<arude::non_owning_t<module_test::widget>, module_test::widget*>);
    }

    THEN("type_name is reachable and still constexpr")
    {
      STATIC_REQUIRE(arude::type_name<int>() == "int");
    }

    THEN("type_key is reachable and tells types apart")
    {
      REQUIRE(arude::type_key<int>() == arude::type_key<int>());
      REQUIRE(arude::type_key<int>() != arude::type_key<double>());
      STATIC_REQUIRE(std::is_same_v<decltype(arude::type_key<int>()), arude::type_key_t>);
    }

    THEN("dependent_t is reachable and still transparent")
    {
      STATIC_REQUIRE(std::is_same_v<arude::dependent_t<int, module_test::widget>, module_test::widget>);
    }

    THEN("hello_world is reachable, so out-of-line definitions link")
    {
      REQUIRE(arude::hello_world(42) == 42);
    }
  }

  // A base class is only exported usefully if it can be derived from, which
  // needs the class reachable and not merely the alias that names it.
  GIVEN("a type derived from the exported noncopyable")
  {
    THEN("the copy members are gone and the move members are not")
    {
      STATIC_REQUIRE(!std::is_copy_constructible_v<module_test::widget>);
      STATIC_REQUIRE(!std::is_copy_assignable_v<module_test::widget>);
      STATIC_REQUIRE(std::is_move_constructible_v<module_test::widget>);
      STATIC_REQUIRE(std::is_move_assignable_v<module_test::widget>);
    }
  }

  // pimpl_owner is exported as an alias template, so this asks the same
  // question one step further along: an alias that named nothing reachable
  // would fail to serve as a base here.
  GIVEN("a type derived from the exported pimpl_owner")
  {
    const auto boxed = module_test::boxed{};

    THEN("the storage works and the type came out move-only")
    {
      REQUIRE(boxed.value() == 7);
      STATIC_REQUIRE(!std::is_copy_constructible_v<module_test::boxed>);
      STATIC_REQUIRE(std::is_move_constructible_v<module_test::boxed>);
    }
  }

  // The same question again for the signal classes, which are three exported
  // names rather than one: the relay finds the owner through the erased base,
  // so binding one to the other exercises all three at once.
  GIVEN("an owner and a relay built from the exported names")
  {
    auto bell = module_test::bell{};
    auto ringer = module_test::bell_ringer{bell};

    WHEN("the relay announces")
    {
      ringer.ring();

      THEN("it reached the owner's bundle")
      {
        REQUIRE(bell.sigs().rung == 1);
        STATIC_REQUIRE(std::is_base_of_v<arude::signal_owner_base, module_test::bell>);
      }
    }
  }
}

// stdexec is a header library this file includes; what it names is stdexec's.
// Everything arude below has to have come through the module.
SCENARIO("the module exports the execution support", "[module][exec]")
{
  GIVEN("a pool made through the import")
  {
    auto pool = arude::exec::thread_pool{2};

    THEN("work scheduled on it runs")
    {
      auto work = stdexec::schedule(pool.scheduler(arude::exec::priority::low)) |
                  stdexec::then([] noexcept -> int { return 42; });
      const auto [value] = stdexec::sync_wait(std::move(work)).value();
      REQUIRE(value == 42);
    }

    THEN("work scheduled through a strand on it runs")
    {
      auto serial = arude::exec::strand{1};
      auto work =
        stdexec::schedule(serial.scheduler(pool.scheduler())) | stdexec::then([] noexcept -> int { return 7; });
      const auto [value] = stdexec::sync_wait(std::move(work)).value();
      REQUIRE(value == 7);
      STATIC_REQUIRE(arude::exec::scheduler_source_c<arude::exec::source_ref<arude::exec::thread_pool>>);
    }
  }
}

SCENARIO("the module exports the watch", "[module][fs]")
{
  GIVEN("a directory with one file, watched through the import")
  {
    // A name of its own, since test/helpers would be an include of ours.
    auto random = std::random_device{};
    const auto dir = std::filesystem::temp_directory_path() / std::format("arude_module_watch_{}", random());
    std::filesystem::create_directories(dir);
    std::filesystem::create_directories(dir / "inside");

    auto ctx = arude::exec::context{2};
    auto mutex = std::mutex{};
    auto scanned = std::condition_variable{};
    auto changes = std::vector<arude::fs::change>{};
    auto done = false;
    {
      auto watch = arude::fs::watch<arude::exec::source_ref<arude::exec::context>>{
        std::array{arude::fs::scan_root{dir}}, {.notify = false}, arude::exec::source_ref{ctx}};
      const auto connection = arude::sigslot::scoped_connection{watch.sigs().changed.connect(
        [&](const std::span<const arude::fs::change> found) -> void
        {
          const auto lock = std::scoped_lock{mutex};
          changes.assign(found.begin(), found.end());
          done = true;
          scanned.notify_all();
        })};
      watch.start();

      auto lock = std::unique_lock{mutex};
      REQUIRE(scanned.wait_for(lock, std::chrono::seconds{10}, [&done] -> bool { return done; }));
    }
    std::filesystem::remove_all(dir);

    THEN("the first scan lists it")
    {
      REQUIRE(changes.size() == 1);
      REQUIRE(changes.front().kind == arude::fs::change_kind::existing);
      REQUIRE(changes.front().path.filename() == "inside");
    }
  }
}

SCENARIO("the module exports the filesystem scanning", "[module][fs]")
{
  GIVEN("nothing imported but arude")
  {
    const auto root = arude::fs::scan_root{"no_such_directory", {"*.part"}};

    THEN("a root's excludes apply")
    {
      REQUIRE_FALSE(root.includes("movie.mkv.part", {.type = arude::fs::entry_type::file}));
      REQUIRE(root.includes("movie.mkv", {.type = arude::fs::entry_type::file}));
      STATIC_REQUIRE(arude::fs::scan_roots_c<std::vector<arude::fs::scan_root>>);
    }

    THEN("a scan links, and reports a base that is not there")
    {
      const auto result = arude::fs::scan(root);
      REQUIRE(result.listing.empty());
      REQUIRE(result.errors.size() == 1);
    }

    THEN("listings compare")
    {
      auto after = arude::fs::listing_t{};
      after.insert({
        "a", arude::fs::entry{.type = arude::fs::entry_type::file, .id = {.device = 1, .index = 2}}
      });
      const auto changes = arude::fs::diff({}, after);
      REQUIRE(changes.size() == 1);
      REQUIRE(changes.front().kind == arude::fs::change_kind::created);
      REQUIRE(arude::fs::list_existing(after).front().kind == arude::fs::change_kind::existing);
    }
  }
}

// magic_enum is a dependency of the library, not of its consumers: a name that
// reached this file through <magic_enum/magic_enum.hpp> would pass here while
// arude::enum_name did not exist at all. Nothing here includes that header, so
// every name below has to have come through the module.
SCENARIO("the module exports the enum reflection", "[module]")
{
  using module_test::colour;

  GIVEN("an enumeration declared in the importing translation unit")
  {
    THEN("the names come across and are still constexpr")
    {
      STATIC_REQUIRE(arude::enum_name(colour::green) == "green");
      STATIC_REQUIRE(arude::enum_type_name<colour>() == "colour");
      STATIC_REQUIRE(arude::enum_count<colour>() == 3);
    }

    THEN("the sequence accessors come across")
    {
      STATIC_REQUIRE(arude::enum_value<colour>(0) == colour::red);
      STATIC_REQUIRE(arude::enum_values<colour>().size() == 3);
      STATIC_REQUIRE(arude::enum_names<colour>().front() == "red");
      STATIC_REQUIRE(arude::enum_entries<colour>().front().second == "red");
      STATIC_REQUIRE(arude::enum_index(colour::blue).value() == 2);
      STATIC_REQUIRE(arude::enum_integer(colour::blue) == 2);
    }

    THEN("the whole enum_cast overload set came from the one using-declaration")
    {
      STATIC_REQUIRE(arude::enum_cast<colour>(1).value() == colour::green);
      STATIC_REQUIRE(arude::enum_cast<colour>("green").value() == colour::green);
      STATIC_REQUIRE(!arude::enum_cast<colour>("GREEN").has_value());
    }

    THEN("case_insensitive is reachable and reaches the same overload")
    {
      STATIC_REQUIRE(arude::enum_cast<colour>("GREEN", arude::case_insensitive).value() == colour::green);
      STATIC_REQUIRE(arude::enum_contains<colour>("GREEN", arude::case_insensitive));
    }

    THEN("enum_contains rejects a value outside the enumeration")
    {
      STATIC_REQUIRE(arude::enum_contains(colour::red));
      STATIC_REQUIRE(!arude::enum_contains(static_cast<colour>(99)));
    }

    THEN("the concept came across")
    {
      STATIC_REQUIRE(arude::enum_c<colour>);
      STATIC_REQUIRE(!arude::enum_c<int>);
    }

    THEN("enum_cast_throw came across, both overloads")
    {
      STATIC_REQUIRE(arude::enum_cast_throw<colour>(1) == colour::green);
      REQUIRE(arude::enum_cast_throw<colour>("green") == colour::green);
      REQUIRE_THROWS_AS(arude::enum_cast_throw<colour>(99), arude::exception_base);
    }
  }
}

SCENARIO("the module exports the bitwise operators", "[module]")
{
  using module_test::access;
  using namespace arude::bitwise_operators; // NOLINT(google-build-using-namespace): block scope, as enum.hpp asks.

  GIVEN("a flag enumeration declared in the importing translation unit")
  {
    THEN("every operator came across")
    {
      STATIC_REQUIRE(arude::enum_integer(access::read | access::write) == 3U);
      STATIC_REQUIRE(((access::read | access::write) & access::write) == access::write);
      STATIC_REQUIRE((access::read ^ access::read) == access{});
      STATIC_REQUIRE((~access::read & access::write) == access::write);

      auto flags = access::read;

      flags |= access::write;
      flags &= access::write;
      flags ^= access::read;
      REQUIRE(flags == (access::read | access::write));
    }
  }
}

SCENARIO("the module exports the exception types", "[module]")
{
  GIVEN("an exception built through the module")
  {
    const auto ex = arude::exception{"module failure"};

    THEN("the accessors work")
    {
      REQUIRE(ex.str() == "module failure");
      REQUIRE(ex.stack().empty() != arude::stacktrace_available);
      REQUIRE(std::string_view{ex.where().file_name()}.contains("test_module.cpp"));
    }

    THEN("it is an exception_base, so the base type came across too")
    {
      STATIC_REQUIRE(std::is_base_of_v<arude::exception_base, decltype(ex)>);
    }
  }

  GIVEN("an exception carrying a payload")
  {
    const auto ex = arude::exception{"failed", 42};

    THEN("the class template and its deduction guide came across")
    {
      STATIC_REQUIRE(std::is_same_v<decltype(ex)::user_data_t, int>);
      REQUIRE(ex.data() == 42);
    }
  }
}

// The point of the whole arrangement: the specializations live in the module
// purview, so formatting works without the consumer including anything. If they
// were left in the global module fragment a conforming compiler would discard
// them, and this is what catches that.
SCENARIO("the module carries the formatter specializations", "[module]")
{
  GIVEN("an arude exception")
  {
    const auto ex = arude::exception{"formatted"};

    THEN("it is formattable without including a single arude header")
    {
      STATIC_REQUIRE(std::formattable<arude::exception_base, char>);
      REQUIRE(std::format("{}", static_cast<const arude::exception_base&>(ex)).contains("formatted"));
    }

    THEN("the source_location formatter came across as well")
    {
      REQUIRE(std::format("{}", ex.where()).contains("test_module.cpp"));
    }
  }
}

SCENARIO("the module exports both exception_report overloads", "[module]")
{
  GIVEN("an exception in flight")
  {
    auto report = arude::exception_string_t{};

    try
    {
      throw arude::exception{"reported"};
    }
    catch(...)
    {
      report = arude::exception_report();
    }

    THEN("the no-argument overload is reachable")
    {
      REQUIRE(report.contains("reported"));
    }
  }

  GIVEN("a captured exception")
  {
    auto eptr = std::exception_ptr{};

    try
    {
      throw arude::exception{"captured"};
    }
    catch(...)
    {
      eptr = std::current_exception();
    }

    THEN("the exception_ptr overload came from the same using-declaration")
    {
      REQUIRE(arude::exception_report(eptr).contains("captured"));
    }
  }
}

SCENARIO("the module exports exception_message", "[module]")
{
  GIVEN("an exception in flight")
  {
    auto message = arude::exception_string_t{};

    try
    {
      throw arude::exception{"message only"};
    }
    catch(...)
    {
      message = arude::exception_message();
    }

    THEN("its message comes back alone")
    {
      REQUIRE(message == "message only");
    }
  }
}

// A module consumer and a header consumer must agree on what arude::exception
// is. They do because the headers are included in the global module fragment,
// so the type keeps global-module linkage. Were it attached to the module, this
// throw would walk straight past the typed handler into catch(...).
SCENARIO("a throw from a header consumer is caught by an importer", "[module]")
{
  GIVEN("an exception thrown by a translation unit that included the header")
  {
    auto caught_typed = false;
    auto message = arude::exception_string_t{};

    try
    {
      throw_from_header_translation_unit();
    }
    catch(const arude::exception_base& ex)
    {
      caught_typed = true;
      message = ex.str();
    }
    catch(...) // NOLINT(bugprone-empty-catch): reaching here is the failure.
    {
    }

    THEN("the typed handler catches it, so both see one type")
    {
      REQUIRE(caught_typed);
      REQUIRE(message == "thrown from a header consumer");
    }
  }
}

// Every name in arude::sigslot, through the module only. The signal is
// instantiated here with a signature, a slot and a tracked type the module has
// never seen, so what came across has to be the templates and not a few
// instantiations of them.
SCENARIO("the module exports the signals and slots", "[module][sigslot]")
{
  namespace ss = arude::sigslot;

  GIVEN("a signal with the default collector and thread policy")
  {
    auto signal = ss::sig<int(int)>{};
    const auto tracked = std::make_shared<int>(10);
    const auto scoped = ss::scoped_connection{signal.connect([](int value) -> int { return value; })};
    const auto grouped =
      signal.connect([](int value) -> int { return value * 2; }, ss::group{-1}, ss::at_front, tracked);
    const auto extended = signal.connect_extended(
      [](ss::connection& self, int value) -> int
      {
        self.disconnect();
        return value * 3;
      },
      ss::at_back);

    THEN("it calls its slots in group order and collects a vector")
    {
      STATIC_REQUIRE(std::is_void_v<ss::sig<void(), ss::default_collector_policy_t>::result_t>);
      STATIC_REQUIRE(ss::thread_policy_c<ss::default_thread_policy_t>);
      REQUIRE(signal(1) == std::vector{2, 1, 3});
      REQUIRE(signal(1) == std::vector{2, 1});

      const auto block = ss::scoped_block{scoped.get()};
      REQUIRE(signal(1) == std::vector{2});
    }
  }

  GIVEN("a signal with each collector and policy named")
  {
    auto summed = ss::sig<int(), ss::sum, ss::single_thread>{};
    auto last = ss::sig<int(), ss::last, ss::multi_thread>{};
    auto every = ss::sig<bool(), ss::all_of>{};
    auto some = ss::sig<bool(), ss::any_of>{};
    auto every_called = ss::sig<bool(), ss::and_all>{};
    auto some_called = ss::sig<bool(), ss::or_all>{};
    auto discarded = ss::sig<int(), ss::discard>{};
    auto collected = ss::sig<int(), ss::to_vector>{};

    THEN("each collects as its name says")
    {
      REQUIRE(summed() == 0);
      REQUIRE(last() == std::nullopt);
      REQUIRE(every());
      REQUIRE_FALSE(some());
      REQUIRE(every_called());
      REQUIRE_FALSE(some_called());
      discarded();
      REQUIRE(collected().empty());
      STATIC_REQUIRE(ss::collector_c<ss::discard, std::vector<ss::void_result>>);
      STATIC_REQUIRE(ss::placement::front == ss::at_front);
    }
  }
}

// Guarded the way src/arude.cppm guards the export list itself: with the
// configuration support declined there is nothing here to reach. The macro
// arrives from the library target, so this file still includes no arude header.
#if !(defined ARUDE_NO_CONFIG)

namespace module_test
{

///
/// Version 1 of a module consumer's own section.
///
struct net_v1
{
  ///
  /// The version this type is stored at.
  ///
  static constexpr auto version = std::uint32_t{1};

  ///
  /// Host to reach.
  ///
  std::string host;
};

///
/// Version 2 of the same section, upgraded from version 1.
///
struct net_v2
{
  ///
  /// The version before this one.
  ///
  using previous_t = net_v1;

  ///
  /// \see net_v1::version
  ///
  static constexpr auto version = std::uint32_t{2};

  ///
  /// \param old Version 1. Not retained.
  /// \return The same section as version 2.
  ///
  static auto upgrade(const net_v1& old) -> net_v2 { return {.hostname = old.host, .port = 443}; }

  ///
  /// \param value Version 2. Not retained.
  /// \return The same section as version 1, without the port.
  ///
  static auto downgrade(const net_v2& value) -> net_v1 { return {.host = value.hostname}; }

  ///
  /// Host to reach, renamed from version 1's host.
  ///
  std::string hostname;

  ///
  /// Port to reach it on. New in version 2.
  ///
  std::uint16_t port = 0;
};

} // namespace module_test

SCENARIO("the module exports the configuration interface", "[module][config]")
{
  GIVEN("nothing imported but arude")
  {
    THEN("the concepts came across")
    {
      STATIC_REQUIRE(arude::config::section_c<module_test::net_v1>);
      STATIC_REQUIRE(arude::config::upgradable_c<module_test::net_v2>);
      STATIC_REQUIRE_FALSE(arude::config::upgradable_c<module_test::net_v1>);
      STATIC_REQUIRE(arude::config::downgradable_c<module_test::net_v2>);
      STATIC_REQUIRE(arude::config::downgradable_to_c<module_test::net_v2, module_test::net_v1>);
      STATIC_REQUIRE_FALSE(arude::config::downgradable_to_c<module_test::net_v1, module_test::net_v2>);
    }

    THEN("an empty document can be made in every format")
    {
      for(const auto format :
          {arude::config::file_format::toml, arude::config::file_format::json, arude::config::file_format::xml})
      {
        REQUIRE(arude::config::document{format}.format() == format);
      }
    }
    THEN("a single-part document can be made")
    {
      const auto file = arude::config::document{arude::config::file_format::toml, arude::config::part_mode::single};
      REQUIRE(file.parts() == arude::config::part_mode::single);
      REQUIRE_FALSE(file.contains());
    }
  }
}

// The section types are reflected here, in the importer, so this is what
// proves reflect-cpp's templates survived in the module's global fragment.
SCENARIO("a module consumer reads and writes its own section", "[module][config]")
{
  GIVEN("a document holding version 1 of the consumer's section")
  {
    auto file =
      arude::config::document::parse("[net]\nversion = 1\nhost = \"old-host\"\n", arude::config::file_format::toml);

    WHEN("it is read as version 2")
    {
      const auto net = file.get<module_test::net_v2>("net");

      THEN("it was upgraded, the rename included")
      {
        REQUIRE(net.hostname == "old-host");
        REQUIRE(net.port == 443);
      }

      THEN("writing it back stores version 2")
      {
        file.set("net", net);

        REQUIRE(file.version("net") == 2);
      }

      THEN("writing it back as version 1 restores what was read")
      {
        file.set_as<module_test::net_v1>("net", net);

        REQUIRE(file.version("net") == 1);
        REQUIRE(file.get<module_test::net_v1>("net").host == "old-host");
      }
    }

    WHEN("a section that is not there is read")
    {
      THEN("the error is reported as not_found")
      {
        try
        {
          std::ignore = file.get<module_test::net_v2>("missing");
          FAIL("get() did not throw");
        }
        catch(const arude::config::exception_t& ex)
        {
          REQUIRE(ex.data() == arude::config::config_error::not_found);
        }
      }
    }
  }

  GIVEN("a configuration error")
  {
    THEN("it formats as its name, which is what the formatter anchor is for")
    {
      REQUIRE(std::format("{}", arude::config::config_error::io_error) == "io_error");
      STATIC_REQUIRE(arude::enum_name(arude::config::config_error::not_found) == "not_found");
    }
  }
}

#endif // #if !(defined ARUDE_NO_CONFIG)

// Guarded the way src/arude.cppm guards the SQLite wrapper's exports, which go
// the other way round from the configuration support's: present only in a
// build that asked for them.
#if (defined ARUDE_ENABLE_SQLITE)

SCENARIO("the module exports the SQLite wrapper", "[module][sqlite]")
{
  GIVEN("a database in memory, opened through the module")
  {
    auto db = arude::sqlite::database::open_in_memory();

    THEN("a statement binds and reads as checked types")
    {
      STATIC_REQUIRE(arude::sqlite::bindable_c<std::string_view>);
      STATIC_REQUIRE(arude::sqlite::readable_c<std::optional<int>>);

      auto query = db.prepare("SELECT ?1, ?2");
      query.bind(1, 7).bind(2, "seven");
      REQUIRE(query.step());
      REQUIRE(query.row<int, std::string>() == std::tuple<int, std::string>{7, "seven"});
    }

    THEN("a transaction rolls back unless committed")
    {
      db.execute("CREATE TABLE t (v INTEGER)");
      {
        auto work = db.begin(arude::sqlite::transaction_mode::immediate);
        db.execute("INSERT INTO t VALUES (1)");
      }
      auto count = db.prepare("SELECT count(*) FROM t");
      REQUIRE(count.step());
      REQUIRE(count.get<int>(0) == 0);
    }

    THEN("a savepoint rolls back unless released, and a column reads by name")
    {
      db.execute("CREATE TABLE t (v INTEGER)");
      {
        auto attempt = db.begin_savepoint("attempt");
        db.execute("INSERT INTO t VALUES (1)");
      }
      auto count = db.prepare("SELECT count(*) AS n FROM t");
      REQUIRE(count.step());
      REQUIRE(count.get<int>("n") == 0);
    }

    THEN("an error carries its kind, which formats as its name")
    {
      try
      {
        db.execute("nonsense");
        FAIL("execute() did not throw");
      }
      catch(const arude::sqlite::exception_t& ex)
      {
        REQUIRE(ex.data() == arude::sqlite::sqlite_error::invalid_sql);
        REQUIRE(std::format("{}", ex.data()) == "invalid_sql");
      }
    }
  }
}

#endif // #if (defined ARUDE_ENABLE_SQLITE)

// Guarded the way src/arude.cppm guards the scripting's exports.
#if !(defined ARUDE_NO_SCRIPT)

SCENARIO("the module exports the scripting", "[module][script]")
{
  GIVEN("a context and an engine, made through the module")
  {
    auto lua = arude::script::context::create();
    auto engine = arude::script::engine::start();

    THEN("chunks run, and results come back written as arude.inspect writes them")
    {
      REQUIRE(lua.evaluate("1 + 1") == "2");
      REQUIRE(
        engine.call([](arude::script::context& core) -> std::string { return core.evaluate("'core'"); }) == "\"core\"");
      REQUIRE(arude::script::vfs::is_valid_path("addon:/main.lua"));
    }

    THEN("an error carries its kind, which formats as its name")
    {
      try
      {
        lua.run("error('broken')", "module");
        FAIL("run() did not throw");
      }
      catch(const arude::script::exception_t& ex)
      {
        REQUIRE(ex.data() == arude::script::script_error::runtime);
        REQUIRE(std::format("{}", ex.data()) == "runtime");
      }
    }
  }
}

#endif // #if !(defined ARUDE_NO_SCRIPT)

#if !(defined ARUDE_NO_NET)

SCENARIO("a module consumer runs a com_prot session over a memory_io", "[module][net]")
{
  GIVEN("a client and a host linked in memory")
  {
    auto context = asio::io_context{};
    auto client = arude::net::com_prot{context.get_executor()};
    auto host = arude::net::com_prot{context.get_executor()};
    auto received = std::vector<std::byte>{};
    host.on_message(
      arude::net::message_id_t{7},
      [&received](arude::net::received_message message) -> void { received = std::move(message.body); });
    auto [a, b] = arude::net::memory_io::make_pair(context.get_executor());
    host.host(std::move(b));
    client.connect(std::move(a));

    WHEN("the client sends a message")
    {
      client.send(arude::net::message_id_t{7}, std::vector{std::byte{1}, std::byte{2}}, {.channel = 1});
      for(auto turns = 0; received.empty() && turns < 1000; ++turns)
      {
        context.run_one_for(std::chrono::milliseconds{5});
      }

      THEN("the host gets it, and the names a consumer needs all came across")
      {
        REQUIRE(received == std::vector{std::byte{1}, std::byte{2}});
        REQUIRE(client.state() == arude::net::com_state::connected);
        REQUIRE(host.role() == arude::net::com_role::host);
        STATIC_REQUIRE(arude::net::channel_count == 8);
        STATIC_REQUIRE(arude::net::max_message_id == 1023);
      }
    }
  }
}

#endif // #if !(defined ARUDE_NO_NET)
