///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/script/addon/addon_locations.hpp"

#include "arude/exception_report.hpp"
#include "arude/script/addon/addon_manifest.hpp"
#include "arude/script/context_options.hpp"
#include "arude/script/script_error.hpp"
#include "arude/script/vfs_backend.hpp"
#include "script/detail/subfolder_backend.hpp"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace arude::script
{

namespace
{

///
/// \param origin An origin.
/// \return How messages name it.
///
auto name_of(const addon_origin origin) -> std::string_view
{
  switch(origin)
  {
  case addon_origin::bundled: return "bundled";
  case addon_origin::user: return "user";
  case addon_origin::development: return "development";
  }
  return "unknown";
}

///
/// Reads one addon folder.
/// \param location Where it is.
/// \param id The folder's name, which must be the addon's id.
/// \param application The application, whose api levels are accepted.
/// \return The addon, or what is wrong with it.
///
auto read_addon(const addon_location& location, const std::string& id, const application_info& application)
  -> std::expected<discovered_addon, std::string>
{
  auto files = std::make_shared<const detail::subfolder_backend>(location.files, id);
  const auto text = files->read("addon.toml");
  if(!text)
  {
    return std::unexpected{
      text.error() == script_error::not_found ? std::string{"it has no addon.toml"}
                                              : std::string{"its addon.toml could not be read"}};
  }
  auto manifest = addon_manifest{};
  try
  {
    manifest = parse_addon_manifest(*text);
  }
  catch(...)
  {
    return std::unexpected{exception_report()};
  }
  if(manifest.id != id)
  {
    return std::unexpected{
      std::format("its manifest gives the id '{}', but its folder is named '{}'", manifest.id, id)};
  }
  if(manifest.api < application.oldest_api_level || manifest.api > application.api_level)
  {
    return std::unexpected{std::format(
      "it was written for api level {}, and the application accepts {} to {}",
      manifest.api,
      application.oldest_api_level,
      application.api_level)};
  }
  if(!files->read(manifest.main))
  {
    return std::unexpected{std::format("its entry file {} could not be read", manifest.main)};
  }
  return discovered_addon{.manifest = std::move(manifest), .origin = location.origin, .files = std::move(files)};
}

} // namespace

///
///
auto discover_addons(
  const std::span<const addon_location> locations, const application_info& application, const addon_trust_t& trust)
  -> addon_discovery
{
  // Highest origin first, so the first claim on an id is the one that stands.
  auto ordered = std::vector<const addon_location*>{};
  for(const auto& location : locations)
  {
    ordered.push_back(&location);
  }
  std::ranges::stable_sort(
    ordered,
    std::ranges::greater{},
    [](const addon_location* const location) -> addon_origin { return location->origin; });

  auto found = addon_discovery{};
  // Each id claimed so far, by the origin that claimed it and the addon, if
  // it was one rather than a problem.
  auto claims = std::map<std::string, std::pair<addon_origin, std::optional<std::size_t>>, std::less<>>{};
  for(const auto* const location : ordered)
  {
    const auto entries = location->files->list("");
    if(!entries)
    {
      if(entries.error() != script_error::not_found)
      {
        found.problems.push_back(
          addon_problem{.id = {}, .origin = location->origin, .message = "the location could not be listed"});
      }
      continue;
    }
    for(const auto& entry : *entries)
    {
      if(!entry.directory || entry.name.starts_with('.'))
      {
        continue;
      }
      if(const auto claim = claims.find(entry.name); claim != claims.end())
      {
        if(claim->second.first == location->origin)
        {
          found.problems.push_back(
            addon_problem{
              .id = entry.name,
              .origin = location->origin,
              .message =
                std::format("a second addon '{}' was found among the {} addons", entry.name, name_of(location->origin)),
            });
        }
        else if(claim->second.second)
        {
          auto& replacing = found.addons.at(*claim->second.second);
          replacing.replaces = replacing.replaces.value_or(location->origin);
        }
        continue;
      }
      auto addon = read_addon(*location, entry.name, application);
      if(!addon)
      {
        claims.emplace(entry.name, std::pair{location->origin, std::nullopt});
        found.problems.push_back(
          addon_problem{.id = entry.name, .origin = location->origin, .message = std::move(addon.error())});
        continue;
      }
      addon->trusted = trust && trust(*addon);
      claims.emplace(entry.name, std::pair{location->origin, found.addons.size()});
      found.addons.push_back(std::move(*addon));
    }
  }
  std::ranges::sort(
    found.addons, {}, [](const discovered_addon& addon) -> const std::string& { return addon.manifest.id; });
  return found;
}

} // namespace arude::script
