///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "test/helpers/exec_shutdown_guard.hpp"
#include "arude/exec/exec.hpp"

namespace test_helpers
{

///
///
exec_shutdown_guard::~exec_shutdown_guard() noexcept
{
  arude::exec::shutdown();
}

} // namespace test_helpers
