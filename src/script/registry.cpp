///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/script/registry.hpp"

#include "arude/script/script_error.hpp"

#include <algorithm>
#include <deque>
#include <format>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace arude::script
{

///
///
auto registry::add(descriptor element, const std::source_location loc) -> descriptor&
{
  if(by_path_.contains(element.path))
  {
    throw exception_t{std::format("'{}' is bound already", element.path), script_error::invalid_path, loc};
  }
  auto& added = elements_.emplace_back(std::move(element));
  by_path_.emplace(added.path, &added);
  return added;
}

///
///
auto registry::find(const std::string_view path) -> descriptor*
{
  const auto found = by_path_.find(path);
  return found == by_path_.end() ? nullptr : found->second;
}

///
///
auto registry::find(const std::string_view path) const -> const descriptor*
{
  const auto found = by_path_.find(path);
  return found == by_path_.end() ? nullptr : found->second;
}

///
///
auto registry::elements() const -> const std::deque<descriptor>&
{
  return elements_;
}

///
///
auto registry::bind_type(std::string cpp_type, std::string lua_name, const std::source_location loc) -> void
{
  if(lua_names_.contains(cpp_type))
  {
    throw exception_t{std::format("the C++ type {} is bound already", cpp_type), script_error::invalid_path, loc};
  }
  lua_names_.emplace(std::move(cpp_type), std::move(lua_name));
}

///
///
auto registry::lua_name(const std::string_view cpp_type) const -> std::optional<std::string_view>
{
  const auto found = lua_names_.find(cpp_type);
  if(found == lua_names_.end())
  {
    return std::nullopt;
  }
  return found->second;
}

///
///
auto registry::note_deprecated_use(const std::string_view path, const int removed_at, std::string where) -> bool
{
  if(std::ranges::contains(deprecated_uses_, path, &deprecated_use::path))
  {
    return false;
  }
  deprecated_uses_.push_back(
    deprecated_use{.path = std::string{path}, .removed_at = removed_at, .where = std::move(where)});
  return true;
}

///
///
auto registry::deprecated_uses() const -> const std::vector<deprecated_use>&
{
  return deprecated_uses_;
}

} // namespace arude::script
