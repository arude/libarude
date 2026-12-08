///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// test_helpers::log_recorder, which collects log records through the
/// callback sink, and callback_log_config(), a configuration feeding it.
///
#pragma once

#include "arude/log.hpp"
#include "arude/log_config.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace test_helpers
{

///
/// One record the callback sink was handed, copied, since the record's views
/// last only for the call.
///
struct held_record final
{
  arude::log_level level = arude::log_level::info;
  std::string channel;
  std::string message;
};

///
/// Collects every record the callback sink is handed while it lives.
///
/// Logging is global: record only while a session is live that the test
/// started, and declare the recorder before the session, so the session ends
/// first and drains into it.
///
class log_recorder final
{
public:
  ///
  /// Drops what was buffered while no session ran, then sets the callback.
  ///
  log_recorder();

  ///
  /// Clears the callback.
  ///
  ~log_recorder();

  log_recorder(const log_recorder&) = delete;
  log_recorder(log_recorder&&) = delete;
  auto operator=(const log_recorder&) -> log_recorder& = delete;
  auto operator=(log_recorder&&) -> log_recorder& = delete;

  ///
  /// \param channel A channel.
  /// \return The records on it, in arrival order.
  ///
  [[nodiscard]] auto on(std::string_view channel) const -> std::vector<held_record>;

private:
  ///
  /// What the callback writes to; shared, so the callback outlives nothing it
  /// refers to.
  ///
  struct shared_state final
  {
    std::mutex mutex;
    std::vector<held_record> records;
  };

  std::shared_ptr<shared_state> state_ = std::make_shared<shared_state>();
};

///
/// A configuration with only a callback sink, writing the bare message.
/// \param level The lowest level logged.
/// \return The configuration.
///
auto callback_log_config(arude::log_level level = arude::log_level::debug) -> arude::log_config;

} // namespace test_helpers
