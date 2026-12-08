///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/script/addon/addon_resolution.hpp"

#include "arude/script/addon/addon_manifest.hpp"
#include "arude/script/addon/addon_version.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <functional>
#include <map>
#include <ranges>
#include <set>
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
/// The addons being resolved, by id.
///
using manifests_t = std::map<std::string_view, const addon_manifest*, std::less<>>;

///
/// The edges of the load order: for each addon, those that load after it.
///
using graph_t = std::map<std::string_view, std::set<std::string_view>, std::less<>>;

///
/// Finds the cycles among some addons of a load order. An addon is in a
/// cycle when it reaches itself, and the cycle is every addon it reaches that
/// reaches it back. Addon counts are small, so reaching from each in turn
/// costs nothing worth a cleverer algorithm.
/// \param graph The load order.
/// \param among The addons to look among.
/// \return The cycles, each sorted by id.
///
auto find_cycles(const graph_t& graph, const std::set<std::string_view>& among)
  -> std::set<std::vector<std::string_view>>
{
  auto reach = std::map<std::string_view, std::set<std::string_view>, std::less<>>{};
  for(const auto start : among)
  {
    auto& reached = reach[start];
    auto pending = std::vector<std::string_view>{start};
    while(!pending.empty())
    {
      const auto id = pending.back();
      pending.pop_back();
      for(const auto next : graph.at(id))
      {
        if(among.contains(next) && reached.insert(next).second)
        {
          pending.push_back(next);
        }
      }
    }
  }
  auto cycles = std::set<std::vector<std::string_view>>{};
  for(const auto& [id, reached] : reach)
  {
    if(!reached.contains(id))
    {
      continue;
    }
    auto cycle = std::vector<std::string_view>{};
    for(const auto other : reached)
    {
      if(reach.at(other).contains(id))
      {
        cycle.push_back(other);
      }
    }
    cycles.insert(std::move(cycle));
  }
  return cycles;
}

///
/// Works out the order step by step, failing addons as it goes.
///
class resolver final
{
public:
  ///
  /// Ctor.
  /// \param manifests The addons.
  ///
  explicit resolver(manifests_t manifests);

  ///
  /// \return The order and the failures.
  ///
  [[nodiscard]] auto resolve() -> addon_resolution;

private:
  ///
  /// Fails the addons whose own requirements are not met.
  ///
  auto check_requirements() -> void;

  ///
  /// Fails every addon depending on a failed one, until none is left to fail.
  ///
  auto spread_failures() -> void;

  ///
  /// \return The load order among the addons that have not failed.
  ///
  [[nodiscard]] auto build_graph() const -> graph_t;

  ///
  /// Orders the graph by Kahn's algorithm, taking the least id first.
  /// \param graph The graph.
  /// \return The addons ordered; those in or behind a cycle are left out.
  ///
  [[nodiscard]] static auto order(const graph_t& graph) -> std::vector<std::string_view>;

  ///
  /// Fails the addons in the cycles of what order() left out.
  /// \param graph The graph.
  /// \param left_out The addons order() left out.
  ///
  auto fail_cycles(const graph_t& graph, const std::set<std::string_view>& left_out) -> void;

  ///
  /// \param id An addon.
  /// \return Whether it is there and has not failed.
  ///
  [[nodiscard]] auto usable(std::string_view id) const -> bool;

  manifests_t manifests_;
  std::map<std::string_view, std::string, std::less<>> failed_;
};

///
///
resolver::resolver(manifests_t manifests)
  : manifests_{std::move(manifests)}
{
}

///
///
auto resolver::resolve() -> addon_resolution
{
  check_requirements();
  auto ordered = std::vector<std::string_view>{};
  while(true)
  {
    spread_failures();
    const auto graph = build_graph();
    ordered = order(graph);
    if(ordered.size() == graph.size())
    {
      break;
    }
    auto left_out = std::set<std::string_view>{};
    for(const auto& id : graph | std::views::keys)
    {
      left_out.insert(id);
    }
    for(const auto id : ordered)
    {
      left_out.erase(id);
    }
    fail_cycles(graph, left_out);
  }
  auto resolution = addon_resolution{};
  resolution.order.assign(ordered.begin(), ordered.end());
  for(const auto& [id, message] : failed_)
  {
    resolution.failures.push_back(addon_failure{.id = std::string{id}, .message = message});
  }
  return resolution;
}

///
///
auto resolver::check_requirements() -> void
{
  for(const auto& [id, manifest] : manifests_)
  {
    for(const auto& dependency : manifest->dependencies)
    {
      const auto found = manifests_.find(dependency.id);
      if(found == manifests_.end())
      {
        failed_.emplace(id, std::format("it needs {}, which is missing", to_string(dependency)));
        break;
      }
      if(!dependency.accepts(found->second->version))
      {
        failed_.emplace(
          id,
          std::format(
            "it needs {}, and {} is version {}",
            to_string(dependency),
            dependency.id,
            to_string(found->second->version)));
        break;
      }
    }
    if(failed_.contains(id))
    {
      continue;
    }
    for(const auto& conflict : manifest->conflicts)
    {
      if(const auto found = manifests_.find(conflict.id);
         found != manifests_.end() && conflict.accepts(found->second->version))
      {
        failed_.emplace(
          id,
          std::format(
            "it conflicts with {}, which is there in version {}",
            to_string(conflict),
            to_string(found->second->version)));
        break;
      }
    }
  }
}

///
///
auto resolver::spread_failures() -> void
{
  auto spread = true;
  while(spread)
  {
    spread = false;
    for(const auto& [id, manifest] : manifests_)
    {
      if(failed_.contains(id))
      {
        continue;
      }
      const auto dependency = std::ranges::find_if(
        manifest->dependencies,
        [this](const addon_requirement& required) -> bool { return failed_.contains(required.id); });
      if(dependency != manifest->dependencies.end())
      {
        failed_.emplace(id, std::format("it needs {}, which failed", dependency->id));
        spread = true;
      }
    }
  }
}

///
///
auto resolver::build_graph() const -> graph_t
{
  auto graph = graph_t{};
  for(const auto& [id, manifest] : manifests_)
  {
    if(usable(id))
    {
      graph.try_emplace(id);
    }
  }
  for(const auto& [id, manifest] : manifests_)
  {
    if(!usable(id))
    {
      continue;
    }
    for(const auto& dependency : manifest->dependencies)
    {
      graph.at(dependency.id).insert(id);
    }
    for(const auto& dependency : manifest->optional_dependencies)
    {
      if(usable(dependency.id) && dependency.accepts(manifests_.at(dependency.id)->version))
      {
        graph.at(dependency.id).insert(id);
      }
    }
    for(const auto& after : manifest->load_after)
    {
      if(usable(after))
      {
        graph.at(after).insert(id);
      }
    }
    for(const auto& before : manifest->load_before)
    {
      if(usable(before))
      {
        graph.at(id).insert(before);
      }
    }
  }
  return graph;
}

///
///
auto resolver::order(const graph_t& graph) -> std::vector<std::string_view>
{
  auto waiting_on = std::map<std::string_view, std::size_t, std::less<>>{};
  for(const auto& [id, later] : graph)
  {
    waiting_on.try_emplace(id, 0);
    for(const auto next : later)
    {
      ++waiting_on[next];
    }
  }
  auto ready = std::set<std::string_view>{};
  for(const auto& [id, count] : waiting_on)
  {
    if(count == 0)
    {
      ready.insert(id);
    }
  }
  auto ordered = std::vector<std::string_view>{};
  while(!ready.empty())
  {
    const auto id = *ready.begin();
    ready.erase(ready.begin());
    ordered.push_back(id);
    for(const auto next : graph.at(id))
    {
      if(--waiting_on.at(next) == 0)
      {
        ready.insert(next);
      }
    }
  }
  return ordered;
}

///
///
auto resolver::fail_cycles(const graph_t& graph, const std::set<std::string_view>& left_out) -> void
{
  for(const auto& cycle : find_cycles(graph, left_out))
  {
    auto names = std::string{};
    for(const auto id : cycle)
    {
      names.append(names.empty() ? "" : ", ").append(id);
    }
    for(const auto id : cycle)
    {
      failed_.emplace(id, std::format("its load order runs in a cycle through {}", names));
    }
  }
}

///
///
auto resolver::usable(const std::string_view id) const -> bool
{
  return manifests_.contains(id) && !failed_.contains(id);
}

} // namespace

///
///
auto resolve_addons(const std::span<const std::reference_wrapper<const addon_manifest>> manifests) -> addon_resolution
{
  auto by_id = manifests_t{};
  for(const auto& manifest : manifests)
  {
    by_id.emplace(manifest.get().id, &manifest.get());
  }
  return resolver{std::move(by_id)}.resolve();
}

} // namespace arude::script
