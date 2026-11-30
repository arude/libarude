///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/config.hpp"
#include "arude/log.hpp"
#include "arude/log_config.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace log_config_test
{
namespace
{

///
/// A configuration with every sink present and no value left at its default.
/// \return The configuration.
///
auto everything() -> arude::log_config
{
  auto config = arude::log_config{};
  config.level = arude::log_level::warn;
  config.pattern = "[%L] %v";
  config.queue_size = 64;
  config.channel_levels.push_back({.channel = "quiet", .level = arude::log_level::error});

  config.console = arude::log_config::console_sink{
    .level = arude::log_level::info,
    .pattern = "[console] %v",
    .stream = arude::log_config::console_stream::std_out,
    .use_color = false};

  auto file = arude::log_config::file_sink{};
  file.level = arude::log_level::error;
  file.pattern = "[file] %v";
  file.directory = "logs/app";
  file.file_name_pattern = "app.log";
  file.max_file_size = 4096;
  file.max_file_count = 3;
  file.rotate_on_open = false;
  config.files.push_back(file);
  config.files.push_back(arude::log_config::file_sink{});

  config.callback = arude::log_config::callback_sink{.level = arude::log_level::critical, .pattern = "%n: %v"};
  config.syslog = arude::log_config::syslog_sink{.ident = "app", .option = 1, .facility = 3 << 3};
  config.msvc = arude::log_config::msvc_sink{.check_debugger_present = false};
  config.event_log = arude::log_config::event_log_sink{.source = "App", .event_id = 4242};

  return config;
}

} // namespace

} // namespace log_config_test

SCENARIO("a log configuration is stored as TOML", "[log][config]")
{
  GIVEN("a configuration with every sink and no default values")
  {
    const auto config = log_config_test::everything();

    WHEN("it is written to TOML and read back")
    {
      const auto text = arude::config::to_toml(config);
      const auto read = arude::config::from_toml<arude::log_config>(text);

      THEN("it writes the same text again")
      {
        REQUIRE(arude::config::to_toml(read) == text);
      }

      THEN("every sink and setting survives")
      {
        REQUIRE(read.level == arude::log_level::warn);
        REQUIRE(read.queue_size == 64);
        REQUIRE(read.channel_levels.size() == 1);
        REQUIRE(read.channel_levels.front().channel == "quiet");
        REQUIRE(read.console.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the REQUIRE above checks it.
        REQUIRE(read.console.value().stream == arude::log_config::console_stream::std_out);
        REQUIRE(read.files.size() == 2);
        REQUIRE(read.files.front().directory == "logs/app");
        REQUIRE(read.files.front().max_file_size == 4096);
        REQUIRE(read.callback.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the REQUIRE above checks it.
        REQUIRE(read.callback.value().pattern == "%n: %v");
        REQUIRE(read.syslog.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the REQUIRE above checks it.
        REQUIRE(read.syslog.value().facility == 3 << 3);
        REQUIRE(read.msvc.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the REQUIRE above checks it.
        REQUIRE_FALSE(read.msvc.value().check_debugger_present);
        REQUIRE(read.event_log.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the REQUIRE above checks it.
        REQUIRE(read.event_log.value().event_id == 4242);
      }

      THEN("levels and the console stream are written by name")
      {
        REQUIRE(text.contains("level = 'warn'"));
        REQUIRE(text.contains("stream = 'std_out'"));
      }
    }
  }

  GIVEN("TOML that names no console")
  {
    const auto text = std::string{"channel_levels = []\nfiles = []\nlevel = 'info'\n"
                                  "pattern = '%v'\nqueue_size = 64\nversion = 1\n"};

    WHEN("it is read")
    {
      const auto read = arude::config::from_toml<arude::log_config>(text);

      THEN("there is no console, although a default configuration has one")
      {
        REQUIRE_FALSE(read.console.has_value());
      }
    }
  }
}
