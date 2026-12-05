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

// Only befriended here, to build a transaction; the full type is in
// arude/sqlite/database.hpp, which includes this header.
namespace arude::sqlite
{

class database;

} // namespace arude::sqlite

namespace arude::sqlite
{

///
/// A transaction on a database, made by database::begin().
///
/// Everything run on the database while it is active lands together on
/// commit(), or not at all on rollback(). One that is still active when it is
/// destroyed rolls back, so an exception thrown between begin() and commit()
/// undoes the work rather than leaving half of it:
///
/// ```cpp
/// auto work = db.begin();
/// db.execute("UPDATE account SET balance = balance - 10 WHERE id = 1");
/// db.execute("UPDATE account SET balance = balance + 10 WHERE id = 2");
/// work.commit();
/// ```
///
/// Must not outlive the database it was begun on. Moving it is fine, and a
/// moved-from transaction is inactive.
///
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): the copy members come deleted from arude::noncopyable.
class transaction final : private pimpl_owner<transaction>
{
  friend database;

public: // Typedefs
  ///
  /// The implementation, defined in src/sqlite; incomplete everywhere else.
  ///
  class impl_t;

public: // Structors / Operators
  ///
  /// Rolls back, if the transaction is still active.
  /// Never throws: a rollback that fails is ignored, and SQLite then rolls
  /// back itself when the connection closes.
  ///
  ~transaction();

  ///
  /// Takes over other's transaction; other is then inactive.
  ///
  /// \param other The transaction to move from.
  ///
  transaction(transaction&& other) noexcept;

  ///
  /// Rolls this transaction back, if it is active, and takes over other's.
  ///
  /// \param other The transaction to move from.
  /// \return This transaction.
  ///
  auto operator=(transaction&& other) noexcept -> transaction&;

public: // Accessors
  ///
  /// Reports whether the transaction is still to be committed or rolled back.
  /// \return False once commit() or rollback() has succeeded, and for a
  ///         moved-from transaction.
  ///
  [[nodiscard]] auto active() const -> bool;

public: // Methods
  ///
  /// Makes the transaction's changes permanent.
  /// If it fails, the transaction stays active, so the commit can be tried
  /// again or the transaction rolled back.
  ///
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t sqlite_error::misuse if the transaction is not
  ///         active, sqlite_error::busy if a reader holds a lock the commit
  ///         needs, or another error SQLite reports.
  ///
  auto commit(std::source_location loc = std::source_location::current()) -> void;

  ///
  /// Undoes the transaction's changes.
  ///
  /// \param loc The caller, reported by an exception.
  /// \throws exception_t sqlite_error::misuse if the transaction is not
  ///         active, or another error SQLite reports.
  ///
  auto rollback(std::source_location loc = std::source_location::current()) -> void;

private: // Structors
  ///
  /// Takes over a transaction that has begun.
  /// \param impl The transaction.
  ///
  explicit transaction(std::unique_ptr<impl_t> impl);
};

} // namespace arude::sqlite
