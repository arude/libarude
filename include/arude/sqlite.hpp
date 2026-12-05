///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

///
/// Umbrella header for libarude's SQLite wrapper.
///
/// Include this one rather than the headers below. Only there when the library
/// was built with ARUDE_ENABLE_SQLITE, which is off by default; the build then
/// defines the macro of the same name for its consumers.
///
/// An arude::sqlite::database is one connection. SQL without parameters runs
/// through execute(); anything else is prepared into a statement, whose
/// parameters bind and whose columns read as checked C++ types, and a
/// transaction rolls back unless it was committed:
///
/// ```cpp
/// auto db = arude::sqlite::database::open("app.db");
/// db.execute("CREATE TABLE IF NOT EXISTS person (name TEXT NOT NULL, age INTEGER)");
///
/// auto work = db.begin();
/// db.prepare("INSERT INTO person VALUES (?, ?)").bind(1, "Ada").bind(2, 36).execute();
/// work.commit();
///
/// auto query = db.prepare("SELECT name, age FROM person WHERE age >= ?");
/// query.bind(1, 18);
/// while(query.step())
/// {
///   const auto [name, age] = query.row<std::string, std::optional<int>>();
/// }
/// ```
///
/// Built on SQLiteCpp, with the SQLite it bundles compiled into libarude.
/// Neither is visible in a header, and every error arrives as
/// arude::sqlite::exception_t.
///

// IWYU pragma: begin_exports
#include "arude/sqlite/database.hpp"
#include "arude/sqlite/savepoint.hpp"
#include "arude/sqlite/sqlite_error.hpp"
#include "arude/sqlite/statement.hpp"
#include "arude/sqlite/transaction.hpp"
// IWYU pragma: end_exports

///
/// SQLite databases, the statements prepared on them, and their transactions
/// and savepoints.
/// Documented here so Doxygen produces a namespace index; without it the API
/// is only reachable through the per-file pages.
///
namespace arude::sqlite
{

}
