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

#include "check.hpp"
#include "sockets_rig.hpp"

#include "net/bsd_abi.hpp"
#include "net/sockets_internal.hpp"

#include <lwip/mem.h>
#include <lwip/priv/tcp_priv.h>
#include <lwip/stats.h>
#include <lwip/tcp.h>

#include <cstring>
#include <vector>

using hombre::u16;
using hombre::u32;
using hombre::u64;
using hombre::u8;
using sockets_rig::lwip_failures;
using sockets_rig::SocketsRig;

namespace {

namespace bsd = hombre::bsd;
namespace sock = hombre::net::sock;

constexpr u32 kThisHost = 0x7F000001u;
constexpr u32 kFloodBytes = 200u * 1024u;

u8 pattern_at(u32 at) {
    return static_cast<u8>(at * 31u + 7u);
}

bool ready(sock::Handle h, u32 bits) {
    return (sock::readiness(h) & bits) == bits;
}

bool changed(const sock::Changes& changes, u16 index) {
    return (changes.sockets[index / 64] & (u64{1} << (index % 64))) != 0;
}

sock::Handle open_stream() {
    sock::Handle h;
    CHECK_EQ(sock::open(sock::Kind::Stream, h), 0);
    return h;
}

sock::Handle open_listener(u16 port, u32 backlog) {
    const sock::Handle h = open_stream();
    CHECK_EQ(sock::bind(h, sock::Endpoint{kThisHost, port}), 0);
    CHECK_EQ(sock::listen(h, backlog), 0);
    return h;
}

sock::Handle connect_client(u16 port) {
    const sock::Handle h = open_stream();
    const int started = sock::connect(h, sock::Endpoint{kThisHost, port});
    CHECK(started == 0 || started == bsd::kEINPROGRESS);
    return h;
}

sock::Handle accept_one(sock::Handle listener) {
    sock::Handle accepted;
    sock::Endpoint peer;
    CHECK_EQ(sock::accept(listener, accepted, peer), 0);
    return accepted;
}

// Reads what the socket holds and checks it against the stream pattern.
void drain(sock::Handle h, u32& consumed) {
    for (;;) {
        u8 out[4096];
        u32 got = 0;
        const int error = sock::receive(h, out, static_cast<u32>(sizeof out), false, got);
        if (error == bsd::kEWOULDBLOCK) {
            return;
        }
        CHECK_EQ(error, 0);
        if (got == 0) {
            return;
        }
        for (u32 i = 0; i < got; ++i) {
            CHECK_EQ(out[i], pattern_at(consumed + i));
        }
        consumed += got;
        CHECK(consumed <= kFloodBytes);
    }
}

void a_stream_connects_over_loopback(SocketsRig& rig) {
    const sock::Handle listener = open_listener(4100, 4);
    const sock::Handle client = open_stream();
    const int started = sock::connect(client, sock::Endpoint{kThisHost, 4100});
    CHECK(started == 0 || started == bsd::kEINPROGRESS);
    rig.pump(1);
    CHECK(ready(client, sock::kConnected));

    sock::Handle accepted;
    sock::Endpoint peer;
    CHECK_EQ(sock::accept(listener, accepted, peer), 0);
    sock::Endpoint local;
    CHECK_EQ(sock::local_endpoint(client, local), 0);
    CHECK_EQ(peer.ip, local.ip);
    CHECK_EQ(peer.port, local.port);
    CHECK_EQ(peer.ip, kThisHost);

    sock::release(accepted);
    sock::release(client);
    sock::release(listener);
    CHECK_EQ(lwip_failures(), 0u);
}

// lwIP queues a limited number of segments and takes a write whole or not at
// all, so a peer that asks for tiny segments cuts what fits far below the
// space in bytes. A long write must still take what fits: a socket that says
// it can be written and takes nothing keeps its writer busy for good.
void a_writable_socket_takes_part_of_a_long_write(SocketsRig& rig) {
    const sock::Handle listener = open_listener(4121, 4);
    const sock::Handle client = connect_client(4121);
    rig.pump(1);
    const sock::Handle accepted = accept_one(listener);
    sock::detail::g_records[client.index].tcp->mss = 100;

    static u8 data[20000];
    u32 sent = 0;
    CHECK(ready(client, sock::kCanWrite));
    CHECK_EQ(sock::send(client, data, static_cast<u32>(sizeof data), sent), 0);
    CHECK(sent != 0);

    sock::release(accepted);
    sock::release(client);
    sock::release(listener);
    rig.pump(1);
    CHECK_EQ(lwip_failures(), 0u);
}

// The bytes lwIP still holds for connections that no socket owns any more.
u32 held_for_closed_connections() {
    const sock::detail::Locked locked;
    u32 held = 0;
    for (const tcp_pcb* pcb = tcp_active_pcbs; pcb != nullptr; pcb = pcb->next) {
        if (pcb->callback_arg == nullptr) {
            held += TCP_SND_BUF - pcb->snd_buf;
        }
    }
    return held;
}

// A closed socket goes on sending what it had queued. A peer that reads
// nothing keeps that in the heap for as long as it likes, so what all closed
// sockets may hold together is bounded, or one program takes the heap.
void closed_sockets_hold_a_bounded_amount(SocketsRig& rig) {
    constexpr u32 kRounds = 20;
    const sock::Handle listener = open_listener(4122, 4);
    sock::Handle peers[kRounds];
    static u8 data[4096];
    for (sock::Handle& peer : peers) {
        const sock::Handle client = connect_client(4122);
        rig.pump(1);
        peer = accept_one(listener);
        u32 sent = 0;
        for (u32 i = 0; i < 64 && sock::send(client, data, sizeof data, sent) == 0; ++i) {
            rig.pump(1);
        }
        sock::release(client);
    }
    CHECK(held_for_closed_connections() != 0);
    CHECK(held_for_closed_connections() <= sock::kClosedHoldBytes);

    for (const sock::Handle& peer : peers) {
        sock::release(peer);
    }
    sock::release(listener);
    rig.pump(10);
    CHECK_EQ(lwip_failures(), 0u);
}

// Both ends shutting down leaves the data with lwIP just as a close does,
// while the sockets stay open.
void sockets_shut_both_ways_hold_a_bounded_amount(SocketsRig& rig) {
    constexpr u32 kRounds = 16;
    const sock::Handle listener = open_listener(4124, 4);
    sock::Handle clients[kRounds];
    sock::Handle peers[kRounds];
    static u8 data[4096];
    for (u32 round = 0; round < kRounds; ++round) {
        clients[round] = connect_client(4124);
        rig.pump(1);
        peers[round] = accept_one(listener);
        u32 sent = 0;
        for (u32 i = 0; i < 64 && sock::send(clients[round], data, sizeof data, sent) == 0;
             ++i) {
            rig.pump(1);
        }
        CHECK_EQ(sock::shutdown(clients[round], 1), 0);
        CHECK_EQ(sock::shutdown(peers[round], 1), 0);
        rig.pump(1);
    }
    const sock::Handle another = open_stream();
    CHECK(held_for_closed_connections() != 0);
    CHECK(held_for_closed_connections() <= sock::kClosedHoldBytes);

    sock::release(another);
    for (u32 round = 0; round < kRounds; ++round) {
        sock::release(clients[round]);
        sock::release(peers[round]);
    }
    sock::release(listener);
    rig.pump(10);
    CHECK_EQ(lwip_failures(), 0u);
}

void data_flows_both_ways(SocketsRig& rig) {
    const sock::Handle listener = open_listener(4101, 4);
    const sock::Handle client = connect_client(4101);
    rig.pump(1);
    const sock::Handle accepted = accept_one(listener);

    u8 first[1000];
    u8 second[1000];
    for (u32 i = 0; i < static_cast<u32>(sizeof first); ++i) {
        first[i] = pattern_at(i);
    }
    u32 sent = 0;
    CHECK_EQ(sock::send(client, first, static_cast<u32>(sizeof first), sent), 0);
    CHECK_EQ(sent, 1000u);
    rig.pump(1);

    u32 got = 0;
    CHECK_EQ(sock::receive(accepted, second, static_cast<u32>(sizeof second), false, got), 0);
    CHECK_EQ(got, 1000u);
    CHECK(std::memcmp(first, second, sizeof first) == 0);

    for (u32 i = 0; i < static_cast<u32>(sizeof first); ++i) {
        first[i] = pattern_at(i + 1000u);
    }
    CHECK_EQ(sock::send(accepted, first, static_cast<u32>(sizeof first), sent), 0);
    CHECK_EQ(sent, 1000u);
    rig.pump(1);

    std::memset(second, 0, sizeof second);
    CHECK_EQ(sock::receive(client, second, static_cast<u32>(sizeof second), false, got), 0);
    CHECK_EQ(got, 1000u);
    CHECK(std::memcmp(first, second, sizeof first) == 0);

    sock::release(accepted);
    sock::release(client);
    sock::release(listener);
    CHECK_EQ(lwip_failures(), 0u);
}

void a_peer_cannot_overrun_the_receive_ring(SocketsRig& rig) {
    const sock::Handle listener = open_listener(4102, 4);
    const sock::Handle client = connect_client(4102);
    rig.pump(1);
    const sock::Handle accepted = accept_one(listener);

    constexpr u32 kAcceptLimit = static_cast<u32>(TCP_SND_BUF + TCP_WND + 2 * TCP_MSS);
    const u64 start_used = lwip_stats.mem.used;

    u32 produced = 0;
    u32 rounds = 0;
    for (;;) {
        u8 chunk[8192];
        for (u32 i = 0; i < static_cast<u32>(sizeof chunk); ++i) {
            chunk[i] = pattern_at(produced + i);
        }
        u32 sent = 0;
        const int error = sock::send(client, chunk, static_cast<u32>(sizeof chunk), sent);
        produced += sent;
        if (error == bsd::kEWOULDBLOCK) {
            break;
        }
        CHECK_EQ(error, 0);
        CHECK(sent != 0u);
        CHECK(produced <= kAcceptLimit);
        rig.pump(1);
        CHECK(lwip_stats.mem.used < start_used + 512u * 1024u);
        CHECK(++rounds < 1000u);
    }
    CHECK(produced != 0u);
    CHECK(produced <= kAcceptLimit);
    CHECK(lwip_stats.mem.used < start_used + 512u * 1024u);
    CHECK(sock::readable_bytes(accepted) <= sock::kBufferBytes);

    u32 consumed = 0;
    drain(accepted, consumed);
    CHECK(consumed != 0u);

    u32 stalls = 0;
    while (produced < kFloodBytes) {
        u8 chunk[8192];
        const u32 remaining = kFloodBytes - produced;
        const u32 want = remaining < static_cast<u32>(sizeof chunk)
                             ? remaining
                             : static_cast<u32>(sizeof chunk);
        for (u32 i = 0; i < want; ++i) {
            chunk[i] = pattern_at(produced + i);
        }
        u32 sent = 0;
        const int error = sock::send(client, chunk, want, sent);
        produced += sent;
        if (error == bsd::kEWOULDBLOCK) {
            CHECK(++stalls < 1000u);
            rig.pump(1);
            drain(accepted, consumed);
            continue;
        }
        CHECK_EQ(error, 0);
        CHECK(sent != 0u);
        rig.pump(1);
        drain(accepted, consumed);
    }

    for (u32 tries = 0; consumed < kFloodBytes && tries < 10000u; ++tries) {
        drain(accepted, consumed);
        if (consumed < kFloodBytes) {
            rig.pump(1);
        }
    }
    CHECK_EQ(consumed, kFloodBytes);

    sock::release(client);
    sock::release(accepted);
    sock::release(listener);
    CHECK_EQ(lwip_failures(), 0u);
}

void closing_gives_the_peer_end_of_file(SocketsRig& rig) {
    const sock::Handle listener = open_listener(4103, 4);
    const sock::Handle client = connect_client(4103);
    rig.pump(1);
    const sock::Handle accepted = accept_one(listener);

    sock::release(client);
    rig.pump(1);
    CHECK(ready(accepted, sock::kPeerClosed));

    u8 byte = 0;
    u32 got = 1;
    CHECK_EQ(sock::receive(accepted, &byte, 1, false, got), 0);
    CHECK_EQ(got, 0u);

    sock::release(accepted);
    sock::release(listener);
    CHECK_EQ(lwip_failures(), 0u);
}

void shutdown_write_still_reads(SocketsRig& rig) {
    const sock::Handle listener = open_listener(4104, 4);
    const sock::Handle client = connect_client(4104);
    rig.pump(1);
    const sock::Handle accepted = accept_one(listener);

    CHECK_EQ(sock::shutdown(client, 1), 0);
    rig.pump(1);
    CHECK(ready(accepted, sock::kPeerClosed));

    u8 byte = 0;
    u32 got = 1;
    CHECK_EQ(sock::receive(accepted, &byte, 1, false, got), 0);
    CHECK_EQ(got, 0u);

    const u8 reply[4]{'p', 'o', 'n', 'g'};
    u32 sent = 0;
    CHECK_EQ(sock::send(accepted, reply, static_cast<u32>(sizeof reply), sent), 0);
    CHECK_EQ(sent, 4u);
    rig.pump(1);

    u8 back[4]{};
    got = 0;
    CHECK_EQ(sock::receive(client, back, static_cast<u32>(sizeof back), false, got), 0);
    CHECK_EQ(got, 4u);
    CHECK(std::memcmp(back, reply, sizeof reply) == 0);

    sock::release(accepted);
    sock::release(client);
    sock::release(listener);
    CHECK_EQ(lwip_failures(), 0u);
}

void linger_zero_resets_the_peer(SocketsRig& rig) {
    const sock::Handle listener = open_listener(4105, 4);
    const sock::Handle client = connect_client(4105);
    rig.pump(1);
    const sock::Handle accepted = accept_one(listener);

    CHECK_EQ(sock::set_option(client, sock::Option::Linger, 1), 0);
    CHECK_EQ(sock::set_option(client, sock::Option::LingerSeconds, 0), 0);
    sock::release(client);
    rig.pump(1);
    CHECK_EQ(sock::take_error(accepted), bsd::kECONNRESET);
    // With the error reported, reading ends the stream instead of waiting.
    CHECK(ready(accepted, sock::kCanRead));
    u8 byte = 0;
    u32 got = 1;
    CHECK_EQ(sock::receive(accepted, &byte, 1, false, got), 0);
    CHECK_EQ(got, 0u);

    sock::release(accepted);
    sock::release(listener);
    CHECK_EQ(lwip_failures(), 0u);
}

void a_second_listener_on_a_port_is_refused() {
    const sock::Handle first = open_stream();
    const sock::Handle second = open_stream();
    CHECK_EQ(sock::set_option(first, sock::Option::ReuseAddress, 1), 0);
    CHECK_EQ(sock::set_option(second, sock::Option::ReuseAddress, 1), 0);
    CHECK_EQ(sock::bind(first, sock::Endpoint{kThisHost, 4116}), 0);
    CHECK_EQ(sock::bind(second, sock::Endpoint{kThisHost, 4116}), 0);
    CHECK_EQ(sock::listen(first, 1), 0);
    CHECK_EQ(sock::listen(second, 1), bsd::kEADDRINUSE);
    sock::release(second);
    sock::release(first);
    CHECK_EQ(lwip_failures(), 0u);
}

void accept_with_none_waiting_would_block() {
    const sock::Handle listener = open_listener(4106, 4);
    sock::Handle accepted;
    sock::Endpoint peer;
    CHECK_EQ(sock::accept(listener, accepted, peer), bsd::kEWOULDBLOCK);
    sock::release(listener);
    CHECK_EQ(lwip_failures(), 0u);
}

void the_backlog_bounds_waiting_connections(SocketsRig& rig) {
    const sock::Handle listener = open_listener(4107, 2);
    constexpr u32 kClients = 5;
    sock::Handle clients[kClients];
    for (u32 i = 0; i < kClients; ++i) {
        clients[i] = connect_client(4107);
    }
    rig.pump(50);

    u32 connected = 0;
    for (sock::Handle h : clients) {
        if (ready(h, sock::kConnected)) {
            ++connected;
        }
    }
    CHECK(connected <= 2u);
    CHECK(ready(listener, sock::kCanAccept));

    for (sock::Handle h : clients) {
        sock::release(h);
    }
    sock::release(listener);
    CHECK_EQ(lwip_failures(), 0u);
}

void a_closed_port_refuses(SocketsRig& rig) {
    const sock::Handle client = open_stream();
    const int started = sock::connect(client, sock::Endpoint{kThisHost, 4199});
    rig.pump(1);
    CHECK_EQ(started, bsd::kECONNREFUSED);
    sock::release(client);
    CHECK_EQ(lwip_failures(), 0u);
}

void local_traffic_reaches_only_bsdsocket_sockets(SocketsRig& rig) {
    tcp_pcb* plain = nullptr;
    {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        plain = tcp_new();
        CHECK(plain != nullptr);
        CHECK_EQ(tcp_bind(plain, IP4_ADDR_ANY, 4200), ERR_OK);
        plain = tcp_listen(plain);
        CHECK(plain != nullptr);
    }

    const sock::Handle client = open_stream();
    CHECK_EQ(sock::connect(client, sock::Endpoint{kThisHost, 4200}), bsd::kECONNREFUSED);
    sock::release(client);

    const sock::Handle reserved = open_stream();
    CHECK_EQ(sock::bind(reserved, sock::Endpoint{kThisHost, sock::kReservedTcpPort}),
             bsd::kEACCES);
    sock::release(reserved);

    {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        CHECK_EQ(tcp_close(plain), ERR_OK);
    }
    rig.pump(1);
    CHECK_EQ(lwip_failures(), 0u);
}

void running_out_of_sockets_is_enfile() {
    sock::Handle handles[sock::kMaxSockets];
    for (u32 i = 0; i < sock::kMaxSockets; ++i) {
        CHECK_EQ(sock::open(sock::Kind::Stream, handles[i]), 0);
    }
    sock::Handle overflow;
    CHECK_EQ(sock::open(sock::Kind::Stream, overflow), bsd::kENFILE);

    sock::release(handles[0]);
    sock::Handle again;
    CHECK_EQ(sock::open(sock::Kind::Stream, again), 0);
    sock::release(again);
    for (u32 i = 1; i < sock::kMaxSockets; ++i) {
        sock::release(handles[i]);
    }
    CHECK_EQ(lwip_failures(), 0u);
}

void the_heap_reserve_refuses_new_connections(SocketsRig& rig) {
    const sock::Handle listener = open_listener(4108, 4);
    const sock::Handle client = open_stream();

    std::vector<void*> blocks;
    for (;;) {
        void* block = mem_malloc(4096);
        CHECK(block != nullptr);
        blocks.push_back(block);
        sock::detail::Locked locked;
        CHECK(locked.ok());
        if (!sock::detail::heap_has_room(0)) {
            break;
        }
    }

    sock::Handle refused;
    CHECK_EQ(sock::open(sock::Kind::Stream, refused), bsd::kENOBUFS);
    CHECK_EQ(sock::connect(client, sock::Endpoint{kThisHost, 4108}), bsd::kENOBUFS);

    for (void* block : blocks) {
        mem_free(block);
    }
    const sock::Handle again = open_stream();
    sock::release(again);
    sock::release(client);
    sock::release(listener);
    rig.pump(1);
    CHECK_EQ(lwip_failures(), 0u);
}

void a_stopped_stack_answers_enetdown(SocketsRig& rig) {
    const sock::Handle h = open_stream();
    rig.stop();
    sock::Handle refused;
    CHECK_EQ(sock::open(sock::Kind::Stream, refused), bsd::kENETDOWN);
    CHECK_EQ(sock::readiness(h), 0u);
    rig.resume();
    CHECK(sock::valid(h));
    sock::release(h);
    CHECK_EQ(lwip_failures(), 0u);
}

// The send budget and the heap are shared, so a socket with nothing queued
// can be unwritable for want of either. Nothing happens on that socket when
// room returns, and it must be reported all the same or its writer sleeps on.
void a_writer_held_back_by_the_heap_is_told_of_room(SocketsRig& rig) {
    const sock::Handle listener = open_listener(4123, 4);
    const sock::Handle client = connect_client(4123);
    rig.pump(1);
    const sock::Handle accepted = accept_one(listener);
    rig.pump(1);

    std::vector<void*> blocks;
    while (ready(client, sock::kCanWrite)) {
        void* block = mem_malloc(4096);
        CHECK(block != nullptr);
        blocks.push_back(block);
    }
    sock::take_changes();
    CHECK(!sock::changes_waiting());

    for (void* block : blocks) {
        mem_free(block);
    }
    CHECK(sock::changes_waiting());
    CHECK(changed(sock::take_changes(), client.index));

    sock::release(accepted);
    sock::release(client);
    sock::release(listener);
    rig.pump(1);
    CHECK_EQ(lwip_failures(), 0u);
}

void changes_name_the_sockets_that_moved(SocketsRig& rig) {
    const sock::Handle listener = open_listener(4109, 4);
    const sock::Handle client = connect_client(4109);
    rig.pump(1);
    const sock::Handle accepted = accept_one(listener);
    rig.pump(1);
    sock::take_changes();

    const u8 data[4]{1, 2, 3, 4};
    u32 sent = 0;
    CHECK_EQ(sock::send(client, data, static_cast<u32>(sizeof data), sent), 0);
    CHECK_EQ(sent, 4u);
    rig.pump(1);

    const sock::Changes first = sock::take_changes();
    CHECK(changed(first, accepted.index));
    const sock::Changes second = sock::take_changes();
    CHECK_EQ(second.sockets[0], 0u);
    CHECK_EQ(second.sockets[1], 0u);
    CHECK_EQ(second.lookups, 0u);
    CHECK(!second.addresses);

    sock::release(accepted);
    sock::release(client);
    sock::release(listener);
    CHECK_EQ(lwip_failures(), 0u);
}

void release_of_the_last_reference_closes() {
    const sock::Handle h = open_stream();
    const u16 index = h.index;
    const u16 generation = h.generation;
    sock::retain(h);
    sock::release(h);
    CHECK(sock::valid(h));
    sock::release(h);
    CHECK(!sock::valid(h));

    const sock::Handle again = open_stream();
    CHECK_EQ(again.index, index);
    CHECK(again.generation != generation);
    sock::release(again);
    CHECK_EQ(lwip_failures(), 0u);
}

void options_round_trip() {
    const sock::Handle h = open_stream();
    u32 value = 0;
    CHECK_EQ(sock::set_option(h, sock::Option::NoDelay, 1), 0);
    CHECK_EQ(sock::get_option(h, sock::Option::NoDelay, value), 0);
    CHECK_EQ(value, 1u);
    CHECK_EQ(sock::set_option(h, sock::Option::KeepAlive, 1), 0);
    CHECK_EQ(sock::get_option(h, sock::Option::KeepAlive, value), 0);
    CHECK_EQ(value, 1u);
    CHECK_EQ(sock::set_option(h, sock::Option::ReuseAddress, 1), 0);
    CHECK_EQ(sock::get_option(h, sock::Option::ReuseAddress, value), 0);
    CHECK_EQ(value, 1u);
    CHECK_EQ(sock::set_option(h, sock::Option::TypeOfService, 16), 0);
    CHECK_EQ(sock::get_option(h, sock::Option::TypeOfService, value), 0);
    CHECK_EQ(value, 16u);
    CHECK_EQ(sock::set_option(h, sock::Option::TimeToLive, 42), 0);
    CHECK_EQ(sock::get_option(h, sock::Option::TimeToLive, value), 0);
    CHECK_EQ(value, 42u);
    CHECK_EQ(sock::get_option(h, sock::Option::MaxSegment, value), 0);
    CHECK_EQ(value, static_cast<u32>(TCP_MSS));
    sock::release(h);
    CHECK_EQ(lwip_failures(), 0u);
}

}

int main() {
    SocketsRig rig;
    a_stream_connects_over_loopback(rig);
    a_writable_socket_takes_part_of_a_long_write(rig);
    closed_sockets_hold_a_bounded_amount(rig);
    sockets_shut_both_ways_hold_a_bounded_amount(rig);
    data_flows_both_ways(rig);
    a_peer_cannot_overrun_the_receive_ring(rig);
    closing_gives_the_peer_end_of_file(rig);
    shutdown_write_still_reads(rig);
    linger_zero_resets_the_peer(rig);
    a_second_listener_on_a_port_is_refused();
    accept_with_none_waiting_would_block();
    the_backlog_bounds_waiting_connections(rig);
    a_closed_port_refuses(rig);
    local_traffic_reaches_only_bsdsocket_sockets(rig);
    running_out_of_sockets_is_enfile();
    the_heap_reserve_refuses_new_connections(rig);
    a_stopped_stack_answers_enetdown(rig);
    a_writer_held_back_by_the_heap_is_told_of_room(rig);
    changes_name_the_sockets_that_moved(rig);
    release_of_the_last_reference_closes();
    options_round_trip();
    return check::finish("test_sockets");
}
