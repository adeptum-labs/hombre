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

#include <initializer_list>
#include <vector>

#include "m68k/decode.hpp"
#include "m68k/idle.hpp"
#include "m68k/timing.hpp"
#include "check.hpp"

using namespace hombre;
using namespace hombre::m68k;

namespace {

constexpr u32 kAt = 0x1000;
constexpr u32 kNoMask = 0xFFFFFFFF;
constexpr u32 kCondNe = 6;
constexpr u32 kCondMi = 11;

// Decodes a test and the instruction after it, put at kAt, and asks whether
// they make a loop that only waits.
bool recognise(std::initializer_list<u16> words, IdleLoop& out,
               CpuModel model = CpuModel::M68000) {
    std::vector<u8> bytes(0x2000);
    u32 at = kAt;
    for (u16 word : words) {
        bytes[at++] = static_cast<u8>(word >> 8);
        bytes[at++] = static_cast<u8>(word);
    }
    const GuestMemory memory{bytes.data(), static_cast<u32>(bytes.size())};
    Insn test{};
    Insn branch{};
    CHECK(decode(memory, kAt, test, model));
    const u32 branch_at = kAt + 2u * test.words;
    CHECK(decode(memory, branch_at, branch, model));
    return idle_loop_of(kAt, test, branch, branch_at, out);
}

bool recognised(std::initializer_list<u16> words, CpuModel model = CpuModel::M68000) {
    IdleLoop loop{};
    return recognise(words, loop, model);
}

void a_compare_with_an_immediate_is_a_wait() {
    IdleLoop loop{};
    // cmpi.w #2,$40000.l; bmi.s back
    CHECK(recognise({0x0C79, 0x0002, 0x0004, 0x0000, 0x6BF6}, loop));
    CHECK_EQ(loop.pc, kAt);
    CHECK_EQ(loop.cond, kCondMi);
    CpuState cpu{};
    IdleOperand src{};
    IdleOperand dst{};
    CHECK(idle_operands(loop, cpu, kNoMask, src, dst));
    CHECK(!src.memory);
    CHECK_EQ(src.value, 2u);
    CHECK(dst.memory);
    CHECK_EQ(dst.value, 0x40000u);
    CHECK_EQ(idle_read_bytes(loop), 2u);
    CHECK(idle_loop_keeps(loop, 2, 1));
    CHECK(!idle_loop_keeps(loop, 2, 2));
    // -1 is below 2.
    CHECK(idle_loop_keeps(loop, 2, 0xFFFF));
}

void a_wait_for_a_beam_line_is_a_wait() {
    IdleLoop loop{};
    // cmpi.b #200,$dff006; bne.s back
    CHECK(recognise({0x0C39, 0x00C8, 0x00DF, 0xF006, 0x66F6}, loop));
    CHECK_EQ(idle_read_bytes(loop), 1u);
    CHECK(idle_loop_keeps(loop, 200, 199));
    CHECK(!idle_loop_keeps(loop, 200, 200));
}

void a_compare_with_a_register_reads_its_source() {
    IdleLoop loop{};
    // cmp.b $dff006,d0; bne.s back
    CHECK(recognise({0xB039, 0x00DF, 0xF006, 0x66F8}, loop));
    CpuState cpu{};
    cpu.d[0] = 5;
    IdleOperand src{};
    IdleOperand dst{};
    CHECK(idle_operands(loop, cpu, kNoMask, src, dst));
    CHECK(src.memory);
    CHECK_EQ(src.value, 0xDFF006u);
    CHECK(!dst.memory);
    CHECK_EQ(dst.value, 5u);
    CHECK(idle_loop_keeps(loop, 7, 5));
    CHECK(!idle_loop_keeps(loop, 5, 5));
    // Only the byte counts.
    CHECK(!idle_loop_keeps(loop, 5, 0x105));
}

void a_test_for_zero_is_a_wait() {
    IdleLoop loop{};
    // tst.w $40000.l; beq.s back
    CHECK(recognise({0x4A79, 0x0004, 0x0000, 0x67F8}, loop));
    CHECK(idle_loop_keeps(loop, 0, 0));
    CHECK(!idle_loop_keeps(loop, 0, 1));
    CHECK(idle_loop_keeps(loop, 0, 0x10000));
}

void a_bit_test_waits_only_for_equal_or_not() {
    IdleLoop loop{};
    // btst #6,$bfe001; bne.s back
    CHECK(recognise({0x0839, 0x0006, 0x00BF, 0xE001, 0x66F6}, loop));
    CHECK_EQ(loop.cond, kCondNe);
    CHECK_EQ(idle_read_bytes(loop), 1u);
    CHECK(idle_loop_keeps(loop, 6, 0x40));
    CHECK(!idle_loop_keeps(loop, 6, 0));
    // On memory the bit number counts within the byte.
    CHECK(idle_loop_keeps(loop, 14, 0x40));
    // BTST leaves N as it was.
    CHECK(!recognised({0x0839, 0x0006, 0x00BF, 0xE001, 0x6BF6}));
    // btst #9,d0; bne.s back: a register's bit number counts within the long.
    CHECK(recognise({0x0800, 0x0009, 0x66FA}, loop));
    CHECK_EQ(idle_read_bytes(loop), 4u);
    CHECK(idle_loop_keeps(loop, 9, 0x200));
    CHECK(!idle_loop_keeps(loop, 9, 0x002));
}

// The flags of a compare, as the signed and unsigned conditions see them.
void a_compare_sets_the_flags_of_a_subtraction() {
    IdleLoop loop{};
    // cmp.l d1,d0; bhi.s back
    CHECK(recognise({0xB081, 0x62FC}, loop));
    CHECK(idle_loop_keeps(loop, 1, 0x80000000));
    CHECK(!idle_loop_keeps(loop, 2, 1));
    // cmp.l d1,d0; bgt.s back
    CHECK(recognise({0xB081, 0x6EFC}, loop));
    CHECK(!idle_loop_keeps(loop, 1, 0x80000000));
    CHECK(idle_loop_keeps(loop, 0x80000000, 1));
}

void loops_that_do_more_are_not_waits() {
    // The branch goes elsewhere.
    CHECK(!recognised({0x0C79, 0x0002, 0x0004, 0x0000, 0x6BF4}));
    // subq.l #1,d0; bne.s back
    CHECK(!recognised({0x5380, 0x66FC}));
    // cmpm.w (a1)+,(a0)+; bne.s back
    CHECK(!recognised({0xB149, 0x66FC}));
    // cmpi.w #2,(a0)+; bmi.s back
    CHECK(!recognised({0x0C58, 0x0002, 0x6BFA}));
    // tst.w d0; bra.s back
    CHECK(!recognised({0x4A40, 0x60FC}));
    // tst.w d0; dbf d0,back
    CHECK(!recognised({0x4A40, 0x51C8, 0xFFFC}));
    // cmpa.w a1,a0; bne.s back
    CHECK(!recognised({0xB0C9, 0x66FC}));
    // cmp.b (d0.w,pc),d0; beq.s back: an indexed PC operand is not a wait.
    CHECK(!recognised({0xB03B, 0x0000, 0x67FA}));
}

void operands_are_worked_out_from_the_registers() {
    IdleLoop loop{};
    CpuState cpu{};
    IdleOperand src{};
    IdleOperand dst{};
    // tst.w $01dff006.l; beq.s back
    CHECK(recognise({0x4A79, 0x01DF, 0xF006, 0x67F8}, loop));
    CHECK(idle_operands(loop, cpu, 0x00FFFFFF, src, dst));
    CHECK_EQ(dst.value, 0xDFF006u);
    // tst.w -4(a0); beq.s back
    CHECK(recognise({0x4A68, 0xFFFC, 0x67FA}, loop));
    cpu.a[0] = 0x1000;
    CHECK(idle_operands(loop, cpu, kNoMask, src, dst));
    CHECK(dst.memory);
    CHECK_EQ(dst.value, 0xFFCu);
    // An odd word address would fault.
    cpu.a[0] = 0x1001;
    CHECK(!idle_operands(loop, cpu, kNoMask, src, dst));
    // cmp.w a1,d0; bne.s back
    CHECK(recognise({0xB049, 0x66FC}, loop));
    cpu.a[1] = 0x12345678;
    CHECK(idle_operands(loop, cpu, kNoMask, src, dst));
    CHECK(!src.memory);
    CHECK_EQ(src.value, 0x12345678u);
    // tst.b (a2); bne.s back
    CHECK(recognise({0x4A12, 0x66FC}, loop));
    cpu.a[2] = 0x2001;
    CHECK(idle_operands(loop, cpu, kNoMask, src, dst));
    CHECK(dst.memory);
    CHECK_EQ(dst.value, 0x2001u);
}

void pc_relative_compare_and_test_are_waits() {
    IdleLoop loop{};
    CpuState cpu{};
    IdleOperand src{};
    IdleOperand dst{};
    // cmp.b $10(pc),d0; beq.s back
    CHECK(recognise({0xB03A, 0x0010, 0x67FA}, loop));
    CHECK(idle_operands(loop, cpu, kNoMask, src, dst));
    CHECK(src.memory);
    CHECK_EQ(src.value, kAt + 2u + 0x10u);
    CHECK(!dst.memory);
    // tst.w -16(pc); beq.s back: only a 68020 reaches PC memory with TST.
    CHECK(!recognised({0x4A7A, 0xFFF0, 0x67FA}));
    CHECK(recognise({0x4A7A, 0xFFF0, 0x67FA}, loop, CpuModel::M68020));
    CHECK(idle_operands(loop, cpu, kNoMask, src, dst));
    CHECK(!src.memory);
    CHECK(dst.memory);
    CHECK_EQ(dst.value, kAt + 2u - 16u);
    CHECK_EQ(idle_read_bytes(loop), 2u);
}

void pc_relative_immediate_operands_count_from_after_the_immediate() {
    IdleLoop loop{};
    CpuState cpu{};
    IdleOperand src{};
    IdleOperand dst{};
    // cmpi.w #2,$100(pc); bcs.s back
    CHECK(recognise({0x0C7A, 0x0002, 0x0100, 0x65F8}, loop, CpuModel::M68020));
    CHECK(idle_operands(loop, cpu, kNoMask, src, dst));
    CHECK(!src.memory);
    CHECK_EQ(src.value, 2u);
    CHECK(dst.memory);
    CHECK_EQ(dst.value, kAt + 4u + 0x100u);
    // btst #3,$200(pc); bne.s back
    CHECK(recognise({0x083A, 0x0003, 0x0200, 0x66F8}, loop, CpuModel::M68020));
    CHECK(idle_operands(loop, cpu, kNoMask, src, dst));
    CHECK(!src.memory);
    CHECK_EQ(src.value, 3u);
    CHECK(dst.memory);
    CHECK_EQ(dst.value, kAt + 4u + 0x200u);
    CHECK(idle_loop_keeps(loop, 3, 0x08));
    CHECK(!idle_loop_keeps(loop, 3, 0));
    // btst d0,$300(pc); bne.s back: a register bit number brings no immediate.
    CHECK(recognise({0x013A, 0x0300, 0x66FA}, loop));
    CHECK(idle_operands(loop, cpu, kNoMask, src, dst));
    CHECK(dst.memory);
    CHECK_EQ(dst.value, kAt + 2u + 0x300u);
}

// The words at kAt, and whether they make a longer loop that only waits.
bool recognise_run(std::initializer_list<u16> words, IdleRun& out,
                   CpuModel model = CpuModel::M68000) {
    std::vector<u8> bytes(0x2000);
    u32 at = kAt;
    for (u16 word : words) {
        bytes[at++] = static_cast<u8>(word >> 8);
        bytes[at++] = static_cast<u8>(word);
    }
    const GuestMemory memory{bytes.data(), static_cast<u32>(bytes.size())};
    return idle_run_at(memory, kAt, kNoMask, out, model);
}

bool run_recognised_words(const std::vector<u16>& words) {
    std::vector<u8> bytes(0x2000);
    u32 at = kAt;
    for (u16 word : words) {
        bytes[at++] = static_cast<u8>(word >> 8);
        bytes[at++] = static_cast<u8>(word);
    }
    const GuestMemory memory{bytes.data(), static_cast<u32>(bytes.size())};
    IdleRun run{};
    return idle_run_at(memory, kAt, kNoMask, run);
}

bool run_recognised(std::initializer_list<u16> words) {
    return run_recognised_words(std::vector<u16>(words));
}

IdleRun recognised_run_of(const std::vector<u16>& words) {
    std::vector<u8> bytes(0x2000);
    u32 at = kAt;
    for (u16 word : words) {
        bytes[at++] = static_cast<u8>(word >> 8);
        bytes[at++] = static_cast<u8>(word);
    }
    const GuestMemory memory{bytes.data(), static_cast<u32>(bytes.size())};
    IdleRun run{};
    CHECK(idle_run_at(memory, kAt, kNoMask, run));
    return run;
}

// A straight-line body followed by a short Bcc back to its first word.
std::vector<u16> with_back(std::vector<u16> words, u32 cond) {
    const u32 back = static_cast<u32>(words.size()) * 2u + 2u;
    words.push_back(static_cast<u16>(0x6000u | (cond << 8) | ((0u - back) & 0xFFu)));
    return words;
}

// Memory for a turn of a loop: words from 0x40000 on, the hardware from
// 0xA00000 on, which it cannot read unless hardware_readable puts a long
// there. Stores are allowed while stores_ok, and counted.
struct TurnMemory {
    std::vector<u8> bytes = std::vector<u8>(0x50000);
    bool stores_ok = true;
    u32 stores = 0;
    u32 last_store = 0;
    std::vector<u16> stored;
    bool hardware_readable = false;
    u32 hardware_at = 0;
    u32 hardware_value = 0;

    void put8(u32 at, u32 v) { bytes[at] = static_cast<u8>(v); }

    void put16(u32 at, u32 v) {
        bytes[at] = static_cast<u8>(v >> 8);
        bytes[at + 1] = static_cast<u8>(v);
    }

    void put32(u32 at, u32 v) {
        put16(at, v >> 16);
        put16(at + 2, v);
    }

    IdleTurn turn(const IdleRun& run, const CpuState& cpu) {
        stores = 0;
        stored.clear();
        return idle_run_turn(
            run, cpu, kNoMask,
            [this](u32 address, u32 size, u32& value) {
                if (hardware_readable && address == hardware_at && size == 4) {
                    value = hardware_value;
                    return true;
                }
                if (address + size > bytes.size()) {
                    return false;
                }
                value = 0;
                for (u32 i = 0; i < size; ++i) {
                    value = value << 8 | bytes[address + i];
                }
                return true;
            },
            [this](u32 address, u16 value) {
                ++stores;
                last_store = address;
                stored.push_back(value);
                return stores_ok;
            });
    }
};

void a_loop_over_two_tests_is_a_wait() {
    IdleRun run{};
    // tst.w $40002.l; bne.w away; tst.w $40000.l; beq.s back
    CHECK(recognise_run({0x4A79, 0x0004, 0x0002, 0x6600, 0x00F8, 0x4A79, 0x0004, 0x0000, 0x67EE},
                        run));
    CHECK_EQ(run.pc, kAt);
    CHECK_EQ(run.end, kAt + 18);
    CHECK_EQ(run.count, 4u);
    TurnMemory memory;
    CpuState cpu{};
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    memory.put16(0x40000, 1);
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
    memory.put16(0x40000, 0);
    memory.put16(0x40002, 1);
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
    CHECK_EQ(memory.stores, 0u);
}

void a_longer_loop_that_reads_pc_relative_memory_is_a_wait() {
    IdleRun run{};
    // move.l $1fe(pc),d0; bne.s back
    CHECK(recognise_run({0x203A, 0x01FE, 0x66FA}, run));
    CHECK(run.reads);
    TurnMemory memory;
    CpuState cpu{};
    memory.put16(0x1200, 0x0000);
    memory.put16(0x1202, 0x0001);
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    memory.put16(0x1202, 0);
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
}

// The frame wait of a game: it turns an interrupt off and on again around a
// look at two counters.
constexpr std::initializer_list<u16> kFrameWait = {
    0x3D7C, 0x0002, 0x009A,  // move.w #2,$9a(a6)
    0x3039, 0x0004, 0x0000,  // move.w $40000.l,d0
    0x9079, 0x0004, 0x0002,  // sub.w $40002.l,d0
    0xB07C, 0x0002,          // cmp.w #2,d0
    0x6408,                  // bcc.s away
    0x3D7C, 0x8002, 0x009A,  // move.w #$8002,$9a(a6)
    0x60E0,                  // bra.s back
};

void a_loop_that_stores_constants_and_reads_counters_is_a_wait() {
    IdleRun run{};
    CHECK(recognise_run(kFrameWait, run));
    CHECK_EQ(run.end, kAt + 32);
    CHECK_EQ(run.count, 7u);
    TurnMemory memory;
    CpuState cpu{};
    cpu.a[6] = 0xDFF000;
    cpu.d[0] = 0xABCD0000;
    memory.put16(0x40000, 5);
    memory.put16(0x40002, 4);
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    CHECK_EQ(memory.stores, 2u);
    CHECK_EQ(memory.last_store, 0xDFF09Au);
    CHECK(memory.stored == (std::vector<u16>{0x0002, 0x8002}));
    // The registers are the caller's.
    CHECK_EQ(cpu.d[0], 0xABCD0000u);
    memory.put16(0x40000, 6);
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
    // A store the caller cannot allow leaves the outcome unknown.
    memory.put16(0x40000, 5);
    memory.stores_ok = false;
    CHECK(memory.turn(run, cpu) == IdleTurn::Unknown);
}

void a_loop_sets_the_flags_its_branches_look_at() {
    TurnMemory memory;
    CpuState cpu{};
    IdleRun run{};
    // move.w $40000.l,d0; bpl.s back
    CHECK(recognise_run({0x3039, 0x0004, 0x0000, 0x6AF8}, run));
    memory.put16(0x40000, 1);
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    memory.put16(0x40000, 0x8000);
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
    // move.w $40000.l,d0; andi.w #$ff,d0; beq.s back
    CHECK(recognise_run({0x3039, 0x0004, 0x0000, 0x0240, 0x00FF, 0x67F4}, run));
    memory.put16(0x40000, 0x1200);
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    memory.put16(0x40000, 0x1201);
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
    // move.w $40000.l,d0; addq.w #1,d0; beq.s back
    CHECK(recognise_run({0x3039, 0x0004, 0x0000, 0x5240, 0x67F6}, run));
    memory.put16(0x40000, 0xFFFF);
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    memory.put16(0x40000, 1);
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
    // move.w $40000.l,d0; bcs.s back: MOVE clears C.
    CHECK(recognise_run({0x3039, 0x0004, 0x0000, 0x65F8}, run));
    memory.put16(0x40000, 0xFFFF);
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
}

// BTST changes Z alone: a branch after it still sees the N, V and C of the
// instruction before it.
void a_bit_test_leaves_the_other_flags() {
    TurnMemory memory;
    CpuState cpu{};
    IdleRun run{};
    // tst.w $40000.l; btst #0,$40002.l; bmi.s back
    CHECK(recognise_run({0x4A79, 0x0004, 0x0000, 0x0839, 0x0000, 0x0004, 0x0002, 0x6BF0}, run));
    memory.put16(0x40000, 0x8000);
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    memory.put16(0x40000, 1);
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
    // move.w $40000.l,d0; subq.w #1,d0; btst #0,d1; bcs.s back
    CHECK(recognise_run({0x3039, 0x0004, 0x0000, 0x5340, 0x0801, 0x0000, 0x65F2}, run));
    memory.put16(0x40000, 0);
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    memory.put16(0x40000, 2);
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
    // The same with bvs.s back
    CHECK(recognise_run({0x3039, 0x0004, 0x0000, 0x5340, 0x0801, 0x0000, 0x69F2}, run));
    memory.put16(0x40000, 0x8000);
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    memory.put16(0x40000, 2);
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
}

void loops_that_carry_or_change_more_are_not_long_waits() {
    // subq.w #1,d0; tst.w $40000.l; beq.s back: not closed on the counter
    CHECK(!run_recognised({0x5340, 0x4A79, 0x0004, 0x0000, 0x67F6}));
    // tst.w d0; subq.w #1,d0; bne.s back: the counter is also read
    CHECK(!run_recognised({0x4A40, 0x5340, 0x66FA}));
    // move.w d0,$40000.l; subq.w #1,d0; bne.s back: the counter is stored
    CHECK(!run_recognised({0x33C0, 0x0004, 0x0000, 0x5340, 0x66F6}));
    // btst d0,$40000.l; subq.w #1,d0; bne.s back: the counter is a bit number
    CHECK(!run_recognised({0x0139, 0x0004, 0x0000, 0x5340, 0x66F6}));
    // subq.w #1,d0; subq.w #1,d1; bne.s back: two registers carried
    CHECK(!run_recognised({0x5340, 0x5341, 0x66FA}));
    // sub.l d1,d0; bne.s back: changed by a register
    CHECK(!run_recognised({0x9081, 0x66FC}));
    // tst.w $40000.l; subq.w #1,d0; beq.s back: closed by another condition
    CHECK(!run_recognised({0x4A79, 0x0004, 0x0000, 0x5340, 0x67F6}));
    // subq.w #1,d0; nop; bne.s back: the SUB is not second to last
    CHECK(!run_recognised({0x5340, 0x4E71, 0x66FA}));
    // move.w d0,$40000.l; tst.w $40002.l; beq.s back: a register stored
    CHECK(!run_recognised({0x33C0, 0x0004, 0x0000, 0x4A79, 0x0004, 0x0002, 0x67F2}));
    // bsr.w; tst.w $40000.l; beq.s back
    CHECK(!run_recognised({0x6100, 0x0100, 0x4A79, 0x0004, 0x0000, 0x67F4}));
    // tst.w $40002.l; bne.s into the loop; nop; tst.w $40000.l; beq.s back
    CHECK(!run_recognised(
        {0x4A79, 0x0004, 0x0002, 0x6602, 0x4E71, 0x4A79, 0x0004, 0x0000, 0x67EE}));
    // btst #0,$40000.l; bmi.s back: BTST sets Z alone
    CHECK(!run_recognised({0x0839, 0x0000, 0x0004, 0x0000, 0x6BF6}));
    // tst.w (a0)+; tst.w $40000.l; beq.s back
    CHECK(!run_recognised({0x4A58, 0x4A79, 0x0004, 0x0000, 0x67F6}));
    // movea.l $40000.l,a0; tst.w (a0); beq.s back
    CHECK(!run_recognised({0x2079, 0x0004, 0x0000, 0x4A50, 0x67F6}));
    // move.w $40000.l,d0; add.w d0,$40002.l; beq.s back: memory changed
    CHECK(!run_recognised({0x3039, 0x0004, 0x0000, 0xD179, 0x0004, 0x0002, 0x67F2}));
    // clr.w $40000.l; tst.w $40002.l; beq.s back: only a constant moved
    CHECK(!run_recognised({0x4279, 0x0004, 0x0000, 0x4A79, 0x0004, 0x0002, 0x67F2}));
    // move.b #1,$40000.l; tst.w $40002.l; beq.s back: only a word
    CHECK(!run_recognised({0x13FC, 0x0001, 0x0004, 0x0000, 0x4A79, 0x0004, 0x0002, 0x67F0}));
    // move.l #1,$40000.l; tst.w $40002.l; beq.s back: only a word
    CHECK(!run_recognised(
        {0x23FC, 0x0000, 0x0001, 0x0004, 0x0000, 0x4A79, 0x0004, 0x0002, 0x67EE}));
    // Thirty-one NOPs and a branch back fit, thirty-two do not.
    std::vector<u16> nops(31, 0x4E71);
    nops.push_back(0x60C0);
    CHECK(run_recognised_words(nops));
    nops.back() = 0x4E71;
    nops.push_back(0x60BE);
    CHECK(!run_recognised_words(nops));
}

void a_counted_wait_is_a_longer_wait() {
    IdleRun run{};
    CHECK_EQ(run.counter, -1);
    // Toki's trackloader: btst #1,$1f(a6); bne.s done; subq.l #1,d2; bne.s back
    CHECK(recognise_run({0x082E, 0x0001, 0x001F, 0x6606, 0x5382, 0x66F4}, run));
    CHECK_EQ(run.pc, kAt);
    CHECK_EQ(run.end, kAt + 12);
    CHECK_EQ(run.count, 4u);
    CHECK(run.reads);
    CHECK_EQ(run.counter, 2);
    CHECK_EQ(run.counter_step, 1u);
    CHECK_EQ(run.counter_bytes, 4u);
    CHECK_EQ(run.turn_cycles, 42u);
    // tst.w $40000.l; subq.w #1,d0; bne.s back: closes on the counter's NE
    CHECK(recognise_run({0x4A79, 0x0004, 0x0000, 0x5340, 0x66F6}, run));
    CHECK_EQ(run.counter, 0);
    CHECK_EQ(run.counter_step, 1u);
    CHECK_EQ(run.counter_bytes, 2u);
}

void a_counted_wait_turn_takes_its_68000_cycles() {
    IdleRun run{};
    // btst #1,$1f(a6): 8 + 8; bne.s not taken: 8; subq.l #1,d2: 8;
    // bne.s taken: 10.
    CHECK(recognise_run({0x082E, 0x0001, 0x001F, 0x6606, 0x5382, 0x66F4}, run));
    CHECK_EQ(idle_run_turn_cycles(run), 42u);
    CHECK_EQ(run.turn_cycles, 42u);
    // tst.w $dff01e.l: 4 + 12; subq.w #1,d0: 4; bne.s taken: 10.
    CHECK(recognise_run({0x4A79, 0x00DF, 0xF01E, 0x5340, 0x66F6}, run));
    CHECK_EQ(idle_run_turn_cycles(run), 30u);
    CHECK_EQ(run.turn_cycles, 30u);
}

void a_counted_wait_turn_takes_its_68020_cycles() {
    IdleRun run{};
    // btst #1,$1f(a6): 4 + 5; bne.s not taken: 4; subq.l #1,d2: 2;
    // bne.s taken: 6.
    CHECK(recognise_run({0x082E, 0x0001, 0x001F, 0x6606, 0x5382, 0x66F4}, run,
                        CpuModel::M68020));
    const u32 toki = timing::fall_cycles(run.insns[0], CpuModel::M68020) +
                     timing::fall_cycles(run.insns[1], CpuModel::M68020) +
                     timing::fall_cycles(run.insns[2], CpuModel::M68020) +
                     timing::cycles(run.insns[3], CpuModel::M68020);
    CHECK_EQ(toki, 21u);
    CHECK_EQ(idle_run_turn_cycles(run, CpuModel::M68020), toki);
    CHECK_EQ(run.turn_cycles, toki);
    // tst.w $dff01e.l: 2 + 4; subq.w #1,d0: 2; bne.s taken: 6.
    CHECK(recognise_run({0x4A79, 0x00DF, 0xF01E, 0x5340, 0x66F6}, run,
                        CpuModel::M68020));
    const u32 beam = timing::fall_cycles(run.insns[0], CpuModel::M68020) +
                     timing::fall_cycles(run.insns[1], CpuModel::M68020) +
                     timing::cycles(run.insns[2], CpuModel::M68020);
    CHECK_EQ(beam, 14u);
    CHECK_EQ(idle_run_turn_cycles(run, CpuModel::M68020), beam);
    CHECK_EQ(run.turn_cycles, beam);
    // On the 68000 the same loops keep the hand table's cycles.
    CHECK(recognise_run({0x082E, 0x0001, 0x001F, 0x6606, 0x5382, 0x66F4}, run));
    CHECK_EQ(run.turn_cycles, 42u);
    CHECK(recognise_run({0x4A79, 0x00DF, 0xF01E, 0x5340, 0x66F6}, run));
    CHECK_EQ(run.turn_cycles, 30u);
}

// A loop that reads no memory only spends time: it keeps its counter and is
// marked as a delay.
void a_delay_loop_is_a_longer_wait() {
    IdleRun run{};
    // subq.l #1,d0; bne.s back
    CHECK(recognise_run({0x5380, 0x66FC}, run));
    CHECK(run.delay);
    CHECK(!run.reads);
    CHECK_EQ(run.counter, 0);
    CHECK_EQ(run.counter_kind, IdleCounterKind::Sub);
    CHECK_EQ(run.counter_step, 1u);
    CHECK_EQ(run.counter_bytes, 4u);
    CHECK_EQ(run.turn_cycles, 18u);
    // moveq #1,d1; subq.l #1,d0; bne.s back
    CHECK(recognise_run({0x7201, 0x5380, 0x66FA}, run));
    CHECK(run.delay);
    CHECK_EQ(run.counter, 0);
    CHECK_EQ(run.counter_kind, IdleCounterKind::Sub);
    CHECK_EQ(run.turn_cycles, 22u);
    // A loop that reads memory is no delay.
    CHECK(recognise_run({0x4A79, 0x0004, 0x0000, 0x5340, 0x66F6}, run));
    CHECK(!run.delay);
    CHECK_EQ(run.counter_kind, IdleCounterKind::Sub);
}

// A loop closed by a DBcc counts its data register's word down.
void a_dbcc_closed_wait_is_a_longer_wait() {
    IdleRun run{};
    // dbf d7,*: one instruction closing on itself
    CHECK(recognise_run({0x51CF, 0xFFFE}, run));
    CHECK_EQ(run.count, 1u);
    CHECK_EQ(run.end, kAt + 4);
    CHECK(run.delay);
    CHECK_EQ(run.counter, 7);
    CHECK_EQ(run.counter_kind, IdleCounterKind::Db);
    CHECK_EQ(run.counter_step, 1u);
    CHECK_EQ(run.counter_bytes, 2u);
    CHECK_EQ(idle_run_turn_cycles(run), 10u);
    CHECK_EQ(run.turn_cycles, 10u);
    // nop; dbf d0,back
    CHECK(recognise_run({0x4E71, 0x51C8, 0xFFFC}, run));
    CHECK_EQ(run.count, 2u);
    CHECK(run.delay);
    CHECK_EQ(run.counter, 0);
    CHECK_EQ(run.counter_kind, IdleCounterKind::Db);
    CHECK_EQ(run.counter_bytes, 2u);
    CHECK_EQ(run.turn_cycles, 14u);
    // tst.w $40000.l; dbne d0,back
    CHECK(recognise_run({0x4A79, 0x0004, 0x0000, 0x56C8, 0xFFF8}, run));
    CHECK(run.reads);
    CHECK(!run.delay);
    CHECK_EQ(run.counter, 0);
    CHECK_EQ(run.counter_kind, IdleCounterKind::Db);
    CHECK_EQ(run.counter_step, 1u);
    CHECK_EQ(run.counter_bytes, 2u);
    CHECK_EQ(run.turn_cycles, 26u);
    // tst.w $40000.l; dbne d1,back
    CHECK(recognise_run({0x4A79, 0x0004, 0x0000, 0x56C9, 0xFFF8}, run));
    CHECK_EQ(run.counter, 1);
    CHECK_EQ(run.counter_kind, IdleCounterKind::Db);
    CHECK_EQ(run.turn_cycles, 26u);
    // The DBcc's register is read by the test, or written before it.
    CHECK(!run_recognised({0x4A40, 0x51C8, 0xFFFC}));
    CHECK(!run_recognised({0x7001, 0x51C8, 0xFFFC}));
    // btst #0,$40000.l; dbmi d0,back: BTST sets Z alone
    CHECK(!run_recognised({0x0839, 0x0000, 0x0004, 0x0000, 0x5BC8, 0xFFF6}));
    // dbne d0,forward; tst.w $40000.l; beq.s back: a DBcc not last
    CHECK(!run_recognised({0x56C8, 0x0008, 0x4A79, 0x0004, 0x0000, 0x67F4}));
}

// A DBcc-closed turn counts its word down: with the counter at c it goes
// round c times and leaves on the turn that reaches 0xFFFF.
void a_dbcc_turn_counts_its_word_down() {
    IdleRun run{};
    // dbf d7,*: starting at 2, two turns go round and the third leaves.
    CHECK(recognise_run({0x51CF, 0xFFFE}, run));
    TurnMemory memory;
    CpuState cpu{};
    cpu.d[7] = 2;
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    cpu.d[7] = 1;
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    cpu.d[7] = 0;
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
    // Starting at 0xFFFF is no end: the end is reaching it from 0.
    cpu.d[7] = 0xFFFF;
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    // tst.w $40000.l; dbne d0,back: the condition true leaves at once,
    // while memory zero counts down.
    CHECK(recognise_run({0x4A79, 0x0004, 0x0000, 0x56C8, 0xFFF8}, run));
    cpu = CpuState{};
    cpu.d[0] = 5;
    memory.put16(0x40000, 1);
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
    memory.put16(0x40000, 0);
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    cpu.d[0] = 0;
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
}

// A branch to itself is a wait with nothing to read: the work is in its
// interrupts. A conditional branch to itself is not.
void a_branch_to_itself_is_a_wait() {
    IdleRun run{};
    CHECK(recognise_run({0x60FE}, run));
    CHECK_EQ(run.count, 1u);
    CHECK(!run.reads);
    CHECK(run.delay);
    TurnMemory memory;
    CpuState cpu{};
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    CHECK(recognise_run({0x6000, 0xFFFE}, run));
    CHECK_EQ(run.count, 1u);
    CHECK(!run_recognised({0x67FE}));
}

// The branch back is a long one, which only a 68020 decodes.
void long_branch_loops_wait_on_a_68020() {
    std::vector<u8> bytes(0x2000);
    u32 at = kAt;
    for (u16 word : {0x4A90u, 0x67FFu, 0xFFFFu, 0xFFFCu}) {
        bytes[at++] = static_cast<u8>(word >> 8);
        bytes[at++] = static_cast<u8>(word);
    }
    const GuestMemory memory{bytes.data(), static_cast<u32>(bytes.size())};
    IdleRun run{};
    CHECK(idle_run_at(memory, kAt, kNoMask, run, CpuModel::M68020));
    CHECK_EQ(run.count, 2u);
    CHECK_EQ(run.end, kAt + 8);
    IdleRun other{};
    CHECK(!idle_run_at(memory, kAt, kNoMask, other));
    Insn test{};
    Insn branch{};
    CHECK(decode(memory, kAt, test, CpuModel::M68020));
    CHECK(decode(memory, kAt + 2, branch, CpuModel::M68020));
    IdleLoop loop{};
    CHECK(idle_loop_of(kAt, test, branch, kAt + 2, loop));
}

void a_turn_whose_reads_are_not_plain_has_no_known_outcome() {
    TurnMemory memory;
    CpuState cpu{};
    IdleRun run{};
    // move.w 1(a0),d0; tst.w d0; beq.s back: an odd word would fault
    CHECK(recognise_run({0x3028, 0x0001, 0x4A40, 0x67F8}, run));
    cpu.a[0] = 0x40000;
    CHECK(memory.turn(run, cpu) == IdleTurn::Unknown);
    cpu.a[0] = 0x3FFFF;
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    // tst.w $dff01e.l; beq.s back: the hardware is not read here
    CHECK(recognise_run({0x4A79, 0x00DF, 0xF01E, 0x67F8}, run));
    CHECK(memory.turn(run, cpu) == IdleTurn::Unknown);
}


// Code for a loop that calls a subroutine, at kAt and kSub, with memory from
// 0x40000 on, a stack below 0x48000 and hardware from 0xA00000 on, whose
// one byte at 0xBFE001 reads as hardware; reads of other hardware fail.
struct CallRig {
    std::vector<u8> bytes = std::vector<u8>(0x50000);
    u32 hardware = 0xFF;
    u32 hardware_reads = 0;

    void put(u32 at, std::initializer_list<u16> words) {
        for (u16 word : words) {
            bytes[at++] = static_cast<u8>(word >> 8);
            bytes[at++] = static_cast<u8>(word);
        }
    }

    void put16(u32 at, u32 v) {
        bytes[at] = static_cast<u8>(v >> 8);
        bytes[at + 1] = static_cast<u8>(v);
    }

    GuestMemory memory() { return GuestMemory{bytes.data(), static_cast<u32>(bytes.size())}; }

    bool loop_at(u32& end) { return idle_call_loop_at(memory(), kAt, kNoMask, end); }

    IdleTurn turn(const CpuState& cpu) {
        const GuestMemory mem = memory();
        return idle_call_turn(mem, cpu, kNoMask, [this](u32 address, u32 size, u32& value) {
            if (address == 0xBFE001 && size == 1) {
                ++hardware_reads;
                value = hardware;
                return true;
            }
            if (address + size > bytes.size()) {
                return false;
            }
            value = 0;
            for (u32 i = 0; i < size; ++i) {
                value = value << 8 | bytes[address + i];
            }
            return true;
        });
    }
};

constexpr u32 kSub = 0x1800;

// Arte's frame wait: the loop calls, through a table, a routine that saves
// every register, looks at the joystick's fire button and gives them back,
// then compares the frame counter an interrupt moves on with the one it
// waits for.
void arte_frame_wait(CallRig& rig) {
    rig.put(kAt, {
        0x206D, 0x0008,          // movea.l 8(a5),a0
        0x2068, 0x0004,          // movea.l 4(a0),a0
        0x4E90,                  // jsr (a0)
        0x206D, 0x0008,          // movea.l 8(a5),a0
        0x3028, 0x000C,          // move.w 12(a0),d0
        0xB068, 0x0010,          // cmp.w 16(a0),d0
        0x65E8,                  // bcs.s back
    });
    rig.put(kSub, {
        0x48E7, 0xFFFE,          // movem.l d0-a6,-(sp)
        0x4BF9, 0x0004, 0x2000,  // lea $42000,a5
        0x286D, 0x000C,          // movea.l 12(a5),a4
        0x4EAC, 0xFFF4,          // jsr -12(a4)
        0x4CDF, 0x7FFF,          // movem.l (sp)+,d0-a6
        0x4E75,                  // rts
    });
    // The jump table entry -12(a4): jmp to the button test.
    rig.put(0x1900 - 12, {0x4EF9, 0x0000, 0x1A00});
    rig.put(0x1A00, {
        0x0839, 0x0007, 0x00BF, 0xE001,  // btst #7,$bfe001
        0x6602,                          // bne.s out
        0x7001,                          // moveq #1,d0 (the debugger, here)
        0x4E75,                          // out: rts
    });
    // The table at 8(a5): its entry at 4 is the routine; the counters at
    // 12 and 16 of the same block.
    rig.put(0x41008, {0x0004, 0x1100});
    rig.put(0x41104, {0x0000, kSub});
    rig.put(0x4110C, {0x0005, 0x0000, 0x0008});
    rig.put(0x4200C, {0x0000, 0x1900});
}

void a_loop_that_calls_a_routine_is_a_wait() {
    CallRig rig;
    arte_frame_wait(rig);
    u32 end = 0;
    CHECK(rig.loop_at(end));
    CHECK_EQ(end, kAt + 24);
    CpuState cpu{};
    cpu.pc = kAt;
    cpu.a[5] = 0x41000;
    cpu.a[7] = 0x48000;
    cpu.d[0] = 5;
    cpu.a[0] = 0x41100;
    cpu.sr = 0x2009;  // N and C, as cmp.w 8,5 leaves them
    // The button is up and the counter short of the mark: round again.
    CHECK(rig.turn(cpu) == IdleTurn::Round);
    CHECK_EQ(rig.hardware_reads, 1u);
    // Nothing is stored: the pushes stay in the turn.
    CHECK_EQ(rig.bytes[0x48000 - 4], 0u);
    // The counter reaches the mark: the loop leaves.
    rig.put16(0x4110C, 8);
    CHECK(rig.turn(cpu) == IdleTurn::Unknown);
    rig.put16(0x4110C, 5);
    // The button is held: the routine changes D0, which its pop restores,
    // but its own path differs; the turn still comes round the same.
    rig.hardware = 0x7F;
    CHECK(rig.turn(cpu) == IdleTurn::Round);
}

// Arte's vector part: between frames the loop asks a routine for a buffer
// ready to draw, then calls the button test through a routine that saves
// A5 on the stack and adds nothing else.
void arte_buffer_wait(CallRig& rig) {
    arte_frame_wait(rig);
    rig.put(kAt, {
        0x6100, 0x0BFE,          // bsr.w $1c00
        0x206D, 0x0018,          // movea.l 24(a5),a0
        0x2068, 0x0004,          // movea.l 4(a0),a0
        0x4E90,                  // jsr (a0)
        0x206D, 0x0018,          // movea.l 24(a5),a0
        0x3028, 0x000C,          // move.w 12(a0),d0
        0xB068, 0x000E,          // cmp.w 14(a0),d0
        0x65E4,                  // bcs.s back
    });
    rig.put(0x1C00, {
        0x7001,                  // moveq #1,d0
        0x6100, 0x00FC,          // bsr.w $1d00
        0x2008,                  // move.l a0,d0
        0x6706,                  // beq.s out
        0x33C0, 0x0004, 0x3000,  // move.w d0,$43000 (draws)
        0x4E75,                  // out: rts
    });
    rig.put(0x1D00, {
        0x41F9, 0x0004, 0x3100,  // lea $43100,a0
        0xB028, 0xFFFB,          // cmp.b -5(a0),d0
        0x6702,                  // beq.s found
        0x91C8,                  // suba.l a0,a0
        0x4E75,                  // found: rts
    });
    rig.put(0x1E00, {
        0x2F0D,                  // move.l a5,-(sp)
        0x4BF9, 0x0004, 0x4000,  // lea $44000,a5
        0x286D, 0x0018,          // movea.l 24(a5),a4
        0x4EAC, 0xFFF4,          // jsr -12(a4)
        0x2A5F,                  // movea.l (sp)+,a5
        0x4E75,                  // rts
    });
    rig.put(0x41018, {0x0004, 0x1100});
    rig.put(0x41104, {0x0000, 0x1E00});
    rig.put(0x4110C, {0x0005, 0x0008});
    rig.put(0x44018, {0x0000, 0x1900});
    rig.bytes[0x430FB] = 2;  // the buffer is not ready
}

void a_loop_that_looks_for_work_between_frames_is_a_wait() {
    CallRig rig;
    arte_buffer_wait(rig);
    u32 end = 0;
    CHECK(rig.loop_at(end));
    CHECK_EQ(end, kAt + 28);
    CpuState cpu{};
    cpu.pc = kAt;
    cpu.a[5] = 0x41000;
    cpu.a[7] = 0x48000;
    cpu.a[4] = 0x1900;
    cpu.d[0] = 5;
    cpu.a[0] = 0x41100;
    cpu.sr = 0x2009;
    CHECK(rig.turn(cpu) == IdleTurn::Round);
    CHECK_EQ(rig.hardware_reads, 1u);
    CHECK_EQ(rig.bytes[0x48000 - 4], 0u);
    // A ready buffer: the routine draws, which a turn cannot.
    rig.bytes[0x430FB] = 1;
    CHECK(rig.turn(cpu) == IdleTurn::Unknown);
    rig.bytes[0x430FB] = 2;
    // The frame counter reaches the mark.
    rig.put16(0x4110C, 8);
    CHECK(rig.turn(cpu) == IdleTurn::Unknown);
    rig.put16(0x4110C, 5);
    // A4 as the loop found it differs from what the turn leaves there.
    cpu.a[4] = 0;
    CHECK(rig.turn(cpu) == IdleTurn::Unknown);
}

void a_turn_that_ends_with_other_registers_is_no_wait() {
    CallRig rig;
    arte_frame_wait(rig);
    CpuState cpu{};
    cpu.pc = kAt;
    cpu.a[5] = 0x41000;
    cpu.a[7] = 0x48000;
    cpu.a[0] = 0x41100;
    cpu.sr = 0x2009;
    // D0 comes back as the counter, not as it was.
    cpu.d[0] = 7;
    CHECK(rig.turn(cpu) == IdleTurn::Unknown);
    // The flags the compare leaves differ from those the turn started with.
    cpu.d[0] = 5;
    cpu.sr = 0x2000;
    CHECK(rig.turn(cpu) == IdleTurn::Unknown);
}

void a_routine_that_stores_is_no_wait() {
    CallRig rig;
    arte_frame_wait(rig);
    // The routine counts its calls in memory.
    rig.put(0x1A00, {0x5279, 0x0004, 0x3000, 0x4E75});  // addq.w #1,$43000; rts
    CpuState cpu{};
    cpu.pc = kAt;
    cpu.a[5] = 0x41000;
    cpu.a[7] = 0x48000;
    cpu.d[0] = 5;
    cpu.a[0] = 0x41100;
    cpu.sr = 0x2009;
    CHECK(rig.turn(cpu) == IdleTurn::Unknown);
    // A routine that does not give back the stack it took.
    rig.put(0x1A00, {0x2F00, 0x4E75});  // move.l d0,-(sp); rts
    CHECK(rig.turn(cpu) == IdleTurn::Unknown);
}

void loops_without_a_call_or_a_way_back_are_not_call_waits() {
    CallRig rig;
    u32 end = 0;
    // tst.w $40000; beq.s back: no call, a wait of its own kind.
    rig.put(kAt, {0x4A79, 0x0004, 0x0000, 0x67F8});
    CHECK(!rig.loop_at(end));
    // bsr; rts: no branch back.
    rig.put(kAt, {0x6100, 0x0100, 0x4E75});
    CHECK(!rig.loop_at(end));
    // bsr; addq.l #1,$40000; bra back: a store in the loop's own code.
    rig.put(kAt, {0x6100, 0x0100, 0x52B9, 0x0004, 0x0000, 0x60F4});
    CHECK(!rig.loop_at(end));
    // bsr; bra back.
    rig.put(kAt, {0x6100, 0x0100, 0x60FA});
    CHECK(rig.loop_at(end));
    CHECK_EQ(end, kAt + 6);
}


// The bits of a beam read a longer loop looks at.
u32 run_bits(std::initializer_list<u16> words) {
    IdleRun run{};
    CHECK(recognise_run(words, run));
    return idle_run_bits(run, [](const Insn&, u32, const Ea& ea, u32) {
        return ea.mode == Mode::AbsL && (ea.value & ~1u) == 0xDFF004;
    });
}

void a_longer_loop_looks_at_the_bits_it_keeps_of_its_read() {
    // Arte: move.l $dff004,d0; andi.l #$fff80,d0; cmp.l #$b000,d0; bne back
    CHECK_EQ(run_bits({0x2039, 0x00DF, 0xF004, 0x0280, 0x000F, 0xFF80, 0xB0BC, 0x0000, 0xB000,
                       0x66EC}),
             0xFFF80u);
    // move.w $dff004,d0; cmp.w #$c800,d0; bne back: the whole word.
    CHECK_EQ(run_bits({0x3039, 0x00DF, 0xF004, 0xB07C, 0xC800, 0x66F4}), 0xFFFFu);
    // move.l $dff004,d0; andi.l #$1ff00,d0; ori.l #$ff,d0; cmp.l #$c8ff,d0; bne back
    CHECK_EQ(run_bits({0x2039, 0x00DF, 0xF004, 0x0280, 0x0001, 0xFF00, 0x0080, 0x0000, 0x00FF,
                       0xB0BC, 0x0000, 0xC8FF, 0x66E6}),
             0x1FF00u);
    // move.l $dff004,d0; andi.l #$1ff00,d0; addq.l #1,d0; cmp.l #$c801,d0; bne back: a
    // sum carries, but only the bits the mask kept go in.
    CHECK_EQ(run_bits({0x2039, 0x00DF, 0xF004, 0x0280, 0x0001, 0xFF00, 0x5280, 0xB0BC, 0x0000,
                       0xC801, 0x66EA}),
             0x1FF00u);
    // move.l $dff004,d0; btst #8,d0; beq back: one bit.
    CHECK_EQ(run_bits({0x2039, 0x00DF, 0xF004, 0x0800, 0x0008, 0x67F4}), 0x100u);
    // move.l $dff004,d0; moveq #0,d0; tst.l d0; beq back: the value is
    // dropped, and no bit of it counts.
    CHECK_EQ(run_bits({0x2039, 0x00DF, 0xF004, 0x7000, 0x4A80, 0x67F4}), 0u);
    // move.l $dff004,d0; add.l d0,d0; cmp.l ...: all of it.
    CHECK_EQ(run_bits({0x2039, 0x00DF, 0xF004, 0xD080, 0xB0BC, 0x0000, 0xB000, 0x66F0}), ~0u);
}

void a_beam_line_wait_by_rotating_is_a_wait() {
    IdleRun run{};
    // move.l $dff004,d0; ror.l #8,d0; cmpi.w #240,d0; bne.s back
    CHECK(recognise_run({0x2039, 0x00DF, 0xF004, 0xE098, 0x0C40, 0x00F0, 0x66F2}, run));
    CHECK_EQ(run.count, 4u);
    CHECK_EQ(run.end, kAt + 14);
    CHECK(run.reads);
    CHECK_EQ(run_bits({0x2039, 0x00DF, 0xF004, 0xE098, 0x0C40, 0x00F0, 0x66F2}),
             0x00FFFF00u);
    TurnMemory memory;
    memory.hardware_readable = true;
    memory.hardware_at = 0xDFF004;
    CpuState cpu{};
    // The horizontal position, value bits 0 to 7, does not matter.
    memory.hardware_value = (239 << 8) | 0x12;
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    memory.hardware_value = (239 << 8) | 0xE3;
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    memory.hardware_value = (240 << 8) | 0x12;
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
    memory.hardware_value = (240 << 8) | 0xFF;
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
}

void a_beam_line_wait_by_shifting_and_masking_is_a_wait() {
    // move.l $dff004,d0; lsr.l #8,d0; andi.w #$1ff,d0; cmpi.w #240,d0; bne.s back
    const std::initializer_list<u16> kWords = {
        0x2039, 0x00DF, 0xF004, 0xE088, 0x0240, 0x01FF, 0x0C40, 0x00F0, 0x66EE};
    IdleRun run{};
    CHECK(recognise_run(kWords, run));
    CHECK_EQ(run.count, 5u);
    CHECK_EQ(run.end, kAt + 18);
    CHECK_EQ(run_bits(kWords), 0x0001FF00u);
    TurnMemory memory;
    memory.hardware_readable = true;
    memory.hardware_at = 0xDFF004;
    CpuState cpu{};
    memory.hardware_value = (239 << 8) | 0x55;
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    memory.hardware_value = (240 << 8) | 0xAA;
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
}

void other_rotating_waits_keep_their_read_bits() {
    // move.l $dff004,d0; swap d0; cmpi.w #$1234,d0; bne.s back:
    // the low word compared holds value bits 16 to 31.
    CHECK_EQ(run_bits({0x2039, 0x00DF, 0xF004, 0x4840, 0x0C40, 0x1234, 0x66F2}),
             0xFFFF0000u);
    // move.l $dff004,d0; rol.l #8,d0; cmpi.w #$1234,d0; bne.s back:
    // the low word holds value bits 24 to 31 and 0 to 7.
    CHECK_EQ(run_bits({0x2039, 0x00DF, 0xF004, 0xE198, 0x0C40, 0x1234, 0x66F2}),
             0xFF0000FFu);
    // move.l $dff004,d0; lsl.l #8,d0; cmpi.w #$1200,d0; bne.s back:
    // the low word holds value bits 0 to 7 in its high byte.
    CHECK_EQ(run_bits({0x2039, 0x00DF, 0xF004, 0xE188, 0x0C40, 0x1200, 0x66F2}),
             0x000000FFu);
}

void a_logical_shift_wait_keeps_the_shifted_out_bit_for_its_branch() {
    // move.l $dff004,d0; lsr.l #1,d0; bcc.s back: C is value bit 0.
    CHECK_EQ(run_bits({0x2039, 0x00DF, 0xF004, 0xE288, 0x64F6}), ~0u);
    IdleRun run{};
    CHECK(recognise_run({0x2039, 0x00DF, 0xF004, 0xE288, 0x64F6}, run));
    TurnMemory memory;
    memory.hardware_readable = true;
    memory.hardware_at = 0xDFF004;
    CpuState cpu{};
    memory.hardware_value = 0x12345678;
    CHECK(memory.turn(run, cpu) == IdleTurn::Round);
    memory.hardware_value = 0x12345679;
    CHECK(memory.turn(run, cpu) == IdleTurn::Leaves);
}

struct ShiftCase {
    u16 opcode;
    u32 bytes;
    u32 value;
    u32 result;
    u32 ccr;
};

std::vector<u16> shift_result_loop(u16 move, u16 shift, u32 bytes, u32 result) {
    std::vector<u16> words{move, 0x0004, 0x0000, shift};
    if (bytes == 4) {
        words.insert(words.end(), {0x0C80, static_cast<u16>(result >> 16),
                                   static_cast<u16>(result)});
    } else {
        words.insert(words.end(), {static_cast<u16>(bytes == 2 ? 0x0C40 : 0x0C00),
                                   static_cast<u16>(result)});
    }
    return with_back(words, kCondNe);
}

void a_shift_turn_gives_the_68000_result_and_flags() {
    constexpr ShiftCase kCases[] = {
        {0xE108, 1, 0x81, 0x00, 0x5},       // lsl.b #8,d0
        {0xE008, 1, 0x80, 0x00, 0x5},       // lsr.b #8,d0
        {0xE000, 1, 0x80, 0xFF, 0x9},       // asr.b #8,d0
        {0xE100, 1, 0x80, 0x00, 0x6},       // asl.b #8,d0: V set, C clear
        {0xE118, 1, 0x81, 0x81, 0x9},       // rol.b #8,d0
        {0xE018, 1, 0x01, 0x01, 0x0},       // ror.b #8,d0
        {0xE348, 2, 0x8001, 0x0002, 0x1},   // lsl.w #1,d0
        {0xE248, 2, 0x8001, 0x4000, 0x1},   // lsr.w #1,d0
        {0xE240, 2, 0x8001, 0xC000, 0x9},   // asr.w #1,d0
        {0xE340, 2, 0x4000, 0x8000, 0xA},   // asl.w #1,d0: V set
        {0xE340, 2, 0x0001, 0x0002, 0x0},   // asl.w #1,d0: V clear
        {0xE358, 2, 0x8001, 0x0003, 0x1},   // rol.w #1,d0
        {0xE258, 2, 0x8001, 0xC000, 0x9},   // ror.w #1,d0
        {0xE748, 2, 0x2001, 0x0008, 0x1},   // lsl.w #3,d0
        {0xE388, 4, 0x80000001, 0x00000002, 0x1},  // lsl.l #1,d0
        {0xE288, 4, 0x80000001, 0x40000000, 0x1},  // lsr.l #1,d0
        {0xE280, 4, 0x80000001, 0xC0000000, 0x9},  // asr.l #1,d0
        {0xE380, 4, 0x40000000, 0x80000000, 0xA},  // asl.l #1,d0: V set
        {0xE398, 4, 0x80000001, 0x00000003, 0x1},  // rol.l #1,d0
        {0xE298, 4, 0x80000001, 0xC0000000, 0x9},  // ror.l #1,d0
    };
    const struct {
        u32 bit;
        u32 cond;
    } kFlags[] = {
        {1, 5},   // C: bcs
        {2, 9},   // V: bvs
        {4, 7},   // Z: beq
        {8, 11},  // N: bmi
    };
    for (const ShiftCase& c : kCases) {
        const u16 move = c.bytes == 1 ? 0x1039 : c.bytes == 2 ? 0x3039 : 0x2039;
        TurnMemory memory;
        if (c.bytes == 1) {
            memory.put8(0x40000, c.value);
        } else if (c.bytes == 2) {
            memory.put16(0x40000, c.value);
        } else {
            memory.put32(0x40000, c.value);
        }
        CpuState cpu{};
        const IdleRun result_run =
            recognised_run_of(shift_result_loop(move, c.opcode, c.bytes, c.result));
        CHECK(memory.turn(result_run, cpu) == IdleTurn::Leaves);
        for (const auto& flag : kFlags) {
            const IdleRun flag_run = recognised_run_of(
                with_back({move, 0x0004, 0x0000, c.opcode}, flag.cond));
            const bool round = memory.turn(flag_run, cpu) == IdleTurn::Round;
            CHECK_EQ(round, (c.ccr & flag.bit) != 0);
        }
    }
}

void a_swap_turn_gives_the_68000_result_and_flags() {
    const struct {
        u32 value;
        u32 result;
        u32 ccr;
    } kCases[] = {
        {0x12345678u, 0x56781234u, 0x0},
        {0x00000000u, 0x00000000u, 0x4},
        {0x00008000u, 0x80000000u, 0x8},
        {0x80000000u, 0x00008000u, 0x0},
    };
    const struct {
        u32 bit;
        u32 cond;
    } kFlags[] = {
        {1, 5},
        {2, 9},
        {4, 7},
        {8, 11},
    };
    for (const auto& c : kCases) {
        TurnMemory memory;
        memory.put32(0x40000, c.value);
        CpuState cpu{};
        // move.l $40000.l,d0; swap d0; cmpi.l #result,d0; bne.s back
        const IdleRun result_run = recognised_run_of(with_back(
            {0x2039, 0x0004, 0x0000, 0x4840, 0x0C80, static_cast<u16>(c.result >> 16),
             static_cast<u16>(c.result)},
            kCondNe));
        CHECK(memory.turn(result_run, cpu) == IdleTurn::Leaves);
        for (const auto& flag : kFlags) {
            // move.l $40000.l,d0; swap d0; b<cond>.s back
            const IdleRun flag_run = recognised_run_of(
                with_back({0x2039, 0x0004, 0x0000, 0x4840}, flag.cond));
            const bool round = memory.turn(flag_run, cpu) == IdleTurn::Round;
            CHECK_EQ(round, (c.ccr & flag.bit) != 0);
        }
    }
}

void a_narrow_shift_leaves_the_other_bytes_of_the_register_alone() {
    TurnMemory memory;
    memory.put8(0x40000, 0x81);
    CpuState cpu{};
    // move.w #$5600,d0; move.b $40000.l,d0; lsl.b #1,d0; cmpi.w #$5602,d0;
    // bne.s back
    const IdleRun one = recognised_run_of(with_back(
        {0x303C, 0x5600, 0x1039, 0x0004, 0x0000, 0xE308, 0x0C40, 0x5602}, kCondNe));
    CHECK(memory.turn(one, cpu) == IdleTurn::Leaves);
    // move.w #$5600,d0; move.b $40000.l,d0; lsl.b #8,d0; cmpi.w #$5600,d0;
    // bne.s back
    const IdleRun eight = recognised_run_of(with_back(
        {0x303C, 0x5600, 0x1039, 0x0004, 0x0000, 0xE108, 0x0C40, 0x5600}, kCondNe));
    CHECK(memory.turn(eight, cpu) == IdleTurn::Leaves);
}

void longer_waits_with_shifts_take_their_68000_cycles() {
    IdleRun run{};
    // move.l $40000.l,d0: 20; ror.l #8,d0: 24; cmpi.w #240,d0: 8; bne.s: 10.
    CHECK(recognise_run({0x2039, 0x0004, 0x0000, 0xE098, 0x0C40, 0x00F0, 0x66F2}, run));
    CHECK_EQ(idle_run_turn_cycles(run), 62u);
    // move.w $40000.l,d0: 16; lsl.w #3,d0: 12; cmpi.w #1,d0: 8; bne.s: 10.
    CHECK(recognise_run({0x3039, 0x0004, 0x0000, 0xE748, 0x0C40, 0x0001, 0x66F2}, run));
    CHECK_EQ(idle_run_turn_cycles(run), 46u);
    // move.l $40000.l,d0: 20; swap d0: 4; cmpi.w #1,d0: 8; bne.s: 10.
    CHECK(recognise_run({0x2039, 0x0004, 0x0000, 0x4840, 0x0C40, 0x0001, 0x66F2}, run));
    CHECK_EQ(idle_run_turn_cycles(run), 42u);
}

void a_wait_looks_at_the_bits_its_test_reads() {
    IdleLoop loop{};
    CpuState cpu{};
    // btst #6,(a4); bne back
    CHECK(recognise({0x0814, 0x0006, 0x66FA}, loop));
    CHECK_EQ(idle_loop_bits(loop, cpu), 0x40u);
    // cmpi.w #2,$40000.l; bmi.s back
    CHECK(recognise({0x0C79, 0x0002, 0x0004, 0x0000, 0x6BF6}, loop));
    CHECK_EQ(idle_loop_bits(loop, cpu), 0xFFFFu);
}
}  // namespace

int main() {
    a_beam_line_wait_by_rotating_is_a_wait();
    a_beam_line_wait_by_shifting_and_masking_is_a_wait();
    other_rotating_waits_keep_their_read_bits();
    a_logical_shift_wait_keeps_the_shifted_out_bit_for_its_branch();
    a_shift_turn_gives_the_68000_result_and_flags();
    a_swap_turn_gives_the_68000_result_and_flags();
    a_narrow_shift_leaves_the_other_bytes_of_the_register_alone();
    longer_waits_with_shifts_take_their_68000_cycles();
    a_longer_loop_looks_at_the_bits_it_keeps_of_its_read();
    a_wait_looks_at_the_bits_its_test_reads();
    a_loop_that_calls_a_routine_is_a_wait();
    a_loop_that_looks_for_work_between_frames_is_a_wait();
    a_turn_that_ends_with_other_registers_is_no_wait();
    a_routine_that_stores_is_no_wait();
    loops_without_a_call_or_a_way_back_are_not_call_waits();
    a_loop_over_two_tests_is_a_wait();
    a_longer_loop_that_reads_pc_relative_memory_is_a_wait();
    a_loop_that_stores_constants_and_reads_counters_is_a_wait();
    a_loop_sets_the_flags_its_branches_look_at();
    a_bit_test_leaves_the_other_flags();
    loops_that_carry_or_change_more_are_not_long_waits();
    a_counted_wait_is_a_longer_wait();
    a_counted_wait_turn_takes_its_68000_cycles();
    a_counted_wait_turn_takes_its_68020_cycles();
    a_delay_loop_is_a_longer_wait();
    a_dbcc_closed_wait_is_a_longer_wait();
    a_dbcc_turn_counts_its_word_down();
    a_branch_to_itself_is_a_wait();
    long_branch_loops_wait_on_a_68020();
    a_turn_whose_reads_are_not_plain_has_no_known_outcome();
    a_compare_with_an_immediate_is_a_wait();
    a_wait_for_a_beam_line_is_a_wait();
    a_compare_with_a_register_reads_its_source();
    a_test_for_zero_is_a_wait();
    a_bit_test_waits_only_for_equal_or_not();
    a_compare_sets_the_flags_of_a_subtraction();
    loops_that_do_more_are_not_waits();
    operands_are_worked_out_from_the_registers();
    pc_relative_compare_and_test_are_waits();
    pc_relative_immediate_operands_count_from_after_the_immediate();
    return check::finish("test_m68k_idle");
}
