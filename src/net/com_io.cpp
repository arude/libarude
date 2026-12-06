///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/net/com_io.hpp"

#include <string>

namespace arude::net
{

///
///
com_io::~com_io() noexcept = default;

///
///
auto com_io::get_executor() const -> executor_type
{
  return do_get_executor();
}

///
///
auto com_io::is_open() const -> bool
{
  return do_is_open();
}

///
///
auto com_io::description() const -> std::string
{
  return do_description();
}

///
///
auto com_io::cancel() -> void
{
  do_cancel();
}

///
///
auto com_io::close() -> void
{
  do_close();
}

} // namespace arude::net
