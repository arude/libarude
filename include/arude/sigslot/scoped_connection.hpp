///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include "arude/sigslot/connection.hpp"

#include <utility>

namespace arude::sigslot
{

///
/// A connection that disconnects its slot when it goes out of scope.
///
/// \code{.cpp}
/// class view final
/// {
/// public:
///   explicit view(const model& source)
///     : changed_{source.sigs().changed.connect([this](int value) -> void { redraw(value); })}
///   {
///   }
///
/// private:
///   auto redraw(int value) -> void;
///
///   arude::sigslot::scoped_connection changed_; // Disconnects before the view is gone.
/// };
/// \endcode
///
/// \warning That is only safe where the signal is emitted on the thread that
/// destroys the view. Disconnecting does not wait for a call already running on
/// another thread, so such a call can still be inside redraw() while the view
/// is destroyed. For a receiver shared between threads, track it instead, which
/// keeps it alive until every call has returned:
///
/// \code{.cpp}
/// auto receiver = std::make_shared<renderer>(); // renderer::redraw(int) is public.
/// std::ignore = source.sigs().changed.connect(&renderer::redraw, receiver);
/// \endcode
///
/// Move-only, so exactly one object is responsible for disconnecting. It may
/// outlive the signal; disconnecting then does nothing.
///
class scoped_connection final
{
public: // Structors
  ///
  /// Default ctor, holding no connection.
  ///
  scoped_connection() = default;

  ///
  /// Ctor taking responsibility for a connection.
  /// \param held The connection to disconnect at the end of the scope.
  ///
  explicit scoped_connection(connection held) noexcept;

  ///
  /// Not copyable: only one object may be responsible for disconnecting.
  ///
  scoped_connection(const scoped_connection&) = delete;

  ///
  /// Move ctor, taking over responsibility and leaving other holding nothing.
  /// \param other The scoped_connection to move from.
  ///
  scoped_connection(scoped_connection&& other) noexcept;

  ///
  /// Dtor, disconnecting the connection held.
  ///
  ~scoped_connection();

public: // Operators
  ///
  /// Not copyable.
  ///
  auto operator=(const scoped_connection&) -> scoped_connection& = delete;

  ///
  /// Move operator, disconnecting the connection held and taking over other's.
  /// A self-move changes nothing.
  ///
  /// \param other The scoped_connection to move from, left holding nothing.
  /// \return This scoped_connection.
  ///
  auto operator=(scoped_connection&& other) noexcept -> scoped_connection&;

public: // Methods
  ///
  /// \return The connection held, for blocking it or asking about it.
  ///
  [[nodiscard]] auto get() const noexcept -> const connection&;

  ///
  /// Disconnects now rather than at the end of the scope.
  /// \return \see connection::disconnect
  ///
  auto disconnect() noexcept -> bool;

  ///
  /// Gives up responsibility without disconnecting.
  /// \return The connection held, which this no longer holds.
  ///
  [[nodiscard]] auto release() noexcept -> connection;

private: // Variables
  connection held_;
};

///
///
inline scoped_connection::scoped_connection(connection held) noexcept
  : held_{std::move(held)}
{
}

///
///
inline scoped_connection::scoped_connection(scoped_connection&& other) noexcept
  : held_{other.release()}
{
}

///
///
inline scoped_connection::~scoped_connection()
{
  held_.disconnect();
}

///
///
inline auto scoped_connection::operator=(scoped_connection&& other) noexcept -> scoped_connection&
{
  if(this != &other)
  {
    held_.disconnect();
    held_ = other.release();
  }
  return *this;
}

///
///
inline auto scoped_connection::get() const noexcept -> const connection&
{
  return held_;
}

///
///
inline auto scoped_connection::disconnect() noexcept -> bool
{
  return held_.disconnect();
}

///
///
inline auto scoped_connection::release() noexcept -> connection
{
  return std::exchange(held_, connection{});
}

} // namespace arude::sigslot
