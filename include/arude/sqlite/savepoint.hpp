///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/pimpl_owner.hpp"

#include <memory>
#include <source_location>

// Only befriended here, to build a savepoint; the full type is in
// arude/sqlite/database.hpp, which includes this header.
namespace arude::sqlite
{

class database;

} // namespace arude::sqlite

namespace arude::sqlite
{

///
/// A named point to return to, made by database::begin_savepoint().
///
/// Savepoints nest, inside a transaction or inside each other, which a
/// transaction cannot. Everything run on the database since the savepoint
/// began is kept on release(), or undone on rollback(); either ends it. One
/// still active when it is destroyed rolls back:
///
/// ```cpp
/// auto work = db.begin();
/// db.execute("INSERT INTO log VALUES ('kept')");
/// {
///   auto attempt = db.begin_savepoint("attempt");
///   db.execute("INSERT INTO log VALUES ('undone')");
/// } // Rolled back to "attempt"; the first insert stays.
/// work.commit();
/// ```
///
/// Outside a transaction, a savepoint begins one, and releasing the outermost
/// savepoint commits it.
///
/// Ending a savepoint ends every savepoint begun after it, as SQLite does, so
/// end the inner ones first; destroying them in scope order does. Must not
/// outlive the database it was begun on, and a moved-from savepoint is
/// inactive.
///
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): the copy members come deleted from arude::noncopyable.
class savepoint final : private pimpl_owner<savepoint>
{
  friend database;

public: // Typedefs
  ///
  /// The implementation, defined in src/sqlite; incomplete everywhere else.
  ///
  class impl_t;

public: // Structors / Operators
  ///
  /// Rolls back to the savepoint and ends it, if it is still active.
  /// Never throws: a rollback that fails is ignored.
  ///
  ~savepoint();

  ///
  /// Takes over other's savepoint; other is then inactive.
  ///
  /// \param other The savepoint to move from.
  ///
  savepoint(savepoint&& other) noexcept;

  ///
  /// Rolls this savepoint back, if it is active, and takes over other's.
  ///
  /// \param other The savepoint to move from.
  /// \return This savepoint.
  ///
  auto operator=(savepoint&& other) noexcept -> savepoint&;

public: // Accessors
  ///
  /// Reports whether the savepoint is still to be released or rolled back.
  /// \return False once release() or rollback() has succeeded, and for a
  ///         moved-from savepoint.
  ///
  [[nodiscard]] auto active() const -> bool;

public: // Methods
  ///
  /// Keeps what was done since the savepoint began, and ends it. The changes
  /// become part of the enclosing savepoint or transaction, or are committed
  /// if there is none.
  ///
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t sqlite_error::misuse if the savepoint is not active,
  ///         sqlite_error::busy if committing needs a lock a reader holds, or
  ///         another error SQLite reports. The savepoint then stays active.
  ///
  auto release(std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Undoes what was done since the savepoint began, and ends it.
  ///
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t sqlite_error::misuse if the savepoint is not active,
  ///         or another error SQLite reports.
  ///
  auto rollback(std::source_location loc = std::source_location::current()) -> void;

private: // Structors
  ///
  /// Takes over a savepoint that has begun.
  /// \param impl The savepoint.
  ///
  explicit savepoint(std::unique_ptr<impl_t> impl);
};

} // namespace arude::sqlite
