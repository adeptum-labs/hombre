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

// Patches seen by Hombre's own calls to exec.library.

#include "exec_rig.hpp"
#include "abi/hombre_patch.h"

#include <string>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

constexpr u32 kMarker = 0x2A2A2A2A;
constexpr u32 kBootTask = kData;
constexpr u32 kPort = kData + 0x200;
constexpr u32 kMessage = kData + 0x300;
constexpr u32 kChild = kData + 0x400;
constexpr u32 kChildStack = kData + 0x2000;

// A patch that notes its registers, then answers with the marker or calls on.
struct Seen {
    u32 calls = 0;
    HombreRegs regs{};
    bool pass = false;
    Rig* rig = nullptr;
    std::string name;  // the string at A1, read while the patch runs
};

void record(HombreCall* call, HombreRegs* regs, void* user) {
    Seen& seen = *static_cast<Seen*>(user);
    ++seen.calls;
    seen.regs = *regs;
    if (seen.rig != nullptr) {
        seen.name = seen.rig->read_str(regs->a[1]);
    }
    if (seen.pass) {
        hombre_patch_api(HOMBRE_PATCH_ABI)->call_old(call, regs);
    } else {
        regs->d[0] = kMarker;
    }
}

void install(Rig& r, u32 lvo, Seen& seen) {
    const HombrePatchDesc desc{sizeof(HombrePatchDesc), r.base(), -static_cast<i32>(lvo), 0,
                               record, &seen, "exec probe"};
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(hombre_patch_api(HOMBRE_PATCH_ABI)->install(&desc, &handle, &old), HOMBRE_OK);
}

// The running task, with all its signals free.
void make_boot_task(Rig& r) {
    r.put32(kBootTask + TC_SIGALLOC, 0x0000FFFF);
    g_exec.set_this_task(kBootTask);
}

// A PA_SIGNAL port of the running task and a message that replies to it.
void make_port_and_message(Rig& r) {
    r.put8(kPort + mp_Flags, PA_SIGNAL);
    r.put8(kPort + mp_SigBit, 20);
    r.put32(kPort + mp_SigTask, kBootTask);
    r.new_list(kPort + mp_MsgList);
    r.put32(kMessage + mn_ReplyPort, kPort);
}

void type_of_mem_runs_the_patch() {
    Rig r;
    Seen seen;
    install(r, exec_lvo::TypeOfMem, seen);
    CHECK_EQ(g_exec.type_of_mem(0x1111), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x1111u);
}

void add_resource_runs_the_patch() {
    Rig r;
    Seen seen;
    install(r, exec_lvo::AddResource, seen);
    g_exec.add_resource(0x2222);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x2222u);
}

void open_library_hands_the_patch_a_guest_name_and_frees_it() {
    Rig r;
    Seen seen;
    seen.rig = &r;
    install(r, exec_lvo::OpenLibrary, seen);
    const u32 free_before = g_exec.free_bytes();
    CHECK_EQ(g_exec.open_library("probe.library", 37), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK(seen.name == "probe.library");
    CHECK_EQ(seen.regs.d[0], 37u);
    CHECK_EQ(g_exec.free_bytes(), free_before);
}

void open_library_through_a_patch_that_calls_on_opens() {
    Rig r;
    Seen seen;
    seen.pass = true;
    install(r, exec_lvo::OpenLibrary, seen);
    CHECK_EQ(g_exec.open_library("exec.library", 0), r.base());
    CHECK_EQ(seen.calls, 1u);
}

void close_library_runs_the_patch() {
    Rig r;
    Seen seen;
    install(r, exec_lvo::CloseLibrary, seen);
    g_exec.close_library(0x3333);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x3333u);
}

void create_port_runs_the_patch() {
    Rig r;
    Seen seen;
    install(r, exec_lvo::CreateMsgPort, seen);
    CHECK_EQ(g_exec.create_port(), kMarker);
    CHECK_EQ(seen.calls, 1u);
}

void delete_port_runs_the_patch() {
    Rig r;
    Seen seen;
    install(r, exec_lvo::DeleteMsgPort, seen);
    g_exec.delete_port(0x4444);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x4444u);
}

void ports_take_their_signals_through_the_vectors() {
    Rig r;
    make_boot_task(r);
    Seen taken;
    taken.pass = true;
    install(r, exec_lvo::AllocSignal, taken);
    Seen given;
    given.pass = true;
    install(r, exec_lvo::FreeSignal, given);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    CHECK_EQ(taken.calls, 1u);
    CHECK_EQ(taken.regs.d[0], 0xFFFFFFFFu);
    const u32 bit = r.get8(port + mp_SigBit);
    g_exec.delete_port(port);
    CHECK_EQ(given.calls, 1u);
    CHECK_EQ(given.regs.d[0], bit);
}

void post_message_runs_the_patch() {
    Rig r;
    Seen seen;
    install(r, exec_lvo::PutMsg, seen);
    CHECK(g_exec.post_message(0x5555, 0x6666));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x5555u);
    CHECK_EQ(seen.regs.a[1], 0x6666u);
}

void get_message_runs_the_patch() {
    Rig r;
    Seen seen;
    install(r, exec_lvo::GetMsg, seen);
    CHECK_EQ(g_exec.get_message(0x7777), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[0], 0x7777u);
}

void both_replies_run_the_reply_patch() {
    Rig r;
    Seen seen;
    install(r, exec_lvo::ReplyMsg, seen);
    CHECK(g_exec.reply_message(0x8888));
    CHECK_EQ(seen.regs.a[1], 0x8888u);
    CHECK(g_exec.reply_timer_message(0x9999));
    CHECK_EQ(seen.calls, 2u);
    CHECK_EQ(seen.regs.a[1], 0x9999u);
}

// A timer reply made while the scheduler runs puts the message on its port.
void a_reply_from_the_scheduler_runs_no_patch() {
    Rig r;
    make_boot_task(r);
    make_port_and_message(r);
    Seen seen;
    install(r, exec_lvo::ReplyMsg, seen);
    const u32 refused = g_exec.patch_bypasses(Bypass::Scheduler);
    {
        const SchedBusy busy(g_exec);
        CHECK(g_exec.reply_timer_message(kMessage));
    }
    CHECK_EQ(seen.calls, 0u);
    CHECK_EQ(g_exec.patch_bypasses(Bypass::Scheduler), refused + 1);
    CHECK_EQ(r.get32(kPort + mp_MsgList + LH_HEAD), kMessage);
}

void signal_task_runs_the_patch() {
    Rig r;
    Seen seen;
    install(r, exec_lvo::Signal, seen);
    g_exec.signal_task(0xAAAA, 0xBBBB);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0xAAAAu);
    CHECK_EQ(seen.regs.d[0], 0xBBBBu);
}

void a_delivered_message_signals_through_the_vector() {
    Rig r;
    make_boot_task(r);
    make_port_and_message(r);
    Seen seen;
    seen.pass = true;
    install(r, exec_lvo::Signal, seen);
    CHECK(g_exec.post_message(kPort, kMessage));
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], kBootTask);
    CHECK_EQ(seen.regs.d[0], 1u << 20);
    CHECK_EQ(r.get32(kBootTask + TC_SIGRECVD), 1u << 20);
}

void spawn_runs_the_patch() {
    Rig r;
    Seen seen;
    install(r, exec_lvo::AddTask, seen);
    CHECK_EQ(g_exec.spawn(0x1000, 0x2000, 0x3000, false), kMarker);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.a[1], 0x1000u);
    CHECK_EQ(seen.regs.a[2], 0x2000u);
    CHECK_EQ(seen.regs.a[3], 0x3000u);
}

// AddTask has no word for a detached task: the patched call keeps it so.
void a_detached_spawn_stays_detached_through_a_patch() {
    Rig r;
    make_boot_task(r);
    Seen seen;
    seen.pass = true;
    install(r, exec_lvo::AddTask, seen);
    r.put32(kChild + TC_SPREG, kChildStack);
    r.cpu().d[0] = 0x42;
    r.cpu().a[0] = 0x4300;
    CHECK_EQ(g_exec.spawn(kChild, kCode, 0, true), kChild);
    CHECK_EQ(seen.calls, 1u);
    CpuState started{};
    const char* native = nullptr;
    CHECK(g_exec.task_context(static_cast<u32>(g_exec.scheduler().find(kChild)), started, native));
    CHECK_EQ(started.d[0], 0x42u);
    CHECK_EQ(started.a[0], 0x4300u);
    g_exec.end_tasks_of(kBootTask);
    CHECK(g_exec.scheduler().find(kChild) >= 0);
}

// Hombre does its device I/O through exec's vector, as 68000 code does.
void device_io_made_from_cpp_runs_the_do_io_patch() {
    Rig r;
    Seen seen;
    install(r, exec_lvo::DoIO, seen);
    LibraryCall call;
    call.a[1] = 0xCCCC;
    u32 d0 = 0;
    CHECK(g_exec.call_library(r.base(), exec_lvo::DoIO, call, d0));
    CHECK_EQ(d0, kMarker);
    CHECK_EQ(seen.regs.a[1], 0xCCCCu);
}

}  // namespace

int main() {
    device_io_made_from_cpp_runs_the_do_io_patch();
    type_of_mem_runs_the_patch();
    add_resource_runs_the_patch();
    open_library_hands_the_patch_a_guest_name_and_frees_it();
    open_library_through_a_patch_that_calls_on_opens();
    close_library_runs_the_patch();
    create_port_runs_the_patch();
    delete_port_runs_the_patch();
    ports_take_their_signals_through_the_vectors();
    post_message_runs_the_patch();
    get_message_runs_the_patch();
    both_replies_run_the_reply_patch();
    a_reply_from_the_scheduler_runs_no_patch();
    signal_task_runs_the_patch();
    a_delivered_message_signals_through_the_vector();
    spawn_runs_the_patch();
    a_detached_spawn_stays_detached_through_a_patch();
    return check::finish("test_patch_exec");
}
