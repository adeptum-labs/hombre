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
#include "m68k_timing.hpp"
#include "types.hpp"

// Loops that only wait: a program that polls the beam, a hardware port or a
// flag another task sets runs a test and a branch back to it until the test
// comes out differently. Such a loop is recognised from the two instructions
// alone, and its outcome can be worked out without running it. A longer loop
// may also work the value it reads over in data registers, with immediate
// shifts, rotates and SWAP among the instructions it uses. A word or long
// operand at an odd address keeps a loop from being recognised; a 68020 reads
// it, so there the refusal is only conservative.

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
           mode == Mode::AnDisp || mode == Mode::PcDisp;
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

// The address a PcDisp displacement counts from: the extension word that
// holds it, after the immediate of CMPI and BTST #n.
inline u32 pc_disp_at(const Insn& in, u32 pc) {
    if (in.op == Op::CMPI) {
        return pc + 2u + (in.size == Size::Long ? 4u : 2u);
    }
    if (in.op == Op::BTST && in.src.mode == Mode::Imm) {
        return pc + 4u;
    }
    return pc + 2u;
}

inline bool idle_operand(const Insn& in, u32 pc, const Ea& ea, const CpuState& cpu,
                         u32 address_mask, IdleOperand& out) {
    switch (ea.mode) {
    case Mode::Dn: out = {false, cpu.d[ea.reg]}; return true;
    case Mode::An: out = {false, cpu.a[ea.reg]}; return true;
    case Mode::Imm: out = {false, ea.value}; return true;
    case Mode::None: out = {false, 0}; return true;
    case Mode::AbsW:
    case Mode::AbsL: out = {true, ea.value & address_mask}; break;
    case Mode::AnInd: out = {true, cpu.a[ea.reg] & address_mask}; break;
    case Mode::AnDisp: out = {true, (cpu.a[ea.reg] + ea.value) & address_mask}; break;
    case Mode::PcDisp:
        out = {true, (pc_disp_at(in, pc) + ea.value) & address_mask};
        break;
    default: return false;
    }
    // An odd word or long would fault rather than wait.
    return in.size == Size::Byte || (out.value & 1) == 0;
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
    return detail::idle_operand(loop.test, loop.pc, loop.test.src, cpu, address_mask, src) &&
           detail::idle_operand(loop.test, loop.pc, loop.test.dst, cpu, address_mask, dst);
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

// What moves a carried counter on: the SUBQ or SUBI of the turn, or the
// closing DBcc.
enum class IdleCounterKind : u8 { Sub, Db };

// Longer loops that only wait: straight-line code from a first instruction up
// to a branch back to it, whose other branches all leave the loop. A turn
// reads memory, may overwrite data registers with what it worked out from
// that this turn, may shift or rotate a data register by an immediate count
// or swap its halves, and may write constant words to hardware registers the
// caller allows; it reads no register a turn before it wrote, except a
// counter that a SUBQ, SUBI or closing DBcc moves on. So a turn that goes
// round again with memory as it was leaves everything as the turn before it
// did, and it can be worked out without running it.
inline constexpr u32 kIdleRunInsns = 32;

struct IdleRun {
    u32 pc;           // the first instruction's address
    u32 end;          // the address right after the branch back
    u32 count;        // instructions, the branch back last
    bool reads;       // whether any instruction names memory
    bool delay = false;    // whether a turn reads no memory
    i32 counter = -1;      // data register carried between turns, -1 for none
    IdleCounterKind counter_kind = IdleCounterKind::Sub;
    u32 counter_step = 0;  // immediate subtracted each turn, 1 for a DBcc
    u32 counter_bytes = 0; // bytes of the counter: 1, 2 or 4
    u32 turn_cycles = 0;   // cycles of the processor's own table for a turn that goes
                           // round, 0 when none counter
    u64 turn_lanes = 0;  // lanes of a turn that goes round (m68k_lanes.hpp), 0 when not worked out
    Insn insns[kIdleRunInsns];
};

// What a turn of a longer loop does: go round again, leave the loop, or
// what it reads or stores cannot be worked out here.
enum class IdleTurn : u8 { Round, Leaves, Unknown };

namespace detail {

inline u32 run_bytes(Size size) {
    switch (size) {
    case Size::Byte: return 1;
    case Size::Word: return 2;
    case Size::Long: return 4;
    default: return 0;
    }
}

// The address of instruction i of a turn.
inline u32 run_insn_pc(const IdleRun& run, u32 i) {
    u32 at = run.pc;
    for (u32 k = 0; k < i; ++k) {
        at += 2u * run.insns[k].words;
    }
    return at;
}

// Whether an instruction reads its destination; MOVE, MOVEQ and CLR only
// write it.
inline bool run_reads_dst(const Insn& in) {
    return in.op != Op::MOVE && in.op != Op::MOVEQ && in.op != Op::CLR;
}

// The flags a condition looks at: C 1, V 2, Z 4, N 8.
constexpr u32 cond_flags(u32 cond) {
    switch (cond) {
    case 0:
    case 1: return 0;
    case 2:
    case 3: return 5;
    case 4:
    case 5: return 1;
    case 6:
    case 7: return 4;
    case 8:
    case 9: return 2;
    case 10:
    case 11: return 8;
    case 12:
    case 13: return 10;
    default: return 14;
    }
}

inline bool run_source(const Ea& ea, Size size) {
    return idle_data(ea.mode) || ea.mode == Mode::Imm || (ea.mode == Mode::An && size != Size::Byte);
}

// What one instruction of a longer loop does with the data registers and
// the flags. read and read_bytes: the register it reads and how much, the
// source's first, then the destination's; writes: the bytes it writes of
// dst's register; flags: those it sets. False for an instruction no longer
// loop may have: shifts and rotates with a register count, those of memory,
// ROXL and ROXR are refused, while immediate counts and SWAP are allowed.
struct RunUse {
    i32 read[2];
    u32 read_bytes[2];
    i32 write;
    u32 write_bytes;
    u32 flags;
};

inline bool run_use(const Insn& in, RunUse& use) {
    use = RunUse{{-1, -1}, {0, 0}, -1, 0, 15};
    const u32 bytes = run_bytes(in.size);
    const bool dst_dn = in.dst.mode == Mode::Dn;
    const auto read_src = [&](u32 n) {
        if (in.src.mode == Mode::Dn) {
            use.read[0] = in.src.reg;
            use.read_bytes[0] = n;
        }
    };
    const auto read_dst = [&](u32 n) {
        if (dst_dn) {
            use.read[1] = in.dst.reg;
            use.read_bytes[1] = n;
        }
    };
    const auto write_dst = [&](u32 n) {
        use.write = in.dst.reg;
        use.write_bytes = n;
    };
    switch (in.op) {
    case Op::NOP:
        use.flags = 0;
        return true;
    case Op::TST:
        read_dst(bytes);
        return idle_data(in.dst.mode);
    case Op::CMP:
        read_src(bytes);
        read_dst(bytes);
        return dst_dn && run_source(in.src, in.size);
    case Op::CMPI:
        read_dst(bytes);
        return in.src.mode == Mode::Imm && idle_data(in.dst.mode);
    case Op::BTST:
        // The bit number is taken modulo 8 or 32.
        read_src(1);
        read_dst(4);
        use.flags = 4;
        return (in.src.mode == Mode::Imm || in.src.mode == Mode::Dn) && idle_data(in.dst.mode);
    case Op::MOVE:
        if (dst_dn) {
            read_src(bytes);
            write_dst(bytes);
            return run_source(in.src, in.size);
        }
        // PcDisp only reads, so it is no place for the constant store.
        return in.size == Size::Word && in.src.mode == Mode::Imm &&
               idle_memory(in.dst.mode) && in.dst.mode != Mode::PcDisp;
    case Op::MOVEQ:
        write_dst(4);
        return dst_dn;
    case Op::CLR:
        write_dst(bytes);
        return dst_dn;
    case Op::ADD:
    case Op::SUB:
    case Op::AND:
    case Op::OR:
    case Op::EOR:
        read_src(bytes);
        read_dst(bytes);
        write_dst(bytes);
        return dst_dn && run_source(in.src, in.size);
    case Op::ADDI:
    case Op::SUBI:
    case Op::ANDI:
    case Op::ORI:
    case Op::EORI:
    case Op::ADDQ:
    case Op::SUBQ:
        read_dst(bytes);
        write_dst(bytes);
        return dst_dn && in.src.mode == Mode::Imm;
    case Op::ASL:
    case Op::ASR:
    case Op::LSL:
    case Op::LSR:
    case Op::ROL:
    case Op::ROR:
        read_dst(bytes);
        write_dst(bytes);
        return dst_dn && in.src.mode == Mode::Imm && in.src.value >= 1 && in.src.value <= 8;
    case Op::SWAP:
        read_dst(4);
        write_dst(4);
        return dst_dn;
    default:
        return false;
    }
}

// Whether no instruction of run but the one at owner reads or writes data
// register reg.
inline bool run_alone(const IdleRun& run, u32 reg, u32 owner) {
    for (u32 i = 0; i < run.count; ++i) {
        if (i == owner) {
            continue;
        }
        RunUse use{};
        (void)run_use(run.insns[i], use);
        if (use.write == static_cast<i32>(reg) || use.read[0] == static_cast<i32>(reg) ||
            use.read[1] == static_cast<i32>(reg)) {
            return false;
        }
    }
    return true;
}

// The address a memory operand of a turn names; false for no such operand.
// pc is the address of in.
inline bool run_address(const Insn& in, const Ea& ea, u32 pc, const CpuState& cpu,
                        u32 address_mask, u32& out) {
    switch (ea.mode) {
    case Mode::AbsW:
    case Mode::AbsL: out = ea.value & address_mask; return true;
    case Mode::AnInd: out = cpu.a[ea.reg] & address_mask; return true;
    case Mode::AnDisp: out = (cpu.a[ea.reg] + ea.value) & address_mask; return true;
    case Mode::PcDisp: out = (pc_disp_at(in, pc) + ea.value) & address_mask; return true;
    default: return false;
    }
}

inline u32 logic_ccr(u32 r, u32 msb) {
    return ((r & msb) != 0 ? 8u : 0u) | (r == 0 ? 4u : 0u);
}

inline u32 add_ccr(u32 d, u32 s, u32 r, u32 mask, u32 msb) {
    const bool c = u64{d} + s > mask;
    const bool v = (~(d ^ s) & (d ^ r) & msb) != 0;
    return logic_ccr(r, msb) | (v ? 2u : 0u) | (c ? 1u : 0u);
}

inline u32 sub_ccr(u32 d, u32 s, u32 r, u32 msb) {
    const bool c = s > d;
    const bool v = ((d ^ s) & (d ^ r) & msb) != 0;
    return logic_ccr(r, msb) | (v ? 2u : 0u) | (c ? 1u : 0u);
}

inline u32 rotl32(u32 value, u32 count) {
    count &= 31;
    return count == 0 ? value : (value << count) | (value >> (32 - count));
}

// One shift or rotate of a size-masked operand by an immediate count from 1
// to 8: out is the result, returns the CCR bits it sets without X.
inline u32 shift_ccr(Op op, u32 t, u32 count, u32 bytes, u32& out) {
    const u32 width = bytes * 8;
    const u32 mask = bytes == 4 ? ~0u : (1u << width) - 1;
    const u32 msb = 1u << (width - 1);
    u32 c = 0;
    u32 v = 0;
    switch (op) {
    case Op::LSL:
        out = static_cast<u32>(u64{t} << count) & mask;
        c = (t >> (width - count)) & 1;
        break;
    case Op::LSR:
        out = (t >> count) & mask;
        c = (t >> (count - 1)) & 1;
        break;
    case Op::ASR: {
        u64 x = t;
        if ((t & msb) != 0) {
            x |= ~u64{mask};
        }
        out = static_cast<u32>(x >> count) & mask;
        c = (t >> (count - 1)) & 1;
        break;
    }
    case Op::ASL: {
        out = static_cast<u32>(u64{t} << count) & mask;
        c = (t >> (width - count)) & 1;
        u32 sign = (t >> (width - 1)) & 1;
        for (u32 step = 1; step <= count; ++step) {
            const u32 next = step < width ? (t >> (width - 1 - step)) & 1 : 0;
            v |= (next != sign ? 2u : 0u);
            sign = next;
        }
        break;
    }
    case Op::ROL:
        out = ((t << count) | (t >> (width - count))) & mask;
        c = (t >> (width - count)) & 1;
        break;
    case Op::ROR:
        out = ((t >> count) | (t << (width - count))) & mask;
        c = (t >> (count - 1)) & 1;
        break;
    default:
        out = t;
        break;
    }
    return logic_ccr(out, msb) | v | c;
}

// Clock cycles on the 68000 an operand takes: byte or word, or long; false
// for an addressing mode the timing tables do not give.
inline bool run_ea_cycles(const Ea& ea, bool long_ea, u32& out) {
    switch (ea.mode) {
    case Mode::Dn:
    case Mode::An: out = 0; return true;
    case Mode::AnInd:
    case Mode::AnPost: out = long_ea ? 8 : 4; return true;
    case Mode::AnPre: out = long_ea ? 10 : 6; return true;
    case Mode::AnDisp:
    case Mode::AbsW:
    case Mode::PcDisp: out = long_ea ? 12 : 8; return true;
    case Mode::AbsL: out = long_ea ? 16 : 12; return true;
    case Mode::Imm: out = long_ea ? 8 : 4; return true;
    default: return false;
    }
}

}

// Clock cycles of one turn of run that goes round again; 0 when the 68000
// hand table cannot time it, which decides whether a turn can be timed at
// all. A 68020 turn is then charged the 68020 table's cycles, cache case.
// Exits (a Bcc that is not last) are not taken, and the closing branch or
// DBcc is.
inline u32 idle_run_turn_cycles(const IdleRun& run, CpuModel model = CpuModel::M68000) {
    u32 total = 0;
    const auto ea = [](const Ea& operand, Size size, u32& out) {
        return detail::run_ea_cycles(operand, size == Size::Long, out);
    };
    for (u32 i = 0; i < run.count; ++i) {
        const Insn& in = run.insns[i];
        const bool last = i + 1 == run.count;
        const bool long_size = in.size == Size::Long;
        u32 cycles = 0;
        u32 operand_cycles = 0;
        switch (in.op) {
        case Op::NOP:
        case Op::MOVEQ:
            cycles = 4;
            break;
        case Op::CLR:
            cycles = long_size ? 6 : 4;
            break;
        case Op::TST:
            if (!ea(in.dst, in.size, operand_cycles)) {
                return 0;
            }
            cycles = 4 + operand_cycles;
            break;
        case Op::MOVE:
            if (!ea(in.src, in.size, operand_cycles)) {
                return 0;
            }
            cycles = 4 + operand_cycles;
            if (!ea(in.dst, in.size, operand_cycles)) {
                return 0;
            }
            cycles += operand_cycles;
            break;
        case Op::CMP:
            if (!ea(in.src, in.size, operand_cycles)) {
                return 0;
            }
            cycles = (long_size ? 6 : 4) + operand_cycles;
            break;
        case Op::CMPI:
            if (in.dst.mode == Mode::Dn) {
                cycles = long_size ? 14 : 8;
            } else {
                if (!ea(in.dst, in.size, operand_cycles)) {
                    return 0;
                }
                cycles = (long_size ? 12 : 8) + operand_cycles;
            }
            break;
        case Op::ADD:
        case Op::SUB:
        case Op::AND:
        case Op::OR:
            if (!ea(in.src, in.size, operand_cycles)) {
                return 0;
            }
            cycles = (long_size ? 6 : 4) + operand_cycles;
            if (long_size && (in.src.mode == Mode::Dn || in.src.mode == Mode::An ||
                              in.src.mode == Mode::Imm)) {
                cycles += 2;
            }
            break;
        case Op::EOR:
            if (in.src.mode != Mode::Dn || in.dst.mode != Mode::Dn) {
                return 0;
            }
            cycles = long_size ? 8 : 4;
            break;
        case Op::ADDI:
        case Op::SUBI:
        case Op::ANDI:
        case Op::ORI:
        case Op::EORI:
            cycles = long_size ? 16 : 8;
            break;
        case Op::ADDQ:
        case Op::SUBQ:
            cycles = long_size ? 8 : 4;
            break;
        case Op::BTST:
            if (in.src.mode != Mode::Imm && in.src.mode != Mode::Dn) {
                return 0;
            }
            if (in.dst.mode == Mode::Dn) {
                cycles = in.src.mode == Mode::Imm ? 10 : 6;
            } else {
                if (!ea(in.dst, Size::Byte, operand_cycles)) {
                    return 0;
                }
                cycles = (in.src.mode == Mode::Imm ? 8 : 4) + operand_cycles;
            }
            break;
        case Op::Bcc:
            if (in.size != Size::Byte && in.size != Size::Word) {
                return 0;
            }
            cycles = last ? 10 : (in.size == Size::Byte ? 8 : 12);
            break;
        case Op::DBcc:
            if (!last) {
                return 0;
            }
            cycles = 10;
            break;
        case Op::BRA:
            if (in.size == Size::Long) {
                return 0;
            }
            cycles = 10;
            break;
        case Op::ASL:
        case Op::ASR:
        case Op::LSL:
        case Op::LSR:
        case Op::ROL:
        case Op::ROR:
            if (in.dst.mode != Mode::Dn || in.src.mode != Mode::Imm) {
                return 0;
            }
            cycles = (long_size ? 8 : 6) + 2 * in.src.value;
            break;
        case Op::SWAP:
            cycles = 4;
            break;
        default:
            return 0;
        }
        total += cycles;
    }
    if (model != CpuModel::M68020 || total == 0) {
        return total;
    }
    u32 cycles020 = 0;
    for (u32 i = 0; i < run.count; ++i) {
        const Insn& in = run.insns[i];
        cycles020 += i + 1 == run.count ? timing::cycles(in, model)
                                        : timing::fall_cycles(in, model);
    }
    return cycles020;
}

// Whether the code at pc, decoded from code with the address mask for the
// processor model, makes a longer loop that only waits, which out then
// describes.
inline bool idle_run_at(const GuestMemory& code, u32 pc, u32 address_mask, IdleRun& out,
                        CpuModel model = CpuModel::M68000) {
    out = IdleRun{};
    out.pc = pc;
    u32 at = pc;
    u32 exits[kIdleRunInsns];
    u32 exit_count = 0;
    bool closed = false;
    while (out.count < kIdleRunInsns && !closed) {
        Insn in{};
        if (!decode(code, at & address_mask, in, model)) {
            return false;
        }
        const u32 next = at + 2u * in.words;
        if (in.op == Op::Bcc || in.op == Op::BRA || in.op == Op::DBcc) {
            const u32 target = at + 2 + in.dst.value;
            if (target == pc) {
                closed = true;
            } else if (in.op == Op::Bcc) {
                exits[exit_count++] = target;
            } else {
                return false;
            }
        } else {
            detail::RunUse use{};
            if (!detail::run_use(in, use)) {
                return false;
            }
        }
        out.insns[out.count] = in;
        // A branch's target is PC-relative, but no memory it reads.
        const bool branch = in.op == Op::Bcc || in.op == Op::BRA || in.op == Op::DBcc;
        out.reads = out.reads || (!branch && (detail::idle_memory(in.src.mode) ||
                                              detail::idle_memory(in.dst.mode)));
        ++out.count;
        at = next;
    }
    if (!closed || out.count == 0 ||
        (out.count == 1 && out.insns[0].op != Op::BRA && out.insns[0].op != Op::DBcc)) {
        return false;
    }
    out.end = at;
    for (u32 i = 0; i < exit_count; ++i) {
        if (exits[i] - pc < out.end - pc) {
            return false;  // a branch into the loop: no straight line
        }
    }
    // One data register may count down from turn to turn: the Dn of a
    // closing DBcc, or a SUBQ or SUBI with an immediate, second to last,
    // whose flags the closing NE branch tests. Nothing else reads or writes
    // it.
    i32 counter = -1;
    IdleCounterKind counter_kind = IdleCounterKind::Sub;
    u32 counter_step = 0;
    u32 counter_bytes = 0;
    const Insn& last = out.insns[out.count - 1];
    if (last.op == Op::DBcc) {
        const u32 reg = last.src.reg;
        if (!detail::run_alone(out, reg, out.count - 1)) {
            return false;
        }
        counter = static_cast<i32>(reg);
        counter_kind = IdleCounterKind::Db;
        counter_step = 1;
        counter_bytes = 2;
    } else if (out.count >= 2) {
        const Insn& sub = out.insns[out.count - 2];
        const u32 last_at = detail::run_insn_pc(out, out.count - 1);
        if ((sub.op == Op::SUBQ || sub.op == Op::SUBI) && sub.src.mode == Mode::Imm &&
            sub.dst.mode == Mode::Dn && sub.src.value != 0 && last.op == Op::Bcc &&
            last.cond == 6 && last_at + 2u + last.dst.value == pc) {
            const u32 reg = sub.dst.reg;
            counter_bytes = detail::run_bytes(sub.size);
            if (detail::run_alone(out, reg, out.count - 2) && counter_bytes != 0) {
                counter = static_cast<i32>(reg);
                counter_step = sub.src.value;
            }
        }
    }
    // A loop that reads no memory is a delay.
    out.delay = !out.reads;
    if (counter >= 0) {
        const u32 cycles = idle_run_turn_cycles(out, model);
        if (cycles == 0) {
            return false;
        }
        out.counter = counter;
        out.counter_kind = counter_kind;
        out.counter_step = counter_step;
        out.counter_bytes = counter_bytes;
        out.turn_cycles = cycles;
    }
    // No register is read before this turn wrote it, if any turn does, but
    // the counter a turn moves on; every branch and DBcc looks only at flags
    // this turn set.
    u32 written_anywhere = 0;
    for (u32 i = 0; i < out.count; ++i) {
        detail::RunUse use{};
        if (detail::run_use(out.insns[i], use) && use.write >= 0) {
            written_anywhere |= 1u << use.write;
        }
    }
    u32 written[8]{};
    u32 flags = 0;
    for (u32 i = 0; i < out.count; ++i) {
        const Insn& in = out.insns[i];
        if (in.op == Op::Bcc || in.op == Op::DBcc) {
            if ((detail::cond_flags(in.cond) & ~flags) != 0) {
                return false;
            }
            continue;
        }
        if (in.op == Op::BRA) {
            continue;
        }
        detail::RunUse use{};
        (void)detail::run_use(in, use);
        for (u32 k = 0; k < 2; ++k) {
            const i32 r = use.read[k];
            if (r >= 0 && r != counter && (written_anywhere >> r & 1) != 0 &&
                written[r] < use.read_bytes[k]) {
                return false;
            }
        }
        if (use.write >= 0 && written[use.write] < use.write_bytes) {
            written[use.write] = use.write_bytes;
        }
        flags |= use.flags;
    }
    return true;
}

// Works out one turn of run from cpu's registers. read(address, bytes,
// value) gives memory, false when it cannot; store(address, value) says
// whether the store of that constant word may be left out while the loop
// waits, and is told the stores of a turn that goes round in their order.
// It must refuse memory, which others write too, and any address that read
// gives.
template <typename Read, typename Store>
IdleTurn idle_run_turn(const IdleRun& run, const CpuState& cpu, u32 address_mask, Read&& read,
                       Store&& store) {
    u32 d[8];
    for (u32 r = 0; r < 8; ++r) {
        d[r] = cpu.d[r];
    }
    const auto value = [&](const Insn& in, u32 pc, const Ea& ea, u32 bytes, u32& out) {
        switch (ea.mode) {
        case Mode::Dn: out = d[ea.reg]; return true;
        case Mode::An: out = cpu.a[ea.reg]; return true;
        case Mode::Imm: out = ea.value; return true;
        default: break;
        }
        u32 address = 0;
        if (!detail::run_address(in, ea, pc, cpu, address_mask, address) ||
            (bytes > 1 && (address & 1) != 0)) {
            return false;
        }
        return static_cast<bool>(read(address, bytes, out));
    };
    u32 ccr = 0;
    for (u32 i = 0; i < run.count; ++i) {
        const Insn& in = run.insns[i];
        const u32 at = detail::run_insn_pc(run, i);
        const bool last = i + 1 == run.count;
        if (in.op == Op::BRA) {
            return IdleTurn::Round;
        }
        if (in.op == Op::Bcc) {
            const bool taken = cond_holds(in.cond, ccr);
            if (last) {
                return taken ? IdleTurn::Round : IdleTurn::Leaves;
            }
            if (taken) {
                return IdleTurn::Leaves;
            }
            continue;
        }
        if (in.op == Op::DBcc) {
            if (!last) {
                return IdleTurn::Unknown;
            }
            if (cond_holds(in.cond, ccr)) {
                return IdleTurn::Leaves;
            }
            const u32 reg = in.src.reg;
            const u32 word = (d[reg] - 1) & 0xFFFF;
            d[reg] = (d[reg] & 0xFFFF0000u) | word;
            return word == 0xFFFF ? IdleTurn::Leaves : IdleTurn::Round;
        }
        if (in.op == Op::NOP) {
            continue;
        }
        u32 bytes = detail::run_bytes(in.size);
        if (in.op == Op::MOVEQ || in.op == Op::SWAP ||
            (in.op == Op::BTST && in.dst.mode == Mode::Dn)) {
            bytes = 4;
        }
        const u32 mask = bytes == 4 ? ~0u : (1u << (bytes * 8)) - 1;
        const u32 msb = 1u << (bytes * 8 - 1);
        u32 s = 0;
        u32 t = 0;
        if (in.src.mode != Mode::None &&
            !value(in, at, in.src, in.op == Op::BTST ? 1 : bytes, s)) {
            return IdleTurn::Unknown;
        }
        const bool reads_dst = detail::run_reads_dst(in);
        if (reads_dst && !value(in, at, in.dst, bytes, t)) {
            return IdleTurn::Unknown;
        }
        s &= in.op == Op::MOVEQ ? ~0u : mask;
        t &= mask;
        u32 r = 0;
        switch (in.op) {
        case Op::TST: ccr = detail::logic_ccr(t, msb); continue;
        case Op::CMP:
        case Op::CMPI: ccr = detail::sub_ccr(t, s, (t - s) & mask, msb); continue;
        case Op::BTST:
            // Z alone: N, V and C stay as they were.
            ccr = (ccr & ~4u) | (((t >> (s % (bytes * 8))) & 1) == 0 ? 4u : 0u);
            continue;
        case Op::MOVE:
        case Op::MOVEQ: r = s; ccr = detail::logic_ccr(r & mask, msb); break;
        case Op::CLR: r = 0; ccr = 4; break;
        case Op::ADD:
        case Op::ADDI:
        case Op::ADDQ:
            r = (t + s) & mask;
            ccr = detail::add_ccr(t, s, r, mask, msb);
            break;
        case Op::SUB:
        case Op::SUBI:
        case Op::SUBQ:
            r = (t - s) & mask;
            ccr = detail::sub_ccr(t, s, r, msb);
            break;
        case Op::AND:
        case Op::ANDI: r = t & s; ccr = detail::logic_ccr(r, msb); break;
        case Op::OR:
        case Op::ORI: r = t | s; ccr = detail::logic_ccr(r, msb); break;
        case Op::EOR:
        case Op::EORI: r = t ^ s; ccr = detail::logic_ccr(r, msb); break;
        case Op::ASL:
        case Op::ASR:
        case Op::LSL:
        case Op::LSR:
        case Op::ROL:
        case Op::ROR:
            if (in.src.mode != Mode::Imm || in.src.value < 1 || in.src.value > 8) {
                return IdleTurn::Unknown;
            }
            ccr = detail::shift_ccr(in.op, t, in.src.value, bytes, r);
            break;
        case Op::SWAP:
            r = (t << 16) | (t >> 16);
            ccr = detail::logic_ccr(r, 0x80000000u);
            break;
        default: return IdleTurn::Unknown;
        }
        if (in.op != Op::MOVE || in.dst.mode == Mode::Dn) {
            d[in.dst.reg] = (d[in.dst.reg] & ~mask) | (r & mask);
            continue;
        }
        u32 address = 0;
        if (!detail::run_address(in, in.dst, at, cpu, address_mask, address) ||
            (address & 1) != 0 || !store(address, static_cast<u16>(r))) {
            return IdleTurn::Unknown;
        }
    }
    return IdleTurn::Leaves;
}

// The bits of the value its test reads from memory that a loop that only
// waits looks at, with the registers as cpu has them: a bit test one bit,
// any other test every bit it reads.
inline u32 idle_loop_bits(const IdleLoop& loop, const CpuState& cpu) {
    if (loop.test.op == Op::BTST) {
        const u32 bit = loop.test.src.mode == Mode::Dn ? cpu.d[loop.test.src.reg] : loop.test.src.value;
        return 1u << (bit % 8);
    }
    const u32 bytes = idle_read_bytes(loop);
    return bytes == 4 ? ~0u : (1u << (bytes * 8)) - 1;
}

// The bits of the value a longer loop reads where hardware(in, pc, ea, bytes)
// says, the same value at each such read, that a turn's outcome can depend
// on; every bit of the read when that cannot be worked out. A register that
// holds the value bit for bit, possibly rotated by a constant, or with bits
// cleared or set by a constant, keeps track of which of its bits still come
// from the value; a sum or a difference depends on all of them. Only the
// flags a branch looks at, those the last instructions that set them left,
// count.
template <typename Hardware>
u32 idle_run_bits(const IdleRun& run, Hardware&& hardware) {
    u32 read_bits = 0;
    for (u32 i = 0; i < run.count; ++i) {
        const Insn& in = run.insns[i];
        const u32 at = detail::run_insn_pc(run, i);
        u32 bytes = detail::run_bytes(in.size);
        if (in.op == Op::SWAP) {
            bytes = 4;
        }
        if (bytes != 0 && in.op != Op::Bcc && in.op != Op::BRA && in.op != Op::DBcc &&
            (hardware(in, at, in.src, bytes) || hardware(in, at, in.dst, bytes))) {
            read_bits = bytes == 4 ? ~0u : (1u << (bytes * 8)) - 1;
        }
    }
    if (read_bits == 0) {
        return ~0u;
    }
    // The value's bits each data register depends on, whether it holds them
    // bit for bit under a rotation, and that rotation: when place[r] is true,
    // register bit i holds value bit (i + rot[r]) mod 32.
    u32 dep[8] = {};
    bool place[8] = {};
    u32 rot[8] = {};
    for (u32 r = 0; r < 8; ++r) {
        place[r] = true;
    }
    // The value's bits the flags now depend on: Z apart, as a bit test sets
    // it alone.
    u32 flags = 0;
    u32 zero_flag = 0;
    u32 looked = 0;
    for (u32 i = 0; i < run.count; ++i) {
        const Insn& in = run.insns[i];
        const u32 at = detail::run_insn_pc(run, i);
        if (in.op == Op::Bcc || in.op == Op::DBcc) {
            const u32 wanted = detail::cond_flags(in.cond);
            looked |= ((wanted & 4) != 0 ? zero_flag : 0) | ((wanted & ~4u) != 0 ? flags : 0);
            continue;
        }
        if (in.op == Op::BRA || in.op == Op::NOP) {
            continue;
        }
        u32 bytes = detail::run_bytes(in.size);
        if (in.op == Op::MOVEQ || in.op == Op::SWAP) {
            bytes = 4;
        }
        const u32 size = bytes == 4 ? ~0u : bytes == 0 ? 0u : (1u << (bytes * 8)) - 1;
        // The value's bits an operand stands for, whether bit for bit, and
        // the rotation its register holds them under.
        const auto source = [&](const Ea& ea, u32 width, bool& in_place, u32& out_rot) -> u32 {
            in_place = true;
            out_rot = 0;
            if (hardware(in, at, ea, width)) {
                return read_bits;
            }
            if (ea.mode == Mode::Dn) {
                in_place = place[ea.reg];
                out_rot = rot[ea.reg];
                return dep[ea.reg];
            }
            return 0;
        };
        const bool dst_dn = in.dst.mode == Mode::Dn;
        const u32 reg = in.dst.reg;
        bool src_place = true;
        bool dst_place = true;
        switch (in.op) {
        case Op::MOVE:
        case Op::MOVEQ:
        case Op::CLR: {
            u32 src_rot = 0;
            const u32 s = in.op == Op::MOVE ? source(in.src, bytes, src_place, src_rot) : 0;
            if (!dst_dn) {
                continue;  // a constant stored to hardware
            }
            const u32 kept = dep[reg];
            if (in.op == Op::MOVEQ || in.size == Size::Long) {
                dep[reg] = s;
                place[reg] = src_place;
                rot[reg] = src_rot;
            } else if (place[reg] && src_place && rot[reg] == src_rot) {
                const u32 mask = detail::rotl32(size, rot[reg]);
                dep[reg] = (kept & ~mask) | (s & mask);
            } else {
                const u32 added = src_place ? s & detail::rotl32(size, src_rot) : s;
                dep[reg] = kept | added;
                place[reg] = false;
            }
            flags = src_place ? s & detail::rotl32(size, src_rot) : s;
            zero_flag = flags;
            continue;
        }
        case Op::ANDI:
        case Op::ORI:
        case Op::EORI: {
            const u32 t = dep[reg];
            if (place[reg]) {
                const u32 imm = in.src.value & size;
                const u32 r = rot[reg];
                if (in.op == Op::ANDI) {
                    dep[reg] = t & detail::rotl32(imm | ~size, r);
                } else if (in.op == Op::ORI) {
                    dep[reg] = t & ~detail::rotl32(imm, r);
                }
                flags = dep[reg] & detail::rotl32(size, r);
                zero_flag = flags;
            } else {
                flags = t;
                zero_flag = flags;
            }
            continue;
        }
        case Op::TST:
        case Op::CMPI: {
            u32 dst_rot = 0;
            const u32 t = source(in.dst, bytes, dst_place, dst_rot);
            flags = dst_place ? t & detail::rotl32(size, dst_rot) : t;
            zero_flag = flags;
            continue;
        }
        case Op::BTST: {
            const u32 width = in.dst.mode == Mode::Dn ? 4 : 1;
            u32 dst_rot = 0;
            const u32 t = source(in.dst, width, dst_place, dst_rot);
            u32 bit_deps = 0;
            if (in.src.mode == Mode::Dn) {
                bit_deps = dep[in.src.reg];
            }
            if (bit_deps != 0 || in.src.mode != Mode::Imm || !dst_place) {
                zero_flag = t | bit_deps;
            } else {
                zero_flag =
                    t & detail::rotl32(1u << (in.src.value % (width * 8)), dst_rot);
            }
            continue;
        }
        case Op::CMP: {
            u32 src_rot = 0;
            u32 dst_rot = 0;
            const u32 s = source(in.src, bytes, src_place, src_rot);
            const u32 t = source(in.dst, bytes, dst_place, dst_rot);
            flags = (src_place ? s & detail::rotl32(size, src_rot) : s) |
                    (dst_place ? t & detail::rotl32(size, dst_rot) : t);
            zero_flag = flags;
            continue;
        }
        case Op::AND:
        case Op::OR:
        case Op::EOR:
        case Op::ADD:
        case Op::SUB:
        case Op::ADDI:
        case Op::SUBI:
        case Op::ADDQ:
        case Op::SUBQ: {
            u32 src_rot = 0;
            const u32 s =
                in.src.mode == Mode::Imm ? 0 : source(in.src, bytes, src_place, src_rot);
            const u32 t = dep[reg];
            const bool bitwise = in.op == Op::AND || in.op == Op::OR || in.op == Op::EOR;
            const u32 added = src_place ? s & detail::rotl32(size, src_rot) : s;
            dep[reg] = t | added;
            place[reg] = place[reg] && bitwise &&
                         (s == 0 || (src_place && src_rot == rot[reg]));
            flags = place[reg] ? dep[reg] & detail::rotl32(size, rot[reg]) : dep[reg];
            zero_flag = flags;
            continue;
        }
        case Op::ASL:
        case Op::ASR:
        case Op::LSL:
        case Op::LSR:
        case Op::ROL:
        case Op::ROR: {
            const u32 old = dep[reg];
            flags = old;
            zero_flag = old;
            if (!place[reg] || in.size != Size::Long || in.src.mode != Mode::Imm ||
                in.src.value < 1 || in.src.value > 8) {
                place[reg] = false;
                continue;
            }
            const u32 count = in.src.value;
            const u32 old_rot = rot[reg];
            switch (in.op) {
            case Op::ROR:
                rot[reg] = (rot[reg] + count) & 31;
                break;
            case Op::ROL:
                rot[reg] = (rot[reg] - count) & 31;
                break;
            case Op::LSR:
                rot[reg] = (rot[reg] + count) & 31;
                dep[reg] = old & ~detail::rotl32((1u << count) - 1, old_rot);
                break;
            case Op::LSL:
                rot[reg] = (rot[reg] - count) & 31;
                dep[reg] = old & ~detail::rotl32(~0u << (32 - count), old_rot);
                break;
            default:
                place[reg] = false;
                break;
            }
            continue;
        }
        case Op::SWAP: {
            const u32 old = dep[reg];
            flags = old;
            zero_flag = old;
            if (place[reg]) {
                rot[reg] = (rot[reg] + 16) & 31;
            }
            continue;
        }
        default:
            return read_bits;
        }
    }
    return looked & read_bits;
}

// Loops that only wait and call a subroutine on each turn: a demo's wait for
// a frame counter that an interrupt moves on, say, which on the way calls a
// routine that looks at a button. The loop's own code is a straight line
// from a first instruction up to a branch back to it, as above, with a BSR
// or JSR on the way; what a call runs is not known until a turn runs it, so
// a turn is worked out by running it here, one instruction at a time, from
// the registers and memory as they are. It may push to the stack, below the
// stack pointer the turn starts with, and pop what it pushed, but store
// nothing else. A turn that comes back to the first instruction with every
// register as it started goes round in the same way for as long as memory
// and the hardware it reads stay as they are: what it pushed is below the
// stack pointer, where nothing reads it, so a halt may leave its turns out.
inline constexpr u32 kIdleCallScan = 16;     // the loop's own instructions at most
inline constexpr u32 kIdleCallSteps = 96;    // the instructions a turn runs at most
inline constexpr u32 kIdleCallStack = 256;   // the bytes a turn may push

namespace detail {

// Whether a turn worked out here may run the instruction.
inline bool call_step(const Insn& in) {
    const auto plain = [](const Ea& ea) {
        return idle_data(ea.mode) || ea.mode == Mode::An || ea.mode == Mode::Imm;
    };
    const auto target = [](const Ea& ea) { return idle_memory(ea.mode); };
    switch (in.op) {
    case Op::NOP:
    case Op::RTS:
    case Op::Bcc:
    case Op::BRA:
    case Op::BSR:
    case Op::MOVEQ:
        return true;
    case Op::JSR:
    case Op::JMP:
        return target(in.src);
    case Op::LEA:
        return target(in.src) && in.dst.mode == Mode::An;
    case Op::MOVE:
        // A register pushed to -(A7) or popped from (A7)+, as words or longs.
        if (in.dst.mode == Mode::AnPre && in.dst.reg == 7) {
            return (in.src.mode == Mode::Dn || in.src.mode == Mode::An) &&
                   in.size != Size::Byte;
        }
        if (in.src.mode == Mode::AnPost && in.src.reg == 7) {
            return in.dst.mode == Mode::Dn && in.size != Size::Byte;
        }
        return in.dst.mode == Mode::Dn && plain(in.src) &&
               (in.src.mode != Mode::An || in.size != Size::Byte);
    case Op::MOVEA:
        if (in.src.mode == Mode::AnPost && in.src.reg == 7) {
            return in.dst.mode == Mode::An && in.dst.reg != 7;
        }
        return in.dst.mode == Mode::An && plain(in.src);
    case Op::ADDA:
    case Op::SUBA:
        return in.dst.mode == Mode::An && in.dst.reg != 7 && plain(in.src);
    case Op::TST:
        return idle_data(in.dst.mode);
    case Op::CMP:
        return in.dst.mode == Mode::Dn && plain(in.src) &&
               (in.src.mode != Mode::An || in.size != Size::Byte);
    case Op::CMPA:
        return in.dst.mode == Mode::An && plain(in.src);
    case Op::CMPI:
        return in.src.mode == Mode::Imm && idle_data(in.dst.mode);
    case Op::BTST:
        return (in.src.mode == Mode::Imm || in.src.mode == Mode::Dn) && idle_data(in.dst.mode);
    case Op::CLR:
        return in.dst.mode == Mode::Dn;
    case Op::ADD:
    case Op::SUB:
    case Op::AND:
    case Op::OR:
    case Op::EOR:
        return in.dst.mode == Mode::Dn && (idle_data(in.src.mode) || in.src.mode == Mode::Imm);
    case Op::ADDI:
    case Op::SUBI:
    case Op::ANDI:
    case Op::ORI:
    case Op::EORI:
        return in.dst.mode == Mode::Dn && in.src.mode == Mode::Imm;
    case Op::ADDQ:
    case Op::SUBQ:
        return in.dst.mode == Mode::Dn || in.dst.mode == Mode::An;
    case Op::MOVEM: {
        // Registers to -(A7) or (A7)+ to registers, A7 itself left out.
        const bool push = in.dst.mode == Mode::AnPre && in.dst.reg == 7 &&
                          in.src.mode == Mode::Imm && (in.src.value & 1) == 0;
        const bool pop = in.src.mode == Mode::AnPost && in.src.reg == 7 &&
                         in.dst.mode == Mode::Imm && (in.dst.value & 0x8000) == 0;
        return push || pop;
    }
    default:
        return false;
    }
}

}

// Whether the code at pc makes a loop of its own straight line that calls a
// subroutine and branches back to pc, decoded for the processor model; end is
// then the address right after that branch.
inline bool idle_call_loop_at(const GuestMemory& code, u32 pc, u32 address_mask, u32& end,
                              CpuModel model = CpuModel::M68000) {
    u32 at = pc;
    bool calls = false;
    for (u32 i = 0; i < kIdleCallScan; ++i) {
        Insn in{};
        if (!decode(code, at & address_mask, in, model) || !detail::call_step(in) ||
            in.op == Op::RTS || in.op == Op::JMP) {
            return false;
        }
        const u32 next = at + 2u * in.words;
        if (in.op == Op::Bcc || in.op == Op::BRA) {
            const u32 target = at + 2 + in.dst.value;
            if (target == pc) {
                end = next;
                return calls;
            }
            // Other branches leave the loop, forward past its end.
            if (in.op == Op::BRA || target - pc < next - pc) {
                return false;
            }
        }
        calls = calls || in.op == Op::BSR || in.op == Op::JSR;
        at = next;
    }
    return false;
}

// Runs one turn of a loop idle_call_loop_at found, from cpu's registers at
// its first instruction, with the instructions decoded from code. read(address,
// bytes, value) gives memory and false when it cannot: the turn's own pushes
// are kept here and not stored. Round only for a turn that comes back to the
// first instruction with every register and SR as cpu has them; Unknown for
// anything else, a turn that leaves the loop included.
template <typename Read>
IdleTurn idle_call_turn(const GuestMemory& code, const CpuState& cpu, u32 address_mask,
                        Read&& read, CpuModel model = CpuModel::M68000) {
    u32 d[8];
    u32 a[8];
    for (u32 r = 0; r < 8; ++r) {
        d[r] = cpu.d[r];
        a[r] = cpu.a[r];
    }
    u32 ccr = cpu.sr & 0x1F;
    const u32 stack_top = cpu.a[7];
    const u32 stack_low = stack_top - kIdleCallStack;
    u8 pushed[kIdleCallStack];
    bool held[kIdleCallStack] = {};
    const auto on_stack = [&](u32 address, u32 bytes) {
        return stack_top >= kIdleCallStack && address >= stack_low &&
               u64{address} + bytes <= stack_top;
    };
    const auto load = [&](u32 address, u32 bytes, u32& out) {
        if (bytes > 1 && (address & 1) != 0) {
            return false;
        }
        if (!on_stack(address, bytes)) {
            if (address < stack_top && u64{address} + bytes > stack_low) {
                return false;  // partly over what the turn pushes
            }
            return static_cast<bool>(read(address & address_mask, bytes, out));
        }
        out = 0;
        for (u32 i = 0; i < bytes; ++i) {
            u32 byte = 0;
            const u32 at = address + i - stack_low;
            if (held[at]) {
                byte = pushed[at];
            } else if (!read((address + i) & address_mask, 1, byte)) {
                return false;
            }
            out = out << 8 | (byte & 0xFF);
        }
        return true;
    };
    const auto push = [&](u32 value, u32 bytes) {
        const u32 address = a[7] - bytes;
        if ((address & 1) != 0 || !on_stack(address, bytes)) {
            return false;
        }
        for (u32 i = 0; i < bytes; ++i) {
            const u32 at = address + i - stack_low;
            pushed[at] = static_cast<u8>(value >> (8 * (bytes - 1 - i)));
            held[at] = true;
        }
        a[7] = address;
        return true;
    };
    const auto pop = [&](u32 bytes, u32& out) {
        if (!load(a[7], bytes, out)) {
            return false;
        }
        a[7] += bytes;
        return true;
    };
    u32 pc = cpu.pc;
    for (u32 step = 0; step < kIdleCallSteps; ++step) {
        if (step != 0 && pc == cpu.pc) {
            for (u32 r = 0; r < 8; ++r) {
                if (d[r] != cpu.d[r] || a[r] != cpu.a[r]) {
                    return IdleTurn::Unknown;
                }
            }
            return ccr == (cpu.sr & 0x1F) ? IdleTurn::Round : IdleTurn::Unknown;
        }
        Insn in{};
        if (!decode(code, pc & address_mask, in, model) || !detail::call_step(in)) {
            return IdleTurn::Unknown;
        }
        const u32 next = pc + 2u * in.words;
        // The address an operand names; a PC-relative one counts from its
        // extension word.
        const auto address_of = [&](const Ea& ea, u32& out) {
            switch (ea.mode) {
            case Mode::AbsW:
            case Mode::AbsL: out = ea.value; return true;
            case Mode::AnInd: out = a[ea.reg]; return true;
            case Mode::AnDisp: out = a[ea.reg] + ea.value; return true;
            case Mode::PcDisp: out = detail::pc_disp_at(in, pc) + ea.value; return true;
            default: return false;
            }
        };
        const auto value = [&](const Ea& ea, u32 bytes, u32& out) {
            switch (ea.mode) {
            case Mode::Dn: out = d[ea.reg]; return true;
            case Mode::An: out = a[ea.reg]; return true;
            case Mode::Imm: out = ea.value; return true;
            case Mode::AnPost: return ea.reg == 7 && pop(bytes, out);
            default: break;
            }
            u32 address = 0;
            return address_of(ea, address) && load(address, bytes, out);
        };
        const u32 bytes = detail::run_bytes(in.size);
        const u32 x = ccr & 0x10;
        switch (in.op) {
        case Op::NOP:
            pc = next;
            continue;
        case Op::Bcc:
            pc = cond_holds(in.cond, ccr) ? pc + 2 + in.dst.value : next;
            continue;
        case Op::BRA:
            pc = pc + 2 + in.dst.value;
            continue;
        case Op::BSR:
            if (!push(next, 4)) {
                return IdleTurn::Unknown;
            }
            pc = pc + 2 + in.dst.value;
            continue;
        case Op::JSR:
        case Op::JMP: {
            u32 target = 0;
            if (!address_of(in.src, target) || (in.op == Op::JSR && !push(next, 4))) {
                return IdleTurn::Unknown;
            }
            pc = target;
            continue;
        }
        case Op::RTS:
            if (!pop(4, pc)) {
                return IdleTurn::Unknown;
            }
            continue;
        case Op::LEA: {
            u32 address = 0;
            if (!address_of(in.src, address)) {
                return IdleTurn::Unknown;
            }
            a[in.dst.reg] = address;
            pc = next;
            continue;
        }
        case Op::MOVEM: {
            const bool push_regs = in.dst.mode == Mode::AnPre;
            const u32 list = push_regs ? in.src.value : in.dst.value;
            const u32 size = in.size == Size::Long ? 4 : 2;
            if (push_regs) {
                // Bit 0 is A7 and bit 15 D0; the lowest address gets D0.
                u32 count = 0;
                for (u32 bit = 0; bit < 16; ++bit) {
                    count += (list >> bit) & 1;
                }
                const u32 base = a[7] - count * size;
                u32 at = base;
                for (u32 r = 0; r < 16; ++r) {
                    if (((list >> (15 - r)) & 1) == 0) {
                        continue;
                    }
                    a[7] = at + size;
                    if (!push(r < 8 ? d[r] : a[r - 8], size)) {
                        return IdleTurn::Unknown;
                    }
                    at += size;
                }
                a[7] = base;
            } else {
                for (u32 r = 0; r < 16; ++r) {
                    if (((list >> r) & 1) == 0) {
                        continue;
                    }
                    u32 v = 0;
                    if (!pop(size, v)) {
                        return IdleTurn::Unknown;
                    }
                    if (size == 2) {
                        v = static_cast<u32>(static_cast<i32>(static_cast<i16>(v)));
                    }
                    (r < 8 ? d[r] : a[r - 8]) = v;
                }
            }
            pc = next;
            continue;
        }
        case Op::MOVEA: {
            u32 v = 0;
            if (!value(in.src, bytes, v)) {
                return IdleTurn::Unknown;
            }
            a[in.dst.reg] = bytes == 2 ? static_cast<u32>(static_cast<i32>(static_cast<i16>(v))) : v;
            pc = next;
            continue;
        }
        case Op::CMPA: {
            u32 v = 0;
            if (!value(in.src, bytes, v)) {
                return IdleTurn::Unknown;
            }
            const u32 s = bytes == 2 ? static_cast<u32>(static_cast<i32>(static_cast<i16>(v))) : v;
            const u32 t = a[in.dst.reg];
            ccr = x | detail::sub_ccr(t, s, t - s, 0x80000000u);
            pc = next;
            continue;
        }
        case Op::ADDA:
        case Op::SUBA: {
            u32 v = 0;
            if (!value(in.src, bytes, v)) {
                return IdleTurn::Unknown;
            }
            const u32 s = bytes == 2 ? static_cast<u32>(static_cast<i32>(static_cast<i16>(v))) : v;
            a[in.dst.reg] += in.op == Op::ADDA ? s : 0u - s;
            pc = next;
            continue;
        }
        case Op::MOVE:
            if (in.dst.mode == Mode::AnPre) {
                u32 v = 0;
                if (!value(in.src, bytes, v)) {
                    return IdleTurn::Unknown;
                }
                const u32 wmask = bytes == 4 ? ~0u : 0xFFFFu;
                if (!push(v & wmask, bytes)) {
                    return IdleTurn::Unknown;
                }
                ccr = x | detail::logic_ccr(v & wmask, bytes == 4 ? 0x80000000u : 0x8000u);
                pc = next;
                continue;
            }
            break;
        case Op::ADDQ:
        case Op::SUBQ:
            if (in.dst.mode == Mode::An) {
                a[in.dst.reg] += in.op == Op::ADDQ ? in.src.value : 0u - in.src.value;
                pc = next;
                continue;
            }
            break;
        default:
            break;
        }
        // The data operations, on a data register or the flags alone.
        u32 width = bytes;
        if (in.op == Op::MOVEQ || (in.op == Op::BTST && in.dst.mode == Mode::Dn)) {
            width = 4;
        }
        const u32 wmask = width == 4 ? ~0u : (1u << (width * 8)) - 1;
        const u32 wmsb = 1u << (width * 8 - 1);
        u32 s = 0;
        u32 t = 0;
        if (in.src.mode != Mode::None && !value(in.src, in.op == Op::BTST ? 1 : width, s)) {
            return IdleTurn::Unknown;
        }
        const bool reads_dst = detail::run_reads_dst(in);
        if (reads_dst && !value(in.dst, width, t)) {
            return IdleTurn::Unknown;
        }
        s &= in.op == Op::MOVEQ ? ~0u : wmask;
        t &= wmask;
        u32 r = 0;
        switch (in.op) {
        case Op::TST: ccr = x | detail::logic_ccr(t, wmsb); pc = next; continue;
        case Op::CMP:
        case Op::CMPI: ccr = x | detail::sub_ccr(t, s, (t - s) & wmask, wmsb); pc = next; continue;
        case Op::BTST:
            ccr = (ccr & ~4u) | (((t >> (s % (width * 8))) & 1) == 0 ? 4u : 0u);
            pc = next;
            continue;
        case Op::MOVE:
        case Op::MOVEQ: r = s; ccr = x | detail::logic_ccr(r & wmask, wmsb); break;
        case Op::CLR: r = 0; ccr = x | 4; break;
        case Op::ADD:
        case Op::ADDI:
        case Op::ADDQ: {
            r = (t + s) & wmask;
            const u32 f = detail::add_ccr(t, s, r, wmask, wmsb);
            ccr = f | ((f & 1) != 0 ? 0x10u : 0u);
            break;
        }
        case Op::SUB:
        case Op::SUBI:
        case Op::SUBQ: {
            r = (t - s) & wmask;
            const u32 f = detail::sub_ccr(t, s, r, wmsb);
            ccr = f | ((f & 1) != 0 ? 0x10u : 0u);
            break;
        }
        case Op::AND:
        case Op::ANDI: r = t & s; ccr = x | detail::logic_ccr(r, wmsb); break;
        case Op::OR:
        case Op::ORI: r = t | s; ccr = x | detail::logic_ccr(r, wmsb); break;
        case Op::EOR:
        case Op::EORI: r = t ^ s; ccr = x | detail::logic_ccr(r, wmsb); break;
        default: return IdleTurn::Unknown;
        }
        d[in.dst.reg] = (d[in.dst.reg] & ~wmask) | (r & wmask);
        pc = next;
    }
    return IdleTurn::Unknown;
}

}
