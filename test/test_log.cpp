///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Tests of logging, with held_record, which copies a callback record, and
/// recorder, which collects records through the callback sink.
///

#include "arude/exception.hpp"
#include "arude/function_signature.hpp"
#include "arude/log.hpp"
#include "arude/log_config.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/helpers/write_text.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

// Logging is global, and Catch2 runs a scenario's setup again for every THEN.
// So every test records only while a session it started is live, ends that
// session before it inspects anything, and clears the callback it set. Ending
// a session drains the queue, which is what makes the checks deterministic.

namespace log_test
{

///
/// The function ARUDE_LOGT is checked from, in a named namespace.
/// \return The signature function_signature() gives for this function.
///
// Deliberately external: what is checked is the signature of a function in a
// named namespace, and an unnamed one would change it.
// NOLINTNEXTLINE(misc-use-internal-linkage)
auto traced_in_named_namespace() -> std::string
{
  ARUDE_LOGT("trace");
  return std::string{arude::function_signature()};
}

namespace
{

///
/// The function ARUDE_LOGT is checked from, in an unnamed namespace, which
/// clang spells with a parenthesis of its own.
/// \return The signature function_signature() gives for this function.
///
auto traced_in_unnamed_namespace() -> std::string
{
  ARUDE_LOGT("trace");
  return std::string{arude::function_signature()};
}

///
/// A copy of one callback record, since the record's views last only for the
/// call.
///
struct held_record
{
  arude::log_level level = arude::log_level::info;
  std::string channel;
  std::string message;
  std::string formatted;
};

///
/// Sets a callback that copies every record it is handed, and clears it again
/// on destruction. Declare it before the session, so the session ends first
/// and drains into it.
///
class recorder final
{
public: // Structors
  ///
  /// Sets the callback.
  /// \param throw_on A message whose record makes the callback throw; empty
  ///        for none.
  ///
  explicit recorder(std::string throw_on = {});

  ///
  /// Clears the callback.
  ///
  ~recorder();

  recorder(const recorder&) = delete;
  recorder(recorder&&) = delete;
  auto operator=(const recorder&) -> recorder& = delete;
  auto operator=(recorder&&) -> recorder& = delete;

public: // Accessors
  ///
  /// Returns the records collected on one channel, in arrival order.
  /// \param channel Channel to select.
  /// \return The records.
  ///
  [[nodiscard]] auto on(std::string_view channel) const -> std::vector<held_record>;

  ///
  /// Returns the messages collected on one channel, in arrival order.
  /// \param channel Channel to select.
  /// \return The messages.
  ///
  [[nodiscard]] auto messages_on(std::string_view channel) const -> std::vector<std::string>;

private: // Types
  ///
  /// What the callback writes to; shared, so the callback outlives nothing it
  /// refers to.
  ///
  struct state
  {
    std::mutex mutex;
    std::vector<held_record> records;
  };

private: // Variables
  std::shared_ptr<state> state_ = std::make_shared<state>();
};

///
///
recorder::recorder(std::string throw_on)
{
  arude::detail::log_callback(
    [state = state_, throw_on = std::move(throw_on)](const arude::log_record& record) -> void
    {
      if(!throw_on.empty() && record.message == throw_on)
      {
        throw std::runtime_error{"the test callback throws"};
      }

      const auto lock = std::scoped_lock{state->mutex};
      state->records.push_back(
        held_record{
          .level = record.level,
          .channel = std::string{record.channel},
          .message = std::string{record.message},
          .formatted = std::string{record.formatted}});
    });
}

///
///
recorder::~recorder()
{
  arude::detail::log_callback({});
}

///
///
auto recorder::on(const std::string_view channel) const -> std::vector<held_record>
{
  const auto lock = std::scoped_lock{state_->mutex};
  auto selected = std::vector<held_record>{};
  std::ranges::copy_if(
    state_->records,
    std::back_inserter(selected),
    [channel](const auto& record) -> bool { return record.channel == channel; });

  return selected;
}

///
///
auto recorder::messages_on(const std::string_view channel) const -> std::vector<std::string>
{
  auto messages = std::vector<std::string>{};

  for(const auto& record : on(channel))
  {
    messages.push_back(record.message);
  }

  return messages;
}

///
/// A configuration with only a callback sink, printing the bare message, and
/// no console, so the test output stays clean.
/// \param level The default level.
/// \return The configuration.
///
auto callback_config(const arude::log_level level = arude::log_level::debug) -> arude::log_config
{
  auto config = arude::log_config{};
  config.console.reset();
  config.level = level;
  config.pattern = "%v";
  config.callback = arude::log_config::callback_sink{};

  return config;
}

///
/// A file sink writing the bare message, prefixed, to one fixed file.
/// \param directory Directory to write in.
/// \param name File name, used verbatim.
/// \param prefix Text the pattern puts before every message.
/// \return The sink.
///
auto file_sink(const std::filesystem::path& directory, const std::string& name, const std::string_view prefix)
  -> arude::log_config::file_sink
{
  auto sink = arude::log_config::file_sink{};
  sink.directory = directory;
  sink.file_name_pattern = name;
  sink.pattern = std::format("{}%v", prefix);
  sink.rotate_on_open = false;

  return sink;
}

///
/// Returns the whole file as text, or nothing if it does not exist.
/// \param path File to read.
/// \return The text.
///
auto text_of(const std::filesystem::path& path) -> std::string
{
  auto stream = std::ifstream{path};
  return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

///
/// Counts the calls made to it, so a test can tell whether a log statement
/// evaluated its arguments.
/// \param calls The counter to increment.
/// \return The new count.
///
auto counted(int& calls) -> int
{
  return ++calls;
}

} // namespace

} // namespace log_test

SCENARIO("the default log configuration is a console on stderr", "[log]")
{
  GIVEN("a default-constructed configuration")
  {
    const auto config = arude::log_config{};

    THEN("it holds a console sink writing to stderr, and nothing else")
    {
      REQUIRE(config.console.has_value());
      // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the REQUIRE above checks it.
      REQUIRE(config.console.value().stream == arude::log_config::console_stream::std_err);
      REQUIRE(config.files.empty());
      REQUIRE_FALSE(config.callback.has_value());
      REQUIRE_FALSE(config.syslog.has_value());
      REQUIRE_FALSE(config.msvc.has_value());
      REQUIRE_FALSE(config.event_log.has_value());
    }
  }
}

SCENARIO("records made before a session starts are replayed into it", "[log]")
{
  GIVEN("records logged while no session is running")
  {
    const auto records = log_test::recorder{};

    arude::log(arude::log_level::info, "early", "first");
    ARUDE_LOGW("early", "second {}", 2);
    arude::log(arude::log_level::error, "other", "third");

    WHEN("a session starts and ends")
    {
      {
        const auto session = arude::log_session::start(log_test::callback_config());
      }

      THEN("every record arrives, in order, with its channel and level")
      {
        REQUIRE(records.messages_on("early") == std::vector<std::string>{"first", "second 2"});
        REQUIRE(records.messages_on("other") == std::vector<std::string>{"third"});
        REQUIRE(records.on("early").at(1).level == arude::log_level::warn);
      }
    }
  }
}

SCENARIO("levels filter records per channel", "[log]")
{
  GIVEN("a session at warn, with one channel lowered to debug")
  {
    const auto records = log_test::recorder{};
    auto config = log_test::callback_config(arude::log_level::warn);
    config.channel_levels.push_back({.channel = "chatty", .level = arude::log_level::debug});

    WHEN("info records go to both channels")
    {
      auto global_level = arude::log_level::off;

      {
        const auto session = arude::log_session::start(config);
        global_level = arude::log_global_log_level();
        ARUDE_LOGI("chatty", "chatty info");
        ARUDE_LOGI("quiet", "quiet info");
        ARUDE_LOGW("quiet", "quiet warn");
      }

      THEN("the lowered channel keeps its record and the other drops it")
      {
        REQUIRE(records.messages_on("chatty") == std::vector<std::string>{"chatty info"});
        REQUIRE(records.messages_on("quiet") == std::vector<std::string>{"quiet warn"});
      }

      THEN("the global level is the lowest any channel accepts")
      {
        REQUIRE(global_level == arude::log_level::debug);
      }

      THEN("with the session over, the global level lets everything through to the buffer again")
      {
        REQUIRE(arude::log_global_log_level() == arude::log_level::debug);
      }
    }

    WHEN("the global level is raised above a record")
    {
      auto calls = 0;

      {
        const auto session = arude::log_session::start(config);
        arude::log_global_log_level(arude::log_level::error);
        ARUDE_LOGW("chatty", "dropped {}", log_test::counted(calls));
        ARUDE_LOGE("chatty", "kept {}", log_test::counted(calls));
      }

      THEN("the macro drops it without evaluating its arguments")
      {
        REQUIRE(calls == 1);
        REQUIRE(records.messages_on("chatty") == std::vector<std::string>{"kept 1"});
      }
    }
  }
}

SCENARIO("a record reaches the callback formatted", "[log]")
{
  GIVEN("a callback sink with a pattern of its own")
  {
    const auto records = log_test::recorder{};
    auto config = log_test::callback_config();
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): callback_config() always sets it.
    config.callback.value().pattern = "[%n] %v";

    WHEN("a formatted record is logged")
    {
      {
        const auto session = arude::log_session::start(config);
        ARUDE_LOGI("format", "{} {}", "Hello", 42);
      }

      THEN("the message is formatted, and the pattern is applied without a line ending")
      {
        const auto received = records.on("format");

        REQUIRE(received.size() == 1);
        REQUIRE(received.front().message == "Hello 42");
        REQUIRE(received.front().formatted == "[format] Hello 42");
        REQUIRE(received.front().level == arude::log_level::info);
      }
    }
  }

  GIVEN("a callback sink whose pattern ends in line endings")
  {
    const auto records = log_test::recorder{};
    auto config = log_test::callback_config();
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): callback_config() always sets it.
    config.callback.value().pattern = "%v\r\n\n";

    WHEN("a record is logged")
    {
      {
        const auto session = arude::log_session::start(config);
        ARUDE_LOGI("format", "Hello");
      }

      THEN("the formatted text reaches the callback without them")
      {
        const auto received = records.on("format");

        REQUIRE(received.size() == 1);
        REQUIRE(received.front().formatted == "Hello");
      }
    }
  }
}

SCENARIO("ARUDE_LOGT logs the signature of the function it is in", "[log]")
{
  GIVEN("a running session")
  {
    const auto records = log_test::recorder{};

    WHEN("it is used in a named and in an unnamed namespace")
    {
      auto named = std::string{};
      auto unnamed = std::string{};

      {
        const auto session = arude::log_session::start(log_test::callback_config());
        named = log_test::traced_in_named_namespace();
        unnamed = log_test::traced_in_unnamed_namespace();
      }

      THEN("each record is that function's signature, at debug")
      {
        const auto received = records.on("trace");

        REQUIRE(received.size() == 2);
        REQUIRE(received.at(0).message == named);
        REQUIRE(received.at(1).message == unnamed);
        REQUIRE(received.at(0).level == arude::log_level::debug);
        REQUIRE(named.contains("traced_in_named_namespace("));
        REQUIRE(unnamed.contains("traced_in_unnamed_namespace("));
      }
    }
  }
}

SCENARIO("a callback that throws loses only its own record", "[log]")
{
  GIVEN("a callback that throws on one message")
  {
    const auto records = log_test::recorder{"boom"};

    WHEN("that message is logged, and another after it")
    {
      {
        const auto session = arude::log_session::start(log_test::callback_config());
        ARUDE_LOGI("throwing", "boom");
        ARUDE_LOGI("throwing", "after");
      }

      THEN("the next record still arrives")
      {
        REQUIRE(records.messages_on("throwing") == std::vector<std::string>{"after"});
      }
    }
  }
}

SCENARIO("file sinks write their own level and pattern", "[log]")
{
  GIVEN("two file sinks in a directory that does not exist yet, one at warn")
  {
    const auto directory = test_helpers::temp_directory{"arude_log_files"};
    const auto logs = directory.path() / "logs" / "nested";
    auto config = log_test::callback_config();
    config.files.push_back(log_test::file_sink(logs, "all.log", "all: "));
    config.files.push_back(log_test::file_sink(logs, "warn.log", "warn: "));
    config.files.back().level = arude::log_level::warn;

    WHEN("an info and a warn record are logged and the session ends")
    {
      {
        const auto session = arude::log_session::start(config);
        ARUDE_LOGI("files", "info record");
        ARUDE_LOGW("files", "warn record");
      }

      THEN("the directory is created and each file holds what its sink accepts")
      {
        const auto all = log_test::text_of(logs / "all.log");
        const auto warn = log_test::text_of(logs / "warn.log");

        REQUIRE(all.contains("all: info record"));
        REQUIRE(all.contains("all: warn record"));
        REQUIRE(warn.contains("warn: warn record"));
        REQUIRE_FALSE(warn.contains("info record"));
      }
    }
  }
}

SCENARIO("a file sink whose file cannot be opened fails the start", "[log]")
{
  GIVEN("a file sink whose file name is taken by a directory")
  {
    const auto directory = test_helpers::temp_directory{"arude_log_unopenable"};
    std::filesystem::create_directory(directory.file("taken.log"));
    auto config = log_test::callback_config();
    config.files.push_back(log_test::file_sink(directory.path(), "taken.log", ""));

    THEN("starting a session throws, naming the file")
    {
      try
      {
        std::ignore = arude::log_session::start(config);
        FAIL("start() did not throw");
      }
      catch(const arude::exception_base& error)
      {
        REQUIRE(error.str().contains("taken.log"));
      }
    }
  }
}

SCENARIO("console and syslog sinks are built from their configuration", "[log]")
{
  GIVEN("a console sink for each stream, with and without colour, and a syslog sink, all switched off")
  {
    // Switched off, so the test output stays clean and nothing reaches the
    // system log, while each sink is still built and configured.
    auto configs = std::vector<arude::log_config>{};

    for(const auto stream : {arude::log_config::console_stream::std_err, arude::log_config::console_stream::std_out})
    {
      for(const auto use_color : {true, false})
      {
        auto config = log_test::callback_config();
        config.console = arude::log_config::console_sink{
          .level = arude::log_level::off, .pattern = {}, .stream = stream, .use_color = use_color};
        configs.push_back(std::move(config));
      }
    }

#if !(defined _WIN32)
    auto syslog = arude::log_config::syslog_sink{};
    syslog.level = arude::log_level::off;
    configs.push_back(log_test::callback_config());
    configs.back().syslog = std::move(syslog);
#endif // #if !(defined _WIN32)

    WHEN("a session runs on each, and logs a critical record")
    {
      const auto records = log_test::recorder{};

      for(const auto& config : configs)
      {
        const auto session = arude::log_session::start(config);
        ARUDE_LOGF("sinks", "critical record");
      }

      THEN("each session ran, and the record kept its level")
      {
        const auto received = records.on("sinks");

        REQUIRE(received.size() == configs.size());
        REQUIRE(
          std::ranges::all_of(
            received, [](const auto& record) -> bool { return record.level == arude::log_level::critical; }));
      }
    }
  }
}

SCENARIO("a running session flushes a file once its queue is idle", "[log]")
{
  GIVEN("a running session with a file sink")
  {
    const auto directory = test_helpers::temp_directory{"arude_log_idle_flush"};
    auto config = log_test::callback_config();
    config.files.push_back(log_test::file_sink(directory.path(), "idle.log", ""));
    const auto session = arude::log_session::start(config);

    WHEN("one record is logged")
    {
      ARUDE_LOGI("idle", "visible before the session ends");

      THEN("it reaches the file while the session is still running")
      {
        // Generous, since a loaded CI machine can be slow to schedule the
        // worker; the flush itself follows the record at once.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
        auto found = false;

        while(!found && std::chrono::steady_clock::now() < deadline)
        {
          found = log_test::text_of(directory.file("idle.log")).contains("visible before the session ends");
          std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }

        REQUIRE(found);
      }
    }
  }
}

SCENARIO("a session can be reconfigured while it runs", "[log]")
{
  GIVEN("a running session writing to a fixed file that rotates when opened")
  {
    const auto directory = test_helpers::temp_directory{"arude_log_reconfigure"};
    auto config = log_test::callback_config();
    config.files.push_back(log_test::file_sink(directory.path(), "fixed.log", ""));
    config.files.back().rotate_on_open = true;

    WHEN("it is reconfigured onto the same file")
    {
      {
        const auto first = arude::log_session::start(config);
        ARUDE_LOGI("reconfigure", "first record");
        const auto second = arude::log_session::start(config);
        ARUDE_LOGI("reconfigure", "second record");
      }

      THEN("the old file is rotated away and each record is in its own file")
      {
        const auto rotated = log_test::text_of(directory.file("fixed.1.log"));
        const auto current = log_test::text_of(directory.file("fixed.log"));

        REQUIRE(rotated.contains("first record"));
        REQUIRE_FALSE(rotated.contains("second record"));
        REQUIRE(current.contains("second record"));
        REQUIRE_FALSE(current.contains("first record"));
      }
    }
  }

  GIVEN("a running session")
  {
    const auto records = log_test::recorder{};
    const auto directory = test_helpers::temp_directory{"arude_log_failed_reconfigure"};
    const auto session = arude::log_session::start(log_test::callback_config());

    WHEN("a reconfiguration fails because a file sink cannot be created")
    {
      // A directory cannot be created below a regular file.
      const auto blocker = directory.file("blocker");
      test_helpers::write_text(blocker, "not a directory\n");
      auto broken = log_test::callback_config();
      broken.files.push_back(log_test::file_sink(blocker / "logs", "never.log", ""));

      REQUIRE_THROWS_AS(std::ignore = arude::log_session::start(broken), arude::exception_base);
      ARUDE_LOGI("rollback", "after the failure");

      THEN("the previous configuration is still running")
      {
        // The record has to be in the callback before the check, and the
        // session is the caller's, so wait for it rather than end it.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};

        while(records.on("rollback").empty() && std::chrono::steady_clock::now() < deadline)
        {
          std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }

        REQUIRE(records.messages_on("rollback") == std::vector<std::string>{"after the failure"});
      }
    }
  }
}

SCENARIO("a session shuts logging down only while it is the live one", "[log]")
{
  GIVEN("a session that a later start() replaced")
  {
    const auto records = log_test::recorder{};
    auto first = arude::log_session::start(log_test::callback_config());
    auto second = arude::log_session::start(log_test::callback_config());

    WHEN("the replaced session ends, and the live one is moved")
    {
      {
        const auto ended = std::move(first);
      }

      ARUDE_LOGI("ownership", "after the replaced session ended");

      {
        const auto moved = std::move(second);
        ARUDE_LOGI("ownership", "after the move");
      }

      ARUDE_LOGI("ownership", "after the live session ended");

      THEN("logging ran until the live session itself ended")
      {
        REQUIRE(
          records.messages_on("ownership") ==
          std::vector<std::string>{"after the replaced session ended", "after the move"});
      }

      // The last record was buffered with no session to take it. Start and
      // end one, so it does not leak into the next scenario.
      {
        const auto drain = arude::log_session::start(log_test::callback_config());
      }
    }
  }

  GIVEN("an empty session handle, and a live session")
  {
    const auto records = log_test::recorder{};
    auto holder = arude::log_session{};
    auto live = arude::log_session::start(log_test::callback_config());

    WHEN("the live session is move assigned to the handle, which is then assigned to itself")
    {
      holder = std::move(live);
      auto& alias = holder;
      holder = std::move(alias);

      ARUDE_LOGI("assignment", "while the handle holds the session");

      {
        const auto ended = std::move(holder);
      }

      ARUDE_LOGI("assignment", "after the handle's session ended");

      THEN("the handle owned the session until it ended")
      {
        REQUIRE(records.messages_on("assignment") == std::vector<std::string>{"while the handle holds the session"});
      }

      // As above: drain the record buffered after the end.
      {
        const auto drain = arude::log_session::start(log_test::callback_config());
      }
    }
  }
}

SCENARIO("a sink the platform does not have is skipped with a warning", "[log]")
{
  GIVEN("a configuration naming the sinks this platform lacks")
  {
    const auto records = log_test::recorder{};
    auto config = log_test::callback_config();

#if (defined _WIN32)
    config.syslog = arude::log_config::syslog_sink{};
    const auto skipped = std::vector<std::string_view>{"syslog"};
#else
    config.msvc = arude::log_config::msvc_sink{};
    config.event_log = arude::log_config::event_log_sink{.source = "libarude test"};
    const auto skipped = std::vector<std::string_view>{"msvc", "event_log"};
#endif // #if (defined _WIN32)

    WHEN("a session starts")
    {
      {
        const auto session = arude::log_session::start(config);
      }

      THEN("one warning on the arude channel names each of them")
      {
        const auto warnings = records.on("arude");

        REQUIRE(warnings.size() == 1);
        REQUIRE(warnings.front().level == arude::log_level::warn);

        for(const auto name : skipped)
        {
          REQUIRE(warnings.front().message.contains(name));
        }
      }
    }
  }
}

SCENARIO("records from many threads through a small queue all arrive once", "[log]")
{
  GIVEN("a session with a queue far smaller than the records sent")
  {
    static constexpr auto writers = 4;
    static constexpr auto per_writer = 5000;

    const auto records = log_test::recorder{};
    auto config = log_test::callback_config();
    config.queue_size = 16;

    WHEN("several threads log at once")
    {
      {
        const auto session = arude::log_session::start(config);
        auto threads = std::vector<std::jthread>{};

        for(auto writer = 0; writer < writers; ++writer)
        {
          threads.emplace_back(
            [writer] -> void
            {
              for(auto index = 0; index < per_writer; ++index)
              {
                ARUDE_LOGI("burst", "{}-{}", writer, index);
              }
            });
        }
      }

      THEN("every record arrives exactly once")
      {
        const auto messages = records.messages_on("burst");
        const auto unique = std::set<std::string>{messages.begin(), messages.end()};

        REQUIRE(messages.size() == static_cast<std::size_t>(writers) * per_writer);
        REQUIRE(unique.size() == messages.size());
      }
    }
  }
}
