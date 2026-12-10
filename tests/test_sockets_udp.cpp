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
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <lwip/udp.h>

#include <cstring>
#include <vector>

using hombre::u16;
using hombre::u32;
using hombre::u8;
using sockets_rig::lwip_failures;
using sockets_rig::SocketsRig;

namespace {

namespace bsd = hombre::bsd;
namespace sock = hombre::net::sock;

constexpr u32 kThisHost = 0x7F000001u;
constexpr u16 kPortA = 5100;
constexpr u16 kPortB = 5101;
constexpr u16 kPortC = 5102;

u8 pattern_at(u32 at) {
    return static_cast<u8>(at * 31u + 11u);
}

void fill(u8* data, u32 len) {
    for (u32 i = 0; i < len; ++i) {
        data[i] = pattern_at(i);
    }
}

sock::Handle open_datagram() {
    sock::Handle h;
    CHECK_EQ(sock::open(sock::Kind::Datagram, h), 0);
    return h;
}

sock::Handle bound_datagram(u16 port) {
    const sock::Handle h = open_datagram();
    CHECK_EQ(sock::bind(h, sock::Endpoint{kThisHost, port}), 0);
    return h;
}

sock::Endpoint host_at(u16 port) {
    return sock::Endpoint{kThisHost, port};
}

// Sends one datagram and checks that a success took every byte.
int send_all(sock::Handle from, const u8* data, u32 len, const sock::Endpoint* to) {
    u32 sent = 0;
    const int error = sock::send_to(from, data, len, to, sent);
    if (error == 0) {
        CHECK_EQ(sent, len);
    } else {
        CHECK_EQ(sent, 0u);
    }
    return error;
}

void trap_datagram(void* arg, udp_pcb*, pbuf* p, const ip_addr_t*, u16_t) {
    ++*static_cast<u32*>(arg);
    pbuf_free(p);
}

void a_datagram_goes_from_one_socket_to_another(SocketsRig& rig) {
    const sock::Handle from = bound_datagram(kPortA);
    const sock::Handle to = bound_datagram(kPortB);

    u8 data[300];
    fill(data, static_cast<u32>(sizeof data));
    const sock::Endpoint peer = host_at(kPortB);
    CHECK_EQ(send_all(from, data, static_cast<u32>(sizeof data), &peer), 0);
    rig.pump(1);

    u8 out[400]{};
    u32 got = 0;
    u32 whole = 0;
    sock::Endpoint source;
    CHECK_EQ(sock::receive_from(to, out, static_cast<u32>(sizeof out), false, got, whole, source),
             0);
    CHECK_EQ(got, static_cast<u32>(sizeof data));
    CHECK_EQ(whole, static_cast<u32>(sizeof data));
    CHECK_EQ(source.ip, kThisHost);
    CHECK_EQ(source.port, kPortA);
    CHECK(std::memcmp(data, out, sizeof data) == 0);

    sock::release(to);
    sock::release(from);
    CHECK_EQ(lwip_failures(), 0u);
}

void an_unbound_sender_hears_the_reply(SocketsRig& rig) {
    const sock::Handle client = open_datagram();
    const sock::Handle server = bound_datagram(kPortB);

    const u8 question = 7;
    const sock::Endpoint to_server = host_at(kPortB);
    CHECK_EQ(send_all(client, &question, 1, &to_server), 0);
    rig.pump(1);

    u8 out = 0;
    u32 got = 0;
    u32 whole = 0;
    sock::Endpoint source;
    CHECK_EQ(sock::receive_from(server, &out, 1, false, got, whole, source), 0);
    sock::Endpoint local;
    CHECK_EQ(sock::local_endpoint(client, local), 0);
    CHECK_EQ(local.port, source.port);

    const u8 answer = 9;
    CHECK_EQ(send_all(server, &answer, 1, &source), 0);
    rig.pump(1);
    CHECK_EQ(sock::receive_from(client, &out, 1, false, got, whole, source), 0);
    CHECK_EQ(out, answer);

    // A bound socket stays where it is.
    CHECK_EQ(sock::bind(server, host_at(kPortC)), bsd::kEINVAL);

    sock::release(server);
    sock::release(client);
    CHECK_EQ(lwip_failures(), 0u);
}

void a_short_buffer_truncates_and_reports_the_whole(SocketsRig& rig) {
    const sock::Handle from = bound_datagram(kPortA);
    const sock::Handle to = bound_datagram(kPortB);

    u8 data[300];
    fill(data, static_cast<u32>(sizeof data));
    const sock::Endpoint peer = host_at(kPortB);
    CHECK_EQ(send_all(from, data, static_cast<u32>(sizeof data), &peer), 0);
    rig.pump(1);

    u8 out[10]{};
    u32 got = 0;
    u32 whole = 0;
    sock::Endpoint source;
    CHECK_EQ(sock::receive_from(to, out, static_cast<u32>(sizeof out), false, got, whole, source),
             0);
    CHECK_EQ(got, static_cast<u32>(sizeof out));
    CHECK_EQ(whole, static_cast<u32>(sizeof data));
    CHECK(std::memcmp(data, out, sizeof out) == 0);

    CHECK_EQ(sock::receive_from(to, out, static_cast<u32>(sizeof out), false, got, whole, source),
             bsd::kEWOULDBLOCK);
    CHECK_EQ(got, 0u);
    CHECK_EQ(whole, 0u);

    sock::release(to);
    sock::release(from);
    CHECK_EQ(lwip_failures(), 0u);
}

void peek_leaves_the_datagram(SocketsRig& rig) {
    const sock::Handle from = bound_datagram(kPortA);
    const sock::Handle to = bound_datagram(kPortB);

    u8 data[300];
    fill(data, static_cast<u32>(sizeof data));
    const sock::Endpoint peer = host_at(kPortB);
    CHECK_EQ(send_all(from, data, static_cast<u32>(sizeof data), &peer), 0);
    rig.pump(1);

    u8 out[400]{};
    u32 got = 0;
    u32 whole = 0;
    sock::Endpoint source;
    CHECK_EQ(sock::receive_from(to, out, static_cast<u32>(sizeof out), true, got, whole, source), 0);
    CHECK_EQ(got, static_cast<u32>(sizeof data));
    CHECK_EQ(whole, static_cast<u32>(sizeof data));
    CHECK(std::memcmp(data, out, sizeof data) == 0);

    std::memset(out, 0, sizeof out);
    CHECK_EQ(sock::receive_from(to, out, static_cast<u32>(sizeof out), false, got, whole, source),
             0);
    CHECK_EQ(got, static_cast<u32>(sizeof data));
    CHECK(std::memcmp(data, out, sizeof data) == 0);

    CHECK_EQ(sock::receive_from(to, out, static_cast<u32>(sizeof out), false, got, whole, source),
             bsd::kEWOULDBLOCK);

    sock::release(to);
    sock::release(from);
    CHECK_EQ(lwip_failures(), 0u);
}

void an_empty_queue_would_block() {
    const sock::Handle h = bound_datagram(kPortA);

    u8 out[8]{};
    u32 got = 1;
    u32 whole = 1;
    sock::Endpoint source;
    CHECK_EQ(sock::receive_from(h, out, static_cast<u32>(sizeof out), false, got, whole, source),
             bsd::kEWOULDBLOCK);
    CHECK_EQ(got, 0u);
    CHECK_EQ(whole, 0u);

    sock::release(h);
    CHECK_EQ(lwip_failures(), 0u);
}

void a_full_queue_drops_and_counts(SocketsRig& rig) {
    const sock::Handle from = bound_datagram(kPortA);
    const sock::Handle to = bound_datagram(kPortB);

    constexpr u32 kDatagrams = 40;
    constexpr u32 kBytes = 1000;
    u8 data[kBytes];
    fill(data, kBytes);
    const sock::Endpoint peer = host_at(kPortB);
    for (u32 i = 0; i < kDatagrams; ++i) {
        CHECK_EQ(send_all(from, data, kBytes, &peer), 0);
    }
    rig.pump(1);

    u32 kept = 0;
    u32 dropped = 0;
    u32 queued = 0;
    {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        const sock::detail::Record& record = sock::detail::g_records[to.index];
        kept = record.queue.count();
        dropped = record.queue.dropped();
        queued = record.queue.queued_bytes();
    }
    CHECK(kept >= 30u);
    CHECK(kept < kDatagrams);
    CHECK_EQ(kept + dropped, kDatagrams);
    CHECK(queued <= sock::kBufferBytes);
    CHECK_EQ(sock::readable_bytes(to), kBytes);

    sock::release(to);
    sock::release(from);
    CHECK_EQ(lwip_failures(), 0u);
}

void connect_filters_and_fills_in_the_destination(SocketsRig& rig) {
    const sock::Handle a = bound_datagram(kPortA);
    const sock::Handle b = bound_datagram(kPortB);

    CHECK_EQ(sock::connect(a, host_at(kPortB)), 0);
    CHECK_EQ(sock::connect(b, host_at(kPortA)), 0);
    sock::Endpoint peer;
    CHECK_EQ(sock::peer_endpoint(a, peer), 0);
    CHECK_EQ(peer.ip, kThisHost);
    CHECK_EQ(peer.port, kPortB);

    u8 data[64];
    fill(data, static_cast<u32>(sizeof data));
    u32 got = 0;
    u32 whole = 0;
    sock::Endpoint source;
    u8 out[128]{};

    CHECK_EQ(send_all(a, data, static_cast<u32>(sizeof data), nullptr), 0);
    rig.pump(1);
    CHECK_EQ(sock::receive_from(b, out, static_cast<u32>(sizeof out), false, got, whole, source),
             0);
    CHECK_EQ(whole, static_cast<u32>(sizeof data));
    CHECK_EQ(source.ip, kThisHost);
    CHECK_EQ(source.port, kPortA);
    CHECK(std::memcmp(data, out, sizeof data) == 0);

    // A connected socket takes only its peer's datagrams.
    const sock::Handle c = bound_datagram(kPortC);
    const sock::Endpoint at_b = host_at(kPortB);
    CHECK_EQ(send_all(c, data, static_cast<u32>(sizeof data), &at_b), 0);
    rig.pump(1);
    CHECK_EQ(sock::receive_from(b, out, static_cast<u32>(sizeof out), false, got, whole, source),
             bsd::kEWOULDBLOCK);

    CHECK_EQ(sock::connect(a, sock::Endpoint{}), 0);
    CHECK_EQ(sock::peer_endpoint(a, peer), bsd::kENOTCONN);
    CHECK_EQ(send_all(a, data, static_cast<u32>(sizeof data), nullptr), bsd::kEDESTADDRREQ);
    CHECK_EQ(send_all(a, data, static_cast<u32>(sizeof data), &at_b), 0);
    rig.pump(1);
    CHECK_EQ(sock::receive_from(b, out, static_cast<u32>(sizeof out), false, got, whole, source),
             0);
    CHECK_EQ(whole, static_cast<u32>(sizeof data));

    sock::release(c);
    sock::release(b);
    sock::release(a);
    CHECK_EQ(lwip_failures(), 0u);
}

void no_destination_is_edestaddrreq() {
    const sock::Handle h = open_datagram();
    const u8 data[4]{1, 2, 3, 4};
    CHECK_EQ(send_all(h, data, static_cast<u32>(sizeof data), nullptr), bsd::kEDESTADDRREQ);
    sock::release(h);
    CHECK_EQ(lwip_failures(), 0u);
}

void too_large_is_emsgsize() {
    const sock::Handle h = open_datagram();
    std::vector<u8> data(65508);
    const sock::Endpoint peer = host_at(kPortB);
    u32 sent = 0;
    CHECK_EQ(sock::send_to(h, data.data(), static_cast<u32>(data.size()), &peer, sent),
             bsd::kEMSGSIZE);
    CHECK_EQ(sent, 0u);
    sock::release(h);
    CHECK_EQ(lwip_failures(), 0u);
}

void broadcast_needs_the_option(SocketsRig& rig) {
    const sock::Handle from = bound_datagram(kPortA);
    const sock::Handle to = bound_datagram(kPortB);

    // A broadcast leaves through the default interface, and the rig has none
    // until a card is attached.
    {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        CHECK(netif_list != nullptr);
        netif_set_default(netif_list);
    }

    u8 data[32];
    fill(data, static_cast<u32>(sizeof data));
    const sock::Endpoint all{0xFFFFFFFFu, kPortB};
    CHECK_EQ(send_all(from, data, static_cast<u32>(sizeof data), &all), bsd::kEACCES);

    CHECK_EQ(sock::set_option(from, sock::Option::Broadcast, 1), 0);
    CHECK_EQ(send_all(from, data, static_cast<u32>(sizeof data), &all), 0);
    rig.pump(1);

    u8 out[64]{};
    u32 got = 0;
    u32 whole = 0;
    sock::Endpoint source;
    CHECK_EQ(sock::receive_from(to, out, static_cast<u32>(sizeof out), false, got, whole, source),
             0);
    CHECK_EQ(whole, static_cast<u32>(sizeof data));
    CHECK_EQ(source.ip, kThisHost);
    CHECK_EQ(source.port, kPortA);
    CHECK(std::memcmp(data, out, sizeof data) == 0);

    {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        netif_set_default(nullptr);
    }
    sock::release(to);
    sock::release(from);
    CHECK_EQ(lwip_failures(), 0u);
}

void datagrams_to_local_ports_without_a_socket_vanish(SocketsRig& rig) {
    const sock::Handle from = bound_datagram(kPortA);

    u32 trapped = 0;
    udp_pcb* plain = nullptr;
    {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        plain = udp_new();
        CHECK(plain != nullptr);
        CHECK_EQ(udp_bind(plain, IP4_ADDR_ANY, 68), ERR_OK);
        udp_recv(plain, trap_datagram, &trapped);
    }

    u8 data[16];
    fill(data, static_cast<u32>(sizeof data));
    const sock::Endpoint dhcp = host_at(68);
    CHECK_EQ(send_all(from, data, static_cast<u32>(sizeof data), &dhcp), 0);
    rig.pump(1);
    CHECK_EQ(trapped, 0u);

    u8 out[32]{};
    u32 got = 0;
    u32 whole = 0;
    sock::Endpoint source;
    CHECK_EQ(sock::receive_from(from, out, static_cast<u32>(sizeof out), false, got, whole, source),
             bsd::kEWOULDBLOCK);

    const sock::Handle refused = open_datagram();
    CHECK_EQ(sock::bind(refused, host_at(68)), bsd::kEACCES);
    CHECK_EQ(sock::bind(refused, host_at(67)), bsd::kEACCES);

    {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        udp_remove(plain);
    }
    sock::release(refused);
    sock::release(from);
    CHECK_EQ(lwip_failures(), 0u);
}

void binding_a_used_port_is_eaddrinuse() {
    const sock::Handle first = open_datagram();
    CHECK_EQ(sock::set_option(first, sock::Option::ReuseAddress, 1), 0);
    CHECK_EQ(sock::bind(first, host_at(kPortA)), 0);

    const sock::Handle second = open_datagram();
    CHECK_EQ(sock::bind(second, host_at(kPortA)), bsd::kEADDRINUSE);
    CHECK_EQ(sock::set_option(second, sock::Option::ReuseAddress, 1), 0);
    CHECK_EQ(sock::bind(second, host_at(kPortA)), 0);

    sock::release(second);
    sock::release(first);
    CHECK_EQ(lwip_failures(), 0u);
}

void readiness_shows_read_when_queued_and_always_write(SocketsRig& rig) {
    const sock::Handle from = bound_datagram(kPortA);
    const sock::Handle to = bound_datagram(kPortB);

    CHECK_EQ(sock::readiness(to) & sock::kCanWrite, sock::kCanWrite);
    CHECK_EQ(sock::readiness(to) & sock::kCanRead, 0u);

    u8 data[8];
    fill(data, static_cast<u32>(sizeof data));
    const sock::Endpoint peer = host_at(kPortB);
    CHECK_EQ(send_all(from, data, static_cast<u32>(sizeof data), &peer), 0);
    rig.pump(1);

    CHECK_EQ(sock::readiness(to) & sock::kCanRead, sock::kCanRead);
    CHECK_EQ(sock::readiness(to) & sock::kCanWrite, sock::kCanWrite);

    u8 out[8]{};
    u32 got = 0;
    u32 whole = 0;
    sock::Endpoint source;
    CHECK_EQ(sock::receive_from(to, out, static_cast<u32>(sizeof out), false, got, whole, source),
             0);
    CHECK_EQ(sock::readiness(to) & sock::kCanRead, 0u);
    CHECK_EQ(sock::readiness(to) & sock::kCanWrite, sock::kCanWrite);

    sock::release(to);
    sock::release(from);
    CHECK_EQ(lwip_failures(), 0u);
}

void the_heap_reserve_refuses_sends(SocketsRig& rig) {
    const sock::Handle from = bound_datagram(kPortA);
    const sock::Handle to = bound_datagram(kPortB);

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

    u8 data[200];
    fill(data, static_cast<u32>(sizeof data));
    const sock::Endpoint peer = host_at(kPortB);
    CHECK_EQ(send_all(from, data, static_cast<u32>(sizeof data), &peer), bsd::kENOBUFS);

    for (void* block : blocks) {
        mem_free(block);
    }
    CHECK_EQ(send_all(from, data, static_cast<u32>(sizeof data), &peer), 0);
    rig.pump(1);

    sock::release(to);
    sock::release(from);
    CHECK_EQ(lwip_failures(), 0u);
}

}

int main() {
    SocketsRig rig;
    a_datagram_goes_from_one_socket_to_another(rig);
    an_unbound_sender_hears_the_reply(rig);
    a_short_buffer_truncates_and_reports_the_whole(rig);
    peek_leaves_the_datagram(rig);
    an_empty_queue_would_block();
    a_full_queue_drops_and_counts(rig);
    connect_filters_and_fills_in_the_destination(rig);
    no_destination_is_edestaddrreq();
    too_large_is_emsgsize();
    broadcast_needs_the_option(rig);
    datagrams_to_local_ports_without_a_socket_vanish(rig);
    binding_a_used_port_is_eaddrinuse();
    readiness_shows_read_when_queued_and_always_write(rig);
    the_heap_reserve_refuses_sends(rig);
    return check::finish("test_sockets_udp");
}
