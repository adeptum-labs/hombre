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

void a_native_that_ends_the_run_keeps_its_pc() {
    Gated g;
    g.make_stub(native_end);
    g.set(30, kStubAt);
    g.r.cpu().pc = 0x1234;
    g.r.cpu().exit = ExitReason::None;
    CHECK_EQ(g.triple(5), 0xDEADu);
    CHECK_EQ(g.r.cpu().pc, kStubAt + 2);
}

}  // namespace

int main() {
    slots_name_their_vectors();
    an_unpatched_gate_runs_the_body();
    a_patched_gate_runs_68000_code();
    arguments_go_to_their_registers_and_d1_comes_back();
    a_jump_to_a_native_stub_starts_no_nested_run();
    a_native_that_ends_the_run_keeps_its_pc();
    return check::finish("test_patch_gate");
}
