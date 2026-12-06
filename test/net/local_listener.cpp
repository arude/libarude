///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///

#include "test/net/local_listener.hpp"

#include <asio/detail/config.hpp>

#if (defined ASIO_HAS_LOCAL_SOCKETS)
  #include <asio/local/stream_protocol.hpp>
  #include <asio/socket_base.hpp>
#endif // #if (defined ASIO_HAS_LOCAL_SOCKETS)

#include <filesystem>
#include <system_error>

namespace test_helpers
{

#if (defined ASIO_HAS_LOCAL_SOCKETS)
///
///
auto listen_local(asio::local::stream_protocol::acceptor& acceptor, const std::filesystem::path& path)
  -> std::error_code
{
  auto ec = std::error_code{};
  acceptor.open(asio::local::stream_protocol{}, ec);
  if(!ec)
  {
    acceptor.bind(asio::local::stream_protocol::endpoint{path.string()}, ec);
  }
  if(!ec)
  {
    acceptor.listen(asio::socket_base::max_listen_connections, ec);
  }
  if(ec)
  {
    auto ignored = std::error_code{};
    acceptor.close(ignored);
  }
  return ec;
}
#endif // #if (defined ASIO_HAS_LOCAL_SOCKETS)

} // namespace test_helpers
