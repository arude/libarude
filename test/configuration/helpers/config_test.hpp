///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// What the configuration tests share: the formats to run each test in, and
/// error_of(), which turns a throw into the error it carried.
///
#pragma once

#include "arude/config/config_error.hpp"
#include "arude/config/document.hpp"

#include <array>
#include <optional>
#include <string_view>

namespace config_test
{

///
/// Every format a document can be in, for GENERATE(from_range(...)).
///
inline constexpr auto all_formats =
  std::array{arude::config::file_format::toml, arude::config::file_format::json, arude::config::file_format::xml};

///
/// \param format A format.
/// \return Its name, for a test's INFO().
///
[[nodiscard]] constexpr auto name_of(const arude::config::file_format format) -> std::string_view
{
  switch(format)
  {
  case arude::config::file_format::toml: return "toml";
  case arude::config::file_format::json: return "json";
  case arude::config::file_format::xml: return "xml";
  }
  return "unknown";
}

///
/// Runs call and reports the error it threw.
/// \param call Anything callable with no arguments.
/// \return The error of the arude::config::exception_t call threw, or nothing
///         if it threw none. Any other exception propagates, and fails the test.
///
[[nodiscard]] auto error_of(const auto& call) -> std::optional<arude::config::config_error>
{
  try
  {
    call();
  }
  catch(const arude::config::exception_t& error)
  {
    return error.data();
  }
  return std::nullopt;
}

} // namespace config_test
