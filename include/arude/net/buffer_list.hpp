///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include <asio/buffer.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <span>
#include <type_traits>

namespace arude::net
{

///
/// A buffer sequence of fixed capacity, held by value.
/// It is how a buffer sequence of any type crosses a virtual function: the
/// sequence is flattened into this, and the bytes it describes stay where they
/// were. Empty buffers are left out, and buffers past the capacity are dropped,
/// which a read_some or write_some is allowed to do: it transfers at least one
/// byte, not all of them, and the composed operations that need all of them
/// call it again for the rest.
///
/// \tparam Buffer asio::const_buffer or asio::mutable_buffer.
///
template<typename Buffer>
  requires std::same_as<Buffer, asio::const_buffer> || std::same_as<Buffer, asio::mutable_buffer>
class buffer_list final
{
public: // Typedefs
  ///
  /// The buffer type, as a buffer sequence names it.
  ///
  // NOLINTNEXTLINE(readability-identifier-naming): Asio's buffer sequence requirements spell it this way.
  using value_type = Buffer;

  ///
  /// The iterator type, as a buffer sequence names it.
  ///
  // NOLINTNEXTLINE(readability-identifier-naming): Asio's buffer sequence requirements spell it this way.
  using const_iterator = const Buffer*;

public: // Constants
  ///
  /// Most buffers held.
  /// Enough for a burst of frames gathered into one write, each a header, a
  /// payload and a trailer, while keeping the whole list small enough to pass
  /// by value.
  ///
  static constexpr auto capacity = std::size_t{32};

public: // Structors
  ///
  /// Holds no buffers.
  ///
  buffer_list() = default;

  ///
  /// Holds the non-empty buffers of a sequence, up to the capacity.
  /// \param buffers Any buffer sequence whose buffers convert to Buffer.
  ///
  template<typename BufferSequence>
    requires(!std::same_as<std::remove_cvref_t<BufferSequence>, buffer_list>)
  explicit buffer_list(const BufferSequence& buffers);

public: // Methods
  ///
  /// Returns an iterator to the first buffer.
  /// \return Iterator to the first buffer.
  ///
  [[nodiscard]] auto begin() const -> const_iterator;

  ///
  /// Returns an iterator past the last buffer.
  /// \return Iterator past the last buffer.
  ///
  [[nodiscard]] auto end() const -> const_iterator;

  ///
  /// Returns the buffers held.
  /// \return The buffers, in order.
  ///
  [[nodiscard]] auto buffers() const -> std::span<const Buffer>;

  ///
  /// Returns the number of buffers held.
  /// \return Number of buffers, at most capacity.
  ///
  [[nodiscard]] auto size() const -> std::size_t;

  ///
  /// Says whether no buffer is held, which a zero-byte transfer is.
  /// \return True if no buffer is held.
  ///
  [[nodiscard]] auto empty() const -> bool;

  ///
  /// Returns the number of bytes the buffers describe.
  /// \return Total size in bytes.
  ///
  [[nodiscard]] auto bytes() const -> std::size_t;

private: // Variables
  std::array<Buffer, capacity> buffers_{};
  std::size_t size_ = 0;
};

///
///
template<typename Buffer>
  requires std::same_as<Buffer, asio::const_buffer> || std::same_as<Buffer, asio::mutable_buffer>
                                                     template<typename BufferSequence>
             requires(!std::same_as<std::remove_cvref_t<BufferSequence>, buffer_list<Buffer>>)
buffer_list<Buffer>::buffer_list(const BufferSequence& buffers)
{
  const auto last = asio::buffer_sequence_end(buffers);
  for(auto it = asio::buffer_sequence_begin(buffers); it != last && size_ < capacity; ++it)
  {
    const auto buffer = Buffer{*it};
    if(buffer.size() != 0)
    {
      buffers_.at(size_) = buffer;
      ++size_;
    }
  }
}

///
///
template<typename Buffer>
  requires std::same_as<Buffer, asio::const_buffer> || std::same_as<Buffer, asio::mutable_buffer>
auto buffer_list<Buffer>::begin() const -> const_iterator
{
  return buffers_.data();
}

///
///
template<typename Buffer>
  requires std::same_as<Buffer, asio::const_buffer> || std::same_as<Buffer, asio::mutable_buffer>
auto buffer_list<Buffer>::end() const -> const_iterator
{
  return std::next(buffers_.data(), static_cast<std::ptrdiff_t>(size_));
}

///
///
template<typename Buffer>
  requires std::same_as<Buffer, asio::const_buffer> || std::same_as<Buffer, asio::mutable_buffer>
auto buffer_list<Buffer>::buffers() const -> std::span<const Buffer>
{
  return std::span{buffers_}.first(size_);
}

///
///
template<typename Buffer>
  requires std::same_as<Buffer, asio::const_buffer> || std::same_as<Buffer, asio::mutable_buffer>
auto buffer_list<Buffer>::size() const -> std::size_t
{
  return size_;
}

///
///
template<typename Buffer>
  requires std::same_as<Buffer, asio::const_buffer> || std::same_as<Buffer, asio::mutable_buffer>
auto buffer_list<Buffer>::empty() const -> bool
{
  return size_ == 0;
}

///
///
template<typename Buffer>
  requires std::same_as<Buffer, asio::const_buffer> || std::same_as<Buffer, asio::mutable_buffer>
auto buffer_list<Buffer>::bytes() const -> std::size_t
{
  auto total = std::size_t{0};
  for(const auto& buffer : buffers())
  {
    total += buffer.size();
  }
  return total;
}

} // namespace arude::net
