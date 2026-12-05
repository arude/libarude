///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/detail/exception_base_check.hpp"

namespace arude::detail
{

// The other half of the check in arude/detail/exception_base_check.hpp:
// exactly one of the two is defined, the one matching the setting this library
// is built with.
//
// Typed rather than auto, an exception to the conventions: these define the
// header's extern const int declarations, which cannot be auto without an
// initializer, and GCC rejects a const auto definition of an extern const int
// as a conflicting declaration.
#if (defined ARUDE_EXCEPTION_RUNTIME_ERROR_BASE)
const int library_built_with_exception_runtime_error_base = 0;
#else
const int library_built_without_exception_runtime_error_base = 0;
#endif // #if (defined ARUDE_EXCEPTION_RUNTIME_ERROR_BASE)

} // namespace arude::detail
