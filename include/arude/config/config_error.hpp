///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The error kinds arude::config reports, the exception that carries them,
/// at_call_site() for reporting them where the caller is, and the link-time
/// check that the library and its consumer agree on that exception's base
/// class.
///
#pragma once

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

namespace arude::config::detail
{

// The configuration support is compiled into the library and throws
// arude::exception, whose base class and layout ARUDE_EXCEPTION_RUNTIME_ERROR_BASE
// decides. A consumer compiled with a different setting from the library would
// catch those exceptions as a type they are not, which no compiler or linker
// notices on its own. So each setting declares a symbol of its own,
// src/config/config_error.cpp defines the one the library was built with, and
// every translation unit including this header refers to the one it was built
// with: a mismatch fails to link, naming the symbol, rather than failing at run
// time.
//
// MSVC has no attribute that keeps an unread variable, so there the check is
// detect_mismatch instead, which the linker compares across every object file
// it links and reports by name. The symbol is declared regardless and unused.
//
// Elsewhere the two references are named after their setting rather than
// sharing one name. An inline variable is a COMDAT, and with one name the
// linker keeps whichever translation unit's copy it meets first and discards
// the rest, reference and all: a mismatch would then link or not depending on
// the order of the objects on the command line. One name with two
// initialisers would also break the one-definition rule.

#if (defined ARUDE_EXCEPTION_RUNTIME_ERROR_BASE)

///
/// Defined by the library only when it was built with ARUDE_EXCEPTION_RUNTIME_ERROR_BASE.
///
extern const int library_built_with_exception_runtime_error_base;

  #if (defined _MSC_VER)
    #pragma detect_mismatch("arude_exception_runtime_error_base", "defined")
  #else

///
/// Refers to the library's definition, so a library built otherwise fails to link.
/// Emitted although nothing reads it, which is what makes the reference.
///
[[maybe_unused, gnu::used, gnu::retain]] inline constexpr auto exception_base_check_with =
  &library_built_with_exception_runtime_error_base;

  #endif // #if (defined _MSC_VER)

#else

///
/// Defined by the library only when it was built without ARUDE_EXCEPTION_RUNTIME_ERROR_BASE.
///
extern const int library_built_without_exception_runtime_error_base;

  #if (defined _MSC_VER)
    #pragma detect_mismatch("arude_exception_runtime_error_base", "undefined")
  #else

///
/// Refers to the library's definition, so a library built otherwise fails to link.
/// Emitted although nothing reads it, which is what makes the reference.
///
[[maybe_unused, gnu::used, gnu::retain]] inline constexpr auto exception_base_check_without =
  &library_built_without_exception_runtime_error_base;

  #endif // #if (defined _MSC_VER)

#endif // #if (defined ARUDE_EXCEPTION_RUNTIME_ERROR_BASE)

} // namespace arude::config::detail
