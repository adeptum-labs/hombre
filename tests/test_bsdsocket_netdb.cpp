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

// Address conversion, the service, protocol and network databases, host name
// lookups, the host's own name and address, and the syslog lines.

#include "bsdsocket_rig.hpp"
#include "net/netdb_table.hpp"
#include "net/sockets_internal.hpp"

#include <lwip/dns.h>
#include <lwip/ip4_addr.h>
#include <lwip/ip_addr.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <lwip/udp.h>

#include <functional>
#include <string>
#include <vector>

using hombre::u16;
using hombre::i32;
using hombre::u32;
using hombre::u64;
using hombre::u8;
using bsdsocket_rig::Args;
using bsdsocket_rig::BsdCoresRig;
using bsdsocket_rig::BsdRig;
using bsdsocket_rig::g_exec;
namespace bsd = hombre::bsd;
namespace bsdsock = hombre::bsdsock;
namespace lvo = hombre::bsdsocket_lvo;
namespace netdb = hombre::net::netdb;
namespace sock = hombre::net::sock;

namespace {

constexpr u32 kTags = BsdRig::kBuf;
constexpr u32 kArgs = BsdRig::kBuf2;
constexpr u32 kText = BsdRig::kText;

u32 scratch_of(u32 base) {
    return base + bsdsock::kNodeBytes;
}

void set_tag(BsdRig& rig, u32 base, u32 code, u32 value) {
    rig.put32(kTags, bsd::sbtm_setval(code));
    rig.put32(kTags + 4, value);
    rig.put32(kTags + 8, 0);
    rig.put32(kTags + 12, 0);
    Args args;
    args.a0 = kTags;
    CHECK_EQ(rig.call(base, lvo::SocketBaseTagList, args), 0u);
}

std::vector<std::string> syslog_lines() {
    std::vector<std::string> lines;
    for (const std::string& line : exec_rig::g_lines) {
        if (line.rfind("syslog: ", 0) == 0) {
            lines.push_back(line);
        }
    }
    return lines;
}

struct Clock {
    u64 us = 0;
};

u64 clock_now(void* ctx) {
    return static_cast<Clock*>(ctx)->us;
}

// Gives the library a clock, so that each test can pick the second it logs in.
void set_clock(Clock& clock, u64 us) {
    clock.us = us;
    hombre::TaskHost host;
    host.now_us = clock_now;
    host.ctx = &clock;
    g_exec.set_task_host(host);
}

void clear_clock() {
    g_exec.set_task_host(hombre::TaskHost{});
}

constexpr u32 kSin = BsdRig::kBuf + 0x200;
constexpr u32 kHints = BsdRig::kBuf + 0x300;
constexpr u32 kResult = BsdRig::kBuf + 0x400;
constexpr u32 kAddress = BsdRig::kBuf + 0x600;
constexpr u32 kError = BsdRig::kBuf + 0x700;
constexpr u32 kHostent = BsdRig::kBuf2 + 0x200;
constexpr u32 kHostBuffer = BsdRig::kBuf2 + 0x400;
constexpr u32 kHostText = BsdRig::kBuf2 + 0x800;

constexpr u32 kDnsAnswer = 0x0A000001u;  // 10.0.0.1
constexpr u8 kDnsPort = 53;

// A fake DNS server on 127.0.0.1:53. It answers every query with one A
// record and gives NXDOMAIN to a name whose first label starts with "no".
struct FakeDns {
    udp_pcb* pcb = nullptr;
    ip_addr_t address{};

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
        send(from, port, reply);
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

u32 herror_of(BsdRig& rig, u32 base) {
    rig.put32(kTags, bsd::sbtm_getval(bsd::kSbtcHerrno));
    rig.put32(kTags + 4, 0);
    rig.put32(kTags + 8, 0);
    rig.put32(kTags + 12, 0);
    Args args;
    args.a0 = kTags;
    CHECK_EQ(rig.call(base, lvo::SocketBaseTagList, args), 0u);
    return rig.get32(kTags + 4);
}

u32 by_name(BsdRig& rig, u32 base, u32 name) {
    Args args;
    args.a0 = name;
    return rig.call(base, lvo::gethostbyname, args);
}

u32 by_address(BsdRig& rig, u32 base, u32 ip, u32 len, u32 type) {
    rig.put32(kAddress, ip);
    Args args;
    args.a0 = kAddress;
    args.d0 = len;
    args.d1 = type;
    return rig.call(base, lvo::gethostbyaddr, args);
}

i32 gai(BsdRig& rig, u32 base, u32 node, u32 service, u32 hints, u32 result) {
    Args args;
    args.a0 = node;
    args.a1 = service;
    args.a2 = hints;
    args.a3 = result;
    return static_cast<i32>(rig.call(base, lvo::getaddrinfo, args));
}

void free_gai(BsdRig& rig, u32 base, u32 block) {
    Args args;
    args.a0 = block;
    rig.call(base, lvo::freeaddrinfo, args);
}

void put_hints(BsdRig& rig, u32 flags, u32 family, u32 socktype) {
    for (u32 offset = 0; offset < bsd::addrinfo::kSize; offset += 4) {
        rig.put32(kHints + offset, 0);
    }
    rig.put32(kHints + bsd::addrinfo::kFlags, flags);
    rig.put32(kHints + bsd::addrinfo::kFamily, family);
    rig.put32(kHints + bsd::addrinfo::kSocktype, socktype);
}

void put_sockaddr(BsdRig& rig, u32 at, u32 ip, u16 port) {
    rig.put8(at + bsd::sin::kLen, bsd::sin::kSize);
    rig.put8(at + bsd::sin::kFamily, bsd::kAfInet);
    rig.put16(at + bsd::sin::kPort, port);
    rig.put32(at + bsd::sin::kAddr, ip);
    rig.put32(at + 8, 0);
    rig.put32(at + 12, 0);
}

i32 name_info(BsdRig& rig, u32 base, u32 ip, u16 port, u32 host, u32 hostlen, u32 service,
              u32 servlen, u32 flags) {
    put_sockaddr(rig, kSin, ip, port);
    Args args;
    args.a0 = kSin;
    args.d0 = bsd::sin::kSize;
    args.a1 = host;
    args.d1 = hostlen;
    args.a2 = service;
    args.d2 = servlen;
    args.d3 = flags;
    return static_cast<i32>(rig.call(base, lvo::getnameinfo, args));
}

// Gives the loopback interface an address, so that gethostbyaddr has one of
// the machine's own to name.
void set_interface(u32 ip, u32 mask) {
    sock::detail::Locked locked;
    CHECK(locked.ok());
    ip4_addr_t address, netmask, gateway;
    IP4_ADDR(&address, ip >> 24, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
    IP4_ADDR(&netmask, mask >> 24, (mask >> 16) & 0xFF, (mask >> 8) & 0xFF, mask & 0xFF);
    IP4_ADDR(&gateway, ip >> 24, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
    netif_set_addr(netif_list, &address, &netmask, &gateway);
}

void addresses_convert_both_ways() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    rig.str(kText, "10.0.2.15");
    Args args;
    args.a0 = kText;
    CHECK_EQ(rig.call(base, lvo::inet_addr, args), 0x0A00020Fu);
    rig.str(kText, "10.0.2.999");
    CHECK_EQ(rig.call(base, lvo::inet_addr, args), 0xFFFFFFFFu);
    CHECK_EQ(rig.err(base), 0);

    args = Args{};
    args.d0 = 0xC0A80101u;
    const u32 dotted = rig.call(base, lvo::Inet_NtoA, args);
    CHECK_EQ(dotted, scratch_of(base) + bsdsock::kNtoaAt);
    CHECK(rig.read_str(dotted) == "192.168.1.1");

    args = Args{};
    args.d0 = 0x0A00020Fu;
    CHECK_EQ(rig.call(base, lvo::Inet_LnaOf, args), 0x00020Fu);
    CHECK_EQ(rig.call(base, lvo::Inet_NetOf, args), 0x0Au);
    args.d1 = 0x00020Fu;
    CHECK_EQ(rig.call(base, lvo::Inet_MakeAddr, args), 0x0A00020Fu);

    args = Args{};
    args.d0 = 0xC0A80101u;
    CHECK_EQ(rig.call(base, lvo::Inet_LnaOf, args), 1u);
    CHECK_EQ(rig.call(base, lvo::Inet_NetOf, args), 0xC0A801u);
    args.d1 = 1;
    CHECK_EQ(rig.call(base, lvo::Inet_MakeAddr, args), 0xC0A80101u);

    args = Args{};
    args.a0 = kText;
    rig.str(kText, "10.0.2.15");
    CHECK_EQ(rig.call(base, lvo::inet_network, args), 0x0A00020Fu);
    rig.str(kText, "127.1");
    CHECK_EQ(rig.call(base, lvo::inet_network, args), 0x7F01u);

    // A pointer outside memory is EFAULT, not a bus error.
    args.a0 = 0x1000000;
    CHECK_EQ(rig.call(base, lvo::inet_addr, args), 0xFFFFFFFFu);
    CHECK_EQ(rig.err(base), bsd::kEFAULT);
    rig.close(base);
}

void short_address_forms_store_addresses() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const u32 stored = BsdRig::kBuf2;

    rig.str(kText, "127.1");
    Args args;
    args.a0 = kText;
    args.a1 = stored;
    CHECK_EQ(rig.call(base, lvo::inet_aton, args), 1u);
    CHECK_EQ(rig.get32(stored), 0x7F000001u);

    rig.str(kText, "127.0.0.256");
    CHECK_EQ(rig.call(base, lvo::inet_aton, args), 0u);
    args.a1 = 0;
    rig.str(kText, "127.1");
    CHECK_EQ(rig.call(base, lvo::inet_aton, args), 0u);
    CHECK_EQ(rig.err(base), bsd::kEFAULT);

    args = Args{};
    args.d0 = bsd::kAfInet;
    rig.str(kText, "1.2.3.4");
    args.a0 = kText;
    args.a1 = stored;
    CHECK_EQ(rig.call(base, lvo::inet_pton, args), 1u);
    CHECK_EQ(rig.get32(stored), 0x01020304u);
    rig.str(kText, "1.2.3.256");
    CHECK_EQ(rig.call(base, lvo::inet_pton, args), 0u);
    args.d0 = 10;
    CHECK_EQ(rig.call(base, lvo::inet_pton, args), 0xFFFFFFFFu);
    CHECK_EQ(rig.err(base), bsd::kEAFNOSUPPORT);

    rig.put32(stored + 8, 0x01020304u);
    args = Args{};
    args.d0 = bsd::kAfInet;
    args.a0 = stored + 8;
    args.a1 = stored;
    args.d1 = 16;
    CHECK_EQ(rig.call(base, lvo::inet_ntop, args), stored);
    CHECK(rig.read_str(stored) == "1.2.3.4");
    args.d1 = 7;
    CHECK_EQ(rig.call(base, lvo::inet_ntop, args), 0u);
    CHECK_EQ(rig.err(base), bsd::kENOSPC);
    args.d1 = 16;
    args.d0 = 10;
    CHECK_EQ(rig.call(base, lvo::inet_ntop, args), 0u);
    CHECK_EQ(rig.err(base), bsd::kEAFNOSUPPORT);
    rig.close(base);
}

void lookups_fill_the_scratch() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    rig.str(kText, "http");
    rig.str(kText + 16, "tcp");
    rig.str(kText + 32, "udp");

    Args args;
    args.a0 = kText;
    args.a1 = kText + 16;
    const u32 servent = rig.call(base, lvo::getservbyname, args);
    CHECK_EQ(servent, scratch_of(base) + bsdsock::kServentAt);
    CHECK_EQ(rig.get32(servent + bsd::servent::kPort), 80u);
    CHECK(rig.read_str(rig.get32(servent + bsd::servent::kName)) == "http");
    CHECK(rig.read_str(rig.get32(servent + bsd::servent::kProto)) == "tcp");
    const u32 aliases = rig.get32(servent + bsd::servent::kAliases);
    CHECK(rig.read_str(rig.get32(aliases)) == "www");
    CHECK_EQ(rig.get32(aliases + 4), 0u);

    args = Args{};
    args.d0 = 80;
    args.a0 = kText + 16;
    const u32 by_port = rig.call(base, lvo::getservbyport, args);
    CHECK(by_port != 0);
    CHECK_EQ(rig.get32(by_port + bsd::servent::kPort), 80u);

    args.a0 = kText;
    args.a1 = kText + 32;
    CHECK_EQ(rig.call(base, lvo::getservbyname, args), 0u);
    CHECK_EQ(rig.err(base), 0);

    rig.str(kText, "udp");
    args = Args{};
    args.a0 = kText;
    const u32 protoent = rig.call(base, lvo::getprotobyname, args);
    CHECK_EQ(protoent, scratch_of(base) + bsdsock::kProtoentAt);
    CHECK_EQ(rig.get32(protoent + bsd::protoent::kProto), 17u);
    CHECK(rig.read_str(rig.get32(protoent + bsd::protoent::kName)) == "udp");
    const u32 proto_aliases = rig.get32(protoent + bsd::protoent::kAliases);
    CHECK(rig.read_str(rig.get32(proto_aliases)) == "UDP");
    CHECK_EQ(rig.get32(proto_aliases + 4), 0u);

    args = Args{};
    args.d0 = 6;
    const u32 by_number = rig.call(base, lvo::getprotobynumber, args);
    CHECK_EQ(by_number, protoent);
    CHECK_EQ(rig.get32(by_number + bsd::protoent::kProto), 6u);
    CHECK(rig.read_str(rig.get32(by_number + bsd::protoent::kName)) == "tcp");
    rig.close(base);
}

void network_lookups_fill_the_scratch() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    rig.str(kText, "loopback");
    Args args;
    args.a0 = kText;
    const u32 netent = rig.call(base, lvo::getnetbyname, args);
    CHECK_EQ(netent, scratch_of(base) + bsdsock::kNetentAt);
    CHECK_EQ(rig.get32(netent + bsd::netent::kNet), 127u);
    CHECK_EQ(rig.get32(netent + bsd::netent::kAddrtype), bsd::kAfInet);
    CHECK(rig.read_str(rig.get32(netent + bsd::netent::kName)) == "loopback");
    const u32 aliases = rig.get32(netent + bsd::netent::kAliases);
    CHECK(rig.read_str(rig.get32(aliases)) == "loopback-net");
    CHECK_EQ(rig.get32(aliases + 4), 0u);

    args = Args{};
    args.d0 = 127;
    args.d1 = bsd::kAfInet;
    CHECK_EQ(rig.call(base, lvo::getnetbyaddr, args), netent);
    args.d1 = 10;
    CHECK_EQ(rig.call(base, lvo::getnetbyaddr, args), 0u);
    CHECK_EQ(rig.err(base), 0);
    rig.close(base);
}

void getservent_walks_the_table_and_ends_with_null() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    rig.call(base, lvo::setservent, Args{});
    const u32 first = rig.call(base, lvo::getservent, Args{});
    CHECK_EQ(first, scratch_of(base) + bsdsock::kServentAt);
    CHECK_EQ(rig.get32(first + bsd::servent::kPort), 7u);
    CHECK(rig.read_str(rig.get32(first + bsd::servent::kProto)) == "tcp");

    const u32 second = rig.call(base, lvo::getservent, Args{});
    CHECK_EQ(second, first);
    CHECK(rig.read_str(rig.get32(second + bsd::servent::kProto)) == "udp");

    u32 count = 2;
    while (rig.call(base, lvo::getservent, Args{}) != 0) {
        ++count;
    }
    CHECK_EQ(count, netdb::kServiceCount);
    CHECK_EQ(rig.call(base, lvo::getservent, Args{}), 0u);
    CHECK_EQ(rig.err(base), 0);

    rig.call(base, lvo::endservent, Args{});
    const u32 again = rig.call(base, lvo::getservent, Args{});
    CHECK_EQ(again, first);
    CHECK(rig.read_str(rig.get32(again + bsd::servent::kProto)) == "tcp");

    rig.call(base, lvo::setservent, Args{});
    CHECK_EQ(rig.call(base, lvo::getservent, Args{}), first);
    rig.close(base);
}

void protocol_and_network_walks_end_with_null() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    rig.call(base, lvo::setprotoent, Args{});
    const u32 first = rig.call(base, lvo::getprotoent, Args{});
    CHECK_EQ(first, scratch_of(base) + bsdsock::kProtoentAt);
    CHECK(rig.read_str(rig.get32(first + bsd::protoent::kName)) == "ip");
    u32 count = 1;
    while (rig.call(base, lvo::getprotoent, Args{}) != 0) {
        ++count;
    }
    CHECK_EQ(count, netdb::kProtocolCount);
    rig.call(base, lvo::endprotoent, Args{});
    CHECK_EQ(rig.call(base, lvo::getprotoent, Args{}), first);

    rig.call(base, lvo::setnetent, Args{});
    const u32 net = rig.call(base, lvo::getnetent, Args{});
    CHECK_EQ(net, scratch_of(base) + bsdsock::kNetentAt);
    CHECK(rig.read_str(rig.get32(net + bsd::netent::kName)) == "loopback");
    CHECK_EQ(rig.call(base, lvo::getnetent, Args{}), 0u);
    rig.call(base, lvo::endnetent, Args{});
    CHECK_EQ(rig.call(base, lvo::getnetent, Args{}), net);
    rig.close(base);
}

void host_name_and_address() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    Args args;
    args.a0 = kText;
    args.d0 = 64;
    CHECK_EQ(rig.call(base, lvo::gethostname, args), 0u);
    CHECK(rig.read_str(kText) == "hombre");

    args.d0 = 4;
    CHECK_EQ(rig.call(base, lvo::gethostname, args), 0u);
    CHECK(rig.read_str(kText) == "hom");

    args.d0 = 0;
    CHECK_EQ(rig.call(base, lvo::gethostname, args), 0xFFFFFFFFu);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);
    args.d0 = 0xFFFFFFFFu;
    CHECK_EQ(rig.call(base, lvo::gethostname, args), 0xFFFFFFFFu);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);

    const u32 primary = sock::primary_address();
    const u32 expected = primary != 0 ? primary : bsd::kInaddrLoopback;
    CHECK_EQ(rig.call(base, lvo::gethostid, Args{}), expected);
    CHECK(expected != 0);
    rig.close(base);
}

void gai_texts_come_from_the_strings_block() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    Args args;
    args.a0 = static_cast<u32>(-2);
    const u32 unknown_host = rig.call(base, lvo::gai_strerror, args);
    CHECK(unknown_host != 0);
    CHECK(rig.read_str(unknown_host).rfind("hostname nor", 0) == 0);

    args.a0 = 0;
    CHECK(rig.read_str(rig.call(base, lvo::gai_strerror, args)) == "Success");
    args.a0 = 1234;
    CHECK(rig.read_str(rig.call(base, lvo::gai_strerror, args)) == "Unknown error");
    rig.close(base);
}

void local_address_answers() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    Args args;
    args.d0 = 0x7F000001u;
    CHECK_EQ(rig.call(base, lvo::In_LocalAddr, args), 1u);
    args.d0 = 0x08080808u;
    CHECK_EQ(rig.call(base, lvo::In_LocalAddr, args), 0u);
    args.d0 = 0x7F000001u;
    CHECK_EQ(rig.call(base, lvo::In_CanForward, args), 0u);
    rig.close(base);
}

void syslog_formats_longs_and_strings() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    Clock clock;
    set_clock(clock, 5000000);

    rig.str(kText, "tag");
    set_tag(rig, base, bsd::kSbtcLogtagptr, kText);
    rig.str(kText + 32, "ok");
    rig.str(kText + 64, "%ld %s 0x%X %c %% %o");
    rig.put32(kArgs, static_cast<u32>(-5));
    rig.put32(kArgs + 4, kText + 32);
    rig.put32(kArgs + 8, 0xBEEFu);
    rig.put32(kArgs + 12, 'Z');
    rig.put32(kArgs + 16, 0755u);

    Args args;
    args.d0 = 3;
    args.a0 = kText + 64;
    args.a1 = kArgs;
    rig.call(base, lvo::vsyslog, args);
    std::vector<std::string> lines = syslog_lines();
    CHECK_EQ(lines.size(), 1u);
    CHECK(lines[0] == "syslog: tag: -5 ok 0xBEEF Z % 755");

    set_tag(rig, base, bsd::kSbtcErrno, 61);
    rig.str(kText + 64, "err=%m");
    args.a1 = 0;
    rig.call(base, lvo::vsyslog, args);
    lines = syslog_lines();
    CHECK_EQ(lines.size(), 2u);
    CHECK(lines[1] == "syslog: tag: err=Connection refused");

    // Width, the zero and left flags, and the precision of a string.
    rig.str(kText + 64, "|%5d|%-4s|%.2s|%08x|");
    rig.put32(kArgs, 42);
    rig.put32(kArgs + 4, kText + 32);
    rig.put32(kArgs + 8, kText + 32);
    rig.put32(kArgs + 12, 0xBEEFu);
    args.a1 = kArgs;
    rig.call(base, lvo::vsyslog, args);
    lines = syslog_lines();
    CHECK_EQ(lines.size(), 3u);
    CHECK(lines[2] == "syslog: tag: |   42|ok  |ok|0000beef|");

    set_tag(rig, base, bsd::kSbtcLogmask, 1u << 3);
    args.d0 = 4;
    rig.call(base, lvo::vsyslog, args);
    CHECK_EQ(syslog_lines().size(), 3u);

    clear_clock();
    rig.close(base);
}

void syslog_lines_cannot_forge_other_lines() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    Clock clock;
    set_clock(clock, 6000000);

    rig.str(kText, "x\npanic: y%s");
    rig.str(kText + 32, "\r");
    rig.put32(kArgs, kText + 32);
    Args args;
    args.d0 = 3;
    args.a0 = kText;
    args.a1 = kArgs;
    rig.call(base, lvo::vsyslog, args);

    const std::vector<std::string> lines = syslog_lines();
    CHECK_EQ(lines.size(), 1u);
    CHECK(lines[0] == "syslog: x?panic: y?");
    CHECK(lines[0].find('\n') == std::string::npos);
    CHECK(lines[0].find("panic: y") != std::string::npos);

    clear_clock();
    rig.close(base);
}

void syslog_drops_beyond_twenty_lines_a_second() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    Clock clock;
    set_clock(clock, 10000000);

    rig.str(kText, "line %d");
    Args args;
    args.d0 = 3;
    args.a0 = kText;
    args.a1 = kArgs;
    for (u32 i = 0; i < 25; ++i) {
        rig.put32(kArgs, i);
        rig.call(base, lvo::vsyslog, args);
    }
    std::vector<std::string> lines = syslog_lines();
    CHECK_EQ(lines.size(), 20u);
    CHECK(lines[19] == "syslog: line 19");

    set_clock(clock, 11000000);
    rig.put32(kArgs, 25);
    rig.call(base, lvo::vsyslog, args);
    lines = syslog_lines();
    CHECK_EQ(lines.size(), 22u);
    CHECK(lines[20] == "syslog: 5 lines dropped");
    CHECK(lines[21] == "syslog: line 25");

    clear_clock();
    rig.close(base);
}

void numeric_names_need_no_lookup(FakeDns& server) {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    {
        sock::detail::Locked locked;
        CHECK(locked.ok());
        dns_setserver(0, nullptr);
    }

    rig.str(kText, "10.0.2.15");
    const u32 hostent = by_name(rig, base, kText);
    CHECK_EQ(hostent, scratch_of(base) + bsdsock::kHostentAt);
    CHECK_EQ(rig.get32(rig.get32(rig.get32(hostent + bsd::hostent::kAddrList))), 0x0A00020Fu);

    rig.str(kText, "3232235777");
    const u32 whole = by_name(rig, base, kText);
    CHECK(whole != 0);
    CHECK_EQ(rig.get32(rig.get32(rig.get32(whole + bsd::hostent::kAddrList))), 0xC0A80101u);

    // The short form is no address here, and with no resolver no name.
    rig.str(kText, "127.1");
    CHECK_EQ(by_name(rig, base, kText), 0u);
    CHECK_EQ(herror_of(rig, base), static_cast<u32>(bsd::kTryAgain));

    server.use();
    rig.close(base);
}

// The first 255 characters of a longer name may be the name of another host,
// so such a name is not looked up at all.
void an_over_long_name_is_refused() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    const std::string name(300, 'a');
    rig.str(kText, name.c_str());
    CHECK_EQ(by_name(rig, base, kText), 0u);
    CHECK_EQ(herror_of(rig, base), static_cast<u32>(bsd::kHostNotFound));
    CHECK_EQ(rig.err(base), bsd::kENAMETOOLONG);

    rig.close(base);
}

void localhost_resolves() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    rig.str(kText, "localhost");
    const u32 hostent = by_name(rig, base, kText);
    CHECK_EQ(hostent, scratch_of(base) + bsdsock::kHostentAt);
    CHECK(rig.read_str(rig.get32(hostent + bsd::hostent::kName)) == "localhost");
    CHECK_EQ(rig.get32(rig.get32(rig.get32(hostent + bsd::hostent::kAddrList))), bsd::kInaddrLoopback);

    rig.str(kText, "hombre");
    const u32 own = by_name(rig, base, kText);
    CHECK(own != 0);
    CHECK(rig.read_str(rig.get32(own + bsd::hostent::kName)) == "hombre");
    CHECK_EQ(rig.get32(rig.get32(rig.get32(own + bsd::hostent::kAddrList))), bsd::kInaddrLoopback);
    rig.close(base);
}

void a_name_resolves_through_the_server() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    rig.str(kText, "host.example.test");

    u32 hostent = 1;
    std::function<void()> body = [&] {
        hostent = by_name(rig, base, kText);
    };
    rig.start("resolve-name", body);
    CHECK(exec_rig::g_exec.yield_in_native());
    for (u32 turn = 0; turn < 1000 && hostent == 1; ++turn) {
        rig.pump(1);
        exec_rig::g_exec.yield_in_native();
    }
    CHECK(hostent != 0);
    CHECK(hostent != 1);
    CHECK_EQ(rig.get32(rig.get32(rig.get32(hostent + bsd::hostent::kAddrList))), kDnsAnswer);
    CHECK(rig.read_str(rig.get32(hostent + bsd::hostent::kName)) == "host.example.test");
    rig.close(base);
}

void an_unknown_name_sets_host_not_found() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    rig.str(kText, "no-such.example.test");

    u32 answer = 1;
    std::function<void()> body = [&] {
        answer = by_name(rig, base, kText);
    };
    rig.start("resolve-unknown", body);
    CHECK(exec_rig::g_exec.yield_in_native());
    for (u32 turn = 0; turn < 1000 && answer == 1; ++turn) {
        rig.pump(1);
        exec_rig::g_exec.yield_in_native();
    }
    CHECK_EQ(answer, 0u);
    CHECK_EQ(herror_of(rig, base), static_cast<u32>(bsd::kHostNotFound));
    rig.close(base);
}

void hostent_layout_in_the_scratch() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    rig.str(kText, "localhost");

    const u32 hostent = by_name(rig, base, kText);
    const u32 scratch = scratch_of(base);
    CHECK_EQ(hostent, scratch + bsdsock::kHostentAt);
    CHECK_EQ(rig.get32(hostent + bsd::hostent::kName), scratch + 36);
    CHECK(rig.read_str(scratch + 36) == "localhost");
    CHECK_EQ(rig.get32(hostent + bsd::hostent::kAliases), scratch + 20);
    CHECK_EQ(rig.get32(scratch + 20), 0u);
    CHECK_EQ(rig.get32(hostent + bsd::hostent::kAddrtype), bsd::kAfInet);
    CHECK_EQ(rig.get32(hostent + bsd::hostent::kLength), 4u);
    CHECK_EQ(rig.get32(hostent + bsd::hostent::kAddrList), scratch + 24);
    CHECK_EQ(rig.get32(scratch + 24), scratch + 32);
    CHECK_EQ(rig.get32(scratch + 28), 0u);
    CHECK_EQ(rig.get32(scratch + 32), bsd::kInaddrLoopback);
    rig.close(base);
}

void the_reentrant_form_uses_the_callers_buffer() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    rig.str(kText, "localhost");

    Args args;
    args.a0 = kText;
    args.a1 = kHostent;
    args.a2 = kHostBuffer;
    args.d0 = 64;
    args.a3 = kError;
    CHECK_EQ(rig.call(base, lvo::gethostbyname_r, args), kHostent);
    CHECK_EQ(rig.get32(kError), 0u);
    CHECK_EQ(rig.get32(kHostent + bsd::hostent::kName), kHostBuffer + 16);
    CHECK(rig.read_str(kHostBuffer + 16) == "localhost");
    CHECK_EQ(rig.get32(kHostent + bsd::hostent::kAliases), kHostBuffer);
    CHECK_EQ(rig.get32(kHostBuffer), 0u);
    CHECK_EQ(rig.get32(kHostent + bsd::hostent::kAddrList), kHostBuffer + 4);
    CHECK_EQ(rig.get32(kHostBuffer + 4), kHostBuffer + 12);
    CHECK_EQ(rig.get32(kHostBuffer + 8), 0u);
    CHECK_EQ(rig.get32(kHostBuffer + 12), bsd::kInaddrLoopback);
    rig.close(base);
}

void a_short_reentrant_buffer_is_erange() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    rig.str(kText, "localhost");

    Args args;
    args.a0 = kText;
    args.a1 = kHostent;
    args.a2 = kHostBuffer;
    args.a3 = kError;
    args.d0 = 25;
    CHECK_EQ(rig.call(base, lvo::gethostbyname_r, args), 0u);
    CHECK_EQ(rig.err(base), bsd::kERANGE);
    CHECK_EQ(rig.get32(kError), static_cast<u32>(bsd::kNetdbInternal));

    args.d0 = 26;
    CHECK_EQ(rig.call(base, lvo::gethostbyname_r, args), kHostent);
    CHECK_EQ(rig.get32(kError), 0u);
    rig.close(base);
}

void getaddrinfo_gives_stream_and_datagram_entries() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    rig.str(kText, "127.0.0.1");
    rig.str(kText + 32, "80");

    CHECK_EQ(gai(rig, base, kText, kText + 32, 0, kResult), 0);
    const u32 first = rig.get32(kResult);
    CHECK(first != 0);
    const u32 second = rig.get32(first + bsd::addrinfo::kNext);
    CHECK(second != 0);
    CHECK_EQ(rig.get32(first + bsd::addrinfo::kFamily), bsd::kAfInet);
    CHECK_EQ(rig.get32(first + bsd::addrinfo::kSocktype), bsd::kSockStream);
    CHECK_EQ(rig.get32(first + bsd::addrinfo::kProtocol), bsd::kIpprotoTcp);
    CHECK_EQ(rig.get32(first + bsd::addrinfo::kAddrlen), bsd::sin::kSize);
    CHECK_EQ(rig.get32(first + bsd::addrinfo::kCanonname), 0u);
    const u32 sin = rig.get32(first + bsd::addrinfo::kAddr);
    CHECK_EQ(sin, first + 32);
    CHECK_EQ(rig.get8(sin + bsd::sin::kLen), bsd::sin::kSize);
    CHECK_EQ(rig.get8(sin + bsd::sin::kFamily), bsd::kAfInet);
    CHECK_EQ(rig.get16(sin + bsd::sin::kPort), 80u);
    CHECK_EQ(rig.get32(sin + bsd::sin::kAddr), bsd::kInaddrLoopback);

    CHECK_EQ(rig.get32(second + bsd::addrinfo::kSocktype), bsd::kSockDgram);
    CHECK_EQ(rig.get32(second + bsd::addrinfo::kProtocol), bsd::kIpprotoUdp);
    CHECK_EQ(rig.get32(second + bsd::addrinfo::kNext), 0u);
    CHECK_EQ(rig.get16(rig.get32(second + bsd::addrinfo::kAddr) + bsd::sin::kPort), 80u);
    free_gai(rig, base, first);
    rig.close(base);
}

void getaddrinfo_with_hints_gives_one() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    rig.str(kText, "127.0.0.1");
    rig.str(kText + 32, "80");

    put_hints(rig, 0, bsd::kAfInet, bsd::kSockDgram);
    CHECK_EQ(gai(rig, base, kText, kText + 32, kHints, kResult), 0);
    const u32 only = rig.get32(kResult);
    CHECK(only != 0);
    CHECK_EQ(rig.get32(only + bsd::addrinfo::kSocktype), bsd::kSockDgram);
    CHECK_EQ(rig.get32(only + bsd::addrinfo::kProtocol), bsd::kIpprotoUdp);
    CHECK_EQ(rig.get32(only + bsd::addrinfo::kNext), 0u);
    free_gai(rig, base, only);

    put_hints(rig, 8, 0, 0);
    CHECK_EQ(gai(rig, base, kText, kText + 32, kHints, kResult), bsd::kEaiBadflags);
    put_hints(rig, 0, 10, 0);
    CHECK_EQ(gai(rig, base, kText, kText + 32, kHints, kResult), bsd::kEaiFamily);
    put_hints(rig, 0, bsd::kAfInet, 3);
    CHECK_EQ(gai(rig, base, kText, kText + 32, kHints, kResult), bsd::kEaiSocktype);
    rig.close(base);
}

void getaddrinfo_passive_without_a_node_is_any() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    rig.str(kText, "80");

    CHECK_EQ(gai(rig, base, 0, 0, 0, kResult), bsd::kEaiNoname);

    put_hints(rig, bsd::kAiPassive, bsd::kAfInet, 0);
    CHECK_EQ(gai(rig, base, 0, kText, kHints, kResult), 0);
    const u32 any = rig.get32(kResult);
    CHECK(any != 0);
    CHECK_EQ(rig.get32(rig.get32(any + bsd::addrinfo::kAddr) + bsd::sin::kAddr),
             bsd::kInaddrAny);
    free_gai(rig, base, any);

    put_hints(rig, 0, bsd::kAfInet, 0);
    CHECK_EQ(gai(rig, base, 0, kText, kHints, kResult), 0);
    const u32 local = rig.get32(kResult);
    CHECK(local != 0);
    CHECK_EQ(rig.get32(rig.get32(local + bsd::addrinfo::kAddr) + bsd::sin::kAddr),
             bsd::kInaddrLoopback);
    free_gai(rig, base, local);
    rig.close(base);
}

void numeric_host_flag_refuses_names() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    rig.str(kText, "host.example.test");
    rig.str(kText + 32, "80");

    put_hints(rig, bsd::kAiNumerichost, bsd::kAfInet, bsd::kSockStream);
    CHECK_EQ(gai(rig, base, kText, kText + 32, kHints, kResult), bsd::kEaiNoname);

    rig.str(kText, "10.0.2.15");
    CHECK_EQ(gai(rig, base, kText, kText + 32, kHints, kResult), 0);
    const u32 first = rig.get32(kResult);
    CHECK(first != 0);
    CHECK_EQ(rig.get32(rig.get32(first + bsd::addrinfo::kAddr) + bsd::sin::kAddr),
             0x0A00020Fu);
    free_gai(rig, base, first);
    rig.close(base);
}

void an_unknown_service_is_eai_service() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    rig.str(kText, "127.0.0.1");
    rig.str(kText + 32, "nosuchservice");

    CHECK_EQ(gai(rig, base, kText, kText + 32, 0, kResult), bsd::kEaiService);

    put_hints(rig, bsd::kAiNumericserv, bsd::kAfInet, bsd::kSockStream);
    CHECK_EQ(gai(rig, base, kText, kText + 32, kHints, kResult), bsd::kEaiNoname);

    rig.str(kText + 32, "http");
    CHECK_EQ(gai(rig, base, kText, kText + 32, 0, kResult), 0);
    const u32 first = rig.get32(kResult);
    CHECK(first != 0);
    CHECK_EQ(rig.get16(rig.get32(first + bsd::addrinfo::kAddr) + bsd::sin::kPort), 80u);
    free_gai(rig, base, first);
    rig.close(base);
}

void freeaddrinfo_returns_the_memory() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    rig.str(kText, "127.0.0.1");
    rig.str(kText + 32, "80");
    const u32 before = exec_rig::g_exec.free_bytes();

    CHECK_EQ(gai(rig, base, kText, kText + 32, 0, kResult), 0);
    const u32 block = rig.get32(kResult);
    CHECK(block != 0);
    CHECK(exec_rig::g_exec.free_bytes() < before);

    free_gai(rig, base, block);
    CHECK_EQ(exec_rig::g_exec.free_bytes(), before);
    rig.close(base);
}

void freeaddrinfo_of_a_foreign_pointer_does_nothing() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const u32 before = exec_rig::g_exec.free_bytes();

    free_gai(rig, base, kText);
    free_gai(rig, base, kText + 0x80);
    CHECK_EQ(exec_rig::g_exec.free_bytes(), before);

    u32 lines = 0;
    for (const std::string& line : exec_rig::g_lines) {
        if (line.find("freeaddrinfo ignores") != std::string::npos) {
            ++lines;
        }
    }
    CHECK_EQ(lines, 1u);
    rig.close(base);
}

void getnameinfo_numeric_and_named() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    CHECK_EQ(name_info(rig, base, bsd::kInaddrLoopback, 80, kHostText, 32, kHostText + 64, 32, 0),
             0);
    CHECK(rig.read_str(kHostText) == "localhost");
    CHECK(rig.read_str(kHostText + 64) == "http");

    CHECK_EQ(name_info(rig, base, bsd::kInaddrLoopback, 80, kHostText, 32, kHostText + 64, 32,
                       bsd::kNiNumerichost | bsd::kNiNumericserv), 0);
    CHECK(rig.read_str(kHostText) == "127.0.0.1");
    CHECK(rig.read_str(kHostText + 64) == "80");

    CHECK_EQ(name_info(rig, base, 0x08080808u, 53, kHostText, 32, kHostText + 64, 32, 0), 0);
    CHECK(rig.read_str(kHostText) == "8.8.8.8");
    CHECK(rig.read_str(kHostText + 64) == "domain");

    CHECK_EQ(name_info(rig, base, 0x08080808u, 53, kHostText, 32, kHostText + 64, 32,
                       bsd::kNiDgram | bsd::kNiNumericserv), 0);
    CHECK(rig.read_str(kHostText + 64) == "53");

    rig.str(kHostText + 64, "xxxx");
    CHECK_EQ(name_info(rig, base, 0x08080808u, 1234, 0, 0, kHostText + 64, 32, 0), 0);
    CHECK(rig.read_str(kHostText + 64) == "1234");

    rig.str(kHostText + 64, "xxxx");
    CHECK_EQ(name_info(rig, base, 0x08080808u, 1234, kHostText, 32, kHostText + 64, 0, 0), 0);
    CHECK(rig.read_str(kHostText + 64) == "xxxx");

    CHECK_EQ(name_info(rig, base, bsd::kInaddrLoopback, 80, kHostText, 8, kHostText + 64, 32, 0),
             bsd::kEaiMemory);

    put_sockaddr(rig, kSin, bsd::kInaddrLoopback, 80);
    Args args;
    args.a0 = kSin;
    args.d0 = 4;
    CHECK_EQ(static_cast<i32>(rig.call(base, lvo::getnameinfo, args)), bsd::kEaiFamily);
    rig.close(base);
}

void getnameinfo_namereqd_without_a_name_is_eai_noname() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    CHECK_EQ(name_info(rig, base, 0x08080808u, 53, kHostText, 32, kHostText + 64, 32,
                       bsd::kNiNamereqd), bsd::kEaiNoname);
    CHECK_EQ(name_info(rig, base, bsd::kInaddrLoopback, 80, kHostText, 32, kHostText + 64, 32,
                       bsd::kNiNamereqd), 0);
    CHECK(rig.read_str(kHostText) == "localhost");
    rig.close(base);
}

void gethostbyaddr_knows_only_local_names() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    const u32 local = by_address(rig, base, bsd::kInaddrLoopback, 4, bsd::kAfInet);
    CHECK_EQ(local, scratch_of(base) + bsdsock::kHostentAt);
    CHECK(rig.read_str(rig.get32(local + bsd::hostent::kName)) == "localhost");
    CHECK_EQ(rig.get32(rig.get32(rig.get32(local + bsd::hostent::kAddrList))), bsd::kInaddrLoopback);
    CHECK_EQ(rig.get32(local + bsd::hostent::kAddrtype), bsd::kAfInet);
    CHECK_EQ(rig.get32(local + bsd::hostent::kLength), 4u);

    set_interface(0x0A00020Fu, 0xFFFFFF00u);
    const u32 own = by_address(rig, base, 0x0A00020Fu, 4, bsd::kAfInet);
    set_interface(bsd::kInaddrLoopback, 0xFF000000u);
    CHECK(own != 0);
    CHECK(rig.read_str(rig.get32(own + bsd::hostent::kName)) == "hombre");
    CHECK_EQ(rig.get32(rig.get32(rig.get32(own + bsd::hostent::kAddrList))), 0x0A00020Fu);

    CHECK_EQ(by_address(rig, base, 0x08080808u, 4, bsd::kAfInet), 0u);
    CHECK_EQ(herror_of(rig, base), static_cast<u32>(bsd::kHostNotFound));

    CHECK_EQ(by_address(rig, base, bsd::kInaddrLoopback, 5, bsd::kAfInet), 0u);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);
    CHECK_EQ(herror_of(rig, base), static_cast<u32>(bsd::kNoRecovery));

    CHECK_EQ(by_address(rig, base, bsd::kInaddrLoopback, 4, bsd::kSockStream), 0u);
    CHECK_EQ(herror_of(rig, base), static_cast<u32>(bsd::kNoRecovery));

    rig.put32(kAddress, bsd::kInaddrLoopback);
    Args args;
    args.a0 = kAddress;
    args.d0 = 4;
    args.d1 = bsd::kAfInet;
    args.a1 = kHostent;
    args.a2 = kHostBuffer;
    args.d2 = 64;
    args.a3 = kError;
    CHECK_EQ(rig.call(base, lvo::gethostbyaddr_r, args), kHostent);
    CHECK_EQ(rig.get32(kError), 0u);
    CHECK(rig.read_str(rig.get32(kHostent + bsd::hostent::kName)) == "localhost");
    CHECK_EQ(rig.get32(rig.get32(rig.get32(kHostent + bsd::hostent::kAddrList))), bsd::kInaddrLoopback);
    rig.close(base);
}

}

int main() {
    bsdsocket_rig::stack();
    FakeDns server;
    server.install();
    addresses_convert_both_ways();
    short_address_forms_store_addresses();
    lookups_fill_the_scratch();
    network_lookups_fill_the_scratch();
    getservent_walks_the_table_and_ends_with_null();
    protocol_and_network_walks_end_with_null();
    host_name_and_address();
    gai_texts_come_from_the_strings_block();
    local_address_answers();
    syslog_formats_longs_and_strings();
    syslog_lines_cannot_forge_other_lines();
    syslog_drops_beyond_twenty_lines_a_second();
    numeric_names_need_no_lookup(server);
    an_over_long_name_is_refused();
    localhost_resolves();
    a_name_resolves_through_the_server();
    an_unknown_name_sets_host_not_found();
    hostent_layout_in_the_scratch();
    the_reentrant_form_uses_the_callers_buffer();
    a_short_reentrant_buffer_is_erange();
    getaddrinfo_gives_stream_and_datagram_entries();
    getaddrinfo_with_hints_gives_one();
    getaddrinfo_passive_without_a_node_is_any();
    numeric_host_flag_refuses_names();
    an_unknown_service_is_eai_service();
    freeaddrinfo_returns_the_memory();
    freeaddrinfo_of_a_foreign_pointer_does_nothing();
    getnameinfo_numeric_and_named();
    getnameinfo_namereqd_without_a_name_is_eai_noname();
    gethostbyaddr_knows_only_local_names();
    server.stop();
    return check::finish("test_bsdsocket_netdb");
}
