///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The binding builders, which make C++ reachable from Lua:
/// arude::script::module() and the arude::script::module_builder it returns,
/// arude::script::type_builder for the members of a bound class,
/// arude::script::converts_as_table for aggregates, and arude::script::writable.
/// Also the conversions LuaBridge3 is given for enums, aggregates and error
/// objects.
///
/// The one header of arude/script that includes Lua and LuaBridge3, so only
/// a host that binds its own C++ includes it.
///
#pragma once

#include "arude/detail/move_only_function.hpp"
#include "arude/enum.hpp"
#include "arude/exception_report.hpp"
#include "arude/script/context.hpp"
#include "arude/script/detail/binding.hpp"
#include "arude/script/gui_dispatcher.hpp"
#include "arude/script/registry.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/signal_options.hpp"
#include "arude/script/vfs.hpp"
#include "arude/sigslot/scoped_connection.hpp"
#include "arude/sigslot/sig.hpp"
#include "arude/sigslot/thread_policy.hpp"
#include "arude/type_name.hpp"

// Lua's headers come first, in a block of their own: LuaBridge3 expects them
// to have been included and does not include them itself.
#include <lauxlib.h>
#include <lua.h>

// LuaBridge3 still uses std::is_trivial, which C++26 deprecates. The warning
// is LuaBridge3's to fix; it would otherwise be reported wherever its
// templates are instantiated, so it is silenced for its headers alone.
#if (defined __clang__) || (defined __GNUC__)
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif // #if (defined __clang__) || (defined __GNUC__)
#include <LuaBridge/Array.h>
#include <LuaBridge/LuaBridge.h>
#include <LuaBridge/Map.h>
#include <LuaBridge/UnorderedMap.h>
#include <LuaBridge/Vector.h>
#if (defined __clang__) || (defined __GNUC__)
  #pragma GCC diagnostic pop
#endif // #if (defined __clang__) || (defined __GNUC__)
#include <rfl/to_view.hpp>
#include <stdexec/execution.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <exception>
#include <expected>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace arude::script
{

///
/// Says that an aggregate crosses into Lua as a table, copied both ways, with
/// its fields read through reflect-cpp. A class crosses as userdata unless it
/// opts in here, since LuaBridge3 decides how a type crosses at compile time:
///
/// \code{.cpp}
/// template<>
/// inline constexpr bool arude::script::converts_as_table<track_info> = true;
/// \endcode
///
/// A field missing from a table read back is an error, unless it is a
/// std::optional.
///
/// \tparam T The aggregate.
///
template<typename T>
inline constexpr bool converts_as_table = false;

///
/// Marks a field of a bound type as one Lua may write; fields are read-only
/// unless marked.
///
struct writable_t final
{};

///
/// \see writable_t
///
inline constexpr auto writable = writable_t{};

namespace detail
{

///
/// A C++ error turned into the error object Lua gets: a table of code and
/// message.
///
struct error_object final
{
  ///
  /// The error's name, such as "not_found".
  ///
  std::string code;

  ///
  /// Readable text.
  ///
  std::string message;
};

///
/// The parts of a function type, for every way a callable can be given.
/// \tparam F A function type, a pointer to one, a pointer to a member
///         function, or a class with one non-template operator().
///
template<typename F>
struct signature;

///
/// \see signature
///
template<typename R, typename... A>
struct signature<R(A...)>
{
  ///
  /// What the function returns.
  ///
  using result_t = R;

  ///
  /// The function type without a class.
  ///
  using function_t = R(A...);

  ///
  /// The class of a member function; void for any other.
  ///
  using class_t = void;
};

///
/// \see signature
///
template<typename R, typename... A>
struct signature<R(A...) noexcept> : signature<R(A...)>
{};

///
/// \see signature
///
template<typename R, typename... A>
struct signature<R (*)(A...)> : signature<R(A...)>
{};

///
/// \see signature
///
template<typename R, typename... A>
struct signature<R (*)(A...) noexcept> : signature<R(A...)>
{};

///
/// \see signature
///
template<typename R, typename C, typename... A>
struct signature<R (C::*)(A...)> : signature<R(A...)>
{
  ///
  /// The class whose member the function is.
  ///
  using class_t = C;
};

///
/// \see signature
///
template<typename R, typename C, typename... A>
struct signature<R (C::*)(A...) const> : signature<R(A...)>
{
  ///
  /// The class whose member the function is, const since the function is.
  ///
  using class_t = const C;
};

///
/// \see signature
///
template<typename R, typename C, typename... A>
struct signature<R (C::*)(A...) noexcept> : signature<R (C::*)(A...)>
{};

///
/// \see signature
///
template<typename R, typename C, typename... A>
struct signature<R (C::*)(A...) const noexcept> : signature<R (C::*)(A...) const>
{};

///
/// \see signature
///
template<typename F>
  requires requires { &F::operator(); }
struct signature<F> : signature<decltype(&F::operator())>
{
  ///
  /// A lambda is not a member function to its caller.
  ///
  using class_t = void;
};

///
/// LuaBridge3's registration of a class, which it does not name publicly.
/// \tparam T The class.
///
template<typename T>
using class_registration_t = decltype(std::declval<luabridge::Namespace&>().template beginClass<T>(""));

///
/// A callable whose signature can be read: not a generic lambda.
///
template<typename F>
concept bindable_c = requires { typename signature<std::remove_cvref_t<F>>::function_t; };

///
/// Says whether a type is a specialisation of a class template of types.
///
template<typename T, template<typename...> typename Template>
inline constexpr bool is_specialization = false;

///
/// \see is_specialization
///
template<template<typename...> typename Template, typename... A>
inline constexpr bool is_specialization<Template<A...>, Template> = true;

///
/// Says whether a type is an arude::sigslot::sig.
///
template<typename T>
inline constexpr bool is_sig = false;

///
/// \see is_sig
///
template<typename Signature, typename Collector, sigslot::thread_policy_c ThreadPolicy>
inline constexpr bool is_sig<sigslot::sig<Signature, Collector, ThreadPolicy>> = true;

///
/// Says whether a type is a std::array.
///
template<typename T>
inline constexpr bool is_std_array = false;

///
/// \see is_std_array
///
template<typename T, std::size_t N>
inline constexpr bool is_std_array<std::array<T, N>> = true;

///
/// Says whether a type only views what another object owns: a
/// std::string_view or a std::span.
///
template<typename T>
inline constexpr bool is_view = std::is_same_v<T, std::string_view>;

///
/// \see is_view
///
template<typename T, std::size_t N>
inline constexpr bool is_view<std::span<T, N>> = true;

///
/// Says whether a type is text to Lua.
///
template<typename T>
inline constexpr bool is_text =
  std::is_same_v<T, std::string> || std::is_same_v<T, std::string_view> || std::is_same_v<T, const char*>;

///
/// Turns a C++ error into what Lua gets: an enum becomes an error object
/// named after its enumerator, text stays text.
/// \tparam E The error type: an enum, or something that converts to
///         std::string_view.
/// \param error The error.
/// \return The error object or the text.
///
template<typename E>
auto to_lua_error(const E& error);

///
/// What a function returning R returns to Lua: a std::expected<T, E> becomes
/// the value and nil, or nil and the error; anything else is returned by
/// value.
///
template<typename R>
struct lua_result
{
  ///
  /// The type handed to LuaBridge3.
  ///
  using type_t = std::remove_cvref_t<R>;
};

///
/// \see lua_result
///
template<typename T, typename E>
struct lua_result<std::expected<T, E>>
{
  ///
  /// \copydoc lua_result::type_t
  ///
  using type_t = std::tuple<
    std::optional<std::conditional_t<std::is_void_v<T>, bool, T>>,
    std::optional<decltype(to_lua_error(std::declval<const E&>()))>>;
};

///
/// \see lua_result
///
template<typename R>
using lua_result_t = lua_result<std::remove_cvref_t<R>>::type_t;

///
/// Turns what a bound function returned into what Lua gets; see lua_result.
/// \tparam R What the function returns.
/// \param result What it returned.
/// \return What Lua gets.
///
template<typename R>
auto to_lua_result(R&& result) -> lua_result_t<R>;

///
/// Wraps a callable as a lambda of the exact signature given, so LuaBridge3
/// can read it, that returns what lua_result says and turns every exception
/// into one LuaBridge3 raises as a Lua error.
/// \tparam F The callable.
/// \tparam R What it returns.
/// \tparam A Its parameters.
/// \param function The callable.
/// \return The wrapper.
///
template<typename F, typename R, typename... A>
auto make_wrapper(F function, std::type_identity<R(A...)> /*signature*/);

///
/// The wrapper make_wrapper() makes for a function that returns values,
/// rather than work to await.
/// \tparam F The callable's type.
/// \tparam R What it returns.
/// \tparam A Its parameters.
/// \param function The callable.
/// \return The wrapper.
///
template<typename F, typename R, typename... A>
auto make_plain_wrapper(F function, std::type_identity<R(A...)> /*signature*/);

///
/// Says what an operation failed with, as text.
/// \tparam E The error's type: a std::exception_ptr, a std::error_code, an
///         enum, named after its enumerator, or text; anything else is
///         described generically.
/// \param error The error.
/// \return The text.
///
template<typename E>
auto describe_error(const E& error) -> std::string;

///
/// Starts work a bound function returned as a sender, in the context's scope
/// of operations, and hands Lua an arude.operation that completes with the
/// sender's values, or its error, on the context's thread.
/// \tparam S The sender's type.
/// \param state The calling state.
/// \param sender The work.
/// \return The operation.
///
template<typename S>
auto start_operation(lua_State& state, S sender) -> luabridge::LuaRef;

///
/// Makes what pushes values into Lua, as an operation's results.
/// \tparam T The values' types; each must be something Lua can hold.
/// \param values The values.
/// \return What pushes them, and says how many it pushed.
///
template<typename... T>
auto push_values(T... values) -> push_results_t;

///
/// Finishes an operation with what an async function's handler accepted: a
/// std::expected with its value or its error, anything else as its result.
/// \tparam T The value's type.
/// \param completer What finishes the operation.
/// \param value The value.
///
template<typename T>
auto finish_operation(const operation_completer& completer, T&& value) -> void;

///
/// Hands what a completion signal emitted to an async function's handler,
/// and finishes the operation if it accepts it. The slot claims the operation
/// by disconnecting itself, which exactly one call can do, so an operation is
/// finished once however many threads emit. A handler that throws fails it.
/// \tparam Handler The handler's type.
/// \tparam V The signal's arguments.
/// \param self The slot's connection.
/// \param completer What finishes the operation.
/// \param handler The handler.
/// \param values What the signal emitted.
///
template<typename Handler, typename... V>
auto complete_operation(
  const sigslot::connection& self, const operation_completer& completer, const Handler& handler, const V&... values)
  -> void;

///
/// Makes what Lua calls for an async function: it connects to the completion
/// signal, calls the trigger, and returns the operation the handler finishes.
/// \tparam F The trigger's type.
/// \tparam Handler The handler's type.
/// \tparam A The completion signal's arguments.
/// \tparam Collector The completion signal's collector.
/// \tparam ThreadPolicy The completion signal's thread policy.
/// \tparam B The trigger's parameters.
/// \param trigger The trigger.
/// \param completion The completion signal.
/// \param handler The handler.
/// \return The wrapper.
///
template<typename F, typename Handler, typename... A, typename Collector, typename ThreadPolicy, typename... B>
auto make_async_wrapper(
  F trigger,
  sigslot::sig<void(A...), Collector, ThreadPolicy>& completion,
  Handler handler,
  std::type_identity<void(B...)> /*signature*/);

///
/// Writes a C++ type as Lua Language Server annotations spell it.
/// \tparam T The type.
/// \param bindings Where bound types are looked up.
/// \return The annotation, such as "number", "string[]" or "player.track".
/// \throws exception_t script_error::invalid_path for a class that is not
///         bound, with .type<T>() or .aggregate<T>(), yet.
///
template<typename T>
auto lua_type_name(const registry& bindings) -> std::string;

///
/// Writes what a function returns as annotations spell it.
/// \tparam R What it returns.
/// \param bindings Where bound types are looked up.
/// \return One type per result Lua gets.
///
template<typename R>
auto lua_result_names(const registry& bindings) -> std::vector<std::string>;

///
/// Fills a function descriptor's parameters and results from its signature.
/// \tparam R What it returns.
/// \tparam A Its parameters.
/// \param element The descriptor.
/// \param bindings Where bound types are looked up.
///
template<typename R, typename... A>
auto describe_function(descriptor& element, const registry& bindings, std::type_identity<R(A...)> /*signature*/)
  -> void;

///
/// Writes a value as Lua source, for the stubs.
/// \tparam T The value's type.
/// \param value The value.
/// \return The source, or nothing for a value that has no short form.
///
template<typename T>
auto lua_literal(const T& value) -> std::string;

} // namespace detail

} // namespace arude::script

namespace luabridge
{

///
/// How an enum crosses: as its value, an integer. A value from Lua must be an
/// enumerator, so a script cannot make one C++ never defined.
/// \tparam E The enum.
///
template<typename E>
struct Stack<E, std::enable_if_t<std::is_enum_v<E>>>
{
  ///
  /// Pushes a value.
  /// \param state The state.
  /// \param value The value.
  /// \return Success.
  ///
  [[nodiscard]] static auto push(lua_State* state, E value) -> Result;

  ///
  /// Reads a value.
  /// \param state The state.
  /// \param index Where it is.
  /// \return The enumerator, or an error if it is not one.
  ///
  [[nodiscard]] static auto get(lua_State* state, int index) -> TypeResult<E>;

  ///
  /// Says whether a value could be read.
  /// \param state The state.
  /// \param index Where it is.
  /// \return Whether it is an integer.
  ///
  // NOLINTNEXTLINE(readability-identifier-naming): the name LuaBridge3 calls.
  [[nodiscard]] static auto isInstance(lua_State* state, int index) -> bool;
};

///
///
template<typename E>
auto Stack<E, std::enable_if_t<std::is_enum_v<E>>>::push(lua_State* const state, const E value) -> Result
{
  lua_pushinteger(state, static_cast<lua_Integer>(std::to_underlying(value)));
  return {};
}

///
///
template<typename E>
auto Stack<E, std::enable_if_t<std::is_enum_v<E>>>::get(lua_State* const state, const int index) -> TypeResult<E>
{
  if(lua_isinteger(state, index) == 0)
  {
    return makeErrorCode(ErrorCode::InvalidTypeCast);
  }
  const auto value = lua_tointeger(state, index);
  if(!std::in_range<std::underlying_type_t<E>>(value))
  {
    return makeErrorCode(ErrorCode::InvalidTypeCast);
  }
  const auto enumerator = arude::enum_cast<E>(static_cast<std::underlying_type_t<E>>(value));
  if(!enumerator)
  {
    return makeErrorCode(ErrorCode::InvalidTypeCast);
  }
  return *enumerator;
}

///
///
template<typename E>
// NOLINTNEXTLINE(readability-identifier-naming): the name LuaBridge3 calls.
auto Stack<E, std::enable_if_t<std::is_enum_v<E>>>::isInstance(lua_State* const state, const int index) -> bool
{
  return lua_isinteger(state, index) != 0;
}

///
/// How an aggregate that opted in with arude::script::converts_as_table
/// crosses: as a table of its fields, copied.
/// \tparam T The aggregate.
///
template<typename T>
struct Stack<T, std::enable_if_t<arude::script::converts_as_table<T>>>
{
  ///
  /// Pushes a copy as a table.
  /// \param state The state.
  /// \param value The value.
  /// \return Success, or why a field could not be pushed.
  ///
  [[nodiscard]] static auto push(lua_State* state, const T& value) -> Result;

  ///
  /// Reads a table back.
  /// \param state The state.
  /// \param index Where it is.
  /// \return The value, or an error if it is not a table or a field is
  ///         missing or of the wrong type.
  ///
  [[nodiscard]] static auto get(lua_State* state, int index) -> TypeResult<T>;

  ///
  /// Says whether a value could be read.
  /// \param state The state.
  /// \param index Where it is.
  /// \return Whether it is a table.
  ///
  // NOLINTNEXTLINE(readability-identifier-naming): the name LuaBridge3 calls.
  [[nodiscard]] static auto isInstance(lua_State* state, int index) -> bool;
};

///
///
template<typename T>
auto Stack<T, std::enable_if_t<arude::script::converts_as_table<T>>>::push(lua_State* const state, const T& value)
  -> Result
{
  lua_createtable(state, 0, 0);
  auto copy = value;
  auto result = Result{};
  rfl::to_view(copy).apply(
    [state, &result](const auto& field) -> void
    {
      using field_t = std::remove_pointer_t<typename std::remove_cvref_t<decltype(field)>::Type>;
      if(!result)
      {
        return;
      }
      result = Stack<field_t>::push(state, *field.value());
      if(result)
      {
        lua_setfield(state, -2, std::string{field.name()}.c_str());
      }
    });
  if(!result)
  {
    lua_pop(state, 1);
  }
  return result;
}

///
///
template<typename T>
auto Stack<T, std::enable_if_t<arude::script::converts_as_table<T>>>::get(lua_State* const state, const int index)
  -> TypeResult<T>
{
  if(lua_istable(state, index) == 0)
  {
    return makeErrorCode(ErrorCode::InvalidTypeCast);
  }
  const auto table = lua_absindex(state, index);
  auto value = T{};
  auto failed = false;
  rfl::to_view(value).apply(
    [state, table, &failed](const auto& field) -> void
    {
      using field_t = std::remove_pointer_t<typename std::remove_cvref_t<decltype(field)>::Type>;
      if(failed)
      {
        return;
      }
      const auto missing = lua_getfield(state, table, std::string{field.name()}.c_str()) == LUA_TNIL &&
                           !arude::script::detail::is_specialization<field_t, std::optional>;
      auto read = Stack<field_t>::get(state, -1);
      lua_pop(state, 1);
      failed = missing || !read;
      if(!failed)
      {
        *field.value() = std::move(*read);
      }
    });
  if(failed)
  {
    return makeErrorCode(ErrorCode::InvalidTypeCast);
  }
  return value;
}

///
///
template<typename T>
// NOLINTNEXTLINE(readability-identifier-naming): the name LuaBridge3 calls.
auto Stack<T, std::enable_if_t<arude::script::converts_as_table<T>>>::isInstance(
  lua_State* const state, const int index) -> bool
{
  return lua_istable(state, index) != 0;
}

///
/// How an error object crosses: as a table of code and message, which
/// tostring() turns into the message.
///
template<>
struct Stack<arude::script::detail::error_object>
{
  ///
  /// Pushes an error object.
  /// \param state The state.
  /// \param error The error.
  /// \return Success.
  ///
  [[nodiscard]] static auto push(lua_State* state, const arude::script::detail::error_object& error) -> Result;
};

///
///
inline auto Stack<arude::script::detail::error_object>::push(
  lua_State* const state, const arude::script::detail::error_object& error) -> Result
{
  arude::script::detail::push_error(*state, error.code, error.message);
  return {};
}

} // namespace luabridge

namespace arude::script
{

///
/// The builder for the members of a bound class, handed to the function given
/// to module_builder::type(). Every method returns the builder, so calls
/// chain; .doc(), .params() and .deprecated() apply to the member added
/// last.
///
/// \tparam T The class.
///
template<typename T>
class type_builder final
{
public: // Structors
  ///
  /// Ctor, for module_builder::type().
  /// \param state The state, in protected mode.
  /// \param registration LuaBridge3's registration of the class, open.
  /// \param path The type's path.
  ///
  type_builder(lua_State& state, detail::class_registration_t<T>& registration, std::string path);

public: // Methods
  ///
  /// Adds a field as a read-only property.
  /// \tparam V The field's type.
  /// \param name The property's name.
  /// \param field The field.
  /// \return This builder.
  ///
  template<typename V>
    requires(!std::is_function_v<V>)
  auto property(std::string_view name, V T::* field) -> type_builder&;

  ///
  /// Adds a field as a property Lua may write.
  /// \tparam V The field's type.
  /// \param name The property's name.
  /// \param field The field.
  /// \param mark writable.
  /// \return This builder.
  ///
  template<typename V>
    requires(!std::is_function_v<V>)
  auto property(std::string_view name, V T::* field, writable_t mark) -> type_builder&;

  ///
  /// Adds a read-only property served by a const member function.
  /// \tparam Getter The member function.
  /// \param name The property's name.
  /// \param getter The member function.
  /// \return This builder.
  ///
  template<typename Getter>
    requires std::is_member_function_pointer_v<Getter>
  auto property(std::string_view name, Getter getter) -> type_builder&;

  ///
  /// Adds a property served by a getter and a setter.
  /// \tparam Getter The getter, a const member function.
  /// \tparam Setter The setter, a member function taking the value.
  /// \param name The property's name.
  /// \param getter The getter.
  /// \param setter The setter.
  /// \return This builder.
  ///
  template<typename Getter, typename Setter>
    requires std::is_member_function_pointer_v<Getter> && std::is_member_function_pointer_v<Setter>
  auto property(std::string_view name, Getter getter, Setter setter) -> type_builder&;

  ///
  /// Adds a member function, called from Lua as object:name(...).
  /// \tparam Method The member function.
  /// \param name The name.
  /// \param method The member function.
  /// \return This builder.
  ///
  template<typename Method>
    requires std::is_member_function_pointer_v<Method>
  auto function(std::string_view name, Method method) -> type_builder&;

  ///
  /// Documents the member added last, or the type before any member.
  /// \param text The documentation.
  /// \return This builder.
  ///
  auto doc(std::string_view text) -> type_builder&;

  ///
  /// Names the parameters of the function added last; see module_builder.
  /// \param names The names.
  /// \return This builder.
  ///
  auto params(std::convertible_to<std::string_view> auto... names) -> type_builder&;

  ///
  /// Marks the member added last, or the type before any member, as
  /// deprecated. A deprecated function warns on its first use.
  /// \param removed_at The API level at which it is removed.
  /// \param replacement What to use instead; may be empty.
  /// \return This builder.
  ///
  auto deprecated(int removed_at, std::string_view replacement = {}) -> type_builder&;

private: // Methods
  ///
  /// Records a member and makes it the one the documenting calls apply to.
  /// \param element The member.
  ///
  auto add(descriptor element) -> void;

private: // Variables
  lua_State* state_;
  detail::class_registration_t<T>* registration_;
  std::string path_;
  std::string last_;
  arude::detail::move_only_function_t<void(bool deprecated)> register_last_;
};

///
/// The builder for a module, which module() returns. Every method returns the
/// builder, so calls chain; .doc(), .params(), .deprecated() and
/// .path_param() apply to the element added last, or to the module before
/// any:
///
/// \code{.cpp}
/// lua.call([&player](arude::script::context& core) -> void {
///   arude::script::module(core, "player", player)
///     .function("seek", &mpv_player::seek).doc("Seeks to an absolute position.").params("seconds")
///     .property("volume", &mpv_player::volume, &mpv_player::set_volume).doc("0 to 100.")
///     .enumeration<loop_mode>("loop_mode");
/// });
/// \endcode
///
/// Every registration runs in protected mode, so running out of memory throws
/// exception_t instead of ending the process. A type used by a function or
/// property must be bound before it, with .type<T>() or .aggregate<T>().
///
/// A bound function may throw anything: it reaches Lua as an error carrying
/// arude::exception_report(). One returning std::expected returns the value,
/// or nil and the error, as io.open() does. It may return values and
/// std::shared_ptr to bound types, but no raw pointer, which a script could
/// keep past the object's life.
///
/// \tparam Object The class whose member functions are bound to the object
///         given to module(); void for a module of free functions and
///         lambdas.
///
template<typename Object = void>
class module_builder final
{
public: // Structors
  ///
  /// Ctor, for module(). Pushes nothing: each registration finds the module
  /// again.
  /// \param state The state of a context, which has opened the module.
  /// \param path The module's path.
  /// \param object The object member functions are bound to, or nullptr.
  /// \param loc The caller of module(), reported by an exception.
  ///
  module_builder(lua_State& state, std::string path, Object* object, std::source_location loc);

public: // Methods
  ///
  /// Adds a function: a free function, a lambda or other callable with a
  /// signature that can be read, or a member function of Object.
  /// \tparam F The function's type.
  /// \param name The name.
  /// \param function The function.
  /// \return This builder.
  /// \throws exception_t script_error::invalid_path if the name is invalid or
  ///         taken, or a parameter or result is a class that is not bound.
  ///
  template<detail::bindable_c F>
    requires(!std::is_convertible_v<F, lua_CFunction>)
  auto function(std::string_view name, F&& function) -> module_builder&;

  ///
  /// Adds a function written against Lua's C API, for one that takes any
  /// number of arguments. It may throw; give its parameters with
  /// .params("name: type", "...") and its results with .returns().
  /// \param name The name.
  /// \param function The function. It has no upvalues of its own.
  /// \return This builder.
  ///
  auto function(std::string_view name, lua_CFunction function) -> module_builder&;

  ///
  /// Adds a function that starts an operation elsewhere and returns at once,
  /// with an arude.operation a task can await. The operation finishes when a
  /// signal announces the end:
  ///
  /// \code{.cpp}
  /// arude::script::module(core, "stage", stage)
  ///   .async_function(
  ///     "move_to", &stage::start_move, stage.sigs().move_finished,
  ///     [](const double reached) -> std::optional<double> { return reached; })
  ///   .doc("Moves the stage, in millimetres, and gives where it stopped.").params("position");
  /// \endcode
  ///
  /// \code{.lua}
  /// local reached = arude.tasks.await(stage.move_to(10))
  /// \endcode
  ///
  /// Each call connects to the completion signal, then calls the trigger with
  /// its arguments. From then on every emission goes to the handler, which
  /// says whether it finishes the operation: true or a value does, false or
  /// std::nullopt leaves it waiting, so an emission that does not mark the
  /// end, such as a progress report, can be passed over. A value that is a
  /// std::expected finishes the operation with its value, or fails it with
  /// its error. The handler sees nothing of the call, so calls waiting at the
  /// same time are all finished by the first emission it accepts.
  ///
  /// The handler runs on the thread that emits, and may run there while the
  /// context goes, so it and what it uses must be safe there and outlive the
  /// context. The operation finishes on the context's thread. A trigger that
  /// throws raises the error in the calling script, and nothing waits; a
  /// handler that throws fails the operation. The connection is released when
  /// the operation finishes or the context goes.
  ///
  /// \tparam Trigger The trigger's type.
  /// \tparam A The completion signal's arguments.
  /// \tparam Collector The completion signal's collector.
  /// \tparam ThreadPolicy The completion signal's thread policy. One emitted
  ///         on other threads needs sigslot::multi_thread.
  /// \tparam Handler The handler's type.
  /// \param name The name.
  /// \param trigger Starts the operation, returning nothing: a callable, or a
  ///        member function of Object.
  /// \param completion The signal the end is announced on. It must outlive
  ///        the context.
  /// \param handler Called as handler(const A&...), giving bool or a
  ///        std::optional of what the operation finishes with.
  /// \return This builder.
  /// \throws exception_t script_error::invalid_path if the name is invalid or
  ///         taken, or a parameter is a class that is not bound.
  ///
  template<
    detail::bindable_c Trigger,
    typename... A,
    typename Collector,
    sigslot::thread_policy_c ThreadPolicy,
    typename Handler>
  auto async_function(
    std::string_view name,
    Trigger&& trigger,
    sigslot::sig<void(A...), Collector, ThreadPolicy>& completion,
    Handler&& handler) -> module_builder&;

  ///
  /// Adds a read-only property: a getter taking nothing, or a const member
  /// function of Object.
  /// \tparam Getter The getter's type.
  /// \param name The name.
  /// \param getter The getter.
  /// \return This builder.
  ///
  template<detail::bindable_c Getter>
  auto property(std::string_view name, Getter&& getter) -> module_builder&;

  ///
  /// Adds a property Lua may write.
  /// \tparam Getter The getter's type.
  /// \tparam Setter The setter's type: taking the value, returning nothing.
  /// \param name The name.
  /// \param getter The getter.
  /// \param setter The setter.
  /// \return This builder.
  ///
  template<detail::bindable_c Getter, detail::bindable_c Setter>
  auto property(std::string_view name, Getter&& getter, Setter&& setter) -> module_builder&;

  ///
  /// Adds a value, copied into Lua now.
  /// \tparam T The value's type.
  /// \param name The name.
  /// \param value The value.
  /// \return This builder.
  ///
  template<typename T>
  auto value(std::string_view name, const T& value) -> module_builder&;

  ///
  /// Adds an enum as a read-only table of its enumerators' names to their
  /// values, read through magic_enum. Values of E then cross as integers, and
  /// one from Lua must be an enumerator.
  /// \tparam E The enum.
  /// \param name The table's name.
  /// \return This builder.
  ///
  template<typename E>
    requires std::is_enum_v<E>
  auto enumeration(std::string_view name) -> module_builder&;

  ///
  /// Names an aggregate that crosses as a table, for the stubs. It must opt in
  /// with converts_as_table; nothing is added to the module.
  /// \tparam T The aggregate.
  /// \param name The name it is known by in the stubs.
  /// \return This builder.
  ///
  template<typename T>
  auto aggregate(std::string_view name) -> module_builder&;

  ///
  /// Binds a class that crosses as userdata, and its members. Scripts meet it
  /// only as the objects bound functions return; nothing is added to the
  /// module.
  /// \tparam T The class.
  /// \param name The name it is known by in the stubs and in messages.
  /// \param define Adds the members, given a type_builder<T>.
  /// \return This builder.
  ///
  template<typename T>
  auto type(std::string_view name, std::invocable<type_builder<T>&> auto&& define) -> module_builder&;

  ///
  /// Binds a signal into the module's sigs, the module's own module of
  /// signals, as an arude.signal scripts connect callbacks to:
  ///
  /// \code{.cpp}
  /// arude::script::module(core, "player", player)
  ///   .signal("file_loaded", player.sigs().file_loaded).doc("A file has been opened.")
  ///   .signal("closing", player.sigs().closing, arude::script::timeout{std::chrono::milliseconds{200}});
  /// \endcode
  ///
  /// \code{.lua}
  /// player.sigs.file_loaded:connect(function(path) print(path) end)
  /// \endcode
  ///
  /// The callbacks always run on the context's thread, with copies of the
  /// arguments. Emitted there, the signal calls them at once. Emitted on any
  /// other thread, a void signal posts them and returns; with wait, or with a
  /// result, the sender waits for them, but for no longer than the timeout.
  /// If the timeout passes, the sender has the result of no callbacks, those
  /// not yet called are skipped, and a warning is logged. A waiting emission
  /// on the GUI thread does not wait: it calls no callbacks and logs an error.
  ///
  /// A signal with a result folds what the callbacks return with its own
  /// collector, which must give something convertible to R, as all_of, any_of,
  /// and_all, or_all and sum do. Every callback runs before the fold, and one
  /// returning nothing gives no answer. A callback that fails is reported and
  /// the others still run.
  ///
  /// The connection is released when the context goes.
  ///
  /// \tparam R What the signal's slots return.
  /// \tparam A The signal's arguments. Each must be copyable, and none a raw
  ///         pointer or a view such as std::string_view, which could dangle
  ///         once copied for later.
  /// \tparam Collector The signal's collector.
  /// \tparam ThreadPolicy The signal's thread policy. A signal emitted on
  ///         other threads needs sigslot::multi_thread.
  /// \tparam Options The options' types.
  /// \param name The name in the module's sigs.
  /// \param sig The signal. With emittable, it must outlive the context.
  /// \param options Any of wait, coalesce, emittable, and timeout or
  ///        no_timeout; see arude/script/signal_options.hpp.
  /// \return This builder.
  /// \throws exception_t script_error::invalid_path if the name is invalid or
  ///         taken.
  ///
  template<typename R, typename... A, typename Collector, sigslot::thread_policy_c ThreadPolicy, typename... Options>
  auto signal(std::string_view name, sigslot::sig<R(A...), Collector, ThreadPolicy>& sig, const Options&... options)
    -> module_builder&;

  ///
  /// Binds every signal of a bundle, as signal() binds one with no options,
  /// each under its member's name:
  ///
  /// \code{.cpp}
  /// arude::script::module(core, "player")
  ///   .signal("progress", player.sigs().progress, arude::script::coalesce)
  ///   .signals(player.sigs());
  /// \endcode
  ///
  /// A member already bound as a signal is left as it is, so a signal that
  /// needs options is bound with signal() first. The documenting calls that
  /// follow apply to the last member bound.
  ///
  /// \tparam Bundle An aggregate whose members are all sigslot::sig, as a
  ///         sigs() bundle is; its members are read through reflect-cpp.
  /// \param bundle The bundle.
  /// \return This builder.
  /// \throws exception_t As signal() does.
  ///
  template<typename Bundle>
  auto signals(Bundle& bundle) -> module_builder&;

  ///
  /// Binds a query: a void request signal scripts answer, and the signal the
  /// folded answer comes back on. It is how a sender that must not wait, the
  /// GUI thread above all, asks scripts something:
  ///
  /// \code{.cpp}
  /// arude::script::module(core, "player")
  ///   .query("close_requested", player.sigs().close_requested, player.sigs().close_answered)
  ///   .doc("Return false to keep the player open.").params("path");
  /// \endcode
  ///
  /// Emitting the request returns at once. The Lua callbacks run on the
  /// context's thread, their answers are folded with Collector, and the
  /// answer signal is emitted with the result followed by the request's
  /// arguments, so its receiver knows which request it answers. The answer
  /// is posted through the GUI dispatcher when the request came from the GUI
  /// thread, and emitted on the context's thread otherwise. A request the
  /// context drops, because it goes first, is answered as if no callback had
  /// answered. Scripts see the request as an arude.signal in the module's
  /// sigs, as .signal() binds one.
  ///
  /// \tparam Collector Folds the answers into a Result: all_of by default,
  ///         or any_of, and_all, or_all, sum, or one of the host's own.
  /// \tparam A The request's arguments, as for signal().
  /// \tparam RequestCollector The request's collector, unused.
  /// \tparam RequestPolicy The request's thread policy.
  /// \tparam Result The answer, the answer signal's first argument.
  /// \tparam B The rest of the answer signal's arguments, which must be A.
  /// \tparam AnswerCollector The answer signal's collector.
  /// \tparam AnswerPolicy The answer signal's thread policy.
  /// \param name The request's name in the module's sigs.
  /// \param request The request signal.
  /// \param answer The answer signal, which must outlive the context and
  ///        whatever the GUI dispatcher still holds.
  /// \return This builder.
  /// \throws exception_t script_error::invalid_path if the name is invalid or
  ///         taken.
  ///
  template<
    typename Collector = sigslot::all_of,
    typename... A,
    typename RequestCollector,
    sigslot::thread_policy_c RequestPolicy,
    typename Result,
    typename... B,
    typename AnswerCollector,
    sigslot::thread_policy_c AnswerPolicy>
  auto query(
    std::string_view name,
    sigslot::sig<void(A...), RequestCollector, RequestPolicy>& request,
    sigslot::sig<void(Result, B...), AnswerCollector, AnswerPolicy>& answer) -> module_builder&;

  ///
  /// Documents the element added last, or the module before any.
  /// \param text The documentation.
  /// \return This builder.
  ///
  auto doc(std::string_view text) -> module_builder&;

  ///
  /// Names the parameters of the function added last, which C++ signatures
  /// do not carry. A name may give its type after ": ", as in "path: string",
  /// and "..." stands for any number of further arguments.
  /// \param names The names, in order.
  /// \return This builder.
  ///
  auto params(std::convertible_to<std::string_view> auto... names) -> module_builder&;

  ///
  /// Gives the result types of the function added last, as annotations spell
  /// them, for one bound with a lua_CFunction.
  /// \param types The types, in order.
  /// \return This builder.
  ///
  auto returns(std::convertible_to<std::string_view> auto... types) -> module_builder&;

  ///
  /// Marks the element added last, or the module before any, as deprecated.
  /// A deprecated function or property warns on its first use, on the channel
  /// "lua", and the use is listed by registry::deprecated_uses(). The stubs
  /// mark it for every kind.
  /// \param removed_at The API level at which it is removed.
  /// \param replacement What to use instead; may be empty.
  /// \return This builder.
  ///
  auto deprecated(int removed_at, std::string_view replacement = {}) -> module_builder&;

  ///
  /// Makes the function added last check one of its arguments before it is
  /// called: that it is a virtual path keeping the rules, naming a mount the
  /// calling code reaches, and, for access::write, a mount that can be
  /// written. The function then uses the path through
  /// context::calling_file_system(), which an addon's mounts are checked
  /// against, so a host function can never be pointed at a file the caller
  /// should not touch.
  /// \param index The argument's position, from 1.
  /// \param mode What the function uses the path for.
  /// \return This builder.
  ///
  auto path_param(int index, access mode) -> module_builder&;

private: // Methods
  ///
  /// Records an element and makes it the one the documenting calls apply to.
  /// Checked before anything is added to Lua.
  /// \param element The element.
  /// \return The element as recorded.
  ///
  auto add(descriptor element) -> descriptor&;

  ///
  /// Runs work on the module in protected mode, with the module pushed.
  /// \param body The work, given the state and where the module is.
  ///
  auto with_module(auto&& body) -> void;

  ///
  /// Binds a member function of Object to the builder's object; leaves any
  /// other callable as it is.
  /// \tparam F The function's type.
  /// \param function The function.
  /// \return What calls it.
  ///
  template<typename F>
  auto bind_object(F&& function);

  ///
  /// Turns a function given to the builder into one LuaBridge3 can push.
  /// \tparam F The function's type.
  /// \param function The function.
  /// \return The wrapper.
  ///
  template<typename F>
  auto wrap(F&& function);

  ///
  /// Adds the Lua side of a bound signal or query to the module's sigs,
  /// creating that first, so it is listed ahead of its signals.
  /// \tparam R What the callbacks return.
  /// \tparam A The signal's arguments.
  /// \param name The name in the module's sigs.
  /// \param push_emit Pushes what sig:emit() calls; empty for none.
  /// \return What was made.
  ///
  template<typename R, typename... A>
  auto add_signal(std::string_view name, const std::function<void(lua_State&)>& push_emit) -> detail::bound_signal;

  ///
  /// \param name A member's name.
  /// \return Its path.
  ///
  [[nodiscard]] auto path_of(std::string_view name) const -> std::string;

  ///
  /// \return The element added last.
  ///
  [[nodiscard]] auto last() -> descriptor&;

private: // Variables
  lua_State* state_;
  std::string path_;
  Object* object_;
  std::source_location loc_;
  std::string last_;
};

///
/// Opens a module for binding, creating it and every module above it that
/// does not exist yet. A top-level module is a global, such as player;
/// "arude.vfs" is a module inside arude. Must be called on the context's
/// thread: with an engine, from inside engine::call() or engine::post().
/// \param core The context.
/// \param path The module's path, with "." between the parts.
/// \param loc The caller, reported by an exception.
/// \return The builder.
/// \throws exception_t script_error::invalid_path if a part is not a valid
///         name, or names something that is not a module.
///
[[nodiscard]] auto module(
  context& core, std::string_view path, std::source_location loc = std::source_location::current()) -> module_builder<>;

///
/// Opens a module whose member functions and getters are bound to an object.
/// The object must outlive the context.
/// \tparam Object The object's class.
/// \param core The context.
/// \param path The module's path.
/// \param object The object.
/// \param loc The caller, reported by an exception.
/// \return The builder.
/// \throws exception_t As module(context&, std::string_view) does.
///
template<typename Object>
[[nodiscard]] auto
module(context& core, std::string_view path, Object& object, std::source_location loc = std::source_location::current())
  -> module_builder<Object>;

namespace detail
{

///
/// Opens a module on a state: for module(), and for the base library, which
/// is bound before its context exists.
/// \tparam Object The class of the object, or void.
/// \param state The state of a context.
/// \param path The module's path.
/// \param object The object, or nullptr.
/// \param loc The caller, reported by an exception.
/// \return The builder.
///
template<typename Object>
[[nodiscard]] auto open_module(lua_State& state, std::string_view path, Object* object, std::source_location loc)
  -> module_builder<Object>;

///
/// \return How long a waiting sender of a signal bound with no timeout option
///         waits.
///
inline auto signal_limit() -> std::optional<std::chrono::milliseconds>;

///
/// Reads how long a waiting sender waits from the options given to
/// module_builder::signal().
/// \tparam First The first option's type.
/// \tparam Rest The others' types.
/// \param first The first option.
/// \param rest The others.
/// \return The timeout's limit, std::nullopt for no_timeout, or
///         default_signal_timeout for neither.
///
template<typename First, typename... Rest>
auto signal_limit(const First& first, const Rest&... rest) -> std::optional<std::chrono::milliseconds>;

///
/// Makes what sig:emit() calls for a signal bound as emittable: a function
/// converting its arguments and emitting the C++ signal.
/// \tparam R What the signal's slots return.
/// \tparam A The signal's arguments.
/// \tparam Collector The signal's collector.
/// \tparam ThreadPolicy The signal's thread policy.
/// \param sig The signal, which must outlive the context.
/// \return What pushes the function.
///
template<typename R, typename... A, typename Collector, sigslot::thread_policy_c ThreadPolicy>
auto emitter_of(sigslot::sig<R(A...), Collector, ThreadPolicy>& sig) -> std::function<void(lua_State&)>;

///
/// Checks, at compile time, that a bound signal's arguments can be copied to
/// the context's thread and handed to scripts.
/// \tparam A The arguments.
/// \return true; a failing check stops the compilation instead.
///
template<typename... A>
consteval auto check_signal_arguments() -> bool;

///
/// The C++ end of a bound signal: what its slot calls, which sees the
/// emission to the Lua callbacks on the context's thread. Shared by the slot
/// and the deliveries it posts, so it outlives both.
/// \tparam R What the signal's slots return.
/// \tparam Collector The signal's collector, which folds the answers.
/// \tparam A The signal's arguments.
///
template<typename R, typename Collector, typename... A>
class signal_link final
{
public: // Typedefs
  ///
  /// The arguments of one emission, as copies.
  ///
  using arguments_t = std::tuple<std::decay_t<A>...>;

  ///
  /// The answers of the Lua callbacks; unused for a void signal.
  ///
  using answers_t = std::vector<std::conditional_t<std::is_void_v<R>, bool, R>>;

public: // Structors
  ///
  /// Ctor.
  /// \param state The context's state.
  /// \param bound The Lua side of the signal.
  /// \param waits Whether the sender waits for the callbacks.
  /// \param coalesces Whether only the latest pending emission is kept.
  /// \param limit How long a waiting sender waits; std::nullopt for ever.
  ///
  signal_link(
    lua_State& state, bound_signal bound, bool waits, bool coalesces, std::optional<std::chrono::milliseconds> limit);

public: // Methods
  ///
  /// Sees an emission to the Lua callbacks.
  /// \param self This link, kept alive by the deliveries posted.
  /// \param arguments The arguments.
  /// \return The answers folded by the collector.
  ///
  static auto emit(const std::shared_ptr<signal_link>& self, const std::decay_t<A>&... arguments) -> R;

  ///
  /// Calls the Lua callbacks, on the context's thread.
  /// \param state The state.
  /// \param arguments The arguments.
  /// \param wait The waiting sender, asked before each callback; nullptr if
  ///        none waits.
  /// \param answers Where the answers go; nullptr to drop them.
  ///
  auto deliver(lua_State& state, const arguments_t& arguments, const signal_wait* wait, answers_t* answers) const
    -> void;

  ///
  /// \param answers The answers.
  /// \return The answers folded by the collector.
  ///
  static auto fold(answers_t& answers) -> R;

private: // Methods
  ///
  /// Posts the latest emission of a coalescing signal, unless one is posted
  /// already.
  /// \param self This link.
  /// \param box The context's mailbox.
  /// \param arguments The arguments.
  ///
  static auto post_latest(const std::shared_ptr<signal_link>& self, mailbox& box, arguments_t arguments) -> void;

private: // Variables
  lua_State* state_;
  std::weak_ptr<mailbox> mailbox_;
  std::string path_;
  int deliver_;
  std::string result_name_;
  bool waits_;
  bool coalesces_;
  std::optional<std::chrono::milliseconds> limit_;
  std::mutex latest_mutex_;
  std::optional<arguments_t> latest_;
};

///
/// The answer to one request of a bound query, sent exactly once: with the
/// folded answers once the delivery has run, or as if no callback had
/// answered if the request is dropped first.
/// \tparam Answer The answer signal's type.
/// \tparam Result The answer.
/// \tparam A The request's arguments.
///
template<typename Answer, typename Result, typename... A>
class query_reply final
{
public: // Typedefs
  ///
  /// The request's arguments, as copies.
  ///
  using arguments_t = std::tuple<std::decay_t<A>...>;

public: // Structors / Operators
  ///
  /// Ctor.
  /// \param answer The answer signal.
  /// \param gui The dispatcher the answer is posted through, or nullptr to
  ///        emit it on the thread that sends it.
  /// \param arguments The request's arguments.
  /// \param unanswered What is sent if the request is dropped.
  ///
  query_reply(Answer& answer, gui_dispatcher* gui, arguments_t arguments, Result unanswered);

  ///
  /// Move ctor; the moved-from reply sends nothing.
  /// \param other The reply to move from.
  ///
  query_reply(query_reply&& other) noexcept;

  ///
  /// Not copyable: it would answer twice.
  ///
  query_reply(const query_reply&) = delete;

  ///
  /// Dtor, sending the unanswered result unless send() came first. What the
  /// answer's slots throw is logged.
  ///
  ~query_reply();

  ///
  /// Not move-assignable: nothing needs it.
  ///
  auto operator=(query_reply&&) -> query_reply& = delete;

  ///
  /// Not copyable.
  ///
  auto operator=(const query_reply&) -> query_reply& = delete;

public: // Methods
  ///
  /// \return The request's arguments.
  ///
  [[nodiscard]] auto arguments() const -> const arguments_t&;

  ///
  /// Sends the answer.
  /// \param result The answer.
  /// \throws Whatever the answer's slots throw, when it is emitted here.
  ///
  auto send(Result result) -> void;

private: // Variables
  Answer* answer_;
  gui_dispatcher* gui_;
  arguments_t arguments_;
  Result unanswered_;
  bool pending_ = true;
};

///
/// The C++ end of a bound query: what the request's slot calls.
/// \tparam Collector Folds the answers.
/// \tparam Answer The answer signal's type.
/// \tparam Result The answer.
/// \tparam A The request's arguments.
///
template<typename Collector, typename Answer, typename Result, typename... A>
class query_link final
{
public: // Typedefs
  ///
  /// What runs the Lua callbacks and folds their answers.
  ///
  using signal_link_t = signal_link<Result, Collector, A...>;

  ///
  /// The answer to one request.
  ///
  using reply_t = query_reply<Answer, Result, A...>;

public: // Structors
  ///
  /// Ctor.
  /// \param state The context's state.
  /// \param bound The Lua side of the request.
  /// \param answer The answer signal.
  ///
  query_link(lua_State& state, bound_signal bound, Answer& answer);

public: // Methods
  ///
  /// Sees a request to the Lua callbacks, and sends the answer.
  /// \param self This link, kept alive by the deliveries posted.
  /// \param arguments The request's arguments.
  ///
  static auto request(const std::shared_ptr<query_link>& self, const std::decay_t<A>&... arguments) -> void;

private: // Methods
  ///
  /// Runs the Lua callbacks on the context's thread, and sends the answer.
  /// \param state The state.
  /// \param reply The answer to send.
  ///
  auto answer(lua_State& state, reply_t& reply) const -> void;

private: // Variables
  lua_State* state_;
  std::weak_ptr<mailbox> mailbox_;
  Answer* answer_;
  signal_link_t link_;
};

///
///
template<typename E>
auto to_lua_error(const E& error)
{
  if constexpr(std::is_enum_v<E>)
  {
    auto code = std::string{enum_name(error)};
    auto message = code;
    std::ranges::replace(message, '_', ' ');
    return error_object{.code = std::move(code), .message = std::move(message)};
  }
  else
  {
    static_assert(std::is_convertible_v<const E&, std::string_view>, "arude::script: an error must be an enum or text");
    return std::string{std::string_view{error}};
  }
}

///
///
template<typename R>
auto to_lua_result(R&& result) -> lua_result_t<R>
{
  using plain_t = std::remove_cvref_t<R>;
  if constexpr(is_specialization<plain_t, std::expected>)
  {
    if(!result.has_value())
    {
      return {std::nullopt, to_lua_error(result.error())};
    }
    if constexpr(std::is_void_v<typename plain_t::value_type>)
    {
      return {true, std::nullopt};
    }
    else
    {
      return {std::forward<R>(result).value(), std::nullopt};
    }
  }
  else
  {
    return std::forward<R>(result);
  }
}

///
///
template<typename F, typename R, typename... A>
auto make_wrapper(F function, std::type_identity<R(A...)> /*signature*/)
{
  static_assert(
    !std::is_pointer_v<std::remove_cvref_t<R>> || is_text<std::remove_cvref_t<R>>,
    "arude::script: a bound function cannot return a raw pointer, which a script could keep past the object's life");
  if constexpr(stdexec::sender<std::remove_cvref_t<R>>)
  {
    return [function = std::move(function)](A... arguments, lua_State* const state) -> luabridge::LuaRef
    {
      try
      {
        return start_operation(*state, std::invoke(function, std::forward<A>(arguments)...));
      }
      catch(...)
      {
        rethrow_for_lua();
      }
    };
  }
  else
  {
    return make_plain_wrapper(std::move(function), std::type_identity<R(A...)>{});
  }
}

///
///
template<typename F, typename R, typename... A>
auto make_plain_wrapper(F function, std::type_identity<R(A...)> /*signature*/)
{
  return [function = std::move(function)](A... arguments) -> lua_result_t<R>
  {
    try
    {
      if constexpr(std::is_void_v<R>)
      {
        std::invoke(function, std::forward<A>(arguments)...);
      }
      else
      {
        return to_lua_result(std::invoke(function, std::forward<A>(arguments)...));
      }
    }
    catch(...)
    {
      rethrow_for_lua();
    }
  };
}

///
///
template<typename E>
auto describe_error(const E& error) -> std::string
{
  if constexpr(std::same_as<E, std::exception_ptr>)
  {
    try
    {
      std::rethrow_exception(error);
    }
    catch(...)
    {
      return exception_report();
    }
  }
  else if constexpr(std::same_as<E, std::error_code>)
  {
    return error.message();
  }
  else if constexpr(std::is_enum_v<E>)
  {
    auto message = std::string{enum_name(error)};
    std::ranges::replace(message, '_', ' ');
    return message;
  }
  else if constexpr(std::convertible_to<const E&, std::string_view>)
  {
    return std::string{std::string_view{error}};
  }
  else
  {
    return "the operation failed";
  }
}

///
///
template<typename S>
auto start_operation(lua_State& state, S sender) -> luabridge::LuaRef
{
  const auto completer = std::make_shared<const operation_completer>(state, create_operation(state));
  auto operation = luabridge::LuaRef::fromStack(&state, -1);
  lua_pop(&state, 1);
  // Each completion posts the outcome to the context's thread. They are
  // noexcept, as spawn() requires; a completion that cannot even be posted is
  // logged, and the operation never finishes.
  stdexec::spawn(
    std::move(sender) |
      stdexec::then(
        [completer](auto&&... values) noexcept -> void
        {
          try
          {
            completer->succeed(push_values(std::forward<decltype(values)>(values)...));
          }
          catch(...)
          {
            log_failure("The completion of an operation");
          }
        }) |
      stdexec::upon_error(
        [completer](const auto& error) noexcept -> void
        {
          try
          {
            completer->fail(describe_error(error));
          }
          catch(...)
          {
            log_failure("The completion of an operation");
          }
        }) |
      stdexec::upon_stopped(
        [completer] noexcept -> void
        {
          try
          {
            completer->fail("the operation was stopped");
          }
          catch(...)
          {
            log_failure("The completion of an operation");
          }
        }),
    operation_scope(state).token());
  return operation;
}

///
///
template<typename... T>
auto push_values(T... values) -> push_results_t
{
  return [results = std::tuple<T...>{std::move(values)...}](lua_State& target) -> int
  {
    std::apply(
      [&target](const auto&... result) -> void
      {
        (
          [&target](const auto& value) -> void
          {
            if(const auto pushed = luabridge::Stack<std::remove_cvref_t<decltype(value)>>::push(&target, value);
               !pushed)
            {
              throw exception_t{pushed.message(), script_error::runtime};
            }
          }(result),
          ...);
      },
      results);
    return static_cast<int>(sizeof...(T));
  };
}

///
///
template<typename T>
auto finish_operation(const operation_completer& completer, T&& value) -> void
{
  using plain_t = std::remove_cvref_t<T>;
  if constexpr(is_specialization<plain_t, std::expected>)
  {
    if(!value.has_value())
    {
      completer.fail(describe_error(value.error()));
    }
    else if constexpr(std::is_void_v<typename plain_t::value_type>)
    {
      completer.succeed(push_values());
    }
    else
    {
      completer.succeed(push_values(std::forward<T>(value).value()));
    }
  }
  else
  {
    completer.succeed(push_values(std::forward<T>(value)));
  }
}

///
///
template<typename Handler, typename... V>
auto complete_operation(
  const sigslot::connection& self, const operation_completer& completer, const Handler& handler, const V&... values)
  -> void
{
  auto claimed = false;
  const auto claim = [&self, &claimed] -> bool
  {
    claimed = self.disconnect();
    return claimed;
  };
  try
  {
    if constexpr(std::same_as<std::invoke_result_t<const Handler&, const V&...>, bool>)
    {
      if(std::invoke(handler, values...) && claim())
      {
        completer.succeed(push_values());
      }
    }
    else if(auto outcome = std::invoke(handler, values...); outcome && claim())
    {
      finish_operation(completer, std::move(*outcome));
    }
  }
  catch(...)
  {
    try
    {
      if(claimed || self.disconnect())
      {
        completer.fail(exception_report());
      }
    }
    catch(...)
    {
      log_failure("The completion of an operation");
    }
  }
}

///
///
template<typename F, typename Handler, typename... A, typename Collector, typename ThreadPolicy, typename... B>
auto make_async_wrapper(
  F trigger,
  sigslot::sig<void(A...), Collector, ThreadPolicy>& completion,
  Handler handler,
  std::type_identity<void(B...)> /*signature*/)
{
  return
    [trigger = std::move(trigger),
     completion = &completion,
     handler =
       std::make_shared<const Handler>(std::move(handler))](B... arguments, lua_State* const state) -> luabridge::LuaRef
  {
    try
    {
      const auto completer = std::make_shared<const operation_completer>(*state, create_operation(*state));
      auto operation = luabridge::LuaRef::fromStack(state, -1);
      lua_pop(state, 1);
      // Connected before the trigger runs, so a completion it emits at once
      // is not missed. The slot runs on whichever thread emits.
      const auto connection = completion->connect_extended(
        [completer, handler](const sigslot::connection& self, const std::decay_t<A>&... values) -> void
        { complete_operation(self, *completer, *handler, values...); });
      keep_connection(*state, sigslot::scoped_connection{connection});
      try
      {
        std::invoke(trigger, std::forward<B>(arguments)...);
      }
      catch(...)
      {
        connection.disconnect();
        throw;
      }
      return operation;
    }
    catch(...)
    {
      rethrow_for_lua();
    }
  };
}

///
///
template<typename T>
auto lua_type_name(const registry& bindings) -> std::string
{
  using plain_t = std::remove_cvref_t<T>;
  if constexpr(std::is_same_v<plain_t, bool>)
  {
    return "boolean";
  }
  else if constexpr(std::is_integral_v<plain_t>)
  {
    return "integer";
  }
  else if constexpr(std::is_floating_point_v<plain_t>)
  {
    return "number";
  }
  else if constexpr(is_text<plain_t>)
  {
    return "string";
  }
  else if constexpr(std::is_same_v<plain_t, luabridge::LuaRef>)
  {
    return "any";
  }
  else if constexpr(is_specialization<plain_t, std::optional>)
  {
    return lua_type_name<typename plain_t::value_type>(bindings).append("?");
  }
  else if constexpr(is_specialization<plain_t, std::vector> || is_std_array<plain_t>)
  {
    return lua_type_name<typename plain_t::value_type>(bindings).append("[]");
  }
  else if constexpr(is_specialization<plain_t, std::map> || is_specialization<plain_t, std::unordered_map>)
  {
    return std::format(
      "table<{}, {}>",
      lua_type_name<typename plain_t::key_type>(bindings),
      lua_type_name<typename plain_t::mapped_type>(bindings));
  }
  else if constexpr(is_specialization<plain_t, std::shared_ptr>)
  {
    return lua_type_name<typename plain_t::element_type>(bindings);
  }
  else if constexpr(std::is_pointer_v<plain_t>)
  {
    return lua_type_name<std::remove_pointer_t<plain_t>>(bindings);
  }
  else if constexpr(std::is_enum_v<plain_t>)
  {
    const auto name = bindings.lua_name(type_name<plain_t>());
    return name ? std::string{*name} : std::string{"integer"};
  }
  else if constexpr(std::is_class_v<plain_t>)
  {
    if(const auto name = bindings.lua_name(type_name<plain_t>()))
    {
      return std::string{*name};
    }
    throw exception_t{
      std::format(
        "the C++ type {} is not bound; bind it with .type<>() or .aggregate<>() before what uses it",
        type_name<plain_t>()),
      script_error::invalid_path};
  }
  else
  {
    static_assert(false, "arude::script: a type Lua cannot hold");
  }
}

///
///
template<typename R>
auto lua_result_names(const registry& bindings) -> std::vector<std::string>
{
  using plain_t = std::remove_cvref_t<R>;
  if constexpr(std::is_void_v<plain_t>)
  {
    return {};
  }
  else if constexpr(is_specialization<plain_t, std::expected>)
  {
    using value_t = plain_t::value_type;
    using error_t = decltype(to_lua_error(std::declval<const typename plain_t::error_type&>()));
    auto value = std::string{};
    if constexpr(std::is_void_v<value_t>)
    {
      value = "boolean?";
    }
    else
    {
      value = lua_type_name<value_t>(bindings).append("?");
    }
    return {value, std::is_same_v<error_t, error_object> ? std::string{"arude.error?"} : std::string{"string?"}};
  }
  else if constexpr(stdexec::sender<plain_t>)
  {
    return {"arude.operation"};
  }
  else if constexpr(is_specialization<plain_t, std::tuple>)
  {
    return std::apply(
      [&bindings](const auto&... elements) -> std::vector<std::string>
      { return {lua_type_name<decltype(elements)>(bindings)...}; },
      plain_t{});
  }
  else
  {
    return {lua_type_name<plain_t>(bindings)};
  }
}

///
///
template<typename R, typename... A>
auto describe_function(descriptor& element, const registry& bindings, std::type_identity<R(A...)> /*signature*/) -> void
{
  element.parameters.clear();
  (
    [&element, &bindings] -> void
    {
      if constexpr(!std::is_same_v<std::remove_cvref_t<A>, lua_State*>)
      {
        element.parameters.push_back(parameter{{}, lua_type_name<A>(bindings)});
      }
    }(),
    ...);
  element.results = lua_result_names<R>(bindings);
}

///
///
template<typename T>
auto lua_literal(const T& value) -> std::string
{
  if constexpr(std::is_same_v<T, bool>)
  {
    return value ? "true" : "false";
  }
  else if constexpr(std::is_floating_point_v<T>)
  {
    // Lua has no literal for these; an expression is the closest.
    if(std::isnan(value))
    {
      return "0/0";
    }
    if(std::isinf(value))
    {
      return value < 0 ? "-math.huge" : "math.huge";
    }
    return std::format("{}", value);
  }
  else if constexpr(std::is_arithmetic_v<T>)
  {
    return std::format("{}", value);
  }
  else if constexpr(std::is_enum_v<T>)
  {
    return std::format("{}", std::to_underlying(value));
  }
  else if constexpr(std::is_convertible_v<const T&, std::string_view>)
  {
    return std::format("{:?}", std::string_view{value});
  }
  else
  {
    return {};
  }
}

} // namespace detail

///
///
template<typename T>
type_builder<T>::type_builder(lua_State& state, detail::class_registration_t<T>& registration, std::string path)
  : state_{&state}
  , registration_{&registration}
  , path_{std::move(path)}
  , last_{path_}
{
}

///
///
template<typename T>
template<typename V>
  requires(!std::is_function_v<V>)
auto type_builder<T>::property(const std::string_view name, V T::* const field) -> type_builder&
{
  const auto& bindings = detail::registry_of(*state_);
  add(
    descriptor{
      .path = std::format("{}.{}", path_, name),
      .kind = element_kind::field,
      .type = detail::lua_type_name<V>(bindings),
    });
  registration_->addProperty(std::string{name}.c_str(), field);
  register_last_ = nullptr;
  return *this;
}

///
///
template<typename T>
template<typename V>
  requires(!std::is_function_v<V>)
auto type_builder<T>::property(const std::string_view name, V T::* const field, writable_t /*mark*/) -> type_builder&
{
  const auto& bindings = detail::registry_of(*state_);
  add(
    descriptor{
      .path = std::format("{}.{}", path_, name),
      .kind = element_kind::field,
      .type = detail::lua_type_name<V>(bindings),
      .writable = true,
    });
  registration_->addProperty(std::string{name}.c_str(), field, field);
  register_last_ = nullptr;
  return *this;
}

///
///
template<typename T>
template<typename Getter>
  requires std::is_member_function_pointer_v<Getter>
auto type_builder<T>::property(const std::string_view name, const Getter getter) -> type_builder&
{
  using value_t = detail::signature<Getter>::result_t;
  const auto& bindings = detail::registry_of(*state_);
  add(
    descriptor{
      .path = std::format("{}.{}", path_, name),
      .kind = element_kind::field,
      .type = detail::lua_type_name<value_t>(bindings),
    });
  registration_->addProperty(
    std::string{name}.c_str(), detail::make_wrapper(getter, std::type_identity<value_t(const T*)>{}));
  register_last_ = nullptr;
  return *this;
}

///
///
template<typename T>
template<typename Getter, typename Setter>
  requires std::is_member_function_pointer_v<Getter> && std::is_member_function_pointer_v<Setter>
auto type_builder<T>::property(const std::string_view name, const Getter getter, const Setter setter) -> type_builder&
{
  using value_t = detail::signature<Getter>::result_t;
  const auto& bindings = detail::registry_of(*state_);
  add(
    descriptor{
      .path = std::format("{}.{}", path_, name),
      .kind = element_kind::field,
      .type = detail::lua_type_name<value_t>(bindings),
      .writable = true,
    });
  registration_->addProperty(
    std::string{name}.c_str(),
    detail::make_wrapper(getter, std::type_identity<value_t(const T*)>{}),
    detail::make_wrapper(setter, std::type_identity<void(T*, std::remove_cvref_t<value_t>)>{}));
  register_last_ = nullptr;
  return *this;
}

///
///
template<typename T>
template<typename Method>
  requires std::is_member_function_pointer_v<Method>
auto type_builder<T>::function(const std::string_view name, const Method method) -> type_builder&
{
  using class_t = detail::signature<Method>::class_t;
  const auto& bindings = detail::registry_of(*state_);
  auto element = descriptor{.path = std::format("{}.{}", path_, name), .kind = element_kind::method};
  detail::describe_function(element, bindings, std::type_identity<typename detail::signature<Method>::function_t>{});
  add(std::move(element));
  register_last_ = [this, member = std::string{name}, method](const bool deprecated) -> void
  {
    [this, &member, method, deprecated]<typename R, typename... A>(std::type_identity<R(A...)>) -> void
    {
      if(deprecated)
      {
        registration_->addFunction(
          member.c_str(),
          detail::make_wrapper(
            [method, path = last_](class_t* self, A... arguments, lua_State* state) -> R
            {
              detail::note_deprecated_use(*state, path);
              return std::invoke(method, self, std::forward<A>(arguments)...);
            },
            std::type_identity<R(class_t*, A..., lua_State*)>{}));
      }
      else
      {
        registration_->addFunction(
          member.c_str(), detail::make_wrapper(method, std::type_identity<R(class_t*, A...)>{}));
      }
    }(std::type_identity<typename detail::signature<Method>::function_t>{});
  };
  register_last_(false);
  return *this;
}

///
///
template<typename T>
auto type_builder<T>::doc(const std::string_view text) -> type_builder&
{
  detail::registry_of(*state_).find(last_)->doc = text;
  return *this;
}

///
///
template<typename T>
auto type_builder<T>::params(std::convertible_to<std::string_view> auto... names) -> type_builder&
{
  detail::apply_params(*detail::registry_of(*state_).find(last_), {std::string_view{names}...});
  return *this;
}

///
///
template<typename T>
auto type_builder<T>::deprecated(const int removed_at, const std::string_view replacement) -> type_builder&
{
  detail::registry_of(*state_).find(last_)->deprecated =
    deprecation{.removed_at = removed_at, .replacement = std::string{replacement}};
  if(register_last_)
  {
    register_last_(true);
  }
  return *this;
}

///
///
template<typename T>
auto type_builder<T>::add(descriptor element) -> void
{
  const auto& added = detail::registry_of(*state_).add(std::move(element));
  last_ = added.path;
}

namespace detail
{

///
///
inline auto signal_limit() -> std::optional<std::chrono::milliseconds>
{
  return default_signal_timeout;
}

///
///
template<typename First, typename... Rest>
auto signal_limit(const First& first, const Rest&... rest) -> std::optional<std::chrono::milliseconds>
{
  if constexpr(std::same_as<First, timeout>)
  {
    return first.limit();
  }
  else if constexpr(std::same_as<First, no_timeout_t>)
  {
    return std::nullopt;
  }
  else
  {
    return signal_limit(rest...);
  }
}

///
///
template<typename... A>
consteval auto check_signal_arguments() -> bool
{
  static_assert(
    (std::copy_constructible<std::decay_t<A>> && ...), "arude::script: a bound signal's arguments must be copyable");
  static_assert(
    (!std::is_pointer_v<std::decay_t<A>> && ...),
    "arude::script: a bound signal cannot pass a raw pointer, const char* included, which could dangle once "
    "copied for later; pass std::string, a value or a std::shared_ptr");
  static_assert(
    (!is_view<std::decay_t<A>> && ...),
    "arude::script: a bound signal's arguments are copied for later, so a view such as std::string_view or "
    "std::span would dangle; pass std::string or a container");
  return true;
}

///
///
template<typename R, typename... A, typename Collector, sigslot::thread_policy_c ThreadPolicy>
auto emitter_of(sigslot::sig<R(A...), Collector, ThreadPolicy>& sig) -> std::function<void(lua_State&)>
{
  using result_t = sigslot::sig<R(A...), Collector, ThreadPolicy>::result_t;
  return [signal = &sig](lua_State& state) -> void
  {
    luabridge::LuaRef::newFunction(
      &state,
      make_wrapper(
        [signal](A... arguments) -> result_t { return (*signal)(std::forward<A>(arguments)...); },
        std::type_identity<result_t(A...)>{}))
      .push(&state);
  };
}

///
///
template<typename R, typename Collector, typename... A>
signal_link<R, Collector, A...>::signal_link(
  lua_State& state,
  bound_signal bound,
  const bool waits,
  const bool coalesces,
  const std::optional<std::chrono::milliseconds> limit)
  : state_{&state}
  , mailbox_{mailbox_of(state)}
  , path_{std::move(bound.path)}
  , deliver_{bound.deliver}
  , result_name_{std::move(bound.result_name)}
  , waits_{waits}
  , coalesces_{coalesces}
  , limit_{limit}
{
}

///
///
template<typename R, typename Collector, typename... A>
auto signal_link<R, Collector, A...>::emit(
  const std::shared_ptr<signal_link>& self, const std::decay_t<A>&... arguments) -> R
{
  auto answers = answers_t{};
  const auto box = self->mailbox_.lock();
  if(!box)
  {
    return fold(answers);
  }
  switch(route_emission(*box, self->waits_, self->path_))
  {
  case signal_route::direct: self->deliver(*self->state_, arguments_t{arguments...}, nullptr, &answers); break;
  case signal_route::refuse: break;
  case signal_route::post:
    if(!self->waits_)
    {
      if(self->coalesces_)
      {
        post_latest(self, *box, arguments_t{arguments...});
      }
      else
      {
        std::ignore = box->post(
          [self, posted = arguments_t{arguments...}](lua_State& state) -> void
          { self->deliver(state, posted, nullptr, nullptr); });
      }
      break;
    }
    {
      const auto wait = std::make_shared<signal_wait>();
      const auto posted_answers = std::make_shared<answers_t>();
      std::ignore = box->post(
        [self, posted = arguments_t{arguments...}, wait, posted_answers, finisher = wait_finisher{wait}](
          lua_State& state) -> void
        {
          self->deliver(state, posted, wait.get(), posted_answers.get());
          wait->finish();
        });
      if(wait->wait(self->limit_))
      {
        answers = std::move(*posted_answers);
      }
      else
      {
        note_signal_timeout(self->path_, self->limit_.value_or(std::chrono::milliseconds{0}));
      }
    }
    break;
  }
  return fold(answers);
}

///
///
template<typename R, typename Collector, typename... A>
auto signal_link<R, Collector, A...>::deliver(
  lua_State& state, const arguments_t& arguments, const signal_wait* const wait, answers_t* const answers) const -> void
{
  const auto push_arguments = std::function<int(lua_State&)>{
    [&arguments](lua_State& target) -> int
    {
      std::apply(
        [&target](const auto&... values) -> void
        {
          (
            [&target](const auto& value) -> void
            {
              if(const auto pushed = luabridge::Stack<std::remove_cvref_t<decltype(value)>>::push(&target, value);
                 !pushed)
              {
                throw exception_t{pushed.message(), script_error::runtime};
              }
            }(values),
            ...);
        },
        arguments);
      return static_cast<int>(sizeof...(A));
    }};
  auto before = std::function<bool()>{};
  if(wait != nullptr)
  {
    before = [wait] -> bool { return !wait->expired(); };
  }
  auto after = std::function<void(lua_State&)>{};
  if constexpr(!std::is_void_v<R>)
  {
    if(answers != nullptr)
    {
      after = [this, answers](lua_State& target) -> void
      {
        if(lua_isnoneornil(&target, 1))
        {
          return;
        }
        if(const auto answer = luabridge::get<R>(&target, 1))
        {
          answers->push_back(answer.value());
        }
        else
        {
          report_failure(
            target,
            std::format("A callback of {}", path_),
            std::format("it returned a value of type {}, not {}", luaL_typename(&target, 1), result_name_));
        }
      };
    }
  }
  deliver_signal(state, deliver_, path_, push_arguments, before ? &before : nullptr, after ? &after : nullptr);
}

///
///
template<typename R, typename Collector, typename... A>
auto signal_link<R, Collector, A...>::fold([[maybe_unused]] answers_t& answers) -> R
{
  if constexpr(!std::is_void_v<R>)
  {
    return static_cast<R>(std::invoke(Collector{}, answers));
  }
}

///
///
template<typename R, typename Collector, typename... A>
auto signal_link<R, Collector, A...>::post_latest(
  const std::shared_ptr<signal_link>& self, mailbox& box, arguments_t arguments) -> void
{
  {
    const auto lock = std::scoped_lock{self->latest_mutex_};
    const auto scheduled = self->latest_.has_value();
    self->latest_ = std::move(arguments);
    if(scheduled)
    {
      return;
    }
  }
  const auto posted = box.post(
    [self](lua_State& state) -> void
    {
      auto latest = arguments_t{};
      {
        const auto lock = std::scoped_lock{self->latest_mutex_};
        latest = std::move(*self->latest_);
        self->latest_.reset();
      }
      self->deliver(state, latest, nullptr, nullptr);
    });
  if(!posted)
  {
    const auto lock = std::scoped_lock{self->latest_mutex_};
    self->latest_.reset();
  }
}

///
///
template<typename Answer, typename Result, typename... A>
query_reply<Answer, Result, A...>::query_reply(
  Answer& answer, gui_dispatcher* const gui, arguments_t arguments, Result unanswered)
  : answer_{&answer}
  , gui_{gui}
  , arguments_{std::move(arguments)}
  , unanswered_{std::move(unanswered)}
{
}

///
///
template<typename Answer, typename Result, typename... A>
query_reply<Answer, Result, A...>::query_reply(query_reply&& other) noexcept
  : answer_{other.answer_}
  , gui_{other.gui_}
  , arguments_{std::move(other.arguments_)}
  , unanswered_{std::move(other.unanswered_)}
  , pending_{std::exchange(other.pending_, false)}
{
}

///
///
template<typename Answer, typename Result, typename... A>
query_reply<Answer, Result, A...>::~query_reply()
{
  if(!pending_)
  {
    return;
  }
  try
  {
    send(std::move(unanswered_));
  }
  catch(...)
  {
    log_failure("The answer to a dropped query");
  }
}

///
///
template<typename Answer, typename Result, typename... A>
auto query_reply<Answer, Result, A...>::arguments() const -> const arguments_t&
{
  return arguments_;
}

///
///
template<typename Answer, typename Result, typename... A>
auto query_reply<Answer, Result, A...>::send(Result result) -> void
{
  pending_ = false;
  auto emit = [answer = answer_, result = std::move(result), arguments = std::move(arguments_)] -> void
  { std::apply([answer, &result](const auto&... values) -> void { (*answer)(result, values...); }, arguments); };
  if(gui_ != nullptr)
  {
    gui_->post(std::move(emit));
  }
  else
  {
    emit();
  }
}

///
///
template<typename Collector, typename Answer, typename Result, typename... A>
query_link<Collector, Answer, Result, A...>::query_link(lua_State& state, bound_signal bound, Answer& answer)
  : state_{&state}
  , mailbox_{mailbox_of(state)}
  , answer_{&answer}
  , link_{state, std::move(bound), false, false, std::nullopt}
{
}

///
///
template<typename Collector, typename Answer, typename Result, typename... A>
auto query_link<Collector, Answer, Result, A...>::request(
  const std::shared_ptr<query_link>& self, const std::decay_t<A>&... arguments) -> void
{
  const auto box = self->mailbox_.lock();
  if(!box)
  {
    return;
  }
  auto* const gui = box->gui();
  auto no_answers = typename signal_link_t::answers_t{};
  auto reply = reply_t{
    *self->answer_,
    gui != nullptr && gui->is_gui_thread() ? gui : nullptr,
    typename reply_t::arguments_t{arguments...},
    signal_link_t::fold(no_answers)};
  if(box->is_core_thread())
  {
    self->answer(*self->state_, reply);
    return;
  }
  // A request the mailbox refuses is answered as the reply goes.
  std::ignore =
    box->post([self, reply = std::move(reply)](lua_State& state) mutable -> void { self->answer(state, reply); });
}

///
///
template<typename Collector, typename Answer, typename Result, typename... A>
auto query_link<Collector, Answer, Result, A...>::answer(lua_State& state, reply_t& reply) const -> void
{
  auto answers = typename signal_link_t::answers_t{};
  link_.deliver(state, reply.arguments(), nullptr, &answers);
  reply.send(signal_link_t::fold(answers));
}

} // namespace detail

///
///
template<typename Object>
module_builder<Object>::module_builder(
  lua_State& state, std::string path, Object* const object, const std::source_location loc)
  : state_{&state}
  , path_{std::move(path)}
  , object_{object}
  , loc_{loc}
  , last_{path_}
{
}

///
///
template<typename Object>
template<detail::bindable_c F>
  requires(!std::is_convertible_v<F, lua_CFunction>)
auto module_builder<Object>::function(const std::string_view name, F&& function) -> module_builder&
{
  using function_t = detail::signature<std::remove_cvref_t<F>>::function_t;
  auto element = descriptor{.path = path_of(name), .kind = element_kind::function};
  detail::describe_function(element, detail::registry_of(*state_), std::type_identity<function_t>{});
  add(std::move(element));
  with_module(
    [this, name, &function](lua_State& state, const int module) -> void
    {
      luabridge::LuaRef::newFunction(&state, wrap(std::forward<F>(function))).push(&state);
      detail::add_member(state, module, name);
    });
  return *this;
}

///
///
template<typename Object>
auto module_builder<Object>::function(const std::string_view name, const lua_CFunction function) -> module_builder&
{
  add(descriptor{.path = path_of(name), .kind = element_kind::function});
  with_module(
    [name, function](lua_State& state, const int module) -> void
    {
      detail::push_guarded(state, function);
      detail::add_member(state, module, name);
    });
  return *this;
}

///
///
template<typename Object>
template<
  detail::bindable_c Trigger,
  typename... A,
  typename Collector,
  sigslot::thread_policy_c ThreadPolicy,
  typename Handler>
auto module_builder<Object>::async_function(
  const std::string_view name,
  Trigger&& trigger,
  sigslot::sig<void(A...), Collector, ThreadPolicy>& completion,
  Handler&& handler) -> module_builder&
{
  using function_t = detail::signature<std::remove_cvref_t<Trigger>>::function_t;
  using handler_t = std::decay_t<Handler>;
  static_assert(
    std::is_void_v<typename detail::signature<std::remove_cvref_t<Trigger>>::result_t>,
    "arude::script: an async function's trigger returns nothing; the handler gives the result");
  static_assert(
    std::invocable<const handler_t&, const std::decay_t<A>&...>,
    "arude::script: an async function's handler takes the completion signal's arguments");
  using outcome_t = std::invoke_result_t<const handler_t&, const std::decay_t<A>&...>;
  static_assert(
    std::same_as<outcome_t, bool> || detail::is_specialization<outcome_t, std::optional>,
    "arude::script: an async function's handler returns bool, or a std::optional of the result");

  auto element = descriptor{.path = path_of(name), .kind = element_kind::function};
  detail::describe_function(element, detail::registry_of(*state_), std::type_identity<function_t>{});
  element.results = {"arude.operation"};
  add(std::move(element));
  with_module(
    [this, name, &trigger, &completion, &handler](lua_State& state, const int module) -> void
    {
      luabridge::LuaRef::newFunction(
        &state,
        detail::make_async_wrapper(
          bind_object(std::forward<Trigger>(trigger)),
          completion,
          handler_t{std::forward<Handler>(handler)},
          std::type_identity<function_t>{}))
        .push(&state);
      detail::add_member(state, module, name);
    });
  return *this;
}

///
///
template<typename Object>
template<detail::bindable_c Getter>
auto module_builder<Object>::property(const std::string_view name, Getter&& getter) -> module_builder&
{
  using value_t = detail::signature<std::remove_cvref_t<Getter>>::result_t;
  add(
    descriptor{
      .path = path_of(name),
      .kind = element_kind::property,
      .type = detail::lua_type_name<value_t>(detail::registry_of(*state_)),
    });
  with_module(
    [this, name, &getter](lua_State& state, const int module) -> void
    {
      luabridge::LuaRef::newFunction(&state, wrap(std::forward<Getter>(getter))).push(&state);
      detail::add_property(state, module, name, false);
    });
  return *this;
}

///
///
template<typename Object>
template<detail::bindable_c Getter, detail::bindable_c Setter>
auto module_builder<Object>::property(const std::string_view name, Getter&& getter, Setter&& setter) -> module_builder&
{
  using value_t = detail::signature<std::remove_cvref_t<Getter>>::result_t;
  add(
    descriptor{
      .path = path_of(name),
      .kind = element_kind::property,
      .type = detail::lua_type_name<value_t>(detail::registry_of(*state_)),
      .writable = true,
    });
  with_module(
    [this, name, &getter, &setter](lua_State& state, const int module) -> void
    {
      luabridge::LuaRef::newFunction(&state, wrap(std::forward<Getter>(getter))).push(&state);
      luabridge::LuaRef::newFunction(&state, wrap(std::forward<Setter>(setter))).push(&state);
      detail::add_property(state, module, name, true);
    });
  return *this;
}

///
///
template<typename Object>
template<typename T>
auto module_builder<Object>::value(const std::string_view name, const T& value) -> module_builder&
{
  add(
    descriptor{
      .path = path_of(name),
      .kind = element_kind::value,
      .type = detail::lua_type_name<T>(detail::registry_of(*state_)),
      .literal = detail::lua_literal(value),
    });
  with_module(
    [name, &value](lua_State& state, const int module) -> void
    {
      if(const auto pushed = luabridge::Stack<T>::push(&state, value); !pushed)
      {
        throw exception_t{pushed.message(), script_error::runtime};
      }
      detail::add_member(state, module, name);
    });
  return *this;
}

///
///
template<typename Object>
template<typename E>
  requires std::is_enum_v<E>
auto module_builder<Object>::enumeration(const std::string_view name) -> module_builder&
{
  auto& bindings = detail::registry_of(*state_);
  const auto path = path_of(name);
  add(descriptor{.path = path, .kind = element_kind::enumeration, .cpp_type = std::string{type_name<E>()}});
  bindings.bind_type(std::string{type_name<E>()}, path, loc_);
  for(const auto& [enumerator, enumerator_name] : enum_entries<E>())
  {
    bindings.add(
      descriptor{
        .path = std::format("{}.{}", path, enumerator_name),
        .kind = element_kind::value,
        .type = "integer",
        .literal = detail::lua_literal(enumerator),
      },
      loc_);
  }
  with_module(
    [name, &path](lua_State& state, const int module) -> void
    {
      detail::push_sealed_table(state, path);
      const auto table = lua_gettop(&state);
      for(const auto& [enumerator, enumerator_name] : enum_entries<E>())
      {
        lua_pushinteger(&state, static_cast<lua_Integer>(std::to_underlying(enumerator)));
        detail::add_member(state, table, enumerator_name, false);
      }
      detail::add_member(state, module, name);
    });
  return *this;
}

///
///
template<typename Object>
template<typename T>
auto module_builder<Object>::aggregate(const std::string_view name) -> module_builder&
{
  static_assert(converts_as_table<T>, "arude::script: an aggregate opts in with converts_as_table<T> first");
  static_assert(std::is_default_constructible_v<T>, "arude::script: an aggregate read back from Lua starts default");
  auto& bindings = detail::registry_of(*state_);
  const auto path = path_of(name);
  if(bindings.find(path) != nullptr)
  {
    throw exception_t{std::format("'{}' is bound already", path), script_error::invalid_path, loc_};
  }
  bindings.bind_type(std::string{type_name<T>()}, path, loc_);
  add(descriptor{.path = path, .kind = element_kind::aggregate, .cpp_type = std::string{type_name<T>()}});
  auto sample = T{};
  rfl::to_view(sample).apply(
    [&bindings, &path, this](const auto& field) -> void
    {
      using field_t = std::remove_pointer_t<typename std::remove_cvref_t<decltype(field)>::Type>;
      bindings.add(
        descriptor{
          .path = std::format("{}.{}", path, field.name()),
          .kind = element_kind::field,
          .type = detail::lua_type_name<field_t>(bindings),
          .writable = true,
        },
        loc_);
    });
  last_ = path;
  return *this;
}

///
///
template<typename Object>
template<typename T>
auto module_builder<Object>::type(const std::string_view name, std::invocable<type_builder<T>&> auto&& define)
  -> module_builder&
{
  static_assert(std::is_class_v<T>, "arude::script: only a class can be bound as a type");
  auto& bindings = detail::registry_of(*state_);
  const auto path = path_of(name);
  if(bindings.find(path) != nullptr)
  {
    throw exception_t{std::format("'{}' is bound already", path), script_error::invalid_path, loc_};
  }
  bindings.bind_type(std::string{type_name<T>()}, path, loc_);
  add(descriptor{.path = path, .kind = element_kind::type, .cpp_type = std::string{type_name<T>()}});
  detail::protect(
    *state_,
    [&path, &define](lua_State& state) -> void
    {
      detail::push_type_table(state);
      auto registration = luabridge::getNamespaceFromStack(&state).beginClass<T>(path.c_str());
      auto builder = type_builder<T>{state, registration, path};
      std::invoke(define, builder);
      registration.endClass();
    },
    loc_);
  last_ = path;
  return *this;
}

///
///
template<typename Object>
template<typename R, typename... A, typename Collector, sigslot::thread_policy_c ThreadPolicy, typename... Options>
auto module_builder<Object>::signal(
  const std::string_view name, sigslot::sig<R(A...), Collector, ThreadPolicy>& sig, const Options&... options)
  -> module_builder&
{
  static constexpr auto waits = !std::is_void_v<R> || (std::same_as<Options, wait_t> || ...);
  static constexpr auto coalesces = (std::same_as<Options, coalesce_t> || ...);
  static constexpr auto emittable = (std::same_as<Options, emittable_t> || ...);
  static constexpr auto timeouts = (static_cast<int>(std::same_as<Options, timeout>) + ... + 0) +
                                   (static_cast<int>(std::same_as<Options, no_timeout_t>) + ... + 0);
  static_assert(
    ((std::same_as<Options, wait_t> ||
      std::same_as<Options, coalesce_t> ||
      std::same_as<Options, emittable_t> ||
      std::same_as<Options, timeout> ||
      std::same_as<Options, no_timeout_t>) &&
     ...),
    "arude::script: a signal's options are wait, coalesce, emittable, timeout and no_timeout");
  static_assert(detail::check_signal_arguments<A...>());
  static_assert(!(coalesces && waits), "arude::script: coalesce is only for a void signal that does not wait");
  static_assert(timeouts <= 1, "arude::script: give at most one of timeout and no_timeout");
  static_assert(timeouts == 0 || waits, "arude::script: a timeout is only for a signal that waits");
  if constexpr(!std::is_void_v<R>)
  {
    static_assert(
      std::convertible_to<std::invoke_result_t<Collector&, std::vector<R>&>, R>,
      "arude::script: a bound signal's collector must fold its answers into an R, as all_of, any_of, and_all, "
      "or_all and sum do");
  }

  const auto limit = detail::signal_limit(options...);

  // Made only for an emittable signal, whose result must then cross into Lua.
  const auto push_emit = [&sig] -> std::function<void(lua_State&)>
  {
    if constexpr(emittable)
    {
      return detail::emitter_of(sig);
    }
    else
    {
      return {};
    }
  }();
  using link_t = detail::signal_link<R, Collector, A...>;
  auto link = std::make_shared<link_t>(*state_, add_signal<R, A...>(name, push_emit), waits, coalesces, limit);
  detail::keep_connection(
    *state_,
    sigslot::scoped_connection{sig.connect(
      [link = std::move(link)](const std::decay_t<A>&... arguments) -> R
      { return link_t::emit(link, arguments...); })});
  return *this;
}

///
///
template<typename Object>
template<typename Bundle>
auto module_builder<Object>::signals(Bundle& bundle) -> module_builder&
{
  rfl::to_view(bundle).apply(
    [this](const auto& field) -> void
    {
      using member_t = std::remove_cvref_t<decltype(*field.value())>;
      static_assert(detail::is_sig<member_t>, "arude::script: every member of a signal bundle must be a sigslot::sig");
      const auto name = std::string_view{field.name()};
      if(const auto* const bound = detail::registry_of(*state_).find(std::format("{}.sigs.{}", path_, name));
         bound == nullptr || bound->kind != element_kind::signal)
      {
        signal(name, *field.value());
      }
    });
  return *this;
}

///
///
template<typename Object>
template<
  typename Collector,
  typename... A,
  typename RequestCollector,
  sigslot::thread_policy_c RequestPolicy,
  typename Result,
  typename... B,
  typename AnswerCollector,
  sigslot::thread_policy_c AnswerPolicy>
auto module_builder<Object>::query(
  const std::string_view name,
  sigslot::sig<void(A...), RequestCollector, RequestPolicy>& request,
  sigslot::sig<void(Result, B...), AnswerCollector, AnswerPolicy>& answer) -> module_builder&
{
  using result_t = std::decay_t<Result>;
  static_assert(detail::check_signal_arguments<A...>());
  static_assert(
    std::same_as<std::tuple<std::decay_t<A>...>, std::tuple<std::decay_t<B>...>>,
    "arude::script: a query's answer signal takes the result, then the request's arguments");
  static_assert(
    std::convertible_to<std::invoke_result_t<Collector&, std::vector<result_t>&>, result_t>,
    "arude::script: a query's collector must fold its answers into the answer signal's result, as all_of, "
    "any_of, and_all, or_all and sum do");

  using answer_t = sigslot::sig<void(Result, B...), AnswerCollector, AnswerPolicy>;
  using link_t = detail::query_link<Collector, answer_t, result_t, A...>;
  auto link = std::make_shared<link_t>(*state_, add_signal<result_t, A...>(name, {}), answer);
  detail::keep_connection(
    *state_,
    sigslot::scoped_connection{request.connect(
      [link = std::move(link)](const std::decay_t<A>&... arguments) -> void { link_t::request(link, arguments...); })});
  return *this;
}

///
///
template<typename Object>
auto module_builder<Object>::doc(const std::string_view text) -> module_builder&
{
  last().doc = text;
  return *this;
}

///
///
template<typename Object>
auto module_builder<Object>::params(std::convertible_to<std::string_view> auto... names) -> module_builder&
{
  detail::apply_params(last(), {std::string_view{names}...});
  return *this;
}

///
///
template<typename Object>
auto module_builder<Object>::returns(std::convertible_to<std::string_view> auto... types) -> module_builder&
{
  last().results = {std::string{std::string_view{types}}...};
  return *this;
}

///
///
template<typename Object>
auto module_builder<Object>::deprecated(const int removed_at, const std::string_view replacement) -> module_builder&
{
  auto& element = last();
  element.deprecated = deprecation{.removed_at = removed_at, .replacement = std::string{replacement}};
  if(element.kind == element_kind::function || element.kind == element_kind::property)
  {
    const auto name = std::string_view{element.path}.substr(path_.size() + 1);
    with_module(
      [name, &element](lua_State& state, const int module) -> void
      { detail::deprecate_member(state, module, name, element.path); });
  }
  else if(element.kind == element_kind::signal)
  {
    detail::deprecate_signal(*state_, path_, std::string_view{element.path}.substr(path_.size() + 6), loc_);
  }
  return *this;
}

///
///
template<typename Object>
auto module_builder<Object>::path_param(const int index, const access mode) -> module_builder&
{
  auto& element = last();
  if(element.kind != element_kind::function)
  {
    throw exception_t{
      std::format("{} is not a function, so it has no path to check", element.path), script_error::invalid_path, loc_};
  }
  const auto name = std::string_view{element.path}.substr(path_.size() + 1);
  with_module(
    [name, index, mode](lua_State& state, const int module) -> void
    { detail::check_path_argument(state, module, name, index, mode); });
  return *this;
}

///
///
template<typename Object>
auto module_builder<Object>::add(descriptor element) -> descriptor&
{
  auto& added = detail::registry_of(*state_).add(std::move(element), loc_);
  last_ = added.path;
  return added;
}

///
///
template<typename Object>
auto module_builder<Object>::with_module(auto&& body) -> void
{
  detail::protect(
    *state_,
    [this, &body](lua_State& state) -> void
    {
      detail::push_module(state, path_);
      body(state, lua_gettop(&state));
    },
    loc_);
}

///
///
template<typename Object>
template<typename F>
auto module_builder<Object>::bind_object(F&& function)
{
  using plain_t = std::remove_cvref_t<F>;
  if constexpr(std::is_member_function_pointer_v<plain_t>)
  {
    static_assert(!std::is_void_v<Object>, "arude::script: a member function needs module(core, path, object)");
    return [object = object_, function](auto&&... arguments) -> decltype(auto)
    { return std::invoke(function, *object, std::forward<decltype(arguments)>(arguments)...); };
  }
  else
  {
    return std::forward<F>(function);
  }
}

///
///
template<typename Object>
template<typename F>
auto module_builder<Object>::wrap(F&& function)
{
  using signature_t = detail::signature<std::remove_cvref_t<F>>;
  return detail::make_wrapper(
    bind_object(std::forward<F>(function)), std::type_identity<typename signature_t::function_t>{});
}

///
///
template<typename Object>
template<typename R, typename... A>
auto module_builder<Object>::add_signal(const std::string_view name, const std::function<void(lua_State&)>& push_emit)
  -> detail::bound_signal
{
  const auto sigs_path = std::format("{}.sigs", path_);
  detail::protect(*state_, [&sigs_path](lua_State& state) -> void { detail::push_module(state, sigs_path); }, loc_);
  auto& bindings = detail::registry_of(*state_);
  if(auto* const sigs = bindings.find(sigs_path); sigs != nullptr && sigs->doc.empty())
  {
    sigs->doc = std::format("The signals of {}.", path_);
  }

  auto element = descriptor{.path = std::format("{}.{}", sigs_path, name), .kind = element_kind::signal};
  detail::describe_function(element, bindings, std::type_identity<R(A...)>{});
  auto bound = detail::bound_signal{.path = add(std::move(element)).path};
  bound.deliver = detail::create_bound_signal(*state_, path_, name, push_emit, loc_);
  if constexpr(!std::is_void_v<R>)
  {
    bound.result_name = detail::lua_type_name<R>(bindings);
  }
  return bound;
}

///
///
template<typename Object>
auto module_builder<Object>::path_of(const std::string_view name) const -> std::string
{
  return std::format("{}.{}", path_, name);
}

///
///
template<typename Object>
auto module_builder<Object>::last() -> descriptor&
{
  return *detail::registry_of(*state_).find(last_);
}

///
///
inline auto module(context& core, const std::string_view path, const std::source_location loc) -> module_builder<>
{
  return detail::open_module<void>(core.state(), path, nullptr, loc);
}

///
///
template<typename Object>
auto module(context& core, const std::string_view path, Object& object, const std::source_location loc)
  -> module_builder<Object>
{
  return detail::open_module(core.state(), path, &object, loc);
}

namespace detail
{

///
///
template<typename Object>
auto open_module(lua_State& state, const std::string_view path, Object* const object, const std::source_location loc)
  -> module_builder<Object>
{
  protect(state, [path](lua_State& protected_state) -> void { push_module(protected_state, path); }, loc);
  return module_builder<Object>{state, std::string{path}, object, loc};
}

} // namespace detail

} // namespace arude::script
