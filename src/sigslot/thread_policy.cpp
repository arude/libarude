///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "arude/sigslot/thread_policy.hpp"

namespace arude::sigslot::detail
{

// The other half of the check in arude/sigslot/thread_policy.hpp: exactly one
// of the two is defined, the one matching the setting this library is built
// with.
#if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)
extern "C" const int arude_sigslot_built_with_single_thread_default = 0;
#else
extern "C" const int arude_sigslot_built_without_single_thread_default = 0;
#endif // #if (defined ARUDE_SIGSLOT_SINGLE_THREAD_DEFAULT)

} // namespace arude::sigslot::detail
