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

#include <exception>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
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
/// Version 1 of a small sub-configuration a member of the consumer's root
/// carries in a versioned<> wrapper.
///
struct net_v1
{
  ///
  /// The version this type is.
  ///
  static constexpr auto config_version = arude::config::version_t{1};

  ///
  /// The host, as version 1 names it.
  ///
  std::string host = "v1-host";
};

///
/// Version 2 of the same sub-configuration.
///
struct net_v2
{
  ///
  /// The version before this one.
  ///
  using previous_t = net_v1;

  ///
  /// \see net_v1::config_version
  ///
  static constexpr auto config_version = arude::config::version_t{2};

  ///
  /// The host, as version 2 names it.
  ///
  std::string hostname = "v2-host";
};

///
/// Upgrades a network from version 1 to version 2.
/// \param val The version 1 network. Not retained.
/// \return The same network as version 2.
///
[[nodiscard]] constexpr auto upgrade(const net_v1& val) -> net_v2;

///
/// Downgrades a network from version 2 to version 1.
/// \param val The version 2 network. Not retained.
/// \return The same network as version 1.
///
[[nodiscard]] constexpr auto downgrade(const net_v2& val) -> net_v1;

///
///
constexpr auto upgrade(const net_v1& val) -> net_v2
{
  return net_v2{.hostname = val.host};
}

///
///
constexpr auto downgrade(const net_v2& val) -> net_v1
{
  return net_v1{.host = val.hostname};
}

///
/// A module consumer's own configuration, version 1.
/// Declared here rather than taken from the library, because the library ships
/// no configuration type: what has to work is the versioning machinery applied
/// to a type the module has never seen, which is what a consumer actually has.
///
struct app_config_v1
{
  ///
  /// The version this type is.
  ///
  static constexpr auto config_version = arude::config::version_t{1};

  ///
  /// Name this configuration is known by.
  ///
  std::string name = "module";

  ///
  /// Opaque payload, written as base64 text.
  ///
  arude::config::binary secret;

  ///
  /// The network member, carrying its own version.
  ///
  arude::config::versioned<net_v2> network;

  ///
  /// The day the configuration takes effect.
  ///
  std::chrono::year_month_day due{std::chrono::year{2026} / 8 / 17};
};

///
/// The same configuration, version 2.
///
struct app_config_v2
{
  ///
  /// The version before this one, which migration walks back through.
  ///
  using previous_t = app_config_v1;

  ///
  /// \see app_config_v1::config_version
  ///
  static constexpr auto config_version = arude::config::version_t{2};

  ///
  /// \see app_config_v1::name
  ///
  std::string name = "module";

  ///
  /// Host the configured service is reached at. New in version 2.
  ///
  std::string endpoint = "localhost";

  ///
  /// \see app_config_v1::secret
  ///
  arude::config::binary secret;

  ///
  /// \see app_config_v1::network
  ///
  arude::config::versioned<net_v2> network;

  ///
  /// \see app_config_v1::due
  ///
  std::chrono::year_month_day due{std::chrono::year{2026} / 8 / 17};
};

///
/// The version this consumer builds against.
///
using app_config_t = app_config_v2;

///
/// Produces a version 2 configuration from a version 1 one.
/// Found by argument-dependent lookup from arude::config::migrate, which is
/// the whole mechanism: the step lives beside the types, in the consumer's
/// namespace, and the library never sees it declared.
///
/// \param val Configuration to upgrade. Not retained.
/// \return The same configuration as version 2.
///
[[nodiscard]] constexpr auto upgrade(const app_config_v1& val) -> app_config_v2;

///
/// Produces a version 1 configuration from a version 2 one.
/// \param val Configuration to downgrade. Not retained.
/// \return The same configuration as version 1, less what version 1 cannot hold.
///
[[nodiscard]] constexpr auto downgrade(const app_config_v2& val) -> app_config_v1;

///
///
constexpr auto upgrade(const app_config_v1& val) -> app_config_v2
{
  return app_config_v2{.name = val.name, .secret = val.secret, .network = val.network, .due = val.due};
}

///
///
constexpr auto downgrade(const app_config_v2& val) -> app_config_v1
{
  return app_config_v1{.name = val.name, .secret = val.secret, .network = val.network, .due = val.due};
}

} // namespace module_test

SCENARIO("the module exports the configuration interface", "[module][config]")
{
  GIVEN("nothing imported but arude")
  {
    THEN("the concepts and the version arithmetic came across")
    {
      STATIC_REQUIRE(arude::config::configuration_c<module_test::app_config_t>);
      STATIC_REQUIRE(arude::config::transport_c<arude::config::transport_file>);
      STATIC_REQUIRE(
        std::is_same_v<arude::config::versioned<module_test::app_config_t>::value_t, module_test::app_config_t>);
      STATIC_REQUIRE(std::is_same_v<module_test::app_config_t, module_test::app_config_v2>);
      STATIC_REQUIRE(arude::config::version_of<module_test::app_config_v2>() == 2);
    }

    THEN("a config_file over the file transport is what a consumer builds on")
    {
      using file_t = arude::config::config_file<module_test::app_config_t, arude::config::transport_file>;

      STATIC_REQUIRE(std::is_same_v<file_t::value_t, module_test::app_config_t>);
      STATIC_REQUIRE(std::is_same_v<file_t::transport_t, arude::config::transport_file>);
      STATIC_REQUIRE(std::is_same_v<file_t::format_t, arude::config::toml_format>);
    }

    THEN("base64 came across and is still constexpr")
    {
      STATIC_REQUIRE(arude::config::base64_encoded_size(3) == 4);
    }

    THEN("a migration runs, so the steps came across with the types")
    {
      REQUIRE(arude::config::migrate<module_test::app_config_v2>(module_test::app_config_v1{}).endpoint == "localhost");
    }
  }
}

// A module consumer's own versioned configuration is read through the same
// machinery a header consumer's is: the text declares the version it was
// written by, and from_toml_migrated brings the root and every versioned
// member of it to the version this build has.
SCENARIO("a module consumer reads a versioned member", "[module][config]")
{
  GIVEN("text written by version 1 of the consumer's configuration, whose member is also one version behind")
  {
    static constexpr auto text = std::string_view{"version = 1\n"
                                                  "name = \"old\"\n"
                                                  "secret = \"\"\n"
                                                  "due = 2026-08-17\n"
                                                  "[network]\n"
                                                  "version = 1\n"
                                                  "host = \"old-host\"\n"};

    WHEN("it is read as the current version, migrating")
    {
      const auto read = arude::config::from_toml_migrated<module_test::app_config_t>(text);

      THEN("what version 1 carried came forward, the member's rename included")
      {
        REQUIRE(read.name == "old");
        REQUIRE(read.network.value().hostname == "old-host");
      }
    }
  }
}

// The point of the anchors in src/arude.cppm. Both specializations are found
// by name lookup here rather than inside the module, so a conforming compiler
// that pruned them would fail on this and nowhere else.
SCENARIO("the module carries the configuration specializations", "[module][config]")
{
  GIVEN("a configuration holding a binary payload")
  {
    auto payload = arude::config::binary{};
    payload.base64("Zm9v");

    const auto text = arude::config::to_toml(module_test::app_config_t{.secret = payload});

    THEN("the reflector stored it as base64, and reads it back")
    {
      REQUIRE(text.contains("Zm9v"));
      REQUIRE(arude::config::from_toml<module_test::app_config_t>(text).secret == payload);
    }

    THEN("the calendar date round-trips as a native TOML date")
    {
      REQUIRE(text.contains("due = 2026-08-17"));
      REQUIRE(
        arude::config::from_toml<module_test::app_config_t>(text).due ==
        std::chrono::year_month_day{std::chrono::year{2026} / 8 / 17});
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
