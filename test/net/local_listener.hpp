///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

#include <asio/detail/config.hpp>

#if (defined ASIO_HAS_LOCAL_SOCKETS)
  #include <asio/local/stream_protocol.hpp>
#endif // #if (defined ASIO_HAS_LOCAL_SOCKETS)

#include <filesystem>
#include <system_error>

namespace test_helpers
{

#if (defined ASIO_HAS_LOCAL_SOCKETS)
///
/// Opens an acceptor and makes it listen on a socket path.
/// Asio compiles local sockets in on Windows, but whether one can be bound
/// there depends on the Windows build and on the filesystem the path is on.
/// The error lets a test skip where the platform refuses, rather than fail.
///
/// \param acceptor Acceptor to open; closed again if this fails.
/// \param path Socket path to bind.
/// \return The error, or none if the acceptor is listening.
///
auto listen_local(asio::local::stream_protocol::acceptor& acceptor, const std::filesystem::path& path)
  -> std::error_code;
#endif // #if (defined ASIO_HAS_LOCAL_SOCKETS)

} // namespace test_helpers
