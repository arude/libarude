///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/net/blocking_device.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string>
#include <system_error>

namespace arude::net
{

///
///
blocking_device::~blocking_device() noexcept = default;

///
///
auto blocking_device::description() const -> std::string
{
  return do_description();
}

///
///
auto blocking_device::read_granularity() const -> std::size_t
{
  return std::max(do_read_granularity(), std::size_t{1});
}

///
///
auto blocking_device::read_some(const std::span<std::byte> buffer, std::error_code& ec) -> std::size_t
{
  ec.clear();
  if(buffer.empty())
  {
    return 0;
  }
  return do_read_some(buffer, ec);
}

///
///
auto blocking_device::write_some(const std::span<const std::byte> buffer, std::error_code& ec) -> std::size_t
{
  ec.clear();
  if(buffer.empty())
  {
    return 0;
  }
  return do_write_some(buffer, ec);
}

///
///
auto blocking_device::interrupt() -> void
{
  do_interrupt();
}

///
///
auto blocking_device::close() -> void
{
  do_close();
}

///
///
auto blocking_device::do_read_granularity() const -> std::size_t
{
  return 1;
}

} // namespace arude::net
