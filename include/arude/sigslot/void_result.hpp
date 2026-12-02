///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

namespace arude::sigslot
{

///
/// What a slot of a void signal yields to a collector.
/// A range cannot have void elements, so a collector given the results of a
/// void signal sees one of these per slot that ran. It carries nothing; only
/// how many there are means anything.
///
struct void_result final
{
  ///
  /// Every void_result equals every other.
  ///
  /// \return true.
  ///
  auto operator==(const void_result&) const -> bool = default;
};

} // namespace arude::sigslot
