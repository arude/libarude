///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include <stdexec/execution.hpp>

#include <atomic>
#include <mutex>

namespace arude::exec
{

///
/// A stdexec::counting_scope that stops and joins itself when it is destroyed.
///
/// A counting_scope ends the process if it is destroyed while work is still
/// associated with it, so every one of them needs a join somewhere. This one
/// carries its own: its dtor requests a stop for the work in it and waits for
/// all of it to complete.
///
/// \code{.cpp}
/// {
///   auto scope = arude::exec::joining_scope{};
///   stdexec::spawn(stdexec::schedule(arude::exec::scheduler())
///                    | stdexec::then([]() noexcept { do_work(); }),
///                  scope.token());
/// } // Stopped and joined here.
/// \endcode
///
/// \note Whatever the work in the scope uses has to outlive the scope's join.
/// As a member, the scope is joined only once the class's own dtor has run and
/// the members declared after it are gone, so either declare it after
/// everything its work touches, or join it first thing in the dtor.
/// arude::exec::scope_owner does the latter.
///
/// \note Joining blocks the calling thread until the work is done. Doing it on
/// a thread the work needs, such as the only worker of the pool it runs on,
/// never finishes.
///
class joining_scope final
{
public: // Structors
  ///
  /// Default ctor.
  ///
  joining_scope() = default;

  ///
  /// Dtor, which requests a stop for the work in the scope and then joins it,
  /// unless it has already been joined. Like std::jthread's, and unlike
  /// join(), it does not wait for work that has not started.
  ///
  ~joining_scope() noexcept;

  ///
  /// The scope's tokens point at it, so it is not copied.
  ///
  joining_scope(const joining_scope&) = delete;

  ///
  /// \see joining_scope(const joining_scope&)
  ///
  joining_scope(joining_scope&&) = delete;

public: // Operators
  ///
  /// \see joining_scope(const joining_scope&)
  ///
  auto operator=(const joining_scope&) -> joining_scope& = delete;

  ///
  /// \see joining_scope(const joining_scope&)
  ///
  auto operator=(joining_scope&&) -> joining_scope& = delete;

public: // Methods
  ///
  /// The scope's token, for stdexec::spawn and its relatives.
  ///
  /// Once join() has begun the scope accepts nothing more, and stdexec::spawn
  /// drops what it is given without starting it.
  ///
  /// \return The token, valid as long as the scope is.
  ///
  [[nodiscard]] auto token() -> stdexec::counting_scope::token;

  ///
  /// Requests a stop for the work in the scope, without waiting for it.
  ///
  /// Work that has not started completes stopped without running; work that
  /// is running sees the request through its stop token. The scope still
  /// accepts new work, which starts out stopped.
  ///
  auto request_stop() -> void;

  ///
  /// Closes the scope and waits until all the work in it has completed.
  ///
  /// Like stdexec::counting_scope::join() and std::jthread::join(), it waits
  /// rather than cancels: work that has not started still runs. Call
  /// request_stop() first to have it stopped instead, which is what the dtor
  /// does. Calling it again does nothing; a call made while another is in
  /// progress waits for that one.
  ///
  auto join() noexcept -> void;

  ///
  /// Whether join() has completed.
  /// \return True once the scope has been joined.
  ///
  [[nodiscard]] auto is_joined() const -> bool;

private: // Variables
  stdexec::counting_scope scope_;
  std::once_flag join_once_;
  std::atomic<bool> joined_ = false;
};

} // namespace arude::exec
