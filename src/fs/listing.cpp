///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/fs/listing.hpp"
#include "arude/fs/change.hpp"
#include "arude/fs/detail/scan_pass.hpp"
#include "arude/fs/entry.hpp"
#include "arude/fs/scan_root.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace arude::fs
{

namespace
{

///
/// The entries only one side of a comparison has, and the modifications.
///
struct split_t final
{
  std::vector<listing_t::const_iterator> removed;
  std::vector<listing_t::const_iterator> created;
  std::vector<change> modified;
};

///
/// Walks two listings side by side, which their order allows in one pass.
/// \param before The earlier listing.
/// \param after The later listing.
/// \return What only before has, what only after has, each in path order,
///         and what both have but differs.
///
auto split(const listing_t& before, const listing_t& after) -> split_t
{
  auto result = split_t{};
  const auto less = before.key_comp();
  auto old_it = before.begin();
  auto new_it = after.begin();
  while(old_it != before.end() || new_it != after.end())
  {
    if(new_it == after.end() || (old_it != before.end() && less(old_it->first, new_it->first)))
    {
      result.removed.push_back(old_it++);
    }
    else if(old_it == before.end() || less(new_it->first, old_it->first))
    {
      result.created.push_back(new_it++);
    }
    else
    {
      if(old_it->second.type != new_it->second.type)
      {
        result.removed.push_back(old_it);
        result.created.push_back(new_it);
      }
      else if(old_it->second != new_it->second)
      {
        result.modified.push_back({.kind = change_kind::modified, .path = new_it->first, .state = new_it->second});
      }
      ++old_it;
      ++new_it;
    }
  }
  return result;
}

///
/// The removed entries a created one may have been moved from, by id.
/// \param removed The removed entries.
/// \return Each usable id, with its entry's index in removed. Zero ids, and
///         ids two removed entries share, as hard links do, are left out.
///
auto index_by_id(const std::vector<listing_t::const_iterator>& removed) -> std::map<file_id, std::size_t>
{
  auto index = std::map<file_id, std::size_t>{};
  auto ambiguous = std::set<file_id>{};
  for(auto position = std::size_t{0}; position < removed.size(); ++position)
  {
    const auto& id = removed.at(position)->second.id;
    if(id != file_id{} && !index.try_emplace(id, position).second)
    {
      ambiguous.insert(id);
    }
  }
  for(const auto& id : ambiguous)
  {
    index.erase(id);
  }
  return index;
}

} // namespace

///
///
auto scan(const std::span<const scan_root> roots) -> scan_result
{
  const auto previous = listing_t{};
  auto pass = detail::scan_pass{roots, previous, nullptr};
  for(const auto& task : pass.tasks())
  {
    pass.read_tree(task);
  }
  auto result = pass.finish();
  return {.listing = std::move(result.after), .errors = std::move(result.errors)};
}

///
///
auto scan(const scan_root& root) -> scan_result
{
  return scan(std::span{&root, 1});
}

///
///
auto diff(const listing_t& before, const listing_t& after) -> std::vector<change>
{
  auto [removed, created, modified] = split(before, after);

  auto by_id = index_by_id(removed);
  auto moved_from = std::vector<bool>(removed.size(), false);
  auto moves = std::vector<change>{};
  auto creations = std::vector<change>{};
  for(const auto& it : created)
  {
    const auto& [path, state] = *it;
    const auto match = by_id.find(state.id);
    if(match != by_id.end() && removed.at(match->second)->second.type == state.type)
    {
      const auto& [from, old_state] = *removed.at(match->second);
      moves.push_back({.kind = change_kind::moved, .path = path, .from = from, .state = state});
      if(old_state.size != state.size || old_state.modified != state.modified)
      {
        modified.push_back({.kind = change_kind::modified, .path = path, .state = state});
      }
      moved_from.at(match->second) = true;
      by_id.erase(match);
    }
    else
    {
      creations.push_back({.kind = change_kind::created, .path = path, .state = state});
    }
  }

  auto changes = std::vector<change>{};
  changes.reserve(removed.size() + created.size() + modified.size());

  // Deepest first, so a directory goes after what was in it.
  for(auto position = removed.size(); position > 0; --position)
  {
    if(!moved_from.at(position - 1))
    {
      const auto& [path, state] = *removed.at(position - 1);
      changes.push_back({.kind = change_kind::removed, .path = path, .state = state});
    }
  }
  changes.insert(changes.end(), moves.begin(), moves.end());
  changes.insert(changes.end(), creations.begin(), creations.end());

  // The modifications found by the walk are in path order and so are those
  // found among the moves, but the two have to be merged.
  std::ranges::stable_sort(modified, {}, &change::path);
  changes.insert(changes.end(), modified.begin(), modified.end());
  return changes;
}

///
///
auto list_existing(const listing_t& listing) -> std::vector<change>
{
  auto changes = std::vector<change>{};
  changes.reserve(listing.size());
  for(const auto& [path, state] : listing)
  {
    changes.push_back({.kind = change_kind::existing, .path = path, .state = state});
  }
  return changes;
}

} // namespace arude::fs
