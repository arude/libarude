///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
/// Reads a section of a configuration at an https:// address into a struct.
///
///     arude_https_config_example https://example.com/app.toml [ca-file]
///
/// The format is the one the address's extension names, or failing that the
/// one its Content-Type does. ca-file replaces the system's certificate store
/// with one certificate, as for a server with a self-signed one.
///
/// fetch() is the part a future arude::net would provide, over the same Asio
/// and OpenSSL. Everything after it is arude::config as for a file on disk:
/// document::parse(), then get<example_struct>().
///
#include "arude/config.hpp"
#include "arude/enum.hpp" // IWYU pragma: keep
#include "arude/exception.hpp"
#include "arude/exception_report.hpp"

#include <asio.hpp> // IWYU pragma: keep
#include <asio/ssl.hpp>
#include <openssl/ssl.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{

///
/// The section this example reads, named "example" in the file:
///
///     [example]
///     version = 1
///     name = "edge"
///     port = 8443
///     peers = ["a.example.com", "b.example.com"]
///
struct example_struct
{
  static constexpr auto version = std::uint32_t{1};

  std::string name;
  std::uint16_t port = 0;
  std::vector<std::string> peers;
};

///
/// What can go wrong in fetch() that is not the network's own error.
///
enum class fetch_error : std::uint8_t
{
  invalid_url,
  bad_status,
  bad_response,
  too_large,
  unknown_format
};

using fetch_exception_t = arude::exception<fetch_error>;

///
/// The largest response read. A configuration is small, and the cap keeps a
/// hostile server from filling memory.
///
inline constexpr auto max_response = std::size_t{1024} * 1024;

///
/// An https:// address, taken apart.
///
struct url
{
  std::string host;
  std::string port = "443";
  std::string target = "/";
};

///
/// A response that came back with status 200.
///
struct response
{
  std::string content_type;
  std::string body;
};

///
/// \return text in lower case, ASCII only, as HTTP header names and media types are compared.
///
auto lower(const std::string_view text) -> std::string
{
  auto result = std::string{text};
  std::ranges::transform(
    result,
    result.begin(),
    [](const char c) -> char { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
  return result;
}

///
/// \param text An address such as https://example.com:8443/app.toml.
/// \return It, taken apart. IPv6 addresses in brackets are not handled.
/// \throws fetch_exception_t With invalid_url for anything but https://.
///
auto parse_url(std::string_view text) -> url
{
  static constexpr auto scheme = std::string_view{"https://"};
  if(!text.starts_with(scheme))
  {
    throw fetch_exception_t{std::format("'{}' is not an https:// address.", text), fetch_error::invalid_url};
  }
  text.remove_prefix(scheme.size());
  auto result = url{};
  const auto slash = text.find('/');
  auto authority = text.substr(0, slash);
  if(slash != std::string_view::npos)
  {
    result.target = std::string{text.substr(slash)};
  }
  if(const auto colon = authority.rfind(':'); colon != std::string_view::npos)
  {
    result.port = std::string{authority.substr(colon + 1)};
    authority = authority.substr(0, colon);
  }
  if(authority.empty())
  {
    throw fetch_exception_t{"The address names no host.", fetch_error::invalid_url};
  }
  result.host = std::string{authority};
  return result;
}

///
/// \param head The status line and headers of a response.
/// \param name A header name, in lower case.
/// \return The value of the first header of that name, or nothing.
///
auto header(const std::string_view head, const std::string_view name) -> std::optional<std::string_view>
{
  static constexpr auto line_end = std::string_view{"\r\n"};
  // The status line comes first and is not a header, so start after it.
  for(auto start = head.find(line_end); start != std::string_view::npos;)
  {
    start += line_end.size();
    const auto end = head.find(line_end, start);
    const auto line = head.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    if(const auto colon = line.find(':'); colon != std::string_view::npos && lower(line.substr(0, colon)) == name)
    {
      auto value = line.substr(colon + 1);
      value.remove_prefix(std::min(value.find_first_not_of(" \t"), value.size()));
      return value.substr(0, value.find_last_not_of(" \t") + 1);
    }
    start = end;
  }
  return std::nullopt;
}

///
/// Takes a response apart and checks it is complete and a success.
/// \param raw Everything the server sent.
/// \param truncated Whether the connection ended without TLS's closing message,
///        so that only Content-Length can tell a whole body from part of one.
/// \throws fetch_exception_t With bad_status or bad_response.
///
auto parse_response(std::string_view raw, const bool truncated) -> response
{
  static constexpr auto head_end = std::string_view{"\r\n\r\n"};
  const auto split = raw.find(head_end);
  if(split == std::string_view::npos)
  {
    throw fetch_exception_t{"The response has no end of headers.", fetch_error::bad_response};
  }
  const auto head = raw.substr(0, split);
  const auto body = raw.substr(split + head_end.size());
  // "HTTP/1.1 200 OK". Redirects are not followed: a configuration address
  // is expected to be the address of the configuration.
  const auto status_line = head.substr(0, head.find("\r\n"));
  if(!status_line.starts_with("HTTP/1.") || status_line.substr(status_line.find(' ') + 1, 3) != "200")
  {
    throw fetch_exception_t{std::format("The server answered '{}'.", status_line), fetch_error::bad_status};
  }
  if(const auto length = header(head, "content-length"))
  {
    auto expected = std::size_t{0};
    const auto [end, error] = std::from_chars(length->data(), length->data() + length->size(), expected);
    if(error != std::errc{} || end != length->data() + length->size() || expected != body.size())
    {
      throw fetch_exception_t{
        std::format("The body is {} bytes, not the {} its Content-Length says.", body.size(), *length),
        fetch_error::bad_response};
    }
  }
  else if(truncated)
  {
    throw fetch_exception_t{
      "The connection was cut, and with no Content-Length the body may be incomplete.", fetch_error::bad_response};
  }
  return {.content_type = std::string{header(head, "content-type").value_or("")}, .body = std::string{body}};
}

///
/// Fetches an address with a GET over TLS, the server's certificate checked
/// against the system's store, or ca_file, and against the host name.
/// \throws std::system_error For a network or TLS failure, a certificate refused included.
/// \throws fetch_exception_t As parse_response() does, and with too_large.
///
auto fetch(const url& where, const std::optional<std::filesystem::path>& ca_file) -> response
{
  auto io = asio::io_context{};
  auto tls = asio::ssl::context{asio::ssl::context::tls_client};
  // Asio checks no certificate unless told to.
  if(ca_file.has_value())
  {
    tls.load_verify_file(ca_file->string());
  }
  else
  {
    tls.set_default_verify_paths();
  }
  tls.set_verify_mode(asio::ssl::verify_peer);

  auto stream = asio::ssl::stream<asio::ip::tcp::socket>{io, tls};
  stream.set_verify_callback(asio::ssl::host_name_verification{where.host});
  // Server Name Indication, by which a server on a shared address picks the
  // certificate to present. A macro in OpenSSL, with a cast in it.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-cstyle-cast,cppcoreguidelines-pro-type-vararg)
  if(SSL_set_tlsext_host_name(stream.native_handle(), where.host.c_str()) != 1)
  {
    throw std::system_error{std::make_error_code(std::errc::invalid_argument), "Server Name Indication"};
  }

  auto resolver = asio::ip::tcp::resolver{io};
  asio::connect(stream.lowest_layer(), resolver.resolve(where.host, where.port));
  stream.handshake(asio::ssl::stream_base::client);

  // HTTP/1.0, so the body comes whole rather than in chunks, and the server
  // closes the connection after it.
  const auto request = std::format(
    "GET {} HTTP/1.0\r\nHost: {}\r\nAccept: application/toml, application/json, application/xml\r\n\r\n",
    where.target,
    where.host);
  asio::write(stream, asio::buffer(request));

  auto raw = std::string{};
  auto error = asio::error_code{};
  // One byte over the cap, to tell a response at the cap from a larger one.
  asio::read(stream, asio::dynamic_buffer(raw, max_response + 1), error);
  if(raw.size() > max_response)
  {
    throw fetch_exception_t{std::format("The response is larger than {} bytes.", max_response), fetch_error::too_large};
  }
  const auto truncated = error == asio::ssl::error::stream_truncated;
  if(error && error != asio::error::eof && !truncated)
  {
    throw std::system_error{error, "Reading the response"};
  }
  return parse_response(raw, truncated);
}

///
/// \return The format the address's extension names, or else its Content-Type.
/// \throws arude::config::exception_t With unsupported_format for an extension that names none.
/// \throws fetch_exception_t With unknown_format where neither names one.
///
auto format_of(const url& where, const std::string_view content_type) -> arude::config::file_format
{
  const auto path = std::filesystem::path{where.target.substr(0, where.target.find_first_of("?#"))};
  if(path.has_extension())
  {
    return arude::config::document::format_of(path);
  }
  const auto media_type = lower(content_type.substr(0, content_type.find(';')));
  if(media_type == "application/toml")
  {
    return arude::config::file_format::toml;
  }
  if(media_type == "application/json")
  {
    return arude::config::file_format::json;
  }
  if(media_type == "application/xml" || media_type == "text/xml")
  {
    return arude::config::file_format::xml;
  }
  throw fetch_exception_t{
    std::format("Neither the address nor the Content-Type '{}' names a format.", content_type),
    fetch_error::unknown_format};
}

} // namespace

///
///
auto main(const int argc, char* argv[]) -> int
{
  try
  {
    const auto args = std::span{argv, static_cast<std::size_t>(argc)};
    if(args.size() < 2 || args.size() > 3)
    {
      std::println(stderr, "Usage: arude_https_config_example <https-url> [<ca-file>]");
      return 2;
    }
    const auto where = parse_url(args[1]);
    const auto ca_file = args.size() == 3 ? std::optional{std::filesystem::path{args[2]}} : std::nullopt;
    const auto fetched = fetch(where, ca_file);

    // From here on it is arude::config, as for a file on disk.
    const auto file = arude::config::document::parse(fetched.body, format_of(where, fetched.content_type));
    const auto example = file.get<example_struct>("example");

    std::println("name:  {}\nport:  {}\npeers: {}", example.name, example.port, example.peers);
    return 0;
  }
  catch(...)
  {
    // The report can itself throw, out of memory or writing to stderr, and
    // nothing may leave main().
    try
    {
      std::println(stderr, "{}", arude::exception_report());
    }
    catch(...) // NOLINT(bugprone-empty-catch): There is nowhere left to report to.
    {
    }
    return 1;
  }
}
