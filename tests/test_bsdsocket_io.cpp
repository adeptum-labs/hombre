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

// Sending and receiving through bsdsocket.library: streams and datagrams,
// with and without an address, peeking, waiting for all, and messages of
// several buffers.

#include "bsdsocket_rig.hpp"

#include <functional>

using hombre::i32;
using hombre::u16;
using hombre::u32;
using hombre::u8;
using bsdsocket_rig::Args;
using bsdsocket_rig::BsdCoresRig;
using bsdsocket_rig::BsdRig;
namespace bsd = hombre::bsd;
namespace bsdsock = hombre::bsdsock;
namespace lvo = hombre::bsdsocket_lvo;
namespace sock = hombre::net::sock;

namespace {

constexpr u32 kAddr = BsdRig::kBuf;
constexpr u32 kLen = kAddr + 16;
constexpr u32 kData = kAddr + 32;
constexpr u32 kData2 = kAddr + 128;
constexpr u32 kMsg = BsdRig::kBuf2;
constexpr u32 kIov = kMsg + 64;
constexpr u32 kScatter = BsdRig::kText;

struct Loopback {
    i32 listener;
    i32 client;
    i32 server;
};

struct Datagrams {
    i32 first;
    i32 second;
    u16 first_port;
};

void put_sockaddr(BsdRig& rig, u32 at, u32 ip, u16 port) {
    rig.put8(at, bsd::sin::kSize);
    rig.put8(at + bsd::sin::kFamily, bsd::kAfInet);
    rig.put16(at + bsd::sin::kPort, port);
    rig.put32(at + bsd::sin::kAddr, ip);
    rig.put32(at + 8, 0);
    rig.put32(at + 12, 0);
}

bool same(BsdRig& rig, u32 at, const char* text, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        if (rig.get8(at + i) != static_cast<u8>(text[i])) {
            return false;
        }
    }
    return true;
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

i32 close_fd(BsdRig& rig, u32 base, i32 fd) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    return static_cast<i32>(rig.call(base, lvo::CloseSocket, args));
}

i32 ioctl_fd(BsdRig& rig, u32 base, i32 fd, u32 request, u32 arg) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.d1 = request;
    args.a0 = arg;
    return static_cast<i32>(rig.call(base, lvo::IoctlSocket, args));
}

u16 local_port(BsdRig& rig, u32 base, i32 fd) {
    rig.put32(kLen, bsd::sin::kSize);
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = kAddr;
    args.a1 = kLen;
    CHECK_EQ(static_cast<i32>(rig.call(base, lvo::getsockname, args)), 0);
    return static_cast<u16>(rig.get16(kAddr + bsd::sin::kPort));
}

i32 send_fd(BsdRig& rig, u32 base, i32 fd, u32 data, i32 len, u32 flags) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = data;
    args.d1 = static_cast<u32>(len);
    args.d2 = flags;
    return static_cast<i32>(rig.call(base, lvo::send, args));
}

i32 recv_fd(BsdRig& rig, u32 base, i32 fd, u32 data, i32 len, u32 flags) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = data;
    args.d1 = static_cast<u32>(len);
    args.d2 = flags;
    return static_cast<i32>(rig.call(base, lvo::recv, args));
}

i32 sendto_fd(BsdRig& rig, u32 base, i32 fd, u32 data, i32 len, u32 flags, u32 to,
              u32 to_len) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = data;
    args.d1 = static_cast<u32>(len);
    args.d2 = flags;
    args.a1 = to;
    args.d3 = to_len;
    return static_cast<i32>(rig.call(base, lvo::sendto, args));
}

i32 recvfrom_fd(BsdRig& rig, u32 base, i32 fd, u32 data, i32 len, u32 flags, u32 from,
                u32 from_len) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = data;
    args.d1 = static_cast<u32>(len);
    args.d2 = flags;
    args.a1 = from;
    args.a2 = from_len;
    return static_cast<i32>(rig.call(base, lvo::recvfrom, args));
}

i32 sendmsg_fd(BsdRig& rig, u32 base, i32 fd, u32 msg, u32 flags) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = msg;
    args.d1 = flags;
    return static_cast<i32>(rig.call(base, lvo::sendmsg, args));
}

i32 recvmsg_fd(BsdRig& rig, u32 base, i32 fd, u32 msg, u32 flags) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = msg;
    args.d1 = flags;
    return static_cast<i32>(rig.call(base, lvo::recvmsg, args));
}

Loopback make_loopback_pair(BsdRig& rig, u32 base) {
    const i32 listener = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(listener >= 0);
    CHECK_EQ(bind_fd(rig, base, listener, bsd::kInaddrLoopback, 0), 0);
    CHECK_EQ(listen_fd(rig, base, listener, 5), 0);
    const u16 port = local_port(rig, base, listener);
    CHECK(port != 0);

    const i32 client = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(client >= 0);
    CHECK_EQ(connect_fd(rig, base, client, bsd::kInaddrLoopback, port), 0);
    const i32 server = accept_fd(rig, base, listener);
    CHECK(server >= 0);
    return Loopback{listener, client, server};
}

void close_pair(BsdRig& rig, u32 base, const Loopback& pair) {
    CHECK_EQ(close_fd(rig, base, pair.server), 0);
    CHECK_EQ(close_fd(rig, base, pair.client), 0);
    CHECK_EQ(close_fd(rig, base, pair.listener), 0);
}

Datagrams make_udp_pair(BsdRig& rig, u32 base) {
    const i32 first = open_socket(rig, base, bsd::kSockDgram, 0);
    CHECK(first >= 0);
    CHECK_EQ(bind_fd(rig, base, first, bsd::kInaddrLoopback, 0), 0);
    const u16 first_port = local_port(rig, base, first);
    const i32 second = open_socket(rig, base, bsd::kSockDgram, 0);
    CHECK(second >= 0);
    CHECK_EQ(bind_fd(rig, base, second, bsd::kInaddrLoopback, 0), 0);
    CHECK(first_port != 0);
    CHECK(local_port(rig, base, second) != first_port);
    return Datagrams{first, second, first_port};
}

void close_datagrams(BsdRig& rig, u32 base, const Datagrams& pair) {
    CHECK_EQ(close_fd(rig, base, pair.second), 0);
    CHECK_EQ(close_fd(rig, base, pair.first), 0);
}

void put_iovec(BsdRig& rig, u32 at, u32 data, u32 bytes) {
    rig.put32(at + bsd::iovec::kBase, data);
    rig.put32(at + bsd::iovec::kLen, bytes);
}

void put_message(BsdRig& rig, u32 at, u32 name, u32 name_len, u32 iov, u32 count) {
    rig.put32(at + bsd::msghdr::kName, name);
    rig.put32(at + bsd::msghdr::kNamelen, name_len);
    rig.put32(at + bsd::msghdr::kIov, iov);
    rig.put32(at + bsd::msghdr::kIovlen, count);
    rig.put32(at + bsd::msghdr::kControl, 0);
    rig.put32(at + bsd::msghdr::kControllen, 0);
    rig.put32(at + bsd::msghdr::kFlags, 0);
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

void send_and_recv_move_bytes() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);

    rig.str(kData, "hello");
    CHECK_EQ(send_fd(rig, base, pair.client, kData, 5, 0), 5);
    rig.pump(1);

    rig.put32(kData2, 0);
    CHECK_EQ(recv_fd(rig, base, pair.server, kData2, 8, 0), 5);
    CHECK(same(rig, kData2, "hello", 5));

    close_pair(rig, base, pair);
    rig.close(base);
}

void recv_at_end_of_file_is_zero() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);

    CHECK_EQ(close_fd(rig, base, pair.client), 0);
    rig.pump(1);

    CHECK_EQ(recv_fd(rig, base, pair.server, kData2, 8, 0), 0);

    CHECK_EQ(close_fd(rig, base, pair.server), 0);
    CHECK_EQ(close_fd(rig, base, pair.listener), 0);
    rig.close(base);
}

void peek_leaves_the_data() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);

    rig.str(kData, "peek");
    CHECK_EQ(send_fd(rig, base, pair.client, kData, 4, 0), 4);
    rig.pump(1);

    CHECK_EQ(recv_fd(rig, base, pair.server, kData2, 4, bsd::kMsgPeek), 4);
    CHECK(same(rig, kData2, "peek", 4));
    CHECK_EQ(recv_fd(rig, base, pair.server, kData2 + 8, 4, bsd::kMsgPeek), 4);
    CHECK(same(rig, kData2 + 8, "peek", 4));
    CHECK_EQ(recv_fd(rig, base, pair.server, kData2 + 16, 4, 0), 4);
    CHECK(same(rig, kData2 + 16, "peek", 4));

    rig.put32(kData, 1);
    CHECK_EQ(ioctl_fd(rig, base, pair.server, bsd::kFionbio, kData), 0);
    CHECK_EQ(recv_fd(rig, base, pair.server, kData2, 4, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEWOULDBLOCK);

    close_pair(rig, base, pair);
    rig.close(base);
}

void waitall_gathers_until_full() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);
    const sock::Handle client = handle_for(rig, base, pair.client);

    i32 received = -1;
    std::function<void()> body = [&] {
        received = recv_fd(rig, base, pair.server, kData2, 15, bsd::kMsgWaitall);
    };
    rig.start("receiver", body);
    CHECK(exec_rig::g_exec.yield_in_native());

    const char pieces[3][5] = {{'a', 'b', 'c', 'd', 'e'},
                               {'f', 'g', 'h', 'i', 'j'},
                               {'k', 'l', 'm', 'n', 'o'}};
    for (u32 piece = 0; piece < 3; ++piece) {
        u32 sent = 0;
        CHECK_EQ(sock::send(client, reinterpret_cast<const u8*>(pieces[piece]), 5, sent), 0);
        CHECK_EQ(sent, 5u);
        rig.pump(1);
        // The receiver runs only if the piece has arrived.
        exec_rig::g_exec.yield_in_native();
    }

    // The later pieces wait for a delayed acknowledgement before they leave.
    for (u32 turn = 0; turn < 100 && received == -1; ++turn) {
        rig.pump(10);
        exec_rig::g_exec.yield_in_native();
    }
    CHECK_EQ(received, 15);
    CHECK(same(rig, kData2, "abcdefghijklmno", 15));

    close_pair(rig, base, pair);
    rig.close(base);
}

void a_nonblocking_recv_with_nothing_would_block() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);

    rig.put32(kData, 1);
    CHECK_EQ(ioctl_fd(rig, base, pair.server, bsd::kFionbio, kData), 0);
    CHECK_EQ(recv_fd(rig, base, pair.server, kData2, 4, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEWOULDBLOCK);

    rig.put32(kData, 0);
    CHECK_EQ(ioctl_fd(rig, base, pair.server, bsd::kFionbio, kData), 0);
    CHECK_EQ(recv_fd(rig, base, pair.server, kData2, 4, bsd::kMsgDontwait), -1);
    CHECK_EQ(rig.err(base), bsd::kEWOULDBLOCK);

    close_pair(rig, base, pair);
    rig.close(base);
}

void send_after_shutdown_is_epipe() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);

    Args args;
    args.d0 = static_cast<u32>(pair.client);
    args.d1 = 1;
    CHECK_EQ(static_cast<i32>(rig.call(base, lvo::shutdown, args)), 0);

    rig.str(kData, "x");
    CHECK_EQ(send_fd(rig, base, pair.client, kData, 1, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEPIPE);

    close_pair(rig, base, pair);
    rig.close(base);
}

void a_receive_into_a_bad_buffer_is_efault() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const i32 fd = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(fd >= 0);

    CHECK_EQ(recv_fd(rig, base, fd, 0xFFFFFF00u, 16, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEFAULT);

    CHECK_EQ(close_fd(rig, base, fd), 0);
    rig.close(base);
}

void sendto_and_recvfrom_carry_addresses() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Datagrams pair = make_udp_pair(rig, base);
    const u16 second_port = local_port(rig, base, pair.second);

    rig.str(kData, "ping");
    put_sockaddr(rig, kAddr, bsd::kInaddrLoopback, second_port);
    CHECK_EQ(sendto_fd(rig, base, pair.first, kData, 4, 0, kAddr, bsd::sin::kSize), 4);
    rig.pump(1);

    rig.put32(kLen, bsd::sin::kSize);
    CHECK_EQ(recvfrom_fd(rig, base, pair.second, kData2, 8, 0, kAddr, kLen), 4);
    CHECK(same(rig, kData2, "ping", 4));
    CHECK_EQ(rig.get32(kAddr + bsd::sin::kAddr), bsd::kInaddrLoopback);
    CHECK_EQ(rig.get16(kAddr + bsd::sin::kPort), pair.first_port);
    CHECK_EQ(rig.get32(kLen), bsd::sin::kSize);

    close_datagrams(rig, base, pair);
    rig.close(base);
}

void recvfrom_fills_at_most_fromlen() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Datagrams pair = make_udp_pair(rig, base);
    const u16 second_port = local_port(rig, base, pair.second);

    rig.str(kData, "port");
    put_sockaddr(rig, kAddr, bsd::kInaddrLoopback, second_port);
    CHECK_EQ(sendto_fd(rig, base, pair.first, kData, 4, 0, kAddr, bsd::sin::kSize), 4);
    rig.pump(1);

    rig.put32(kAddr + 8, 0xEEEEEEEEu);
    rig.put32(kLen, 8);
    CHECK_EQ(recvfrom_fd(rig, base, pair.second, kData2, 8, 0, kAddr, kLen), 4);
    CHECK(same(rig, kData2, "port", 4));
    CHECK_EQ(rig.get8(kAddr + bsd::sin::kFamily), bsd::kAfInet);
    CHECK_EQ(rig.get16(kAddr + bsd::sin::kPort), pair.first_port);
    CHECK_EQ(rig.get32(kAddr + 8), 0xEEEEEEEEu);
    CHECK_EQ(rig.get32(kLen), bsd::sin::kSize);

    close_datagrams(rig, base, pair);
    rig.close(base);
}

void sendmsg_gathers_and_recvmsg_scatters() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Datagrams pair = make_udp_pair(rig, base);
    const u16 second_port = local_port(rig, base, pair.second);

    rig.str(kData, "abcde");
    rig.str(kData + 8, "fghij");
    rig.str(kData + 16, "klmno");
    put_iovec(rig, kIov, kData, 5);
    put_iovec(rig, kIov + 8, kData + 8, 5);
    put_iovec(rig, kIov + 16, kData + 16, 5);
    put_sockaddr(rig, kAddr, bsd::kInaddrLoopback, second_port);
    put_message(rig, kMsg, kAddr, bsd::sin::kSize, kIov, 3);
    CHECK_EQ(sendmsg_fd(rig, base, pair.first, kMsg, 0), 15);
    rig.pump(1);

    rig.put32(kScatter, 0);
    rig.put32(kScatter + 8, 0);
    rig.put32(kScatter + 16, 0);
    put_iovec(rig, kIov, kScatter, 5);
    put_iovec(rig, kIov + 8, kScatter + 8, 5);
    put_iovec(rig, kIov + 16, kScatter + 16, 5);
    put_message(rig, kMsg, 0, 0, kIov, 3);
    CHECK_EQ(recvmsg_fd(rig, base, pair.second, kMsg, 0), 15);
    CHECK(same(rig, kScatter, "abcde", 5));
    CHECK(same(rig, kScatter + 8, "fghij", 5));
    CHECK(same(rig, kScatter + 16, "klmno", 5));
    CHECK_EQ(rig.get32(kMsg + bsd::msghdr::kFlags), 0u);
    CHECK_EQ(rig.get32(kMsg + bsd::msghdr::kControllen), 0u);

    close_datagrams(rig, base, pair);
    rig.close(base);
}

void recvmsg_marks_a_truncated_datagram() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Datagrams pair = make_udp_pair(rig, base);
    const u16 second_port = local_port(rig, base, pair.second);

    rig.str(kData, "0123456789");
    put_sockaddr(rig, kAddr, bsd::kInaddrLoopback, second_port);
    CHECK_EQ(sendto_fd(rig, base, pair.first, kData, 10, 0, kAddr, bsd::sin::kSize), 10);
    rig.pump(1);

    put_iovec(rig, kIov, kScatter, 4);
    put_message(rig, kMsg, 0, 0, kIov, 1);
    CHECK_EQ(recvmsg_fd(rig, base, pair.second, kMsg, 0), 4);
    CHECK(same(rig, kScatter, "0123", 4));
    CHECK_EQ(rig.get32(kMsg + bsd::msghdr::kFlags), bsd::kMsgTrunc);
    CHECK_EQ(rig.get32(kMsg + bsd::msghdr::kControllen), 0u);

    // The whole datagram is gone, though only part of it was copied.
    rig.put32(kData, 1);
    CHECK_EQ(ioctl_fd(rig, base, pair.second, bsd::kFionbio, kData), 0);
    put_message(rig, kMsg, 0, 0, kIov, 1);
    CHECK_EQ(recvmsg_fd(rig, base, pair.second, kMsg, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEWOULDBLOCK);

    close_datagrams(rig, base, pair);
    rig.close(base);
}

void too_many_iovecs_is_emsgsize() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const i32 fd = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(fd >= 0);

    put_message(rig, kMsg, 0, 0, kIov, 65);
    CHECK_EQ(sendmsg_fd(rig, base, fd, kMsg, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEMSGSIZE);

    put_message(rig, kMsg, 0, 0, kIov, 65);
    CHECK_EQ(recvmsg_fd(rig, base, fd, kMsg, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEMSGSIZE);

    CHECK_EQ(close_fd(rig, base, fd), 0);
    rig.close(base);
}

void oob_is_eopnotsupp() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const i32 fd = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(fd >= 0);
    rig.str(kData, "oob");

    CHECK_EQ(send_fd(rig, base, fd, kData, 1, bsd::kMsgOob), -1);
    CHECK_EQ(rig.err(base), bsd::kEOPNOTSUPP);
    CHECK_EQ(recv_fd(rig, base, fd, kData2, 1, bsd::kMsgOob), -1);
    CHECK_EQ(rig.err(base), bsd::kEOPNOTSUPP);
    CHECK_EQ(sendto_fd(rig, base, fd, kData, 1, bsd::kMsgOob, 0, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEOPNOTSUPP);
    CHECK_EQ(recvfrom_fd(rig, base, fd, kData2, 1, bsd::kMsgOob, 0, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEOPNOTSUPP);
    CHECK_EQ(sendmsg_fd(rig, base, fd, kMsg, bsd::kMsgOob), -1);
    CHECK_EQ(rig.err(base), bsd::kEOPNOTSUPP);
    CHECK_EQ(recvmsg_fd(rig, base, fd, kMsg, bsd::kMsgOob), -1);
    CHECK_EQ(rig.err(base), bsd::kEOPNOTSUPP);

    CHECK_EQ(close_fd(rig, base, fd), 0);
    rig.close(base);
}

void a_negative_length_is_einval() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const i32 fd = open_socket(rig, base, bsd::kSockStream, 0);
    CHECK(fd >= 0);
    rig.str(kData, "bad");

    CHECK_EQ(send_fd(rig, base, fd, kData, -1, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);
    CHECK_EQ(recv_fd(rig, base, fd, kData2, -1, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);
    CHECK_EQ(sendto_fd(rig, base, fd, kData, -1, 0, 0, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);
    CHECK_EQ(recvfrom_fd(rig, base, fd, kData2, -1, 0, 0, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);

    put_message(rig, kMsg, 0, 0, kIov, 0xFFFFFFFFu);
    CHECK_EQ(sendmsg_fd(rig, base, fd, kMsg, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);
    put_message(rig, kMsg, 0, 0, kIov, 0xFFFFFFFFu);
    CHECK_EQ(recvmsg_fd(rig, base, fd, kMsg, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);

    CHECK_EQ(close_fd(rig, base, fd), 0);
    rig.close(base);
}

}

int main() {
    send_and_recv_move_bytes();
    recv_at_end_of_file_is_zero();
    peek_leaves_the_data();
    waitall_gathers_until_full();
    a_nonblocking_recv_with_nothing_would_block();
    send_after_shutdown_is_epipe();
    a_receive_into_a_bad_buffer_is_efault();
    sendto_and_recvfrom_carry_addresses();
    recvfrom_fills_at_most_fromlen();
    sendmsg_gathers_and_recvmsg_scatters();
    recvmsg_marks_a_truncated_datagram();
    too_many_iovecs_is_emsgsize();
    oob_is_eopnotsupp();
    a_negative_length_is_einval();
    return check::finish("test_bsdsocket_io");
}
