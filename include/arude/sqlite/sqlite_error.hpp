///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// The error kinds arude::sqlite reports, and the exception that carries them.
///
#pragma once

#include "arude/detail/exception_base_check.hpp" // IWYU pragma: keep, for the link-time check it makes.
#include "arude/enum.hpp" // IWYU pragma: keep, so sqlite_error formats by name in an exception report.
#include "arude/exception.hpp"

#include <cstdint>

namespace arude::sqlite
{

///
/// What went wrong, carried by every exception arude::sqlite throws.
/// SQLite's own result codes are folded into these, and the exception's
/// message keeps SQLite's text and its extended result code. Formats as its
/// own name, through arude/enum.hpp.
///
enum class sqlite_error : std::uint8_t
{
  ///
  /// The database could not be opened: the file is missing and was not to be
  /// created, its directory does not exist, or it is not a database.
  ///
  cannot_open,

  ///
  /// The database is locked by another connection, and stayed locked for
  /// longer than the busy timeout.
  ///
  busy,

  ///
  /// A write to a database opened read-only, or to a file that cannot be
  /// written.
  ///
  read_only,

  ///
  /// A constraint failed: UNIQUE, NOT NULL, CHECK, a primary key, or a foreign
  /// key where those are enforced.
  ///
  constraint,

  ///
  /// SQLite rejected the SQL: a syntax error, or a table or column that does
  /// not exist.
  ///
  invalid_sql,

  ///
  /// The file could not be read or written, the disk is full, or the database
  /// is corrupt.
  ///
  io_error,

  ///
  /// A column was read as a type its value does not have, or a row was read
  /// into a different number of columns than the statement returns.
  ///
  type_mismatch,

  ///
  /// A NULL column was read as a type that cannot hold NULL; read it as a
  /// std::optional instead.
  ///
  null_value,

  ///
  /// A value does not fit where it goes, or an index or a parameter name does
  /// not exist.
  ///
  out_of_range,

  ///
  /// The interface was used out of order: a column read with no row, a
  /// statement that returns rows given to execute(), a finished statement
  /// stepped without a reset(), or a transaction ended twice.
  ///
  misuse,

  ///
  /// Any other failure SQLite reports.
  ///
  other
};

///
/// The exception arude::sqlite throws; data() says which error it is.
///
using exception_t = exception<sqlite_error>;

} // namespace arude::sqlite
