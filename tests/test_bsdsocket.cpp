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

// The bases of bsdsocket.library, the calls through them, errno and the
// tags, and the waits of a task inside a library function.

#include "bsdsocket_rig.hpp"

#include <functional>
#include <initializer_list>
#include <string>
#include <utility>

using hombre::i32;
using hombre::u32;
using hombre::u64;
using hombre::m68k::ExitReason;
using bsdsocket_rig::Args;
using bsdsocket_rig::BsdCoresRig;
using bsdsocket_rig::BsdRig;
using exec_rig::g_jit;
namespace bsd = hombre::bsd;
namespace bsdsock = hombre::bsdsock;
namespace lvo = hombre::bsdsocket_lvo;
namespace ndk = hombre::ndk;
namespace sock = hombre::net::sock;

namespace {

void make_boot_task(BsdRig& rig) {
    for (u32 i = 0; i < ndk::TC_SIZE; ++i) {
        rig.put8(exec_rig::kData + i, 0);
    }
    rig.put8(exec_rig::kData + ndk::LN_TYPE, ndk::NT_TASK);
    rig.put32(exec_rig::kData + ndk::TC_SIGALLOC, 0x0000FFFF);
    exec_rig::g_exec.set_this_task(exec_rig::kData);
}

// A one-segment seglist whose code is [0x1800, 0x2000), where a rig's call
// puts its JSR: the BPTR of the segment's link at 0x17FC.
u32 program_segment(BsdRig& rig) {
    rig.put32(0x17F8, 0x808);
    rig.put32(0x17FC, 0);
    return 0x17FC >> 2;
}

i32 add_descriptor(BsdRig& rig, u32 base, sock::Handle h) {
    rig.cpu().a[6] = base;
    bsdsock::Call call(rig.library(), rig.m, lvo::socket);
    CHECK(call.ok());
    return call.add_descriptor(h);
}

// One SocketBaseTagList call whose tags start at kBuf; the answers land in
// the tag items and in kBuf2.
u32 run_tags(BsdRig& rig, u32 base, std::initializer_list<std::pair<u32, u32>> items) {
    u32 at = BsdRig::kBuf;
    for (const std::pair<u32, u32>& item : items) {
        rig.put32(at, item.first);
        rig.put32(at + 4, item.second);
        at += 8;
    }
    rig.put32(at, 0);
    rig.put32(at + 4, 0);
    Args args;
    args.a0 = BsdRig::kBuf;
    return rig.call(base, lvo::SocketBaseTagList, args);
}

void the_library_opens_with_version_4_and_60() {
    BsdRig rig;
    const u32 four = rig.open(4);
    CHECK(four != 0);
    const u32 sixty = rig.open(60);
    CHECK(sixty != 0);
    CHECK(four != sixty);
    rig.close(four);
    rig.close(sixty);
}

void refuses_61() {
    BsdRig rig;
    CHECK_EQ(rig.open(61), 0u);
}

void each_open_gets_its_own_base() {
    BsdRig rig;
    const u32 a = rig.open(4);
    const u32 b = rig.open(4);
    CHECK(a != 0 && b != 0);
    CHECK(a != b);
    CHECK(a != rig.library().base());
    CHECK(b != rig.library().base());

    const u32 master = rig.library().base() - lvo::socket;
    CHECK_EQ(rig.get16(a - lvo::socket), 0x4EF9u);
    CHECK_EQ(rig.get32(a - lvo::socket + 2), master);
    CHECK_EQ(rig.get16(b - lvo::socket), 0x4EF9u);
    CHECK_EQ(rig.get32(b - lvo::socket + 2), master);
    rig.close(a);
    rig.close(b);
}

void a_patch_on_the_library_reaches_every_base() {
    BsdRig rig;
    const u32 a = rig.open(4);
    rig.code(0x2000, {0x704D, 0x4E75});  // MOVEQ #77,D0 ; RTS
    g_jit.flush();
    rig.cpu().a[1] = rig.library().base();
    rig.cpu().a[0] = 0 - lvo::getdtablesize;
    rig.cpu().d[0] = 0x2000;
    CHECK_EQ(rig.exec(hombre::exec_lvo::SetFunction), ExitReason::Halt);

    const u32 b = rig.open(4);
    CHECK_EQ(rig.call(a, lvo::getdtablesize, Args{}), 77u);
    CHECK_EQ(rig.call(b, lvo::getdtablesize, Args{}), 77u);
    rig.close(a);
    rig.close(b);
}

void the_base_is_not_program_memory() {
    BsdRig rig;
    make_boot_task(rig);
    const u32 program = exec_rig::g_exec.begin_program(exec_rig::kData, program_segment(rig),
                                                      true);
    CHECK(program != 0);

    rig.cpu().d[0] = 64;
    rig.cpu().d[1] = ndk::MEMF_PUBLIC;
    CHECK_EQ(rig.exec(hombre::exec_lvo::AllocMem), ExitReason::Halt);
    const u32 block = rig.cpu().d[0];
    CHECK(block != 0);
    CHECK(exec_rig::g_exec.program_holds(program, block));

    const u32 base = rig.open(4);
    CHECK(base != 0);
    const u32 memory = base - (2 + bsdsock::kVectors * ndk::LIB_VECTSIZE);
    CHECK(!exec_rig::g_exec.program_holds(program, memory));
    CHECK(!exec_rig::g_exec.program_holds(program, base));
    rig.close(base);
}

void errno_goes_to_the_pointer_given() {
    BsdRig rig;
    const u32 base = rig.open(4);
    Args args;
    args.d0 = 4;
    args.a0 = BsdRig::kBuf;
    rig.call(base, lvo::SetErrnoPtr, args);
    CHECK_EQ(rig.call(base, lvo::bpf_open, Args{}), 0xFFFFFFFFu);
    CHECK_EQ(rig.get32(BsdRig::kBuf), 78u);
    CHECK_EQ(rig.err(base), 78);

    rig.put32(BsdRig::kBuf, 0xEEEEEEEEu);
    args.d0 = 1;
    rig.call(base, lvo::SetErrnoPtr, args);
    CHECK_EQ(rig.call(base, lvo::bpf_open, Args{}), 0xFFFFFFFFu);
    CHECK_EQ(rig.get8(BsdRig::kBuf), 78u);
    CHECK_EQ(rig.get8(BsdRig::kBuf + 1), 0xEEu);

    rig.put32(BsdRig::kBuf2, 0xEEEEEEEEu);
    args.d0 = 2;
    args.a0 = BsdRig::kBuf2;
    rig.call(base, lvo::SetErrnoPtr, args);
    CHECK_EQ(rig.call(base, lvo::bpf_open, Args{}), 0xFFFFFFFFu);
    CHECK_EQ(rig.get16(BsdRig::kBuf2), 78u);
    CHECK_EQ(rig.get16(BsdRig::kBuf2 + 2), 0xEEEEu);

    rig.put32(BsdRig::kBuf2, 0xEEEEEEEEu);
    args.d0 = 3;
    rig.call(base, lvo::SetErrnoPtr, args);
    CHECK_EQ(rig.call(base, lvo::bpf_open, Args{}), 0xFFFFFFFFu);
    CHECK_EQ(rig.get16(BsdRig::kBuf2), 78u);
    CHECK_EQ(rig.get8(BsdRig::kBuf2 + 2), 0xEEu);
    CHECK_EQ(rig.err(base), 78);
}

void an_unknown_base_answers_minus_one() {
    BsdRig rig;
    const u32 base = rig.open(4);
    Args args;
    args.d0 = 4;
    args.a0 = BsdRig::kBuf;
    rig.call(base, lvo::SetErrnoPtr, args);
    CHECK_EQ(rig.call(base, lvo::bpf_open, Args{}), 0xFFFFFFFFu);
    rig.put32(BsdRig::kBuf, 0xEEEEEEEEu);

    CHECK_EQ(rig.call(rig.library().base(), lvo::bpf_open, Args{}), 0xFFFFFFFFu);
    CHECK_EQ(rig.get32(BsdRig::kBuf), 0xEEEEEEEEu);

    constexpr u32 kRandom = 0x60000;
    rig.put16(kRandom - lvo::bpf_open, 0x4EF9);
    rig.put32(kRandom - lvo::bpf_open + 2, rig.library().base() - lvo::bpf_open);
    CHECK_EQ(rig.call(kRandom, lvo::bpf_open, Args{}), 0xFFFFFFFFu);
    CHECK_EQ(rig.get32(BsdRig::kBuf), 0xEEEEEEEEu);
    CHECK_EQ(rig.err(base), 78);
}

void spans_outside_ram_or_in_the_hardware_are_refused() {
    CHECK(bsdsock::guest_span_ok(0, 0, 0x4000000));
    CHECK(bsdsock::guest_span_ok(0x3FFFFFC, 4, 0x4000000));
    CHECK(!bsdsock::guest_span_ok(0x3FFFFFC, 5, 0x4000000));
    CHECK(!bsdsock::guest_span_ok(0xFFFFFFF0, 0x20, 0x4000000));
    CHECK(!bsdsock::guest_span_ok(0x9FFFFC, 8, 0x4000000));
    CHECK(bsdsock::guest_span_ok(0x1000000, 4, 0x4000000));
}

void socket_base_tags_get_and_set() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    sock::Handle sockets[6];
    for (u32 i = 0; i < 6; ++i) {
        CHECK_EQ(sock::open(sock::Kind::Stream, sockets[i]), 0);
        CHECK_EQ(add_descriptor(rig, base, sockets[i]), static_cast<i32>(i));
    }

    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_getval(bsd::kSbtcBreakmask), 0}}), 0u);
    CHECK_EQ(rig.get32(BsdRig::kBuf + 4), ndk::SIGBREAKF_CTRL_C);
    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_setval(bsd::kSbtcBreakmask), 0x1234}}), 0u);
    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_getval(bsd::kSbtcBreakmask), 0}}), 0u);
    CHECK_EQ(rig.get32(BsdRig::kBuf + 4), 0x1234u);

    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_getref(bsd::kSbtcDtablesize), BsdRig::kBuf2}}),
             0u);
    CHECK_EQ(rig.get32(BsdRig::kBuf2), 64u);
    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_setval(bsd::kSbtcDtablesize), 300}}), 1u);
    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_setval(bsd::kSbtcDtablesize), 256}}), 0u);
    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_getref(bsd::kSbtcDtablesize), BsdRig::kBuf2}}),
             0u);
    CHECK_EQ(rig.get32(BsdRig::kBuf2), 256u);
    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_setval(bsd::kSbtcDtablesize), 5}}), 1u);
    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_setval(bsd::kSbtcDtablesize), 6}}), 0u);

    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_setval(bsd::kSbtcErrnolongptr), BsdRig::kBuf2}}),
             0u);
    rig.put32(BsdRig::kBuf2, 0xEEEEEEEEu);
    CHECK_EQ(rig.call(base, lvo::bpf_open, Args{}), 0xFFFFFFFFu);
    CHECK_EQ(rig.get32(BsdRig::kBuf2), 78u);

    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_getval(bsd::kSbtcErrnostrptr), 61}}), 0u);
    CHECK(rig.read_str(rig.get32(BsdRig::kBuf + 4)) == "Connection refused");

    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_getval(bsd::kSbtcHaveRoutingApi), 0}}), 0u);
    CHECK_EQ(rig.get32(BsdRig::kBuf + 4), 0u);
    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_getval(bsd::kSbtcHaveAddressConversionApi), 0}}),
             0u);
    CHECK_EQ(rig.get32(BsdRig::kBuf + 4), 1u);
    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_getval(bsd::kSbtcHaveLocalDatabaseApi), 0}}), 0u);
    CHECK_EQ(rig.get32(BsdRig::kBuf + 4), 1u);

    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_setval(bsd::kSbtcFdcallback), 0}}), 1u);
    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_setval(900), 0}}), 1u);
    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_setval(bsd::kSbtcUdpChecksum), 0}}), 1u);

    Args args;
    args.a0 = 0xFFFFFFF0u;
    CHECK_EQ(rig.call(base, lvo::SocketBaseTagList, args), 1u);
    CHECK_EQ(rig.err(base), bsd::kEFAULT);

    rig.put32(BsdRig::kBuf2, 0xEEEEEEEEu);
    rig.put32(BsdRig::kBuf2 + 4, 0xEEEEEEEEu);
    const u64 bytes = sock::summary().bytes_out;
    CHECK_EQ(run_tags(rig, base, {{bsd::sbtm_getref(bsd::kSbtcGetBytesSent), BsdRig::kBuf2}}),
             0u);
    CHECK_EQ(rig.get32(BsdRig::kBuf2), static_cast<u32>(bytes >> 32));
    CHECK_EQ(rig.get32(BsdRig::kBuf2 + 4), static_cast<u32>(bytes));
}

void getdtablesize_is_64() {
    BsdRig rig;
    const u32 base = rig.open(4);
    CHECK_EQ(rig.call(base, lvo::getdtablesize, Args{}), 64u);
    rig.close(base);
}

void a_program_that_ends_leaves_no_sockets() {
    BsdRig rig;
    make_boot_task(rig);
    const u32 before = exec_rig::g_exec.free_bytes();
    const u32 base = rig.open(4);
    CHECK(base != 0);
    const u32 clone_bytes = before - exec_rig::g_exec.free_bytes();
    CHECK(clone_bytes != 0);

    sock::Handle h;
    CHECK_EQ(sock::open(sock::Kind::Stream, h), 0);
    CHECK_EQ(add_descriptor(rig, base, h), 0);
    CHECK(sock::valid(h));

    rig.library().close_left_open(exec_rig::kData);
    CHECK(!sock::valid(h));
    CHECK_EQ(rig.call(base, lvo::getdtablesize, Args{}), 0xFFFFFFFFu);
    CHECK_EQ(exec_rig::g_exec.free_bytes(), before - clone_bytes);

    // The retired ring keeps sixteen bases and frees the oldest after that.
    for (u32 i = 0; i < 16; ++i) {
        CHECK(rig.open(4) != 0);
        rig.library().close_left_open(exec_rig::kData);
    }
    CHECK_EQ(before - exec_rig::g_exec.free_bytes(), 16 * clone_bytes);
}

void close_frees_the_base() {
    BsdRig rig;
    const u32 before = exec_rig::g_exec.free_bytes();
    const u32 base = rig.open(4);
    CHECK(base != 0);
    CHECK(exec_rig::g_exec.free_bytes() < before);
    rig.close(base);
    CHECK_EQ(exec_rig::g_exec.free_bytes(), before);
}

void a_change_before_the_sleep_still_wakes() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    sock::Handle h;
    CHECK_EQ(sock::open(sock::Kind::Stream, h), 0);
    sock::take_changes();

    bsdsock::Wait result = bsdsock::Wait::WouldBlock;
    std::function<void()> body = [&] {
        rig.cpu().a[6] = base;
        bsdsock::Call call(rig.library(), rig.m, lvo::Errno);
        bsdsock::WaitOn on;
        on.add(h);
        {
            sock::detail::Locked locked;
            CHECK(locked.ok());
            sock::detail::mark_changed(h.index);
        }
        u32 signals = 0;
        result = call.wait_on(on, bsdsock::kForever, 0, signals);
        CHECK_EQ(signals, 0u);
    };
    rig.start("waiter", body);

    CHECK(exec_rig::g_exec.yield_in_native());
    CHECK(sock::changes_waiting());
    rig.library().poll();
    CHECK(exec_rig::g_exec.yield_in_native());
    CHECK(result == bsdsock::Wait::Ready);
    sock::release(h);
}

void break_ends_a_blocking_wait_with_eintr() {
    BsdCoresRig rig;
    const u32 base = rig.open(4);
    CHECK(base != 0);

    sock::Handle h;
    CHECK_EQ(sock::open(sock::Kind::Stream, h), 0);

    bsdsock::Wait result = bsdsock::Wait::Ready;
    u32 pending = 0;
    bool run_goes_on = false;
    std::function<void()> body = [&] {
        rig.cpu().a[6] = base;
        bsdsock::Call call(rig.library(), rig.m, lvo::Errno);
        result = call.wait_for(h, sock::kCanRead, bsdsock::kForever);
        pending = rig.get32(exec_rig::g_exec.this_task() + ndk::TC_SIGRECVD);
        run_goes_on = rig.cpu().exit == ExitReason::None;
    };
    const u32 task = rig.start("blocked", body);

    CHECK(exec_rig::g_exec.yield_in_native());
    CHECK_EQ(rig.get32(task + ndk::TC_SIGRECVD), 0u);
    exec_rig::g_exec.signal_task(task, ndk::SIGBREAKF_CTRL_C);
    CHECK(exec_rig::g_exec.yield_in_native());

    CHECK(result == bsdsock::Wait::Interrupted);
    CHECK((pending & ndk::SIGBREAKF_CTRL_C) != 0);
    CHECK(run_goes_on);
    CHECK_EQ(rig.call(base, lvo::getdtablesize, Args{}), 64u);
    sock::release(h);
}

}

int main() {
    the_library_opens_with_version_4_and_60();
    refuses_61();
    each_open_gets_its_own_base();
    a_patch_on_the_library_reaches_every_base();
    the_base_is_not_program_memory();
    errno_goes_to_the_pointer_given();
    an_unknown_base_answers_minus_one();
    spans_outside_ram_or_in_the_hardware_are_refused();
    socket_base_tags_get_and_set();
    getdtablesize_is_64();
    a_program_that_ends_leaves_no_sockets();
    close_frees_the_base();
    a_change_before_the_sleep_still_wakes();
    break_ends_a_blocking_wait_with_eintr();
    return check::finish("test_bsdsocket");
}
