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

#include "socket_buffers.hpp"
#include "sockets.hpp"

#include <lwip/err.h>

struct tcp_pcb;
struct udp_pcb;

// What the parts of the socket core share. Every function here is called with
// the stack lock held.

namespace hombre::net::sock::detail {

struct Record {
    u16 generation = 1;  // 0 never names a socket; bumped on free
    u16 refs = 0;        // 0: free
    Kind kind = Kind::Stream;
    bool listening = false;
    bool connecting = false;
    bool connected = false;
    bool peer_closed = false;
    bool shut_read = false;
    bool shut_write = false;
    int error = 0;  // pending errno for SO_ERROR
    tcp_pcb* tcp = nullptr;
    udp_pcb* udp = nullptr;
    ByteRing ring;  // ring and queue lie over the socket's pool block
    DatagramQueue queue;
    u32 queued = 0;  // send bytes not yet acknowledged
    Endpoint local{};
    Endpoint peer{};
    u16 accept_queue[kMaxBacklog] = {};  // indexes of records, oldest first
    u8 accept_count = 0;
    u8 listener = 0xFF;  // for a queued connection: its listener's index
    bool reuse = false;
    bool broadcast = false;
    bool keep_alive = false;
    bool no_delay = false;
    u8 type_of_service = 0;
    u8 time_to_live = 255;
    u8 linger_on = 0;
    u16 linger_secs = 0;
};

extern Record g_records[kMaxSockets];
// What programs have received and sent, for the network summary.
extern u64 g_bytes_in;
extern u64 g_bytes_out;

// Holds the stack lock. Leaving delivers what the loopback interface queued.
class Locked {
public:
    Locked();
    ~Locked();
    Locked(const Locked&) = delete;
    Locked& operator=(const Locked&) = delete;
    bool ok() const { return ok_; }

private:
    bool ok_;
};

Record* find(Handle h);  // null when stale
Handle handle_of(u32 index);
void mark_changed(u32 index);
void mark_lookup_changed(u32 slot);
int errno_of(err_t e);
bool heap_has_room(u32 bytes);  // free heap stays above kHeapReserveBytes
bool bsd_bound(Kind kind, Endpoint to);  // a socket of the kind answers there
bool local_destination(u32 ip);       // 0.0.0.0, 127/8, an interface address

// Whether the table is consistent: no buffer over its size, every connection
// waiting to be accepted has its listener, and the send budget adds up. For
// the tests.
bool check_invariants();
u32 sockets_in_use();

int udp_open(Record& r);
void udp_close(Record& r);
int udp_bind(Record& r, Endpoint at);
int udp_connect(Record& r, Endpoint to);
int udp_send_to(Record& r, const u8* data, u32 len, const Endpoint* to, u32& sent);
int udp_receive_from(Record& r, u8* out, u32 len, bool peek, u32& got, u32& whole,
                     Endpoint& from);
u32 udp_readiness(const Record& r);
u32 udp_readable(const Record& r);
int udp_shutdown(Record& r, u32 how);

}
