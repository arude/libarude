///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Writing a part as an older version, for an older program to read: set_as()
/// converts down the chain with each step's downgrade(), and reading it back
/// as the newer type upgrades it again.
///

#include "arude/config/config_error.hpp"
#include "arude/config/document.hpp"
#include "arude/config/section.hpp"
#include "test/configuration/helpers/config_test.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <cstdint>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace downgrade_test
{
namespace
{

using arude::config::config_error;
using arude::config::document;
using arude::config::downgradable_c;
using arude::config::downgradable_to_c;
using arude::config::file_format;
using arude::config::part_mode;

///
/// Version 1: the address as one string.
///
struct link_v1
{
  static constexpr auto version = std::uint32_t{1};

  std::string address;
};

///
/// Version 2: the address split into host and port.
///
struct link_v2
{
  using previous_t = link_v1;

  static constexpr auto version = std::uint32_t{2};

  static auto upgrade(const link_v1& old) -> link_v2;
  static auto downgrade(const link_v2& value) -> link_v1;

  std::string host;
  std::int32_t port = 0;
};

///
/// Version 3: a timeout added, which version 2 has no field for.
///
struct link_v3
{
  using previous_t = link_v2;

  static constexpr auto version = std::uint32_t{3};

  ///
  /// The timeout a section from before version 3 is read with.
  ///
  static constexpr auto default_timeout = std::int32_t{30};

  static auto upgrade(const link_v2& old) -> link_v3;
  static auto downgrade(const link_v3& value) -> link_v2;

  std::string host;
  std::int32_t port = 0;
  std::int32_t timeout = 0;
};

///
/// Version 4: upgradable, but with no way back to version 3.
///
struct link_v4
{
  using previous_t = link_v3;

  static constexpr auto version = std::uint32_t{4};

  static auto upgrade(const link_v3& old) -> link_v4;

  std::string host;
  std::int32_t port = 0;
  std::int32_t timeout = 0;
  bool secure = false;
};

///
/// Version 1 of a section recording the conversions it went through.
///
struct trail_v1
{
  static constexpr auto version = std::uint32_t{1};

  std::vector<std::string> steps;
};

///
/// Version 2 of the recording section.
///
struct trail_v2
{
  using previous_t = trail_v1;

  static constexpr auto version = std::uint32_t{2};

  static auto upgrade(const trail_v1& old) -> trail_v2;
  static auto downgrade(const trail_v2& value) -> trail_v1;

  std::vector<std::string> steps;
};

///
/// Version 3 of the recording section.
///
struct trail_v3
{
  using previous_t = trail_v2;

  static constexpr auto version = std::uint32_t{3};

  static auto upgrade(const trail_v2& old) -> trail_v3;
  static auto downgrade(const trail_v3& value) -> trail_v2;

  std::vector<std::string> steps;
};

///
/// Version 1 of a section whose values do not all fit it.
///
struct level_v1
{
  static constexpr auto version = std::uint32_t{1};

  std::int32_t level = 0;
};

///
/// Version 2, whose downgrade throws for a level version 1 cannot hold.
///
struct level_v2
{
  using previous_t = level_v1;

  static constexpr auto version = std::uint32_t{2};

  ///
  /// The highest level version 1 holds.
  ///
  static constexpr auto highest_v1 = std::int32_t{10};

  static auto upgrade(const level_v1& old) -> level_v2;

  ///
  /// \throws std::out_of_range If the level is above highest_v1.
  ///
  static auto downgrade(const level_v2& value) -> level_v1;

  std::int32_t level = 0;
};

///
///
auto link_v2::upgrade(const link_v1& old) -> link_v2
{
  const auto colon = old.address.rfind(':');
  return {.host = old.address.substr(0, colon), .port = std::stoi(old.address.substr(colon + 1))};
}

///
///
auto link_v2::downgrade(const link_v2& value) -> link_v1
{
  return {.address = std::format("{}:{}", value.host, value.port)};
}

///
///
auto link_v3::upgrade(const link_v2& old) -> link_v3
{
  return {.host = old.host, .port = old.port, .timeout = default_timeout};
}

///
///
auto link_v3::downgrade(const link_v3& value) -> link_v2
{
  return {.host = value.host, .port = value.port};
}

///
///
auto link_v4::upgrade(const link_v3& old) -> link_v4
{
  return {.host = old.host, .port = old.port, .timeout = old.timeout, .secure = false};
}

///
///
auto trail_v2::upgrade(const trail_v1& old) -> trail_v2
{
  auto steps = old.steps;
  steps.emplace_back("1 to 2");
  return {.steps = steps};
}

///
///
auto trail_v2::downgrade(const trail_v2& value) -> trail_v1
{
  auto steps = value.steps;
  steps.emplace_back("2 to 1");
  return {.steps = steps};
}

///
///
auto trail_v3::upgrade(const trail_v2& old) -> trail_v3
{
  auto steps = old.steps;
  steps.emplace_back("2 to 3");
  return {.steps = steps};
}

///
///
auto trail_v3::downgrade(const trail_v3& value) -> trail_v2
{
  auto steps = value.steps;
  steps.emplace_back("3 to 2");
  return {.steps = steps};
}

///
///
auto level_v2::upgrade(const level_v1& old) -> level_v2
{
  return {.level = old.level};
}

///
///
auto level_v2::downgrade(const level_v2& value) -> level_v1
{
  if(value.level > highest_v1)
  {
    throw std::out_of_range{std::format("level {} does not fit version 1", value.level)};
  }
  return {.level = value.level};
}

///
/// Whether set_as<Target>() takes a T, both for a section and for a single part.
///
template<typename Target, typename T>
concept writable_as_c = requires(document& file, const T& value) {
  file.set_as<Target>("name", value);
  file.set_as<Target>(value);
};

///
/// \return A version 3 link whose timeout is not the one an upgrade fills in.
///
auto sample() -> link_v3
{
  return {.host = "example.org", .port = 8080, .timeout = 5};
}

} // namespace
} // namespace downgrade_test

TEST_CASE("downgradable_to_c accepts a type and every version its chain reaches down", "[config][downgrade]")
{
  STATIC_REQUIRE(downgrade_test::downgradable_c<downgrade_test::link_v2>);
  STATIC_REQUIRE(downgrade_test::downgradable_c<downgrade_test::link_v3>);
  STATIC_REQUIRE_FALSE(downgrade_test::downgradable_c<downgrade_test::link_v1>);
  STATIC_REQUIRE_FALSE(downgrade_test::downgradable_c<downgrade_test::link_v4>);
  STATIC_REQUIRE(arude::config::upgradable_c<downgrade_test::link_v4>);

  STATIC_REQUIRE(downgrade_test::downgradable_to_c<downgrade_test::link_v1, downgrade_test::link_v1>);
  STATIC_REQUIRE(downgrade_test::downgradable_to_c<downgrade_test::link_v3, downgrade_test::link_v3>);
  STATIC_REQUIRE(downgrade_test::downgradable_to_c<downgrade_test::link_v3, downgrade_test::link_v2>);
  STATIC_REQUIRE(downgrade_test::downgradable_to_c<downgrade_test::link_v3, downgrade_test::link_v1>);
  STATIC_REQUIRE(downgrade_test::downgradable_to_c<downgrade_test::link_v4, downgrade_test::link_v4>);

  // Upward is upgrade()'s direction, not this one's.
  STATIC_REQUIRE_FALSE(downgrade_test::downgradable_to_c<downgrade_test::link_v1, downgrade_test::link_v3>);
  // The step from 4 to 3 has no downgrade(), so nothing below 4 is reached.
  STATIC_REQUIRE_FALSE(downgrade_test::downgradable_to_c<downgrade_test::link_v4, downgrade_test::link_v3>);
  STATIC_REQUIRE_FALSE(downgrade_test::downgradable_to_c<downgrade_test::link_v4, downgrade_test::link_v1>);
  // Another chain, and something that is no section at all.
  STATIC_REQUIRE_FALSE(downgrade_test::downgradable_to_c<downgrade_test::link_v3, downgrade_test::trail_v1>);
  STATIC_REQUIRE_FALSE(downgrade_test::downgradable_to_c<downgrade_test::link_v3, int>);
  STATIC_REQUIRE_FALSE(downgrade_test::downgradable_to_c<int, downgrade_test::link_v1>);
}

TEST_CASE("set_as() compiles for the versions a value reaches down, and only those", "[config][downgrade]")
{
  STATIC_REQUIRE(downgrade_test::writable_as_c<downgrade_test::link_v1, downgrade_test::link_v3>);
  STATIC_REQUIRE(downgrade_test::writable_as_c<downgrade_test::link_v2, downgrade_test::link_v3>);
  STATIC_REQUIRE(downgrade_test::writable_as_c<downgrade_test::link_v3, downgrade_test::link_v3>);
  STATIC_REQUIRE(downgrade_test::writable_as_c<downgrade_test::link_v4, downgrade_test::link_v4>);

  STATIC_REQUIRE_FALSE(downgrade_test::writable_as_c<downgrade_test::link_v3, downgrade_test::link_v1>);
  STATIC_REQUIRE_FALSE(downgrade_test::writable_as_c<downgrade_test::link_v3, downgrade_test::link_v4>);
  STATIC_REQUIRE_FALSE(downgrade_test::writable_as_c<downgrade_test::trail_v1, downgrade_test::link_v3>);
}

TEST_CASE("set_as() writes the version asked for, through every step down in order", "[config][downgrade]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = downgrade_test::document{format};

  file.set_as<downgrade_test::trail_v1>("trail", downgrade_test::trail_v3{.steps = {"written as 3"}});

  CHECK(file.version("trail") == 1);
  CHECK(
    file.get<downgrade_test::trail_v1>("trail").steps == std::vector<std::string>{"written as 3", "3 to 2", "2 to 1"});
}

TEST_CASE("set_as() stops at the version asked for", "[config][downgrade]")
{
  auto file = downgrade_test::document{downgrade_test::file_format::toml};

  file.set_as<downgrade_test::trail_v2>("trail", downgrade_test::trail_v3{});

  CHECK(file.version("trail") == 2);
  CHECK(file.get<downgrade_test::trail_v2>("trail").steps == std::vector<std::string>{"3 to 2"});
}

TEST_CASE("an older program reads what set_as() wrote", "[config][downgrade]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto newer = downgrade_test::document{format};
  newer.set_as<downgrade_test::link_v1>("link", downgrade_test::sample());

  // The older program has only link_v1, and the text.
  const auto older = downgrade_test::document::parse(newer.to_string(), format);

  CHECK(older.version("link") == 1);
  CHECK(older.get<downgrade_test::link_v1>("link").address == "example.org:8080");
}

TEST_CASE("set_as() to the value's own version writes what set() writes", "[config][downgrade]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto by_set = downgrade_test::document{format};
  auto by_set_as = downgrade_test::document{format};

  by_set.set("link", downgrade_test::sample());
  by_set_as.set_as<downgrade_test::link_v3>("link", downgrade_test::sample());

  CHECK(by_set_as.to_string() == by_set.to_string());
}

TEST_CASE("from version 1 up to 3 and back down restores the file", "[config][downgrade]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = downgrade_test::document{format};
  file.set("link", downgrade_test::link_v1{.address = "example.org:8080"});
  const auto original = file.to_string();

  const auto upgraded = file.get<downgrade_test::link_v3>("link");
  CHECK(upgraded.host == "example.org");
  CHECK(upgraded.port == 8080);
  CHECK(upgraded.timeout == downgrade_test::link_v3::default_timeout);

  file.set_as<downgrade_test::link_v1>("link", upgraded);

  CHECK(file.to_string() == original);
}

TEST_CASE("from version 3 down to 1 and back up loses only what version 1 has no field for", "[config][downgrade]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = downgrade_test::document{format};

  file.set_as<downgrade_test::link_v1>("link", downgrade_test::sample());
  const auto back = file.get<downgrade_test::link_v3>("link");

  CHECK(back.host == downgrade_test::sample().host);
  CHECK(back.port == downgrade_test::sample().port);
  // Version 1 has no timeout, so the upgrade's default comes back, not 5.
  CHECK(back.timeout == downgrade_test::link_v3::default_timeout);
}

TEST_CASE("set_as() round-trips through text and through a file's bytes", "[config][downgrade]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = downgrade_test::document{format};
  file.set("link", downgrade_test::sample());

  file.set_as<downgrade_test::link_v2>("link", file.get<downgrade_test::link_v3>("link"));
  const auto reread = downgrade_test::document::parse(file.to_bytes(), format);

  CHECK(reread.version("link") == 2);
  const auto link = reread.get<downgrade_test::link_v2>("link");
  CHECK(link.host == "example.org");
  CHECK(link.port == 8080);
}

TEST_CASE("set_as() replaces a section newer than the version it writes", "[config][downgrade]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = downgrade_test::document{format};
  file.set("link", downgrade_test::sample());

  // set() with the older type would leave the version 3 section alone ...
  CHECK(
    config_test::error_of([&file] -> void { file.set("link", downgrade_test::link_v1{.address = "a:1"}); }) ==
    downgrade_test::config_error::invalid_version);
  CHECK(file.version("link") == 3);

  // ... but set_as() is given the version 3 value, and asks for 1 on purpose.
  file.set_as<downgrade_test::link_v1>("link", file.get<downgrade_test::link_v3>("link"));

  CHECK(file.version("link") == 1);
  CHECK(file.get<downgrade_test::link_v1>("link").address == "example.org:8080");
}

TEST_CASE("set_as() leaves a section newer than the value's type alone", "[config][downgrade]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = downgrade_test::document{format};
  file.set("link", downgrade_test::link_v4{.host = "h", .port = 1, .timeout = 2, .secure = true});
  const auto before = file.to_string();

  // Version 4 is newer than link_v3, the newest this caller knows.
  CHECK(
    config_test::error_of(
      [&file] -> void { file.set_as<downgrade_test::link_v1>("link", downgrade_test::sample()); }) ==
    downgrade_test::config_error::invalid_version);
  CHECK(
    config_test::error_of(
      [&file] -> void { file.set_as<downgrade_test::link_v3>("link", downgrade_test::sample()); }) ==
    downgrade_test::config_error::invalid_version);
  CHECK(file.to_string() == before);
}

TEST_CASE("set_as() replaces a section with no valid version", "[config][downgrade]")
{
  auto file = downgrade_test::document::parse("[link]\naddress = \"old\"\n", downgrade_test::file_format::toml);

  file.set_as<downgrade_test::link_v1>("link", downgrade_test::sample());

  CHECK(file.get<downgrade_test::link_v1>("link").address == "example.org:8080");
}

TEST_CASE("set_as() leaves the other sections and their comments alone", "[config][downgrade]")
{
  auto file = downgrade_test::document::parse(
    "# Kept.\n[other]\nversion = 1\nvalue = 0x10 # Hex.\n\n[link]\nversion = 3\nhost = \"h\"\nport = 1\ntimeout = 2\n",
    downgrade_test::file_format::toml);

  file.set_as<downgrade_test::link_v1>("link", file.get<downgrade_test::link_v3>("link"));

  const auto text = file.to_string();
  CHECK(text.contains("# Kept."));
  CHECK(text.contains("# Hex."));
  CHECK(text.contains("0x10"));
  CHECK(file.get<downgrade_test::link_v1>("link").address == "h:1");
}

TEST_CASE("an exception from downgrade() reaches the caller, the document unchanged", "[config][downgrade]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = downgrade_test::document{format};
  file.set("level", downgrade_test::level_v2{.level = 50});
  const auto before = file.to_string();

  CHECK_THROWS_AS(
    file.set_as<downgrade_test::level_v1>("level", downgrade_test::level_v2{.level = 11}), std::out_of_range);
  CHECK(file.to_string() == before);

  file.set_as<downgrade_test::level_v1>("level", downgrade_test::level_v2{.level = 10});
  CHECK(file.get<downgrade_test::level_v1>("level").level == 10);
}

TEST_CASE("set_as() writes a single part as an older version", "[config][downgrade][single]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto newer = downgrade_test::document{format, downgrade_test::part_mode::single};
  newer.set(downgrade_test::sample());

  newer.set_as<downgrade_test::link_v1>(newer.get<downgrade_test::link_v3>());

  CHECK(newer.version() == 1);
  const auto older = downgrade_test::document::parse(newer.to_string(), format, downgrade_test::part_mode::single);
  CHECK(older.get<downgrade_test::link_v1>().address == "example.org:8080");
  CHECK(older.get<downgrade_test::link_v3>().timeout == downgrade_test::link_v3::default_timeout);
}

TEST_CASE("set_as() leaves a single part newer than the value's type alone", "[config][downgrade][single]")
{
  const auto format = GENERATE(from_range(config_test::all_formats));
  INFO(config_test::name_of(format));
  auto file = downgrade_test::document{format, downgrade_test::part_mode::single};
  file.set(downgrade_test::link_v4{.host = "h", .port = 1, .timeout = 2, .secure = true});
  const auto before = file.to_string();

  CHECK(
    config_test::error_of([&file] -> void { file.set_as<downgrade_test::link_v1>(downgrade_test::sample()); }) ==
    downgrade_test::config_error::invalid_version);
  CHECK(file.to_string() == before);
}

TEST_CASE("set_as() refuses a document in the other part mode", "[config][downgrade][single]")
{
  auto multiple = downgrade_test::document{downgrade_test::file_format::json};
  auto single = downgrade_test::document{downgrade_test::file_format::json, downgrade_test::part_mode::single};

  CHECK(
    config_test::error_of(
      [&multiple] -> void { multiple.set_as<downgrade_test::link_v1>(downgrade_test::sample()); }) ==
    downgrade_test::config_error::wrong_part_mode);
  CHECK(
    config_test::error_of(
      [&single] -> void { single.set_as<downgrade_test::link_v1>("link", downgrade_test::sample()); }) ==
    downgrade_test::config_error::wrong_part_mode);
  CHECK_FALSE(multiple.contains("link"));
  CHECK_FALSE(single.contains());
}

TEST_CASE("an error from set_as() names the caller's line", "[config][downgrade]")
{
  auto file = downgrade_test::document{downgrade_test::file_format::toml};
  file.set("link", downgrade_test::link_v4{});

  try
  {
    file.set_as<downgrade_test::link_v1>("link", downgrade_test::sample());
    FAIL("set_as() replaced a newer section.");
  }
  catch(const arude::config::exception_t& error)
  {
    CHECK(std::string_view{error.where().file_name()}.contains("test_downgrade.cpp"));
    CHECK(error.str().contains("'link'"));
  }
}
