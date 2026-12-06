///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "script/debug/debugger.hpp"

#include "arude/exception_report.hpp"
#include "arude/script/context.hpp"
#include "arude/script/detail/binding.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs.hpp"
#include "script/debug/chunk_location.hpp"
#include "script/debug/debug_pause.hpp"
#include "script/detail/context_impl.hpp"

#include <json/reader.h>
#include <json/value.h>
#include <json/writer.h>
#include <lauxlib.h>
#include <lua.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <format>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace arude::script::detail
{
namespace
{

// The one thread the client is told of: the context's.
inline constexpr auto thread_id = 1;

// The exception filter for errors the script does not catch itself.
inline constexpr auto error_filter = "error";

///
/// \param text JSON text.
/// \return The value; nothing if it does not parse.
///
auto parse_json(const std::string_view text) -> std::optional<Json::Value>
{
  auto builder = Json::CharReaderBuilder{};
  builder["collectComments"] = false;
  const auto reader = std::unique_ptr<Json::CharReader>{builder.newCharReader()};
  auto value = Json::Value{};
  auto errors = std::string{};
  if(!reader->parse(text.data(), text.data() + text.size(), &value, &errors))
  {
    return {};
  }
  return value;
}

///
/// \param value A value.
/// \return It as compact JSON text.
///
auto write_json(const Json::Value& value) -> std::string
{
  auto builder = Json::StreamWriterBuilder{};
  builder["indentation"] = "";
  builder["emitUTF8"] = true;
  return Json::writeString(builder, value);
}

///
/// \param path A path.
/// \return It in UTF-8, whatever the platform's own encoding.
///
auto utf8_of(const std::filesystem::path& path) -> std::string
{
  const auto text = path.u8string();
  return std::string{text.begin(), text.end()};
}

///
/// Writes a path so that two names for one file compare equal: made
/// absolute and canonical as far as it exists, in UTF-8.
/// \param path A path.
/// \return It, normalised.
///
auto normal_path(const std::filesystem::path& path) -> std::string
{
  auto error = std::error_code{};
  const auto canonical = std::filesystem::weakly_canonical(path, error);
  return utf8_of(error ? path.lexically_normal() : canonical);
}

///
/// \param text A path in UTF-8.
/// \return It as a path.
///
auto path_from_utf8(const std::string_view text) -> std::filesystem::path
{
  return std::filesystem::path{
    std::u8string{text.begin(), text.end()}
  };
}

///
/// \param state A thread.
/// \return How many frames it has.
///
auto count_levels(lua_State& state) -> int
{
  auto frame = lua_Debug{};
  auto levels = 0;
  while(lua_getstack(&state, levels, &frame) != 0)
  {
    ++levels;
  }
  return levels;
}

///
/// \param thread A thread that is not running.
/// \return Whether it is waiting for a coroutine it resumed, rather than
///         finished or suspended.
///
auto is_waiting(lua_State& thread) -> bool
{
  auto frame = lua_Debug{};
  return lua_status(&thread) == LUA_OK && lua_getstack(&thread, 0, &frame) != 0;
}

///
/// Says whether a hit count passes a hit condition: "n" or ">= n" from the
/// nth hit on, "> n", "== n", "< n", "<= n", or "% n" for every nth.
/// \param condition The condition.
/// \param hits The hit count.
/// \return Whether it passes; a condition that does not parse always does.
///
auto passes(std::string_view condition, const std::uint64_t hits) -> bool
{
  static constexpr auto operators = std::array<std::string_view, 7>{">=", "<=", "==", ">", "<", "%", "="};
  const auto trim = [](std::string_view text) -> std::string_view
  {
    while(!text.empty() && text.front() == ' ')
    {
      text.remove_prefix(1);
    }
    while(!text.empty() && text.back() == ' ')
    {
      text.remove_suffix(1);
    }
    return text;
  };
  condition = trim(condition);
  auto op = std::string_view{">="};
  for(const auto candidate : operators)
  {
    if(condition.starts_with(candidate))
    {
      op = candidate;
      condition = trim(condition.substr(candidate.size()));
      break;
    }
  }
  auto count = std::uint64_t{0};
  if(const auto [rest, error] = std::from_chars(condition.data(), condition.data() + condition.size(), count);
     error != std::errc{} || rest != condition.data() + condition.size())
  {
    return true;
  }
  if(op == ">=")
  {
    return hits >= count;
  }
  if(op == "<=")
  {
    return hits <= count;
  }
  if(op == ">")
  {
    return hits > count;
  }
  if(op == "<")
  {
    return hits < count;
  }
  if(op == "%")
  {
    return count != 0 && hits % count == 0;
  }
  return hits == count;
}

///
/// \return What the adapter can do, for the initialize response.
///
auto capabilities() -> Json::Value
{
  auto filter = Json::Value{Json::objectValue};
  filter["filter"] = error_filter;
  filter["label"] = "Errors";
  filter["description"] = "Stop where an error is raised that the script does not catch itself.";
  filter["default"] = true;

  auto result = Json::Value{Json::objectValue};
  result["supportsConfigurationDoneRequest"] = true;
  result["supportsConditionalBreakpoints"] = true;
  result["supportsHitConditionalBreakpoints"] = true;
  result["supportsLogPoints"] = true;
  result["supportsEvaluateForHovers"] = true;
  result["supportsSetVariable"] = true;
  result["exceptionBreakpointFilters"].append(filter);
  return result;
}

///
/// \param variable A variable.
/// \return The protocol's Variable for it.
///
auto variable_json(const debug_variable& variable) -> Json::Value
{
  auto result = Json::Value{Json::objectValue};
  result["name"] = variable.name;
  result["value"] = variable.value;
  result["type"] = variable.type;
  result["variablesReference"] = variable.reference;
  if(variable.indexed > 0)
  {
    result["indexedVariables"] = static_cast<Json::UInt64>(variable.indexed);
  }
  return result;
}

///
/// \param text A line for the debug console.
/// \return The output event's body.
///
auto console_output(const std::string_view text) -> Json::Value
{
  auto body = Json::Value{Json::objectValue};
  body["category"] = "console";
  body["output"] = std::format("{}\n", text);
  return body;
}

///
/// Answers scopes.
/// \param pause The pause.
/// \param arguments The request's arguments.
/// \return The response's body.
///
auto scopes_body(debug_pause& pause, const Json::Value& arguments) -> Json::Value
{
  auto body = Json::Value{Json::objectValue};
  body["scopes"] = Json::Value{Json::arrayValue};
  for(const auto& scope : pause.scopes(arguments["frameId"].asInt() - 1))
  {
    auto entry = Json::Value{Json::objectValue};
    entry["name"] = scope.name;
    entry["variablesReference"] = scope.reference;
    entry["expensive"] = false;
    if(scope.name == "Locals")
    {
      entry["presentationHint"] = "locals";
    }
    body["scopes"].append(entry);
  }
  return body;
}

///
/// Answers variables.
/// \param pause The pause.
/// \param arguments The request's arguments.
/// \return The response's body.
///
auto variables_body(debug_pause& pause, const Json::Value& arguments) -> Json::Value
{
  const auto filter_name = arguments["filter"].asString();
  auto filter = variable_filter::all;
  if(filter_name == "indexed")
  {
    filter = variable_filter::indexed;
  }
  else if(filter_name == "named")
  {
    filter = variable_filter::named;
  }
  auto body = Json::Value{Json::objectValue};
  body["variables"] = Json::Value{Json::arrayValue};
  for(const auto& variable : pause.variables(
        arguments["variablesReference"].asInt(),
        filter,
        static_cast<std::size_t>(arguments["start"].asLargestUInt()),
        static_cast<std::size_t>(arguments["count"].asLargestUInt())))
  {
    body["variables"].append(variable_json(variable));
  }
  return body;
}

///
/// Answers evaluate.
/// \param pause The pause.
/// \param arguments The request's arguments.
/// \return The response's body; or what went wrong.
///
auto evaluate_body(debug_pause& pause, const Json::Value& arguments) -> std::expected<Json::Value, std::string>
{
  const auto frame = arguments.isMember("frameId") ? arguments["frameId"].asInt() - 1 : 0;
  const auto result = pause.evaluate(frame, arguments["expression"].asString());
  if(!result)
  {
    return std::unexpected{result.error()};
  }
  auto body = Json::Value{Json::objectValue};
  body["result"] = result->value;
  body["type"] = result->type;
  body["variablesReference"] = result->reference;
  if(result->indexed > 0)
  {
    body["indexedVariables"] = static_cast<Json::UInt64>(result->indexed);
  }
  return body;
}

///
/// Answers setVariable.
/// \param pause The pause.
/// \param arguments The request's arguments.
/// \return The response's body; or what went wrong.
///
auto set_variable_body(debug_pause& pause, const Json::Value& arguments) -> std::expected<Json::Value, std::string>
{
  const auto result = pause.set_variable(
    arguments["variablesReference"].asInt(), arguments["name"].asString(), arguments["value"].asString());
  if(!result)
  {
    return std::unexpected{result.error()};
  }
  auto body = Json::Value{Json::objectValue};
  body["value"] = result->value;
  body["type"] = result->type;
  body["variablesReference"] = result->reference;
  return body;
}

} // namespace

///
///
debugger::debugger(send_t send)
  : send_{std::move(send)}
{
}

///
///
auto debugger::receive(const std::string_view message) -> void
{
  const auto parsed = parse_json(message);
  if(!parsed || !parsed->isObject() || (*parsed)["type"].asString() != "request")
  {
    return;
  }
  const auto& request = *parsed;
  const auto command = request["command"].asString();
  const auto& arguments = request["arguments"];

  if(command == "initialize")
  {
    respond(request, capabilities());
    emit("initialized", Json::Value{Json::objectValue});
  }
  else if(command == "attach" || command == "launch" || command == "configurationDone")
  {
    respond(request, Json::Value{Json::objectValue});
  }
  else if(command == "setBreakpoints")
  {
    set_breakpoints(request);
  }
  else if(command == "setExceptionBreakpoints")
  {
    auto on = false;
    for(const auto& filter : arguments["filters"])
    {
      on = on || filter.asString() == error_filter;
    }
    break_on_error_ = on;
    respond(request, Json::Value{Json::objectValue});
  }
  else if(command == "threads")
  {
    auto thread = Json::Value{Json::objectValue};
    thread["id"] = thread_id;
    thread["name"] = "Lua";
    auto body = Json::Value{Json::objectValue};
    body["threads"].append(thread);
    respond(request, body);
  }
  else if(command == "pause")
  {
    {
      const auto lock = std::scoped_lock{mutex_};
      pause_requested_ = !held_;
    }
    respond(request, Json::Value{Json::objectValue});
  }
  else if(command == "disconnect")
  {
    disconnect(request);
  }
  else if(command == "stackTrace" ||
          command == "scopes" ||
          command == "variables" ||
          command == "evaluate" ||
          command == "setVariable" ||
          command == "continue" ||
          command == "next" ||
          command == "stepIn" ||
          command == "stepOut")
  {
    {
      const auto lock = std::scoped_lock{mutex_};
      if(held_)
      {
        held_requests_.push_back(request);
        wake_.notify_all();
        return;
      }
    }
    if(command == "continue")
    {
      auto body = Json::Value{Json::objectValue};
      body["allThreadsContinued"] = true;
      respond(request, body);
      return;
    }
    fail(request, "the script is running; this needs it stopped");
  }
  else
  {
    fail(request, std::format("'{}' is not supported", command));
  }
}

///
///
auto debugger::close() -> void
{
  {
    const auto lock = std::scoped_lock{send_mutex_};
    closed_ = true;
  }
  {
    // Taken so that a held thread either sees closed_ or is already waiting.
    const auto lock = std::scoped_lock{mutex_};
  }
  wake_.notify_all();
}

///
///
auto debugger::do_events() const -> int
{
  return has_breakpoints_ || pause_requested_ || stepping_ ? LUA_MASKLINE : 0;
}

///
///
auto debugger::do_event(lua_State& state, lua_Debug& debug) -> void
{
  if(debug.event == LUA_HOOKCOUNT)
  {
    if(clock_.deadline && std::chrono::steady_clock::now() > *clock_.deadline)
    {
      lua_pushstring(&state, "the debugger's evaluation ran too long");
      lua_error(&state);
    }
    return;
  }
  if(debug.event != LUA_HOOKLINE || busy_ || closed_)
  {
    return;
  }
  on_line(state, debug);
}

///
///
auto debugger::do_error(lua_State& state) -> void
{
  if(!break_on_error_ || busy_ || closed_)
  {
    return;
  }
  busy_ = true;
  auto text = std::string{};
  std::ignore = protect(
    state,
    [&text](lua_State& thread) -> void
    {
      // The error is the message handler's argument, its first stack slot,
      // and the handler is at level 1 inside the protected call.
      auto handler = lua_Debug{};
      if(lua_getstack(&thread, 1, &handler) == 0 || lua_getlocal(&thread, &handler, 1) == nullptr)
      {
        return;
      }
      auto size = std::size_t{0};
      const auto* const message = luaL_tolstring(&thread, -1, &size);
      text.assign(message, size);
    });
  busy_ = false;
  // Inside a protected call, the message handler is at level 1 and what
  // raised the error at 2.
  stop(state, 2, "exception", text, {});
}

///
///
auto debugger::do_output(const std::string_view channel, const std::string_view message) -> void
{
  auto body = Json::Value{Json::objectValue};
  const auto printed = channel == "lua";
  body["category"] = printed ? "stdout" : "console";
  body["output"] = printed ? std::format("{}\n", message) : std::format("[{}] {}\n", channel, message);
  emit("output", body);
}

///
///
auto debugger::on_line(lua_State& state, lua_Debug& debug) -> void
{
  if(paths_stale_.exchange(false))
  {
    chunk_paths_.clear();
  }
  auto reason = std::string_view{};
  if(pause_requested_.exchange(false))
  {
    reason = "pause";
  }
  else if(step_.mode != step_mode::none && step_ends(state))
  {
    reason = "step";
  }
  auto hits = std::vector<int>{};
  if(reason.empty() && has_breakpoints_)
  {
    hits = check_breakpoints(state, debug);
    if(!hits.empty())
    {
      reason = "breakpoint";
    }
  }
  if(!reason.empty())
  {
    // Inside a protected call, the function running the line is at level 1.
    stop(state, 1, reason, {}, hits);
  }
}

///
///
auto debugger::check_breakpoints(lua_State& state, lua_Debug& debug) -> std::vector<int>
{
  lua_getinfo(&state, "S", &debug);
  const auto path = path_of_chunk(state, std::string_view{debug.source, debug.srclen});
  const auto candidates = path.empty() ? std::vector<breakpoint>{} : breakpoints_at(path, debug.currentline);
  if(candidates.empty())
  {
    return {};
  }

  busy_ = true;
  auto stops = std::vector<int>{};
  auto pause = debug_pause{state, 1, clock_};
  for(const auto& candidate : candidates)
  {
    if(!candidate.condition.empty() && !condition_holds(pause, candidate.condition))
    {
      continue;
    }
    const auto hit_count = count_hit(path, candidate.id);
    if(!candidate.hit_condition.empty() && !passes(candidate.hit_condition, hit_count))
    {
      continue;
    }
    if(!candidate.log_message.empty())
    {
      auto text = candidate.log_message;
      std::ignore = protect(
        state, [&]([[maybe_unused]] lua_State& thread) -> void { text = pause.interpolate(0, candidate.log_message); });
      emit("output", console_output(text));
      continue;
    }
    stops.push_back(candidate.id);
  }
  busy_ = false;
  return stops;
}

///
///
auto debugger::breakpoints_at(const std::string& path, const int line) -> std::vector<breakpoint>
{
  auto result = std::vector<breakpoint>{};
  const auto lock = std::scoped_lock{mutex_};
  if(const auto found = breakpoints_.find(path); found != breakpoints_.end())
  {
    std::ranges::copy_if(
      found->second, std::back_inserter(result), [line](const breakpoint& kept) -> bool { return kept.line == line; });
  }
  return result;
}

///
///
auto debugger::condition_holds(debug_pause& pause, const std::string& condition) -> bool
{
  auto holds = true;
  auto problem = std::string{};
  const auto ran = protect(
    pause.thread(),
    [&]([[maybe_unused]] lua_State& thread) -> void
    {
      const auto result = pause.is_true(0, condition);
      holds = result.value_or(true);
      problem = result ? std::string{} : result.error();
    });
  if(!ran)
  {
    problem = ran.error();
  }
  // A condition that fails stops, so that its author sees why.
  if(!problem.empty())
  {
    emit("output", console_output(std::format("The breakpoint's condition failed: {}", problem)));
  }
  return holds;
}

///
///
auto debugger::count_hit(const std::string& path, const int id) -> std::uint64_t
{
  auto hit_count = std::uint64_t{1};
  const auto lock = std::scoped_lock{mutex_};
  if(const auto found = breakpoints_.find(path); found != breakpoints_.end())
  {
    for(auto& kept : found->second)
    {
      if(kept.id == id)
      {
        hit_count = ++kept.hits;
      }
    }
  }
  return hit_count;
}

///
///
auto debugger::step_ends(lua_State& state) -> bool
{
  if(context::impl_t::owner_of(state).outermost_calls() != step_.calls)
  {
    end_step(state);
    return false;
  }
  auto ends = true;
  if(step_.mode != step_mode::in)
  {
    if(&state != step_.thread)
    {
      // Code of a coroutine the stepping thread resumed runs on, until it
      // yields or returns; a thread that has finished or yielded is left.
      ends = !is_waiting(*step_.thread);
    }
    else
    {
      const auto depth = count_levels(state);
      ends = step_.mode == step_mode::over ? depth <= step_.depth : depth < step_.depth;
    }
  }
  if(ends)
  {
    end_step(state);
  }
  return ends;
}

///
///
auto debugger::begin_step(const debug_pause& pause, const step_mode mode) -> void
{
  auto& state = pause.thread();
  end_step(state);
  step_.mode = mode;
  step_.thread = &state;
  step_.depth = count_levels(state) - pause.base();
  step_.calls = context::impl_t::owner_of(state).outermost_calls();
  // A coroutine is kept alive while it is stepped through, so that the
  // pointer stays good; the main thread always is.
  if(lua_pushthread(&state) == 1)
  {
    lua_pop(&state, 1);
  }
  else
  {
    step_.thread_ref = luaL_ref(&state, LUA_REGISTRYINDEX);
  }
  stepping_ = true;
}

///
///
auto debugger::end_step(lua_State& state) -> void
{
  luaL_unref(&state, LUA_REGISTRYINDEX, step_.thread_ref);
  step_ = step_state{};
  stepping_ = false;
}

///
///
auto debugger::stop(
  lua_State& state,
  const int base,
  const std::string_view reason,
  const std::string& text,
  const std::vector<int>& hit_breakpoints) -> void
{
  end_step(state);
  auto& owner = context::impl_t::owner_of(state);
  owner.suspend_deadline();
  busy_ = true;
  auto leftover = std::deque<Json::Value>{};
  {
    auto pause = debug_pause{state, base, clock_};
    {
      const auto lock = std::scoped_lock{mutex_};
      held_ = true;
      resume_ = false;
    }
    auto body = Json::Value{Json::objectValue};
    body["reason"] = std::string{reason};
    body["threadId"] = thread_id;
    body["allThreadsStopped"] = true;
    if(!text.empty())
    {
      body["text"] = text;
      body["description"] = text;
    }
    for(const auto id : hit_breakpoints)
    {
      body["hitBreakpointIds"].append(id);
    }
    emit("stopped", body);

    while(true)
    {
      auto lock = std::unique_lock{mutex_};
      wake_.wait(lock, [this] -> bool { return closed_ || resume_ || !held_requests_.empty(); });
      if(closed_ || resume_)
      {
        break;
      }
      const auto request = std::move(held_requests_.front());
      held_requests_.pop_front();
      lock.unlock();
      answer_held(pause, request);
    }
    const auto lock = std::scoped_lock{mutex_};
    held_ = false;
    resume_ = false;
    leftover = std::exchange(held_requests_, {});
  }
  for(const auto& request : leftover)
  {
    fail(request, "the script is running again");
  }
  busy_ = false;
  owner.resume_deadline();
}

///
///
auto debugger::answer_held(debug_pause& pause, const Json::Value& request) -> void
{
  const auto command = request["command"].asString();
  const auto& arguments = request["arguments"];
  auto answer = std::expected<Json::Value, std::string>{};
  auto resumes = false;

  const auto ran = protect(
    pause.thread(),
    [&](lua_State& state) -> void
    {
      if(command == "stackTrace")
      {
        answer = stack_trace_body(pause, state, arguments);
      }
      else if(command == "scopes")
      {
        answer = scopes_body(pause, arguments);
      }
      else if(command == "variables")
      {
        answer = variables_body(pause, arguments);
      }
      else if(command == "evaluate")
      {
        answer = evaluate_body(pause, arguments);
      }
      else if(command == "setVariable")
      {
        answer = set_variable_body(pause, arguments);
      }
      else
      {
        answer = go_on(pause, command);
        resumes = true;
      }
    });

  if(!ran)
  {
    answer = std::unexpected{ran.error()};
  }
  if(!answer)
  {
    fail(request, answer.error());
    return;
  }
  if(resumes)
  {
    const auto lock = std::scoped_lock{mutex_};
    resume_ = true;
  }
  respond(request, std::move(*answer));
}

///
///
auto debugger::stack_trace_body(debug_pause& pause, lua_State& state, const Json::Value& arguments) -> Json::Value
{
  const auto frames = pause.frames();
  const auto first = std::min(static_cast<std::size_t>(arguments["startFrame"].asUInt()), frames.size());
  const auto levels = static_cast<std::size_t>(arguments["levels"].asUInt());
  const auto last = levels == 0 ? frames.size() : std::min(frames.size(), first + levels);
  auto body = Json::Value{Json::objectValue};
  body["stackFrames"] = Json::Value{Json::arrayValue};
  for(auto index = first; index < last; ++index)
  {
    const auto& frame = frames.at(index);
    auto entry = Json::Value{Json::objectValue};
    entry["id"] = static_cast<Json::UInt64>(index + 1);
    entry["name"] = frame.name;
    entry["line"] = frame.line;
    entry["column"] = frame.line == 0 ? 0 : 1;
    if(frame.source.empty())
    {
      entry["presentationHint"] = "subtle";
    }
    else
    {
      entry["source"] = source_of(state, frame.source);
    }
    body["stackFrames"].append(entry);
  }
  body["totalFrames"] = static_cast<Json::UInt64>(frames.size());
  return body;
}

///
///
auto debugger::go_on(const debug_pause& pause, const std::string_view command) -> Json::Value
{
  auto body = Json::Value{Json::objectValue};
  if(command == "next")
  {
    begin_step(pause, step_mode::over);
  }
  else if(command == "stepIn")
  {
    begin_step(pause, step_mode::in);
  }
  else if(command == "stepOut")
  {
    begin_step(pause, step_mode::out);
  }
  else
  {
    body["allThreadsContinued"] = true;
  }
  return body;
}

///
///
auto debugger::set_breakpoints(const Json::Value& request) -> void
{
  const auto& arguments = request["arguments"];
  const auto source = arguments["source"]["path"].asString();
  auto body = Json::Value{Json::objectValue};
  body["breakpoints"] = Json::Value{Json::arrayValue};
  if(source.empty())
  {
    for(const auto& item : arguments["breakpoints"])
    {
      auto entry = Json::Value{Json::objectValue};
      entry["verified"] = false;
      entry["line"] = item["line"];
      entry["message"] = "Only breakpoints in files on disk are supported.";
      body["breakpoints"].append(entry);
    }
    respond(request, body);
    return;
  }

  const auto key = normal_path(path_from_utf8(source));
  auto set = std::vector<breakpoint>{};
  {
    const auto lock = std::scoped_lock{mutex_};
    for(const auto& item : arguments["breakpoints"])
    {
      set.push_back(
        breakpoint{
          .id = next_breakpoint_++,
          .line = item["line"].asInt(),
          .condition = item["condition"].asString(),
          .hit_condition = item["hitCondition"].asString(),
          .log_message = item["logMessage"].asString()});
    }
    if(set.empty())
    {
      breakpoints_.erase(key);
    }
    else
    {
      breakpoints_.insert_or_assign(key, set);
    }
    has_breakpoints_ = !breakpoints_.empty();
  }
  paths_stale_ = true;
  for(const auto& kept : set)
  {
    auto entry = Json::Value{Json::objectValue};
    entry["id"] = kept.id;
    entry["verified"] = true;
    entry["line"] = kept.line;
    body["breakpoints"].append(entry);
  }
  respond(request, body);
}

///
///
auto debugger::disconnect(const Json::Value& request) -> void
{
  {
    const auto lock = std::scoped_lock{mutex_};
    breakpoints_.clear();
    has_breakpoints_ = false;
    break_on_error_ = false;
    pause_requested_ = false;
    resume_ = held_;
  }
  wake_.notify_all();
  respond(request, Json::Value{Json::objectValue});
}

///
///
auto debugger::path_of_chunk(lua_State& state, const std::string_view source) -> std::string
{
  if(const auto found = chunk_paths_.find(source); found != chunk_paths_.end())
  {
    return found->second;
  }
  auto path = std::string{};
  if(const auto location = locate_chunk(source))
  {
    auto& owner = context::impl_t::owner_of(state);
    const auto files = location->owner.empty() ? nullptr : owner.files_of(location->owner);
    const auto* const searched = location->owner.empty() ? &owner.file_system() : files.get();
    if(const auto native = searched == nullptr ? std::nullopt : searched->native_path(location->path))
    {
      path = normal_path(*native);
    }
  }
  chunk_paths_.insert_or_assign(std::string{source}, path);
  return path;
}

///
///
auto debugger::source_of(lua_State& state, const std::string_view source) -> Json::Value
{
  auto result = Json::Value{Json::objectValue};
  result["name"] = std::string{source.substr(source.empty() ? 0 : 1)};
  if(const auto path = path_of_chunk(state, source); !path.empty())
  {
    result["path"] = path;
  }
  else
  {
    result["presentationHint"] = "deemphasize";
  }
  return result;
}

///
///
auto debugger::respond(const Json::Value& request, Json::Value body) -> void
{
  auto message = Json::Value{Json::objectValue};
  message["type"] = "response";
  message["request_seq"] = request["seq"];
  message["command"] = request["command"];
  message["success"] = true;
  message["body"] = std::move(body);
  send_message(std::move(message));
}

///
///
auto debugger::fail(const Json::Value& request, const std::string_view message) -> void
{
  auto response = Json::Value{Json::objectValue};
  response["type"] = "response";
  response["request_seq"] = request["seq"];
  response["command"] = request["command"];
  response["success"] = false;
  response["message"] = std::string{message};
  send_message(std::move(response));
}

///
///
auto debugger::emit(const std::string_view name, Json::Value body) -> void
{
  auto message = Json::Value{Json::objectValue};
  message["type"] = "event";
  message["event"] = std::string{name};
  message["body"] = std::move(body);
  send_message(std::move(message));
}

///
///
auto debugger::send_message(Json::Value message) -> void
{
  const auto lock = std::scoped_lock{send_mutex_};
  if(closed_)
  {
    return;
  }
  message["seq"] = static_cast<Json::Int64>(++sequence_);
  send_(write_json(message));
}

///
///
auto debugger::protect(lua_State& state, protected_work_t work) -> std::expected<void, std::string>
{
  try
  {
    detail::protect(state, work, std::source_location::current());
  }
  catch(const exception_t& ex)
  {
    return std::unexpected{ex.str()};
  }
  catch(...)
  {
    return std::unexpected{exception_report()};
  }
  return {};
}

} // namespace arude::script::detail
