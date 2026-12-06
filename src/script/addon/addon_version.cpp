///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/script/addon/addon_version.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace arude::script
{

namespace
{

///
/// The comparisons as a manifest writes them, the longer spellings first so
/// that "<=" is not read as "<".
///
inline constexpr auto comparison_spellings = std::array{
  std::pair{std::string_view{">="}, version_comparison::greater_equal},
  std::pair{std::string_view{"<="},    version_comparison::less_equal},
  std::pair{std::string_view{"=="},         version_comparison::equal},
  std::pair{ std::string_view{">"},       version_comparison::greater},
  std::pair{ std::string_view{"<"},          version_comparison::less},
  std::pair{ std::string_view{"="},         version_comparison::equal},
};

///
/// \param text Text.
/// \return It without the blanks around it.
///
auto trimmed(std::string_view text) -> std::string_view
{
  const auto first = text.find_first_not_of(" \t");
  if(first == std::string_view::npos)
  {
    return {};
  }
  text.remove_prefix(first);
  text.remove_suffix(text.size() - text.find_last_not_of(" \t") - 1);
  return text;
}

///
/// \param text Digits.
/// \return Their value, or nothing if the text is not only digits or the
///         number does not fit.
///
auto parse_number(const std::string_view text) -> std::optional<std::uint32_t>
{
  if(text.empty() || !std::ranges::all_of(text, [](const char c) -> bool { return c >= '0' && c <= '9'; }))
  {
    return std::nullopt;
  }
  auto value = std::uint32_t{0};
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if(error != std::errc{} || end != text.data() + text.size())
  {
    return std::nullopt;
  }
  return value;
}

///
/// \param text A constraint, such as ">=1.0".
/// \return It, or nothing if the text is not one.
///
auto parse_constraint(const std::string_view text) -> std::optional<version_constraint>
{
  for(const auto& [spelling, comparison] : comparison_spellings)
  {
    if(text.starts_with(spelling))
    {
      const auto version = parse_addon_version(trimmed(text.substr(spelling.size())));
      if(!version)
      {
        return std::nullopt;
      }
      return version_constraint{.comparison = comparison, .version = *version};
    }
  }
  return std::nullopt;
}

///
/// \param comparison A comparison.
/// \return How a manifest writes it.
///
auto spelling_of(const version_comparison comparison) -> std::string_view
{
  // A loop rather than a find: std::array's iterator is a pointer in some
  // standard libraries and not in others, and naming it either way breaks
  // one build or the analysis of another.
  for(const auto& [spelling, each] : comparison_spellings)
  {
    if(each == comparison)
    {
      return spelling;
    }
  }
  return {};
}

} // namespace

///
///
auto parse_addon_version(const std::string_view text) -> std::optional<addon_version>
{
  static constexpr auto most_parts = std::size_t{3};
  auto parts = std::array<std::uint32_t, most_parts>{};
  auto count = std::size_t{0};
  for(const auto part : std::views::split(text, '.'))
  {
    if(count == most_parts)
    {
      return std::nullopt;
    }
    const auto number = parse_number(std::string_view{part});
    if(!number)
    {
      return std::nullopt;
    }
    parts.at(count) = *number;
    ++count;
  }
  // Splitting empty text gives no parts at all.
  if(count == 0)
  {
    return std::nullopt;
  }
  return addon_version{.major = parts[0], .minor = parts[1], .patch = parts[2]};
}

///
///
auto to_string(const addon_version& version) -> std::string
{
  return std::format("{}.{}.{}", version.major, version.minor, version.patch);
}

///
///
auto version_constraint::accepts(const addon_version& candidate) const -> bool
{
  switch(comparison)
  {
  case version_comparison::equal: return candidate == version;
  case version_comparison::less: return candidate < version;
  case version_comparison::less_equal: return candidate <= version;
  case version_comparison::greater: return candidate > version;
  case version_comparison::greater_equal: return candidate >= version;
  }
  return false;
}

///
///
auto addon_requirement::accepts(const addon_version& candidate) const -> bool
{
  return std::ranges::all_of(
    constraints, [&candidate](const version_constraint& constraint) -> bool { return constraint.accepts(candidate); });
}

///
///
auto parse_addon_requirement(const std::string_view text) -> std::optional<addon_requirement>
{
  const auto whole = trimmed(text);
  const auto id_end = std::min(whole.find_first_of(" \t<>="), whole.size());
  auto requirement = addon_requirement{.id = std::string{whole.substr(0, id_end)}, .constraints = {}};
  if(requirement.id.empty())
  {
    return std::nullopt;
  }
  const auto rest = trimmed(whole.substr(id_end));
  if(rest.empty())
  {
    return requirement;
  }
  for(const auto part : std::views::split(rest, ','))
  {
    const auto constraint = parse_constraint(trimmed(std::string_view{part}));
    if(!constraint)
    {
      return std::nullopt;
    }
    requirement.constraints.push_back(*constraint);
  }
  return requirement;
}

///
///
auto to_string(const addon_requirement& requirement) -> std::string
{
  auto text = requirement.id;
  auto separator = std::string_view{" "};
  for(const auto& constraint : requirement.constraints)
  {
    std::format_to(
      std::back_inserter(text), "{}{}{}", separator, spelling_of(constraint.comparison), to_string(constraint.version));
    separator = ", ";
  }
  return text;
}

} // namespace arude::script
