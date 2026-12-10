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

// The socket calls of bsdsocket.library: making, naming, connecting,
// shutting down and closing sockets, their options, and passing a socket to
// another base.

#include "bsdsocket_rig.hpp"

using hombre::i32;
using hombre::u16;
using hombre::u32;
using hombre::u8;
using bsdsocket_rig::Args;
using bsdsocket_rig::BsdRig;
namespace bsd = hombre::bsd;
namespace bsdsock = hombre::bsdsock;
namespace lvo = hombre::bsdsocket_lvo;
namespace sock = hombre::net::sock;

namespace {

constexpr u32 kAddr = BsdRig::kBuf;
constexpr u32 kLen = kAddr + 16;
constexpr u32 kValue = kAddr + 32;
constexpr u32 kTags = kAddr + 64;

struct Endpoint {
    u32 ip = 0;
    u16 port = 0;
};

void put_sockaddr(BsdRig& rig, u32 at, u32 ip, u16 port) {
    rig.put8(at, bsd::sin::kSize);
    rig.put8(at + bsd::sin::kFamily, bsd::kAfInet);
    rig.put16(at + bsd::sin::kPort, port);
    rig.put32(at + bsd::sin::kAddr, ip);
    rig.put32(at + 8, 0);
    rig.put32(at + 12, 0);
}

i32 open_socket(BsdRig& rig, u32 base, u32 type, u32 protocol) {
    Args args;
    args.d0 = bsd::kAfInet;
    args.d1 = type;
    args.d2 = protocol;
    return static_cast<i32>(rig.call(base, lvo::socket, args));
}

i32 bind_fd(BsdRig& rig, u32 base, i32 fd, u32 ip, u16 port) {
    put_sockaddr(rig, kAddr, ip, port);
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = kAddr;
    args.d1 = bsd::sin::kSize;
    return static_cast<i32>(rig.call(base, lvo::bind, args));
}

i32 listen_fd(BsdRig& rig, u32 base, i32 fd, u32 backlog) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.d1 = backlog;
    return static_cast<i32>(rig.call(base, lvo::listen, args));
}

i32 connect_fd(BsdRig& rig, u32 base, i32 fd, u32 ip, u16 port) {
    put_sockaddr(rig, kAddr, ip, port);
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = kAddr;
    args.d1 = bsd::sin::kSize;
    return static_cast<i32>(rig.call(base, lvo::connect, args));
}

i32 accept_fd(BsdRig& rig, u32 base, i32 fd) {
    rig.put32(kLen, bsd::sin::kSize);
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = kAddr;
    args.a1 = kLen;
    return static_cast<i32>(rig.call(base, lvo::accept, args));
}

// The address a socket names itself or its peer by; offset is getsockname
// or getpeername.
Endpoint name_of(BsdRig& rig, u32 base, i32 fd, u32 offset) {
    rig.put32(kLen, bsd::sin::kSize);
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = kAddr;
    args.a1 = kLen;
    CHECK_EQ(static_cast<i32>(rig.call(base, offset, args)), 0);
    return Endpoint{rig.get32(kAddr + bsd::sin::kAddr),
                    static_cast<u16>(rig.get16(kAddr + bsd::sin::kPort))};
}

i32 close_fd(BsdRig& rig, u32 base, i32 fd) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    return static_cast<i32>(rig.call(base, lvo::CloseSocket, args));
}

i32 dup2_fd(BsdRig& rig, u32 base, i32 old_fd, i32 new_fd) {
    Args args;
    args.d0 = static_cast<u32>(old_fd);
    args.d1 = static_cast<u32>(new_fd);
    return static_cast<i32>(rig.call(base, lvo::Dup2Socket, args));
}

i32 release_fd(BsdRig& rig, u32 base, i32 fd, i32 id) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.d1 = static_cast<u32>(id);
    return static_cast<i32>(rig.call(base, lvo::ReleaseSocket, args));
}

i32 release_copy_fd(BsdRig& rig, u32 base, i32 fd, i32 id) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.d1 = static_cast<u32>(id);
    return static_cast<i32>(rig.call(base, lvo::ReleaseCopyOfSocket, args));
}

i32 obtain_fd(BsdRig& rig, u32 base, i32 id, u32 type) {
    Args args;
    args.d0 = static_cast<u32>(id);
    args.d1 = bsd::kAfInet;
    args.d2 = type;
    args.d3 = 0;
    return static_cast<i32>(rig.call(base, lvo::ObtainSocket, args));
}

i32 ioctl_fd(BsdRig& rig, u32 base, i32 fd, u32 request, u32 arg) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.d1 = request;
    args.a0 = arg;
    return static_cast<i32>(rig.call(base, lvo::IoctlSocket, args));
}

i32 set_option_long(BsdRig& rig, u32 base, i32 fd, u32 level, u32 name, u32 value) {
    rig.put32(kValue, value);
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.d1 = level;
    args.d2 = name;
    args.a0 = kValue;
    args.d3 = 4;
    return static_cast<i32>(rig.call(base, lvo::setsockopt, args));
}

i32 set_option_pair(BsdRig& rig, u32 base, i32 fd, u32 level, u32 name, u32 first, u32 second) {
    rig.put32(kValue, first);
    rig.put32(kValue + 4, second);
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.d1 = level;
    args.d2 = name;
    args.a0 = kValue;
    args.d3 = 8;
    return static_cast<i32>(rig.call(base, lvo::setsockopt, args));
}

i32 get_option_long(BsdRig& rig, u32 base, i32 fd, u32 level, u32 name, u32& value) {
    rig.put32(kLen, 4);
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.d1 = level;
    args.d2 = name;
    args.a0 = kValue;
    args.a1 = kLen;
    const i32 error = static_cast<i32>(rig.call(base, lvo::getsockopt, args));
    value = rig.get32(kValue);
    return error;
}

i32 get_option_pair(BsdRig& rig, u32 base, i32 fd, u32 level, u32 name, u32& first, u32& second) {
    rig.put32(kLen, 8);
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.d1 = level;
    args.d2 = name;
    args.a0 = kValue;
    args.a1 = kLen;
    const i32 error = static_cast<i32>(rig.call(base, lvo::getsockopt, args));
    first = rig.get32(kValue);
    second = rig.get32(kValue + 4);
    return error;
}

u32 set_dtablesize(BsdRig& rig, u32 base, u32 value) {
    rig.put32(kTags, bsd::sbtm_setval(bsd::kSbtcDtablesize));
    rig.put32(kTags + 4, value);
    rig.put32(kTags + 8, 0);
    rig.put32(kTags + 12, 0);
    Args args;
    args.a0 = kTags;
    return rig.call(base, lvo::SocketBaseTagList, args);
}

// The socket core's handle behind a descriptor of the library.
sock::Handle handle_for(BsdRig& rig, u32 base, i32 fd) {
    rig.cpu().a[6] = base;
    bsdsock::Call call(rig.library(), rig.m, lvo::Errno);
    CHECK(call.ok());
    const sock::Handle h = call.socket(fd);
    CHECK(h.generation != 0);
    return h;
}

void socket_checks_domain_type_and_protocol() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    const i32 stream = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(stream >= 0);
    CHECK_EQ(close_fd(rig, base, stream), 0);

    const i32 tcp = open_socket(rig, base, bsd::kSockStream, bsd::kIpprotoTcp);
    CHECK(tcp >= 0);
    CHECK_EQ(close_fd(rig, base, tcp), 0);

    const i32 datagram = open_socket(rig, base, bsd::kSockDgram, 0);
    CHECK(datagram >= 0);
    CHECK_EQ(close_fd(rig, base, datagram), 0);

    const i32 udp = open_socket(rig, base, bsd::kSockDgram, bsd::kIpprotoUdp);
    CHECK(udp >= 0);
    CHECK_EQ(close_fd(rig, base, udp), 0);

    CHECK_EQ(open_socket(rig, base, bsd::kSockStream, 1), -1);
    CHECK_EQ(open_socket(rig, base, bsd::kSockDgram, bsd::kIpprotoTcp), -1);
    CHECK_EQ(rig.err(base), bsd::kEPROTONOSUPPORT);

    CHECK_EQ(open_socket(rig, base, bsd::kSockRaw, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kESOCKTNOSUPPORT);

    Args wrong;
    wrong.d0 = 1;
    wrong.d1 = bsd::kSockStream;
    CHECK_EQ(rig.call(base, lvo::socket, wrong), 0xFFFFFFFFu);
    CHECK_EQ(rig.err(base), bsd::kEAFNOSUPPORT);

    rig.close(base);
}

void a_loopback_connection_is_made_and_accepted() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    const i32 listener = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(listener >= 0);
    CHECK_EQ(bind_fd(rig, base, listener, bsd::kInaddrLoopback, 0), 0);
    CHECK_EQ(listen_fd(rig, base, listener, 5), 0);

    const Endpoint bound = name_of(rig, base, listener, lvo::getsockname);
    CHECK(bound.port != 0);
    CHECK_EQ(bound.ip, bsd::kInaddrLoopback);

    const i32 client = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(client >= 0);
    CHECK_EQ(connect_fd(rig, base, client, bsd::kInaddrLoopback, bound.port), 0);

    const i32 server = accept_fd(rig, base, listener);
    CHECK(server >= 0);
    CHECK(server != client && server != listener);

    const Endpoint local = name_of(rig, base, client, lvo::getsockname);
    CHECK(local.port != 0);
    CHECK_EQ(local.ip, bsd::kInaddrLoopback);

    // The accepted socket's peer is the client, not the listener.
    const Endpoint peer = name_of(rig, base, server, lvo::getpeername);
    CHECK_EQ(peer.ip, bsd::kInaddrLoopback);
    CHECK_EQ(peer.port, local.port);

    CHECK_EQ(close_fd(rig, base, server), 0);
    CHECK_EQ(close_fd(rig, base, client), 0);
    CHECK_EQ(close_fd(rig, base, listener), 0);
    rig.close(base);
}

void a_full_descriptor_table_is_emfile() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    CHECK_EQ(set_dtablesize(rig, base, 2), 0u);

    const i32 first = open_socket(rig, base, bsd::kSockStream, 0);
    const i32 second = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK_EQ(first, 0);
    CHECK_EQ(second, 1);
    CHECK_EQ(open_socket(rig, base, bsd::kSockStream, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEMFILE);

    // The refused socket left nothing behind: its slot answers again.
    CHECK_EQ(close_fd(rig, base, first), 0);
    const i32 again = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK_EQ(again, 0);
    CHECK_EQ(close_fd(rig, base, again), 0);
    CHECK_EQ(close_fd(rig, base, second), 0);
    rig.close(base);
}

void dup2_closes_the_target_and_shares_the_socket() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    const i32 stream = open_socket(rig, base, bsd::kSockStream, 0);
    const i32 datagram = open_socket(rig, base, bsd::kSockDgram, 0);
    CHECK_EQ(stream, 0);
    CHECK_EQ(datagram, 1);

    u32 type = 0;
    CHECK_EQ(dup2_fd(rig, base, stream, datagram), datagram);
    CHECK_EQ(get_option_long(rig, base, datagram, bsd::kSolSocket, bsd::kSoType, type), 0);
    CHECK_EQ(type, bsd::kSockStream);

    // Closing the original descriptor leaves the duplicate working.
    CHECK_EQ(close_fd(rig, base, stream), 0);
    CHECK_EQ(get_option_long(rig, base, datagram, bsd::kSolSocket, bsd::kSoType, type), 0);
    CHECK_EQ(type, bsd::kSockStream);

    CHECK_EQ(dup2_fd(rig, base, datagram, -1), 0);
    CHECK_EQ(get_option_long(rig, base, 0, bsd::kSolSocket, bsd::kSoType, type), 0);
    CHECK_EQ(type, bsd::kSockStream);

    CHECK_EQ(dup2_fd(rig, base, datagram, datagram), datagram);
    CHECK_EQ(dup2_fd(rig, base, -1, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEBADF);
    CHECK_EQ(dup2_fd(rig, base, 0, 64), -1);
    CHECK_EQ(rig.err(base), bsd::kEBADF);

    CHECK_EQ(close_fd(rig, base, 0), 0);
    CHECK_EQ(close_fd(rig, base, datagram), 0);
    rig.close(base);
}

void options_read_back() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const i32 fd = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(fd >= 0);
    u32 value = 0;

    CHECK_EQ(set_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoReuseaddr, 1), 0);
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoReuseaddr, value), 0);
    CHECK_EQ(value, 1u);
    CHECK_EQ(set_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoReuseport, 1), 0);
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoReuseport, value), 0);
    CHECK_EQ(value, 1u);
    CHECK_EQ(set_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoKeepalive, 1), 0);
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoKeepalive, value), 0);
    CHECK_EQ(value, 1u);
    CHECK_EQ(set_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoBroadcast, 1), 0);
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoBroadcast, value), 0);
    CHECK_EQ(value, 1u);
    CHECK_EQ(set_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoOobinline, 1), 0);
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoOobinline, value), 0);
    CHECK_EQ(value, 1u);

    CHECK_EQ(set_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoSndbuf, 4096), 0);
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoSndbuf, value), 0);
    CHECK_EQ(value, 23360u);
    CHECK_EQ(set_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoRcvbuf, 4096), 0);
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoRcvbuf, value), 0);
    CHECK_EQ(value, 32768u);

    CHECK_EQ(set_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoEventmask, 0x55), 0);
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoEventmask, value), 0);
    CHECK_EQ(value, 0x55u);

    // Setting what only the library itself answers is refused.
    CHECK_EQ(set_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoType, 1), -1);
    CHECK_EQ(rig.err(base), bsd::kENOPROTOOPT);

    CHECK_EQ(set_option_long(rig, base, fd, bsd::kIpprotoTcp, bsd::kTcpNodelay, 1), 0);
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kIpprotoTcp, bsd::kTcpNodelay, value), 0);
    CHECK_EQ(value, 1u);
    CHECK_EQ(set_option_long(rig, base, fd, bsd::kIpprotoTcp, bsd::kTcpMaxseg, 500), 0);
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kIpprotoTcp, bsd::kTcpMaxseg, value), 0);
    CHECK_EQ(value, 1460u);

    CHECK_EQ(set_option_long(rig, base, fd, bsd::kIpprotoIp, bsd::kIpTos, 16), 0);
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kIpprotoIp, bsd::kIpTos, value), 0);
    CHECK_EQ(value, 16u);
    CHECK_EQ(set_option_long(rig, base, fd, bsd::kIpprotoIp, bsd::kIpTtl, 42), 0);
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kIpprotoIp, bsd::kIpTtl, value), 0);
    CHECK_EQ(value, 42u);
    CHECK_EQ(set_option_long(rig, base, fd, bsd::kIpprotoIp, bsd::kIpTtl, 256), -1);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);

    CHECK_EQ(set_option_pair(rig, base, fd, bsd::kSolSocket, bsd::kSoLinger, 1, 5), 0);
    u32 first = 0;
    u32 second = 0;
    CHECK_EQ(get_option_pair(rig, base, fd, bsd::kSolSocket, bsd::kSoLinger, first, second), 0);
    CHECK_EQ(first, 1u);
    CHECK_EQ(second, 5u);

    CHECK_EQ(set_option_pair(rig, base, fd, bsd::kSolSocket, bsd::kSoSndtimeo, 2, 500000), 0);
    CHECK_EQ(get_option_pair(rig, base, fd, bsd::kSolSocket, bsd::kSoSndtimeo, first, second), 0);
    CHECK_EQ(first, 2u);
    CHECK_EQ(second, 500000u);
    CHECK_EQ(set_option_pair(rig, base, fd, bsd::kSolSocket, bsd::kSoRcvtimeo, 0, 250000), 0);
    CHECK_EQ(get_option_pair(rig, base, fd, bsd::kSolSocket, bsd::kSoRcvtimeo, first, second), 0);
    CHECK_EQ(first, 0u);
    CHECK_EQ(second, 250000u);
    CHECK_EQ(set_option_pair(rig, base, fd, bsd::kSolSocket, bsd::kSoSndtimeo, 1, 1000000), -1);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);

    CHECK_EQ(get_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoType, value), 0);
    CHECK_EQ(value, bsd::kSockStream);

    // A refused connect is answered by the call itself, so nothing pends.
    const i32 gone = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK_EQ(bind_fd(rig, base, gone, bsd::kInaddrLoopback, 0), 0);
    CHECK_EQ(listen_fd(rig, base, gone, 1), 0);
    const u16 gone_port = name_of(rig, base, gone, lvo::getsockname).port;
    CHECK_EQ(close_fd(rig, base, gone), 0);

    const i32 refused = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK_EQ(connect_fd(rig, base, refused, bsd::kInaddrLoopback, gone_port), -1);
    CHECK_EQ(rig.err(base), bsd::kECONNREFUSED);
    CHECK_EQ(get_option_long(rig, base, refused, bsd::kSolSocket, bsd::kSoError, value), 0);
    CHECK_EQ(value, 0u);
    CHECK_EQ(close_fd(rig, base, refused), 0);

    // A reset leaves its error pending for SO_ERROR to take.
    const i32 listener = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK_EQ(bind_fd(rig, base, listener, bsd::kInaddrLoopback, 0), 0);
    CHECK_EQ(listen_fd(rig, base, listener, 1), 0);
    const u16 port = name_of(rig, base, listener, lvo::getsockname).port;
    const i32 client = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK_EQ(connect_fd(rig, base, client, bsd::kInaddrLoopback, port), 0);
    const i32 server = accept_fd(rig, base, listener);
    CHECK(server >= 0);
    CHECK_EQ(set_option_pair(rig, base, server, bsd::kSolSocket, bsd::kSoLinger, 1, 0), 0);
    CHECK_EQ(close_fd(rig, base, server), 0);
    rig.pump(1);
    CHECK_EQ(get_option_long(rig, base, client, bsd::kSolSocket, bsd::kSoError, value), 0);
    CHECK_EQ(value, static_cast<u32>(bsd::kECONNRESET));
    CHECK_EQ(get_option_long(rig, base, client, bsd::kSolSocket, bsd::kSoError, value), 0);
    CHECK_EQ(value, 0u);

    CHECK_EQ(close_fd(rig, base, client), 0);
    CHECK_EQ(close_fd(rig, base, listener), 0);
    CHECK_EQ(close_fd(rig, base, fd), 0);
    rig.close(base);
}

void nonblocking_connect_is_einprogress_then_writable() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    const i32 listener = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(listener >= 0);
    CHECK_EQ(bind_fd(rig, base, listener, bsd::kInaddrLoopback, 0), 0);
    // A backlog of one lets the next connection wait in SYN_SENT.
    CHECK_EQ(listen_fd(rig, base, listener, 0), 0);
    const u16 port = name_of(rig, base, listener, lvo::getsockname).port;
    CHECK(port != 0);

    const i32 first = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK_EQ(connect_fd(rig, base, first, bsd::kInaddrLoopback, port), 0);

    const i32 second = open_socket(rig, base, bsd::kSockStream, 0);
    rig.put32(kValue, 1);
    CHECK_EQ(ioctl_fd(rig, base, second, bsd::kFionbio, kValue), 0);
    CHECK_EQ(connect_fd(rig, base, second, bsd::kInaddrLoopback, port), -1);
    CHECK_EQ(rig.err(base), bsd::kEINPROGRESS);

    // Freeing the backlog lets the retried SYN through, and the connection
    // then completes and turns writable.
    const i32 accepted = accept_fd(rig, base, listener);
    CHECK(accepted >= 0);
    rig.pump(4000);

    const sock::Handle h = handle_for(rig, base, second);
    CHECK((sock::readiness(h) & sock::kConnected) != 0);
    CHECK((sock::readiness(h) & sock::kCanWrite) != 0);

    CHECK_EQ(close_fd(rig, base, second), 0);
    CHECK_EQ(close_fd(rig, base, accepted), 0);
    CHECK_EQ(close_fd(rig, base, first), 0);
    CHECK_EQ(close_fd(rig, base, listener), 0);
    rig.close(base);
}

void fionread_counts_waiting_bytes() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    const i32 listener = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK_EQ(bind_fd(rig, base, listener, bsd::kInaddrLoopback, 0), 0);
    CHECK_EQ(listen_fd(rig, base, listener, 5), 0);
    const u16 port = name_of(rig, base, listener, lvo::getsockname).port;

    const i32 client = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK_EQ(connect_fd(rig, base, client, bsd::kInaddrLoopback, port), 0);
    const i32 server = accept_fd(rig, base, listener);
    CHECK(server >= 0);

    const sock::Handle client_handle = handle_for(rig, base, client);
    const u8 data[3] = {'a', 'b', 'c'};
    u32 sent = 0;
    CHECK_EQ(sock::send(client_handle, data, static_cast<u32>(sizeof data), sent), 0);
    CHECK_EQ(sent, 3u);
    rig.pump(1);

    CHECK_EQ(ioctl_fd(rig, base, server, bsd::kFionread, kValue), 0);
    CHECK_EQ(rig.get32(kValue), 3u);

    const sock::Handle server_handle = handle_for(rig, base, server);
    u8 got[8] = {};
    u32 bytes = 0;
    CHECK_EQ(sock::receive(server_handle, got, static_cast<u32>(sizeof got), false, bytes), 0);
    CHECK_EQ(bytes, 3u);
    CHECK_EQ(ioctl_fd(rig, base, server, bsd::kFionread, kValue), 0);
    CHECK_EQ(rig.get32(kValue), 0u);

    CHECK_EQ(close_fd(rig, base, server), 0);
    CHECK_EQ(close_fd(rig, base, client), 0);
    CHECK_EQ(close_fd(rig, base, listener), 0);
    rig.close(base);
}

void a_released_socket_is_obtained_by_another_base() {
    BsdRig rig;
    const u32 first = rig.open(4);
    const u32 second = rig.open(4);
    CHECK(first != 0 && second != 0);
    CHECK(first != second);

    const i32 fd = open_socket(rig, first, bsd::kSockStream, 0);
    CHECK(fd >= 0);
    const i32 id = release_fd(rig, first, fd, -1);
    CHECK(id > 65535);

    // The releasing descriptor has gone, and the other base has the socket.
    CHECK_EQ(close_fd(rig, first, fd), -1);
    CHECK_EQ(rig.err(first), bsd::kEBADF);
    const i32 taken = obtain_fd(rig, second, id, bsd::kSockStream);
    CHECK(taken >= 0);
    u32 type = 0;
    CHECK_EQ(get_option_long(rig, second, taken, bsd::kSolSocket, bsd::kSoType, type), 0);
    CHECK_EQ(type, bsd::kSockStream);

    // An entry is taken once and no more.
    CHECK_EQ(obtain_fd(rig, first, id, bsd::kSockStream), -1);
    CHECK_EQ(rig.err(first), bsd::kEBADF);

    CHECK_EQ(close_fd(rig, second, taken), 0);
    rig.close(first);
    rig.close(second);
}

// A released socket waits for whoever obtains it, also after the program that
// released it has gone. Those nobody obtains must not fill the list for good.
void sockets_left_released_give_way_to_new_ones() {
    BsdRig rig;
    const u32 gone = rig.open(4);
    CHECK(gone != 0);
    i32 ids[hombre::bsdsock::kMaxReleased];
    for (i32& id : ids) {
        const i32 fd = open_socket(rig, gone, bsd::kSockStream, 0);
        id = release_fd(rig, gone, fd, -1);
        CHECK(id > 65535);
    }
    rig.close(gone);

    const u32 base = rig.open(4);
    CHECK(base != 0);
    const i32 fd = open_socket(rig, base, bsd::kSockStream, 0);
    const i32 id = release_fd(rig, base, fd, -1);
    CHECK(id > 65535);

    // The oldest made room; the next oldest is still there.
    CHECK_EQ(obtain_fd(rig, base, ids[0], bsd::kSockStream), -1);
    for (u32 i = 1; i < hombre::bsdsock::kMaxReleased; ++i) {
        const i32 taken = obtain_fd(rig, base, ids[i], bsd::kSockStream);
        CHECK(taken >= 0);
        CHECK_EQ(close_fd(rig, base, taken), 0);
    }
    const i32 taken = obtain_fd(rig, base, id, bsd::kSockStream);
    CHECK(taken >= 0);
    CHECK_EQ(close_fd(rig, base, taken), 0);
    rig.close(base);
}

void release_copy_keeps_the_descriptor() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    const i32 fd = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(fd >= 0);
    const i32 id = release_copy_fd(rig, base, fd, -1);
    CHECK(id > 65535);
    u32 type = 0;
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoType, type), 0);
    CHECK_EQ(type, bsd::kSockStream);

    const i32 taken = obtain_fd(rig, base, id, bsd::kSockStream);
    CHECK(taken >= 0);
    CHECK(taken != fd);
    CHECK_EQ(close_fd(rig, base, taken), 0);
    CHECK_EQ(close_fd(rig, base, fd), 0);
    rig.close(base);
}

void unique_ids_start_above_65535_and_never_repeat() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    i32 ids[3] = {};
    for (i32& id : ids) {
        const i32 fd = open_socket(rig, base, bsd::kSockStream, 0);
        CHECK(fd >= 0);
        id = release_fd(rig, base, fd, -1);
        CHECK(id > 65535);
    }
    CHECK_EQ(ids[0], 65536);
    CHECK_EQ(ids[1], ids[0] + 1);
    CHECK_EQ(ids[2], ids[1] + 1);

    for (const i32 id : ids) {
        const i32 fd = obtain_fd(rig, base, id, bsd::kSockStream);
        CHECK(fd >= 0);
        CHECK_EQ(close_fd(rig, base, fd), 0);
    }
    rig.close(base);
}

void an_id_above_65535_is_einval() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    const i32 fd = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(fd >= 0);
    CHECK_EQ(release_fd(rig, base, fd, 65536), -1);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);
    CHECK_EQ(release_fd(rig, base, fd, -2), -1);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);

    // The refused descriptors still hold the socket.
    u32 type = 0;
    CHECK_EQ(get_option_long(rig, base, fd, bsd::kSolSocket, bsd::kSoType, type), 0);
    CHECK_EQ(type, bsd::kSockStream);
    CHECK_EQ(close_fd(rig, base, fd), 0);
    rig.close(base);
}

void obtaining_an_unknown_id_is_ebadf() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    CHECK_EQ(obtain_fd(rig, base, 1234, bsd::kSockStream), -1);
    CHECK_EQ(rig.err(base), bsd::kEBADF);
    CHECK_EQ(obtain_fd(rig, base, 0, bsd::kSockStream), -1);
    CHECK_EQ(rig.err(base), bsd::kEBADF);
    rig.close(base);
}

void type_must_match() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    const i32 fd = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(fd >= 0);
    const i32 id = release_fd(rig, base, fd, 7);
    CHECK_EQ(id, 7);

    // Only IPv4 is taken, and the entry is left as it was.
    Args wrong_domain;
    wrong_domain.d0 = static_cast<u32>(id);
    wrong_domain.d1 = 1;
    wrong_domain.d2 = bsd::kSockStream;
    CHECK_EQ(rig.call(base, lvo::ObtainSocket, wrong_domain), 0xFFFFFFFFu);
    CHECK_EQ(rig.err(base), bsd::kEPROTONOSUPPORT);

    CHECK_EQ(obtain_fd(rig, base, id, bsd::kSockDgram), -1);
    CHECK_EQ(rig.err(base), bsd::kEBADF);
    // A refused type leaves the entry for the type it was released as.
    const i32 taken = obtain_fd(rig, base, id, bsd::kSockStream);
    CHECK(taken >= 0);
    CHECK_EQ(close_fd(rig, base, taken), 0);
    rig.close(base);
}

void a_full_list_is_enobufs_and_keeps_the_descriptor() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    const i32 most = static_cast<i32>(bsdsock::kMaxReleased);
    for (i32 id = 0; id < most; ++id) {
        const i32 fd = open_socket(rig, base, bsd::kSockStream, 0);
        CHECK(fd >= 0);
        CHECK_EQ(release_copy_fd(rig, base, fd, id), id);
        CHECK_EQ(close_fd(rig, base, fd), 0);
    }

    const i32 extra = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(extra >= 0);
    CHECK_EQ(release_fd(rig, base, extra, -1), -1);
    CHECK_EQ(rig.err(base), bsd::kENOBUFS);
    u32 type = 0;
    CHECK_EQ(get_option_long(rig, base, extra, bsd::kSolSocket, bsd::kSoType, type), 0);
    CHECK_EQ(type, bsd::kSockStream);

    for (i32 id = 0; id < most; ++id) {
        const i32 fd = obtain_fd(rig, base, id, bsd::kSockStream);
        CHECK(fd >= 0);
        CHECK_EQ(close_fd(rig, base, fd), 0);
    }
    CHECK_EQ(close_fd(rig, base, extra), 0);
    rig.close(base);
}

void bad_pointers_are_efault() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const i32 fd = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(fd >= 0);

    Args args;
    args.d0 = static_cast<u32>(fd);
    args.d1 = bsd::sin::kSize;
    args.a0 = 0x1000000;  // the first byte past RAM
    CHECK_EQ(rig.call(base, lvo::bind, args), 0xFFFFFFFFu);
    CHECK_EQ(rig.err(base), bsd::kEFAULT);

    args.a0 = 0xA00000;  // the hardware registers
    CHECK_EQ(rig.call(base, lvo::bind, args), 0xFFFFFFFFu);
    CHECK_EQ(rig.err(base), bsd::kEFAULT);

    args.a0 = kAddr;
    args.a1 = 0xFFFFFFF0u;  // the length the name is cut to
    CHECK_EQ(rig.call(base, lvo::getsockname, args), 0xFFFFFFFFu);
    CHECK_EQ(rig.err(base), bsd::kEFAULT);

    CHECK_EQ(close_fd(rig, base, fd), 0);
    rig.close(base);
}

}

int main() {
    socket_checks_domain_type_and_protocol();
    a_loopback_connection_is_made_and_accepted();
    a_full_descriptor_table_is_emfile();
    dup2_closes_the_target_and_shares_the_socket();
    options_read_back();
    nonblocking_connect_is_einprogress_then_writable();
    fionread_counts_waiting_bytes();
    a_released_socket_is_obtained_by_another_base();
    sockets_left_released_give_way_to_new_ones();
    release_copy_keeps_the_descriptor();
    unique_ids_start_above_65535_and_never_repeat();
    an_id_above_65535_is_einval();
    obtaining_an_unknown_id_is_ebadf();
    type_must_match();
    a_full_list_is_enobufs_and_keeps_the_descriptor();
    bad_pointers_are_efault();
    return check::finish("test_bsdsocket_calls");
}
