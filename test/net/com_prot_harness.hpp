///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// What the com_prot tests share: a recorder for everything a com_prot
/// reports, waiting on a condition while an io_context runs, message bodies
/// that carry a number, and a raw peer that speaks the wire format by hand
/// through the blocking half of com_io.
///
#pragma once

#include "arude/net/com_io.hpp"
#include "arude/net/com_prot.hpp"
#include "arude/net/com_prot_types.hpp"
#include "arude/net/detail/com_frame.hpp"

#include <asio/io_context.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <vector>

namespace com_prot_test
{

///
/// Everything a com_prot reported, in order; safe to read from another thread.
///
class recorder final
{
public: // Structors
  ///
  /// Connects to every signal of a com_prot, and takes messages of the given ids.
  /// \param prot The com_prot to watch; must outlive this.
  /// \param ids Message ids to install a recording handler for.
  ///
  recorder(arude::net::com_prot& prot, std::initializer_list<arude::net::message_id_t> ids);

public: // Methods
  [[nodiscard]] auto states() const -> std::vector<arude::net::com_state>;
  [[nodiscard]] auto connected() const -> std::vector<bool>;
  [[nodiscard]] auto closed() const -> std::vector<arude::net::close_info>;
  [[nodiscard]] auto dropped() const -> std::vector<arude::net::dropped_message>;
  [[nodiscard]] auto messages() const -> std::vector<arude::net::received_message>;
  [[nodiscard]] auto message_count() const -> std::size_t;

  ///
  /// Numbers carried by the messages received, in order; see numbered().
  ///
  [[nodiscard]] auto numbers() const -> std::vector<std::uint32_t>;

private: // Variables
  mutable std::mutex mutex_;
  std::vector<arude::net::com_state> states_;
  std::vector<bool> connected_;
  std::vector<arude::net::close_info> closed_;
  std::vector<arude::net::dropped_message> dropped_;
  std::vector<arude::net::received_message> messages_;
};

///
/// Runs a context on this thread until a condition holds or time runs out.
/// \return Whether the condition held.
///
auto run_until(
  asio::io_context& context,
  const std::function<bool()>& condition,
  std::chrono::milliseconds timeout = std::chrono::seconds{5}) -> bool;

///
/// Waits, without running anything, until a condition holds or time runs out.
/// For a context running on another thread.
/// \return Whether the condition held.
///
auto wait_until(const std::function<bool()>& condition, std::chrono::milliseconds timeout = std::chrono::seconds{5})
  -> bool;

///
/// A body of a given size whose first four bytes carry a number.
///
auto numbered(std::uint32_t number, std::size_t size = 4) -> std::vector<std::byte>;

///
/// Reads the number from a body made by numbered().
///
auto number_of(std::span<const std::byte> body) -> std::uint32_t;

///
/// A body of a given size filled with a pattern derived from a seed, to check content.
///
auto patterned(std::size_t size, std::uint8_t seed) -> std::vector<std::byte>;

///
/// A transport whose own side can die while the far end never notices, as when
/// a cable is pulled. Until then it passes everything to the transport it wraps.
///
class cuttable_io final : public arude::net::com_io
{
public: // Structors
  ///
  /// Wraps a transport.
  ///
  explicit cuttable_io(std::unique_ptr<arude::net::com_io> inner);

  ~cuttable_io() noexcept override;
  cuttable_io(const cuttable_io&) = delete;
  cuttable_io(cuttable_io&&) = delete;
  auto operator=(const cuttable_io&) -> cuttable_io& = delete;
  auto operator=(cuttable_io&&) -> cuttable_io& = delete;

public: // Methods
  ///
  /// Kills this side: what waits fails with connection_reset, and so does
  /// everything after. The wrapped transport stays open, so the far end hears nothing.
  ///
  auto cut() -> void;

private: // Overrides
  [[nodiscard]] auto do_get_executor() const -> executor_type override;
  [[nodiscard]] auto do_is_open() const -> bool override;
  [[nodiscard]] auto do_description() const -> std::string override;
  auto do_read_some(const mutable_buffers_t& buffers, std::error_code& ec) -> std::size_t override;
  auto do_write_some(const const_buffers_t& buffers, std::error_code& ec) -> std::size_t override;
  auto do_async_read_some(const mutable_buffers_t& buffers, completion_handler_t handler) -> void override;
  auto do_async_write_some(const const_buffers_t& buffers, completion_handler_t handler) -> void override;
  auto do_cancel() -> void override;
  auto do_close() -> void override;

private: // Methods
  ///
  /// Wraps a handler so that it reports connection_reset once this side is cut.
  ///
  auto guarded(completion_handler_t handler) -> completion_handler_t;

private: // Variables
  std::shared_ptr<arude::net::com_io> inner_;
  std::shared_ptr<std::atomic<bool>> cut_ = std::make_shared<std::atomic<bool>>(false);
  bool closed_ = false;
};

///
/// One frame as the raw peer read it.
///
struct raw_frame final
{
  arude::net::detail::frame_header header;
  std::vector<std::byte> payload;
};

///
/// A peer that speaks the wire format by hand, with the blocking half of a com_io.
/// The com_prot under test runs on a context on another thread.
///
class raw_peer final
{
public: // Structors
  ///
  /// Takes the raw end of a link.
  ///
  explicit raw_peer(arude::net::com_io& io);

public: // Methods
  ///
  /// Reads the next frame, blocking.
  /// \return The frame, or nothing once the stream ends.
  ///
  auto read_frame() -> std::optional<raw_frame>;

  ///
  /// Reads frames until one is a control frame of the given type; others are skipped.
  /// \return The frame, or nothing once the stream ends.
  ///
  auto read_control(arude::net::detail::control_type type) -> std::optional<raw_frame>;

  ///
  /// Writes bytes, blocking.
  ///
  auto write(std::span<const std::byte> bytes) -> void;

  ///
  /// Writes a DATA frame.
  /// \param header Header fields; length is filled in.
  /// \param payload Everything after the header.
  ///
  auto write_data(arude::net::detail::frame_header header, std::span<const std::byte> payload) -> void;

  ///
  /// Answers a client's HELLO as a host would, with no capabilities.
  /// \return The HELLO it answered.
  ///
  auto accept_client(std::uint32_t capabilities = 0) -> std::optional<arude::net::detail::hello_frame>;

  ///
  /// Opens a session as a client would, with no capabilities.
  /// \return The HELLO_ACK it got.
  ///
  auto connect_to_host(std::uint8_t version = arude::net::detail::protocol_version)
    -> std::optional<arude::net::detail::hello_ack_frame>;

private: // Variables
  arude::net::com_io* io_;
  std::vector<std::byte> buffer_;
};

} // namespace com_prot_test
