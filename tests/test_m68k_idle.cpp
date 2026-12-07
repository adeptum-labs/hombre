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

#include "m68k_decode.hpp"
#include "m68k_idle.hpp"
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
bool recognise(std::initializer_list<u16> words, IdleLoop& out) {
    std::vector<u8> bytes(0x2000);
    u32 at = kAt;
    for (u16 word : words) {
        bytes[at++] = static_cast<u8>(word >> 8);
        bytes[at++] = static_cast<u8>(word);
    }
    const GuestMemory memory{bytes.data(), static_cast<u32>(bytes.size())};
    Insn test{};
    Insn branch{};
    CHECK(decode(memory, kAt, test));
    const u32 branch_at = kAt + 2u * test.words;
    CHECK(decode(memory, branch_at, branch));
    return idle_loop_of(kAt, test, branch, branch_at, out);
}

bool recognised(std::initializer_list<u16> words) {
    IdleLoop loop{};
    return recognise(words, loop);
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

}  // namespace

int main() {
    a_compare_with_an_immediate_is_a_wait();
    a_wait_for_a_beam_line_is_a_wait();
    a_compare_with_a_register_reads_its_source();
    a_test_for_zero_is_a_wait();
    a_bit_test_waits_only_for_equal_or_not();
    a_compare_sets_the_flags_of_a_subtraction();
    loops_that_do_more_are_not_waits();
    operands_are_worked_out_from_the_registers();
    return check::finish("test_m68k_idle");
}
