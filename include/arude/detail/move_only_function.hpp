///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::detail::move_only_function_t, std::move_only_function where the
/// standard library has it, and arude::detail::unique_function, which stands
/// in for it where it does not: libc++, and so AppleClang, has no
/// std::move_only_function yet.
///
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>
#include <version>

namespace arude::detail
{

///
/// A move-only callable of a given signature, for a standard library without
/// std::move_only_function. It holds what std::function cannot: a callable
/// that cannot be copied, such as a lambda owning a std::unique_ptr. Only
/// what libarude uses is provided: a non-const call operator, as
/// std::move_only_function<R(A...)> has, and no small-buffer optimisation.
///
/// \tparam Signature The signature, R(A...).
///
template<typename Signature>
class unique_function;

///
/// Whether a type is a unique_function of any signature. The converting
/// constructor excludes these by this trait rather than by naming its own
/// class: clang 21 then fails to match the out-of-line definition to the
/// declaration.
/// \tparam T The type.
///
template<typename T>
inline constexpr bool is_unique_function_v = false;

///
/// A unique_function is one.
/// \tparam Signature Its signature.
///
template<typename Signature>
inline constexpr bool is_unique_function_v<unique_function<Signature>> = true;

///
/// \copydoc unique_function
///
/// \tparam R What a call returns.
/// \tparam A The parameters of a call.
///
template<typename R, typename... A>
class unique_function<R(A...)> final
{
public: // Structors / Operators
  ///
  /// Default Ctor: holds nothing.
  ///
  unique_function() = default;

  ///
  /// Ctor: holds nothing.
  ///
  // NOLINTNEXTLINE(misc-explicit-constructor): converts as std::move_only_function does.
  unique_function(std::nullptr_t) noexcept {}

  ///
  /// Ctor: holds a callable, or nothing for a null function pointer. Another
  /// unique_function is moved, never wrapped.
  /// \tparam F The callable's type.
  /// \param function The callable, moved or copied in.
  ///
  template<typename F>
    requires(!is_unique_function_v<std::remove_cvref_t<F>> && std::is_invocable_r_v<R, std::decay_t<F>&, A...>)
  unique_function(F&& function); // NOLINT(misc-explicit-constructor): converts as std::move_only_function does.

  ///
  /// Move Ctor; the source holds nothing afterwards.
  ///
  unique_function(unique_function&&) noexcept = default;

  ///
  /// Move Assignment; the source holds nothing afterwards.
  /// \return This.
  ///
  auto operator=(unique_function&&) noexcept -> unique_function& = default;

  ///
  /// Assignment: drops what is held.
  /// \return This.
  ///
  auto operator=(std::nullptr_t) noexcept -> unique_function&;

  ///
  /// Not copyable.
  ///
  unique_function(const unique_function&) = delete;

  ///
  /// Not copyable.
  /// \return This.
  ///
  auto operator=(const unique_function&) -> unique_function& = delete;

  ///
  /// Dtor.
  ///
  ~unique_function() = default;

  ///
  /// Calls what is held. Calling an empty one is undefined, as it is for
  /// std::move_only_function.
  /// \param arguments The arguments.
  /// \return What the callable returns.
  ///
  auto operator()(A... arguments) -> R;

  ///
  /// \return Whether a callable is held.
  ///
  explicit operator bool() const noexcept;

private: // Typedefs
  ///
  /// The type-erased callable.
  ///
  class callable_base
  {
  public: // Structors / Operators
    ///
    /// Default Ctor.
    ///
    callable_base() = default;

    ///
    /// Dtor; the callable is deleted through this base.
    ///
    virtual ~callable_base() = default;

    callable_base(const callable_base&) = delete;
    callable_base(callable_base&&) = delete;
    auto operator=(const callable_base&) -> callable_base& = delete;
    auto operator=(callable_base&&) -> callable_base& = delete;

  public: // Methods
    ///
    /// Calls the callable.
    /// \param arguments The arguments.
    /// \return What it returns.
    ///
    virtual auto call(A&&... arguments) -> R = 0;
  };

  ///
  /// One callable type behind callable_base.
  /// \tparam F The callable's type.
  ///
  template<typename F>
  class callable final : public callable_base
  {
  public: // Structors / Operators
    ///
    /// Ctor.
    /// \param function The callable, moved in.
    ///
    explicit callable(F function);

  public: // Methods
    ///
    /// \copydoc callable_base::call
    ///
    auto call(A&&... arguments) -> R override;

  private: // Variables
    F function_;
  };

private: // Variables
  std::unique_ptr<callable_base> callable_;
};

///
/// A move-only callable: std::move_only_function where the standard library
/// has it, and unique_function where it does not.
/// \tparam Signature The signature, R(A...).
///
#if (defined __cpp_lib_move_only_function)
template<typename Signature>
using move_only_function_t = std::move_only_function<Signature>;
#else
template<typename Signature>
using move_only_function_t = unique_function<Signature>;
#endif // #if (defined __cpp_lib_move_only_function)

///
///
template<typename R, typename... A>
template<typename F>
  requires(!is_unique_function_v<std::remove_cvref_t<F>> && std::is_invocable_r_v<R, std::decay_t<F>&, A...>)
unique_function<R(A...)>::unique_function(F&& function)
{
  // A null function pointer makes an empty one, as std::move_only_function
  // does, rather than one that crashes when called.
  if constexpr(std::is_pointer_v<std::decay_t<F>> || std::is_member_pointer_v<std::decay_t<F>>)
  {
    if(function == nullptr)
    {
      return;
    }
  }
  callable_ = std::make_unique<callable<std::decay_t<F>>>(std::forward<F>(function));
}

///
///
template<typename R, typename... A>
auto unique_function<R(A...)>::operator=(std::nullptr_t) noexcept -> unique_function&
{
  callable_.reset();
  return *this;
}

///
///
template<typename R, typename... A>
auto unique_function<R(A...)>::operator()(A... arguments) -> R
{
  return callable_->call(std::forward<A>(arguments)...);
}

///
///
template<typename R, typename... A>
unique_function<R(A...)>::operator bool() const noexcept
{
  return callable_ != nullptr;
}

///
///
template<typename R, typename... A>
template<typename F>
unique_function<R(A...)>::callable<F>::callable(F function)
  : function_(std::move(function))
{
}

///
///
template<typename R, typename... A>
template<typename F>
auto unique_function<R(A...)>::callable<F>::call(A&&... arguments) -> R
{
  return std::invoke_r<R>(function_, std::forward<A>(arguments)...);
}

} // namespace arude::detail
