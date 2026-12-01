///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The collectors: what an emission does with what its slots return.
///
/// A collector is a default-constructible callable taking the emission's
/// results as a single-pass input range. Each step through the range calls the
/// next slot, so the collector decides how many slots run: one that stops early
/// leaves the rest uncalled. Whatever it returns is what emitting the signal
/// returns. A fresh collector is constructed for every emission.
///
/// The elements are the slots' return values, or void_result for a void signal.
/// The collectors below that need values refuse a void signal, so a signal
/// combining the two fails to compile where it is declared.
///
/// A collector of one's own is written the same way:
///
/// \code{.cpp}
/// struct count final
/// {
///   auto operator()(std::ranges::input_range auto& results) const -> std::size_t
///   {
///     return static_cast<std::size_t>(std::ranges::distance(results));
///   }
/// };
/// \endcode
///
#pragma once

#include "arude/sigslot/void_result.hpp"

#include <algorithm>
#include <concepts>
#include <optional>
#include <ranges>
#include <type_traits>
#include <utility>
#include <vector>

namespace arude::sigslot
{

///
/// Whether C can collect the results in Range.
///
/// \tparam C The collector.
/// \tparam Range The results of one emission.
///
template<typename C, typename Range>
concept collector_c = std::default_initializable<C> && std::ranges::input_range<Range> && std::invocable<C&, Range&>;

///
/// Calls every slot and ignores what they return. Valid for any signal; the
/// default for a void one.
///
struct discard final
{
  ///
  /// \param results The emission's results, run to the end.
  /// \throws Whatever a slot throws.
  ///
  auto operator()(std::ranges::input_range auto& results) const -> void;
};

///
/// Calls every slot and returns what they returned, in call order. The default
/// for a non-void signal. Refuses a void signal.
///
/// The vector is empty when no slot ran. It is allocated as soon as one did,
/// so a signal emitted often whose results are not wanted is better off with
/// discard.
///
struct to_vector final
{
  ///
  /// \tparam Range The emission's results.
  /// \param results The emission's results, run to the end.
  /// \return One element per slot that ran, in call order.
  /// \throws Whatever a slot throws, and std::bad_alloc.
  ///
  template<std::ranges::input_range Range>
    requires(!std::same_as<std::ranges::range_value_t<Range>, void_result>)
  auto operator()(Range& results) const -> std::vector<std::ranges::range_value_t<Range>>;
};

///
/// Calls every slot and returns what the last one returned, or nothing if no
/// slot ran. Refuses a void signal.
///
struct last final
{
  ///
  /// \tparam Range The emission's results.
  /// \param results The emission's results, run to the end.
  /// \return What the last slot that ran returned, or std::nullopt.
  /// \throws Whatever a slot throws.
  ///
  template<std::ranges::input_range Range>
    requires(!std::same_as<std::ranges::range_value_t<Range>, void_result>)
  auto operator()(Range& results) const -> std::optional<std::ranges::range_value_t<Range>>;
};

///
/// Whether every slot returns true, stopping at the first that does not: the
/// slots after it are not called. True if no slot ran, as with std::all_of.
/// Refuses a void signal. and_all is the same without stopping early.
///
/// A result is tested as static_cast<bool> would, here and in any_of, and_all
/// and or_all, so a type with an explicit operator bool will do.
///
struct all_of final
{
  ///
  /// \tparam Range The emission's results.
  /// \param results The emission's results, run until one is false.
  /// \return Whether every slot that ran returned true.
  /// \throws Whatever a slot throws.
  ///
  template<std::ranges::input_range Range>
    requires std::constructible_from<bool, std::ranges::range_reference_t<Range>>
  auto operator()(Range& results) const -> bool;
};

///
/// Whether any slot returns true, stopping at the first that does: the slots
/// after it are not called. False if no slot ran, as with std::any_of.
/// Refuses a void signal. or_all is the same without stopping early.
///
struct any_of final
{
  ///
  /// \tparam Range The emission's results.
  /// \param results The emission's results, run until one is true.
  /// \return Whether any slot that ran returned true.
  /// \throws Whatever a slot throws.
  ///
  template<std::ranges::input_range Range>
    requires std::constructible_from<bool, std::ranges::range_reference_t<Range>>
  auto operator()(Range& results) const -> bool;
};

///
/// Whether every slot returns true, calling every slot whatever the earlier
/// ones returned. True if no slot ran. Refuses a void signal.
///
struct and_all final
{
  ///
  /// \tparam Range The emission's results.
  /// \param results The emission's results, run to the end.
  /// \return Whether every slot that ran returned true.
  /// \throws Whatever a slot throws.
  ///
  template<std::ranges::input_range Range>
    requires std::constructible_from<bool, std::ranges::range_reference_t<Range>>
  auto operator()(Range& results) const -> bool;
};

///
/// Whether any slot returns true, calling every slot whatever the earlier ones
/// returned. False if no slot ran. Refuses a void signal.
///
struct or_all final
{
  ///
  /// \tparam Range The emission's results.
  /// \param results The emission's results, run to the end.
  /// \return Whether any slot that ran returned true.
  /// \throws Whatever a slot throws.
  ///
  template<std::ranges::input_range Range>
    requires std::constructible_from<bool, std::ranges::range_reference_t<Range>>
  auto operator()(Range& results) const -> bool;
};

///
/// Calls every slot and adds up what they returned, starting from a value
/// initialised one, which is also the result if no slot ran. Overflow is the
/// type's own business. Refuses a void signal.
///
struct sum final
{
  ///
  /// \tparam Range The emission's results.
  /// \param results The emission's results, run to the end.
  /// \return The sum.
  /// \throws Whatever a slot or the addition throws.
  ///
  template<std::ranges::input_range Range>
    requires std::default_initializable<std::ranges::range_value_t<Range>> &&
             requires(std::ranges::range_value_t<Range>& total, std::ranges::range_reference_t<Range> value) {
               total += value;
             }
  auto operator()(Range& results) const -> std::ranges::range_value_t<Range>;
};

namespace detail
{

///
/// The collector a signal gets when none is named: discard for a void signal,
/// to_vector otherwise.
///
struct default_collector final
{
  ///
  /// \tparam Range The emission's results.
  /// \param results The emission's results, run to the end.
  /// \return Nothing for a void signal; otherwise one element per slot that
  ///         ran, in call order.
  /// \throws Whatever a slot throws, and std::bad_alloc.
  ///
  template<std::ranges::input_range Range>
  auto operator()(Range& results) const -> std::conditional_t<
    std::same_as<std::ranges::range_value_t<Range>, void_result>,
    void,
    std::vector<std::ranges::range_value_t<Range>>>;
};

} // namespace detail

///
/// The collector a signal gets when none is named: a void signal calls every
/// slot and returns nothing, and any other returns a std::vector of what every
/// slot returned, as to_vector does.
///
using default_collector_policy_t = detail::default_collector;

///
///
auto discard::operator()(std::ranges::input_range auto& results) const -> void
{
  std::ranges::for_each(results, [](const auto&) -> void {});
}

///
///
template<std::ranges::input_range Range>
  requires(!std::same_as<std::ranges::range_value_t<Range>, void_result>)
auto to_vector::operator()(Range& results) const -> std::vector<std::ranges::range_value_t<Range>>
{
  auto collected = std::vector<std::ranges::range_value_t<Range>>{};
  for(auto& result : results)
  {
    collected.push_back(std::move(result));
  }
  return collected;
}

///
///
template<std::ranges::input_range Range>
  requires(!std::same_as<std::ranges::range_value_t<Range>, void_result>)
auto last::operator()(Range& results) const -> std::optional<std::ranges::range_value_t<Range>>
{
  auto latest = std::optional<std::ranges::range_value_t<Range>>{};
  for(auto& result : results)
  {
    latest.emplace(std::move(result));
  }
  return latest;
}

///
///
template<std::ranges::input_range Range>
  requires std::constructible_from<bool, std::ranges::range_reference_t<Range>>
auto all_of::operator()(Range& results) const -> bool
{
  return std::ranges::all_of(results, [](auto&& result) -> bool { return static_cast<bool>(result); });
}

///
///
template<std::ranges::input_range Range>
  requires std::constructible_from<bool, std::ranges::range_reference_t<Range>>
auto any_of::operator()(Range& results) const -> bool
{
  return std::ranges::any_of(results, [](auto&& result) -> bool { return static_cast<bool>(result); });
}

///
///
template<std::ranges::input_range Range>
  requires std::constructible_from<bool, std::ranges::range_reference_t<Range>>
auto and_all::operator()(Range& results) const -> bool
{
  auto all = true;
  for(auto&& result : results)
  {
    all = static_cast<bool>(result) && all;
  }
  return all;
}

///
///
template<std::ranges::input_range Range>
  requires std::constructible_from<bool, std::ranges::range_reference_t<Range>>
auto or_all::operator()(Range& results) const -> bool
{
  auto any = false;
  for(auto&& result : results)
  {
    any = static_cast<bool>(result) || any;
  }
  return any;
}

///
///
template<std::ranges::input_range Range>
  requires std::default_initializable<std::ranges::range_value_t<Range>> &&
           requires(std::ranges::range_value_t<Range>& total, std::ranges::range_reference_t<Range> value) {
             total += value;
           }
auto sum::operator()(Range& results) const -> std::ranges::range_value_t<Range>
{
  auto total = std::ranges::range_value_t<Range>{};
  for(auto&& result : results)
  {
    total += result;
  }
  return total;
}

///
///
template<std::ranges::input_range Range>
auto detail::default_collector::operator()(Range& results) const -> std::conditional_t<
  std::same_as<std::ranges::range_value_t<Range>, void_result>,
  void,
  std::vector<std::ranges::range_value_t<Range>>>
{
  if constexpr(std::same_as<std::ranges::range_value_t<Range>, void_result>)
  {
    discard{}(results);
  }
  else
  {
    return to_vector{}(results);
  }
}

} // namespace arude::sigslot
