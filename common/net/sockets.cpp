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

// The socket table and stream sockets.
//
// Two kinds of caller meet here, and the stack lock keeps them apart: the
// functions of sockets.hpp, called by tasks on any processor, and lwIP's
// callbacks, which run from the stack's poll in the timer tick or from inside
// one of those functions. A callback only updates a record and marks it in
// the change set.
//
// lwIP frees a connection on its own in two ways. An error or the last
// acknowledgement of a passive close calls the error callback, which forgets
// the pointer. A connection both sides have closed goes to TIME_WAIT and is
// freed without a word, so the record lets it go as soon as both ends are
// closed.

#include "sockets_internal.hpp"

#include "bsd_abi.hpp"

#include <lwip/ip4_addr.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <lwip/priv/tcp_priv.h>
#include <lwip/stats.h>
#include <lwip/tcp.h>
#include <lwip/udp.h>

namespace hombre::net::sock {

namespace {

constexpr u32 kLoopbackRounds = 16;
constexpr u32 kWritableBytes = 2048;
constexpr u32 kMaxWrite = 65535;

// A ring that holds a whole window never refuses data, so lwIP never holds
// back a FIN that would let it free a connection still attached here.
static_assert(TCP_WND <= kBufferBytes);

u8* g_pool = nullptr;
StackLock g_lock{};
u32 g_queued = 0;  // unacknowledged send bytes of every socket
bool g_writer_held = false;  // a socket is unwritable for want of shared room

u64 g_changed[2];
u32 g_lookups_changed;
bool g_addresses;

ip4_addr_t to_lwip(u32 ip) {
    ip4_addr_t a;
    ip4_addr_set_u32(&a, lwip_htonl(ip));
    return a;
}

u32 from_lwip(const ip4_addr_t& a) {
    return lwip_ntohl(ip4_addr_get_u32(&a));
}

}

namespace detail {

Record g_records[kMaxSockets];
u64 g_bytes_in = 0;
u64 g_bytes_out = 0;

Locked::Locked() : ok_(g_lock.enter != nullptr && g_lock.enter(g_lock.ctx)) {}

Locked::~Locked() {
    if (!ok_) {
        return;
    }
    for (u32 round = 0; round < kLoopbackRounds; ++round) {
        bool waiting = false;
        for (netif* n = netif_list; n != nullptr; n = n->next) {
            waiting = waiting || n->loop_first != nullptr;
        }
        if (!waiting) {
            break;
        }
        netif_poll_all();
    }
    g_lock.leave(g_lock.ctx);
}

Record* find(Handle h) {
    if (h.index >= kMaxSockets) {
        return nullptr;
    }
    Record& r = g_records[h.index];
    // A connection nobody has accepted belongs to its listener alone.
    return r.refs != 0 && r.generation == h.generation && r.listener == 0xFF ? &r : nullptr;
}

Handle handle_of(u32 index) {
    return Handle{static_cast<u16>(index), g_records[index].generation};
}

void mark_changed(u32 index) {
    __atomic_fetch_or(&g_changed[index / 64], u64{1} << (index % 64), __ATOMIC_RELEASE);
}

void mark_lookup_changed(u32 slot) {
    __atomic_fetch_or(&g_lookups_changed, 1u << slot, __ATOMIC_RELEASE);
}

int errno_of(err_t e) {
    switch (e) {
    case ERR_OK: return 0;
    case ERR_MEM:
    case ERR_BUF: return bsd::kENOBUFS;
    case ERR_TIMEOUT: return bsd::kETIMEDOUT;
    case ERR_RTE: return bsd::kEHOSTUNREACH;
    case ERR_INPROGRESS: return bsd::kEINPROGRESS;
    case ERR_WOULDBLOCK: return bsd::kEWOULDBLOCK;
    case ERR_USE: return bsd::kEADDRINUSE;
    case ERR_ALREADY: return bsd::kEALREADY;
    case ERR_ISCONN: return bsd::kEISCONN;
    case ERR_CONN:
    case ERR_CLSD: return bsd::kENOTCONN;
    case ERR_IF: return bsd::kENETDOWN;
    case ERR_ABRT: return bsd::kECONNABORTED;
    case ERR_RST: return bsd::kECONNRESET;
    default: return bsd::kEINVAL;
    }
}

bool check_invariants() {
    const Locked locked;
    u64 queued = 0;
    for (const Record& r : g_records) {
        queued += r.queued;
        if (r.refs == 0) {
            continue;
        }
        if (r.kind == Kind::Stream && r.ring.size() > r.ring.capacity()) {
            return false;
        }
        if (r.accept_count > kMaxBacklog ||
            (r.listener != 0xFF &&
             (r.listener >= kMaxSockets || g_records[r.listener].refs == 0))) {
            return false;
        }
        for (u32 i = 0; i < r.accept_count; ++i) {
            if (r.accept_queue[i] >= kMaxSockets || g_records[r.accept_queue[i]].refs == 0) {
                return false;
            }
        }
    }
    return queued == g_queued;
}

u32 sockets_in_use() {
    const Locked locked;
    u32 used = 0;
    for (const Record& r : g_records) {
        used += r.refs != 0 ? 1 : 0;
    }
    return used;
}

bool heap_has_room(u32 bytes) {
    const u64 free = lwip_stats.mem.avail - lwip_stats.mem.used;
    return free >= u64{kHeapReserveBytes} + bytes;
}

bool bsd_bound(Kind kind, Endpoint to) {
    for (const Record& r : g_records) {
        if (r.refs != 0 && r.kind == kind && r.local.port == to.port &&
            (r.local.ip == 0 || r.local.ip == to.ip) &&
            (kind == Kind::Datagram || r.listening)) {
            return true;
        }
    }
    return false;
}

bool local_destination(u32 ip) {
    if (ip == 0 || (ip >> 24) == 127) {
        return true;
    }
    for (netif* n = netif_list; n != nullptr; n = n->next) {
        if (from_lwip(*netif_ip4_addr(n)) == ip) {
            return true;
        }
    }
    return false;
}

}

using detail::Locked;
using detail::Record;
using detail::errno_of;
using detail::find;
using detail::g_records;
using detail::heap_has_room;
using detail::mark_changed;

namespace {

u32 index_of(const Record& r) {
    return static_cast<u32>(&r - g_records);
}

// The record's unacknowledged bytes are no longer its to count.
void forget_queued(Record& r) {
    g_queued -= r.queued;
    r.queued = 0;
}

void detach(tcp_pcb* pcb) {
    tcp_arg(pcb, nullptr);
    tcp_recv(pcb, nullptr);
    tcp_sent(pcb, nullptr);
    tcp_err(pcb, nullptr);
}

err_t on_receive(void* arg, tcp_pcb* pcb, pbuf* p, err_t err) {
    Record* r = static_cast<Record*>(arg);
    if (r == nullptr || err != ERR_OK) {
        if (p != nullptr) {
            tcp_recved(pcb, p->tot_len);
            pbuf_free(p);
        }
        return ERR_OK;
    }
    if (p == nullptr) {
        r->peer_closed = true;
        if (r->shut_write) {
            // Both ends are closed: lwIP finishes alone and tells nobody.
            detach(pcb);
            forget_queued(*r);
            r->tcp = nullptr;
        }
    } else if (r->shut_read) {
        tcp_recved(pcb, p->tot_len);
        pbuf_free(p);
    } else {
        if (r->ring.room() < p->tot_len) {
            return ERR_MEM;  // lwIP keeps it and offers it again
        }
        for (pbuf* q = p; q != nullptr; q = q->next) {
            r->ring.write(static_cast<const u8*>(q->payload), q->len);
        }
        pbuf_free(p);
    }
    mark_changed(index_of(*r));
    return ERR_OK;
}

err_t on_sent(void* arg, tcp_pcb*, u16 len) {
    Record* r = static_cast<Record*>(arg);
    if (r != nullptr) {
        const u32 done = len < r->queued ? len : r->queued;
        r->queued -= done;
        g_queued -= done;
        mark_changed(index_of(*r));
    }
    return ERR_OK;
}

// lwIP has freed the connection.
void on_error(void* arg, err_t err) {
    Record* r = static_cast<Record*>(arg);
    if (r == nullptr) {
        return;
    }
    r->tcp = nullptr;
    forget_queued(*r);
    // The callbacks are detached before any abort made here, so an abort that
    // arrives is lwIP giving up on a silent peer.
    if (err == ERR_ABRT) {
        r->error = bsd::kETIMEDOUT;
    } else if (err != ERR_CLSD) {
        r->error = r->connecting && err == ERR_RST ? bsd::kECONNREFUSED : errno_of(err);
    }
    r->connecting = false;
    mark_changed(index_of(*r));
}

void attach(Record& r, tcp_pcb* pcb) {
    r.tcp = pcb;
    tcp_arg(pcb, &r);
    tcp_recv(pcb, on_receive);
    tcp_sent(pcb, on_sent);
    tcp_err(pcb, on_error);
}

void note_endpoints(Record& r, const tcp_pcb& pcb) {
    r.local = Endpoint{from_lwip(pcb.local_ip), pcb.local_port};
    r.peer = Endpoint{from_lwip(pcb.remote_ip), pcb.remote_port};
}

err_t on_connected(void* arg, tcp_pcb* pcb, err_t) {
    Record* r = static_cast<Record*>(arg);
    if (r != nullptr) {
        r->connecting = false;
        r->connected = true;
        note_endpoints(*r, *pcb);
        mark_changed(index_of(*r));
    }
    return ERR_OK;
}

Record* free_record() {
    for (Record& r : g_records) {
        if (r.refs == 0) {
            return &r;
        }
    }
    return nullptr;
}

// Takes a free record into use, with one reference.
void claim(Record& r, Kind kind) {
    const u16 generation = r.generation;
    r = Record{};
    r.generation = generation;
    r.refs = 1;
    r.kind = kind;
    u8* const block = g_pool + u64{index_of(r)} * kBufferBytes;
    if (kind == Kind::Stream) {
        r.ring.attach(block, kBufferBytes);
    } else {
        r.queue.attach(block, kBufferBytes);
    }
}

void free_slot(Record& r) {
    const u16 next = static_cast<u16>(r.generation + 1);
    mark_changed(index_of(r));
    r = Record{};
    r.generation = next != 0 ? next : 1;
}

// Closes a stream's connection, abortively when asked or when lwIP cannot
// close it.
void close_stream(Record& r, bool abort) {
    tcp_pcb* const pcb = r.tcp;
    r.tcp = nullptr;
    if (pcb == nullptr) {
        return;
    }
    if (pcb->state == LISTEN) {
        tcp_accept(pcb, nullptr);
        tcp_arg(pcb, nullptr);
        tcp_close(pcb);
        return;
    }
    detach(pcb);
    if (abort || tcp_close(pcb) != ERR_OK) {
        tcp_abort(pcb);
    }
}

// A connection that no socket owns goes on sending what it had queued, in
// memory the send budget no longer counts, and a peer that takes nothing
// keeps it there for good. Past the bound some are reset: those whose peer
// has stopped taking data before those still moving, and of each the one
// holding most, so that a program closing politely is the last to lose any.
void bound_closed_connections() {
    for (;;) {
        u32 held = 0;
        tcp_pcb* victim = nullptr;
        bool victim_stalled = false;
        u32 victim_queued = 0;
        for (tcp_pcb* pcb = tcp_active_pcbs; pcb != nullptr; pcb = pcb->next) {
            const u32 queued = TCP_SND_BUF - pcb->snd_buf;
            if (pcb->callback_arg != nullptr || queued == 0) {
                continue;
            }
            held += queued;
            const bool stalled = pcb->nrtx != 0 || pcb->persist_backoff != 0;
            if (victim == nullptr || (stalled && !victim_stalled) ||
                (stalled == victim_stalled && queued > victim_queued)) {
                victim = pcb;
                victim_stalled = stalled;
                victim_queued = queued;
            }
        }
        if (held <= kClosedHoldBytes) {
            return;
        }
        tcp_abort(victim);
    }
}

void destroy(Record& r) {
    // Connections nobody accepted go with their listener.
    for (u32 i = 0; i < r.accept_count; ++i) {
        Record& queued = g_records[r.accept_queue[i]];
        close_stream(queued, true);
        forget_queued(queued);
        free_slot(queued);
    }
    if (r.kind == Kind::Stream) {
        close_stream(r, r.linger_on != 0 && r.linger_secs == 0);
        bound_closed_connections();
    } else {
        detail::udp_close(r);
    }
    forget_queued(r);
    free_slot(r);
}

err_t on_accept(void* arg, tcp_pcb* pcb, err_t err) {
    Record* listener = static_cast<Record*>(arg);
    if (pcb == nullptr || err != ERR_OK) {
        return ERR_VAL;
    }
    Record* r = listener != nullptr && listener->accept_count < kMaxBacklog && heap_has_room(0)
                    ? free_record()
                    : nullptr;
    if (r == nullptr) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    claim(*r, Kind::Stream);
    attach(*r, pcb);
    note_endpoints(*r, *pcb);
    r->connected = true;
    r->listener = static_cast<u8>(index_of(*listener));
    r->keep_alive = listener->keep_alive;
    r->no_delay = listener->no_delay;
    r->linger_on = listener->linger_on;
    r->linger_secs = listener->linger_secs;
    r->type_of_service = listener->type_of_service;
    r->time_to_live = listener->time_to_live;
    pcb->tos = r->type_of_service;
    pcb->ttl = r->time_to_live;
    if (r->no_delay) {
        tcp_nagle_disable(pcb);
    }
    tcp_backlog_delayed(pcb);
    listener->accept_queue[listener->accept_count++] = static_cast<u16>(index_of(*r));
    mark_changed(index_of(*listener));
    return ERR_OK;
}

// The connection was there and lwIP has since dropped it.
bool lost(const Record& r) {
    return r.connected && r.tcp == nullptr;
}

// Queues the first of chunk bytes, of the left still to go, and returns how
// many. lwIP takes a write whole or not at all, and how much fits depends on
// the segments it has to cut, which a peer can make very small, and on the
// heap. So a refused write is halved until it fits: a socket that reads as
// writable must take something, or its writer never rests.
u32 write_what_fits(tcp_pcb* pcb, const u8* data, u32 chunk, u32 left) {
    for (; chunk != 0; chunk /= 2) {
        const u8 flags = static_cast<u8>(TCP_WRITE_FLAG_COPY |
                                         (chunk < left ? TCP_WRITE_FLAG_MORE : 0));
        if (heap_has_room(chunk) &&
            tcp_write(pcb, data, static_cast<u16>(chunk), flags) == ERR_OK) {
            break;
        }
    }
    return chunk;
}

// Room in the send budget and the heap, which every socket draws on.
bool shared_room_to_write() {
    return g_queued + kWritableBytes <= kSendBudgetBytes && heap_has_room(kWritableBytes);
}

u32 stream_readiness(const Record& r) {
    u32 ready = 0;
    if (r.ring.size() != 0 || r.peer_closed || r.shut_read || r.error != 0 || lost(r)) {
        ready |= kCanRead;
    }
    // Everything send checks, or a program told to write would spin.
    const bool open = r.connected && !r.shut_write && r.tcp != nullptr;
    const bool shared = !open || shared_room_to_write();
    if (!shared) {
        __atomic_store_n(&g_writer_held, true, __ATOMIC_RELEASE);
    }
    const bool room = open && shared && tcp_sndbuf(r.tcp) >= kWritableBytes &&
                      tcp_sndqueuelen(r.tcp) < TCP_SND_QUEUELEN;
    if (room || r.error != 0) {
        ready |= kCanWrite;
    }
    ready |= r.error != 0 ? kHasError : 0;
    ready |= r.accept_count != 0 ? kCanAccept : 0;
    ready |= r.peer_closed ? kPeerClosed : 0;
    ready |= r.connected ? kConnected : 0;
    ready |= r.connecting ? kConnecting : 0;
    ready |= r.listening ? kListening : 0;
    return ready;
}

u32 readiness_locked(Handle h) {
    const Record* r = find(h);
    if (r == nullptr) {
        return 0;
    }
    return r->kind == Kind::Stream ? stream_readiness(*r) : detail::udp_readiness(*r);
}

int take(Record& r) {
    const int error = r.error;
    r.error = 0;
    return error;
}

}

bool init(u8* pool, u64 pool_bytes, const StackLock& lock) {
    if (pool == nullptr || pool_bytes < kPoolBytes || lock.enter == nullptr ||
        lock.leave == nullptr) {
        return false;
    }
    g_pool = pool;
    g_lock = lock;
    return true;
}

int open(Kind kind, Handle& out) {
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    // A connection shut down at both ends is left to lwIP from within one of
    // its callbacks, where nothing can be reset. It is seen to here.
    bound_closed_connections();
    if (!heap_has_room(0)) {
        return bsd::kENOBUFS;
    }
    Record* r = free_record();
    if (r == nullptr) {
        return bsd::kENFILE;
    }
    claim(*r, kind);
    int error = 0;
    if (kind == Kind::Datagram) {
        error = detail::udp_open(*r);
    } else if (tcp_pcb* pcb = tcp_new_ip_type(IPADDR_TYPE_V4)) {
        attach(*r, pcb);
    } else {
        error = bsd::kENOBUFS;
    }
    if (error != 0) {
        free_slot(*r);
        return error;
    }
    out = detail::handle_of(index_of(*r));
    return 0;
}

bool valid(Handle h) {
    Locked locked;
    return locked.ok() && find(h) != nullptr;
}

void retain(Handle h) {
    Locked locked;
    if (!locked.ok()) {
        return;
    }
    if (Record* r = find(h)) {
        ++r->refs;
    }
}

void release(Handle h) {
    Locked locked;
    if (!locked.ok()) {
        return;
    }
    Record* r = find(h);
    if (r != nullptr && --r->refs == 0) {
        destroy(*r);
    }
}

Kind kind_of(Handle h) {
    Locked locked;
    const Record* r = locked.ok() ? find(h) : nullptr;
    return r != nullptr ? r->kind : Kind::Stream;
}

int bind(Handle h, Endpoint at) {
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    if (at.ip != 0 && !detail::local_destination(at.ip)) {
        return bsd::kEADDRNOTAVAIL;
    }
    if (r->kind == Kind::Datagram) {
        return detail::udp_bind(*r, at);
    }
    if (at.port == kReservedTcpPort) {
        return bsd::kEACCES;
    }
    if (r->tcp == nullptr || r->tcp->state != CLOSED || r->local.port != 0) {
        return bsd::kEINVAL;
    }
    if (r->reuse) {
        ip_set_option(r->tcp, SOF_REUSEADDR);
    }
    const ip4_addr_t ip = to_lwip(at.ip);
    const err_t e = tcp_bind(r->tcp, &ip, at.port);
    if (e != ERR_OK) {
        return errno_of(e);
    }
    r->local = Endpoint{at.ip, r->tcp->local_port};
    return 0;
}

int listen(Handle h, u32 backlog) {
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    if (r->kind != Kind::Stream) {
        return bsd::kEOPNOTSUPP;
    }
    if (r->listening) {
        return 0;
    }
    if (r->tcp == nullptr || r->tcp->state != CLOSED) {
        return bsd::kEINVAL;
    }
    if (r->tcp->local_port == 0) {
        const err_t e = tcp_bind(r->tcp, IP4_ADDR_ANY, 0);
        if (e != ERR_OK) {
            return errno_of(e);
        }
    }
    const u32 limit = backlog < 1 ? 1 : backlog > kMaxBacklog ? kMaxBacklog : backlog;
    // On success the new pcb replaces the old one, which lwIP has freed.
    err_t why = ERR_OK;
    tcp_pcb* const listening =
        tcp_listen_with_backlog_and_err(r->tcp, static_cast<u8>(limit), &why);
    if (listening == nullptr) {
        return errno_of(why);
    }
    r->tcp = listening;
    r->listening = true;
    r->local.port = listening->local_port;
    tcp_arg(listening, r);
    tcp_accept(listening, on_accept);
    return 0;
}

int accept(Handle h, Handle& out, Endpoint& peer) {
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    if (r->kind != Kind::Stream) {
        return bsd::kEOPNOTSUPP;
    }
    if (!r->listening) {
        return bsd::kEINVAL;
    }
    if (r->accept_count == 0) {
        return bsd::kEWOULDBLOCK;
    }
    const u32 index = r->accept_queue[0];
    --r->accept_count;
    for (u32 i = 0; i < r->accept_count; ++i) {
        r->accept_queue[i] = r->accept_queue[i + 1];
    }
    Record& taken = g_records[index];
    taken.listener = 0xFF;
    if (taken.tcp != nullptr) {
        tcp_backlog_accepted(taken.tcp);
    }
    out = detail::handle_of(index);
    peer = taken.peer;
    return 0;
}

int connect(Handle h, Endpoint to) {
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    if (r->kind == Kind::Datagram) {
        return detail::udp_connect(*r, to);
    }
    if (r->connecting) {
        return bsd::kEALREADY;
    }
    if (r->connected) {
        return bsd::kEISCONN;
    }
    if (r->listening) {
        return bsd::kEOPNOTSUPP;
    }
    if (r->tcp == nullptr) {
        const int error = take(*r);
        return error != 0 ? error : bsd::kEINVAL;
    }
    if (to.ip == 0) {
        to.ip = 0x7F000001;
    }
    // A local port is reachable only when one of these sockets answers it.
    if (detail::local_destination(to.ip) && !detail::bsd_bound(Kind::Stream, to)) {
        return bsd::kECONNREFUSED;
    }
    if (!heap_has_room(0)) {
        return bsd::kENOBUFS;
    }
    const ip4_addr_t ip = to_lwip(to.ip);
    r->connecting = true;
    r->peer = to;
    const err_t e = tcp_connect(r->tcp, &ip, to.port, on_connected);
    if (e != ERR_OK) {
        r->connecting = false;
        return errno_of(e);
    }
    r->local.port = r->tcp->local_port;
    netif_poll_all();
    if (r->connected) {
        return 0;
    }
    const int error = take(*r);
    return error != 0 ? error : bsd::kEINPROGRESS;
}

int send(Handle h, const u8* data, u32 len, u32& sent) {
    sent = 0;
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    if (r->kind != Kind::Stream) {
        return bsd::kEOPNOTSUPP;
    }
    if (r->shut_write) {
        return bsd::kEPIPE;
    }
    if (r->error != 0) {
        return take(*r);
    }
    if (!r->connected) {
        return bsd::kENOTCONN;
    }
    if (r->tcp == nullptr) {
        return bsd::kEPIPE;
    }
    while (sent < len) {
        u32 chunk = len - sent;
        chunk = chunk < kMaxWrite ? chunk : kMaxWrite;
        const u32 space = tcp_sndbuf(r->tcp);
        chunk = chunk < space ? chunk : space;
        const u32 budget = kSendBudgetBytes - g_queued;
        chunk = chunk < budget ? chunk : budget;
        chunk = write_what_fits(r->tcp, data + sent, chunk, len - sent);
        if (chunk == 0) {
            break;
        }
        sent += chunk;
        r->queued += chunk;
        g_queued += chunk;
    }
    if (sent != 0) {
        detail::g_bytes_out += sent;
        tcp_output(r->tcp);
        return 0;
    }
    if (len == 0) {
        return 0;
    }
    // With data on its way, room comes back by itself. A writer told to wait
    // sleeps until the socket reads as writable, so where it already does,
    // memory ran out and the writer has to be told so.
    const bool comes_back = (heap_has_room(0) || g_queued != 0) &&
                            (stream_readiness(*r) & kCanWrite) == 0;
    return comes_back ? bsd::kEWOULDBLOCK : bsd::kENOBUFS;
}

int send_to(Handle h, const u8* data, u32 len, const Endpoint* to, u32& sent) {
    sent = 0;
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    if (r->kind != Kind::Datagram) {
        return bsd::kEOPNOTSUPP;
    }
    return detail::udp_send_to(*r, data, len, to, sent);
}

int receive(Handle h, u8* out, u32 len, bool peek, u32& got) {
    got = 0;
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    if (r->kind != Kind::Stream) {
        return bsd::kEOPNOTSUPP;
    }
    if (r->shut_read) {
        return 0;
    }
    if (r->ring.size() != 0) {
        got = peek ? r->ring.peek(out, len) : r->ring.read(out, len);
        detail::g_bytes_in += peek ? 0 : got;
        // The peer may send more only as the program reads.
        if (!peek && got != 0 && r->tcp != nullptr && !r->listening) {
            tcp_recved(r->tcp, static_cast<u16>(got));
        }
        return 0;
    }
    if (r->peer_closed) {
        return 0;
    }
    if (r->error != 0) {
        return take(*r);
    }
    if (lost(*r)) {
        return 0;  // the error has been reported; nothing more will come
    }
    if (!r->connected && !r->connecting) {
        return bsd::kENOTCONN;
    }
    return bsd::kEWOULDBLOCK;
}

int receive_from(Handle h, u8* out, u32 len, bool peek, u32& got, u32& whole, Endpoint& from) {
    got = 0;
    whole = 0;
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    if (r->kind != Kind::Datagram) {
        return bsd::kEOPNOTSUPP;
    }
    return detail::udp_receive_from(*r, out, len, peek, got, whole, from);
}

int shutdown(Handle h, u32 how) {
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    if (how > 2) {
        return bsd::kEINVAL;
    }
    if (r->kind == Kind::Datagram) {
        return detail::udp_shutdown(*r, how);
    }
    if (!r->connected) {
        return bsd::kENOTCONN;
    }
    if (how != 1 && !r->shut_read) {
        // lwIP is not told: it would answer later data with a reset, and
        // closing both directions that way would free the connection.
        const u32 unread = r->ring.size();
        r->shut_read = true;
        r->ring.clear();
        if (unread != 0 && r->tcp != nullptr) {
            tcp_recved(r->tcp, static_cast<u16>(unread));
        }
    }
    if (how != 0 && !r->shut_write) {
        if (r->tcp != nullptr) {
            if (tcp_shutdown(r->tcp, 0, 1) != ERR_OK) {
                return bsd::kENOBUFS;
            }
            if (r->peer_closed) {
                // The error callback reports the last acknowledgement.
                tcp_output(r->tcp);
            }
        }
        r->shut_write = true;
    }
    mark_changed(index_of(*r));
    return 0;
}

int set_option(Handle h, Option o, u32 value) {
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    // A listening pcb is a shorter structure without the connection's fields.
    tcp_pcb* const connection = r->tcp != nullptr && !r->listening ? r->tcp : nullptr;
    switch (o) {
    case Option::ReuseAddress: r->reuse = value != 0; return 0;
    case Option::Broadcast: r->broadcast = value != 0; return 0;
    case Option::KeepAlive:
        r->keep_alive = value != 0;
        if (r->tcp != nullptr) {
            if (r->keep_alive) {
                ip_set_option(r->tcp, SOF_KEEPALIVE);
            } else {
                ip_reset_option(r->tcp, SOF_KEEPALIVE);
            }
        }
        return 0;
    case Option::NoDelay:
        if (r->kind != Kind::Stream) {
            return bsd::kENOPROTOOPT;
        }
        r->no_delay = value != 0;
        if (connection != nullptr) {
            if (r->no_delay) {
                tcp_nagle_disable(connection);
            } else {
                tcp_nagle_enable(connection);
            }
        }
        return 0;
    case Option::Linger: r->linger_on = value != 0; return 0;
    case Option::LingerSeconds:
        r->linger_secs = static_cast<u16>(value > 0xFFFF ? 0xFFFF : value);
        return 0;
    case Option::TypeOfService:
        r->type_of_service = static_cast<u8>(value);
        if (r->tcp != nullptr) {
            r->tcp->tos = r->type_of_service;
        }
        if (r->udp != nullptr) {
            r->udp->tos = r->type_of_service;
        }
        return 0;
    case Option::TimeToLive:
        if (value == 0 || value > 255) {
            return bsd::kEINVAL;
        }
        r->time_to_live = static_cast<u8>(value);
        if (r->tcp != nullptr) {
            r->tcp->ttl = r->time_to_live;
        }
        if (r->udp != nullptr) {
            r->udp->ttl = r->time_to_live;
        }
        return 0;
    case Option::ReceiveBuffer:
    case Option::SendBuffer: return 0;  // fixed sizes; asking is not an error
    case Option::MaxSegment: return bsd::kENOPROTOOPT;
    }
    return bsd::kENOPROTOOPT;
}

int get_option(Handle h, Option o, u32& value) {
    value = 0;
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    const Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    switch (o) {
    case Option::ReuseAddress: value = r->reuse; return 0;
    case Option::KeepAlive: value = r->keep_alive; return 0;
    case Option::Broadcast: value = r->broadcast; return 0;
    case Option::NoDelay: value = r->no_delay; return 0;
    case Option::Linger: value = r->linger_on; return 0;
    case Option::LingerSeconds: value = r->linger_secs; return 0;
    case Option::ReceiveBuffer: value = kBufferBytes; return 0;
    case Option::SendBuffer: value = TCP_SND_BUF; return 0;
    case Option::TypeOfService: value = r->type_of_service; return 0;
    case Option::TimeToLive: value = r->time_to_live; return 0;
    case Option::MaxSegment:
        value = r->connected && r->tcp != nullptr ? r->tcp->mss : TCP_MSS;
        return 0;
    }
    return bsd::kENOPROTOOPT;
}

int local_endpoint(Handle h, Endpoint& out) {
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    const Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    out = r->local;
    return 0;
}

int peer_endpoint(Handle h, Endpoint& out) {
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    const Record* r = find(h);
    if (r == nullptr) {
        return bsd::kEBADF;
    }
    if (!r->connected) {
        return bsd::kENOTCONN;
    }
    out = r->peer;
    return 0;
}

int take_error(Handle h) {
    Locked locked;
    if (!locked.ok()) {
        return bsd::kENETDOWN;
    }
    Record* r = find(h);
    return r != nullptr ? take(*r) : bsd::kEBADF;
}

u32 readable_bytes(Handle h) {
    Locked locked;
    const Record* r = locked.ok() ? find(h) : nullptr;
    if (r == nullptr) {
        return 0;
    }
    return r->kind == Kind::Stream ? r->ring.size() : detail::udp_readable(*r);
}

u32 readiness(Handle h) {
    Locked locked;
    return locked.ok() ? readiness_locked(h) : 0;
}

void readiness_of(const Handle* hs, u32 count, u32* out) {
    Locked locked;
    for (u32 i = 0; i < count; ++i) {
        out[i] = locked.ok() ? readiness_locked(hs[i]) : 0;
    }
}

bool changes_waiting() {
    // Shared room comes back through what other sockets do, so a writer held
    // for it is looked after here: every socket is reported once.
    if (__atomic_load_n(&g_writer_held, __ATOMIC_ACQUIRE) && shared_room_to_write()) {
        __atomic_store_n(&g_writer_held, false, __ATOMIC_RELEASE);
        for (u32 i = 0; i < kMaxSockets; ++i) {
            detail::mark_changed(i);
        }
    }
    return __atomic_load_n(&g_changed[0], __ATOMIC_ACQUIRE) != 0 ||
           __atomic_load_n(&g_changed[1], __ATOMIC_ACQUIRE) != 0 ||
           __atomic_load_n(&g_lookups_changed, __ATOMIC_ACQUIRE) != 0 ||
           __atomic_load_n(&g_addresses, __ATOMIC_ACQUIRE);
}

Changes take_changes() {
    Changes c;
    c.sockets[0] = __atomic_exchange_n(&g_changed[0], u64{0}, __ATOMIC_ACQ_REL);
    c.sockets[1] = __atomic_exchange_n(&g_changed[1], u64{0}, __ATOMIC_ACQ_REL);
    c.lookups = __atomic_exchange_n(&g_lookups_changed, 0u, __ATOMIC_ACQ_REL);
    c.addresses = __atomic_exchange_n(&g_addresses, false, __ATOMIC_ACQ_REL);
    return c;
}

void note_address_change() {
    __atomic_store_n(&g_addresses, true, __ATOMIC_RELEASE);
}

u32 primary_address() {
    Locked locked;
    return locked.ok() && netif_default != nullptr ? from_lwip(*netif_ip4_addr(netif_default)) : 0;
}

bool is_own_address(u32 ip) {
    Locked locked;
    return locked.ok() && detail::local_destination(ip);
}

}
