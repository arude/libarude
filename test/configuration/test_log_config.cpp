///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::log_config stored as a section of an arude::config::document, in
/// every format.
///

#include "arude/config/document.hpp"
#include "arude/config/section.hpp"
#include "arude/log.hpp"
#include "arude/log_config.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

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

TEST_CASE("log_config is a configuration section", "[log][config]")
{
  STATIC_REQUIRE(arude::config::section_c<arude::log_config>);
}

TEST_CASE("log_config round-trips through a document in every format", "[log][config]")
{
  const auto format =
    GENERATE(arude::config::file_format::toml, arude::config::file_format::json, arude::config::file_format::xml);
  auto file = arude::config::document{format};

  file.set("log", log_config_test::everything());
  const auto text = file.to_string();
  INFO(text);
  const auto read = arude::config::document::parse(text, format).get<arude::log_config>("log");

  CHECK(read.level == arude::log_level::warn);
  CHECK(read.pattern == "[%L] %v");
  CHECK(read.queue_size == 64);
  REQUIRE(read.channel_levels.size() == 1);
  CHECK(read.channel_levels.front().channel == "quiet");
  CHECK(read.channel_levels.front().level == arude::log_level::error);
  REQUIRE(read.console.has_value());
  // NOLINTBEGIN(bugprone-unchecked-optional-access): each REQUIRE checks the optional it guards.
  CHECK(read.console->stream == arude::log_config::console_stream::std_out);
  CHECK(read.console->pattern == "[console] %v");
  CHECK_FALSE(read.console->use_color);
  REQUIRE(read.files.size() == 2);
  CHECK(read.files.front().directory == "logs/app");
  CHECK(read.files.front().max_file_size == 4096);
  CHECK(read.files.front().max_file_count == 3);
  CHECK_FALSE(read.files.front().rotate_on_open);
  CHECK_FALSE(read.files.back().pattern.has_value());
  CHECK(read.files.back().directory == arude::log_config::file_sink{}.directory);
  REQUIRE(read.callback.has_value());
  CHECK(read.callback->pattern == "%n: %v");
  REQUIRE(read.syslog.has_value());
  CHECK(read.syslog->facility == 3 << 3);
  CHECK(read.syslog->ident == "app");
  REQUIRE(read.msvc.has_value());
  CHECK_FALSE(read.msvc->check_debugger_present);
  REQUIRE(read.event_log.has_value());
  CHECK(read.event_log->event_id == 4242);
  CHECK(read.event_log->source == "App");
  // NOLINTEND(bugprone-unchecked-optional-access)
}

TEST_CASE("log_config writes levels and streams by name", "[log][config]")
{
  auto file = arude::config::document{arude::config::file_format::toml};

  file.set("log", log_config_test::everything());
  const auto text = file.to_string();
  INFO(text);

  CHECK(text.contains("level = \"warn\""));
  CHECK(text.contains("stream = \"std_out\""));
}

TEST_CASE("a log_config section that names no console has none", "[log][config]")
{
  const auto file = arude::config::document::parse(
    "[log]\nversion = 1\nchannel_levels = []\nfiles = []\n"
    "level = \"info\"\npattern = \"%v\"\nqueue_size = 64\n",
    arude::config::file_format::toml);

  CHECK_FALSE(file.get<arude::log_config>("log").console.has_value());
  CHECK(arude::log_config{}.console.has_value());
}
