///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#include "arude/sqlite/transaction.hpp"

#include "arude/pimpl_owner.hpp"
#include "arude/sqlite/sqlite_error.hpp"
#include "sqlite/detail/impl.hpp"

#include <SQLiteCpp/Transaction.h>

#include <format>
#include <memory>
#include <source_location>
#include <string_view>
#include <utility>

namespace arude::sqlite
{
namespace
{

///
/// Checks that a transaction can still be ended.
///
/// \param ending The transaction.
/// \param action What is to end it, for the message.
/// \param loc The caller, reported by an exception.
/// \throws exception_t sqlite_error::misuse if it is not active.
///
auto check_active(const transaction& ending, const std::string_view action, const std::source_location loc) -> void
{
  if(!ending.active())
  {
    throw exception_t{
      std::format("arude::sqlite: {}() on a transaction that is not active.", action), sqlite_error::misuse, loc};
  }
}

} // namespace

///
///
transaction::~transaction() = default;

///
///
transaction::transaction(transaction&& other) noexcept = default;

///
///
auto transaction::operator=(transaction&& other) noexcept -> transaction& = default;

///
///
auto transaction::active() const -> bool
{
  return has_impl() && impl().active.has_value();
}

///
///
auto transaction::commit(const std::source_location loc) -> void
{
  check_active(*this, "commit", loc);
  detail::translated("cannot commit", {}, loc, [&]() -> void { impl().active->commit(); });
  impl().active.reset();
}

///
///
auto transaction::rollback(const std::source_location loc) -> void
{
  check_active(*this, "rollback", loc);
  detail::translated("cannot roll back", {}, loc, [&]() -> void { impl().active->rollback(); });
  impl().active.reset();
}

///
///
transaction::transaction(std::unique_ptr<impl_t> impl)
  : pimpl_owner{std::move(impl)}
{
}

} // namespace arude::sqlite
