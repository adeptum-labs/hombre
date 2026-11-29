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

// The x86-64 patch interface of abi/hombre_patch.h.

#include "exec_rig.hpp"
#include "abi/hombre_patch.h"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

extern "C" unsigned abi_c_check(void);

namespace {

constexpr u32 kVectors = 5;
constexpr u32 kTripleSlot = 4;  // -30

void native_triple(void*, Machine& m) {
    m.cpu.d[0] = m.cpu.d[1] * 3;
}

constexpr FunctionDef kTriple{30, "Triple", native_triple, 1, {Reg::D1}, false, 0xDEAD, true};

// A library with a gated function and its C++ side.
struct Gated {
    Rig r;
    FunctionSlot slots[kVectors];
    u32 lib = 0;

    Gated() {
        const NativeVector fns[kVectors] = {{nullptr, nullptr}, {nullptr, nullptr},
                                            {nullptr, nullptr}, {nullptr, nullptr},
                                            {native_triple, "Triple"}};
        lib = g_exec.make_native_library("gated.library", kHombreLibVersion, fns, kVectors,
                                         nullptr, LIB_SIZE, slots);
        CHECK(lib != 0);
    }

    // gate: Triple
    u32 triple(u32 v) {
        const FunctionSlot& s = slots[kTripleSlot];
        if (g_exec.patched(s)) {
            const CallResult c = g_exec.call_patched(s, kTriple, lib, args_of<kTriple>(v));
            if (c.state != CallState::Refused) {
                return c.d0;
            }
        }
        return v * 3;
    }
};

struct Seen {
    u32 calls = 0;
    u32 depth = 99;
    HombreRegs regs{};
};

void double_it(HombreCall*, HombreRegs* regs, void* user) {
    Seen& seen = *static_cast<Seen*>(user);
    ++seen.calls;
    seen.depth = g_jit.run_depth();
    seen.regs = *regs;
    regs->d[0] = regs->d[1] * 2;
    regs->d[2] = 0x22;
    regs->a[1] = 0x1111;
    regs->a[7] = 0xBAD0;  // never written back
    regs->ccr = 0x1F;
}

const HombrePatchApi& api() {
    const HombrePatchApi* found = hombre_patch_api(HOMBRE_PATCH_ABI);
    CHECK(found != nullptr);
    return *found;
}

HombrePatchDesc desc(u32 library, i32 offset, HombrePatchFn fn, void* user) {
    return HombrePatchDesc{sizeof(HombrePatchDesc), library, offset, 0, fn, user, "test"};
}

u32 install(const HombrePatchDesc& d) {
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_OK);
    CHECK(handle != 0);
    CHECK(old != 0);
    return handle;
}

void the_header_is_plain_c() {
    CHECK_EQ(abi_c_check(), 0x01020304u);
}

void only_version_one_is_there() {
    Rig r;
    CHECK(hombre_patch_api(0) == nullptr);
    CHECK(hombre_patch_api(2) == nullptr);
    CHECK_EQ(api().version, HOMBRE_PATCH_ABI);
    CHECK_EQ(api().size, sizeof(HombrePatchApi));
}

void install_checks_its_arguments() {
    Gated g;
    Seen seen;
    u32 handle = 0;
    u32 old = 0;
    HombrePatchDesc d = desc(g.lib, -30, double_it, &seen);
    CHECK_EQ(api().install(nullptr, &handle, &old), HOMBRE_E_ARGS);
    CHECK_EQ(api().install(&d, nullptr, &old), HOMBRE_E_ARGS);
    CHECK_EQ(api().install(&d, &handle, nullptr), HOMBRE_E_ARGS);
    d.size = 4;
    CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_E_ARGS);
    d = desc(g.lib, -30, nullptr, &seen);
    CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_E_ARGS);
    d = desc(g.lib, -30, double_it, &seen);
    d.flags = 1;
    CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_E_ARGS);
    for (const i32 offset : {0, 30, -29, -36}) {
        d = desc(g.lib, offset, double_it, &seen);
        CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_E_VECTOR);
    }
    d = desc(0, -30, double_it, &seen);
    CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_E_VECTOR);
    CHECK_EQ(g_exec.patch_records(), 0u);
    CHECK_EQ(handle, 0u);
}

void the_table_holds_256_patches() {
    Gated g;
    Seen seen;
    const HombrePatchDesc d = desc(g.lib, -30, double_it, &seen);
    for (u32 i = 0; i < 256; ++i) {
        install(d);
    }
    u32 handle = 0;
    u32 old = 0;
    CHECK_EQ(api().install(&d, &handle, &old), HOMBRE_E_FULL);
}

void a_68000_caller_reaches_the_patch() {
    Gated g;
    Seen seen;
    install(desc(g.lib, -30, double_it, &seen));
    g.r.cpu().d[1] = 21;
    g.r.cpu().a[2] = 0x2222;
    CHECK_EQ(g.r.call(g.lib, 30), ExitReason::Halt);
    CHECK_EQ(seen.calls, 1u);
    CHECK_EQ(seen.regs.d[1], 21u);
    CHECK_EQ(seen.regs.a[2], 0x2222u);
    CHECK_EQ(seen.regs.a[6], g.lib);
    CHECK_EQ(g.r.cpu().d[0], 42u);
    CHECK_EQ(g.r.cpu().d[2], 0x22u);
    CHECK_EQ(g.r.cpu().a[1], 0x1111u);
    CHECK_EQ(g.r.cpu().a[7], kStack);
    CHECK_EQ(g.r.cpu().sr & 0x1Fu, 0x1Fu);
}

void a_cpp_caller_starts_no_68000_run() {
    Gated g;
    Seen seen;
    install(desc(g.lib, -30, double_it, &seen));
    CHECK_EQ(g.triple(5), 10u);
    CHECK_EQ(seen.depth, 0u);
}

void patches_share_one_native_and_chain() {
    Gated g;
    Seen seen;
    install(desc(g.lib, -30, double_it, &seen));
    const u32 first = g.r.get32(g.lib - 28);
    install(desc(g.lib, -30, double_it, &seen));
    const u32 second = g.r.get32(g.lib - 28);
    CHECK(first != second);
    CHECK_EQ(g.r.get32(first), g.r.get32(second));
    CHECK_EQ(g_exec.patch_records(), 2u);
}

// Calls the old function and adds to what it gives.
struct Adder {
    u32 add = 1;
    u32 calls = 0;
    i32 status = 99;
};

void add_to_old(HombreCall* call, HombreRegs* regs, void* user) {
    Adder& adder = *static_cast<Adder*>(user);
    ++adder.calls;
    adder.status = api().call_old(call, regs);
    regs->d[0] += adder.add;
}

u32 set_function(Rig& r, u32 library, u32 offset, u32 function) {
    LibraryCall args;
    args.a[1] = library;
    args.a[0] = 0 - offset;
    args.d[0] = function;
    u32 old = 0;
    r.cpu().exit = ExitReason::None;
    CHECK(g_exec.call_library(r.base(), exec_lvo::SetFunction, args, old));
    CHECK(old != 0);
    return old;
}

// 68000 code on Triple that gives its argument doubled.
void double_in_68000(Gated& g) {
    g.r.code(kSub, {0xD281, 0x2001, 0x4E75});  // ADD.L D1,D1 ; MOVE.L D1,D0 ; RTS
    set_function(g.r, g.lib, 30, kSub);
}

void call_old_reaches_a_native() {
    Gated g;
    Adder adder;
    install(desc(g.lib, -30, add_to_old, &adder));
    CHECK_EQ(g.triple(5), 16u);
    CHECK_EQ(adder.status, HOMBRE_OK);
    g.r.cpu().d[1] = 5;
    CHECK_EQ(g.r.call(g.lib, 30), ExitReason::Halt);
    CHECK_EQ(g.r.cpu().d[0], 16u);
}

void call_old_reaches_68000_code() {
    Gated g;
    double_in_68000(g);
    Adder adder;
    install(desc(g.lib, -30, add_to_old, &adder));
    CHECK_EQ(g.triple(5), 11u);
    CHECK_EQ(adder.status, HOMBRE_OK);
}

void two_patches_each_run_once() {
    Gated g;
    Adder low;
    Adder high;
    high.add = 100;
    install(desc(g.lib, -30, add_to_old, &low));
    install(desc(g.lib, -30, add_to_old, &high));
    CHECK_EQ(g.triple(5), 116u);
    CHECK_EQ(low.calls, 1u);
    CHECK_EQ(high.calls, 1u);
}

void remove_on_top_restores_the_vector() {
    Gated g;
    const u32 word = g.r.get32(g.lib - 30);
    Adder adder;
    const u32 handle = install(desc(g.lib, -30, add_to_old, &adder));
    CHECK_EQ(api().remove(handle), HOMBRE_OK);
    CHECK_EQ(g.r.get32(g.lib - 30), word);
    CHECK_EQ(g_exec.patch_records(), 0u);
    CHECK(!g_exec.patched(g.slots[kTripleSlot]));
    CHECK_EQ(api().remove(handle), HOMBRE_E_HANDLE);
    CHECK_EQ(api().remove(0), HOMBRE_E_HANDLE);
    CHECK_EQ(api().remove(999), HOMBRE_E_HANDLE);
}

void remove_below_leaves_the_chain_whole() {
    Gated g;
    Adder low;
    Adder high;
    high.add = 100;
    const u32 handle = install(desc(g.lib, -30, add_to_old, &low));
    install(desc(g.lib, -30, add_to_old, &high));
    CHECK_EQ(api().remove(handle), HOMBRE_OK);
    CHECK_EQ(g.triple(5), 115u);
    g.r.cpu().d[1] = 5;
    CHECK_EQ(g.r.call(g.lib, 30), ExitReason::Halt);
    CHECK_EQ(g.r.cpu().d[0], 115u);
    CHECK_EQ(low.calls, 0u);
    CHECK_EQ(high.calls, 2u);
}

// A patch on Triple that answers what AvailMem gives through its vector.
struct Caller {
    u32 exec_base = 0;
    i32 status = 99;
    u32 block = 0;
};

void ask_avail_mem(HombreCall* call, HombreRegs* regs, void* user) {
    Caller& caller = *static_cast<Caller*>(user);
    HombreRegs asked{};
    caller.status = api().call(call, caller.exec_base, -216, &asked);
    regs->d[0] = asked.d[0];
}

void call_goes_through_other_patches() {
    Gated g;
    g.r.code(kSub, {0x7007, 0x4E75});  // MOVEQ #7,D0 ; RTS
    set_function(g.r, g.r.base(), exec_lvo::AvailMem, kSub);
    Caller caller;
    caller.exec_base = g.r.base();
    install(desc(g.lib, -30, ask_avail_mem, &caller));
    CHECK_EQ(g.triple(5), 7u);
    CHECK_EQ(caller.status, HOMBRE_OK);
    CHECK_EQ(api().call(nullptr, g.r.base(), -216, nullptr), HOMBRE_E_ARGS);
}

// AllocMem under a patch: passes the call on, and allocates for itself.
void pass_and_allocate(HombreCall* call, HombreRegs* regs, void* user) {
    Caller& caller = *static_cast<Caller*>(user);
    HombreRegs own{};
    own.d[0] = 32;
    if (caller.block == 0) {
        caller.block = 1;  // not again for its own allocation
        api().call(call, caller.exec_base, -198, &own);
        caller.block = own.d[0];
    }
    caller.status = api().call_old(call, regs);
}

u32 start_program(Rig& r) {
    constexpr u32 kTask = 0xA000;
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(kTask + i, 0);
    }
    r.put8(kTask + LN_TYPE, NT_TASK);
    g_exec.set_this_task(kTask);
    r.put32(0x17F8, 0x808);  // a program whose code holds Rig::call's JSR
    r.put32(0x17FC, 0);
    return g_exec.begin_program(kTask, 0x17FC >> 2, true);
}

void call_old_claims_as_a_direct_call_does() {
    Rig r;
    const u32 program = start_program(r);
    Caller caller;
    caller.exec_base = r.base();
    install(desc(r.base(), -static_cast<i32>(exec_lvo::AllocMem), pass_and_allocate, &caller));
    r.cpu().d[0] = 64;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
    const u32 asked = r.cpu().d[0];
    CHECK(asked != 0);
    CHECK(g_exec.program_holds(program, asked));
    CHECK(caller.block > 1);
    CHECK(!g_exec.program_holds(program, caller.block));
}

void a_crashed_commands_exit_survives_and_alloc_gives_a_block() {
    Rig r;
    Adder adder;
    adder.add = 0;
    install(desc(r.base(), -static_cast<i32>(exec_lvo::AllocMem), add_to_old, &adder));
    r.cpu().exit = ExitReason::BusError;
    const u32 block = g_exec.alloc_mem(64, 0);
    CHECK(block != 0 && block != 64);
    CHECK_EQ(adder.status, HOMBRE_OK);
    CHECK_EQ(r.cpu().exit, ExitReason::BusError);
}

// Ends the run through a native, then passes the call on.
struct Ender {
    u32 library = 0;
    i32 status = 99;
    u32 d0 = 99;
};

void end_native(void*, Machine& m) { m.cpu.exit = ExitReason::BusError; }

void end_then_pass(HombreCall* call, HombreRegs* regs, void* user) {
    Ender& ender = *static_cast<Ender*>(user);
    HombreRegs none{};
    api().call(call, ender.library, -30, &none);
    ender.status = api().call_old(call, regs);
    ender.d0 = regs->d[0];
}

u32 ending_library() {
    const NativeVector fns[5] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                 {nullptr, nullptr}, {end_native, "End"}};
    return g_exec.make_native_library("end.library", kHombreLibVersion, fns, 5);
}

void after_the_run_ended_only_frees_still_run() {
    Rig r;
    const u32 block = g_exec.raw_alloc(64, 0);
    Ender frees;
    frees.library = ending_library();
    install(desc(r.base(), -static_cast<i32>(exec_lvo::FreeMem), end_then_pass, &frees));
    const u32 before = g_exec.free_bytes();
    r.cpu().exit = ExitReason::None;
    g_exec.free_mem(block, 64);
    CHECK_EQ(frees.status, HOMBRE_RAN_ORIGINAL);
    CHECK_EQ(g_exec.free_bytes(), before + 64);

    Ender allocates;
    allocates.library = ending_library();
    install(desc(r.base(), -static_cast<i32>(exec_lvo::AllocMem), end_then_pass, &allocates));
    r.cpu().exit = ExitReason::None;
    (void)g_exec.alloc_mem(64, 0);
    CHECK_EQ(allocates.status, HOMBRE_E_FAILED);
    CHECK_EQ(allocates.d0, 0u);
}

void remember_guest(HombreCall* call, HombreRegs* regs, void* user) {
    Seen& seen = *static_cast<Seen*>(user);
    ++seen.calls;
    uint8_t* bytes = api().guest_bytes(call, regs->d[1], 4);
    CHECK(bytes != nullptr);
    regs->d[0] = hombre_r32(bytes);
    hombre_w32(bytes, 0xCAFEF00Du);
    CHECK(api().guest_bytes(call, kTestGuestBytes - 2, 4) == nullptr);
    CHECK(api().guest_bytes(call, kTestGuestBytes, 1) == nullptr);
    CHECK(api().guest_bytes(call, 0x00F00000, 0x7FFFFFFF) == nullptr);
}

void guest_memory_is_reached_within_its_bounds() {
    Gated g;
    Seen seen;
    install(desc(g.lib, -30, remember_guest, &seen));
    g.r.put32(kData, 0x01020304);
    CHECK_EQ(g.triple(kData), 0x01020304u);
    CHECK_EQ(g.r.get32(kData), 0xCAFEF00Du);
}

void libraries_are_found_by_name() {
    Rig r;
    CHECK_EQ(api().find_library("exec.library"), r.base());
    CHECK_EQ(api().find_library("nothing.library"), 0u);
    CHECK_EQ(api().find_library(nullptr), 0u);
}

u64 little_stack(void*) { return 1024; }

void a_short_host_stack_runs_the_body() {
    Gated g;
    Seen seen;
    install(desc(g.lib, -30, double_it, &seen));
    g_jit.set_stack_probe(little_stack, nullptr);
    CHECK_EQ(g.triple(5), 15u);
    g_jit.set_stack_probe(nullptr, nullptr);
    CHECK_EQ(seen.calls, 0u);
}

}  // namespace

int main() {
    the_header_is_plain_c();
    only_version_one_is_there();
    install_checks_its_arguments();
    the_table_holds_256_patches();
    a_68000_caller_reaches_the_patch();
    a_cpp_caller_starts_no_68000_run();
    patches_share_one_native_and_chain();
    call_old_reaches_a_native();
    call_old_reaches_68000_code();
    two_patches_each_run_once();
    remove_on_top_restores_the_vector();
    remove_below_leaves_the_chain_whole();
    call_goes_through_other_patches();
    call_old_claims_as_a_direct_call_does();
    a_crashed_commands_exit_survives_and_alloc_gives_a_block();
    after_the_run_ended_only_frees_still_run();
    guest_memory_is_reached_within_its_bounds();
    libraries_are_found_by_name();
    a_short_host_stack_runs_the_body();
    return check::finish("test_patch_abi");
}
