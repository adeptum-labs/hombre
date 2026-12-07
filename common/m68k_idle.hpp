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

#pragma once

#include "m68k_cpu.hpp"
#include "m68k_decode.hpp"
#include "types.hpp"

// Loops that only wait: a program that polls the beam, a hardware port or a
// flag another task sets runs a test and a branch back to it until the test
// comes out differently. Such a loop is recognised from the two instructions
// alone, and its outcome can be worked out without running it.

namespace hombre::m68k {

// Whether a condition holds for a CCR nibble (C bit 0, V 1, Z 2, N 3).
constexpr bool cond_holds(u32 cond, u32 ccr) {
    const bool c = (ccr & 1) != 0;
    const bool v = (ccr & 2) != 0;
    const bool z = (ccr & 4) != 0;
    const bool n = (ccr & 8) != 0;
    switch (cond) {
    case 0: return true;
    case 1: return false;
    case 2: return !c && !z;
    case 3: return c || z;
    case 4: return !c;
    case 5: return c;
    case 6: return !z;
    case 7: return z;
    case 8: return !v;
    case 9: return v;
    case 10: return !n;
    case 11: return n;
    case 12: return n == v;
    case 13: return n != v;
    case 14: return !z && n == v;
    default: return z || n != v;
    }
}

// A loop that only waits: a block of one test and a Bcc back to the test,
// which changes nothing but the condition codes.
struct IdleLoop {
    u32 pc;      // the test's address, the block's start
    Insn test;
    u8 cond;     // the Bcc's condition, 2 to 15
};

// One operand of the test, worked out with the registers: a value (an
// immediate or a register), or the address of the memory it reads.
struct IdleOperand {
    bool memory;
    u32 value;   // the value, or the address under the mask
};

namespace detail {

// The modes a waiting test may read memory through: those that leave every
// register as it is and need no index.
inline bool idle_memory(Mode mode) {
    return mode == Mode::AbsW || mode == Mode::AbsL || mode == Mode::AnInd ||
           mode == Mode::AnDisp;
}

inline bool idle_data(Mode mode) {
    return mode == Mode::Dn || idle_memory(mode);
}

inline bool idle_test(const Insn& test, u32 cond) {
    switch (test.op) {
    case Op::CMP:
        return test.dst.mode == Mode::Dn &&
               (idle_data(test.src.mode) || test.src.mode == Mode::Imm ||
                (test.src.mode == Mode::An && test.size != Size::Byte));
    case Op::CMPI:
        return test.src.mode == Mode::Imm && idle_data(test.dst.mode);
    case Op::TST:
        return idle_data(test.dst.mode);
    case Op::BTST:
        // BTST sets Z alone: only NE and EQ look at nothing else.
        return (test.src.mode == Mode::Imm || test.src.mode == Mode::Dn) &&
               idle_data(test.dst.mode) && (cond == 6 || cond == 7);
    default:
        return false;
    }
}

inline bool idle_operand(const Ea& ea, Size size, const CpuState& cpu, u32 address_mask,
                         IdleOperand& out) {
    switch (ea.mode) {
    case Mode::Dn: out = {false, cpu.d[ea.reg]}; return true;
    case Mode::An: out = {false, cpu.a[ea.reg]}; return true;
    case Mode::Imm: out = {false, ea.value}; return true;
    case Mode::None: out = {false, 0}; return true;
    case Mode::AbsW:
    case Mode::AbsL: out = {true, ea.value & address_mask}; break;
    case Mode::AnInd: out = {true, cpu.a[ea.reg] & address_mask}; break;
    case Mode::AnDisp: out = {true, (cpu.a[ea.reg] + ea.value) & address_mask}; break;
    default: return false;
    }
    // An odd word or long would fault rather than wait.
    return size == Size::Byte || (out.value & 1) == 0;
}

}

// Whether test, at pc, and branch, at branch_at right after it, make a loop
// that only waits, which out then describes.
inline bool idle_loop_of(u32 pc, const Insn& test, const Insn& branch, u32 branch_at,
                         IdleLoop& out) {
    if (branch.op != Op::Bcc || branch.cond < 2 || branch_at + 2 + branch.dst.value != pc ||
        branch_at != pc + 2u * test.words || !detail::idle_test(test, branch.cond)) {
        return false;
    }
    out = IdleLoop{pc, test, branch.cond};
    return true;
}

// The test's operands with the registers as cpu has them; false when a word
// or long it reads is at an odd address.
inline bool idle_operands(const IdleLoop& loop, const CpuState& cpu, u32 address_mask,
                          IdleOperand& src, IdleOperand& dst) {
    return detail::idle_operand(loop.test.src, loop.test.size, cpu, address_mask, src) &&
           detail::idle_operand(loop.test.dst, loop.test.size, cpu, address_mask, dst);
}

// The bytes of an operand the test reads.
inline u32 idle_read_bytes(const IdleLoop& loop) {
    switch (loop.test.size) {
    case Size::Byte: return 1;
    case Size::Word: return 2;
    default: return 4;
    }
}

// Whether the loop goes round again when the test's operands have the values
// src and dst; TST looks at dst alone.
inline bool idle_loop_keeps(const IdleLoop& loop, u32 src, u32 dst) {
    if (loop.test.op == Op::BTST) {
        const u32 bits = loop.test.dst.mode == Mode::Dn ? 32 : 8;
        const bool z = ((dst >> (src % bits)) & 1) == 0;
        return cond_holds(loop.cond, z ? 4 : 0);
    }
    const u32 bytes = idle_read_bytes(loop);
    const u32 mask = bytes == 4 ? ~0u : (1u << (bytes * 8)) - 1;
    const u32 msb = 1u << (bytes * 8 - 1);
    const u32 d = dst & mask;
    if (loop.test.op == Op::TST) {
        const u32 ccr = ((d & msb) != 0 ? 8u : 0u) | (d == 0 ? 4u : 0u);
        return cond_holds(loop.cond, ccr);
    }
    const u32 s = src & mask;
    const u32 result = (d - s) & mask;
    const bool c = s > d;
    const bool v = ((d ^ s) & (d ^ result) & msb) != 0;
    const bool n = (result & msb) != 0;
    const bool z = result == 0;
    const u32 ccr = (n ? 8u : 0u) | (z ? 4u : 0u) | (v ? 2u : 0u) | (c ? 1u : 0u);
    return cond_holds(loop.cond, ccr);
}

}
