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

#include "net/sockets.hpp"
#include "net/sockets_internal.hpp"

#include <lwip/dns.h>
#include <lwip/ip4_addr.h>
#include <lwip/ip_addr.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <lwip/udp.h>

#include <cstdio>
#include <vector>

using hombre::u16;
using hombre::u32;
using hombre::u8;
using sockets_rig::SocketsRig;

namespace {

namespace sock = hombre::net::sock;

constexpr u32 kDnsAnswer = 0x0A000001u;  // 10.0.0.1
constexpr u8 kDnsPort = 53;

bool lookup_moved(u32 slot) {
    return (sock::take_changes().lookups & (1u << slot)) != 0;
}

void wait_for_lookup(SocketsRig& rig, u32 slot) {
    bool moved = false;
    for (u32 i = 0; i < 1000 && !moved; ++i) {
        moved = lookup_moved(slot);
        if (!moved) {
            rig.pump(1);
        }
    }
    CHECK(moved);
}

// A fake DNS server on 127.0.0.1:53. It answers every query with one A record,
// gives NXDOMAIN to a name whose first label starts with "no", and can hold
// answers back so that a lookup stays pending until the test releases them.
struct FakeDns {
    struct Held {
        ip_addr_t from;
        u16 port;
        std::vector<u8> bytes;
    };

    udp_pcb* pcb = nullptr;
    bool hold = false;
    ip_addr_t address{};
    std::vector<Held> held;

    static void on_query(void* arg, udp_pcb*, pbuf* p, const ip_addr_t* from, u16 port) {
        static_cast<FakeDns*>(arg)->dispatch(p, *from, port);
        pbuf_free(p);
    }

    void install() {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        pcb = udp_new();
        CHECK(pcb != nullptr);
        IP4_ADDR(&address, 127, 0, 0, 1);
        CHECK_EQ(udp_bind(pcb, &address, kDnsPort), ERR_OK);
        udp_recv(pcb, on_query, this);
        dns_setserver(0, &address);
    }

    void use() {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        dns_setserver(0, &address);
    }

    void stop() {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        udp_remove(pcb);
        pcb = nullptr;
    }

    void dispatch(pbuf* p, const ip_addr_t& from, u16 port) {
        const u16 length = p->tot_len;
        std::vector<u8> reply(length);
        pbuf_copy_partial(p, reply.data(), length, 0);
        if (reply.size() < 12u) {
            return;
        }
        reply[2] = 0x81;
        if (unknown_name(p)) {
            reply[3] = 0x03;
            reply[6] = 0;
            reply[7] = 0;
        } else {
            reply[3] = 0x80;
            reply[6] = 0;
            reply[7] = 1;
            append_answer(reply);
        }
        if (hold) {
            held.push_back(Held{from, port, reply});
        } else {
            send(from, port, reply);
        }
    }

    void release() {
        hold = false;
        sock::detail::Locked locked;
        CHECK(locked.ok());
        for (const Held& h : held) {
            send(h.from, h.port, h.bytes);
        }
        held.clear();
    }

    void send(const ip_addr_t& to, u16 port, const std::vector<u8>& bytes) {
        pbuf* p = pbuf_alloc(PBUF_TRANSPORT, static_cast<u16>(bytes.size()), PBUF_RAM);
        CHECK(p != nullptr);
        CHECK_EQ(pbuf_take(p, bytes.data(), static_cast<u16>(bytes.size())), ERR_OK);
        CHECK_EQ(udp_sendto(pcb, p, &to, port), ERR_OK);
        pbuf_free(p);
    }

    static bool unknown_name(pbuf* p) {
        u8 label = 0;
        if (pbuf_copy_partial(p, &label, 1, 12) != 1 || label < 2) {
            return false;
        }
        u8 first[2]{};
        if (pbuf_copy_partial(p, first, 2, 13) != 2) {
            return false;
        }
        return first[0] == 'n' && first[1] == 'o';
    }

    static void append_answer(std::vector<u8>& reply) {
        const u8 record[] = {
            0xC0, 0x0C,                                    // the name at offset 12
            0x00, 0x01,                                    // A
            0x00, 0x01,                                    // IN
            0x00, 0x00, 0x01, 0x2C,                        // ttl 300
            0x00, 0x04,                                    // four bytes
            static_cast<u8>(kDnsAnswer >> 24), static_cast<u8>(kDnsAnswer >> 16),
            static_cast<u8>(kDnsAnswer >> 8), static_cast<u8>(kDnsAnswer),
        };
        reply.insert(reply.end(), record, record + sizeof record);
    }
};

void a_name_resolves_through_the_server(SocketsRig& rig) {
    sock::Lookup lookup;
    u32 ip = 0;
    CHECK_EQ(sock::lookup_start("one.example.test", lookup, ip), sock::LookupState::Pending);
    wait_for_lookup(rig, lookup.slot);
    CHECK_EQ(sock::lookup_poll(lookup, ip), sock::LookupState::Found);
    CHECK_EQ(ip, kDnsAnswer);
}

void a_second_lookup_comes_from_the_cache(SocketsRig& rig) {
    sock::Lookup first;
    u32 ip = 0;
    CHECK_EQ(sock::lookup_start("cache.example.test", first, ip), sock::LookupState::Pending);
    wait_for_lookup(rig, first.slot);
    CHECK_EQ(sock::lookup_poll(first, ip), sock::LookupState::Found);

    sock::Lookup second;
    u32 again = 0;
    CHECK_EQ(sock::lookup_start("cache.example.test", second, again), sock::LookupState::Found);
    CHECK_EQ(again, kDnsAnswer);
}

void an_unknown_name_is_not_found(SocketsRig& rig) {
    sock::Lookup lookup;
    u32 ip = 0;
    CHECK_EQ(sock::lookup_start("no-such.example.test", lookup, ip), sock::LookupState::Pending);
    wait_for_lookup(rig, lookup.slot);
    CHECK_EQ(sock::lookup_poll(lookup, ip), sock::LookupState::NotFound);
    CHECK_EQ(ip, 0u);
}

void numeric_text_is_not_looked_up_here() {
    sock::Lookup lookup;
    u32 ip = 0;
    CHECK_EQ(sock::lookup_start("1.2.3.4", lookup, ip), sock::LookupState::Found);
    CHECK_EQ(ip, 0x01020304u);
}

void localhost_and_the_host_name_are_local() {
    u32 ip = 0;
    CHECK(sock::local_name_address("localhost", ip));
    CHECK_EQ(ip, 0x7F000001u);
    CHECK(sock::local_name_address("localhost.", ip));
    CHECK_EQ(ip, 0x7F000001u);

    ip = 0;
    CHECK(sock::local_name_address("HOMBRE", ip));
    CHECK_EQ(ip, 0x7F000001u);
    ip = 0;
    CHECK(sock::local_name_address("hombre.", ip));
    CHECK_EQ(ip, 0x7F000001u);

    ip = 0;
    CHECK(!sock::local_name_address("other.test", ip));
    CHECK_EQ(ip, 0u);
}

void without_a_server_lookups_try_again(FakeDns& server) {
    {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        dns_setserver(0, nullptr);
    }
    sock::Lookup lookup;
    u32 ip = 0;
    CHECK_EQ(sock::lookup_start("offline.example.test", lookup, ip),
             sock::LookupState::TryAgain);
    server.use();
}

void slots_run_out_with_try_again(FakeDns& server) {
    server.hold = true;
    sock::Lookup lookups[sock::kMaxLookups];
    for (u32 i = 0; i < sock::kMaxLookups; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "slot%u.example.test", i);
        u32 ip = 0;
        CHECK_EQ(sock::lookup_start(name, lookups[i], ip), sock::LookupState::Pending);
    }

    sock::Lookup extra;
    u32 ip = 0;
    CHECK_EQ(sock::lookup_start("slot-extra.example.test", extra, ip),
             sock::LookupState::TryAgain);

    server.release();
    for (sock::Lookup lookup : lookups) {
        u32 found = 0;
        CHECK_EQ(sock::lookup_poll(lookup, found), sock::LookupState::Found);
        CHECK_EQ(found, kDnsAnswer);
    }
}

void an_abandoned_lookup_frees_its_slot_on_the_answer(SocketsRig& rig, FakeDns& server) {
    server.hold = true;
    sock::Lookup lookups[sock::kMaxLookups];
    for (u32 i = 0; i < sock::kMaxLookups; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "abandon%u.example.test", i);
        u32 ip = 0;
        CHECK_EQ(sock::lookup_start(name, lookups[i], ip), sock::LookupState::Pending);
    }

    const u32 abandoned_at = 3;
    sock::lookup_abandon(lookups[abandoned_at]);

    u32 ip = 0;
    CHECK_EQ(sock::lookup_poll(lookups[abandoned_at], ip), sock::LookupState::Failed);

    sock::Lookup extra;
    CHECK_EQ(sock::lookup_start("abandon-extra.example.test", extra, ip),
             sock::LookupState::TryAgain);

    server.release();

    CHECK_EQ(sock::lookup_poll(lookups[abandoned_at], ip), sock::LookupState::Failed);

    sock::Lookup fresh;
    CHECK_EQ(sock::lookup_start("abandon-fresh.example.test", fresh, ip),
             sock::LookupState::Pending);
    CHECK_EQ(fresh.slot, lookups[abandoned_at].slot);
    wait_for_lookup(rig, fresh.slot);
    CHECK_EQ(sock::lookup_poll(fresh, ip), sock::LookupState::Found);
    CHECK_EQ(ip, kDnsAnswer);

    for (u32 i = 0; i < sock::kMaxLookups; ++i) {
        if (i == abandoned_at) {
            continue;
        }
        u32 found = 0;
        CHECK_EQ(sock::lookup_poll(lookups[i], found), sock::LookupState::Found);
        CHECK_EQ(found, kDnsAnswer);
    }
}

void a_name_too_long_fails() {
    char name[257];
    for (u32 i = 0; i < 256; ++i) {
        name[i] = 'a';
    }
    name[256] = '\0';

    sock::Lookup lookup;
    u32 ip = 0;
    CHECK_EQ(sock::lookup_start(name, lookup, ip), sock::LookupState::Failed);
    CHECK_EQ(ip, 0u);
}

void on_local_network_knows_the_subnet() {
    CHECK(sock::on_local_network(0x7F000001u));
    CHECK(sock::on_local_network(0x7FABCDEFu));
    CHECK(!sock::on_local_network(0x0A000001u));

    ip4_addr_t address, mask, gateway;
    {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        netif* loop = netif_list;
        CHECK(loop != nullptr);
        IP4_ADDR(&address, 192, 168, 1, 50);
        IP4_ADDR(&mask, 255, 255, 255, 0);
        IP4_ADDR(&gateway, 192, 168, 1, 1);
        netif_set_addr(loop, &address, &mask, &gateway);
    }

    CHECK(sock::on_local_network(0xC0A80163u));
    CHECK(!sock::on_local_network(0xC0A80263u));

    {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        IP4_ADDR(&address, 127, 0, 0, 1);
        IP4_ADDR(&mask, 255, 0, 0, 0);
        IP4_ADDR(&gateway, 127, 0, 0, 1);
        netif_set_addr(netif_list, &address, &mask, &gateway);
    }
    CHECK(sock::on_local_network(0x7F000001u));
}

}

int main() {
    SocketsRig rig;
    FakeDns server;
    server.install();
    a_name_resolves_through_the_server(rig);
    a_second_lookup_comes_from_the_cache(rig);
    an_unknown_name_is_not_found(rig);
    numeric_text_is_not_looked_up_here();
    localhost_and_the_host_name_are_local();
    without_a_server_lookups_try_again(server);
    slots_run_out_with_try_again(server);
    an_abandoned_lookup_frees_its_slot_on_the_answer(rig, server);
    a_name_too_long_fails();
    on_local_network_knows_the_subnet();
    server.stop();
    return check::finish("test_sockets_dns");
}
