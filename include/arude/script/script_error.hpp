///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The error kinds arude::script reports, and the exception that carries them.
///
#pragma once

#include "arude/detail/exception_base_check.hpp" // IWYU pragma: keep, for the link-time check it makes.
#include "arude/enum.hpp" // IWYU pragma: keep, so script_error formats by name in an exception report.
#include "arude/exception.hpp"

#include <cstdint>

namespace arude::script
{

///
/// What went wrong, carried by every exception arude::script throws. The
/// exception's message carries Lua's own text, with a traceback where there
/// is one. Formats as its own name, through arude/enum.hpp.
///
enum class script_error : std::uint8_t
{
  ///
  /// The chunk does not parse, or is not text: precompiled chunks are refused.
  ///
  syntax,

  ///
  /// The script raised an error, or a C++ function it called threw.
  ///
  runtime,

  ///
  /// The script asked for more memory than its context allows, or the system
  /// had none left.
  ///
  memory,

  ///
  /// A call into Lua ran for longer than its context allows.
  ///
  timeout,

  ///
  /// A virtual path breaks the rules arude::script::vfs sets, or names a
  /// mount that does not exist; or a mount name is not one a mount can have.
  ///
  invalid_path,

  ///
  /// There is no file at a virtual path, or none a script may read: a
  /// directory, or a path through a symbolic link.
  ///
  not_found,

  ///
  /// A file exists but could not be read.
  ///
  io_error,

  ///
  /// A thread that must never wait, the GUI thread, asked to wait for the core
  /// thread. It posts instead and gets its answer as a signal.
  ///
  would_block,

  ///
  /// The engine has stopped, so nothing more runs on its core thread.
  ///
  stopped,

  ///
  /// An addon's manifest does not parse, or breaks the rules
  /// parse_addon_manifest() checks.
  ///
  invalid_manifest,

  ///
  /// What was asked for is taken already: a context has an addon manager,
  /// or an addon manager has been started.
  ///
  in_use,

  ///
  /// A path names a mount scripts may only read.
  ///
  read_only,

  ///
  /// A write would take a mount past its quota.
  ///
  over_quota,

  ///
  /// A file is too large to be read or written at once, on the core thread.
  ///
  too_large,

  ///
  /// A value does not fit what it is given to: a setting's type or range.
  ///
  invalid_value,

  ///
  /// A socket could not be opened, such as the debug server's on a port that
  /// is taken.
  ///
  network
};

///
/// The exception arude::script throws; data() says which error it is.
///
using exception_t = exception<script_error>;

} // namespace arude::script
