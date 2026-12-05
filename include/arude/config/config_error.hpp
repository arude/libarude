///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The error kinds arude::config reports, the exception that carries them,
/// and at_call_site() for reporting them where the caller is.
///
#pragma once

#include "arude/detail/exception_base_check.hpp" // IWYU pragma: keep, for the link-time check it makes.
#include "arude/enum.hpp" // IWYU pragma: keep, so config_error formats by name in an exception report.
#include "arude/exception.hpp"

#include <cstdint>
#include <source_location>
#include <type_traits>
#include <utility>

namespace arude::config
{

///
/// What went wrong, carried by every exception arude::config throws.
/// Formats as its own name, through arude/enum.hpp, so an exception report
/// names the error rather than calling the payload unformattable.
///
enum class config_error : std::uint8_t
{
  ///
  /// The file or the section does not exist.
  ///
  not_found,

  ///
  /// The file could not be read or written.
  ///
  io_error,

  ///
  /// The text does not parse, a section does not hold the type asked for, or a
  /// value does not fit its field.
  ///
  invalid_payload,

  ///
  /// A section has no version, a newer version than the program knows, or an
  /// older one with no upgrade path.
  ///
  invalid_version,

  ///
  /// The file extension names no supported format.
  ///
  unsupported_format,

  ///
  /// A member for the other part mode was called: a section name given to a
  /// single-part document, or none to a multi-part one.
  ///
  wrong_part_mode
};

///
/// The exception arude::config throws; data() says which error it is.
///
using exception_t = exception<config_error>;

} // namespace arude::config

namespace arude::config::detail
{

///
/// Calls call, rethrowing an exception_t it throws as one naming loc.
/// The public members of document take the caller's location, but most of
/// their errors are found deep in a backend or in reflect-cpp's parser; this
/// is what reports them at the caller's line, as a helper's exception is
/// reported. The message, the error and the stacktrace are kept.
///
/// \tparam Call A callable taking no arguments.
/// \param loc The location to report.
/// \param call What to call.
/// \return What call returns.
///
template<typename Call>
auto at_call_site(const std::source_location loc, Call&& call) -> std::invoke_result_t<Call>
{
  try
  {
    return std::forward<Call>(call)();
  }
  catch(const exception_t& error)
  {
    throw exception_t{error.str(), error.data(), loc, error.stack()};
  }
}

} // namespace arude::config::detail
