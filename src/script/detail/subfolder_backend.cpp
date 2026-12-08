///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "script/detail/subfolder_backend.hpp"

#include "arude/script/script_error.hpp"
#include "arude/script/vfs_backend.hpp"

#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace arude::script::detail
{

///
///
subfolder_backend::subfolder_backend(std::shared_ptr<const vfs_backend> parent, std::string folder)
  : parent_{std::move(parent)}
  , folder_{std::move(folder)}
{
}

///
///
auto subfolder_backend::do_read(const std::string_view relative) const -> std::expected<std::string, script_error>
{
  return parent_->read(in_parent(relative));
}

///
///
auto subfolder_backend::do_list(const std::string_view relative) const
  -> std::expected<std::vector<vfs_entry>, script_error>
{
  return parent_->list(in_parent(relative));
}

///
///
auto subfolder_backend::do_is_writable() const -> bool
{
  return parent_->is_writable();
}

///
///
auto subfolder_backend::do_info(const std::string_view relative) const -> std::expected<vfs_info, script_error>
{
  return parent_->info(in_parent(relative));
}

///
///
auto subfolder_backend::do_write(
  const std::string_view relative, const std::string_view data, const write_mode mode) const
  -> std::expected<void, script_error>
{
  return parent_->write(in_parent(relative), data, mode);
}

///
///
auto subfolder_backend::do_remove(const std::string_view relative) const -> std::expected<void, script_error>
{
  // The folder itself is the mount's top, which is never removed.
  if(relative.empty())
  {
    return std::unexpected{script_error::not_found};
  }
  return parent_->remove(in_parent(relative));
}

///
///
auto subfolder_backend::do_native_path(const std::string_view relative) const -> std::optional<std::filesystem::path>
{
  return parent_->native_path(in_parent(relative));
}

///
///
auto subfolder_backend::in_parent(const std::string_view relative) const -> std::string
{
  return relative.empty() ? folder_ : std::format("{}/{}", folder_, relative);
}

} // namespace arude::script::detail
