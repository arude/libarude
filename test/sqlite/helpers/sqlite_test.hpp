///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// What the SQLite tests share: error_of(), which turns a throw into the error
/// it carried, and caught(), which hands back the exception itself.
///
#pragma once

#include "arude/sqlite/sqlite_error.hpp"

#include <optional>

namespace sqlite_test
{

///
/// Runs call and reports the error it threw.
/// \param call Anything callable with no arguments.
/// \return The error of the arude::sqlite::exception_t call threw, or nothing
///         if it threw none. Any other exception propagates, and fails the test.
///
[[nodiscard]] auto error_of(const auto& call) -> std::optional<arude::sqlite::sqlite_error>
{
  try
  {
    call();
  }
  catch(const arude::sqlite::exception_t& error)
  {
    return error.data();
  }
  return std::nullopt;
}

///
/// Runs call and hands back the exception it threw.
/// \param call Anything callable with no arguments.
/// \return The arude::sqlite::exception_t call threw, or nothing if it threw
///         none. Any other exception propagates, and fails the test.
///
[[nodiscard]] auto caught(const auto& call) -> std::optional<arude::sqlite::exception_t>
{
  try
  {
    call();
  }
  catch(const arude::sqlite::exception_t& error)
  {
    return error;
  }
  return std::nullopt;
}

} // namespace sqlite_test
