///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::script::debug_session, driven in process as a client would drive
/// it over a socket.
///

#include "arude/script/addon/addon_locations.hpp"
#include "arude/script/addon/addon_manager.hpp"
#include "arude/script/bind.hpp"
#include "arude/script/context.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/debug/debug_session.hpp"
#include "arude/script/engine.hpp"
#include "arude/script/folder_backend.hpp"
#include "arude/script/script_error.hpp"
#include "test/helpers/temp_directory.hpp"
#include "test/helpers/write_text.hpp"

#include <catch2/catch_test_macros.hpp>
#include <json/reader.h>
#include <json/value.h>
#include <json/writer.h>

#include <algorithm>
#include <chrono> // IWYU pragma: keep; the literals, through a using-directive the check does not follow.
#include <condition_variable>
#include <deque>
#include <exception>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{

using namespace std::chrono_literals;

// How long a test waits for a message before it fails.
inline constexpr auto patience = 10s;

// A module the tests break in. Line numbers matter.
inline constexpr auto mod_lua =
  std::string_view{"local M = {}\n"                                                                 // 1
                   "function M.add(a, b)\n"                                                         // 2
                   "  local sum = a + b\n"                                                          // 3
                   "  return sum\n"                                                                 // 4
                   "end\n"                                                                          // 5
                   "function M.run()\n"                                                             // 6
                   "  local total = 0\n"                                                            // 7
                   "  for i = 1, 3 do\n"                                                            // 8
                   "    total = M.add(total, i)\n"                                                  // 9
                   "  end\n"                                                                        // 10
                   "  print('total ' .. total)\n"                                                   // 11
                   "  return total\n"                                                               // 12
                   "end\n"                                                                          // 13
                   "function M.inspect()\n"                                                         // 14
                   "  local list = {10, 20, 30, 40, name = 'x', [2.5] = true, ['two words'] = 2}\n" // 15
                   "  local text = 'a \"quoted\"\\n line'\n"                                        // 16
                   "  return #list\n"                                                               // 17
                   "end\n"                                                                          // 18
                   "local calls = 0\n"                                                              // 19
                   "function M.counted()\n"                                                         // 20
                   "  calls = calls + 1\n"                                                          // 21
                   "  return calls\n"                                                               // 22
                   "end\n"                                                                          // 23
                   "return M\n"};                                                                   // 24

///
/// Parses without asserting, since it runs on the core thread, where Catch
/// must not be used; take() checks the result on the test's thread.
/// \param text JSON text.
/// \return The value; null if it does not parse.
///
auto parse(const std::string_view text) -> Json::Value
{
  const auto builder = Json::CharReaderBuilder{};
  const auto reader = std::unique_ptr<Json::CharReader>{builder.newCharReader()};
  auto value = Json::Value{};
  auto errors = std::string{};
  if(!reader->parse(text.data(), text.data() + text.size(), &value, &errors))
  {
    return Json::Value{};
  }
  return value;
}

///
/// \param path A path.
/// \return It as the debugger writes a file's path.
///
auto written_path(const std::filesystem::path& path) -> std::string
{
  const auto text = std::filesystem::weakly_canonical(path).u8string();
  return std::string{text.begin(), text.end()};
}

///
/// A client of a debug session, on the test's thread.
///
class dap_client final
{
public: // Structors / Operators
  ///
  /// Starts a session with an engine.
  /// \param lua The engine.
  ///
  explicit dap_client(arude::script::engine& lua);

public: // Methods
  ///
  /// Sends a request and waits for its response.
  /// \param command The command.
  /// \param arguments Its arguments.
  /// \return The response.
  ///
  auto request(std::string_view command, Json::Value arguments = Json::Value{Json::objectValue}) -> Json::Value;

  ///
  /// Sends a request without waiting.
  /// \param command The command.
  /// \param arguments Its arguments.
  /// \return Its seq.
  ///
  auto send(std::string_view command, Json::Value arguments = Json::Value{Json::objectValue}) -> int;

  ///
  /// \param seq A request's seq.
  /// \return Its response, once it comes.
  ///
  auto response(int seq) -> Json::Value;

  ///
  /// \param name An event.
  /// \return The next such event, once it comes.
  ///
  auto event(std::string_view name) -> Json::Value;

  ///
  /// \param name An event.
  /// \return Whether one such has come, taken if so.
  ///
  auto has_event(std::string_view name) -> bool;

  ///
  /// Hands the session text as it is.
  /// \param text The text.
  ///
  auto receive(std::string_view text) -> void { session_.receive(text); }

  ///
  /// Sets breakpoints in a file.
  /// \param path The file.
  /// \param breakpoints The breakpoints, each with its line and whatever else.
  /// \return The response.
  ///
  auto set_breakpoints(const std::filesystem::path& path, const std::vector<Json::Value>& breakpoints) -> Json::Value;

  ///
  /// \param frame A frame's id.
  /// \param scope A scope's name.
  /// \return The scope's variables reference.
  ///
  auto scope(int frame, std::string_view scope) -> int;

  ///
  /// \param reference A variables reference.
  /// \param filter "indexed", "named", or empty for all.
  /// \param start How many to skip.
  /// \param count How many; 0 for all.
  /// \return The variables, by name, with their values.
  ///
  auto variables(int reference, std::string_view filter = {}, int start = 0, int count = 0)
    -> std::vector<std::pair<std::string, Json::Value>>;

  ///
  /// \param expression An expression.
  /// \param frame The frame's id; 0 for none.
  /// \return The response.
  ///
  auto evaluate(std::string_view expression, int frame = 0) -> Json::Value;

  ///
  /// \return The top frame of the held thread.
  ///
  auto top_frame() -> Json::Value;

private: // Methods
  ///
  /// Waits for a message.
  /// \param matches What it must be.
  /// \return It, taken.
  ///
  auto take(const std::function<bool(const Json::Value&)>& matches) -> Json::Value;

private: // Variables
  std::mutex mutex_;
  std::condition_variable arrived_;
  std::deque<Json::Value> messages_;
  int sequence_ = 0;
  // Last, so that it is gone, and sends nothing more, before the rest.
  arude::script::debug_session session_;
};

///
///
dap_client::dap_client(arude::script::engine& lua)
  : session_{
      lua,
      [this](const std::string& message) -> void
      {
        auto value = parse(message);
        {
          const auto lock = std::scoped_lock{mutex_};
          messages_.push_back(std::move(value));
        }
        arrived_.notify_all();
      }}
{
}

///
///
auto dap_client::request(const std::string_view command, Json::Value arguments) -> Json::Value
{
  return response(send(command, std::move(arguments)));
}

///
///
auto dap_client::send(const std::string_view command, Json::Value arguments) -> int
{
  auto message = Json::Value{Json::objectValue};
  message["seq"] = ++sequence_;
  message["type"] = "request";
  message["command"] = std::string{command};
  message["arguments"] = std::move(arguments);
  session_.receive(Json::writeString(Json::StreamWriterBuilder{}, message));
  return sequence_;
}

///
///
auto dap_client::response(const int seq) -> Json::Value
{
  return take(
    [seq](const Json::Value& message) -> bool
    { return message["type"] == "response" && message["request_seq"] == seq; });
}

///
///
auto dap_client::event(const std::string_view name) -> Json::Value
{
  return take(
    [name](const Json::Value& message) -> bool
    { return message["type"] == "event" && message["event"].asString() == name; });
}

///
///
auto dap_client::has_event(const std::string_view name) -> bool
{
  const auto lock = std::scoped_lock{mutex_};
  const auto found = std::ranges::find_if(
    messages_,
    [name](const Json::Value& message) -> bool
    { return message["type"] == "event" && message["event"].asString() == name; });
  if(found == messages_.end())
  {
    return false;
  }
  messages_.erase(found);
  return true;
}

///
///
auto dap_client::set_breakpoints(const std::filesystem::path& path, const std::vector<Json::Value>& breakpoints)
  -> Json::Value
{
  auto arguments = Json::Value{Json::objectValue};
  const auto text = path.u8string();
  arguments["source"]["path"] = std::string{text.begin(), text.end()};
  arguments["breakpoints"] = Json::Value{Json::arrayValue};
  for(const auto& breakpoint : breakpoints)
  {
    arguments["breakpoints"].append(breakpoint);
  }
  return request("setBreakpoints", arguments);
}

///
///
auto dap_client::scope(const int frame, const std::string_view scope) -> int
{
  auto arguments = Json::Value{Json::objectValue};
  arguments["frameId"] = frame;
  const auto scopes = request("scopes", arguments);
  for(const auto& entry : scopes["body"]["scopes"])
  {
    if(entry["name"].asString() == scope)
    {
      return entry["variablesReference"].asInt();
    }
  }
  return 0;
}

///
///
auto dap_client::variables(const int reference, const std::string_view filter, const int start, const int count)
  -> std::vector<std::pair<std::string, Json::Value>>
{
  auto arguments = Json::Value{Json::objectValue};
  arguments["variablesReference"] = reference;
  if(!filter.empty())
  {
    arguments["filter"] = std::string{filter};
    arguments["start"] = start;
    arguments["count"] = count;
  }
  const auto answer = request("variables", arguments);
  auto result = std::vector<std::pair<std::string, Json::Value>>{};
  for(const auto& variable : answer["body"]["variables"])
  {
    result.emplace_back(variable["name"].asString(), variable);
  }
  return result;
}

///
///
auto dap_client::evaluate(const std::string_view expression, const int frame) -> Json::Value
{
  auto arguments = Json::Value{Json::objectValue};
  arguments["expression"] = std::string{expression};
  if(frame != 0)
  {
    arguments["frameId"] = frame;
  }
  return request("evaluate", arguments);
}

///
///
auto dap_client::top_frame() -> Json::Value
{
  auto arguments = Json::Value{Json::objectValue};
  arguments["threadId"] = 1;
  return request("stackTrace", arguments)["body"]["stackFrames"][0];
}

///
///
auto dap_client::take(const std::function<bool(const Json::Value&)>& matches) -> Json::Value
{
  auto lock = std::unique_lock{mutex_};
  auto found = messages_.end();
  const auto arrived = arrived_.wait_for(
    lock,
    patience,
    [&] -> bool
    {
      found = std::ranges::find_if(messages_, matches);
      return found != messages_.end();
    });
  REQUIRE(std::ranges::none_of(messages_, [](const Json::Value& message) -> bool { return message.isNull(); }));
  REQUIRE(arrived);
  auto message = std::move(*found);
  messages_.erase(found);
  return message;
}

///
/// \param line A line.
/// \return A breakpoint there.
///
auto at_line(const int line) -> Json::Value
{
  auto result = Json::Value{Json::objectValue};
  result["line"] = line;
  return result;
}

///
/// \param lua An engine.
/// \param code Code to evaluate.
/// \return What it gives, once the core thread has run it.
///
auto run_later(arude::script::engine& lua, std::string code) -> std::future<std::string>
{
  const auto promise = std::make_shared<std::promise<std::string>>();
  auto result = promise->get_future();
  lua.post(
    [promise, code = std::move(code)](arude::script::context& core) -> void
    {
      try
      {
        promise->set_value(core.evaluate(code));
      }
      catch(...)
      {
        promise->set_exception(std::current_exception());
      }
    });
  return result;
}

///
/// \param result A result to come.
/// \return It, once it comes.
///
auto wait_for(std::future<std::string>& result) -> std::string
{
  REQUIRE(result.wait_for(patience) == std::future_status::ready);
  return result.get();
}

///
/// \param variables Variables.
/// \param name A name.
/// \return The value of the variable by that name.
///
auto value_of(const std::vector<std::pair<std::string, Json::Value>>& variables, const std::string_view name)
  -> std::string
{
  const auto found =
    std::ranges::find_if(variables, [name](const auto& variable) -> bool { return variable.first == name; });
  REQUIRE(found != variables.end());
  return found->second["value"].asString();
}

///
/// A track, bound as a type with a property a script may write.
///
struct track final
{
  int plays = 0;           ///< How often it has been played.
  std::string title = "x"; ///< Its title.
};

///
/// An engine with the module the tests break in, mounted at addon:.
///
class debug_host final
{
public: // Structors / Operators
  ///
  /// Ctor.
  /// \param name The name of the module's folder.
  ///
  explicit debug_host(std::string_view name);

public: // Accessors
  ///
  /// \return The engine.
  ///
  [[nodiscard]] auto lua() -> arude::script::engine& { return lua_; }

  ///
  /// \return The module's file.
  ///
  [[nodiscard]] auto module_file() const -> std::filesystem::path { return folder_.path() / "mod.lua"; }

  ///
  /// \return The volume the player module's property sets.
  ///
  [[nodiscard]] auto volume() const -> int { return volume_; }

private: // Variables
  test_helpers::temp_directory folder_;
  int volume_ = 30;
  arude::script::engine lua_ = arude::script::engine::start();
};

///
///
debug_host::debug_host(const std::string_view name)
  : folder_{name}
{
  test_helpers::write_text(module_file(), mod_lua);
  lua_.call(
    [this](arude::script::context& core) -> void
    {
      core.file_system().mount("addon", std::make_unique<arude::script::folder_backend>(folder_.path()));
      arude::script::module(core, "player")
        .property(
          "volume", [this] -> int { return volume_; }, [this](const int volume) -> void { volume_ = volume; })
        .type<track>(
          "track",
          [](arude::script::type_builder<track>& type) -> void
          {
            type.property("plays", &track::plays, arude::script::writable);
            type.property("title", &track::title);
          })
        .function("make_track", [] -> track { return track{}; });
    });
}

///
/// Starts a client the usual way: initialize, no stopping on errors, and
/// configurationDone.
/// \param client The client.
///
auto start(dap_client& client) -> void
{
  const auto initialized = client.request("initialize");
  REQUIRE(initialized["success"].asBool());
  REQUIRE(initialized["body"]["supportsConditionalBreakpoints"].asBool());
  REQUIRE(client.event("initialized").isObject());
  REQUIRE(client.request("attach")["success"].asBool());
  auto filters = Json::Value{Json::objectValue};
  filters["filters"] = Json::Value{Json::arrayValue};
  REQUIRE(client.request("setExceptionBreakpoints", filters)["success"].asBool());
  REQUIRE(client.request("configurationDone")["success"].asBool());
}

} // namespace

SCENARIO("A debugger stops at a breakpoint, looks around, changes a variable and goes on", "[script][debug]")
{
  GIVEN("a client attached to an engine, with a breakpoint in a module")
  {
    auto host = debug_host{"debug_breakpoint"};
    auto client = dap_client{host.lua()};
    start(client);
    const auto set = client.set_breakpoints(host.module_file(), {at_line(3)});
    REQUIRE(set["body"]["breakpoints"][0]["verified"].asBool());
    const auto id = set["body"]["breakpoints"][0]["id"].asInt();

    WHEN("the module runs")
    {
      auto result = run_later(host.lua(), "local total = require('mod').run()\nreturn total");
      const auto stopped = client.event("stopped");

      THEN("it stops there, and the client sees the stack, the variables, and what expressions give")
      {
        REQUIRE(stopped["body"]["reason"] == "breakpoint");
        REQUIRE(stopped["body"]["hitBreakpointIds"][0].asInt() == id);
        REQUIRE(client.request("threads")["body"]["threads"][0]["id"].asInt() == 1);

        auto arguments = Json::Value{Json::objectValue};
        arguments["threadId"] = 1;
        const auto frames = client.request("stackTrace", arguments)["body"]["stackFrames"];
        REQUIRE(frames[0]["name"] == "add");
        REQUIRE(frames[0]["line"] == 3);
        REQUIRE(frames[0]["source"]["path"].asString() == written_path(host.module_file()));
        REQUIRE(frames[0]["source"]["name"] == "addon:/mod.lua");
        REQUIRE(frames[1]["name"] == "run");
        REQUIRE(frames[1]["line"] == 9);

        const auto locals = client.variables(client.scope(1, "Locals"));
        REQUIRE(value_of(locals, "a") == "0");
        REQUIRE(value_of(locals, "b") == "1");
        REQUIRE(client.scope(1, "Globals") != 0);
        REQUIRE(value_of(client.variables(client.scope(2, "Locals")), "total") == "0");

        // The module the host bound is shared, behind every environment.
        const auto shared = client.variables(client.scope(1, "Shared"));
        const auto player =
          std::ranges::find_if(shared, [](const auto& variable) -> bool { return variable.first == "player"; });
        REQUIRE(player != shared.end());
        REQUIRE(value_of(client.variables(player->second["variablesReference"].asInt()), "volume") == "30");

        REQUIRE(client.evaluate("a + b", 1)["body"]["result"] == "1");
        REQUIRE(client.evaluate("total", 2)["body"]["result"] == "0");
        REQUIRE(client.evaluate("M ~= nil", 2)["body"]["result"] == "true");
        REQUIRE(client.evaluate("M ~= nil", 1)["body"]["result"] == "false");
        REQUIRE(client.evaluate("a, b")["body"]["result"] == "0, 1");
        REQUIRE_FALSE(client.evaluate("a +", 1)["success"].asBool());
        REQUIRE_FALSE(client.evaluate("error('no')", 1)["success"].asBool());
        REQUIRE_FALSE(client.evaluate("while true do end", 1)["success"].asBool());

        AND_WHEN("a variable is changed and the breakpoint removed, and it goes on")
        {
          auto change = Json::Value{Json::objectValue};
          change["variablesReference"] = client.scope(1, "Locals");
          change["name"] = "b";
          change["value"] = "10";
          const auto changed = client.request("setVariable", change);
          REQUIRE(changed["body"]["value"] == "10");
          REQUIRE(client.evaluate("b = b + 1", 1)["success"].asBool());
          REQUIRE(client.set_breakpoints(host.module_file(), {})["success"].asBool());
          REQUIRE(client.request("continue")["body"]["allThreadsContinued"].asBool());

          THEN("the script runs on with the changed value, and its print reaches the client")
          {
            REQUIRE(wait_for(result) == "16");
            REQUIRE(client.event("output")["body"]["output"].asString().starts_with("total 16"));
          }
        }
      }

      client.request("disconnect");
      if(result.valid())
      {
        REQUIRE_NOTHROW(wait_for(result));
      }
    }
  }
}

SCENARIO("A debugger steps in, out and over", "[script][debug]")
{
  GIVEN("a client stopped where the module calls add")
  {
    auto host = debug_host{"debug_steps"};
    auto client = dap_client{host.lua()};
    start(client);
    client.set_breakpoints(host.module_file(), {at_line(9)});
    auto result = run_later(host.lua(), "local total = require('mod').run()\nreturn total");
    client.event("stopped");
    client.set_breakpoints(host.module_file(), {});

    WHEN("it steps in")
    {
      client.request("stepIn");

      THEN("it stops in add; stepping out brings it back, and stepping over stays")
      {
        REQUIRE(client.event("stopped")["body"]["reason"] == "step");
        const auto inside = client.top_frame();
        REQUIRE(inside["name"] == "add");
        REQUIRE(inside["line"] == 3);

        client.request("next");
        client.event("stopped");
        REQUIRE(client.top_frame()["line"] == 4);

        client.request("stepOut");
        client.event("stopped");
        REQUIRE(client.top_frame()["name"] == "run");

        for(auto step = 0; step < 4; ++step)
        {
          client.request("next");
          client.event("stopped");
          REQUIRE(client.top_frame()["name"] == "run");
        }
        client.request("continue");
        REQUIRE(wait_for(result) == "6");
      }
    }

    WHEN("it steps out of run")
    {
      client.request("stepOut");

      THEN("it stops in the chunk that called it; stepping out of that ends with the call")
      {
        REQUIRE(client.event("stopped")["body"]["reason"] == "step");
        REQUIRE(client.top_frame()["name"] == "main chunk");
        client.request("stepOut");
        REQUIRE(wait_for(result) == "6");
        REQUIRE_FALSE(client.has_event("stopped"));
      }
    }
  }
}

SCENARIO("Breakpoints can have conditions, hit counts and messages", "[script][debug]")
{
  GIVEN("a client attached to an engine")
  {
    auto host = debug_host{"debug_conditions"};
    auto client = dap_client{host.lua()};
    start(client);

    WHEN("a breakpoint has a condition")
    {
      auto conditional = at_line(9);
      conditional["condition"] = "i == 2";
      client.set_breakpoints(host.module_file(), {conditional});
      auto result = run_later(host.lua(), "require('mod').run()");

      THEN("it stops only where the condition holds")
      {
        client.event("stopped");
        REQUIRE(client.evaluate("i", 1)["body"]["result"] == "2");
        client.request("disconnect");
        REQUIRE(wait_for(result) == "6");
      }
    }

    WHEN("a breakpoint has a condition that fails")
    {
      auto conditional = at_line(9);
      conditional["condition"] = "nothing.here";
      client.set_breakpoints(host.module_file(), {conditional});
      auto result = run_later(host.lua(), "require('mod').run()");

      THEN("it stops, and says why")
      {
        client.event("stopped");
        REQUIRE(client.event("output")["body"]["output"].asString().contains("condition failed"));
        client.request("disconnect");
        REQUIRE(wait_for(result) == "6");
      }
    }

    WHEN("breakpoints have hit counts")
    {
      auto third = at_line(3);
      third["hitCondition"] = "== 3";
      auto every_other = at_line(4);
      every_other["hitCondition"] = "% 2";
      client.set_breakpoints(host.module_file(), {third, every_other});
      auto result = run_later(host.lua(), "require('mod').run()");

      THEN("each stops on the hits it allows")
      {
        client.event("stopped");
        REQUIRE(client.top_frame()["line"] == 4);
        REQUIRE(client.evaluate("b", 1)["body"]["result"] == "2");
        client.request("continue");
        client.event("stopped");
        REQUIRE(client.top_frame()["line"] == 3);
        REQUIRE(client.evaluate("b", 1)["body"]["result"] == "3");
        client.request("continue");
        REQUIRE(wait_for(result) == "6");
      }
    }

    WHEN("breakpoints are logpoints")
    {
      auto logpoint = at_line(4);
      logpoint["logMessage"] = "sum is {sum}, {nothing.here} and {'text'} {unclosed";
      client.set_breakpoints(host.module_file(), {logpoint});
      auto result = run_later(host.lua(), "require('mod').run()");

      THEN("each logs its message and the script does not stop")
      {
        REQUIRE(wait_for(result) == "6");
        const auto first = client.event("output")["body"]["output"].asString();
        REQUIRE(first.starts_with("sum is 1, {"));
        REQUIRE(first.ends_with("and text {unclosed\n"));
        REQUIRE(client.event("output")["body"]["output"].asString().starts_with("sum is 3"));
        REQUIRE_FALSE(client.has_event("stopped"));
      }
    }

    WHEN("other hit conditions are set")
    {
      auto breakpoints = std::vector<Json::Value>{};
      for(const auto* const condition : {">= 4", "> 3", "< 1", "<= 0", "= 9", "nonsense", "% 0"})
      {
        auto breakpoint = at_line(3);
        breakpoint["hitCondition"] = condition;
        breakpoints.push_back(breakpoint);
      }
      client.set_breakpoints(host.module_file(), breakpoints);
      auto result = run_later(host.lua(), "require('mod').run()");

      THEN("only the one that does not parse stops")
      {
        const auto stopped = client.event("stopped");
        REQUIRE(stopped["body"]["hitBreakpointIds"].size() == 1);
        client.request("disconnect");
        REQUIRE(wait_for(result) == "6");
      }
    }
  }
}

SCENARIO("A debugger shows and assigns upvalues, and refuses what it cannot assign", "[script][debug]")
{
  GIVEN("a client stopped in a function with an upvalue")
  {
    auto host = debug_host{"debug_upvalues"};
    auto client = dap_client{host.lua()};
    start(client);
    client.set_breakpoints(host.module_file(), {at_line(22)});
    auto result = run_later(host.lua(), "return require('mod').counted()");
    client.event("stopped");
    const auto upvalues = client.scope(1, "Upvalues");

    WHEN("the upvalue is listed, set, and changed by an expression")
    {
      const auto listed = value_of(client.variables(upvalues), "calls");
      auto change = Json::Value{Json::objectValue};
      change["variablesReference"] = upvalues;
      change["name"] = "calls";
      change["value"] = "40";
      const auto set = client.request("setVariable", change)["body"]["value"].asString();
      REQUIRE(client.evaluate("calls = calls + 1", 1)["success"].asBool());
      REQUIRE(client.set_breakpoints(host.module_file(), {})["success"].asBool());
      client.request("continue");

      THEN("the function returns what it was given")
      {
        REQUIRE(listed == "1");
        REQUIRE(set == "40");
        REQUIRE(wait_for(result) == "41");
      }
    }

    WHEN("a variable that is not there, or a reference never handed out, is assigned")
    {
      auto missing = Json::Value{Json::objectValue};
      missing["variablesReference"] = upvalues;
      missing["name"] = "nope";
      missing["value"] = "1";
      const auto refused = client.request("setVariable", missing);
      auto stale = missing;
      stale["variablesReference"] = 9999;
      const auto gone = client.request("setVariable", stale);

      THEN("both are refused, saying why")
      {
        REQUIRE_FALSE(refused["success"].asBool());
        REQUIRE(refused["message"].asString().contains("nope"));
        REQUIRE_FALSE(gone["success"].asBool());
        REQUIRE(gone["message"].asString().contains("gone"));
      }
    }

    WHEN("a table is evaluated whose key has characters to escape")
    {
      const auto table = client.evaluate(R"({["a\nb\r\t\\"] = 1})", 1)["body"];
      const auto keys = client.variables(table["variablesReference"].asInt());

      THEN("its key is written as Lua would write it")
      {
        REQUIRE(keys.size() == 1);
        REQUIRE(keys.at(0).first == R"(["a\nb\r\t\\"])");
      }
    }

    client.request("disconnect");
    if(result.valid())
    {
      REQUIRE_NOTHROW(wait_for(result));
    }
  }
}

SCENARIO("A debugger shows tables in pages, and bound objects through their getters", "[script][debug]")
{
  GIVEN("a client stopped with a table, a string and bound objects in reach")
  {
    auto host = debug_host{"debug_values"};
    auto client = dap_client{host.lua()};
    start(client);
    client.set_breakpoints(host.module_file(), {at_line(17)});
    auto result = run_later(host.lua(), "require('mod').inspect()");
    client.event("stopped");

    THEN("the table's sequence and its other keys can be listed apart, and in pages")
    {
      const auto locals = client.variables(client.scope(1, "Locals"));
      REQUIRE(value_of(locals, "text") == "\"a \\\"quoted\\\"\\n line\"");
      const auto list = std::ranges::find_if(locals, [](const auto& local) -> bool { return local.first == "list"; });
      REQUIRE(list != locals.end());
      REQUIRE(list->second["indexedVariables"].asInt() == 4);
      const auto reference = list->second["variablesReference"].asInt();

      const auto page = client.variables(reference, "indexed", 1, 2);
      REQUIRE(page.size() == 2);
      REQUIRE(page.at(0).first == "[2]");
      REQUIRE(page.at(0).second["value"] == "20");
      const auto named = client.variables(reference, "named");
      REQUIRE(named.size() == 3);
      REQUIRE(named.at(0).first == "[2.5]");
      REQUIRE(value_of(named, "[\"two words\"]") == "2");
      REQUIRE(value_of(named, "name") == "\"x\"");
      REQUIRE(client.variables(reference).size() == 7);
      REQUIRE(client.variables(9999).empty());

      auto change = Json::Value{Json::objectValue};
      change["variablesReference"] = reference;
      change["name"] = "[\"two words\"]";
      change["value"] = "'three'";
      REQUIRE(client.request("setVariable", change)["body"]["value"] == "\"three\"");
      change["name"] = "[1]";
      change["value"] = "11";
      REQUIRE(client.request("setVariable", change)["body"]["value"] == "11");
      change["name"] = "[not a key";
      REQUIRE_FALSE(client.request("setVariable", change)["success"].asBool());
      REQUIRE(client.evaluate("list[1] + #list['two words']", 1)["body"]["result"] == "16");
    }

    THEN("a module shows its properties' values, and setting one runs its setter")
    {
      const auto player = client.evaluate("player", 1)["body"];
      REQUIRE(player["result"] == "player");
      const auto members = client.variables(player["variablesReference"].asInt());
      REQUIRE(value_of(members, "volume") == "30");

      auto change = Json::Value{Json::objectValue};
      change["variablesReference"] = player["variablesReference"];
      change["name"] = "volume";
      change["value"] = "55";
      REQUIRE(client.request("setVariable", change)["body"]["value"] == "55");
      REQUIRE(host.volume() == 55);
    }

    THEN("a bound object shows its properties through their getters, and a writable one can be set")
    {
      const auto made = client.evaluate("player.make_track()", 1)["body"];
      REQUIRE(made["variablesReference"].asInt() != 0);
      const auto properties = client.variables(made["variablesReference"].asInt());
      REQUIRE(value_of(properties, "plays") == "0");
      REQUIRE(value_of(properties, "title") == "\"x\"");

      auto change = Json::Value{Json::objectValue};
      change["variablesReference"] = made["variablesReference"];
      change["name"] = "plays";
      change["value"] = "7";
      REQUIRE(client.request("setVariable", change)["body"]["value"] == "7");
      change["name"] = "title";
      change["value"] = "'y'";
      REQUIRE_FALSE(client.request("setVariable", change)["success"].asBool());
    }

    THEN("functions and other values are written out")
    {
      REQUIRE(
        client.evaluate("require('mod').add", 1)["body"]["result"].asString().starts_with("function (addon:/mod.lua"));
      REQUIRE(client.evaluate("math.floor", 1)["body"]["result"] == "function [C]");
      REQUIRE(client.evaluate("nil", 1)["body"]["result"] == "nil");
      REQUIRE(client.evaluate("{}", 1)["body"]["result"] == "{}");
      REQUIRE(client.evaluate("coroutine.create(math.floor)", 1)["body"]["result"] == "thread");
      REQUIRE(
        client.evaluate("setmetatable({}, {__tostring = function() return 'shown' end})", 1)["body"]["result"] ==
        "shown");
      REQUIRE(client.evaluate("string.rep('x', 300)", 1)["body"]["result"].asString().ends_with("\"…"));
      REQUIRE(client.evaluate("'\\1'", 1)["body"]["result"] == "\"\\1\"");
    }

    client.request("disconnect");
    REQUIRE(wait_for(result) == "4");
  }
}

SCENARIO("A debugger stops where an error is raised, and pauses a running script", "[script][debug]")
{
  GIVEN("a client attached to an engine")
  {
    auto host = debug_host{"debug_errors"};
    auto client = dap_client{host.lua()};
    start(client);

    WHEN("it asks to stop on errors, and a script raises one")
    {
      auto filters = Json::Value{Json::objectValue};
      filters["filters"].append("error");
      client.request("setExceptionBreakpoints", filters);
      auto result = run_later(host.lua(), "local x = 42\nerror('boom')");

      THEN("it stops with the error, its frames still there, and the error goes on afterwards")
      {
        const auto stopped = client.event("stopped");
        REQUIRE(stopped["body"]["reason"] == "exception");
        REQUIRE(stopped["body"]["text"].asString().contains("boom"));
        const auto arguments = Json::Value{Json::objectValue};
        const auto frames = client.request("stackTrace", arguments)["body"]["stackFrames"];
        REQUIRE(frames[0]["name"] == "error");
        REQUIRE(frames[1]["source"]["presentationHint"] == "deemphasize");
        REQUIRE(client.evaluate("x", 2)["body"]["result"] == "42");
        client.request("continue");
        REQUIRE_THROWS_AS(wait_for(result), arude::script::exception_t);
      }
    }

    WHEN("a script runs until told to stop, and the client pauses it")
    {
      auto result = run_later(host.lua(), "local n = 0\nwhile not finish do n = n + 1 end\nreturn 'stopped'");
      client.request("pause");
      const auto stopped = client.event("stopped");

      THEN("it stops, and goes on when told; its time limit is not spent while it is held")
      {
        REQUIRE(stopped["body"]["reason"] == "pause");
        std::this_thread::sleep_for(1200ms);
        REQUIRE(client.evaluate("finish = true", 1)["success"].asBool());
        client.request("continue");
        REQUIRE(wait_for(result) == "\"stopped\"");
      }
    }
  }
}

SCENARIO("A debug session refuses what it cannot do", "[script][debug]")
{
  GIVEN("a client attached to an engine that is not stopped")
  {
    auto host = debug_host{"debug_refusals"};
    auto client = dap_client{host.lua()};
    start(client);

    THEN("requests that need a stopped script, or that are unknown, fail; the rest are answered")
    {
      REQUIRE_FALSE(client.request("stackTrace")["success"].asBool());
      REQUIRE_FALSE(client.evaluate("1")["success"].asBool());
      REQUIRE_FALSE(client.request("restartFrame")["message"].asString().empty());
      REQUIRE(client.request("continue")["success"].asBool());
      REQUIRE(client.request("pause")["success"].asBool());
      REQUIRE(client.request("launch")["success"].asBool());

      auto source = Json::Value{Json::objectValue};
      source["source"]["sourceReference"] = 3;
      source["breakpoints"].append(at_line(1));
      REQUIRE_FALSE(client.request("setBreakpoints", source)["body"]["breakpoints"][0]["verified"].asBool());
    }

    THEN("what is not a request is ignored")
    {
      client.receive("not json");
      client.receive(R"({"type": "event", "event": "x"})");
      client.receive("[1, 2]");
      REQUIRE(client.request("threads")["success"].asBool());
    }
  }
}

SCENARIO("A debugger breaks in an addon's own files", "[script][debug][addons]")
{
  GIVEN("an addon whose init has a breakpoint")
  {
    const auto folder = test_helpers::temp_directory{"debug_addon"};
    std::filesystem::create_directories(folder.path() / "greeter");
    test_helpers::write_text(
      folder.path() / "greeter" / "addon.toml",
      "[addon]\nversion = 1\nid = \"greeter\"\nname = \"Greeter\"\naddon_version = \"1.0\"\napi = 1\n");
    test_helpers::write_text(
      folder.path() / "greeter" / "main.lua",
      "local M = {}\nfunction M.init()\n  local greeting = 'hello'\n  return greeting\nend\nreturn M\n");
    auto lua = arude::script::engine::start();
    auto manager = std::optional<arude::script::addon_manager>{};
    lua.call([&manager](arude::script::context& core) -> void { manager.emplace(core); });
    auto client = dap_client{lua};
    start(client);
    client.set_breakpoints(folder.path() / "greeter" / "main.lua", {at_line(4)});

    WHEN("the addon starts")
    {
      auto started = std::promise<void>{};
      lua.post(
        [&]([[maybe_unused]] arude::script::context& core) -> void
        {
          const auto locations = std::vector{
            arude::script::addon_location{
                                          .origin = arude::script::addon_origin::bundled,
                                          .files = std::make_shared<const arude::script::folder_backend>(folder.path())}
          };
          manager->start(arude::script::discover_addons(locations, arude::script::application_info{}).addons);
          started.set_value();
        });
      const auto stopped = client.event("stopped");

      THEN("it stops in the addon's file, whose globals are the addon's")
      {
        REQUIRE(stopped["body"]["reason"] == "breakpoint");
        const auto frame = client.top_frame();
        REQUIRE(frame["source"]["name"] == "greeter:addon:/main.lua");
        REQUIRE(frame["source"]["path"].asString() == written_path(folder.path() / "greeter" / "main.lua"));
        REQUIRE(client.scope(1, "Addon") != 0);
        REQUIRE(value_of(client.variables(client.scope(1, "Locals")), "greeting") == "\"hello\"");
        client.request("continue");
        REQUIRE(started.get_future().wait_for(patience) == std::future_status::ready);
      }
    }
    lua.call([&manager]([[maybe_unused]] arude::script::context& core) -> void { manager.reset(); });
  }
}
