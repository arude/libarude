///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/fs/scan_root.hpp"
#include "arude/fs/entry.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace arude::fs
{

namespace
{

using string_t = std::filesystem::path::string_type;
using string_view_t = std::basic_string_view<std::filesystem::path::value_type>;

inline constexpr auto star = std::filesystem::path::value_type{'*'};
inline constexpr auto question_mark = std::filesystem::path::value_type{'?'};

///
/// Whether a pattern component is "**".
/// \param part The component.
/// \return True if it is.
///
auto is_any_depth(const string_t& part) -> bool
{
  return part.size() == 2 && part[0] == star && part[1] == star;
}

///
/// Splits an exclude into its components.
/// \param text The exclude, as written.
/// \return The pattern.
///
auto compile(const std::string& text) -> detail::exclude_pattern
{
  const auto path = std::filesystem::path{text};
  auto pattern = detail::exclude_pattern{};
  for(const auto& part : path.relative_path())
  {
    // A trailing separator shows as one last, empty component.
    if(part.empty())
    {
      pattern.directories_only = true;
    }
    else
    {
      pattern.parts.push_back(part.native());
    }
  }
  pattern.anchored = path.has_root_directory() || pattern.parts.size() > 1;

  // A trailing "**" matches what is inside, as in a .gitignore, and not the
  // directory itself: it stands for any number of directories followed by
  // at least one name, which '*' matches.
  if(pattern.anchored && !pattern.parts.empty() && is_any_depth(pattern.parts.back()))
  {
    pattern.parts.emplace_back(1, star);
  }
  return pattern;
}

///
/// Whether one name matches one component of a pattern, in which '*' stands
/// for any run of characters and '?' for any one.
///
/// Greedy with a single backtracking point, which is enough for '*' alone
/// and keeps the match linear in practice.
///
/// \param pattern The component.
/// \param name The name.
/// \return True if it matches.
///
auto match_name(const string_view_t pattern, const string_view_t name) -> bool
{
  auto at = std::size_t{0};
  auto in = std::size_t{0};
  auto star_at = string_view_t::npos;
  auto star_in = std::size_t{0};
  while(in < name.size())
  {
    if(at < pattern.size() && (pattern[at] == question_mark || pattern[at] == name[in]))
    {
      ++at;
      ++in;
    }
    else if(at < pattern.size() && pattern[at] == star)
    {
      star_at = at++;
      star_in = in;
    }
    else if(star_at != string_view_t::npos)
    {
      at = star_at + 1;
      in = ++star_in;
    }
    else
    {
      return false;
    }
  }
  while(at < pattern.size() && pattern[at] == star)
  {
    ++at;
  }
  return at == pattern.size();
}

///
/// Whether a path's components match an anchored pattern's, in which "**"
/// stands for any number of components and every other part for one.
///
/// The same greedy match with one backtracking point as match_name(), a
/// component at a time, which is enough since "**" is the only part that
/// matches more than one.
///
/// \param parts The pattern's components.
/// \param components The path's.
/// \return True if they match.
///
auto match_parts(const std::span<const string_t> parts, const std::span<const string_t> components) -> bool
{
  auto at = std::size_t{0};
  auto in = std::size_t{0};
  auto any_at = parts.size(); // None yet.
  auto any_in = std::size_t{0};
  while(in < components.size())
  {
    if(at < parts.size() && is_any_depth(parts[at]))
    {
      any_at = at++;
      any_in = in;
    }
    else if(at < parts.size() && match_name(parts[at], components[in]))
    {
      ++at;
      ++in;
    }
    else if(any_at < parts.size())
    {
      at = any_at + 1;
      in = ++any_in;
    }
    else
    {
      return false;
    }
  }
  while(at < parts.size() && is_any_depth(parts[at]))
  {
    ++at;
  }
  return at == parts.size();
}

///
/// Whether a root excludes a directory beneath it, or one on the way to it,
/// so that it does not scan any of it.
/// \param root The root.
/// \param relative The directory, relative to the root's base.
/// \return True if it does.
///
auto excludes_on_the_way(const scan_root& root, const std::filesystem::path& relative) -> bool
{
  auto partial = std::filesystem::path{};
  for(const auto& part : relative)
  {
    partial /= part;
    if(root.excluded(partial, entry_type::directory))
    {
      return true;
    }
  }
  return false;
}

} // namespace

///
///
scan_root::scan_root(const std::filesystem::path& base, std::vector<std::string> excludes, filter_t filter)
  : base_{detail::normal_path(base)}
  , excludes_{std::move(excludes)}
  , filter_{std::move(filter)}
{
  patterns_.reserve(excludes_.size());
  for(const auto& exclude : excludes_)
  {
    patterns_.push_back(compile(exclude));
  }
}

///
///
auto scan_root::base() const -> const std::filesystem::path&
{
  return base_;
}

///
///
auto scan_root::excludes() const -> std::span<const std::string>
{
  return excludes_;
}

///
///
auto scan_root::filter() const -> const filter_t&
{
  return filter_;
}

///
///
auto scan_root::includes(const std::filesystem::path& relative, const entry& state) const -> bool
{
  return !excluded(relative, state.type) && (!filter_ || filter_(relative, state));
}

///
///
auto scan_root::excluded(const std::filesystem::path& relative, const entry_type type) const -> bool
{
  // Split only once, and only if an anchored pattern needs it.
  auto components = std::vector<string_t>{};
  for(const auto& pattern : patterns_)
  {
    if(pattern.parts.empty() || (pattern.directories_only && type != entry_type::directory))
    {
      continue;
    }
    if(!pattern.anchored)
    {
      if(match_name(pattern.parts.front(), relative.filename().native()))
      {
        return true;
      }
      continue;
    }
    if(components.empty())
    {
      for(const auto& part : relative)
      {
        components.push_back(part.native());
      }
    }
    if(match_parts(pattern.parts, components))
    {
      return true;
    }
  }
  return false;
}

} // namespace arude::fs

namespace arude::fs::detail
{

///
///
auto normal_path(const std::filesystem::path& path) -> std::filesystem::path
{
  auto normal = path.lexically_normal();
  if(!normal.has_filename() && normal.has_relative_path())
  {
    normal = normal.parent_path();
  }
  return normal;
}

///
///
auto is_beneath(const std::filesystem::path& path, const std::filesystem::path& directory) -> bool
{
  const auto [directory_end, path_end] = std::ranges::mismatch(directory, path);
  return directory_end == directory.end() && path_end != path.end();
}

///
///
auto find_nested(const std::span<const scan_root> roots) -> std::optional<std::pair<std::size_t, std::size_t>>
{
  auto absolute = std::vector<std::filesystem::path>{};
  absolute.reserve(roots.size());
  for(const auto& root : roots)
  {
    // Left as it is where it cannot be made absolute; a base that cannot be
    // is not a directory either, which start() reports first.
    auto error = std::error_code{};
    const auto path = std::filesystem::absolute(root.base(), error);
    absolute.push_back(error ? root.base() : normal_path(path));
  }

  for(auto outer = std::size_t{0}; outer < absolute.size(); ++outer)
  {
    for(auto inner = std::size_t{0}; inner < absolute.size(); ++inner)
    {
      const auto& outer_path = absolute.at(outer);
      const auto& inner_path = absolute.at(inner);
      if(outer == inner)
      {
        continue;
      }
      if((outer < inner && inner_path == outer_path) ||
         (is_beneath(inner_path, outer_path) &&
          !excludes_on_the_way(roots[outer], inner_path.lexically_relative(outer_path))))
      {
        return std::pair{outer, inner};
      }
    }
  }
  return std::nullopt;
}

} // namespace arude::fs::detail
