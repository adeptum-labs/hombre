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

// Charging translated blocks their cycles against the processor's clock.

#include "jit020_rig.hpp"

using namespace hombre;
using namespace hombre::m68k;

namespace {

constexpr u32 kPal68000 = 7093790;
constexpr u32 kNtsc68000 = 7159090;

// The clock the translator reads through the idle hooks, which stands still
// unless a test moves it.
struct FakeClock {
    u64 now = 1000000;
    u32 reads = 0;

    static bool halt(void*, const u32*, u32, u64, const void*) { return false; }
    static void wake(void*, u32) {}

    static u64 now_us(void* ctx) {
        FakeClock& clock = *static_cast<FakeClock*>(ctx);
        ++clock.reads;
        return clock.now;
    }

    Jit::IdleHooks hooks() { return {&halt, &wake, &now_us, this}; }
};

// The policy hook, which counts how often the translator asks it.
struct PaceFlag {
    bool paced = true;
    u32 calls = 0;

    static bool hook(void* ctx) {
        PaceFlag& flag = *static_cast<PaceFlag*>(ctx);
        ++flag.calls;
        return flag.paced;
    }
};

void start_paced(FakeClock& clock, PaceFlag& pace, u32 hz = kPal68000) {
    g_jit020.set_idle_hooks(clock.hooks());
    g_jit020.set_cpu_clock(hz);
    g_jit020.set_pace_hook(&PaceFlag::hook, &pace);
}

// NOP; NOP; RTS: 4 + 4 + 16 cycles in one block.
void a_block_costs_the_sum_of_its_instructions() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    r.code(kCode, {0x4E71, 0x4E71, 0x4E75});
    r.put32(kStack, kHaltStub);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(g_jit020.pace_cycles(), 24u);
    CHECK_EQ(g_jit020.save_run_state().pace_cycles, 24u);
}

// DBF D0,* branches to itself: every entry of its block costs 10 cycles.
void a_dbf_loop_charges_ten_cycles_a_turn() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    constexpr u32 kTurns = 7;
    r.program(kCode, {0x51C8, 0xFFFE});
    r.cpu().d[0] = kTurns - 1;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(g_jit020.pace_cycles(), kTurns * 10u + 10u);  // and the JMP after
}

// MOVE.L (A0)+,(A1)+ costs 20 cycles; the A-line opcode after it costs
// nothing, and a block of an A-line opcode alone charges nothing either.
void a_move_block_charges_twenty_and_an_aline_costs_nothing() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        r.program(kCode, {0x22D8});
        r.cpu().a[0] = kData;
        r.cpu().a[1] = kData + 0x100;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(g_jit020.pace_cycles(), 30u);  // the move and the JMP after it
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        CHECK_EQ(r.go(kHaltStub), ExitReason::Halt);
        CHECK_EQ(g_jit020.pace_cycles(), 0u);
        CHECK_EQ(g_jit020.save_run_state().pace_hz, kPal68000);
    }
}

// 500 MULS.W D1,D0 of 70 cycles each overflow the block cost.
void a_block_cost_saturates() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    constexpr u32 kCount = 500;
    g_jit020.set_block_limit(kCount);
    for (u32 i = 0; i < kCount; ++i) {
        r.put16(kCode + 2 * i, 0xC1C1);
    }
    r.program(kCode + 2 * kCount, {});
    r.cpu().d[1] = 1;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(g_jit020.pace_cycles(), 0x7FFFu + 10u);
}

// NOP; NOP; JMP $400.w: 4 + 4 + 10 cycles in one block.
void the_run_state_carries_the_clock() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    r.program(kCode, {0x4E71, 0x4E71});
    CHECK_EQ(r.go(), ExitReason::Halt);
    const Jit::RunState saved = g_jit020.save_run_state();
    CHECK_EQ(saved.pace_epoch_us, 1000000u);
    CHECK_EQ(saved.pace_cycles, 18u);
    CHECK_EQ(saved.pace_hz, kPal68000);

    g_jit020.restore_run_state(Jit::RunState{});
    const Jit::RunState cleared = g_jit020.save_run_state();
    CHECK_EQ(cleared.pace_epoch_us, 0u);
    CHECK_EQ(cleared.pace_cycles, 0u);
    CHECK_EQ(cleared.pace_hz, 0u);

    g_jit020.restore_run_state(saved);
    const Jit::RunState back = g_jit020.save_run_state();
    CHECK_EQ(back.pace_epoch_us, 1000000u);
    CHECK_EQ(back.pace_cycles, 18u);
    CHECK_EQ(back.pace_hz, kPal68000);

    // The restored clock is what the next chain goes on with.
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(g_jit020.pace_cycles(), 36u);
    CHECK_EQ(g_jit020.save_run_state().pace_cycles, 36u);
}

void hook_false_charges_nothing_and_leaves_the_epoch_zero() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace);
        r.program(kCode, {0x4E71, 0x4E71});
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK(pace.calls >= 1u);
        CHECK_EQ(clock.reads, 0u);
        CHECK_EQ(g_jit020.pace_cycles(), 0u);
        const Jit::RunState state = g_jit020.save_run_state();
        CHECK_EQ(state.pace_epoch_us, 0u);
        CHECK_EQ(state.pace_cycles, 0u);
        CHECK_EQ(state.pace_hz, 0u);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        g_jit020.set_idle_hooks(clock.hooks());
        g_jit020.set_cpu_clock(kPal68000);
        g_jit020.set_pace_hook(nullptr, nullptr);
        r.program(kCode, {0x4E71, 0x4E71});
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(clock.reads, 0u);
        CHECK_EQ(g_jit020.pace_cycles(), 0u);
        CHECK_EQ(g_jit020.save_run_state().pace_epoch_us, 0u);
    }
}

// The hook is not consulted without the idle hooks' clock.
void a_hook_needs_the_idle_clock() {
    Rig020 r(CpuModel::M68000);
    PaceFlag pace;
    g_jit020.set_cpu_clock(kPal68000);
    g_jit020.set_pace_hook(&PaceFlag::hook, &pace);
    r.program(kCode, {0x4E71, 0x4E71});
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(pace.calls, 0u);
    CHECK_EQ(g_jit020.pace_cycles(), 0u);
    CHECK_EQ(g_jit020.save_run_state().pace_epoch_us, 0u);
}

// 80 cycles at the PAL clock are 11 us of lead, which is 78 cycles at the
// NTSC clock; the next block adds its own 30 cycles to that.
void a_clock_change_converts_the_lead() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    r.program(kCode, {0x51C8, 0xFFFE});
    r.cpu().d[0] = 6;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(g_jit020.pace_cycles(), 80u);  // seven turns and the JMP

    g_jit020.set_cpu_clock(kNtsc68000);
    const u32 move = kCode + 0x100;
    r.program(move, {0x22D8});
    r.cpu().a[0] = kData;
    r.cpu().a[1] = kData + 0x100;
    CHECK_EQ(r.go(move), ExitReason::Halt);
    const Jit::RunState state = g_jit020.save_run_state();
    CHECK_EQ(state.pace_epoch_us, 1000000u);
    CHECK_EQ(state.pace_cycles, 78u + 30u);
    CHECK_EQ(state.pace_hz, kNtsc68000);
    CHECK_EQ(g_jit020.pace_cycles(), 108u);
}

void a_budgeted_run_still_charges() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    r.code(kCode, {0x51C8, 0xFFFE});
    r.cpu().d[0] = 100;
    CHECK_EQ(r.go(kCode, 3), ExitReason::Budget);
    CHECK_EQ(g_jit020.pace_cycles(), 30u);
    CHECK_EQ(g_jit020.save_run_state().pace_cycles, 30u);
}

}  // namespace

int main() {
    a_block_costs_the_sum_of_its_instructions();
    a_dbf_loop_charges_ten_cycles_a_turn();
    a_move_block_charges_twenty_and_an_aline_costs_nothing();
    a_block_cost_saturates();
    the_run_state_carries_the_clock();
    hook_false_charges_nothing_and_leaves_the_epoch_zero();
    a_hook_needs_the_idle_clock();
    a_clock_change_converts_the_lead();
    a_budgeted_run_still_charges();
    return check::finish("test_m68k_jit_pace");
}
