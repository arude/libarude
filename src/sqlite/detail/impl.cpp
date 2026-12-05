///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "sqlite/detail/impl.hpp"

#include "arude/sqlite/database.hpp"
#include "arude/sqlite/sqlite_error.hpp"
#include "arude/sqlite/statement.hpp"

#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Exception.h>
#include <SQLiteCpp/Statement.h>

#include <sqlite3.h>

#include <filesystem>
#include <format>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

namespace arude::sqlite
{

///
///
database::impl_t::impl_t(SQLite::Database&& open, std::filesystem::path from)
  : connection{std::move(open)}
  , path{std::move(from)}
{
}

///
///
statement::impl_t::impl_t(SQLite::Statement&& prepared)
  : compiled{std::move(prepared)}
{
}

} // namespace arude::sqlite

namespace arude::sqlite::detail
{

///
///
auto error_of(const int code) -> sqlite_error
{
  // SQLiteCpp reports what it finds wrong itself, such as a statement that
  // returns rows given to exec(), with no SQLite code at all.
  if(code < 0)
  {
    return sqlite_error::misuse;
  }

  // The low byte of an extended result code is its primary code. The code is
  // not negative here, so the remainder is that byte, without a bit operation
  // on a signed int.
  static constexpr auto primary_codes = 256;
  switch(code % primary_codes)
  {
  case SQLITE_CANTOPEN:
  case SQLITE_NOTADB:
  case SQLITE_PERM: return sqlite_error::cannot_open;
  case SQLITE_BUSY:
  case SQLITE_LOCKED: return sqlite_error::busy;
  case SQLITE_READONLY: return sqlite_error::read_only;
  case SQLITE_CONSTRAINT: return sqlite_error::constraint;
  case SQLITE_ERROR: return sqlite_error::invalid_sql;
  case SQLITE_IOERR:
  case SQLITE_FULL:
  case SQLITE_CORRUPT: return sqlite_error::io_error;
  case SQLITE_MISMATCH: return sqlite_error::type_mismatch;
  case SQLITE_RANGE:
  case SQLITE_TOOBIG: return sqlite_error::out_of_range;
  case SQLITE_MISUSE: return sqlite_error::misuse;
  default: return sqlite_error::other;
  }
}

///
///
auto rethrow(
  const SQLite::Exception& error,
  const std::string_view action,
  const std::string_view subject,
  const std::source_location loc) -> void
{
  // Classified by the primary code, which SQLiteCpp always sets. The extended
  // one says more, so the message gives it where there is one: SQLiteCpp
  // leaves it at -1 for an error it raised itself.
  const auto code = error.getExtendedErrorCode() >= 0 ? error.getExtendedErrorCode() : error.getErrorCode();
  const auto on = subject.empty() ? std::string{} : std::format(" '{}'", subject);
  throw exception_t{
    std::format("arude::sqlite: {}{}: {} (code {})", action, on, error.what(), code),
    error_of(error.getErrorCode()),
    loc};
}

} // namespace arude::sqlite::detail
