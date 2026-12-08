# com_prot wire protocol, version 1

`arude::net::com_prot` carries messages between two peers over any
`arude::net::com_io`: TCP, a local socket, an in-memory pair, and later a
serial line or USB. This document is the protocol; the class documentation
covers the API.

The design aims:

- **Messages, not bytes.** A message is an id (0–1023), a channel (0–7) and a
  body of any length up to a negotiated limit. Bodies are opaque; an RPC layer
  goes on top.
- **Priorities without head-of-line blocking.** Messages are cut into frames,
  and the sender interleaves channels by priority at every frame boundary.
- **Survive a lost link.** With the `resume` capability a session outlives its
  transport: the client reconnects within a grace period, both sides replay
  what the other has not acknowledged, and nothing is lost or delivered twice.
- **Detect a dead link.** Keepalives find a silent peer in a few seconds rather
  than the quarter of an hour TCP takes.
- **Cheap.** 7 bytes of header per frame, cumulative acknowledgements, no
  broker, no text encoding.

## Roles

The **client** opens a session; the **host** accepts it. Each side's role is
fixed for the session, and only the client reconnects. Otherwise the protocol
is symmetric: both sides send messages, acknowledgements and keepalives.

## Byte order and integers

Every multi-byte integer is little endian and unaligned. `u8`, `u16`, `u32`
and `u64` are unsigned integers of that many bits.

## Frame header

Every frame starts with a 7-byte header:

| Bytes | Bits | Field | Meaning |
|---|---|---|---|
| 0–1 | 0–14 | `length` | Whole frame, header included: 7 to 32767 |
| 0–1 | 15 | `C` | 0 for a DATA frame, 1 for a control frame |
| 2–3 | 0–9 | `id` | DATA: message id. Control: control type |
| 2–3 | 10 | `LAST` | Last frame of its message; always 1 on a control frame |
| 2–3 | 11–13 | `channel` | DATA: channel. Control: 0 |
| 2–3 | 14 | `Z` | Reserved for compression; 0 in version 1 |
| 2–3 | 15 | `TTL` | First frame of a message only: a `ttl_ms:u32` precedes the payload |
| 4–5 | 0–15 | `seq` | See below |
| 6 | 0–7 | `crc8` | CRC-8/AUTOSAR (poly 0x2F, init 0xFF, xorout 0xFF) over bytes 0–5 |

The header CRC catches a framing desynchronisation at once, and rejects a peer
that is not speaking com_prot at all. It does not replace the transport's own
integrity checks.

### Sequence numbers

Each side counts the DATA frames it sends, `tx_frames`, and the DATA frames it
receives, `rx_frames`. Both are `u32`, start at 0 for a new session, and wrap.
Comparisons use serial-number arithmetic.

- A DATA frame's `seq` is the low 16 bits of the sender's `tx_frames` before
  it is counted. The receiver requires it to equal the low 16 bits of its own
  `rx_frames`.
- A control frame's `seq` is the low 16 bits of the sender's `tx_frames` at the
  time it is sent, which the receiver checks the same way. A transport keeps
  order, so the receiver has seen exactly the DATA frames that preceded it.
- HELLO and HELLO_ACK carry `seq` 0, and it is not checked.

## DATA frames

A message is sent as one or more DATA frames on its channel, all carrying its
id. The first frame of a message is the first DATA frame on that channel after
a `LAST` on the same channel, or the first on the channel in the session.

```
single frame:  [header][ttl_ms?][payload][crc32c?]
first frame:   [header][ttl_ms?][payload]
middle frame:  [header][payload]
last frame:    [header][payload][crc32c?]
```

- `ttl_ms` is present when `TTL` is set, which is allowed on a first frame only.
- `crc32c` is present on the last frame when the `body_crc` capability was
  agreed: CRC-32C (Castagnoli) of the whole message body.
- A sender never sends an empty middle or last frame. A continuation frame with
  `LAST` set and no payload at all (`length` 7) therefore means *abort*: the
  receiver discards the partial message on that channel.
- An empty message is one frame of 7 bytes, or 11 with the body CRC.

Frames of different channels may interleave freely. Within a channel, frames
and messages arrive in order.

### Time to live

A sender may give a message a deadline. Its first frame then carries the time
left, in milliseconds, at the moment the frame is written, and is rewritten if
the frame is ever written again after a resume. The receiver's deadline is the
arrival of the first frame plus `ttl_ms`; no clocks are compared.

A message whose deadline passes before its first frame is written is dropped
by the sender. A message that is past its deadline once complete is dropped by
the receiver, which answers with ERROR `expired`. `ttl_ms` 0 with `TTL` set
means already expired.

This is a safety feature. A command delayed by a suspended link must not run
seconds late, after the caller has given up on it. Stop and abort commands
should carry no deadline.

## Control frames

Control frames are not counted, not acknowledged, not replayed, and not held
back by the window. They go out between DATA frames, never inside one.

| Type | Name | Payload |
|---|---|---|
| 0 | HELLO | `magic[4] version:u8 caps:u32 token[16] rx_frames:u32 max_frame:u16 max_message:u32 keepalive_ms:u32` |
| 1 | HELLO_ACK | `magic[4] version:u8 caps:u32 token[16] rx_frames:u32 resumed:u8 max_frame:u16 max_message:u32 keepalive_ms:u32 grace_ms:u32` |
| 2 | ACK | `rx_frames:u32` |
| 3 | PING | `nonce:u32 time_us:u64` |
| 4 | PONG | `nonce:u32 time_us:u64 rx_frames:u32` |
| 5 | CLOSE | `reason:u8 text…` |
| 6 | ERROR | `code:u16 channel:u8 id:u16 text…` |

A receiver ignores a control type it does not know, so a later capability can
add one. A known type with a payload too short for it is a protocol error;
bytes beyond what it needs are ignored.

`text` is UTF-8, at most 200 bytes, for logs only.

## Session start

1. The client sends HELLO. `magic` is the four bytes `a r c p`. `version` is
   the highest version the client speaks. `token` is all zero for a new
   session, or the token of the session to resume, with `rx_frames` the
   client's count.
2. The host answers HELLO_ACK with the version both speak, the capabilities
   both offer, the session's token and its own `rx_frames`, and whether the
   session was resumed. A host that cannot speak any version the client can
   answers CLOSE `version_unsupported` instead.
3. The session is established when the client has the HELLO_ACK. Either side
   may send DATA right after its handshake frame.

Before the handshake completes a side skips bytes that do not start a valid
header, one at a time, so leftover bytes on a serial line do not prevent a
start. After it, anything malformed is a protocol error.

`max_frame` is the largest frame the sender of the field accepts, 64 to 32767;
each side sends frames no larger than the other's. `arude::net::com_prot` sends
none larger than its own limit either, so a small limit also shortens how long
a higher-priority message waits. `max_message` is the largest message body it
accepts, and a sender drops a larger message rather than send it.
`keepalive_ms` is the interval it would like, and the session uses the smaller
nonzero one of the two, or none if both are 0. `grace_ms` is how long the host
keeps a suspended session.

### Capabilities

| Bit | Name | Meaning |
|---|---|---|
| 0 | `resume` | The session survives a lost link; the host issues a nonzero token |
| 1 | `body_crc` | Last frames carry a CRC-32C of the message body |
| 2 | `compress` | Reserved; not offered in version 1 |

A capability is in force when both sides offer it. Unknown bits are ignored.

## Acknowledgement and flow control

ACK carries the receiver's `rx_frames`: it holds every DATA frame below that
number. *Holds* means the protocol layer has it, not that the application has
processed it. Acknowledgements are cumulative, so a lost or late one is
repaired by the next.

A receiver acknowledges after 16 frames or 64 KiB, 5 ms after the first
unacknowledged frame, or whenever it writes anything else anyway. PONG carries
`rx_frames` too.

The sender keeps every unacknowledged frame for replay, and stops sending DATA
while the unacknowledged bytes would exceed its window (1 MiB by default). The
replay buffer is that window, so its memory is bounded by design. Within the
window, the next frame always comes from the lowest-numbered channel with
something to send: channel 0 is the highest priority, and a busy low channel
can starve a higher-numbered one.

A sender may hand its transport several frames in one write, and then chooses
them when it puts the write together, so a message on a higher channel waits
for the write in progress. `arude::net::com_prot` gathers up to
`max_write_bytes`, 256 KiB by default; over a slow line a value of one frame
keeps that wait to a frame.

A receiver that falls behind stops reading from its transport, and the
transport's own flow control holds the sender back.

## Keepalive

When a side has written nothing for one keepalive interval it sends PING, and
the peer answers PONG at once, echoing the nonce. Any frame received counts as
proof of life. Three intervals without one, and the link is considered dead.

The timestamps give the round-trip time and the offset between the two system
clocks, for correlating logs.

## Closing

CLOSE ends a session on purpose. Its sender writes it and then waits briefly
for the peer to close the transport. Its receiver closes the transport. A
closed session is not resumed.

| Reason | Name | Meaning |
|---|---|---|
| 0 | `normal` | The application closed the session |
| 1 | `going_away` | The process is shutting down |
| 2 | `protocol_error` | A malformed or unexpected frame, or a failed CRC |
| 3 | `version_unsupported` | No version in common |
| 4 | `message_too_large` | A message exceeded the receiver's `max_message` |
| 5 | `queue_overflow` | A channel's send queue overflowed, so data would have been lost |

A receiver closes the session whatever the reason is, a number it has no name
for included; `arude::net::com_prot` reports such a close as `unknown`.

Every protocol error closes the session, without a resume. Over a transport
with integrity checks of its own a protocol error is a bug, not a transient,
and replaying into it would only repeat it.

## Errors about single messages

ERROR reports a problem with one message and leaves the session alone:

| Code | Name | Meaning |
|---|---|---|
| 1 | `unknown_id` | The receiver has no handler for the id |
| 2 | `expired` | The message arrived past its deadline |

## Resume

With `resume` in force, a lost link — a transport error, end of stream without
CLOSE, or a keepalive timeout — suspends the session instead of ending it.

- The host keeps the session for `grace_ms`. The client reconnects over a new
  transport and sends HELLO with the session's token and its `rx_frames`.
- The host answers HELLO_ACK `resumed` 1 with its own `rx_frames`. Each side
  treats the peer's `rx_frames` as an ACK, then writes every frame still
  unacknowledged again, in the original order and with the original `seq`,
  followed by whatever it had not sent yet.
- Receivers keep the partial messages they hold, so even a message cut in half
  by the outage arrives whole and once.
- A HELLO with a valid token on a new transport takes the session over even if
  the host still thinks the old transport is alive. That is what frees a host
  whose peer vanished without a trace.
- An unknown or expired token gets `resumed` 0 and a new token. Both sides
  discard what they had queued for the old session, and the application learns
  that it starts from scratch.

The client gives up when its own copy of `grace_ms` has passed since the link
was lost.

## Overhead

| Case | Bytes |
|---|---|
| Small message, one frame, acknowledged on its own | 7 + 11 (ACK) |
| Body CRC | +4 per message |
| Deadline | +4 per message |
| Bulk transfer | 7 per frame of up to 32767 bytes |
| Idle keepalive | PING 19 + PONG 23 per interval |
