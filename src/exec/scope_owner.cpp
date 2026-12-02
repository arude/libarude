///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The out-of-line reporting behind arude::exec::scope_owner, kept here so the
/// header need not include the logging machinery.
///

#include "arude/exec/scope_owner.hpp"
#include "arude/exception_report.hpp"
#include "arude/log.hpp"

#include <cstdio> // IWYU pragma: keep; stderr, which include-cleaner does not credit to it.
#include <exception>
#include <print>
#include <string_view>

namespace arude::exec::detail
{

///
///
auto report_queued_error(const std::string_view owner, const std::exception_ptr& error) noexcept -> void
{
  try
  {
    ARUDE_LOGE("arude.exec", "Work queued by {} failed: {}", owner, exception_report(error));
  }
  catch(...) // NOLINT(bugprone-empty-catch): nothing left to report through; dropped, as documented.
  {
  }
}

///
///
auto report_queued_error(const std::string_view owner) noexcept -> void
{
  try
  {
    ARUDE_LOGE("arude.exec", "Work queued by {} failed with an error that is not an exception.", owner);
  }
  catch(...) // NOLINT(bugprone-empty-catch): as above.
  {
  }
}

///
///
auto unjoined_scope_owner(const std::string_view owner) noexcept -> void
{
  // Straight to stderr rather than through the log, whose back end is
  // asynchronous and would not get the chance to write it.
  try
  {
    std::println(
      stderr,
      "arude: exec::scope_owner: {} was destroyed without calling join_queued_work() first in its dtor; "
      "its queued work may outlive the members it uses. Terminating.",
      owner);
  }
  catch(...) // NOLINT(bugprone-empty-catch): terminating regardless.
  {
  }
  std::terminate();
}

} // namespace arude::exec::detail
