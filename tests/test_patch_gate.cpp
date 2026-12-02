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

// Gates: C++ library methods that go through their vector when it is patched.

#include "exec_rig.hpp"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

constexpr u32 kPatch = 0x3100;
constexpr u32 kStubAt = 0x3200;
constexpr u32 kVectors = 6;
constexpr u32 kTripleSlot = 4;  // -30
constexpr u32 kPairSlot = 5;    // -36

u32 g_native_calls = 0;
u32 g_stub_depth = 0;
u32 g_stub_pc = 0;

void native_triple(void*, Machine& m) {
    ++g_native_calls;
    m.cpu.d[0] = m.cpu.d[1] * 3;
}

// Reached through a stub: notes where it runs.
void native_nine(void*, Machine& m) {
    g_stub_depth = m.jit->run_depth();
    g_stub_pc = m.cpu.pc;
    m.cpu.d[0] = 9;
}

void native_end(void*, Machine& m) {
    m.cpu.exit = ExitReason::BusError;
}

constexpr FunctionDef kTriple{30, "Triple", native_triple, 1, {Reg::D1}, false, 0xDEAD, true};
constexpr FunctionDef kPair{36, "Pair", native_triple, 2, {Reg::D0, Reg::A1}, true, 0, true};

// A library with a gated function and its C++ side.
struct Gated {
    Rig r;
    FunctionSlot slots[kVectors];
    u32 lib = 0;
    u32 bodies = 0;

    Gated() {
        const NativeVector fns[kVectors] = {{nullptr, nullptr}, {nullptr, nullptr},
                                            {nullptr, nullptr}, {nullptr, nullptr},
                                            {native_triple, "Triple"},
                                            {native_triple, "Pair"}};
        lib = g_exec.make_native_library("gated.library", kHombreLibVersion, fns, kVectors,
                                         nullptr, LIB_SIZE, slots);
        CHECK(lib != 0);
        g_native_calls = 0;
    }

    u32 triple_body(u32 v) {
        ++bodies;
        return v * 3;
    }

    // gate: Triple
    u32 triple(u32 v) {
        const FunctionSlot& s = slots[kTripleSlot];
        if (g_exec.patched(s)) {
            LibraryCall regs = args_of<kTriple>(v);
            const CallResult c = g_exec.call_patched(s, kTriple, lib, regs);
            if (c.state != CallState::Refused) {
                return c.d0;
            }
        }
        return triple_body(v);
    }

    void set(u32 offset, u32 function) {
        r.cpu().a[1] = lib;
        r.cpu().a[0] = 0 - offset;
        r.cpu().d[0] = function;
        CHECK_EQ(r.exec(exec_lvo::SetFunction), ExitReason::Halt);
    }

    // Puts a stub of the native on vector 30 of a second library at kStubAt.
    void make_stub(NativeFn fn) {
        const NativeVector fns[5] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                     {nullptr, nullptr}, {fn, "Stubbed"}};
        const u32 other = g_exec.make_native_library("other.library", kHombreLibVersion, fns, 5);
        r.put32(kStubAt, r.get32(other - 30));
    }
};

void slots_name_their_vectors() {
    Gated g;
    CHECK_EQ(g.slots[kTripleSlot].vector, g.lib - 30);
    CHECK_EQ(g.slots[kTripleSlot].original, g.r.get32(g.lib - 30));
    CHECK(!g_exec.patched(g.slots[kTripleSlot]));
    CHECK(!g_exec.patched(FunctionSlot{}));
}

void an_unpatched_gate_runs_the_body() {
    Gated g;
    CHECK_EQ(g.triple(5), 15u);
    CHECK_EQ(g.bodies, 1u);
    CHECK_EQ(g_native_calls, 0u);
}

void a_patched_gate_runs_68000_code() {
    Gated g;
    g.r.code(kPatch, {0xD281, 0x2001, 0x4E75});  // ADD.L D1,D1 ; MOVE.L D1,D0 ; RTS
    g.set(30, kPatch);
    CHECK(g_exec.patched(g.slots[kTripleSlot]));
    g.r.cpu().d[1] = 0x1111;
    CHECK_EQ(g.triple(5), 10u);
    CHECK_EQ(g.bodies, 0u);
    CHECK_EQ(g.r.cpu().d[1], 0x1111u);
}

void arguments_go_to_their_registers_and_d1_comes_back() {
    Gated g;
    // MOVE.L A1,D1 ; ADD.L D1,D0 ; RTS
    g.r.code(kPatch, {0x2209, 0xD081, 0x4E75});
    g.set(36, kPatch);
    LibraryCall regs = args_of<kPair>(40, 2);
    const CallResult c = g_exec.call_patched(g.slots[kPairSlot], kPair, g.lib, regs);
    CHECK(c.state == CallState::Ran);
    CHECK_EQ(c.d0, 42u);
    CHECK_EQ(c.d1, 2u);
}

void a_jump_to_a_native_stub_starts_no_nested_run() {
    Gated g;
    g.make_stub(native_nine);
    g.set(30, kStubAt);
    g.r.cpu().pc = 0x1234;
    g_stub_depth = 99;
    CHECK_EQ(g.triple(5), 9u);
    CHECK_EQ(g_stub_depth, 0u);
    CHECK_EQ(g_stub_pc, kStubAt + 2);
    CHECK_EQ(g.r.cpu().pc, 0x1234u);
}

void a_native_that_ends_the_run_is_reported_at_its_pc() {
    Gated g;
    g.make_stub(native_end);
    g.set(30, kStubAt);
    g.r.cpu().pc = 0x1234;
    g.r.cpu().exit = ExitReason::None;
    g_lines.clear();
    CHECK_EQ(g.triple(5), 0xDEADu);
    // The log has the pc the native left; the caller has its own back.
    CHECK(logged_containing("ended with BusError at"));
    CHECK(logged_containing("$3202"));
    CHECK_EQ(g.r.cpu().pc, 0x1234u);
}

// 68000 code on Triple that gives its argument doubled.
void double_triple(Gated& g) {
    g.r.code(kPatch, {0xD281, 0x2001, 0x4E75});  // ADD.L D1,D1 ; MOVE.L D1,D0 ; RTS
    g.set(30, kPatch);
}

// The body ran twice, was counted twice and logged once.
void check_refused(Gated& g, Bypass why, const char* reason) {
    const u32 before = g_exec.patch_bypasses(why);
    g_lines.clear();
    CHECK_EQ(g.triple(5), 15u);
    CHECK_EQ(g.triple(5), 15u);
    CHECK_EQ(g_exec.patch_bypasses(why), before + 2);
    CHECK_EQ(g_lines.size(), 1u);
    CHECK(logged(std::string("exec: gated.library Triple patched, original run: ") + reason));
}

void no_stack_refuses_68000_code() {
    Gated g;
    double_triple(g);
    g.r.cpu().a[7] = 0;
    check_refused(g, Bypass::NoStack, "no stack");
}

void no_stack_still_runs_a_native_stub() {
    Gated g;
    g.make_stub(native_nine);
    g.set(30, kStubAt);
    g.r.cpu().a[7] = 0;
    CHECK_EQ(g.triple(5), 9u);
}

constexpr u32 kTaskAt = 0x9000;

void make_task(Gated& g, u32 lower, u32 upper) {
    for (u32 i = 0; i < TC_SIZE; ++i) {
        g.r.put8(kTaskAt + i, 0);
    }
    g.r.put8(kTaskAt + LN_TYPE, NT_TASK);
    g.r.put32(kTaskAt + TC_SIGALLOC, 0x0000FFFF);
    g.r.put32(kTaskAt + TC_SPLOWER, lower);
    g.r.put32(kTaskAt + TC_SPUPPER, upper);
    g_exec.set_this_task(kTaskAt);
}

void a_short_task_stack_is_refused_and_left_alone() {
    Gated g;
    double_triple(g);
    const u32 sp = g.r.cpu().a[7];
    make_task(g, sp - 100, sp + 4);
    for (u32 at = sp - 200; at < sp - 100; at += 4) {
        g.r.put32(at, 0xCAFEF00D);
    }
    check_refused(g, Bypass::NoStack, "no stack");
    for (u32 at = sp - 200; at < sp - 100; at += 4) {
        CHECK_EQ(g.r.get32(at), 0xCAFEF00Du);
    }
    // With room enough the patch runs.
    make_task(g, sp - 0x1000, sp + 4);
    CHECK_EQ(g.triple(5), 10u);
}

u64 little_stack(void*) { return 1024; }

void a_short_host_stack_refuses_both_kinds() {
    Gated g;
    double_triple(g);
    g_jit.set_stack_probe(little_stack, nullptr);
    check_refused(g, Bypass::TooDeep, "nested too deep");
    g.make_stub(native_nine);
    g.set(30, kStubAt);
    CHECK_EQ(g.triple(5), 15u);
    g_jit.set_stack_probe(nullptr, nullptr);
}

Gated* g_gated = nullptr;
u32 g_inside = 0;

// Ends the run and calls the gate from the native that did.
void end_then_triple(void*, Machine& m) {
    m.cpu.exit = ExitReason::BusError;
    g_inside = g_gated->triple(5);
}

void an_ended_run_runs_the_body() {
    Gated g;
    double_triple(g);
    g_gated = &g;
    const NativeVector fns[5] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                 {nullptr, nullptr}, {end_then_triple, "End"}};
    const u32 other = g_exec.make_native_library("end.library", kHombreLibVersion, fns, 5);
    const u32 before = g_exec.patch_bypasses(Bypass::RunEnded);
    CHECK_EQ(g.r.call(other, 30), ExitReason::BusError);
    CHECK_EQ(g_inside, 15u);
    CHECK_EQ(g_exec.patch_bypasses(Bypass::RunEnded), before + 1);
}

bool triple_while_idle(void*) {
    g_inside = g_gated->triple(5);
    return false;
}

void the_idle_poll_runs_the_body() {
    Gated g;
    double_triple(g);
    g_gated = &g;
    make_task(g, 0, 0);
    g_exec.set_idle_hook(IdleHook{triple_while_idle, nullptr});
    g_inside = 0;
    g.r.cpu().d[0] = SIGBREAKF_CTRL_C;  // a signal a poll could raise
    (void)g.r.exec(exec_lvo::Wait);
    CHECK_EQ(g_inside, 15u);
    CHECK(g_exec.patch_bypasses(Bypass::Scheduler) > 0);
    CHECK_EQ(g.triple(5), 10u);
}

void triple_on_expiry(void*, u64) { g_inside = g_gated->triple(5); }
bool always_pending(void*) { return true; }
u64 some_time(void*) { return 1000; }

void expiring_timers_runs_the_body() {
    Gated g;
    double_triple(g);
    g_gated = &g;
    CHECK(g_exec.add_timer_hook(TimerHook{triple_on_expiry, always_pending, nullptr}));
    TaskHost host{};
    host.now_us = some_time;
    g_exec.set_task_host(host);
    g_inside = 0;
    g_exec.expire_timers();
    CHECK_EQ(g_inside, 15u);
    CHECK_EQ(g.triple(5), 10u);
}

bool create_context(void*, u32) { return true; }
void triple_on_switch(void*, u32, u32) { g_inside = g_gated->triple(5); }

void a_task_switch_runs_the_body() {
    Gated g;
    double_triple(g);
    g_gated = &g;
    make_task(g, 0, 0);
    TaskHost host{};
    host.create = create_context;
    host.switch_to = triple_on_switch;
    g_exec.set_task_host(host);
    constexpr u32 kOther = 0xA000;
    for (u32 i = 0; i < TC_SIZE; ++i) {
        g.r.put8(kOther + i, 0);
    }
    g.r.put32(kOther + TC_SPREG, 0xB000);
    CHECK_EQ(g_exec.spawn(kOther, 0x2000, 0, false), kOther);
    g_inside = 0;
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(g_inside, 15u);
    CHECK_EQ(g.triple(5), 10u);
}

void forbid_and_disable_run_the_patch() {
    Gated g;
    double_triple(g);
    make_task(g, 0, 0);
    CHECK_EQ(g.r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(g.r.exec(exec_lvo::Disable), ExitReason::Halt);
    CHECK_EQ(g.triple(5), 10u);
}

void a_disk_function_that_cannot_run_fails_softly() {
    Gated g;
    double_triple(g);
    g.r.cpu().a[7] = 0;
    g_lines.clear();
    LibraryCall args;
    args.d[1] = 5;
    u32 d0 = 77;
    CHECK(!g_exec.call_library(g.lib, 30, args, d0));
    CHECK_EQ(d0, 77u);
    CHECK(logged("exec: library call refused: no stack"));
}

// --- patch runs ---------------------------------------------------------

void native_answer(void*, Machine& m) { native::set_result(m, 42); }

// A native sets its result only while no run has ended; a call from outside
// any run gets it whatever the last run left.
void a_call_from_cpp_gets_the_result_after_an_ended_run() {
    Gated g;
    const NativeVector fns[5] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                 {nullptr, nullptr}, {native_answer, "Answer"}};
    const u32 lib = g_exec.make_native_library("answer.library", kHombreLibVersion, fns, 5);
    g.r.cpu().exit = ExitReason::Halt;
    LibraryCall args;
    args.d[0] = 7;
    u32 d0 = 0;
    CHECK(g_exec.call_library(lib, 30, args, d0));
    CHECK_EQ(d0, 42u);
    CHECK_EQ(g.r.cpu().exit, ExitReason::Halt);
}

void a_faulting_patch_is_taken_off_and_the_caller_goes_on() {
    Gated g;
    g.r.code(kPatch, {0x4AFC});  // ILLEGAL
    g.set(30, kPatch);
    g.r.cpu().exit = ExitReason::None;
    g_lines.clear();
    CHECK_EQ(g.triple(5), 0xDEADu);
    CHECK_EQ(g.bodies, 0u);
    CHECK_EQ(g.r.cpu().exit, ExitReason::None);
    CHECK(!g_exec.patched(g.slots[kTripleSlot]));
    CHECK(logged_containing("exec: patch on gated.library Triple ended with Illegal at"));
    CHECK_EQ(g.triple(5), 15u);
    // The record stays, so the patch's code stays loaded.
    CHECK(g_exec.function_set_within(kPatch, kPatch + 2));
}

// A patch that replaces an allocator replaces its free function too: with
// one of the two taken off, the other must not stay.
void a_faulting_allocator_patch_takes_its_partner_off() {
    const std::pair<u32, u32> pairs[] = {{exec_lvo::AllocMem, exec_lvo::FreeMem},
                                         {exec_lvo::AllocVec, exec_lvo::FreeVec},
                                         {exec_lvo::AllocEntry, exec_lvo::FreeEntry},
                                         {exec_lvo::AllocSignal, exec_lvo::FreeSignal}};
    for (const auto& [alloc, release] : pairs) {
        for (const bool alloc_fails : {true, false}) {
            Gated g;
            const u32 alloc_vec = g.r.base() - alloc;
            const u32 free_vec = g.r.base() - release;
            const u32 alloc_word = g.r.get32(alloc_vec);
            const u32 free_word = g.r.get32(free_vec);
            g.r.code(kPatch, {0x4AFC});         // ILLEGAL
            g.r.code(kPatch + 16, {0x4E75});    // RTS
            const u32 offsets[] = {alloc, release};
            for (const u32 offset : offsets) {
                const bool fails = (offset == alloc) == alloc_fails;
                g.r.cpu().a[1] = g.r.base();
                g.r.cpu().a[0] = 0 - offset;
                g.r.cpu().d[0] = fails ? kPatch : kPatch + 16;
                CHECK_EQ(g.r.exec(exec_lvo::SetFunction), ExitReason::Halt);
            }
            g.r.cpu().exit = ExitReason::None;
            const u32 offset = alloc_fails ? alloc : release;
            if (offset == exec_lvo::AllocMem) {
                g_exec.alloc_mem(64, 0);
            } else if (offset == exec_lvo::FreeMem) {
                g_exec.free_mem(0x4000, 64);
            } else if (offset == exec_lvo::AllocVec) {
                g_exec.alloc_vec(64, 0);
            } else if (offset == exec_lvo::FreeVec) {
                g_exec.free_vec(0x4000);
            } else if (offset == exec_lvo::AllocEntry) {
                g_exec.alloc_entry(0x4000);
            } else if (offset == exec_lvo::FreeEntry) {
                g_exec.free_entry(0x4000);
            } else if (offset == exec_lvo::AllocSignal) {
                g_exec.alloc_signal(0xFFFFFFFF);
            } else {
                g_exec.free_signal(20);
            }
            CHECK_EQ(g.r.get32(alloc_vec), alloc_word);
            CHECK_EQ(g.r.get32(free_vec), free_word);
        }
    }
}

// Functions that share one kind of block go off together, however many.
void a_faulting_patch_takes_its_whole_group_off() {
    struct Group {
        u32 faulting;
        std::vector<u32> others;
        void (*call)();
    };
    const Group groups[] = {
        {exec_lvo::AllocPooled, {exec_lvo::CreatePool, exec_lvo::DeletePool, exec_lvo::FreePooled},
         [] { g_exec.alloc_pooled(0x4000, 8); }},
        {exec_lvo::FreePooled, {exec_lvo::CreatePool, exec_lvo::DeletePool, exec_lvo::AllocPooled},
         [] { g_exec.free_pooled(0x4000, 0x4010, 8); }},
        {exec_lvo::DeletePool, {exec_lvo::CreatePool, exec_lvo::AllocPooled, exec_lvo::FreePooled},
         [] { g_exec.delete_pool(0x4000); }},
        {exec_lvo::AllocAbs, {exec_lvo::AllocMem, exec_lvo::FreeMem},
         [] { g_exec.alloc_abs(8, 0x4000); }},
        {exec_lvo::FreeMem, {exec_lvo::AllocMem, exec_lvo::AllocAbs},
         [] { g_exec.free_mem(0x4000, 64); }}};
    for (const Group& group : groups) {
        Gated g;
        g.r.code(kPatch, {0x4AFC});         // ILLEGAL
        g.r.code(kPatch + 16, {0x4E75});    // RTS
        std::vector<std::pair<u32, u32>> words;
        std::vector<u32> offsets = group.others;
        offsets.push_back(group.faulting);
        for (const u32 offset : offsets) {
            words.emplace_back(g.r.base() - offset, g.r.get32(g.r.base() - offset));
            g.r.cpu().a[1] = g.r.base();
            g.r.cpu().a[0] = 0 - offset;
            g.r.cpu().d[0] = offset == group.faulting ? kPatch : kPatch + 16;
            CHECK_EQ(g.r.exec(exec_lvo::SetFunction), ExitReason::Halt);
        }
        g.r.cpu().exit = ExitReason::None;
        group.call();
        for (const auto& [vector, word] : words) {
            CHECK_EQ(g.r.get32(vector), word);
        }
    }
}

void the_state_of_an_ended_run_survives_a_patch_run() {
    Gated g;
    double_triple(g);
    g.r.cpu().exit = ExitReason::BusError;
    g.r.cpu().pc = 0x1234;
    g.r.cpu().trap_number = 2;
    g.r.cpu().fault_addr = 0x99;
    CHECK_EQ(g.triple(5), 10u);
    CHECK_EQ(g.r.cpu().exit, ExitReason::BusError);
    CHECK_EQ(g.r.cpu().pc, 0x1234u);
    CHECK_EQ(g.r.cpu().trap_number, 2u);
    CHECK_EQ(g.r.cpu().fault_addr, 0x99u);
}

void a_looping_patch_ends_with_its_own_budget() {
    Gated g;
    g.r.code(kPatch, {0x60FE});  // BRA.s itself
    g.set(30, kPatch);
    g.r.cpu().exit = ExitReason::None;
    g_lines.clear();
    CHECK_EQ(g.triple(5), 0xDEADu);
    CHECK(logged_containing("ended with Budget"));
    CHECK(!g_exec.patched(g.slots[kTripleSlot]));
}

// Calls the gate from inside a run.
void call_the_gate(void*, Machine& m) {
    g_inside = g_gated->triple(5);
    if (m.cpu.exit == ExitReason::None) {
        m.cpu.d[0] = g_inside;
    }
}

u32 gate_caller(Gated& g) {
    g_gated = &g;
    const NativeVector fns[5] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                 {nullptr, nullptr}, {call_the_gate, "Caller"}};
    return g_exec.make_native_library("caller.library", kHombreLibVersion, fns, 5);
}

void a_looping_patch_leaves_the_outer_run_its_budget() {
    Gated g;
    const u32 caller = gate_caller(g);
    g.r.code(kPatch, {0x60FE});
    g.set(30, kPatch);
    CHECK_EQ(g.r.call(caller, 30), ExitReason::Halt);
    CHECK_EQ(g.r.cpu().d[0], 0xDEADu);
    CHECK(!g_exec.patched(g.slots[kTripleSlot]));
}

void request_a_stop(void*, Machine& m) { m.jit->request_stop(); }

// A patch on Triple that calls a native asking for the run to stop.
void stopping_patch(Gated& g) {
    const NativeVector fns[5] = {{nullptr, nullptr}, {nullptr, nullptr}, {nullptr, nullptr},
                                 {nullptr, nullptr}, {request_a_stop, "Stop"}};
    const u32 stop = g_exec.make_native_library("stop.library", kHombreLibVersion, fns, 5);
    const u32 vec = stop - 30;
    // JSR vec.l ; NOP ; RTS
    g.r.code(kPatch, {0x4EB9, static_cast<u16>(vec >> 16), static_cast<u16>(vec), 0x4E71,
                      0x4E75});
    g.set(30, kPatch);
}

void a_stop_ends_the_callers_run_and_keeps_the_patch() {
    Gated g;
    const u32 caller = gate_caller(g);
    stopping_patch(g);
    CHECK_EQ(g.r.call(caller, 30), ExitReason::Stopped);
    CHECK_EQ(g_inside, 0xDEADu);
    CHECK(g_exec.patched(g.slots[kTripleSlot]));
}

void a_stop_of_a_patch_run_from_cpp_takes_the_patch_off() {
    Gated g;
    stopping_patch(g);
    g.r.cpu().exit = ExitReason::None;
    CHECK_EQ(g.triple(5), 0xDEADu);
    CHECK_EQ(g.r.cpu().exit, ExitReason::None);
    CHECK(!g_exec.patched(g.slots[kTripleSlot]));
}

void recursion_through_a_gate_stops_at_the_depth_limit() {
    Gated g;
    const u32 caller = gate_caller(g);
    const u32 vec = caller - 30;
    // The patch calls back into the gate: JSR vec.l ; RTS
    g.r.code(kPatch, {0x4EB9, static_cast<u16>(vec >> 16), static_cast<u16>(vec), 0x4E75});
    g.set(30, kPatch);
    g.r.cpu().exit = ExitReason::None;
    const u32 before = g_exec.patch_bypasses(Bypass::TooDeep);
    CHECK_EQ(g.triple(5), 15u);
    CHECK(g_exec.patch_bypasses(Bypass::TooDeep) > before);
    CHECK(g_exec.patched(g.slots[kTripleSlot]));
}

u32 g_switches = 0;
u32 g_polls = 0;
bool slice_always_over(void*) { return true; }
void count_switch(void*, u32, u32) { ++g_switches; }
void count_poll(void*) { ++g_polls; }

void a_patch_run_from_cpp_holds_task_switches() {
    Gated g;
    make_task(g, 0, 0);
    TaskHost host{};
    host.create = create_context;
    host.switch_to = count_switch;
    host.slice_over = slice_always_over;
    host.poll = count_poll;
    g_exec.set_task_host(host);
    constexpr u32 kOther = 0xA000;
    for (u32 i = 0; i < TC_SIZE; ++i) {
        g.r.put8(kOther + i, 0);
    }
    g.r.put32(kOther + TC_SPREG, 0xB000);
    CHECK_EQ(g_exec.spawn(kOther, 0x2000, 0, false), kOther);
    // MOVEQ #9,D2 ; DBRA D2,. ; MOVEQ #1,D0 ; RTS
    g.r.code(kPatch, {0x7409, 0x51CA, 0xFFFE, 0x7001, 0x4E75});
    g.set(30, kPatch);
    g_switches = 0;
    g_polls = 0;
    g.r.cpu().exit = ExitReason::None;
    CHECK_EQ(g.triple(5), 1u);
    CHECK_EQ(g_switches, 0u);
    CHECK(g_polls > 0);
}

void an_internal_call_claims_nothing() {
    Rig r;
    constexpr u32 kTask = 0x9000;
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(kTask + i, 0);
    }
    r.put8(kTask + LN_TYPE, NT_TASK);
    g_exec.set_this_task(kTask);
    r.put32(0x17F8, 0x808);  // a program whose code holds Rig::call's JSR
    r.put32(0x17FC, 0);
    const u32 program = g_exec.begin_program(kTask, 0x17FC >> 2, true);
    CHECK(program != 0);
    const auto alloc = [&r] {
        r.cpu().d[0] = 64;
        r.cpu().d[1] = 0;
        CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
        return r.cpu().d[0];
    };
    {
        const InternalCall inside(g_exec);
        CHECK(!g_exec.program_holds(program, alloc()));
        const GuestRun run(g_exec);
        CHECK(g_exec.program_holds(program, alloc()));
    }
    CHECK(g_exec.program_holds(program, alloc()));
}

}  // namespace

int main() {
    slots_name_their_vectors();
    an_unpatched_gate_runs_the_body();
    a_patched_gate_runs_68000_code();
    arguments_go_to_their_registers_and_d1_comes_back();
    a_jump_to_a_native_stub_starts_no_nested_run();
    a_native_that_ends_the_run_is_reported_at_its_pc();
    no_stack_refuses_68000_code();
    no_stack_still_runs_a_native_stub();
    a_short_task_stack_is_refused_and_left_alone();
    a_short_host_stack_refuses_both_kinds();
    an_ended_run_runs_the_body();
    the_idle_poll_runs_the_body();
    expiring_timers_runs_the_body();
    a_task_switch_runs_the_body();
    forbid_and_disable_run_the_patch();
    a_disk_function_that_cannot_run_fails_softly();
    a_call_from_cpp_gets_the_result_after_an_ended_run();
    a_faulting_patch_is_taken_off_and_the_caller_goes_on();
    a_faulting_allocator_patch_takes_its_partner_off();
    a_faulting_patch_takes_its_whole_group_off();
    the_state_of_an_ended_run_survives_a_patch_run();
    a_looping_patch_ends_with_its_own_budget();
    a_looping_patch_leaves_the_outer_run_its_budget();
    a_stop_ends_the_callers_run_and_keeps_the_patch();
    a_stop_of_a_patch_run_from_cpp_takes_the_patch_off();
    recursion_through_a_gate_stops_at_the_depth_limit();
    a_patch_run_from_cpp_holds_task_switches();
    an_internal_call_claims_nothing();
    return check::finish("test_patch_gate");
}
