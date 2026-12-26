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

#include "../types.hpp"
#include "cpu.hpp"
#include "decode.hpp"

// Clock cycles of the instructions the Jit translates, from the documented
// tables of the processors.
//
// 68000: Motorola, M68000 8-/16-/32-Bit Microprocessors User's Manual
// (M68000UM/AD), section 8, tables 8-1 to 8-14. Data-dependent times are the
// documented maxima: MULU and MULS cost 70 cycles plus the source effective
// address (MULU is 38+2n, n the ones in the source, so typical code is up to
// about 25% faster than charged), DIVU 140 and DIVS 158, and Scc its
// true-condition time. A shift or rotate counted by a register takes the
// count to be 4: the count is not known until the instruction runs. Not
// modelled: DMA cycle stealing (bitplanes only), blitter stealing and
// BLTPRI, the E-clock synchronisation of CIA accesses (about 6 extra cycles
// each), exception processing (an interrupt's 44 cycles are not charged, only
// the handler's own instructions; a TRAP instruction itself is charged 34),
// and native OS calls (A-line opcodes cost 0). A block is charged with its last branch taken: a
// Bcc falling through is overcharged by up to 4 cycles and a DBcc expiring
// is undercharged by 4.
//
// 68020 (A1200 68EC020): an approximation from the cache-case column of the
// Motorola MC68020 32-Bit Microprocessor User's Manual (MC68020UM/AD),
// section 11. It assumes the instruction is in the 256-byte instruction
// cache and no overlap beyond what the column gives: straight code that
// misses the cache is faster here than on the real chip. A stock A1200 has
// no fast RAM, and its data accesses to chip RAM wait for the chip bus; that
// is not modelled (no bus share is applied to the 68020 either), so code
// that moves much data runs faster than on the real machine. AGA fetch modes
// are not considered. Counted waits and delay loops halt and are timed on
// the 68020 with its own table, like the 68000's. A paced 68020 runs
// register-bound code roughly 4-6 times as fast as a paced 68000, more
// than the clock's 2x, as the real chip does.
//
// 68040 (25 MHz): an approximation from the MC68040 User's Manual
// (M68040UM/AD), section 10. The processor computes an address and executes
// the instruction before it at the same time, so an instruction costs the
// longer of the two columns, without the lag the table lists apart. Both
// caches are taken to hit, and an operand in chip RAM, which an Amiga keeps
// out of the data cache, to wait for the bus. The floating-point unit takes a
// new instruction while it finishes others: one costs the time of its longest
// stage, which leaves out the waits of a chain of dependent ones. The
// instructions the support software runs have no documented times; theirs are
// estimates of its size, and nothing more.
//
// An instruction the table does not give costs 4 * words + 4 cycles on the
// 68000, 2 * words + 2 on the 68020 and 2 * words on the 68040.
//
// cycles() counts a branch as taken: Bcc and BRA to the target, DBcc going
// round. fall_cycles() is the other outcome: Bcc falling through, and DBcc
// ending (expired), the larger of its two non-counting times; other
// instructions are as cycles().
//
// accesses() gives the chip bus accesses of an instruction: on the 68000 the
// r and w totals of the (r/w) columns of the same tables; on the 68020
// and the 68040 instruction fetches are taken as cache hits and so count 0,
// and a long is one access.

namespace hombre::m68k::timing {

namespace detail {

inline u32 bits_in(u32 mask) {
    u32 n = 0;
    for (mask &= 0xFFFF; mask != 0; mask &= mask - 1) {
        ++n;
    }
    return n;
}

inline bool memory_operand(Mode mode) {
    switch (mode) {
    case Mode::AnInd:
    case Mode::AnPost:
    case Mode::AnPre:
    case Mode::AnDisp:
    case Mode::AnIndex:
    case Mode::AbsW:
    case Mode::AbsL:
    case Mode::PcDisp:
    case Mode::PcIndex:
        return true;
    default:
        return false;
    }
}

// Table 8-1: effective address calculation, byte/word and long.
inline u32 ea68000(Mode mode, Size size) {
    const bool long_size = size == Size::Long;
    switch (mode) {
    case Mode::Dn:
    case Mode::An:
    case Mode::None:
        return 0;
    case Mode::AnInd:
    case Mode::AnPost:
        return long_size ? 8 : 4;
    case Mode::AnPre:
        return long_size ? 10 : 6;
    case Mode::AnDisp:
    case Mode::PcDisp:
    case Mode::AbsW:
        return long_size ? 12 : 8;
    case Mode::AnIndex:
    case Mode::PcIndex:
        return long_size ? 14 : 10;
    case Mode::AbsL:
        return long_size ? 16 : 12;
    case Mode::Imm:
        return long_size ? 8 : 4;
    }
    return 0;
}

// Tables 8-2 and 8-3: the store side of a MOVE.
inline u32 store68000(Mode mode, Size size) {
    const bool long_size = size == Size::Long;
    switch (mode) {
    case Mode::Dn:
    case Mode::An:
    case Mode::Imm:
    case Mode::None:
        return 0;
    case Mode::AnInd:
    case Mode::AnPost:
    case Mode::AnPre:
        return long_size ? 8 : 4;
    case Mode::AnDisp:
    case Mode::PcDisp:
    case Mode::AbsW:
        return long_size ? 12 : 8;
    case Mode::AnIndex:
    case Mode::PcIndex:
        return long_size ? 14 : 10;
    case Mode::AbsL:
        return long_size ? 16 : 12;
    }
    return 0;
}

// Class of the control addressing modes in table 8-10, 0 to 3, or 0xFF.
inline u32 control_class(Mode mode) {
    switch (mode) {
    case Mode::AnInd: return 0;
    case Mode::AnDisp:
    case Mode::PcDisp:
    case Mode::AbsW: return 1;
    case Mode::AnIndex:
    case Mode::PcIndex: return 2;
    case Mode::AbsL: return 3;
    default: return 0xFF;
    }
}

inline constexpr u32 kJmp68000[4] = {8, 10, 14, 12};
inline constexpr u32 kJsr68000[4] = {16, 18, 22, 20};
inline constexpr u32 kLea68000[4] = {4, 8, 12, 12};
inline constexpr u32 kPea68000[4] = {12, 16, 20, 20};

inline u32 movem68000(const Insn& in, u32 fallback) {
    const bool store = in.src.mode == Mode::Imm;
    const Mode mode = store ? in.dst.mode : in.src.mode;
    const u32 mask = store ? in.src.value : in.dst.value;
    const u32 per_reg = in.size == Size::Long ? 8 : 4;
    const u32 regs = per_reg * bits_in(mask);
    if (store) {
        switch (mode) {
        case Mode::AnInd:
        case Mode::AnPre: return 8 + regs;
        case Mode::AnDisp:
        case Mode::PcDisp:
        case Mode::AbsW: return 12 + regs;
        case Mode::AnIndex:
        case Mode::PcIndex: return 14 + regs;
        case Mode::AbsL: return 16 + regs;
        default: return fallback;
        }
    }
    switch (mode) {
    case Mode::AnInd:
    case Mode::AnPost: return 12 + regs;
    case Mode::AnDisp:
    case Mode::PcDisp:
    case Mode::AbsW: return 16 + regs;
    case Mode::AnIndex:
    case Mode::PcIndex: return 18 + regs;
    case Mode::AbsL: return 20 + regs;
    default: return fallback;
    }
}

inline u32 cycles68000(const Insn& in) {
    const u32 fallback = 4u * in.words + 4u;
    const bool long_size = in.size == Size::Long;
    switch (in.op) {
    case Op::MOVE:
    case Op::MOVEA:
        return 4 + ea68000(in.src.mode, in.size) + store68000(in.dst.mode, in.size);
    case Op::MOVEQ:
        return 4;
    case Op::ADD:
    case Op::SUB:
    case Op::AND:
    case Op::OR:
        if (in.dst.mode == Mode::Dn) {
            const bool short_ea = in.src.mode == Mode::Dn || in.src.mode == Mode::An ||
                                  in.src.mode == Mode::Imm;
            const u32 base = long_size ? (short_ea ? 8u : 6u) : 4u;
            return base + ea68000(in.src.mode, in.size);
        }
        return (long_size ? 12u : 8u) + ea68000(in.dst.mode, in.size);
    case Op::ADDA:
    case Op::SUBA: {
        const bool short_ea = in.src.mode == Mode::Dn || in.src.mode == Mode::An ||
                              in.src.mode == Mode::Imm;
        const u32 base = long_size ? (short_ea ? 8u : 6u) : 8u;
        return base + ea68000(in.src.mode, in.size);
    }
    case Op::CMP:
        return (long_size ? 6u : 4u) + ea68000(in.src.mode, in.size);
    case Op::CMPA:
        return 6 + ea68000(in.src.mode, in.size);
    case Op::EOR:
        if (in.dst.mode == Mode::Dn) {
            return long_size ? 8 : 4;
        }
        return (long_size ? 12u : 8u) + ea68000(in.dst.mode, in.size);
    case Op::MULU:
    case Op::MULS:
        return 70 + ea68000(in.src.mode, in.size);
    case Op::DIVU:
        return 140 + ea68000(in.src.mode, in.size);
    case Op::DIVS:
        return 158 + ea68000(in.src.mode, in.size);
    case Op::ADDI:
    case Op::SUBI:
    case Op::ORI:
    case Op::EORI:
        if (in.dst.mode == Mode::Dn) {
            return long_size ? 16 : 8;
        }
        return (long_size ? 20u : 12u) + ea68000(in.dst.mode, in.size);
    case Op::ANDI:
        if (in.dst.mode == Mode::Dn) {
            return long_size ? 16 : 8;
        }
        return (long_size ? 20u : 12u) + ea68000(in.dst.mode, in.size);
    case Op::CMPI:
        if (in.dst.mode == Mode::Dn) {
            return long_size ? 14 : 8;
        }
        return (long_size ? 12u : 8u) + ea68000(in.dst.mode, in.size);
    case Op::ADDQ:
    case Op::SUBQ:
        if (in.dst.mode == Mode::An) {
            // As the single step vectors count it: 8 for a word, 6 for a long.
            return long_size ? 6 : 8;
        }
        if (in.dst.mode == Mode::Dn) {
            return long_size ? 8 : 4;
        }
        return (long_size ? 12u : 8u) + ea68000(in.dst.mode, in.size);
    case Op::CLR:
    case Op::NEG:
    case Op::NEGX:
    case Op::NOT:
        if (in.dst.mode == Mode::Dn) {
            return long_size ? 6 : 4;
        }
        return (long_size ? 12u : 8u) + ea68000(in.dst.mode, in.size);
    case Op::TST:
        return 4 + ea68000(in.dst.mode, in.size);
    case Op::Scc:
        if (in.dst.mode == Mode::Dn) {
            return 6;
        }
        return 8 + ea68000(in.dst.mode, in.size);
    case Op::NBCD:
        if (in.dst.mode == Mode::Dn) {
            return 6;
        }
        return 8 + ea68000(in.dst.mode, in.size);
    case Op::TAS:
        if (in.dst.mode == Mode::Dn) {
            return 4;
        }
        return 14 + ea68000(in.dst.mode, in.size);
    case Op::ASL:
    case Op::ASR:
    case Op::LSL:
    case Op::LSR:
    case Op::ROL:
    case Op::ROR:
    case Op::ROXL:
    case Op::ROXR: {
        if (in.dst.mode != Mode::Dn) {
            return 8 + ea68000(in.dst.mode, in.size);
        }
        // A register count is not known at translation; 4 is assumed.
        const u32 n = in.src.mode == Mode::Imm ? in.count : 4;
        return (long_size ? 8u : 6u) + 2 * n;
    }
    case Op::BTST:
    case Op::BCHG:
    case Op::BCLR:
    case Op::BSET: {
        const bool dynamic = in.src.mode == Mode::Dn;
        if (in.dst.mode == Mode::Dn) {
            switch (in.op) {
            case Op::BTST: return dynamic ? 6 : 10;
            case Op::BCHG: return dynamic ? 8 : 12;
            case Op::BCLR: return dynamic ? 10 : 14;
            default: return dynamic ? 8 : 12;
            }
        }
        const u32 base = dynamic ? (in.op == Op::BTST ? 4u : 8u)
                                 : (in.op == Op::BTST ? 8u : 12u);
        return base + ea68000(in.dst.mode, in.size);
    }
    case Op::Bcc:
        return 10;
    case Op::BRA:
        return 10;
    case Op::BSR:
        return 18;
    case Op::DBcc:
        return 10;
    case Op::JMP:
    case Op::JSR:
    case Op::LEA:
    case Op::PEA: {
        const u32 cls = control_class(in.src.mode);
        if (cls >= 4) {
            return fallback;
        }
        switch (in.op) {
        case Op::JMP: return kJmp68000[cls];
        case Op::JSR: return kJsr68000[cls];
        case Op::LEA: return kLea68000[cls];
        default: return kPea68000[cls];
        }
    }
    case Op::MOVEM:
        return movem68000(in, fallback);
    case Op::ADDX:
    case Op::SUBX:
        if (in.src.mode == Mode::AnPre) {
            return long_size ? 30 : 18;
        }
        return long_size ? 8 : 4;
    case Op::CMPM:
        return long_size ? 20 : 12;
    case Op::ABCD:
    case Op::SBCD:
        return in.src.mode == Mode::AnPre ? 18 : 6;
    case Op::ORI_CCR:
    case Op::ORI_SR:
    case Op::ANDI_CCR:
    case Op::ANDI_SR:
    case Op::EORI_CCR:
    case Op::EORI_SR:
        return 20;
    case Op::MOVE_CCR:
    case Op::MOVE_SR:
        return 12 + ea68000(in.src.mode, in.size);
    case Op::MOVE_FROM_SR:
        if (in.dst.mode == Mode::Dn) {
            return 6;
        }
        return 8 + ea68000(in.dst.mode, in.size);
    case Op::CHK:
        return 10 + ea68000(in.src.mode, in.size);
    case Op::EXG:
        return 6;
    case Op::EXT:
        return 4;
    case Op::LINK:
        return 16;
    case Op::UNLK:
        return 12;
    case Op::MOVE_USP:
        return 4;
    case Op::NOP:
        return 4;
    case Op::RESET:
        return 132;
    case Op::RTE:
        return 20;
    case Op::RTR:
        return 20;
    case Op::RTS:
        return 16;
    case Op::STOP:
        return 4;
    case Op::SWAP:
        return 4;
    case Op::TRAPV:
        return 4;
    case Op::MOVEP:
        return long_size ? 24 : 16;
    case Op::TRAP:
        return 34;
    case Op::ALine:
        return 0;
    default:
        return fallback;
    }
}

// Full-format index word: the number of base and outer displacement words.
inline u32 full_disp_words(u16 ext) {
    const u32 base_size = (ext >> 4) & 3;
    const u32 base_words = base_size == 3 ? 2 : (base_size == 2 ? 1 : 0);
    const u32 sel = ext & 7;
    const u32 outer_size = sel & 3;
    const u32 outer_words =
        sel == 0 ? 0 : (outer_size == 3 ? 2 : (outer_size == 2 ? 1 : 0));
    return base_words + outer_words;
}

inline u32 fea020(const Ea& ea, Size size) {
    switch (ea.mode) {
    case Mode::Dn:
    case Mode::An:
    case Mode::None:
        return 0;
    case Mode::AnInd:
    case Mode::AnPost:
    case Mode::AbsW:
        return 4;
    case Mode::AnPre:
    case Mode::AnDisp:
    case Mode::PcDisp:
        return 5;
    case Mode::AbsL:
        return 4;
    case Mode::Imm:
        return size == Size::Long ? 4 : 2;
    case Mode::AnIndex:
    case Mode::PcIndex:
        if ((ea.ext & 0x0100) == 0) {
            return 7;
        }
        return 9 + 2 * full_disp_words(ea.ext);
    }
    return 0;
}

inline u32 cea020(Mode mode) {
    switch (mode) {
    case Mode::AnInd:
    case Mode::AnPost:
    case Mode::AnDisp:
    case Mode::PcDisp:
    case Mode::AbsW:
        return 2;
    case Mode::AnIndex:
    case Mode::PcIndex:
    case Mode::AbsL:
        return 4;
    default:
        return 0;
    }
}

inline u32 store020(Mode mode) {
    switch (mode) {
    case Mode::AnInd:
    case Mode::AnPost:
    case Mode::AbsW:
        return 2;
    case Mode::AnPre:
    case Mode::AnDisp:
    case Mode::PcDisp:
        return 3;
    case Mode::AbsL:
        return 4;
    case Mode::AnIndex:
    case Mode::PcIndex:
        return 5;
    default:
        return 0;
    }
}

inline u32 movem020(const Insn& in) {
    const bool store = in.src.mode == Mode::Imm;
    const Mode mode = store ? in.dst.mode : in.src.mode;
    const u32 mask = store ? in.src.value : in.dst.value;
    const u32 regs = bits_in(mask);
    if (store) {
        return 4 + 3 * regs;
    }
    return 8 + 4 * regs + cea020(mode);
}

inline u32 bitfield020(Op op) {
    switch (op) {
    case Op::BFTST: return 6;
    case Op::BFEXTU: return 8;
    case Op::BFEXTS: return 8;
    case Op::BFINS: return 10;
    case Op::BFFFO: return 20;
    case Op::BFCHG: return 12;
    case Op::BFCLR: return 12;
    case Op::BFSET: return 12;
    default: return 0;
    }
}

inline u32 cycles020(const Insn& in) {
    const u32 fallback = 2u * in.words + 2u;
    switch (in.op) {
    case Op::MOVE:
        if (in.dst.mode == Mode::Dn || in.dst.mode == Mode::An) {
            return 2 + fea020(in.src, in.size);
        }
        return 2 + fea020(in.src, in.size) + store020(in.dst.mode);
    case Op::MOVEA:
        return 2 + fea020(in.src, in.size);
    case Op::MOVEQ:
    case Op::EXG:
    case Op::NOP:
        return 2;
    case Op::ADDQ:
    case Op::SUBQ:
        if (in.dst.mode == Mode::Dn || in.dst.mode == Mode::An) {
            return 2;
        }
        return 4 + fea020(in.dst, in.size);
    case Op::ADD:
    case Op::SUB:
    case Op::AND:
    case Op::OR:
    case Op::EOR:
    case Op::CMP:
    case Op::ADDA:
    case Op::SUBA:
    case Op::CMPA:
        if (in.dst.mode == Mode::Dn || in.dst.mode == Mode::An) {
            return 2 + fea020(in.src, in.size);
        }
        return 4 + fea020(in.dst, in.size);
    case Op::TST:
        return 2 + fea020(in.dst, in.size);
    case Op::ADDI:
    case Op::SUBI:
    case Op::ANDI:
    case Op::ORI:
    case Op::EORI:
    case Op::CMPI: {
        const u32 imm = fea020(in.src, in.size);
        if (in.dst.mode == Mode::Dn) {
            return 2 + imm;
        }
        return 4 + imm + fea020(in.dst, in.size);
    }
    case Op::CLR:
    case Op::NEG:
    case Op::NOT:
        if (in.dst.mode == Mode::Dn) {
            return 2;
        }
        return 4 + fea020(in.dst, in.size);
    case Op::EXT:
    case Op::EXTB:
    case Op::SWAP:
        return 4;
    case Op::MULU:
    case Op::MULS:
        return 27 + fea020(in.src, in.size);
    case Op::DIVU:
        return 44 + fea020(in.src, in.size);
    case Op::DIVS:
        return 56 + fea020(in.src, in.size);
    case Op::MULL:
        return 43 + fea020(in.src, in.size);
    case Op::DIVL:
        return (muldiv_spec(in.extra[0]).is_signed ? 90u : 78u) +
               fea020(in.src, in.size);
    case Op::LSL:
    case Op::LSR:
    case Op::ASR:
    case Op::ROL:
    case Op::ROR:
    case Op::ASL:
    case Op::ROXL:
    case Op::ROXR:
        if (in.dst.mode != Mode::Dn) {
            return 6 + fea020(in.dst, in.size);
        }
        switch (in.op) {
        case Op::ASL: return 8;
        case Op::ROXL:
        case Op::ROXR: return 12;
        default: return 4;
        }
    case Op::BTST:
    case Op::BCHG:
    case Op::BCLR:
    case Op::BSET:
        if (in.dst.mode == Mode::Dn) {
            return 4;
        }
        return (in.op == Op::BTST ? 4u : 6u) + fea020(in.dst, in.size);
    case Op::BFTST:
    case Op::BFEXTU:
    case Op::BFEXTS:
    case Op::BFINS:
    case Op::BFFFO:
    case Op::BFCHG:
    case Op::BFCLR:
    case Op::BFSET: {
        const u32 base = bitfield020(in.op);
        if (in.dst.mode == Mode::Dn) {
            return base;
        }
        return base + 7 + cea020(in.dst.mode);
    }
    case Op::Bcc:
        return 6;
    case Op::BRA:
        return 6;
    case Op::BSR:
        return 7;
    case Op::DBcc:
        return 6;
    case Op::Scc:
        if (in.dst.mode == Mode::Dn) {
            return 4;
        }
        return 6 + fea020(in.dst, in.size);
    case Op::JMP:
        return 4 + cea020(in.src.mode);
    case Op::JSR:
        return 7 + cea020(in.src.mode);
    case Op::LEA:
        return 2 + cea020(in.src.mode);
    case Op::PEA:
        return 5 + cea020(in.src.mode);
    case Op::RTS:
        return 10;
    case Op::RTD:
        return 10;
    case Op::RTR:
        return 14;
    case Op::RTE:
        return 20;
    case Op::LINK:
        return 5;
    case Op::UNLK:
        return 6;
    case Op::MOVEM:
        return movem020(in);
    case Op::MOVE_SR:
    case Op::MOVE_CCR:
        return 8 + fea020(in.src, in.size);
    case Op::MOVE_FROM_SR:
    case Op::MOVE_FROM_CCR:
        return 4 + fea020(in.dst, in.size);
    case Op::ORI_SR:
    case Op::ANDI_SR:
    case Op::EORI_SR:
    case Op::ORI_CCR:
    case Op::ANDI_CCR:
    case Op::EORI_CCR:
        return 12;
    case Op::MOVEC:
        return 6;
    case Op::MOVES:
        return 8 + fea020(in.dst, in.size);
    case Op::CAS:
        return 12 + fea020(in.dst, in.size);
    case Op::CAS2:
        return 24;
    case Op::ABCD:
    case Op::SBCD:
    case Op::ADDX:
    case Op::SUBX:
        return in.src.mode == Mode::AnPre ? 16 : 4;
    case Op::CMPM:
        return 8;
    case Op::PACK:
    case Op::UNPK:
        return in.src.mode == Mode::AnPre ? 13 : 6;
    case Op::CHK:
        return 8 + fea020(in.src, in.size);
    case Op::CHK2:
        return 18 + fea020(in.src, in.size);
    case Op::CMP2:
        return 16 + fea020(in.src, in.size);
    case Op::TRAP:
        return 20;
    case Op::ALine:
        return 0;
    default:
        return fallback;
    }
}

// What an operand's address adds to an instruction on the 68040, over the
// modes that take the shortest time.
inline u32 ea040(const Ea& ea) {
    switch (ea.mode) {
    case Mode::PcDisp:
        return 2;
    case Mode::AnIndex:
    case Mode::PcIndex: {
        const u32 from_pc = ea.mode == Mode::PcIndex ? 2 : 0;
        if ((ea.ext & 0x0100) == 0) {
            return 2 + from_pc;
        }
        const u32 indirect = ea.ext & 7;
        if (indirect == 0) {
            return 6;
        }
        return 9 + ((indirect & 3) > 1 ? 1 : 0) + ((indirect & 4) != 0 ? 1 : 0);
    }
    default:
        return 0;
    }
}

inline u32 movem040(const Insn& in) {
    const bool store = in.src.mode == Mode::Imm;
    const u32 mask = store ? in.src.value : in.dst.value;
    const Ea& ea = store ? in.dst : in.src;
    // Without a data register in the list the time is as with one.
    const u32 regs = bits_in(mask) + ((mask & (ea.mode == Mode::AnPre ? 0xFF00 : 0xFF)) == 0);
    const u32 indexed = ea.mode == Mode::AnIndex || ea.mode == Mode::PcIndex ? 7 : 0;
    return (store ? 2 : 3) + regs + indexed;
}

// The time of an FOP in the floating-point unit's longest stage.
inline u32 float_operation040(const FloatCommand& c) {
    constexpr u32 kSoftware = 150;   // what the exception of any takes
    constexpr u32 kFunction = 400;   // the functions and FMOD and FREM
    if (c.constant) {
        return kSoftware;
    }
    const u32 operation = c.operation >= 0x40 ? c.operation & 0x3B : c.operation;
    u32 time = 0;
    switch (operation) {
    case 0x00:
    case 0x18:
    case 0x1A: time = 2; break;                 // FMOVE, FABS, FNEG
    case 0x22:
    case 0x28:
    case 0x38:
    case 0x3A: time = 3; break;                 // FADD, FSUB, FCMP, FTST
    case 0x23: time = 5; break;                 // FMUL
    case 0x20: time = 38; break;                // FDIV
    case 0x04: time = 103; break;               // FSQRT
    case 0x01:
        time = c.operation >= 0x40 ? 103 : kSoftware;  // FSSQRT, or FINT
        break;
    case 0x03:
    case 0x1E:
    case 0x1F:
    case 0x24:
    case 0x26:
    case 0x27: time = kSoftware; break;         // FINTRZ, FGETEXP to FSGLMUL
    default: time = kFunction; break;
    }
    if (!c.from_ea) {
        return time;
    }
    switch (c.format) {
    case FloatFormat::Byte:
    case FloatFormat::Word:
    case FloatFormat::Long: return time > 11 ? time : 11;
    case FloatFormat::Extended: return time > 4 ? time : 4;
    case FloatFormat::Packed: return time + 1200;
    default: return time > 3 ? time : 3;
    }
}

inline u32 float_store040(const Insn& in) {
    const u32 indexed = ea040(in.dst);
    switch (float_command(in.extra[0]).format) {
    case FloatFormat::Byte:
    case FloatFormat::Word:
    case FloatFormat::Long: return 9 + indexed;
    case FloatFormat::Extended: return 4 + indexed;
    case FloatFormat::Packed:
    case FloatFormat::PackedK: return 1500 + indexed;
    default: return 3 + indexed;
    }
}

// How many registers an FMOVEM moves: a list in a data register is not known
// until the instruction runs, and taken to name the six a function keeps.
inline u32 float_registers(u16 command) {
    return (command & 0x0800) != 0 ? 6 : bits_in(command & 0xFF);
}

inline u32 cycles040(const Insn& in) {
    const u32 fallback = 2u * in.words;
    const bool dst_memory = in.dst.mode != Mode::Dn && in.dst.mode != Mode::An;
    const bool by_register = in.src.mode == Mode::Dn;
    const u32 src = ea040(in.src);
    const u32 dst = ea040(in.dst);
    switch (in.op) {
    case Op::MOVE:
    case Op::MOVEA: {
        const bool between = dst_memory && in.src.mode != Mode::Dn && in.src.mode != Mode::An &&
                             in.src.mode != Mode::Imm;
        return 1 + (between ? 1 : 0) + src + dst;
    }
    case Op::MOVEQ:
    case Op::EXG:
    case Op::EXT:
    case Op::EXTB:
    case Op::ADDQ:
    case Op::SUBQ:
    case Op::ADD:
    case Op::SUB:
    case Op::AND:
    case Op::OR:
    case Op::EOR:
    case Op::CMP:
    case Op::CMPA:
    case Op::TST:
    case Op::ADDI:
    case Op::SUBI:
    case Op::ANDI:
    case Op::ORI:
    case Op::EORI:
    case Op::CMPI:
    case Op::CLR:
    case Op::NEG:
    case Op::NEGX:
    case Op::NOT:
        return 1 + src + dst;
    case Op::ADDA:
    case Op::SUBA:
        return (by_register || in.src.mode == Mode::Imm ? 1 : 2) + src;
    case Op::SWAP:
        return 2;
    case Op::MULU:
        return 14 + src;
    case Op::MULS:
        return 16 + src;
    case Op::MULL:
        return 20 + src;
    case Op::DIVU:
    case Op::DIVS:
        return 27 + src;
    case Op::DIVL:
        return 44 + src;
    case Op::ASR:
    case Op::LSL:
    case Op::LSR:
        return dst_memory ? 2 + dst : (by_register ? 3 : 2);
    case Op::ASL:
    case Op::ROL:
    case Op::ROR:
        return dst_memory ? 3 + dst : (by_register ? 4 : 3);
    case Op::ROXL:
    case Op::ROXR:
        return dst_memory ? 2 + dst : (by_register ? 6 : 5);
    case Op::BTST:
        return (by_register ? 2 : 1) + dst;
    case Op::BCHG:
    case Op::BCLR:
    case Op::BSET:
        return (by_register ? 4 : 3) + dst;
    case Op::BFTST:
        return dst_memory ? 9 + dst : 3;
    case Op::BFEXTU:
    case Op::BFEXTS:
        return dst_memory ? 9 + dst : 4;
    case Op::BFINS:
        return dst_memory ? 9 + dst : 5;
    case Op::BFCHG:
    case Op::BFCLR:
    case Op::BFSET:
        return dst_memory ? 10 + dst : 6;
    case Op::BFFFO:
        return dst_memory ? 11 + dst : 6;
    case Op::Bcc:
    case Op::BRA:
    case Op::BSR:
        return 2;
    case Op::DBcc:
        return 3;
    case Op::Scc:
        return 2 + dst;
    case Op::JMP:
    case Op::JSR:
        return 3 + (src != 0 ? src + 1 : (in.src.mode == Mode::AnDisp ? 1 : 0));
    case Op::LEA:
        return src != 0 ? src + 2 : (in.src.mode == Mode::AnDisp ? 2 : 1);
    case Op::PEA:
        return 2 + src;
    case Op::RTS:
        return 5;
    case Op::RTD:
        return 6;
    case Op::RTR:
        return 7;
    case Op::RTE:
        return 13;
    case Op::LINK:
        return 3;
    case Op::UNLK:
        return 2;
    case Op::MOVEM:
        return movem040(in);
    case Op::MOVEP:
        if (memory_operand(in.dst.mode)) {
            return in.size == Size::Long ? 13 : 11;
        }
        return in.size == Size::Long ? 10 : 7;
    case Op::MOVE_SR:
        return 10 + src;
    case Op::MOVE_CCR:
        return 2 + src;
    case Op::MOVE_FROM_SR:
        return 3 + dst;
    case Op::MOVE_FROM_CCR:
        return 2 + dst;
    case Op::ORI_SR:
    case Op::ANDI_SR:
    case Op::EORI_SR:
        return 9;
    case Op::ORI_CCR:
    case Op::ANDI_CCR:
    case Op::EORI_CCR:
        return 4;
    case Op::MOVE_USP:
        return in.src.mode == Mode::An ? 7 : 3;
    case Op::MOVEC:
        return (in.opcode & 1) != 0 ? 7 : 11;
    case Op::MOVES:
        return reg_spec(in.extra[0]).flag ? 13 + dst : 20 + dst;
    case Op::CAS:
        return 36;
    case Op::CAS2:
        return 56;
    case Op::TAS:
        return dst_memory ? 26 + dst : 2;
    case Op::ABCD:
    case Op::SBCD:
    case Op::NBCD:
        return 3 + dst;
    case Op::ADDX:
    case Op::SUBX:
        return in.src.mode == Mode::AnPre ? 3 : 1;
    case Op::CMPM:
        return 3;
    case Op::PACK:
        return 3;
    case Op::UNPK:
        return 4;
    case Op::CHK:
        return (in.src.mode == Mode::Dn || in.src.mode == Mode::Imm ? 8 : 9) + src;
    case Op::CHK2:
        return 11 + src;
    case Op::CMP2:
        return 13 + src;
    case Op::TRAP:
        return 16;
    case Op::TRAPcc:
    case Op::TRAPV:
        return 5;
    case Op::NOP:
        return 8;
    case Op::RESET:
        return 521;
    case Op::ALine:
        return 0;
    case Op::MOVE16:
        return 8;
    case Op::CINV:
    case Op::CPUSH:
        return (in.opcode >> 3 & 3) == 2 ? 266 : 9;
    case Op::PFLUSH:
        return 11;
    case Op::PTEST:
        return 25;
    case Op::FOP:
        return float_operation040(float_command(in.extra[0])) + src;
    case Op::FSTORE:
        return float_store040(in);
    case Op::FMOVE_CTL:
        return 2 + 2 * bits_in(in.extra[0] >> 10 & 7);
    case Op::FMOVEM:
        return 14 + 3 * float_registers(in.extra[0]);
    case Op::FBcc:
        return in.cond == 0 ? 6 : 7;
    case Op::FDBcc:
        return 11;
    case Op::FScc:
        return 5 + dst;
    case Op::FTRAPcc:
        return 6;
    case Op::FSAVE:
        return 12;
    case Op::FRESTORE:
        return 13;
    default:
        return fallback;
    }
}

}

// Clock cycles of in on model, a branch counted as taken (Bcc and BRA to the
// target, DBcc going round), data-dependent times at the documented maximum.
inline u32 cycles(const Insn& in, CpuModel model) {
    switch (model) {
    case CpuModel::M68000: return detail::cycles68000(in);
    case CpuModel::M68040: return detail::cycles040(in);
    default: return detail::cycles020(in);
    }
}

// The same for the branch not taken (Bcc falling through, DBcc ending or
// its condition true); other instructions as cycles().
inline u32 fall_cycles(const Insn& in, CpuModel model) {
    if (model == CpuModel::M68000) {
        if (in.op == Op::Bcc) {
            return in.size == Size::Byte ? 8 : 12;
        }
        if (in.op == Op::DBcc) {
            return 14;
        }
        return detail::cycles68000(in);
    }
    if (model == CpuModel::M68040) {
        switch (in.op) {
        case Op::Bcc: return 3;
        case Op::DBcc: return 4;
        case Op::FBcc: return 6;
        default: return detail::cycles040(in);
        }
    }
    if (in.op == Op::Bcc) {
        return 4;
    }
    if (in.op == Op::DBcc) {
        return 10;
    }
    return detail::cycles020(in);
}

// Chip bus accesses of an instruction, from the tables' (r/w) columns.
struct Accesses {
    u8 fetch;  // instruction stream words read; 0 but on the 68000 (cache-hit assumption)
    u8 src;    // through the source effective address
    u8 dst;    // through the destination (a read-modify-write counts both the read and the write)
    u8 stack;  // implicit through A7: JSR/BSR/RTS/RTR/RTE/PEA/LINK/UNLK/TRAP
    constexpr u32 total() const { return u32{fetch} + src + dst + stack; }
};

namespace detail {

inline u8 sat8(u32 n) {
    return static_cast<u8>(n > 0xFF ? 0xFF : n);
}

// Bus accesses of one read or write of ea; 0 for a register or immediate.
inline u32 operand_access(const Ea& ea, Size size, CpuModel model) {
    if (!memory_operand(ea.mode)) {
        return 0;
    }
    return model == CpuModel::M68000 && size == Size::Long ? 2 : 1;
}

inline u32 read_modify_write(const Ea& ea, Size size, CpuModel model) {
    return 2 * operand_access(ea, size, model);
}

// The 68000 reads the destination before writing for CLR, Scc and MOVE from
// SR; the 68020 and the 68040 write it only.
inline u32 written_dst(const Insn& in, CpuModel model) {
    if (model == CpuModel::M68000) {
        return read_modify_write(in.dst, in.size, model);
    }
    return operand_access(in.dst, in.size, model);
}

struct OperandAccesses {
    u32 src;
    u32 dst;
};

// MOVEM's mask word is decoded into the immediate operand.
inline OperandAccesses movem_accesses(const Insn& in, CpuModel model) {
    const bool store = in.src.mode == Mode::Imm;
    const u32 regs = bits_in(store ? in.src.value : in.dst.value);
    if (from_68020(model)) {
        return store ? OperandAccesses{0, regs} : OperandAccesses{regs, 0};
    }
    const u32 bus = regs * (in.size == Size::Long ? 2 : 1);
    return store ? OperandAccesses{0, bus} : OperandAccesses{bus + 1, 0};
}

// MOVEP transfers one byte per bus access on both processors.
inline OperandAccesses movep_accesses(const Insn& in) {
    const u32 n = in.size == Size::Long ? 4 : 2;
    return memory_operand(in.dst.mode) ? OperandAccesses{0, n} : OperandAccesses{n, 0};
}

// A floating-point operand goes a long at a time.
inline u32 float_accesses(const Ea& ea, FloatFormat format) {
    return memory_operand(ea.mode) ? (float_format_bytes(format) + 3) / 4 : 0;
}

inline OperandAccesses operand_accesses(const Insn& in, CpuModel model) {
    const Size size = in.size;
    switch (in.op) {
    case Op::MOVE:
    case Op::MOVEA:
        return {operand_access(in.src, size, model), operand_access(in.dst, size, model)};
    case Op::MOVE_FROM_SR:
    case Op::MOVE_FROM_CCR:
    case Op::CLR:
    case Op::Scc:
        return {0, written_dst(in, model)};
    case Op::MOVE_SR:
    case Op::MOVE_CCR:
    case Op::ADDA:
    case Op::SUBA:
    case Op::CMP:
    case Op::CMPA:
    case Op::CHK:
    case Op::MULU:
    case Op::MULS:
    case Op::DIVU:
    case Op::DIVS:
    case Op::MULL:
    case Op::DIVL:
        return {operand_access(in.src, size, model), 0};
    case Op::CMP2:
    case Op::CHK2:
        // The two bounds, one after the other.
        return {2 * operand_access(in.src, size, model), 0};
    case Op::CMPI:
    case Op::TST:
    case Op::BTST:
    case Op::MOVES:
    case Op::BFTST:
    case Op::BFEXTU:
    case Op::BFEXTS:
    case Op::BFFFO:
        return {0, operand_access(in.dst, size, model)};
    case Op::ADD:
    case Op::SUB:
    case Op::AND:
    case Op::OR:
    case Op::EOR:
    case Op::ADDX:
    case Op::SUBX:
    case Op::ABCD:
    case Op::SBCD:
        return {operand_access(in.src, size, model),
                read_modify_write(in.dst, size, model)};
    case Op::ADDI:
    case Op::SUBI:
    case Op::ANDI:
    case Op::ORI:
    case Op::EORI:
    case Op::ADDQ:
    case Op::SUBQ:
    case Op::NEG:
    case Op::NEGX:
    case Op::NOT:
    case Op::NBCD:
    case Op::TAS:
    case Op::BCHG:
    case Op::BCLR:
    case Op::BSET:
    case Op::BFCHG:
    case Op::BFCLR:
    case Op::BFSET:
    case Op::BFINS:
    case Op::ASL:
    case Op::ASR:
    case Op::LSL:
    case Op::LSR:
    case Op::ROL:
    case Op::ROR:
    case Op::ROXL:
    case Op::ROXR:
        return {0, read_modify_write(in.dst, size, model)};
    case Op::CMPM:
    case Op::PACK:
    case Op::UNPK:
        return {operand_access(in.src, size, model), operand_access(in.dst, size, model)};
    case Op::MOVEM:
        return movem_accesses(in, model);
    case Op::MOVEP:
        return movep_accesses(in);
    case Op::CAS:
        return {0, read_modify_write(in.dst, size, model)};
    case Op::MOVE16:
        return {4, 4};
    case Op::FOP:
        return {float_accesses(in.src, float_command(in.extra[0]).format), 0};
    case Op::FSTORE:
        return {0, float_accesses(in.dst, float_command(in.extra[0]).format)};
    case Op::FMOVE_CTL: {
        const u32 count = bits_in(in.extra[0] >> 10 & 7);
        return {memory_operand(in.src.mode) ? count : 0, memory_operand(in.dst.mode) ? count : 0};
    }
    case Op::FMOVEM: {
        const u32 longs = 3 * float_registers(in.extra[0]);
        return {memory_operand(in.src.mode) ? longs : 0, memory_operand(in.dst.mode) ? longs : 0};
    }
    case Op::FScc:
    case Op::FSAVE:
        return {0, memory_operand(in.dst.mode) ? 1u : 0u};
    case Op::FRESTORE:
        return {1, 0};
    default:
        return {0, 0};
    }
}

inline u32 fetch68000(const Insn& in) {
    switch (in.op) {
    case Op::ALine:
        return 0;
    case Op::STOP:
        return 1;  // Table 8-13 lists STOP as 4(1/0).
    case Op::Bcc:
    case Op::BRA:
    case Op::BSR:
    case Op::DBcc:
    case Op::JMP:
    case Op::JSR:
    case Op::RTS:
    case Op::RTR:
    case Op::RTE:
    case Op::TRAP:
        return in.words > 2 ? in.words : 2;
    default:
        return in.words;
    }
}

inline u32 stack68000(const Insn& in) {
    switch (in.op) {
    case Op::JSR:
    case Op::BSR:
    case Op::PEA:
    case Op::LINK:
    case Op::UNLK:
    case Op::RTS:
        return 2;
    case Op::RTR:
    case Op::RTE:
    case Op::TRAP:
        return 3;
    default:
        return 0;
    }
}

inline u32 stack020(const Insn& in) {
    switch (in.op) {
    case Op::JSR:
    case Op::BSR:
    case Op::PEA:
    case Op::LINK:
    case Op::UNLK:
    case Op::RTS:
    case Op::RTD:
        return 1;
    case Op::RTR:
    case Op::RTE:
    case Op::TRAP:
        return 2;
    default:
        return 0;
    }
}

inline Accesses accesses68000(const Insn& in) {
    const OperandAccesses ops = operand_accesses(in, CpuModel::M68000);
    return Accesses{sat8(fetch68000(in)), sat8(ops.src), sat8(ops.dst),
                    sat8(stack68000(in))};
}

inline Accesses accesses020(const Insn& in) {
    const OperandAccesses ops = operand_accesses(in, CpuModel::M68020);
    return Accesses{0, sat8(ops.src), sat8(ops.dst), sat8(stack020(in))};
}

}

// Chip bus accesses of in, a branch counted as taken as in cycles().
inline Accesses accesses(const Insn& in, CpuModel model) {
    return model == CpuModel::M68000 ? detail::accesses68000(in) : detail::accesses020(in);
}

}
