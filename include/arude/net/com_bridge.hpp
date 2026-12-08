///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// arude::net::com_bridge, with the impairments it applies, its configuration,
/// statistics and signals, and the bridged_pair it makes.
///
#pragma once

#include "arude/net/com_io.hpp"
#include "arude/net/memory_io.hpp"
#include "arude/signal_owner.hpp"
#include "arude/sigslot/sig.hpp"

#include <asio/any_io_executor.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <source_location>
#include <span>
#include <system_error>

namespace arude::net::detail
{

// The engine, defined in src/net/com_bridge.cpp, shared with the asynchronous
// operations it starts.
class bridge_core;

} // namespace arude::net::detail

namespace arude::net
{

// Returned by com_bridge::make_pair(), and defined after the class, whose
// complete type it holds.
struct bridged_pair;

} // namespace arude::net

namespace arude::net
{

///
/// Which way bytes cross a bridge.
///
enum class bridge_direction : std::uint8_t
{
  first_to_second, ///< From the first end to the second.
  second_to_first  ///< From the second end to the first.
};

///
/// What a bridge does with the bytes of one direction.
///
enum class bridge_flow : std::uint8_t
{
  pass, ///< Forwards them, with the direction's impairment.
  hold, ///< Keeps them until the flow passes again; a sender blocks once the bridge is full, as on a stalled link.
  drop  ///< Discards them, and what was held; the sender notices nothing, as with a pulled cable.
};

///
/// How a bridge makes one direction worse than a perfect wire. Everything
/// keeps the order of the bytes: a stream is never reordered.
///
struct link_impairment final
{
  ///
  /// Time every byte spends crossing, as on a long line.
  ///
  std::chrono::microseconds latency{0};

  ///
  /// Most extra time, uniformly random, added to the latency of each piece.
  ///
  std::chrono::microseconds jitter{0};

  ///
  /// Rate bytes cross at; zero for no limit. A UART at 115200 baud with eight
  /// data bits, no parity and one stop bit carries 11520.
  ///
  std::uint64_t bytes_per_second = 0;

  ///
  /// Most bytes handed on in one piece; zero for as many as were read. A small
  /// value makes the far end read a message in fragments, as a serial line
  /// or USB packets would deliver it.
  ///
  std::size_t max_chunk = 0;

  ///
  /// Chance, from 0 to 1, that a byte arrives with one bit flipped. Tests that
  /// checksums catch what a noisy line does.
  ///
  double byte_error_rate = 0.0;
};

///
/// How a com_bridge behaves.
///
struct com_bridge_config final
{
  ///
  /// Impairment of the bytes from the first end to the second.
  ///
  link_impairment first_to_second{};

  ///
  /// Impairment of the bytes from the second end to the first.
  ///
  link_impairment second_to_first{};

  ///
  /// Bytes a direction holds before it stops reading and the sender has to
  /// wait; one read more may come on top.
  ///
  std::size_t max_in_flight = std::size_t{64} * 1024;

  ///
  /// Seed of the jitter and the bit errors, so that a run repeats.
  ///
  std::uint64_t seed = 0;
};

///
/// What a bridge did with the bytes of one direction.
///
struct bridge_stats final
{
  std::uint64_t bytes_forwarded = 0; ///< Bytes handed to the far end.
  std::uint64_t bytes_dropped = 0;   ///< Bytes discarded by bridge_flow::drop.
  std::uint64_t bytes_corrupted = 0; ///< Bytes forwarded with a bit flipped.
  std::size_t bytes_in_flight = 0;   ///< Bytes read and not yet handed on.
};

///
/// The signals a com_bridge emits, on its strand, one at a time. A slot must
/// not block, since the bridge waits for it.
///
struct com_bridge_signals final
{
  ///
  /// Bytes are about to be handed to the far end, as it will get them, bit
  /// errors included. The span lasts only for the call. For a log or a capture
  /// of the traffic.
  ///
  sigslot::sig<void(bridge_direction, std::span<const std::byte>)> on_data;

  ///
  /// The bridge closed both ends: asio::error::operation_aborted when it was
  /// told to, or the error an end failed with, asio::error::eof included.
  ///
  sigslot::sig<void(const std::error_code&)> on_closed;
};

///
/// Forwards bytes between two transports in both directions, impairing them
/// on the way, for tests and simulation.
///
/// Put it between a client and a host, or between a program and a simulated
/// device, and the link can be made slow, noisy, fragmented, stalled or cut
/// while both sides run unchanged. on_data sees every byte that crosses.
///
/// \code{.cpp}
/// auto [client_end, host_end, bridge] = arude::net::com_bridge::make_pair(
///   context.get_executor(), {.first_to_second = {.latency = 20ms, .bytes_per_second = 11520}});
/// client.connect(std::move(client_end));
/// host.host(std::move(host_end));
/// // Later, pull the cable in both directions:
/// bridge->flow(arude::net::bridge_direction::first_to_second, arude::net::bridge_flow::drop);
/// bridge->flow(arude::net::bridge_direction::second_to_first, arude::net::bridge_flow::drop);
/// \endcode
///
/// The ends may be any com_io, a socket_io included, so a bridge also serves as
/// a proxy that watches or disturbs real traffic. A transport has no half
/// close, so when one end reports the end of its stream or an error, the
/// bridge hands on what it holds in that direction and closes both.
///
/// Everything runs on a strand over the executor given. Every method may be
/// called from any thread.
///
class com_bridge final : public signal_owner<com_bridge_signals>
{
public: // Typedefs
  ///
  /// Executor everything runs on.
  ///
  using executor_t = asio::any_io_executor;

public: // Structors
  ///
  /// Takes the two ends; nothing moves until start().
  /// \param executor Executor the bridge runs on.
  /// \param first The first end.
  /// \param second The second end.
  /// \param config Impairments and limits.
  /// \param loc Call site, reported by the exception; leave defaulted.
  /// \throws arude::exception If an end is null.
  ///
  com_bridge(
    const executor_t& executor,
    std::unique_ptr<com_io> first,
    std::unique_ptr<com_io> second,
    const com_bridge_config& config = {},
    std::source_location loc = std::source_location::current());

  ///
  /// Closes both ends. No signal of this bridge runs after this returns.
  ///
  ~com_bridge() noexcept;

  com_bridge(const com_bridge&) = delete;
  com_bridge(com_bridge&&) = delete;

public: // Operators
  auto operator=(const com_bridge&) -> com_bridge& = delete;
  auto operator=(com_bridge&&) -> com_bridge& = delete;

public: // Methods
  ///
  /// Makes two in-memory ends joined by a started bridge.
  /// \param executor Executor of the ends and the bridge.
  /// \param config Impairments and limits.
  /// \param capacity Bytes each in-memory link holds before a writer has to wait.
  /// \return The ends and the bridge.
  ///
  [[nodiscard]] static auto make_pair(
    const executor_t& executor,
    const com_bridge_config& config = {},
    std::size_t capacity = memory_io::default_capacity) -> bridged_pair;

  ///
  /// Starts forwarding. Connect the signals first, so they see every byte.
  /// Starting twice, or after closing, does nothing.
  ///
  auto start() -> void;

  ///
  /// Changes a direction's impairment, for the bytes read from now on.
  /// \param direction The direction.
  /// \param impairment The impairment.
  ///
  auto impairment(bridge_direction direction, const link_impairment& impairment) -> void;

  ///
  /// Changes what a direction does with its bytes.
  /// \param direction The direction.
  /// \param flow What to do.
  ///
  auto flow(bridge_direction direction, bridge_flow flow) -> void;

  ///
  /// Closes both ends at once, discarding what is in flight.
  /// Closing twice does nothing.
  ///
  auto close() -> void;

  ///
  /// Returns what the bridge did with one direction's bytes so far.
  /// \param direction The direction.
  /// \return The statistics.
  ///
  [[nodiscard]] auto stats(bridge_direction direction) const -> bridge_stats;

private: // Variables
  std::shared_ptr<detail::bridge_core> core_;
};

///
/// Two ends whose bytes cross a bridge, from com_bridge::make_pair().
///
struct bridged_pair final
{
  std::unique_ptr<memory_io> first;   ///< The first end.
  std::unique_ptr<memory_io> second;  ///< The second end.
  std::unique_ptr<com_bridge> bridge; ///< The bridge between them, started.
};

} // namespace arude::net
