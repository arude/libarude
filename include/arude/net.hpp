///
/// \file
/// \copyright Copyright 2026 Adrian Rudin (arude).
/// SPDX-License-Identifier: AGPL-3.0-or-later
///
/// libarude is dual licensed. See LICENSE for the AGPLv3 terms, and
/// LICENSING.md for the alternative MIT license available by arrangement.
///
#pragma once

///
/// Umbrella header for libarude's networking, built on standalone Asio.
///
/// Two layers. arude::net::com_io is a byte stream to one peer, with a
/// blocking and an asynchronous half: socket_io over TCP or a local socket,
/// and memory_io within a process. arude::net::com_prot carries messages over
/// any com_io, with priorities, deadlines, keepalives and a session that
/// survives a lost link; com_host serves it to many clients. docs/com_prot.md
/// specifies the protocol.
///
/// Not available when the build declined the networking with ARUDE_NO_NET.
///

// IWYU pragma: begin_exports
#include "arude/net/buffer_list.hpp"
#include "arude/net/com_host.hpp"
#include "arude/net/com_io.hpp"
#include "arude/net/com_prot.hpp"
#include "arude/net/com_prot_types.hpp"
#include "arude/net/memory_io.hpp"
#include "arude/net/socket_io.hpp"
// IWYU pragma: end_exports
