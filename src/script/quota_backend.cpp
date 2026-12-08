///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/script/quota_backend.hpp"

#include "arude/script/script_error.hpp"
#include "arude/script/vfs_backend.hpp"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace arude::script
{

///
///
quota_backend::quota_backend(std::shared_ptr<const vfs_backend> inner, const std::uint64_t quota)
  : inner_{std::move(inner)}
  , quota_{quota}
{
}

///
///
auto quota_backend::quota() const -> std::uint64_t
{
  return quota_;
}

///
///
auto quota_backend::used() const -> std::expected<std::uint64_t, script_error>
{
  const auto lock = std::scoped_lock{mutex_};
  return count_locked();
}

///
///
auto quota_backend::do_read(const std::string_view relative) const -> std::expected<std::string, script_error>
{
  return inner_->read(relative);
}

///
///
auto quota_backend::do_list(const std::string_view relative) const
  -> std::expected<std::vector<vfs_entry>, script_error>
{
  return inner_->list(relative);
}

///
///
auto quota_backend::do_is_writable() const -> bool
{
  return inner_->is_writable();
}

///
///
auto quota_backend::do_info(const std::string_view relative) const -> std::expected<vfs_info, script_error>
{
  return inner_->info(relative);
}

///
///
auto quota_backend::do_write(const std::string_view relative, const std::string_view data, const write_mode mode) const
  -> std::expected<void, script_error>
{
  if(!inner_->is_writable())
  {
    return std::unexpected{script_error::read_only};
  }
  const auto lock = std::scoped_lock{mutex_};
  const auto counted = count_locked();
  if(!counted)
  {
    return std::unexpected{counted.error()};
  }
  const auto before = size_of(relative);
  const auto after = mode == write_mode::append ? before + data.size() : std::uint64_t{data.size()};
  const auto total = *counted - before + after;
  if(after > before && total > quota_)
  {
    return std::unexpected{script_error::over_quota};
  }
  auto written = inner_->write(relative, data, mode);
  // A failed write may have left part of an addition behind, so count again
  // next time rather than guess.
  used_ = written ? std::optional{total} : std::nullopt;
  return written;
}

///
///
auto quota_backend::do_remove(const std::string_view relative) const -> std::expected<void, script_error>
{
  const auto lock = std::scoped_lock{mutex_};
  const auto before = size_of(relative);
  auto removed = inner_->remove(relative);
  if(removed && used_)
  {
    *used_ -= std::min(before, *used_);
  }
  return removed;
}

///
///
auto quota_backend::do_native_path(const std::string_view relative) const -> std::optional<std::filesystem::path>
{
  return inner_->native_path(relative);
}

///
///
auto quota_backend::count_locked() const -> std::expected<std::uint64_t, script_error>
{
  if(used_)
  {
    return *used_;
  }
  auto total = std::uint64_t{0};
  auto folders = std::vector<std::string>{std::string{}};
  while(!folders.empty())
  {
    const auto folder = std::move(folders.back());
    folders.pop_back();
    const auto entries = inner_->list(folder);
    if(!entries)
    {
      // The top not being there yet is a mount with nothing in it.
      if(folder.empty() && entries.error() == script_error::not_found)
      {
        continue;
      }
      return std::unexpected{script_error::io_error};
    }
    for(const auto& entry : *entries)
    {
      auto path = folder.empty() ? entry.name : std::format("{}/{}", folder, entry.name);
      if(entry.directory)
      {
        folders.push_back(std::move(path));
      }
      else
      {
        total += size_of(path);
      }
    }
  }
  used_ = total;
  return total;
}

///
///
auto quota_backend::size_of(const std::string_view relative) const -> std::uint64_t
{
  const auto found = inner_->info(relative);
  return found && !found->directory ? found->size : 0;
}

} // namespace arude::script
