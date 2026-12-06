///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/fs/detail/scan_pass.hpp"
#include "arude/fs/detail/notifier.hpp"
#include "arude/fs/detail/read_directory.hpp"
#include "arude/fs/entry.hpp"
#include "arude/fs/listing.hpp"
#include "arude/fs/scan_root.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <system_error>
#include <utility>
#include <vector>

namespace arude::fs::detail
{

namespace
{

///
/// Whether a failure to read a directory means it is simply no longer there.
/// \param error The failure.
/// \return True if so.
///
auto is_gone(const std::error_code& error) -> bool
{
  return error == std::errc::no_such_file_or_directory || error == std::errc::not_a_directory;
}

///
/// The root a path lies in.
/// \param roots The roots.
/// \param path The path.
/// \return Its index; nothing if it lies in none.
///
auto find_root(const std::span<const scan_root> roots, const std::filesystem::path& path) -> std::optional<std::size_t>
{
  // The innermost, where a root lies in a part another excludes.
  auto found = std::optional<std::size_t>{};
  auto depth = std::ptrdiff_t{-1};
  for(auto index = std::size_t{0}; index < roots.size(); ++index)
  {
    const auto& base = roots[index].base();
    const auto base_depth = std::distance(base.begin(), base.end());
    if((path == base || is_beneath(path, base)) && base_depth > depth)
    {
      found = index;
      depth = base_depth;
    }
  }
  return found;
}

///
/// A directory of a root, by its path relative to the base.
/// \param root The root.
/// \param relative The path; empty for the base.
/// \return The directory.
///
auto in_root(const scan_root& root, const std::filesystem::path& relative) -> std::filesystem::path
{
  return relative.empty() ? root.base() : root.base() / relative;
}

} // namespace

///
///
scan_pass::scan_pass(const std::span<const scan_root> roots, const listing_t& previous, notifier* const watcher)
  : roots_{roots}
  , previous_{&previous}
  , watcher_{watcher}
  , full_{true}
{
  visits_.reserve(roots_.size());
  for(auto index = std::size_t{0}; index < roots_.size(); ++index)
  {
    visits_.push_back({.root = index, .directory = roots_[index].base()});
  }
}

///
///
scan_pass::scan_pass(
  const std::span<const scan_root> roots,
  const listing_t& previous,
  const requests_t& requests,
  notifier* const watcher)
  : roots_{roots}
  , previous_{&previous}
  , watcher_{watcher}
  , full_{false}
{
  // Ordered by path, so that a directory comes before everything beneath it,
  // which is what finish() relies on.
  auto targets = std::map<std::filesystem::path, std::pair<std::size_t, bool>>{};
  for(const auto& [requested, deep] : requests)
  {
    if(auto found = target_of(requested, deep))
    {
      auto& [directory, root, target_deep] = *found;
      const auto [known, inserted] = targets.try_emplace(std::move(directory), root, target_deep);
      known->second.second = known->second.second || target_deep;
    }
  }

  auto deep_targets = std::vector<std::filesystem::path>{};
  for(const auto& [directory, target] : targets)
  {
    const auto& [root, deep] = target;
    const auto covered = std::ranges::any_of(
      deep_targets, [&directory](const std::filesystem::path& above) -> bool { return is_beneath(directory, above); });
    if(covered)
    {
      continue;
    }
    if(deep)
    {
      deep_targets.push_back(directory);
    }

    const auto& base = roots_[root].base();
    visits_.push_back({
      .root = root,
      .directory = directory,
      .relative = directory == base ? std::filesystem::path{} : directory.lexically_relative(base),
      .mode = deep ? read_mode::deep : read_mode::shallow,
    });
  }
}

///
///
auto scan_pass::target_of(const std::filesystem::path& requested, const bool deep) const -> std::optional<target_t>
{
  const auto path = normal_path(requested);
  const auto root = find_root(roots_, path);
  if(!root)
  {
    return std::nullopt;
  }
  const auto& base = roots_[*root].base();
  if(path == base)
  {
    return target_t{.directory = path, .root = *root, .deep = deep};
  }

  // What is listed was included when it was read, so only the excludes on
  // the way to something not listed have to be asked.
  if(const auto listed = previous_->find(path); listed != previous_->end())
  {
    if(listed->second.type == entry_type::directory)
    {
      return target_t{.directory = path, .root = *root, .deep = deep};
    }
    return target_t{.directory = path.parent_path(), .root = *root, .deep = false};
  }

  // Not listed, and not there either: nothing to find.
  auto error = std::error_code{};
  const auto state = read_entry(path, error);
  if(error || roots_[*root].excluded(path.lexically_relative(base), state.type))
  {
    return std::nullopt;
  }

  auto above = path.parent_path();
  while(above != base)
  {
    const auto listed = previous_->find(above);
    if(listed != previous_->end() && listed->second.type == entry_type::directory)
    {
      break;
    }
    if(roots_[*root].excluded(above.lexically_relative(base), entry_type::directory))
    {
      return std::nullopt;
    }
    above = above.parent_path();
  }
  return target_t{.directory = std::move(above), .root = *root, .deep = false};
}

///
///
auto scan_pass::tasks() const -> std::vector<scan_task>
{
  auto result = std::vector<scan_task>{};
  result.reserve(visits_.size());
  for(auto index = std::size_t{0}; index < visits_.size(); ++index)
  {
    const auto& visit = visits_.at(index);
    result.push_back({.visit = index, .relative = visit.relative, .mode = visit.mode});
  }
  return result;
}

///
///
auto scan_pass::read(const scan_task& task) -> std::vector<scan_task>
{
  return task.mode == read_mode::fresh ? read_fresh(task) : read_listed(task);
}

///
///
auto scan_pass::read_tree(const scan_task& task) -> void
{
  auto stack = std::vector<scan_task>{task};
  while(!stack.empty())
  {
    const auto next = std::move(stack.back());
    stack.pop_back();
    std::ranges::move(read(next), std::back_inserter(stack));
  }
}

///
///
auto scan_pass::fail(const scan_task& task, const std::error_code error) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  auto& visit = visits_.at(task.visit);
  auto directory = in_root(roots_[visit.root], task.relative);
  errors_.push_back({.path = directory, .error = error});
  if(task.mode == read_mode::fresh)
  {
    failed_.emplace_back(task.visit, std::move(directory));
  }
  else
  {
    visit.result = outcome::failed;
  }
}

///
///
auto scan_pass::add_pending() -> void
{
  pending_.fetch_add(1, std::memory_order_relaxed);
}

///
///
auto scan_pass::finish_one() -> bool
{
  // Acquire-release, so that whoever sees the count reach zero also sees
  // everything the other directories recorded.
  return pending_.fetch_sub(1, std::memory_order_acq_rel) == 1;
}

///
///
auto scan_pass::finish() -> pass_result
{
  const auto lock = std::scoped_lock{mutex_};
  auto result = pass_result{.full = full_, .errors = std::move(errors_)};

  auto valid = std::vector<bool>(visits_.size(), false);
  for(auto index = std::size_t{0}; index < visits_.size(); ++index)
  {
    auto& visit = visits_.at(index);
    if(full_)
    {
      valid.at(index) = true;
      result.after.merge(visit.found);
      continue;
    }
    if(visit.result == outcome::pending || visit.result == outcome::failed || !stands(index, valid))
    {
      continue;
    }

    valid.at(index) = true;
    collect_before(visit, result.before);
    for(const auto& [path, state] : visit.found)
    {
      result.after.insert_or_assign(path, state);
    }
  }

  // What lay beneath a directory that could not be read is kept, and it lay
  // in what the visit read, so it is in before already where that matters.
  for(const auto& [index, directory] : failed_)
  {
    if(valid.at(index))
    {
      for(auto it = previous_->upper_bound(directory); it != previous_->end() && is_beneath(it->first, directory); ++it)
      {
        result.after.insert(*it);
      }
    }
  }
  return result;
}

///
///
auto scan_pass::read_fresh(const scan_task& task) -> std::vector<scan_task>
{
  const auto& visit = visits_.at(task.visit);
  const auto& root = roots_[visit.root];
  const auto directory = in_root(root, task.relative);

  if(watcher_ != nullptr)
  {
    watcher_->add(directory);
  }
  auto error = std::error_code{};
  const auto items = read_directory(directory, error);

  if(error)
  {
    // A subdirectory that has gone was listed by its parent a moment ago and
    // will not be next time; nothing to report. Anything else, and a base
    // whatever happened to it, is reported, and a directory that is still
    // there but unreadable keeps what was beneath it.
    if(task.relative.empty() || !is_gone(error))
    {
      const auto lock = std::scoped_lock{mutex_};
      errors_.push_back({.path = directory, .error = error});
      if(!is_gone(error))
      {
        failed_.emplace_back(task.visit, directory);
      }
    }
    if(items.empty())
    {
      return {};
    }
  }

  // Filtered and keyed outside the lock, so threads reading other
  // directories wait only for the insertion.
  auto found = listing_t{};
  auto subdirectories = std::vector<scan_task>{};
  for(const auto& item : items)
  {
    auto relative = task.relative / item.name;
    if(!root.includes(relative, item.state))
    {
      continue;
    }
    found.insert({directory / item.name, item.state});
    if(item.state.type == entry_type::directory)
    {
      subdirectories.push_back({.visit = task.visit, .relative = std::move(relative)});
    }
  }

  const auto lock = std::scoped_lock{mutex_};
  visits_.at(task.visit).found.merge(found);
  return subdirectories;
}

///
///
auto scan_pass::read_listed(const scan_task& task) -> std::vector<scan_task>
{
  const auto& visit = visits_.at(task.visit);
  const auto& root = roots_[visit.root];
  auto found = listing_t{};
  if(!visit.relative.empty())
  {
    if(auto concluded = check_listed(task, found))
    {
      return std::move(*concluded);
    }
  }

  if(watcher_ != nullptr)
  {
    watcher_->add(visit.directory);
  }
  auto error = std::error_code{};
  const auto items = read_directory(visit.directory, error);
  if(error)
  {
    if(visit.relative.empty() || !is_gone(error))
    {
      record_error(visit.directory, error);
    }
    conclude(task.visit, is_gone(error) ? outcome::gone : outcome::failed);
    return {};
  }

  auto kept = std::set<std::filesystem::path>{};
  auto subdirectories = std::vector<scan_task>{};
  for(const auto& item : items)
  {
    auto relative = visit.relative / item.name;
    if(!root.includes(relative, item.state))
    {
      continue;
    }
    auto path = visit.directory / item.name;
    if(item.state.type == entry_type::directory)
    {
      // The same directory as before is left as it was listed, unless all of
      // it is to be read again: a change in it is notified for it.
      if(visit.mode == read_mode::shallow && is_listed_as(path, item.state))
      {
        kept.insert(path);
      }
      else
      {
        subdirectories.push_back({.visit = task.visit, .relative = std::move(relative)});
      }
    }
    found.insert({std::move(path), item.state});
  }

  conclude(task.visit, outcome::read, std::move(found), std::move(kept));
  return subdirectories;
}

///
///
auto scan_pass::check_listed(const scan_task& task, listing_t& found) -> std::optional<std::vector<scan_task>>
{
  const auto& visit = visits_.at(task.visit);
  auto error = std::error_code{};
  const auto state = read_entry(visit.directory, error);
  if(error)
  {
    if(!is_gone(error))
    {
      record_error(visit.directory, error);
    }
    conclude(task.visit, is_gone(error) ? outcome::gone : outcome::failed);
    return std::vector<scan_task>{};
  }

  const auto included = roots_[visit.root].includes(visit.relative, state);
  if(included)
  {
    found.insert({visit.directory, state});
    if(is_listed_as(visit.directory, state))
    {
      return std::nullopt;
    }
  }

  // Something else is there now: what was there goes, and if what is there
  // is a directory, it is read afresh.
  conclude(task.visit, outcome::replaced, std::move(found));
  if(included && state.type == entry_type::directory)
  {
    return std::vector<scan_task>{
      {.visit = task.visit, .relative = visit.relative}
    };
  }
  return std::vector<scan_task>{};
}

///
///
auto scan_pass::is_listed_as(const std::filesystem::path& path, const entry& state) const -> bool
{
  const auto listed = previous_->find(path);
  return state.type == entry_type::directory &&
         listed != previous_->end() &&
         listed->second.type == entry_type::directory &&
         listed->second.id == state.id;
}

///
///
auto scan_pass::record_error(const std::filesystem::path& directory, const std::error_code error) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  errors_.push_back({.path = directory, .error = error});
}

///
///
auto scan_pass::conclude(
  const std::size_t visit, const outcome result, listing_t found, std::set<std::filesystem::path> kept) -> void
{
  const auto lock = std::scoped_lock{mutex_};
  auto& concluded = visits_.at(visit);
  concluded.result = result;
  concluded.kept = std::move(kept);
  concluded.found.merge(found);
}

///
///
auto scan_pass::stands(const std::size_t index, const std::vector<bool>& valid) const -> bool
{
  const auto& visit = visits_.at(index);
  for(auto above = std::size_t{0}; above < index; ++above)
  {
    const auto& outer = visits_.at(above);
    if(!valid.at(above) || !is_beneath(visit.directory, outer.directory))
    {
      continue;
    }
    if(outer.result != outcome::read || outer.mode != read_mode::shallow)
    {
      return false;
    }
    // The subdirectory of the outer visit the path to this one runs through.
    const auto child = outer.directory / *std::ranges::mismatch(outer.directory, visit.directory).in2;
    if(!outer.kept.contains(child))
    {
      return false;
    }
  }
  return true;
}

///
///
auto scan_pass::collect_before(const visit_t& visit, listing_t& before) const -> void
{
  if(!visit.relative.empty())
  {
    if(const auto self = previous_->find(visit.directory); self != previous_->end())
    {
      before.insert(*self);
    }
  }

  // Everything beneath it, which the listing's order makes one contiguous
  // run, except what lies beneath a subdirectory left as it was listed.
  const auto* skipping = static_cast<const std::filesystem::path*>(nullptr);
  for(auto it = previous_->upper_bound(visit.directory);
      it != previous_->end() && is_beneath(it->first, visit.directory);
      ++it)
  {
    if(skipping != nullptr && is_beneath(it->first, *skipping))
    {
      continue;
    }
    skipping = visit.kept.contains(it->first) ? &it->first : nullptr;
    before.insert(*it);
  }
}

} // namespace arude::fs::detail
