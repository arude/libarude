///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/sigslot/detail/node_ptr.hpp"
#include "arude/sigslot/detail/slot_list.hpp"
#include "arude/sigslot/detail/slot_node_base.hpp"
#include "arude/sigslot/thread_policy.hpp"

#include <cstddef>
#include <iterator>
#include <tuple>
#include <utility>

namespace arude::sigslot::detail
{

///
/// Declared for the specialisation below, which is the only definition.
///
/// \tparam Policy The signal's thread policy.
/// \tparam Signature The signal's signature, R(Args...).
///
template<thread_policy_c Policy, typename Signature>
class result_range;

///
/// The results of one emission, as a collector sees them: a single-pass input
/// range whose every step calls the next slot.
///
/// Nothing is called until the collector asks, and asking means comparing an
/// iterator with the end or dereferencing it: that is when the next slot that
/// is connected and unblocked runs. Incrementing only moves past the current
/// slot, so a collector that stops early leaves the remaining slots uncalled,
/// including one built from standard views such as std::views::take, which
/// increment before they check their count. A skipped slot yields nothing, so
/// the range holds one element per slot that ran.
///
/// The range owns a reference to the slot list as it was when the emission
/// began, so connecting or disconnecting during the emission, or destroying the
/// signal from a slot, changes nothing the range walks. A slot disconnected or
/// blocked by then is still skipped, because each call checks its slot first.
///
/// The arguments are references to the emission's own, passed to each slot as
/// lvalues, so a slot taking its parameter by value gets a copy and the next
/// slot sees the same value.
///
/// \tparam Policy The signal's thread policy.
/// \tparam R The return type of the signature.
/// \tparam Args The parameter types of the signature.
///
template<thread_policy_c Policy, typename R, typename... Args>
class result_range<Policy, R(Args...)> final
{
public: // Typedefs
  ///
  /// What each element is: R, or void_result for a void signal.
  ///
  using value_t = slot_node_base<Policy, R(Args...)>::value_t;

  ///
  /// The iterator, which calls the next slot when it is compared or
  /// dereferenced.
  ///
  class iterator final
  {
  public: // Typedefs
    ///
    /// For std::input_iterator.
    ///
    // NOLINTNEXTLINE(readability-identifier-naming): the name std::input_iterator looks for.
    using value_type = value_t;

    ///
    /// For std::input_iterator.
    ///
    // NOLINTNEXTLINE(readability-identifier-naming): the name std::input_iterator looks for.
    using difference_type = std::ptrdiff_t;

    ///
    /// For std::input_iterator: single pass only.
    ///
    // NOLINTNEXTLINE(readability-identifier-naming): the name std::input_iterator looks for.
    using iterator_concept = std::input_iterator_tag;

  public: // Structors
    ///
    /// Default ctor, for an iterator that refers to no range.
    ///
    iterator() = default;

    ///
    /// Ctor referring to a range.
    /// \param range The range.
    ///
    explicit iterator(result_range& range) noexcept;

  public: // Operators
    ///
    /// Calls the next slot that runs, if that has not happened yet.
    /// \return What it yielded. Valid until the next increment.
    /// \throws Whatever that slot throws.
    ///
    auto operator*() const -> value_t&;

    ///
    /// Moves past the current slot. Calls nothing, unless the current slot was
    /// never asked for, in which case it is called to be moved past.
    /// \return This iterator.
    /// \throws Whatever that slot throws.
    ///
    auto operator++() -> iterator&;

    ///
    /// \see operator++()
    /// \throws Whatever that slot throws.
    ///
    auto operator++(int) -> void;

    ///
    /// Calls the next slot that runs, if that has not happened yet.
    /// \return Whether no slot was left to run; true for a default-constructed
    ///         iterator.
    /// \throws Whatever that slot throws.
    ///
    auto operator==([[maybe_unused]] std::default_sentinel_t sentinel) const -> bool;

  private: // Variables
    result_range* range_ = nullptr;
  };

public: // Structors
  ///
  /// Ctor for one emission.
  /// \param list The slot list as the emission found it, or null for none.
  /// \param args The emission's arguments, which must outlive the range.
  ///
  explicit result_range(node_ptr<slot_list<Policy, R(Args...)>> list, Args&... args) noexcept;

  ///
  /// Not copyable: the range is single pass.
  ///
  result_range(const result_range&) = delete;

  ///
  /// Not movable: iterators refer to it.
  ///
  result_range(result_range&&) = delete;

  ///
  /// Default dtor.
  ///
  ~result_range() = default;

public: // Operators
  ///
  /// Not copyable.
  ///
  auto operator=(const result_range&) -> result_range& = delete;

  ///
  /// Not movable.
  ///
  auto operator=(result_range&&) -> result_range& = delete;

public: // Methods
  ///
  /// Call it once: the range is single pass. Calls nothing.
  /// \return An iterator to the first slot that runs.
  ///
  [[nodiscard]] auto begin() -> iterator;

  ///
  /// \return The sentinel.
  ///
  [[nodiscard]] auto end() const -> std::default_sentinel_t { return {}; }

private: // Methods
  ///
  /// Calls the next slot that runs, if the current position has not been
  /// called yet.
  ///
  auto resolve() -> void;

  ///
  /// Calls slots from the current position until one runs or none are left.
  ///
  auto advance() -> void;

private: // Variables
  node_ptr<slot_list<Policy, R(Args...)>> list_;
  std::tuple<Args&...> args_;
  std::size_t next_ = 0;
  bool pending_ = false;
  typename slot_node_base<Policy, R(Args...)>::result_t current_;
};

///
///
template<thread_policy_c Policy, typename R, typename... Args>
result_range<Policy, R(Args...)>::iterator::iterator(result_range& range) noexcept
  : range_{&range}
{
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto result_range<Policy, R(Args...)>::iterator::operator*() const -> value_t&
{
  // Dereferencing an iterator equal to the sentinel is a precondition
  // violation, as for any iterator.
  range_->resolve();
  return *range_->current_; // NOLINT(bugprone-unchecked-optional-access): see above.
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto result_range<Policy, R(Args...)>::iterator::operator++() -> iterator&
{
  range_->resolve();
  range_->pending_ = true;
  return *this;
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto result_range<Policy, R(Args...)>::iterator::operator++(int) -> void
{
  ++*this;
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto result_range<Policy, R(Args...)>::iterator::operator==(
  [[maybe_unused]] const std::default_sentinel_t sentinel) const -> bool
{
  if(range_ == nullptr)
  {
    return true;
  }
  range_->resolve();
  return !range_->current_.has_value();
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
result_range<Policy, R(Args...)>::result_range(node_ptr<slot_list<Policy, R(Args...)>> list, Args&... args) noexcept
  : list_{std::move(list)}
  , args_{args...}
{
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto result_range<Policy, R(Args...)>::begin() -> iterator
{
  pending_ = true;
  return iterator{*this};
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto result_range<Policy, R(Args...)>::resolve() -> void
{
  if(pending_)
  {
    pending_ = false;
    advance();
  }
}

///
///
template<thread_policy_c Policy, typename R, typename... Args>
auto result_range<Policy, R(Args...)>::advance() -> void
{
  current_.reset();
  if(!list_)
  {
    return;
  }

  const auto& entries = list_->entries();
  while(next_ < entries.size())
  {
    auto* const node = entries[next_].node.get();
    ++next_;
    const auto called =
      std::apply([this, node](Args&... args) -> bool { return node->call(current_, args...); }, args_);
    if(called)
    {
      return;
    }
  }
}

} // namespace arude::sigslot::detail
