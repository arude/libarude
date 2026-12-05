///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The link-time check that the library and its consumer agree on
/// ARUDE_EXCEPTION_RUNTIME_ERROR_BASE. Included by the header of every part of
/// libarude whose compiled code throws arude::exception.
///
#pragma once

namespace arude::detail
{

// Parts of libarude are compiled into the library and throw arude::exception,
// whose base class and layout ARUDE_EXCEPTION_RUNTIME_ERROR_BASE decides. A
// consumer compiled with a different setting from the library would catch
// those exceptions as a type they are not, which no compiler or linker notices
// on its own. So each setting declares a symbol of its own,
// src/detail/exception_base_check.cpp defines the one the library was built
// with, and every translation unit including this header refers to the one it
// was built with: a mismatch fails to link, naming the symbol, rather than
// failing at run time.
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

} // namespace arude::detail
