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

// Charging translated blocks their cycles against the processor's clock,
// and halting a paced processor until the clock catches up.

#include "idle_pace.hpp"
#include "jit020_rig.hpp"

#include <functional>

using namespace hombre;
using namespace hombre::m68k;

namespace {

constexpr u32 kPal68000 = 7093790;
constexpr u32 kPal68020 = 14187580;
constexpr u32 kNtsc68000 = 7159090;
constexpr u32 kLeaveEvent = 4;
// The rig's guest is 16 MiB, below kChipBytes: its last page is the highest
// memory it has, in the range that is not on the chip bus.
constexpr u32 kFast = kTestGuestBytes - 0x1000;
// A longer loop is looked at every 64 turns; the first look notes where it
// waits and the second, after this many turns, may halt it.
constexpr u32 kHaltCheckTurns = 128;

// The clock the translator reads through the idle hooks, which stands still
// unless a test moves it. A pace halt advances it to its until time.
struct FakeClock {
    u64 now = 1000000;
    u64 step = 0;
    u32 reads = 0;
    u32 pace_calls = 0;
    u32 halt_calls = 0;
    u64 last_until = 0;
    u64 halt_until = 0;
    u32 last_wanted = 0;
    std::function<bool()> on_halt;
    std::function<bool(const u32*, u32, u64)> on_pace;

    static bool halt(void* ctx, const u32*, u32, u64 until_us, const void*) {
        FakeClock& clock = *static_cast<FakeClock*>(ctx);
        ++clock.halt_calls;
        clock.halt_until = until_us;
        return clock.on_halt ? clock.on_halt() : false;
    }

    static bool pace(void* ctx, const u32* events, u32 wanted, u64 until_us) {
        FakeClock& clock = *static_cast<FakeClock*>(ctx);
        ++clock.pace_calls;
        clock.last_until = until_us;
        clock.last_wanted = wanted;
        if (clock.on_pace) {
            return clock.on_pace(events, wanted, until_us);
        }
        clock.now = until_us;
        return true;
    }

    static void wake(void*, u32) {}

    static u64 now_us(void* ctx) {
        FakeClock& clock = *static_cast<FakeClock*>(ctx);
        ++clock.reads;
        clock.now += clock.step;
        return clock.now;
    }

    Jit::IdleHooks hooks() { return {&halt, &wake, &now_us, this, nullptr, &pace}; }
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

// Meters the chip bus with the share a frame published, until the scope ends.
struct BusMeter {
    explicit BusMeter(u32 free) {
        g_jit020.set_bus_model(true);
        g_jit020.set_bus_free(free);
    }

    ~BusMeter() {
        g_jit020.set_bus_model(false);
        g_jit020.set_bus_free(kBusFreeOne);
    }
};

// Microseconds for turns, each taking cycles at the bus share free (1/1024),
// on the PAL 68000 clock.
u64 turn_us(u64 turns, u64 cycles, u64 free) {
    return turns * cycles * kBusFreeOne * 1000000 / (free * kPal68000);
}

// MULS.W D1,D0 costs 70 cycles and NOP 4; then JMP $400.w costs 10.
u32 put_work_block(Rig020& r, u32 muls, u32 nops) {
    u32 at = kCode;
    for (u32 i = 0; i < muls; ++i) {
        r.put16(at, 0xC1C1);
        at += 2;
    }
    for (u32 i = 0; i < nops; ++i) {
        r.put16(at, 0x4E71);
        at += 2;
    }
    r.code(at, {0x4EF8, 0x0400});
    return muls * 70 + nops * 4 + 10;
}

// MOVE.L (A0),D0 reads the hardware for 12 cycles; the rest of the block
// is charged before the read runs.
u32 put_hardware_read_block(Rig020& r, u32 muls, u32 nops) {
    r.put16(kCode, 0x2010);
    u32 at = kCode + 2;
    for (u32 i = 0; i < muls; ++i) {
        r.put16(at, 0xC1C1);
        at += 2;
    }
    for (u32 i = 0; i < nops; ++i) {
        r.put16(at, 0x4E71);
        at += 2;
    }
    r.code(at, {0x4EF8, 0x0400});
    r.cpu().a[0] = 0xA00000;
    return 12 + muls * 70 + nops * 4 + 10;
}

void put_stop_block(Rig020& r, u32 muls) {
    u32 at = kCode;
    for (u32 i = 0; i < muls; ++i) {
        r.put16(at, 0xC1C1);
        at += 2;
    }
    r.code(at, {0x4E72, 0x2000});
}

void count_hook(void* ctx) {
    ++*static_cast<u32*>(ctx);
}

// DBF D0,* at at: a turn costs 10 cycles on the 68000, then JMP $400.w ends.
void put_dbf_loop(Rig020& r, u32 at, u32 turns) {
    r.program(at, {0x51C8, 0xFFFE});
    r.cpu().d[0] = turns - 1;
}

// MOVE.L D0,(A0)+ ; DBF D1,* at at: each turn stores to memory, so no idle
// check takes the loop for a wait. Then JMP $400.w ends.
void put_store_loop(Rig020& r, u32 at, u32 turns) {
    r.code(at, {0x20C0, 0x51C9, 0xFFFC, 0x4EF8, 0x0400});
    r.cpu().a[0] = kData;
    r.cpu().d[1] = turns - 1;
}

// MOVE.L D0,(A0)+ ; BRA.S back at at: one block that stores each time round,
// which no idle check takes for a wait.
void put_store_spin(Rig020& r, u32 at) {
    r.code(at, {0x20C0, 0x60FC});
    r.cpu().a[0] = kData;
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

void a_chain_over_500_us_ahead_halts_once_to_its_due() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    const u64 epoch = clock.now;
    const u64 cycles = put_work_block(r, 50, 12);
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(clock.pace_calls, 1u);
    CHECK_EQ(clock.last_until, epoch + pace_us(cycles, kPal68000));
    CHECK_EQ(g_jit020.pace_halts(), 1u);
    CHECK_EQ(g_jit020.pace_cycles(), cycles);
}

void a_chain_at_or_below_500_us_ahead_does_not_halt() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        const u64 cycles = put_work_block(r, 50, 10);
        CHECK_EQ(pace_us(cycles, kPal68000), 500u);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.pace_calls, 0u);
        CHECK_EQ(g_jit020.pace_halts(), 0u);
        CHECK_EQ(g_jit020.pace_cycles(), cycles);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        put_work_block(r, 30, 0);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.pace_calls, 0u);
        CHECK_EQ(g_jit020.pace_halts(), 0u);
    }
}

void a_budgeted_run_never_halts() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    const u64 cycles = put_work_block(r, 50, 12);
    CHECK_EQ(r.go(kCode, 1), ExitReason::Budget);
    CHECK_EQ(clock.pace_calls, 0u);
    CHECK_EQ(g_jit020.pace_halts(), 0u);
    CHECK_EQ(g_jit020.pace_cycles(), cycles);
}

void pace_live_needs_the_pace_hook_and_may_halt() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        Jit::IdleHooks hooks = clock.hooks();
        hooks.pace = nullptr;
        g_jit020.set_idle_hooks(hooks);
        g_jit020.set_cpu_clock(kPal68000);
        g_jit020.set_pace_hook(&PaceFlag::hook, &pace);
        const u64 cycles = put_work_block(r, 50, 12);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK(pace.calls >= 1u);
        CHECK_EQ(clock.pace_calls, 0u);
        CHECK_EQ(g_jit020.pace_halts(), 0u);
        CHECK_EQ(g_jit020.pace_cycles(), cycles);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        Jit::IdleHooks hooks = clock.hooks();
        hooks.may_halt = [](void*) { return false; };
        g_jit020.set_idle_hooks(hooks);
        g_jit020.set_cpu_clock(kPal68000);
        g_jit020.set_pace_hook(&PaceFlag::hook, &pace);
        const u64 cycles = put_work_block(r, 50, 12);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK(pace.calls >= 1u);
        CHECK_EQ(clock.pace_calls, 0u);
        CHECK_EQ(g_jit020.pace_halts(), 0u);
        CHECK_EQ(g_jit020.pace_cycles(), cycles);
    }
}

void an_event_ends_a_chain_halt() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        clock.on_pace = [](const u32* events, u32, u64) {
            __atomic_fetch_or(const_cast<u32*>(events), kLeaveEvent, __ATOMIC_SEQ_CST);
            return false;
        };
        u32 preempts = 0;
        g_jit020.set_preempt_hook(&count_hook, &preempts);
        put_work_block(r, 50, 12);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.pace_calls, 1u);
        CHECK_EQ(g_jit020.pace_halts(), 0u);
        CHECK_EQ(preempts, 2u);
        g_jit020.set_preempt_hook(nullptr, nullptr);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        clock.on_pace = [](const u32*, u32, u64) {
            g_jit020.raise_interrupt(0);
            return false;
        };
        u32 preempts = 0;
        u32 interrupts = 0;
        g_jit020.set_preempt_hook(&count_hook, &preempts);
        g_jit020.set_interrupt_hook(&count_hook, &interrupts);
        put_work_block(r, 50, 12);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.pace_calls, 1u);
        CHECK_EQ(g_jit020.pace_halts(), 0u);
        CHECK_EQ(preempts, 2u);
        CHECK_EQ(interrupts, 1u);
        g_jit020.set_preempt_hook(nullptr, nullptr);
        g_jit020.set_interrupt_hook(nullptr, nullptr);
    }
}

void a_refusal_is_not_retried_and_the_guest_runs_on() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    clock.on_pace = [](const u32*, u32, u64) { return false; };
    u32 preempts = 0;
    g_jit020.set_preempt_hook(&count_hook, &preempts);
    const u64 cycles = put_work_block(r, 50, 12);
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(clock.pace_calls, 1u);
    CHECK_EQ(g_jit020.pace_halts(), 0u);
    CHECK_EQ(preempts, 2u);
    CHECK_EQ(g_jit020.pace_cycles(), cycles);
    g_jit020.set_preempt_hook(nullptr, nullptr);
}

void pace_halts_counts_each_halt() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    constexpr u32 kTurns = 1000;
    r.program(kCode, {0x51C8, 0xFFFE});
    r.cpu().d[0] = kTurns - 1;
    const u64 epoch = clock.now;
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(clock.pace_calls, 2u);
    CHECK_EQ(clock.last_until, epoch + pace_us(8200, kPal68000));
    CHECK_EQ(g_jit020.pace_halts(), 2u);
    CHECK_EQ(g_jit020.pace_cycles(), kTurns * 10u + 10u);
}

struct PacedHardware {
    u32 reads = 0;
    bool exact = true;
    const FakeClock* clock = nullptr;
    u64 written_us = 0;

    static u32 read(void* ctx, u32, u32) {
        ++static_cast<PacedHardware*>(ctx)->reads;
        g_jit020.pace_point(static_cast<PacedHardware*>(ctx)->exact);
        return 0;
    }

    static void write(void* ctx, u32, u32, u32) {
        PacedHardware& hw = *static_cast<PacedHardware*>(ctx);
        g_jit020.pace_point();
        hw.written_us = hw.clock != nullptr ? hw.clock->now : 0;
    }

    HardwareHooks hooks() { return {&read, &write, this, 0xA00000, 0xA01000}; }
};

void pace_point_waits_for_a_hardware_access_that_is_ahead_of_the_clock() {
    {
        // 300 microseconds ahead: it halts until a spin short of the end.
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        PacedHardware hw;
        CHECK(g_jit020.set_hardware(hw.hooks()));
        const u64 cycles = put_hardware_read_block(r, 30, 0);
        CHECK(pace_us(cycles, kPal68000) > kPaceSpinUs);
        const u64 epoch = clock.now;
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(hw.reads, 1u);
        CHECK_EQ(clock.pace_calls, 1u);
        CHECK_EQ(clock.last_until, epoch + pace_us(cycles, kPal68000) - kPaceSpinUs);
        CHECK((clock.last_wanted & kLeaveEvent) != 0);
        CHECK_EQ(g_jit020.pace_halts(), 1u);
    }
    {
        // 60 microseconds ahead: it spins to the end and does not halt.
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        clock.step = 1;
        PacedHardware hw;
        CHECK(g_jit020.set_hardware(hw.hooks()));
        const u64 cycles = put_hardware_read_block(r, 6, 0);
        CHECK(pace_us(cycles, kPal68000) > kPaceAccessUs);
        CHECK(pace_us(cycles, kPal68000) <= kPaceSpinUs);
        const u64 epoch = clock.now;
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(hw.reads, 1u);
        CHECK_EQ(clock.pace_calls, 0u);
        CHECK_EQ(g_jit020.pace_halts(), 1u);
        CHECK(clock.now >= epoch + pace_us(cycles, kPal68000));
    }
    {
        // Within kPaceAccessUs of the clock it neither halts nor spins.
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        PacedHardware hw;
        CHECK(g_jit020.set_hardware(hw.hooks()));
        const u64 cycles = put_hardware_read_block(r, 0, 5);
        CHECK(pace_us(cycles, kPal68000) <= kPaceAccessUs);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(hw.reads, 1u);
        CHECK_EQ(clock.pace_calls, 0u);
        CHECK_EQ(g_jit020.pace_halts(), 0u);
    }
}

void pace_point_never_spins_for_a_read_that_need_not_be_exact() {
    {
        // 60 microseconds ahead: it halts to the end instead of spinning.
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        PacedHardware hw;
        hw.exact = false;
        CHECK(g_jit020.set_hardware(hw.hooks()));
        const u64 cycles = put_hardware_read_block(r, 6, 0);
        const u64 epoch = clock.now;
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.pace_calls, 1u);
        CHECK_EQ(clock.last_until, epoch + pace_us(cycles, kPal68000));
        CHECK_EQ(g_jit020.pace_halts(), 1u);
    }
    {
        // Ahead by less than a halt can be: it goes on, neither halting
        // nor spinning on the clock.
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        clock.step = 1;
        PacedHardware hw;
        hw.exact = false;
        CHECK(g_jit020.set_hardware(hw.hooks()));
        const u64 cycles = put_hardware_read_block(r, 1, 5);
        CHECK(pace_us(cycles, kPal68000) > kPaceAccessUs);
        CHECK(pace_us(cycles, kPal68000) <= kPaceShortestHaltUs);
        const u64 epoch = clock.now;
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.pace_calls, 0u);
        CHECK(clock.now < epoch + pace_us(cycles, kPal68000));
        CHECK_EQ(g_jit020.pace_halts(), 0u);
    }
}

void a_read_that_need_not_be_exact_waits_where_no_halt_can_end_it() {
    // The processor that shows the display halts only to its tick, so a
    // shorter halt is refused: running on would let the lead grow to a tick.
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    clock.step = 1;
    clock.on_pace = [](const u32*, u32, u64) { return false; };
    PacedHardware hw;
    hw.exact = false;
    CHECK(g_jit020.set_hardware(hw.hooks()));
    const u64 cycles = put_hardware_read_block(r, 6, 0);
    const u64 epoch = clock.now;
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(clock.pace_calls, 1u);
    CHECK(clock.now >= epoch + pace_us(cycles, kPal68000));
}

void a_read_that_need_not_be_exact_leaves_when_the_chain_is_asked_to() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    clock.step = 1;
    clock.on_pace = [](const u32*, u32, u64) {
        g_jit020.pacing_changed();
        return false;
    };
    PacedHardware hw;
    hw.exact = false;
    CHECK(g_jit020.set_hardware(hw.hooks()));
    const u64 cycles = put_hardware_read_block(r, 6, 0);
    const u64 epoch = clock.now;
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(clock.pace_calls, 1u);
    CHECK(clock.now < epoch + pace_us(cycles, kPal68000));
}

// MOVE.L (A0),D0, six MULS.W and DBF D1 back: a poll or a delay of reads.
// Gives the cycles of all the turns and of the JMP after them.
u64 put_hardware_read_loop(Rig020& r, u32 turns) {
    r.code(kCode, {0x2010, 0xC1C1, 0xC1C1, 0xC1C1, 0xC1C1, 0xC1C1, 0xC1C1, 0x51C9, 0xFFF0,
                   0x4EF8, 0x0400});
    r.cpu().a[0] = 0xA00000;
    r.cpu().d[1] = turns - 1;
    return u64{turns} * (12 + 6 * 70 + 10) + 4 + 10;
}

void a_delay_made_of_reads_takes_its_time() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    PacedHardware hw;
    hw.exact = false;
    CHECK(g_jit020.set_hardware(hw.hooks()));
    constexpr u32 kReads = 200;
    const u64 cycles = put_hardware_read_loop(r, kReads);
    const u64 epoch = clock.now;
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(hw.reads, kReads);
    CHECK(clock.now + kPaceShortestHaltUs >= epoch + pace_us(cycles, kPal68000));
    CHECK(clock.now <= epoch + pace_us(cycles, kPal68000));
}

void a_late_wake_is_made_up_by_running_on() {
    // Every halt ends 300 microseconds late: the reads after it go on until
    // the clock's time is used, so the loop is late by one wake, not by all.
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    constexpr u64 kLateUs = 300;
    clock.on_pace = [&clock](const u32*, u32, u64 until) {
        clock.now = until + kLateUs;
        return true;
    };
    PacedHardware hw;
    hw.exact = false;
    CHECK(g_jit020.set_hardware(hw.hooks()));
    constexpr u32 kReads = 200;
    const u64 cycles = put_hardware_read_loop(r, kReads);
    const u64 epoch = clock.now;
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(hw.reads, kReads);
    CHECK(clock.pace_calls > 1u);
    CHECK(clock.pace_calls < kReads / 4);
    CHECK(clock.now <= epoch + pace_us(cycles, kPal68000) + kLateUs);
}

void a_write_after_a_read_that_ran_on_keeps_its_time() {
    // MOVE.L (A0),D0 and MOVE.L D0,(A0): the read goes on ahead, the write
    // waits until the block's cycles are due.
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    clock.step = 1;
    PacedHardware hw;
    hw.exact = false;
    hw.clock = &clock;
    CHECK(g_jit020.set_hardware(hw.hooks()));
    r.code(kCode, {0x2010, 0x2080, 0xC1C1, 0x4EF8, 0x0400});
    r.cpu().a[0] = 0xA00000;
    const u64 cycles = 12 + 12 + 70 + 10;
    CHECK(pace_us(cycles, kPal68000) > kPaceAccessUs);
    CHECK(pace_us(cycles, kPal68000) <= kPaceShortestHaltUs);
    const u64 epoch = clock.now;
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(hw.reads, 1u);
    CHECK_EQ(clock.pace_calls, 0u);
    CHECK(hw.written_us >= epoch + pace_us(cycles, kPal68000));
}

void pace_point_waits_for_the_chip_bus_time_at_maximum_speed() {
    for (const bool exact : {true, false}) {
        // A hardware read in a block whose chip stores are already charged: the
        // chain is ahead of the clock by its chip bus time and waits there.
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace);
        BusMeter bus(kBusFreeOne);
        PacedHardware hw;
        hw.exact = exact;
        CHECK(g_jit020.set_hardware(hw.hooks()));
        r.put16(kCode, 0x2010);
        u32 at = kCode + 2;
        for (u32 i = 0; i < 100; ++i) {
            r.put16(at, 0x2281);
            at += 2;
        }
        r.code(at, {0x4EF8, 0x0400});
        r.cpu().a[0] = 0xA00000;
        r.cpu().a[1] = kData;
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(hw.reads, 1u);
        CHECK_EQ(g_jit020.pace_halts(), 1u);
    }
}

void pace_point_needs_a_live_chain() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        PacedHardware hw;
        CHECK(g_jit020.set_hardware(hw.hooks()));
        put_hardware_read_block(r, 6, 5);
        CHECK_EQ(r.go(kCode, 1), ExitReason::Budget);
        CHECK_EQ(hw.reads, 1u);
        CHECK_EQ(clock.pace_calls, 0u);
        CHECK_EQ(g_jit020.pace_halts(), 0u);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        Jit::IdleHooks hooks = clock.hooks();
        hooks.pace = nullptr;
        g_jit020.set_idle_hooks(hooks);
        g_jit020.set_cpu_clock(kPal68000);
        g_jit020.set_pace_hook(&PaceFlag::hook, &pace);
        PacedHardware hw;
        CHECK(g_jit020.set_hardware(hw.hooks()));
        put_hardware_read_block(r, 6, 5);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(hw.reads, 1u);
        CHECK_EQ(clock.pace_calls, 0u);
        CHECK_EQ(g_jit020.pace_halts(), 0u);
    }
}

struct PacedWait {
    FakeClock* clock = nullptr;
    bool done = false;
    u64 delay_us = 100;

    static u32 read(void* ctx, u32, u32) {
        return static_cast<PacedWait*>(ctx)->done ? 1u : 0u;
    }

    static void write(void*, u32, u32, u32) {}

    static u64 steady_while(void* ctx, u32, u32, const IdleKeep&) {
        PacedWait& wait = *static_cast<PacedWait*>(ctx);
        return wait.clock->now + wait.delay_us;
    }

    HardwareHooks hooks() {
        HardwareHooks h{&read, &write, this, 0xA00000, 0xA01000};
        h.steady_while = &steady_while;
        return h;
    }
};

void an_idle_halt_settles_the_pace_clock() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        PacedWait wait;
        wait.clock = &clock;
        wait.delay_us = 100;
        CHECK(g_jit020.set_hardware(wait.hooks()));
        clock.on_halt = [&] {
            clock.now = clock.halt_until;
            wait.done = true;
            return true;
        };
        r.program(kCode, {0x0C39, 0x0000, 0x00A0, 0x0000, 0x67F6});
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 1u);
        const Jit::RunState state = g_jit020.save_run_state();
        CHECK_EQ(state.pace_epoch_us, 1000000u);
        CHECK_EQ(state.pace_cycles, 3880u);
        CHECK_EQ(g_jit020.pace_halts(), 0u);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        PacedWait wait;
        wait.clock = &clock;
        wait.delay_us = 10000;
        CHECK(g_jit020.set_hardware(wait.hooks()));
        clock.on_halt = [&] {
            clock.now = clock.halt_until;
            wait.done = true;
            return true;
        };
        r.program(kCode, {0x0C39, 0x0000, 0x00A0, 0x0000, 0x67F6});
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 1u);
        const Jit::RunState state = g_jit020.save_run_state();
        CHECK_EQ(state.pace_epoch_us, 1010000u);
        CHECK_EQ(state.pace_cycles, 40u);
        CHECK_EQ(g_jit020.pace_halts(), 0u);
    }
}

struct StopResume {
    Rig020* rig = nullptr;
    u32 calls = 0;

    static void enter(void* ctx) {
        StopResume& resume = *static_cast<StopResume*>(ctx);
        ++resume.calls;
        resume.rig->cpu().stopped = 0;
        resume.rig->cpu().pc = kHaltStub;
    }
};

void wait_stopped_settles_the_pace_clock() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        clock.on_halt = [&] {
            clock.now = 2000000;
            g_jit020.raise_interrupt(0);
            return true;
        };
        StopResume resume{&r, 0};
        g_jit020.set_interrupt_hook(&StopResume::enter, &resume);
        r.code(kCode, {0x4E71, 0x4E71, 0x4E72, 0x2000});
        r.cpu().sr = 0x2700;
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 1u);
        CHECK_EQ(resume.calls, 1u);
        const Jit::RunState state = g_jit020.save_run_state();
        CHECK_EQ(state.pace_epoch_us, 2000000u);
        CHECK_EQ(state.pace_cycles, 0u);
        CHECK_EQ(state.pace_hz, kPal68000);
        g_jit020.set_interrupt_hook(nullptr, nullptr);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        clock.on_halt = [&] {
            clock.now = 1000050;
            g_jit020.raise_interrupt(0);
            return true;
        };
        StopResume resume{&r, 0};
        g_jit020.set_interrupt_hook(&StopResume::enter, &resume);
        put_stop_block(r, 50);
        r.cpu().sr = 0x2700;
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 1u);
        CHECK_EQ(resume.calls, 1u);
        const Jit::RunState state = g_jit020.save_run_state();
        CHECK_EQ(state.pace_epoch_us, 1000000u);
        CHECK_EQ(state.pace_cycles, 3504u);
        g_jit020.set_interrupt_hook(nullptr, nullptr);
    }
}

// DBF D7,* counts its word down to 0xFFFF with no memory read: paced on a
// 68000 it halts for the turns left in one go and its word is left right
// after the halt. The turns it ran before the halt are charged ahead of the
// clock, so the halt ends where all the turns of the word have their time.
void a_paced_68000_halts_a_counted_delay_loop() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    r.program(kCode, {0x51CF, 0xFFFE});  // DBF D7,*
    r.cpu().d[7] = 0x1234FFFFu;
    const u64 start = clock.now;
    u64 halt_until = 0;
    clock.on_halt = [&] {
        halt_until = clock.halt_until;
        clock.now = clock.halt_until;
        return true;
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(clock.halt_calls, 1u);
    CHECK_EQ(halt_until, start + pace_us(0xFFFFu * 10u, kPal68000));
    CHECK_EQ(r.cpu().d[7], 0x1234FFFFu);
    CHECK_EQ(g_jit020.pace_halts(), 0u);
}

// CMPI.W #1,D1 ; DBNE D0,back: the flags the turn sets keep its condition
// false, so a paced 68000 halts for its turns as for a DBF loop.
void a_paced_68000_halts_a_dbcc_delay_whose_condition_counts() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    r.program(kCode, {0x0C41, 0x0001, 0x56C8, 0xFFFA});
    r.cpu().d[0] = 0x0200;
    r.cpu().d[1] = 1;
    const u64 start = clock.now;
    u64 halt_until = 0;
    clock.on_halt = [&] {
        halt_until = clock.halt_until;
        clock.now = clock.halt_until;
        return true;
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(clock.halt_calls, 1u);
    // The lead of the turns run before the halt and the turns left are each
    // cut to whole microseconds.
    const u64 whole = start + pace_us(0x0200u * 18u, kPal68000);
    CHECK(halt_until <= whole && halt_until + 2 >= whole);
    CHECK_EQ(r.cpu().d[0], 0xFFFFu);
    CHECK_EQ(r.cpu().d[1], 1u);
}

// The same loop on a chain that is not paced runs its turns and halts only
// when the counter has done.
void an_unpaced_chain_does_not_halt_a_counted_delay_loop() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    pace.paced = false;
    start_paced(clock, pace);
    r.program(kCode, {0x51CF, 0xFFFE});  // DBF D7,*
    r.cpu().d[7] = 0x12340200u;
    clock.on_halt = [&] { return true; };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(clock.halt_calls, 0u);
    CHECK_EQ(clock.pace_calls, 0u);
    CHECK_EQ(r.cpu().d[7], 0x1234FFFFu);
    CHECK(pace.calls >= 1u);
}

// DBF D7,* counts its word down to 0xFFFF with no memory read: paced on a
// 68020 it halts for the turns left, 6 cycles a turn and all plain (a 68020
// counts no instruction fetch on the chip bus), and its word is left right
// after the halt. The turns it ran before the halt are charged ahead of the
// clock, so the halt ends where all the turns of the word have their time.
void a_paced_68020_halts_a_counted_delay_loop() {
    Rig020 r(CpuModel::M68020);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace, kPal68020);
    r.program(kCode, {0x51CF, 0xFFFE});  // DBF D7,*
    r.cpu().d[7] = 0x1234FFFFu;
    const u64 start = clock.now;
    u64 halt_until = 0;
    clock.on_halt = [&] {
        halt_until = clock.halt_until;
        clock.now = clock.halt_until;
        return true;
    };
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(clock.halt_calls, 1u);
    // The lead of the turns run before the halt and the turns left are each
    // cut to whole microseconds.
    const u64 whole = start + pace_us(0xFFFFu * 6u, kPal68020);
    CHECK(halt_until <= whole && halt_until + 2 >= whole);
    CHECK_EQ(r.cpu().d[7], 0x1234FFFFu);
    CHECK_EQ(g_jit020.pace_halts(), 0u);
}

// SUBQ.L #1,D0 ; BNE.S back reads nothing too: it halts paced on either
// processor, for 999 turns of its own cycles (18 on the 68000, 8 on the
// 68020), and runs its turns unpaced.
void a_counted_subtracting_delay_halts_only_on_a_paced_processor() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        r.program(kCode, {0x5380, 0x66FC});  // SUBQ.L #1,D0 ; BNE.S back
        r.cpu().d[0] = 1000;
        const u64 start = clock.now;
        u64 halt_until = 0;
        clock.on_halt = [&] {
            halt_until = clock.halt_until;
            clock.now = clock.halt_until;
            return true;
        };
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 1u);
        const u64 whole = start + pace_us(999u * 18u, kPal68000);
        CHECK(halt_until <= whole && halt_until + 2 >= whole);
        CHECK_EQ(r.cpu().d[0], 0u);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace);
        r.program(kCode, {0x5380, 0x66FC});
        r.cpu().d[0] = 200;
        clock.on_halt = [&] { return true; };
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 0u);
        CHECK_EQ(r.cpu().d[0], 0u);
    }
    {
        Rig020 r(CpuModel::M68020);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace, kPal68020);
        r.program(kCode, {0x5380, 0x66FC});
        r.cpu().d[0] = 1000;
        const u64 start = clock.now;
        u64 halt_until = 0;
        clock.on_halt = [&] {
            halt_until = clock.halt_until;
            clock.now = clock.halt_until;
            return true;
        };
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 1u);
        // SUBQ.L #1,D0 is 2 cycles and a taken BNE.S 6.
        const u64 whole = start + pace_us(999u * 8u, kPal68020);
        CHECK(halt_until <= whole && halt_until + 2 >= whole);
        CHECK_EQ(r.cpu().d[0], 0u);
    }
    {
        Rig020 r(CpuModel::M68020);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace, kPal68020);
        r.program(kCode, {0x5380, 0x66FC});
        r.cpu().d[0] = 200;
        clock.on_halt = [&] { return true; };
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 0u);
        CHECK_EQ(r.cpu().d[0], 0u);
        CHECK(pace.calls >= 1u);
    }
}

// MOVE.W #$F000,D7 ; DBF D7,* in chip memory counts 0xF001 turns down to
// 0xFFFF: a paced 68000 halts for their time at the bus share, a paced 68020
// for their plain 6 cycles a turn (it makes no data access), and at maximum
// speed only for the 68000's chip bus time.
void a_counted_delay_in_chip_memory_halts_for_the_bus_share() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        BusMeter bus(kBusFreeOne);
        r.program(kCode, {0x3E3C, 0xF000, 0x51CF, 0xFFFE});
        const u64 start = clock.now;
        u64 halt_until = 0;
        clock.on_halt = [&] {
            halt_until = clock.halt_until;
            clock.now = clock.halt_until;
            return true;
        };
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 1u);
        const u64 whole = start + turn_us(0xF001, 10, kBusFreeOne);
        CHECK(halt_until <= whole && halt_until + 2 >= whole);
        CHECK_EQ(r.cpu().d[7] & 0xFFFFu, 0xFFFFu);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        BusMeter bus(436);
        r.program(kCode, {0x3E3C, 0xF000, 0x51CF, 0xFFFE});
        const u64 start = clock.now;
        u64 halt_until = 0;
        clock.on_halt = [&] {
            halt_until = clock.halt_until;
            clock.now = clock.halt_until;
            return true;
        };
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 1u);
        const u64 whole = start + turn_us(0xF001, 10, 436);
        CHECK(halt_until <= whole && halt_until + 2 >= whole);
        CHECK_EQ(r.cpu().d[7] & 0xFFFFu, 0xFFFFu);
    }
    {
        Rig020 r(CpuModel::M68020);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace, kPal68020);
        BusMeter bus(436);
        r.program(kCode, {0x3E3C, 0xF000, 0x51CF, 0xFFFE});
        const u64 start = clock.now;
        u64 halt_until = 0;
        clock.on_halt = [&] {
            halt_until = clock.halt_until;
            clock.now = clock.halt_until;
            return true;
        };
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 1u);
        // DBF D7,* is 6 plain cycles a turn on the 68020, so free does not
        // scale it, and MOVE.W #$F000,D7 is outside the loop.
        const u64 whole = start + pace_us(0xF001u * 6u, kPal68020);
        CHECK(halt_until <= whole && halt_until + 2 >= whole);
        CHECK_EQ(r.cpu().d[7] & 0xFFFFu, 0xFFFFu);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace);
        BusMeter bus(436);
        r.program(kCode, {0x3E3C, 0xF000, 0x51CF, 0xFFFE});
        const u64 start = clock.now;
        u64 halt_until = 0;
        clock.on_halt = [&] {
            halt_until = clock.halt_until;
            clock.now = clock.halt_until;
            return true;
        };
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 1u);
        const u64 whole =
            start + turn_us(0xF001, 2 * bus_cycles(CpuModel::M68000), 436);
        CHECK(halt_until <= whole && halt_until + 2 >= whole);
        CHECK_EQ(r.cpu().d[7] & 0xFFFFu, 0xFFFFu);
    }
}

// A counted delay at maximum speed halts only for the chip bus part, and a
// 68020 loop with no data access has none: in fast memory on either
// processor, or in chip memory on a 68020, the turns run on.
void a_counted_delay_without_a_chip_bus_lane_does_not_halt_at_maximum_speed() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace);
        BusMeter bus(436);
        r.program(kFast, {0x3E3C, 0xF000, 0x51CF, 0xFFFE});
        clock.on_halt = [&] { return true; };
        CHECK_EQ(r.go(kFast, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 0u);
        CHECK_EQ(r.cpu().d[7] & 0xFFFFu, 0xFFFFu);
        CHECK_EQ(g_jit020.pace_cycles(), 0u);
    }
    {
        Rig020 r(CpuModel::M68020);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace);
        BusMeter bus(436);
        r.program(kCode, {0x3E3C, 0xF000, 0x51CF, 0xFFFE});
        clock.on_halt = [&] { return true; };
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.halt_calls, 0u);
        CHECK_EQ(r.cpu().d[7] & 0xFFFFu, 0xFFFFu);
    }
}

// With the bus model off a paced 68000 charges its table cycles whatever the
// bus share: 10 cycles a turn of DBF D0,* in chip memory.
void bus_model_off_charges_the_table_cycles() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    g_jit020.set_bus_free(16);
    constexpr u32 kTurns = 1000;
    put_dbf_loop(r, kCode, kTurns);
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(g_jit020.pace_cycles(), kTurns * 10u + 10u);
    g_jit020.set_bus_free(kBusFreeOne);
}

// A paced 68000 in chip memory pays each of a turn's 2 chip accesses 4 cycles
// with the whole bus free, and 23.5 on average with 436 of 1024.
void a_paced_68000_in_chip_memory_waits_for_the_bus() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        BusMeter bus(kBusFreeOne);
        constexpr u32 kTurns = 1000;
        put_dbf_loop(r, kCode, kTurns);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(g_jit020.pace_cycles(), kTurns * 10u + 10u);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        BusMeter bus(436);
        constexpr u32 kTurns = 1000;
        put_dbf_loop(r, kCode, kTurns);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        const u64 cycles = g_jit020.pace_cycles();
        CHECK(cycles * 10 >= u64{kTurns} * 234 && cycles * 10 <= u64{kTurns} * 237);
    }
}

// At maximum speed the processor's clock is not charged, but the chip bus
// still is: 8 cycles a turn of DBF D0,* in chip memory with the whole bus
// free, and 18.8 on average with 436 of 1024.
void a_chip_memory_loop_at_maximum_speed_waits_for_the_bus() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace);
        BusMeter bus(kBusFreeOne);
        constexpr u32 kTurns = 1000;
        put_dbf_loop(r, kCode, kTurns);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(g_jit020.pace_cycles(), kTurns * 8u + 8u);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace);
        BusMeter bus(436);
        constexpr u32 kTurns = 1000;
        put_dbf_loop(r, kCode, kTurns);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        const u64 cycles = g_jit020.pace_cycles();
        CHECK(cycles * 10 >= u64{kTurns} * 186 && cycles * 10 <= u64{kTurns} * 190);
    }
}

// At maximum speed a chain in fast memory is charged nothing, and its clock
// is read only at its start.
void a_fast_memory_chain_at_maximum_speed_is_not_charged() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    pace.paced = false;
    start_paced(clock, pace);
    BusMeter bus(kBusFreeOne);
    constexpr u32 kBlocks = 1000;
    put_store_spin(r, kFast);
    CHECK_EQ(r.go(kFast, kBlocks), ExitReason::Budget);
    CHECK_EQ(clock.reads, 1u);
    CHECK_EQ(g_jit020.pace_cycles(), 0u);
}

// A paced 68000 in fast memory charges its table cycles only: 10 a turn of
// DBF D0,* at any bus share.
void a_paced_68000_in_fast_memory_does_not_wait_for_the_bus() {
    for (u32 free : {16u, 436u, kBusFreeOne}) {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        BusMeter bus(free);
        constexpr u32 kTurns = 1000;
        put_dbf_loop(r, kFast, kTurns);
        CHECK_EQ(r.go(kFast, ~0ull), ExitReason::Halt);
        CHECK_EQ(g_jit020.pace_cycles(), kTurns * 10u + 10u);
    }
}

// A 68020 in chip memory pays 6 cycles a turn of DBF D0,* when paced, its
// instruction fetches being cache hits, and nothing at maximum speed.
void a_68020_pays_chip_bus_time_only_when_paced() {
    {
        Rig020 r(CpuModel::M68020);
        FakeClock clock;
        PaceFlag pace;
        start_paced(clock, pace);
        BusMeter bus(436);
        constexpr u32 kTurns = 1000;
        put_dbf_loop(r, kCode, kTurns);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(g_jit020.pace_cycles(), kTurns * 6u + 6u);
    }
    {
        Rig020 r(CpuModel::M68020);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace);
        BusMeter bus(kBusFreeOne);
        constexpr u32 kTurns = 1000;
        put_dbf_loop(r, kCode, kTurns);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK_EQ(g_jit020.pace_cycles(), 0u);
    }
}

// MOVE.L D0,(A0)+ ; DBF D1,* is 20 cycles a turn at maximum speed. Its lead
// is looked at every 52 turns, 260 chip accesses: 156 turns (441 us) never
// halt, 208 turns halt at the look whose 4160 cycles are 586 us.
void a_chip_bound_chain_halts_at_maximum_speed_past_the_lead_limit() {
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace);
        BusMeter bus(kBusFreeOne);
        put_store_loop(r, kCode, 156);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK(pace_us(3128u, kPal68000) <= kPaceAheadUs);
        CHECK_EQ(clock.pace_calls, 0u);
        CHECK_EQ(clock.halt_calls, 0u);
        CHECK_EQ(g_jit020.pace_cycles(), 3128u);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace);
        BusMeter bus(kBusFreeOne);
        const u64 epoch = clock.now;
        put_store_loop(r, kCode, 208);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
        CHECK(pace_us(4160u, kPal68000) > kPaceAheadUs);
        CHECK_EQ(clock.pace_calls, 1u);
        CHECK_EQ(clock.halt_calls, 0u);
        CHECK_EQ(clock.last_until, epoch + pace_us(4160u, kPal68000));
        CHECK_EQ(g_jit020.pace_halts(), 1u);
        CHECK_EQ(g_jit020.pace_cycles(), 4168u);
    }
    {
        Rig020 r(CpuModel::M68000);
        FakeClock clock;
        PaceFlag pace;
        pace.paced = false;
        start_paced(clock, pace);
        BusMeter bus(kBusFreeOne);
        put_store_loop(r, kFast, 208);
        CHECK_EQ(r.go(kFast, ~0ull), ExitReason::Halt);
        CHECK_EQ(clock.pace_calls, 0u);
        CHECK_EQ(clock.halt_calls, 0u);
        CHECK_EQ(g_jit020.pace_cycles(), 0u);
    }
}

// The work a program is ahead of the clock by, where no halt could end it, is
// not waited out in the interrupt handler that comes meanwhile, nor in one
// that interrupts that: the program waits it out once it goes on.
void an_interrupt_handler_does_not_wait_for_the_work_before_it() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    pace.paced = false;
    start_paced(clock, pace);
    BusMeter bus(kBusFreeOne);
    const u16 sr = r.cpu().sr & ~0x0700;
    const auto run_at = [&](u32 mask, u32 turns) {
        r.cpu().sr = static_cast<u16>(sr | mask << 8);
        put_store_loop(r, kCode, turns);
        CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    };
    clock.on_pace = [](const u32*, u32, u64) { return false; };
    run_at(0, 2000);
    const u64 lead = pace_us(g_jit020.pace_cycles(), kPal68000);
    CHECK(lead > 5000);
    clock.on_pace = nullptr;
    clock.pace_calls = 0;
    const u64 start = clock.now;
    g_jit020.set_lead_aside(0);
    CHECK_EQ(g_jit020.pace_cycles(), 0u);
    run_at(3, 20);
    g_jit020.set_lead_aside(3);
    run_at(6, 20);
    run_at(3, 20);
    CHECK_EQ(clock.pace_calls, 0u);
    CHECK_EQ(clock.now, start);
    run_at(0, 208);
    CHECK_EQ(clock.pace_calls, 1u);
    CHECK(clock.now >= start + lead);
    CHECK(clock.now < start + lead + 1000);
    // It is paid once.
    clock.pace_calls = 0;
    clock.now += 5000;
    run_at(0, 20);
    CHECK_EQ(clock.pace_calls, 0u);
}

// The clock cycles a loop of 100 turns is charged for the chip bus at maximum
// speed, where charged is the answer of the chip data hook: the words at at,
// closed by DBF D1,*, with A0 at data at the start.
u64 chip_data_cycles(CpuModel model, u32 at, std::initializer_list<u16> words, u32 data,
                     bool charged) {
    Rig020 r(model);
    FakeClock clock;
    PaceFlag pace;
    PaceFlag chip_data;
    pace.paced = false;
    chip_data.paced = charged;
    start_paced(clock, pace);
    g_jit020.set_chip_data_hook(&PaceFlag::hook, &chip_data);
    BusMeter bus(kBusFreeOne);
    u32 end = at;
    for (const u16 word : words) {
        r.put16(end, word);
        end += 2;
    }
    r.code(end, {0x51C9, static_cast<u16>(at - end - 2), 0x4EF8, 0x0400});
    r.cpu().a[0] = data;
    r.cpu().d[1] = 99;
    CHECK_EQ(r.go(at, ~0ull), ExitReason::Halt);
    CHECK(chip_data.calls >= 1u);
    g_jit020.set_chip_data_hook(nullptr, nullptr);
    return g_jit020.pace_cycles();
}

// Code in fast memory waits for the chip bus where it reaches chip memory,
// if the hook says so: 4 cycles a word on a 68000, 8 an access on a 68020.
void chip_data_from_fast_memory_waits_for_the_bus_where_asked() {
    constexpr CpuModel k68000 = CpuModel::M68000;
    constexpr CpuModel k68020 = CpuModel::M68020;
    // MOVE.L D0,(A0)+
    CHECK_EQ(chip_data_cycles(k68000, kFast, {0x20C0}, kData, true), 100u * 2 * 4);
    CHECK_EQ(chip_data_cycles(k68020, kFast, {0x20C0}, kData, true), 100u * 8);
    // MOVE.W (A0),D0
    CHECK_EQ(chip_data_cycles(k68000, kFast, {0x3010}, kData, true), 100u * 4);
    CHECK_EQ(chip_data_cycles(k68020, kFast, {0x3010}, kData, true), 100u * 8);
    // BSET D0,(A0)
    CHECK_EQ(chip_data_cycles(k68000, kFast, {0x01D0}, kData, true), 100u * 2 * 4);
    CHECK_EQ(chip_data_cycles(k68020, kFast, {0x01D0}, kData, true), 100u * 2 * 8);
    // CAS.W D0,D2,(A0)
    CHECK_EQ(chip_data_cycles(k68020, kFast, {0x0CD0, 0x0080}, kData, true), 100u * 2 * 8);

    // BFEXTU (A0){4:32},D0 and BFINS D0,(A0){4:32}, five bytes each
    CHECK_EQ(chip_data_cycles(k68020, kFast, {0xE9D0, 0x0100}, kData, true), 100u * 8);
    CHECK_EQ(chip_data_cycles(k68020, kFast, {0xEFD0, 0x0100}, kData, true), 100u * 2 * 8);

    // ExecBase and the vectors are not charged, as in code in chip memory.
    CHECK_EQ(chip_data_cycles(k68020, kFast, {0x3010}, 4, true), 0u);

    // The custom chips' registers are on the bus and the CIAs' are not.
    CHECK_EQ(chip_data_cycles(k68020, kFast, {0x3010}, 0xDFF000, true), 100u * 8);
    CHECK_EQ(chip_data_cycles(k68020, kFast, {0x3010}, 0xBFE000, true), 0u);

    // Not asked for, or in fast memory, or made by code in chip memory, whose
    // blocks are charged for it already.
    CHECK_EQ(chip_data_cycles(k68020, kFast, {0x20C0}, kData, false), 0u);
    CHECK_EQ(chip_data_cycles(k68020, kFast, {0x20C0}, kFast + 0x400, true), 0u);
    CHECK_EQ(chip_data_cycles(k68020, kCode, {0x20C0}, kData, true),
             chip_data_cycles(k68020, kCode, {0x20C0}, kData, false));
}

// A chain that stores to chip memory from fast memory halts each time it is
// more than the limit ahead, which its looks 256 accesses apart find twice,
// and a paced one is charged its table cycles alone and the hook not asked.
void chip_data_from_fast_memory_halts_only_at_maximum_speed() {
    constexpr u32 kTurns = 2100;
    for (const bool paced : {false, true}) {
        Rig020 r(CpuModel::M68020);
        FakeClock clock;
        PaceFlag pace;
        PaceFlag chip_data;
        pace.paced = paced;
        start_paced(clock, pace, kPal68020);
        g_jit020.set_chip_data_hook(&PaceFlag::hook, &chip_data);
        BusMeter bus(kBusFreeOne);
        put_store_loop(r, kFast, kTurns);
        CHECK_EQ(r.go(kFast, ~0ull), ExitReason::Halt);
        if (paced) {
            CHECK_EQ(chip_data.calls, 0u);
        } else {
            CHECK_EQ(clock.pace_calls, 2u);
            CHECK_EQ(g_jit020.pace_cycles(), kTurns * 8u);
        }
        g_jit020.set_chip_data_hook(nullptr, nullptr);
    }
}

// When a wait in fast memory ends that counts D0 down from 100000 while it
// looks at a word, after stores turns that each store a long to chip memory.
u64 counted_wait_end_us(u32 stores) {
    Rig020 r(CpuModel::M68020);
    FakeClock clock;
    PaceFlag pace;
    PaceFlag chip_data;
    pace.paced = false;
    start_paced(clock, pace);
    g_jit020.set_chip_data_hook(&PaceFlag::hook, &chip_data);
    BusMeter bus(kBusFreeOne);
    clock.step = 1;
    clock.on_halt = [&] {
        clock.now = clock.halt_until;
        return true;
    };
    // MOVE.L D0,(A0)+ ; DBF D1,* ; wait: TST.W (A2) ; BNE.S out ;
    // SUBQ.L #1,D0 ; BNE.S wait ; out: JMP $400.w
    r.code(kFast, {0x20C0, 0x51C9, 0xFFFC, 0x4A52, 0x6604, 0x5380, 0x66F8, 0x4EF8, 0x0400});
    r.cpu().a[0] = kData;
    r.cpu().a[2] = kFast + 0x800;
    r.put16(kFast + 0x800, 0);
    r.cpu().d[0] = 100000;
    r.cpu().d[1] = stores - 1;
    const u64 start = clock.now;
    CHECK_EQ(r.go(kFast, ~0ull), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK(clock.halt_calls >= 1u);
    g_jit020.set_chip_data_hook(nullptr, nullptr);
    return clock.now - start;
}

// The time chip memory took before a counted wait is waited out as well: it
// does not pass for turns of the wait. The turns the loop goes round before
// its halt take some of it, less than half.
void a_counted_wait_after_chip_stores_takes_its_whole_time() {
    const u64 stores_us = pace_us(400u * 8, kPal68000);
    CHECK(counted_wait_end_us(400) >= counted_wait_end_us(1) + stores_us / 2);
}

// An unpaced chain still counts the cycles of its blocks, none of them paced.
void an_unpaced_run_counts_cycles_but_none_paced() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    g_jit020.set_idle_hooks(clock.hooks());
    g_jit020.set_cpu_clock(kPal68000);
    g_jit020.set_pace_hook(nullptr, nullptr);
    constexpr u32 kTurns = 7;
    r.program(kCode, {0x51C8, 0xFFFE});
    r.cpu().d[0] = kTurns - 1;
    const u64 ran = g_jit020.cycles_run(0);
    const u64 paced = g_jit020.cycles_run_paced(0);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(g_jit020.pace_cycles(), 0u);
    CHECK_EQ(g_jit020.cycles_run(0) - ran, kTurns * 10u + 10u);
    CHECK_EQ(g_jit020.cycles_run_paced(0), paced);
    CHECK_EQ(g_jit020.cycles_run(1), 0u);
    CHECK_EQ(g_jit020.cycles_run_paced(1), 0u);
}

// A paced chain counts each block's cycles in both counters.
void a_paced_run_counts_the_same_cycles_in_both_counters() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    constexpr u32 kTurns = 7;
    r.program(kCode, {0x51C8, 0xFFFE});
    r.cpu().d[0] = kTurns - 1;
    const u64 ran = g_jit020.cycles_run(0);
    const u64 paced = g_jit020.cycles_run_paced(0);
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(g_jit020.pace_cycles(), kTurns * 10u + 10u);
    CHECK_EQ(g_jit020.cycles_run(0) - ran, kTurns * 10u + 10u);
    CHECK_EQ(g_jit020.cycles_run_paced(0) - paced, kTurns * 10u + 10u);
}

// A switch to unpaced ends a pace halt at once and drops the lead the paced
// turns built: the next chain runs unpaced with a fresh clock.
void a_switch_to_unpaced_ends_the_chain_and_drops_the_lead() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    BusMeter bus(kBusFreeOne);
    const u64 start = clock.now;
    bool switched = false;
    clock.on_pace = [&](const u32* events, u32 wanted, u64) {
        if (!switched) {
            switched = true;
            pace.paced = false;
            g_jit020.pacing_changed();
        }
        return (*events & wanted) == 0;
    };
    put_store_loop(r, kCode, 208);
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK(switched);
    CHECK_EQ(clock.pace_calls, 1u);
    CHECK_EQ(clock.now, start);  // the halt ended at once, not at last_until
    CHECK_EQ(clock.last_until, start + pace_us(208u * 22u, kPal68000));
    CHECK_EQ(g_jit020.pace_halts(), 0u);
    CHECK(pace.calls >= 2u);
    // The store loop at maximum speed charges 20 chip cycles a turn and 8
    // for the JMP; the clock started fresh, so only the JMP's 8 remain.
    CHECK_EQ(g_jit020.pace_cycles(), 8u);
    const Jit::RunState state = g_jit020.save_run_state();
    CHECK(!state.pace_paced);
    CHECK_EQ(state.pace_epoch_us, start);
    CHECK_EQ(state.pace_cycles, 8u);
}

// The unpaced run charges the chip lane only; a switch to paced starts the
// next chain's clock at the present time with no cycles.
void a_switch_to_paced_starts_a_fresh_clock() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    pace.paced = false;
    start_paced(clock, pace);
    BusMeter bus(kBusFreeOne);
    r.program(kCode, {0x4E71, 0x4E71});
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(g_jit020.pace_cycles(), 16u);
    const u64 present = 2000000;
    clock.now = present;
    pace.paced = true;
    const u32 calls_at_switch = pace.calls;
    g_jit020.pacing_changed();
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK(pace.calls > calls_at_switch);
    // NOP; NOP; JMP: 4 + 4 + 10 cycles, with nothing kept of the unpaced run.
    CHECK_EQ(g_jit020.pace_cycles(), 18u);
    const Jit::RunState state = g_jit020.save_run_state();
    CHECK(state.pace_paced);
    CHECK_EQ(state.pace_epoch_us, present);
    CHECK_EQ(state.pace_cycles, 18u);
    CHECK_EQ(state.pace_hz, kPal68000);
}

// The run state carries whether the clock was charged paced, and a task
// resumed under the other answer starts its clock fresh.
void a_run_state_carries_the_pace_mode() {
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    BusMeter bus(kBusFreeOne);
    constexpr u32 kTurns = 7;
    put_dbf_loop(r, kCode, kTurns);
    CHECK_EQ(r.go(), ExitReason::Halt);
    const Jit::RunState saved = g_jit020.save_run_state();
    CHECK(saved.pace_paced);
    CHECK_EQ(saved.pace_epoch_us, 1000000u);
    CHECK_EQ(saved.pace_cycles, kTurns * 10u + 10u);

    g_jit020.restore_run_state(Jit::RunState{});
    CHECK(!g_jit020.save_run_state().pace_paced);
    g_jit020.restore_run_state(saved);
    CHECK(g_jit020.save_run_state().pace_paced);

    pace.paced = false;
    const u64 present = 3000000;
    clock.now = present;
    r.cpu().d[0] = kTurns - 1;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    const Jit::RunState resumed = g_jit020.save_run_state();
    CHECK(!resumed.pace_paced);
    CHECK_EQ(resumed.pace_epoch_us, present);
    CHECK_EQ(resumed.pace_cycles, kTurns * 8u + 8u);
}

// A pacing change during a pace halt ends the chain in progress after its
// current block, so the next chain asks the hook again.
void pacing_changed_posts_leave_to_the_chain_in_progress() {
    struct ChainProbe {
        u32 calls = 0;
        bool armed = false;
        bool seen = false;
        u64 blocks = 0;
        u64 blocks_before = 0;

        static void hook(void* ctx) {
            ChainProbe& probe = *static_cast<ChainProbe*>(ctx);
            ++probe.calls;
            if (probe.armed && !probe.seen) {
                probe.seen = true;
                probe.blocks = g_jit020.blocks_entered() - probe.blocks_before;
            }
        }
    };
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    BusMeter bus(kBusFreeOne);
    ChainProbe probe;
    probe.blocks_before = g_jit020.blocks_entered();
    g_jit020.set_preempt_hook(&ChainProbe::hook, &probe);
    u64 blocks_at_switch = 0;
    u32 probe_calls_at_switch = 0;
    u32 pace_calls_at_switch = 0;
    clock.on_pace = [&](const u32*, u32, u64 until) {
        if (!probe.armed) {
            probe.armed = true;
            blocks_at_switch = g_jit020.blocks_entered() - probe.blocks_before;
            probe_calls_at_switch = probe.calls;
            pace_calls_at_switch = pace.calls;
            g_jit020.pacing_changed();
        }
        clock.now = until;
        return true;
    };
    put_store_loop(r, kCode, 260);
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(clock.pace_calls, 1u);
    CHECK_EQ(g_jit020.pace_halts(), 1u);
    CHECK(probe.calls > probe_calls_at_switch);
    CHECK(pace.calls > pace_calls_at_switch);
    CHECK(probe.seen);
    CHECK(probe.blocks <= blocks_at_switch + 1u);
    g_jit020.set_preempt_hook(nullptr, nullptr);
}

// A pacing change made from inside the hook itself still ends the chain that
// asked after its first block: the recheck posts kLeave again.
void the_pace_generation_race() {
    struct FlipOnce {
        u32 calls = 0;
        bool armed = false;
        u64 blocks_before = 0;
        u64 blocks_at_second_call = 0;

        static bool hook(void* ctx) {
            FlipOnce& flip = *static_cast<FlipOnce*>(ctx);
            if (flip.calls == 1) {
                flip.blocks_at_second_call = g_jit020.blocks_entered();
            }
            ++flip.calls;
            if (flip.armed && flip.calls == 1) {
                g_jit020.pacing_changed();
            }
            return true;
        }
    };
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    FlipOnce flip;
    g_jit020.set_idle_hooks(clock.hooks());
    g_jit020.set_cpu_clock(kPal68000);
    g_jit020.set_pace_hook(&FlipOnce::hook, &flip);
    u32 preempts = 0;
    g_jit020.set_preempt_hook(&count_hook, &preempts);
    r.program(kCode, {0x4E71, 0x4E71});
    // The quiet run translates both blocks, so a missing recheck would let
    // the checked chain run on into the Halt stub.
    CHECK_EQ(r.go(), ExitReason::Halt);
    flip.calls = 0;
    flip.armed = true;
    flip.blocks_before = g_jit020.blocks_entered();
    preempts = 0;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(flip.calls, 2u);
    CHECK_EQ(preempts, 2u);
    CHECK_EQ(flip.blocks_at_second_call - flip.blocks_before, 1u);
    CHECK_EQ(g_jit020.blocks_entered() - flip.blocks_before, 2u);
    g_jit020.set_preempt_hook(nullptr, nullptr);
}

// A counted delay's halt woken by a pacing switch takes only the turns the
// elapsed time covers off its counter, and the loop then runs on unpaced.
void a_counted_delay_halt_woken_by_a_switch_takes_only_the_elapsed_turns() {
    struct Capture {
        Rig020* rig = nullptr;
        const FakeClock* clock = nullptr;
        bool seen = false;
        u64 word = 0;

        static void hook(void* ctx) {
            Capture& capture = *static_cast<Capture*>(ctx);
            if (!capture.seen && capture.clock->halt_calls != 0) {
                capture.seen = true;
                capture.word = capture.rig->cpu().d[7] & 0xFFFFu;
            }
        }
    };
    Rig020 r(CpuModel::M68000);
    FakeClock clock;
    PaceFlag pace;
    start_paced(clock, pace);
    r.program(kCode, {0x51CF, 0xFFFE});  // DBF D7,*
    r.cpu().d[7] = 0x1234FFFFu;
    const u64 start = clock.now;
    const u64 lead = pace_us(kHaltCheckTurns * 10u, kPal68000);
    const u64 elapsed = 60000;
    u32 calls_at_switch = 0;
    clock.on_halt = [&] {
        pace.paced = false;
        calls_at_switch = pace.calls;
        g_jit020.pacing_changed();
        clock.now = start + lead + elapsed;
        return true;
    };
    Capture capture{&r, &clock, false, 0};
    g_jit020.set_preempt_hook(&Capture::hook, &capture);
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    g_jit020.set_preempt_hook(nullptr, nullptr);
    CHECK_EQ(clock.halt_calls, 1u);
    CHECK_EQ(clock.pace_calls, 0u);
    CHECK_EQ(g_jit020.pace_halts(), 0u);
    CHECK(pace.calls > calls_at_switch);
    const u64 spent = mul_div(elapsed * u64{kBusFreeOne}, kPal68000,
                              u64{10} * kBusFreeOne * 1000000);
    const u64 expected = (0xFFFFu - kHaltCheckTurns - spent) & 0xFFFFu;
    CHECK(capture.seen);
    CHECK_EQ(capture.word, expected);
    CHECK_EQ(r.cpu().d[7], 0x1234FFFFu);
    CHECK(!pace.paced);
}

// A 68020 switches too: its store loop halts end at once on a switch, from
// maximum speed to paced and back, and the run finishes with Halt.
void a_68020_switches_too() {
    Rig020 r(CpuModel::M68020);
    FakeClock clock;
    PaceFlag pace;
    pace.paced = false;
    start_paced(clock, pace);
    BusMeter bus(kBusFreeOne);
    const u64 start = clock.now;
    u32 switches = 0;
    u64 first_until = 0;
    u32 calls_at_switch[2] = {};
    clock.on_pace = [&](const u32* events, u32 wanted, u64 until) {
        if (switches == 0) {
            first_until = until;
        }
        if (switches < 2) {
            calls_at_switch[switches] = pace.calls;
            pace.paced = !pace.paced;
            ++switches;
            g_jit020.pacing_changed();
            return (*events & wanted) == 0;
        }
        clock.now = until;
        return true;
    };
    const u32 calls_before = pace.calls;
    put_store_loop(r, kCode, 1024);
    CHECK_EQ(r.go(kCode, ~0ull), ExitReason::Halt);
    CHECK_EQ(switches, 2u);
    CHECK_EQ(clock.pace_calls, 2u);
    CHECK_EQ(clock.now, start);
    CHECK_EQ(first_until, start + pace_us(4096u, kPal68000));
    CHECK_EQ(clock.last_until, start + pace_us(6150u, kPal68000));
    CHECK_EQ(g_jit020.pace_halts(), 0u);
    CHECK(calls_at_switch[0] > calls_before);
    CHECK(calls_at_switch[1] > calls_at_switch[0]);
    CHECK(pace.calls > calls_at_switch[1]);
    // The 102 turns left after the second switch charge the chip lane only:
    // 8 cycles a turn on the 68020, and nothing for the JMP.
    CHECK_EQ(g_jit020.pace_cycles(), 102u * 8u);
    const Jit::RunState state = g_jit020.save_run_state();
    CHECK(!state.pace_paced);
    CHECK_EQ(state.pace_epoch_us, start);
    CHECK_EQ(state.pace_cycles, 102u * 8u);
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
    a_chain_over_500_us_ahead_halts_once_to_its_due();
    a_chain_at_or_below_500_us_ahead_does_not_halt();
    a_budgeted_run_never_halts();
    pace_live_needs_the_pace_hook_and_may_halt();
    an_event_ends_a_chain_halt();
    a_refusal_is_not_retried_and_the_guest_runs_on();
    pace_halts_counts_each_halt();
    pace_point_waits_for_a_hardware_access_that_is_ahead_of_the_clock();
    pace_point_needs_a_live_chain();
    pace_point_never_spins_for_a_read_that_need_not_be_exact();
    a_read_that_need_not_be_exact_waits_where_no_halt_can_end_it();
    a_read_that_need_not_be_exact_leaves_when_the_chain_is_asked_to();
    a_delay_made_of_reads_takes_its_time();
    a_late_wake_is_made_up_by_running_on();
    a_write_after_a_read_that_ran_on_keeps_its_time();
    pace_point_waits_for_the_chip_bus_time_at_maximum_speed();
    an_idle_halt_settles_the_pace_clock();
    wait_stopped_settles_the_pace_clock();
    a_paced_68000_halts_a_counted_delay_loop();
    a_paced_68000_halts_a_dbcc_delay_whose_condition_counts();
    an_unpaced_chain_does_not_halt_a_counted_delay_loop();
    a_paced_68020_halts_a_counted_delay_loop();
    a_counted_subtracting_delay_halts_only_on_a_paced_processor();
    a_counted_delay_in_chip_memory_halts_for_the_bus_share();
    a_counted_delay_without_a_chip_bus_lane_does_not_halt_at_maximum_speed();
    bus_model_off_charges_the_table_cycles();
    a_paced_68000_in_chip_memory_waits_for_the_bus();
    a_chip_memory_loop_at_maximum_speed_waits_for_the_bus();
    a_fast_memory_chain_at_maximum_speed_is_not_charged();
    a_paced_68000_in_fast_memory_does_not_wait_for_the_bus();
    a_68020_pays_chip_bus_time_only_when_paced();
    a_chip_bound_chain_halts_at_maximum_speed_past_the_lead_limit();
    an_interrupt_handler_does_not_wait_for_the_work_before_it();
    chip_data_from_fast_memory_waits_for_the_bus_where_asked();
    chip_data_from_fast_memory_halts_only_at_maximum_speed();
    a_counted_wait_after_chip_stores_takes_its_whole_time();
    an_unpaced_run_counts_cycles_but_none_paced();
    a_paced_run_counts_the_same_cycles_in_both_counters();
    a_switch_to_unpaced_ends_the_chain_and_drops_the_lead();
    a_switch_to_paced_starts_a_fresh_clock();
    a_run_state_carries_the_pace_mode();
    pacing_changed_posts_leave_to_the_chain_in_progress();
    the_pace_generation_race();
    a_counted_delay_halt_woken_by_a_switch_takes_only_the_elapsed_turns();
    a_68020_switches_too();
    return check::finish("test_m68k_jit_pace");
}
