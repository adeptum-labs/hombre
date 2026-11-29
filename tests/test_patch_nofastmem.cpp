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

// Patches on exec's memory functions, and what Hombre's own calls do under
// them.

#include "exec_rig.hpp"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

constexpr u32 kPatch = 0x3100;
constexpr u32 kCount = 0x9800;

// What the recording patch saw, and what it answers.
struct Record {
    u32 calls = 0;
    u32 d0 = 0;
    u32 d1 = 0;
    u32 a0 = 0;
    u32 a1 = 0;
    u32 answer = 0x00123450;
} g_record;

void record(void*, Machine& m) {
    ++g_record.calls;
    g_record.d0 = m.cpu.d[0];
    g_record.d1 = m.cpu.d[1];
    g_record.a0 = m.cpu.a[0];
    g_record.a1 = m.cpu.a[1];
    m.cpu.d[0] = g_record.answer;
}

u32 set_function(Rig& r, u32 offset, u32 function) {
    LibraryCall args;
    args.a[1] = r.base();
    args.a[0] = 0 - offset;
    args.d[0] = function;
    u32 old = 0;
    CHECK(g_exec.call_library(r.base(), exec_lvo::SetFunction, args, old));
    CHECK(old != 0);
    return old;
}

// Puts the recording native on exec's vector at offset.
void record_at(Rig& r, u32 offset) {
    const NativeVector fns[5] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                 {nullptr, nullptr}, {record, "Record"}};
    const u32 lib = g_exec.make_native_library("record.library", kHombreLibVersion, fns, 5);
    set_function(r, offset, lib - 30);
    g_record = Record{};
}

// Puts 68000 code on the vector that counts the call and goes on to the old
// function.
void count_at(Rig& r, u32 offset) {
    r.put32(kCount, 0);
    // ADDQ.L #1,kCount.l ; JMP old.l
    r.code(kPatch, {0x52B9, 0x0000, static_cast<u16>(kCount), 0x4EF9, 0, 0});
    const u32 old = set_function(r, offset, kPatch);
    r.put32(kPatch + 8, old);
    g_jit.flush();
}

// The boot task as a program whose code holds Rig::call's JSR.
u32 start_program(Rig& r) {
    constexpr u32 kTask = 0xA000;
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(kTask + i, 0);
    }
    r.put8(kTask + LN_TYPE, NT_TASK);
    r.put32(kTask + TC_SIGALLOC, 0x0000FFFF);
    g_exec.set_this_task(kTask);
    r.put32(0x17F8, 0x808);
    r.put32(0x17FC, 0);
    const u32 program = g_exec.begin_program(kTask, 0x17FC >> 2, true);
    CHECK(program != 0);
    return program;
}

u32 alloc_vec_from_program(Rig& r, u32 bytes) {
    r.cpu().d[0] = bytes;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AllocVec), ExitReason::Halt);
    return r.cpu().d[0];
}

void each_memory_gate_reaches_a_patch() {
    Rig r;
    record_at(r, exec_lvo::AllocMem);
    CHECK_EQ(g_exec.alloc_mem(100, MEMF_CHIP), g_record.answer);
    CHECK_EQ(g_record.d0, 100u);
    CHECK_EQ(g_record.d1, MEMF_CHIP);

    record_at(r, exec_lvo::FreeMem);
    g_exec.free_mem(0x2000, 16);
    CHECK_EQ(g_record.calls, 1u);
    CHECK_EQ(g_record.a1, 0x2000u);
    CHECK_EQ(g_record.d0, 16u);

    record_at(r, exec_lvo::AvailMem);
    CHECK_EQ(g_exec.avail_mem(MEMF_FAST), g_record.answer);
    CHECK_EQ(g_record.d1, MEMF_FAST);

    record_at(r, exec_lvo::AllocVec);
    CHECK_EQ(g_exec.alloc_vec(40, MEMF_CLEAR), g_record.answer);
    CHECK_EQ(g_record.d0, 40u);
    CHECK_EQ(g_record.d1, MEMF_CLEAR);

    record_at(r, exec_lvo::FreeVec);
    g_exec.free_vec(0x2008);
    CHECK_EQ(g_record.calls, 1u);
    CHECK_EQ(g_record.a1, 0x2008u);

    record_at(r, exec_lvo::AllocEntry);
    CHECK_EQ(g_exec.alloc_entry(0x4000), g_record.answer);
    CHECK_EQ(g_record.a0, 0x4000u);

    record_at(r, exec_lvo::FreeEntry);
    g_exec.free_entry(0x4000);
    CHECK_EQ(g_record.calls, 1u);
    CHECK_EQ(g_record.a0, 0x4000u);
}

void unpatched_gates_do_what_the_functions_do() {
    Rig r;
    const u32 before = g_exec.avail_mem(MEMF_ANY);
    const u32 block = g_exec.alloc_mem(64, MEMF_CLEAR);
    CHECK(block != 0);
    CHECK_EQ(g_exec.avail_mem(MEMF_ANY), before - 64);
    g_exec.free_mem(block, 64);
    const u32 vec = g_exec.alloc_vec(64, 0);
    CHECK(vec != 0);
    CHECK_EQ(r.get32(vec - 4), 72u);
    g_exec.free_vec(vec);
    CHECK_EQ(g_exec.avail_mem(MEMF_ANY), before);
}

void alloc_vec_and_ports_allocate_through_alloc_mem() {
    Rig r;
    count_at(r, exec_lvo::AllocMem);
    const u32 vec = g_exec.alloc_vec(100, 0);
    CHECK(vec != 0);
    CHECK_EQ(r.get32(kCount), 1u);
    const u32 port = g_exec.create_port();
    CHECK(port != 0);
    CHECK_EQ(r.get32(kCount), 2u);
    r.cpu().a[0] = port;
    r.cpu().d[0] = 48;
    CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
    CHECK(r.cpu().d[0] != 0);
    CHECK_EQ(r.get32(kCount), 3u);
}

void alloc_vec_under_an_alloc_mem_patch_makes_one_record() {
    Rig r;
    const u32 program = start_program(r);
    count_at(r, exec_lvo::AllocMem);
    const u32 vec = alloc_vec_from_program(r, 100);
    CHECK(vec != 0);
    CHECK_EQ(r.get32(kCount), 1u);
    CHECK(g_exec.program_holds(program, vec - 8));
}

void a_block_hombre_allocates_for_itself_is_not_claimed() {
    Rig r;
    const u32 program = start_program(r);
    count_at(r, exec_lvo::AllocMem);
    // The stack top looks like a call from the program's code.
    r.put32(r.cpu().a[7], 0x1804);
    const u32 block = g_exec.alloc_mem(64, 0);
    CHECK(block != 0);
    CHECK_EQ(r.get32(kCount), 1u);
    CHECK(!g_exec.program_holds(program, block));
}

void the_frees_of_an_ended_program_run_exec_itself() {
    Rig r;
    const u32 program = start_program(r);
    const u32 vec = alloc_vec_from_program(r, 100);
    CHECK(g_exec.program_holds(program, vec - 8));
    record_at(r, exec_lvo::FreeMem);
    const u32 free_before = g_exec.free_bytes();
    // The monitor ends the program's code, which spins.
    r.put16(0x1000, 0x60FE);
    g_jit.flush();
    g_exec.request_rescue(Rescue::End, 0, 0xA000);
    CHECK_EQ(r.go(0x1000, 100), ExitReason::Stopped);
    g_exec.end_program(0xA000);
    CHECK_EQ(g_record.calls, 0u);
    CHECK(g_exec.free_bytes() > free_before);
}

u32 g_after_end = 0;
void allocate_after_the_end(void*, Machine& m) {
    m.cpu.exit = ExitReason::BusError;
    g_after_end = g_exec.alloc_mem(64, 0);
}

void an_allocation_after_the_run_ended_gives_a_block() {
    Rig r;
    count_at(r, exec_lvo::AllocMem);
    const NativeVector fns[5] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                 {nullptr, nullptr}, {allocate_after_the_end, "End"}};
    const u32 lib = g_exec.make_native_library("end.library", kHombreLibVersion, fns, 5);
    g_after_end = 0;
    r.put32(kCount, 0);  // making the library allocated through the patch
    CHECK_EQ(r.call(lib, 30), ExitReason::BusError);
    CHECK(g_after_end != 0);
    CHECK(g_after_end != 64u);
    CHECK_EQ(r.get32(kCount), 0u);
}

// The two patches of NoFastMem, as its code has them: AllocMem asks for chip
// and never fast memory, AvailMem asks for chip as well.
struct NoFastMem {
    static constexpr u32 kAlloc = 0x3200;
    static constexpr u32 kAvail = 0x3220;
    u32 alloc_old = 0;
    u32 avail_old = 0;

    explicit NoFastMem(Rig& r) {
        // BSET #1,D1 ; BCLR #2,D1 ; JMP old.l
        r.code(kAlloc, {0x08C1, 0x0001, 0x0881, 0x0002, 0x4EF9, 0, 0});
        // BSET #1,D1 ; JMP old.l
        r.code(kAvail, {0x08C1, 0x0001, 0x4EF9, 0, 0});
        alloc_old = set_function(r, exec_lvo::AllocMem, kAlloc);
        r.put32(kAlloc + 10, alloc_old);
        avail_old = set_function(r, exec_lvo::AvailMem, kAvail);
        r.put32(kAvail + 6, avail_old);
        g_jit.flush();
    }

    void remove(Rig& r) {
        CHECK_EQ(set_function(r, exec_lvo::AllocMem, alloc_old), kAlloc);
        CHECK_EQ(set_function(r, exec_lvo::AvailMem, avail_old), kAvail);
    }
};

bool in_chip(u32 address) { return address != 0 && address < kTestChipEnd; }

void nofastmem_patches_reach_cpp_callers() {
    Rig r;
    const u32 fast_before = g_exec.avail_mem(MEMF_FAST);
    CHECK(fast_before > 0);
    NoFastMem patches(r);
    CHECK_EQ(g_exec.avail_mem(MEMF_FAST), 0u);
    CHECK_EQ(g_exec.avail_mem(MEMF_ANY), g_exec.avail_mem(MEMF_CHIP));
    CHECK(in_chip(g_exec.alloc_mem(64, MEMF_FAST)));
    CHECK(in_chip(g_exec.alloc_vec(64, MEMF_PUBLIC)));
    CHECK(in_chip(g_exec.create_port()));
    constexpr u32 kList = 0x4000;
    for (u32 i = 0; i < ML_ME; ++i) {
        r.put8(kList + i, 0);
    }
    r.put16(kList + ML_NUMENTRIES, 1);
    r.put32(kList + ML_ME, MEMF_FAST);
    r.put32(kList + ML_ME + ME_LENGTH, 32);
    const u32 list = g_exec.alloc_entry(kList);
    CHECK(in_chip(list));
    CHECK(in_chip(r.get32(list + ML_ME)));
    patches.remove(r);
    CHECK_EQ(g_exec.patch_records(), 0u);
    CHECK(g_exec.avail_mem(MEMF_FAST) > 0);
    CHECK(!in_chip(g_exec.alloc_mem(64, MEMF_PUBLIC)));
}

}  // namespace

int main() {
    each_memory_gate_reaches_a_patch();
    unpatched_gates_do_what_the_functions_do();
    alloc_vec_and_ports_allocate_through_alloc_mem();
    alloc_vec_under_an_alloc_mem_patch_makes_one_record();
    a_block_hombre_allocates_for_itself_is_not_claimed();
    the_frees_of_an_ended_program_run_exec_itself();
    an_allocation_after_the_run_ended_gives_a_block();
    nofastmem_patches_reach_cpp_callers();
    return check::finish("test_patch_nofastmem");
}
