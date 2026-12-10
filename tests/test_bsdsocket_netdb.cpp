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

// Address conversion, the service, protocol and network databases, the
// host's own name and address, and the syslog lines.

#include "bsdsocket_rig.hpp"
#include "net/netdb_table.hpp"

#include <string>
#include <vector>

using hombre::u32;
using hombre::u64;
using bsdsocket_rig::Args;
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

}

int main() {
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
    return check::finish("test_bsdsocket_netdb");
}
