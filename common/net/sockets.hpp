/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * Website: https://www.adeptum.se
 * Contact: info@adeptum.se
 */

#pragma once

#include "../types.hpp"

// Sockets over the network stack, for callers that are not lwIP themselves.
// Every function returns 0 or a bsd::kE* errno unless said otherwise. Each
// takes the stack lock itself, so a caller never holds it; when the stack is
// stopped they answer ENETDOWN, or the empty answer.

namespace hombre::net::sock {

inline constexpr u32 kMaxSockets = 128;
inline constexpr u32 kBufferBytes = 32768;
inline constexpr u64 kPoolBytes = u64{kMaxSockets} * kBufferBytes;
inline constexpr u32 kMaxBacklog = 16;
// Lookups waiting for a server at once; a browser starts one for each of its
// fetches. Each has a bit in Changes::lookups.
inline constexpr u32 kMaxLookups = 32;
static_assert(kMaxLookups <= 32);
inline constexpr u32 kHeapReserveBytes = 262144;
inline constexpr u32 kSendBudgetBytes = 1048576;
// What closed sockets may still hold, waiting for their peers to take it.
inline constexpr u32 kClosedHoldBytes = 262144;
inline constexpr u16 kReservedTcpPort = 7464;
inline constexpr u16 kReservedUdpPorts[] = {67, 68};

inline constexpr u32 kCanRead = 1;
inline constexpr u32 kCanWrite = 2;
inline constexpr u32 kHasError = 4;
inline constexpr u32 kCanAccept = 8;
inline constexpr u32 kPeerClosed = 16;
inline constexpr u32 kConnected = 32;
inline constexpr u32 kConnecting = 64;
inline constexpr u32 kListening = 128;

// Names a socket. A generation of 0 names none.
struct Handle {
    u16 index = 0;
    u16 generation = 0;
};

// An IPv4 address and port, both in host order.
struct Endpoint {
    u32 ip = 0;
    u16 port = 0;
};

enum class Kind : u8 { Stream = 1, Datagram = 2 };

// enter returns false when the stack is stopped, and then takes nothing.
struct StackLock {
    bool (*enter)(void* ctx) = nullptr;
    void (*leave)(void* ctx) = nullptr;
    void* ctx = nullptr;
};

enum class Option : u8 {
    ReuseAddress,
    KeepAlive,
    Broadcast,
    NoDelay,
    Linger,
    LingerSeconds,
    ReceiveBuffer,
    SendBuffer,
    TypeOfService,
    TimeToLive,
    MaxSegment,
};

// What moved since the last take_changes: a bit for each socket and lookup.
struct Changes {
    u64 sockets[2] = {0, 0};
    u32 lookups = 0;
    bool addresses = false;
};

struct Lookup {
    u8 slot = 0;
    u16 generation = 0;
};

enum class LookupState : u8 { Pending, Found, NotFound, TryAgain, Failed };

struct Summary {
    bool interface_up = false;
    bool broadcast = false;
    bool resolver = false;
    bool default_route = false;
    u64 bytes_in = 0;
    u64 bytes_out = 0;
};

// Once, after the stack has started. False if pool_bytes < kPoolBytes.
bool init(u8* pool, u64 pool_bytes, const StackLock& lock);

// ENFILE when the table is full, ENOBUFS below the heap reserve.
int open(Kind kind, Handle& out);
bool valid(Handle h);
// One more reference; the last release closes the socket.
void retain(Handle h);
void release(Handle h);
// Stream for an invalid handle; check valid() first.
Kind kind_of(Handle h);

int bind(Handle h, Endpoint at);
// The backlog is clamped to 1..kMaxBacklog.
int listen(Handle h, u32 backlog);
// EWOULDBLOCK when none is waiting.
int accept(Handle h, Handle& out, Endpoint& peer);
// 0 when connected, EINPROGRESS when started.
int connect(Handle h, Endpoint to);

// Stream; a part may be taken.
int send(Handle h, const u8* data, u32 len, u32& sent);
// Datagram.
int send_to(Handle h, const u8* data, u32 len, const Endpoint* to, u32& sent);
// Stream; 0 with got 0 is the end of the stream.
int receive(Handle h, u8* out, u32 len, bool peek, u32& got);
int receive_from(Handle h, u8* out, u32 len, bool peek, u32& got, u32& whole, Endpoint& from);
// 0 reading, 1 writing, 2 both.
int shutdown(Handle h, u32 how);

int set_option(Handle h, Option o, u32 value);
int get_option(Handle h, Option o, u32& value);
int local_endpoint(Handle h, Endpoint& out);
// ENOTCONN when there is no peer.
int peer_endpoint(Handle h, Endpoint& out);
// The pending error, then 0.
int take_error(Handle h);
u32 readable_bytes(Handle h);
// The readiness bits, 0 for an invalid handle.
u32 readiness(Handle h);
void readiness_of(const Handle* hs, u32 count, u32* out);

// Neither takes the lock.
bool changes_waiting();
Changes take_changes();
void note_address_change();

// The default interface's address, 0 for none.
u32 primary_address();
// 0.0.0.0, 127/8 or an interface's address.
bool is_own_address(u32 ip);

LookupState lookup_start(const char* name, Lookup& out, u32& ip);
// Frees the slot unless the answer is Pending.
LookupState lookup_poll(Lookup l, u32& ip);
void lookup_abandon(Lookup l);
// localhost and this machine's own name, without asking anyone.
bool local_name_address(const char* name, u32& ip);
const char* host_name();
bool on_local_network(u32 ip);
// The default interface and what has passed through the sockets.
Summary summary();

}
