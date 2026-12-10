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

// Waiting on sockets with WaitSelect, and the signals and events a socket
// sends.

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
namespace ndk = hombre::ndk;
namespace sock = hombre::net::sock;

namespace {

constexpr u32 kSets = BsdRig::kBuf;    // read, write and exception
constexpr u32 kSignals = kSets + 12;   // the signal mask of a select
constexpr u32 kTimeout = kSets + 16;   // a struct timeval
constexpr u32 kEvents = kSets + 32;
constexpr u32 kTagList = kSets + 64;
constexpr u32 kAddr = BsdRig::kBuf2;
constexpr u32 kLen = kAddr + 16;
constexpr u32 kData = kAddr + 32;
constexpr u32 kValue = kAddr + 64;

struct Loopback {
    i32 listener;
    i32 client;
    i32 server;
};

// One signal of the calling task, the bit and the mask that names it.
struct TaskSignal {
    u32 bit;
    u32 mask;
};

void put_sockaddr(BsdRig& rig, u32 at, u32 ip, u16 port) {
    rig.put8(at, bsd::sin::kSize);
    rig.put8(at + bsd::sin::kFamily, bsd::kAfInet);
    rig.put16(at + bsd::sin::kPort, port);
    rig.put32(at + bsd::sin::kAddr, ip);
    rig.put32(at + 8, 0);
    rig.put32(at + 12, 0);
}

void put_timeval(BsdRig& rig, u32 at, u32 secs, u32 micro) {
    rig.put32(at + bsd::timeval::kSecs, secs);
    rig.put32(at + bsd::timeval::kMicro, micro);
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

i32 send_fd(BsdRig& rig, u32 base, i32 fd, u32 data, i32 len) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = data;
    args.d1 = static_cast<u32>(len);
    return static_cast<i32>(rig.call(base, lvo::send, args));
}

i32 sendto_fd(BsdRig& rig, u32 base, i32 fd, u32 data, i32 len, u32 to) {
    Args args;
    args.d0 = static_cast<u32>(fd);
    args.a0 = data;
    args.d1 = static_cast<u32>(len);
    args.a1 = to;
    args.d3 = bsd::sin::kSize;
    return static_cast<i32>(rig.call(base, lvo::sendto, args));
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

i32 wait_select(BsdRig& rig, u32 base, u32 nfds, u32 read, u32 write, u32 except,
                u32 timeout, u32 signals) {
    Args args;
    args.d0 = nfds;
    args.d1 = signals;
    args.a0 = read;
    args.a1 = write;
    args.a2 = except;
    args.a3 = timeout;
    return static_cast<i32>(rig.call(base, lvo::WaitSelect, args));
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

void set_socket_signals(BsdRig& rig, u32 base, u32 interrupt, u32 io, u32 urgent) {
    Args args;
    args.d0 = interrupt;
    args.d1 = io;
    args.d2 = urgent;
    rig.call(base, lvo::SetSocketSignals, args);
}

// One SocketBaseTagList call with a set tag; the answer 0 or the failing index.
u32 set_tag(BsdRig& rig, u32 base, u32 tag, u32 value) {
    rig.put32(kTagList, tag);
    rig.put32(kTagList + 4, value);
    rig.put32(kTagList + 8, 0);
    rig.put32(kTagList + 12, 0);
    Args args;
    args.a0 = kTagList;
    return rig.call(base, lvo::SocketBaseTagList, args);
}

i32 get_socket_events(BsdRig& rig, u32 base, u32 at) {
    Args args;
    args.a0 = at;
    return static_cast<i32>(rig.call(base, lvo::GetSocketEvents, args));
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

// The socket core's handle behind a descriptor of the library.
sock::Handle handle_for(BsdRig& rig, u32 base, i32 fd) {
    rig.cpu().a[6] = base;
    bsdsock::Call call(rig.library(), rig.m, lvo::Errno);
    CHECK(call.ok());
    const sock::Handle h = call.socket(fd);
    CHECK(h.generation != 0);
    return h;
}

TaskSignal allocate_signal() {
    const u32 bit = exec_rig::g_exec.alloc_signal(0xFFFFFFFFu);
    CHECK(bit < 32u);
    return TaskSignal{bit, 1u << bit};
}

void select_reports_readable_and_writable() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);

    rig.str(kData, "ready");
    CHECK_EQ(send_fd(rig, base, pair.client, kData, 5), 5);
    rig.pump(1);

    // The client has nothing to read and the listener nothing to write.
    rig.put32(kSets, (1u << pair.server) | (1u << pair.client));
    rig.put32(kSets + 4, (1u << pair.client) | (1u << pair.listener));
    put_timeval(rig, kTimeout, 0, 0);
    CHECK_EQ(wait_select(rig, base, 32, kSets, kSets + 4, 0, kTimeout, 0), 2);
    CHECK_EQ(rig.get32(kSets), 1u << pair.server);
    CHECK_EQ(rig.get32(kSets + 4), 1u << pair.client);

    close_pair(rig, base, pair);
    rig.close(base);
}

void select_with_a_zero_timeout_polls() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);

    rig.put32(kSets, 1u << pair.server);
    put_timeval(rig, kTimeout, 0, 0);
    CHECK_EQ(wait_select(rig, base, 32, kSets, 0, 0, kTimeout, 0), 0);
    CHECK_EQ(rig.get32(kSets), 0u);

    close_pair(rig, base, pair);
    rig.close(base);
}

void select_leaves_the_sets_alone_on_ebadf() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    // Bit 5 names no socket; bit 31 lies past nfds.
    constexpr u32 kBad = 0x80000020u;
    rig.put32(kSets, kBad);
    rig.put32(kSets + 4, kBad);
    put_timeval(rig, kTimeout, 0, 0);
    CHECK_EQ(wait_select(rig, base, 6, kSets, kSets + 4, 0, kTimeout, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEBADF);
    CHECK_EQ(rig.get32(kSets), kBad);
    CHECK_EQ(rig.get32(kSets + 4), kBad);

    rig.close(base);
}

void nfds_beyond_the_table_is_cut() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    // Someone asks about fd 70 of a table of 64: nothing is checked there.
    rig.put32(kSets, 0);
    rig.put32(kSets + 4, 0);
    rig.put32(kSets + 8, 1u << 6);
    put_timeval(rig, kTimeout, 0, 0);
    CHECK_EQ(wait_select(rig, base, 79, kSets, 0, 0, kTimeout, 0), 0);
    CHECK_EQ(rig.get32(kSets), 0u);
    CHECK_EQ(rig.get32(kSets + 4), 0u);
    CHECK_EQ(rig.get32(kSets + 8), 1u << 6);
    CHECK_EQ(rig.err(base), 0);

    rig.close(base);
}

void a_null_set_is_skipped() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);

    rig.put32(kSets + 4, 1u << pair.client);
    put_timeval(rig, kTimeout, 0, 0);
    CHECK_EQ(wait_select(rig, base, 32, 0, kSets + 4, 0, kTimeout, 0), 1);
    CHECK_EQ(rig.get32(kSets + 4), 1u << pair.client);
    CHECK_EQ(wait_select(rig, base, 32, 0, 0, 0, kTimeout, 0), 0);

    close_pair(rig, base, pair);
    rig.close(base);
}

void a_timeval_out_of_range_is_einval() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    put_timeval(rig, kTimeout, 0, 1000000);
    CHECK_EQ(wait_select(rig, base, 0, 0, 0, 0, kTimeout, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);

    put_timeval(rig, kTimeout, 100000001, 0);
    CHECK_EQ(wait_select(rig, base, 0, 0, 0, 0, kTimeout, 0), -1);
    CHECK_EQ(rig.err(base), bsd::kEINVAL);

    rig.close(base);
}

void user_signals_end_select_with_zero_and_are_taken() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const TaskSignal signal = allocate_signal();

    i32 result = 1;
    u32 reported = 0;
    u32 left = 1;
    std::function<void()> body = [&] {
        rig.put32(kSignals, signal.mask);
        result = wait_select(rig, base, 0, 0, 0, 0, 0, kSignals);
        reported = rig.get32(kSignals);
        left = rig.get32(exec_rig::g_exec.this_task() + ndk::TC_SIGRECVD) & signal.mask;
    };
    const u32 task = rig.start("select-signal", body);
    CHECK(exec_rig::g_exec.yield_in_native());
    CHECK_EQ(result, 1);

    exec_rig::g_exec.signal_task(task, signal.mask);
    CHECK(exec_rig::g_exec.yield_in_native());

    CHECK_EQ(result, 0);
    CHECK_EQ(reported, signal.mask);
    CHECK_EQ(left, 0u);
    exec_rig::g_exec.free_signal(signal.bit);
    rig.close(base);
}

void signals_are_taken_also_when_a_socket_is_ready() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const TaskSignal signal = allocate_signal();
    const i32 fd = open_socket(rig, base, bsd::kSockDgram, 0);
    CHECK(fd >= 0 && fd < 32);

    exec_rig::g_exec.signal_task(BsdCoresRig::kBoot, signal.mask);
    rig.put32(kSets + 4, 1u << fd);
    rig.put32(kSignals, signal.mask);

    CHECK_EQ(wait_select(rig, base, fd + 1, 0, kSets + 4, 0, 0, kSignals), 1);
    CHECK_EQ(rig.get32(kSets + 4), 1u << fd);
    CHECK_EQ(rig.get32(kSignals), signal.mask);
    CHECK_EQ(rig.get32(BsdCoresRig::kBoot + ndk::TC_SIGRECVD) & signal.mask, 0u);

    CHECK_EQ(close_fd(rig, base, fd), 0);
    exec_rig::g_exec.free_signal(signal.bit);
    rig.close(base);
}

void a_break_bit_in_the_mask_is_the_callers() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    exec_rig::g_exec.signal_task(BsdCoresRig::kBoot, ndk::SIGBREAKF_CTRL_C);
    rig.put32(kSignals, ndk::SIGBREAKF_CTRL_C);

    CHECK_EQ(wait_select(rig, base, 0, 0, 0, 0, 0, kSignals), 0);
    CHECK_EQ(rig.get32(kSignals), ndk::SIGBREAKF_CTRL_C);
    CHECK_EQ(rig.get32(BsdCoresRig::kBoot + ndk::TC_SIGRECVD) & ndk::SIGBREAKF_CTRL_C, 0u);
    rig.close(base);
}

void break_ends_select_with_eintr_and_stays_set() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    i32 result = 1;
    i32 error = 0;
    u32 left = 0;
    std::function<void()> body = [&] {
        result = wait_select(rig, base, 0, 0, 0, 0, 0, 0);
        error = rig.err(base);
        left = rig.get32(exec_rig::g_exec.this_task() + ndk::TC_SIGRECVD) &
               ndk::SIGBREAKF_CTRL_C;
    };
    const u32 task = rig.start("select-break", body);
    CHECK(exec_rig::g_exec.yield_in_native());
    CHECK_EQ(result, 1);

    exec_rig::g_exec.signal_task(task, ndk::SIGBREAKF_CTRL_C);
    CHECK(exec_rig::g_exec.yield_in_native());

    CHECK_EQ(result, -1);
    CHECK_EQ(error, bsd::kEINTR);
    CHECK(left != 0);
    rig.close(base);
}

void a_select_waits_until_data_arrives() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);
    const sock::Handle client = handle_for(rig, base, pair.client);

    i32 result = -2;
    u32 bits = 0;
    std::function<void()> body = [&] {
        rig.put32(kSets, 1u << pair.server);
        result = wait_select(rig, base, 32, kSets, 0, 0, 0, 0);
        bits = rig.get32(kSets);
    };
    rig.start("select-data", body);
    CHECK(exec_rig::g_exec.yield_in_native());
    CHECK_EQ(result, -2);

    const char text[] = "wake";
    u32 sent = 0;
    CHECK_EQ(sock::send(client, reinterpret_cast<const u8*>(text), 4, sent), 0);
    CHECK_EQ(sent, 4u);
    for (u32 turn = 0; turn < 100 && result == -2; ++turn) {
        rig.pump(1);
        exec_rig::g_exec.yield_in_native();
    }

    CHECK_EQ(result, 1);
    CHECK_EQ(bits, 1u << pair.server);

    close_pair(rig, base, pair);
    rig.close(base);
}

void fioasync_sends_sigio_on_arrival() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);
    const sock::Handle client = handle_for(rig, base, pair.client);
    const TaskSignal signal = allocate_signal();
    set_socket_signals(rig, base, ndk::SIGBREAKF_CTRL_C, signal.mask, 0);
    rig.pump(1);

    rig.put32(kValue, 1);
    CHECK_EQ(ioctl_fd(rig, base, pair.server, bsd::kFioasync, kValue), 0);
    exec_rig::g_exec.set_signal(0, signal.mask);

    const char text[] = "x";
    u32 sent = 0;
    CHECK_EQ(sock::send(client, reinterpret_cast<const u8*>(text), 1, sent), 0);
    rig.pump(1);

    CHECK((rig.get32(exec_rig::kData + ndk::TC_SIGRECVD) & signal.mask) != 0);

    exec_rig::g_exec.set_signal(0, signal.mask);
    exec_rig::g_exec.free_signal(signal.bit);
    close_pair(rig, base, pair);
    rig.close(base);
}

void event_mask_queues_events_and_signals() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);
    const sock::Handle client = handle_for(rig, base, pair.client);
    const TaskSignal signal = allocate_signal();

    CHECK_EQ(set_tag(rig, base, bsd::sbtm_setval(bsd::kSbtcSigeventmask), signal.mask), 0u);
    CHECK_EQ(set_option_long(rig, base, pair.server, bsd::kSolSocket, bsd::kSoEventmask,
                             bsd::kFdRead),
             0);
    rig.pump(1);
    exec_rig::g_exec.set_signal(0, signal.mask);

    const char text[] = "x";
    u32 sent = 0;
    CHECK_EQ(sock::send(client, reinterpret_cast<const u8*>(text), 1, sent), 0);
    rig.pump(1);

    CHECK((rig.get32(exec_rig::kData + ndk::TC_SIGRECVD) & signal.mask) != 0);
    rig.put32(kEvents, 0);
    CHECK_EQ(get_socket_events(rig, base, kEvents), pair.server);
    CHECK_EQ(rig.get32(kEvents), bsd::kFdRead);
    CHECK_EQ(get_socket_events(rig, base, kEvents), -1);
    CHECK_EQ(rig.err(base), 0);

    exec_rig::g_exec.set_signal(0, signal.mask);
    exec_rig::g_exec.free_signal(signal.bit);
    close_pair(rig, base, pair);
    rig.close(base);
}

// A sender driven by events writes until a send comes up short and then
// waits to be told. It is told again once there is room, also when the
// library never saw the socket full in between.
void write_events_come_again_after_a_send_that_fell_short() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const Loopback pair = make_loopback_pair(rig, base);
    const sock::Handle server = handle_for(rig, base, pair.server);
    CHECK_EQ(set_option_long(rig, base, pair.client, bsd::kSolSocket, bsd::kSoEventmask,
                             bsd::kFdWrite),
             0);
    rig.pump(1);
    while (get_socket_events(rig, base, kEvents) >= 0) {
    }

    Args send;
    send.d0 = static_cast<u32>(pair.client);
    send.a0 = bsdsocket_rig::BsdRig::kBuf;
    send.d1 = 4096;
    send.d2 = bsd::kMsgDontwait;
    u32 turns = 0;
    while (static_cast<i32>(rig.call(base, lvo::send, send)) == 4096 && turns < 1000) {
        ++turns;
    }
    CHECK(turns < 1000);

    for (u32 turn = 0; turn < 200; ++turn) {
        u8 out[4096];
        u32 got = 0;
        while (sock::receive(server, out, sizeof out, false, got) == 0 && got != 0) {
        }
        rig.pump(1);
    }
    rig.put32(kEvents, 0);
    CHECK_EQ(get_socket_events(rig, base, kEvents), pair.client);
    CHECK_EQ(rig.get32(kEvents), bsd::kFdWrite);

    close_pair(rig, base, pair);
    rig.close(base);
}

void get_socket_events_hands_out_each_socket_once() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const i32 first = open_socket(rig, base, bsd::kSockDgram, 0);
    CHECK(first >= 0);
    CHECK_EQ(bind_fd(rig, base, first, bsd::kInaddrLoopback, 0), 0);
    const u16 first_port = local_port(rig, base, first);
    const i32 second = open_socket(rig, base, bsd::kSockDgram, 0);
    CHECK(second >= 0);
    CHECK_EQ(bind_fd(rig, base, second, bsd::kInaddrLoopback, 0), 0);
    const u16 second_port = local_port(rig, base, second);

    CHECK_EQ(set_option_long(rig, base, first, bsd::kSolSocket, bsd::kSoEventmask, bsd::kFdRead),
             0);
    CHECK_EQ(set_option_long(rig, base, second, bsd::kSolSocket, bsd::kSoEventmask,
                             bsd::kFdRead),
             0);
    rig.pump(1);

    rig.str(kData, "one");
    put_sockaddr(rig, kAddr, bsd::kInaddrLoopback, second_port);
    CHECK_EQ(sendto_fd(rig, base, first, kData, 4, kAddr), 4);
    rig.str(kData, "two");
    put_sockaddr(rig, kAddr, bsd::kInaddrLoopback, first_port);
    CHECK_EQ(sendto_fd(rig, base, second, kData, 4, kAddr), 4);
    rig.pump(1);

    rig.put32(kEvents, 0);
    const i32 a = get_socket_events(rig, base, kEvents);
    const u32 events_a = rig.get32(kEvents);
    rig.put32(kEvents, 0);
    const i32 b = get_socket_events(rig, base, kEvents);
    const u32 events_b = rig.get32(kEvents);
    CHECK(a != b);
    CHECK((a == first && b == second) || (a == second && b == first));
    CHECK_EQ(events_a, bsd::kFdRead);
    CHECK_EQ(events_b, bsd::kFdRead);
    CHECK_EQ(get_socket_events(rig, base, kEvents), -1);

    CHECK_EQ(close_fd(rig, base, second), 0);
    CHECK_EQ(close_fd(rig, base, first), 0);
    rig.close(base);
}

void an_address_change_signals_the_mask() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const TaskSignal signal = allocate_signal();
    CHECK_EQ(set_tag(rig, base, bsd::sbtm_setval(bsd::kSbtcSigAddressChangeMask), signal.mask),
             0u);
    exec_rig::g_exec.set_signal(0, signal.mask);

    sock::note_address_change();
    rig.pump(1);

    CHECK((rig.get32(exec_rig::kData + ndk::TC_SIGRECVD) & signal.mask) != 0);

    exec_rig::g_exec.set_signal(0, signal.mask);
    exec_rig::g_exec.free_signal(signal.bit);
    rig.close(base);
}

}

int main() {
    select_reports_readable_and_writable();
    select_with_a_zero_timeout_polls();
    select_leaves_the_sets_alone_on_ebadf();
    nfds_beyond_the_table_is_cut();
    a_null_set_is_skipped();
    a_timeval_out_of_range_is_einval();
    user_signals_end_select_with_zero_and_are_taken();
    signals_are_taken_also_when_a_socket_is_ready();
    a_break_bit_in_the_mask_is_the_callers();
    break_ends_select_with_eintr_and_stays_set();
    a_select_waits_until_data_arrives();
    fioasync_sends_sigio_on_arrival();
    event_mask_queues_events_and_signals();
    write_events_come_again_after_a_send_that_fell_short();
    get_socket_events_hands_out_each_socket_once();
    an_address_change_signals_the_mask();
    return check::finish("test_bsdsocket_select");
}
