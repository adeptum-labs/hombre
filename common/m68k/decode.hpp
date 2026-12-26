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

// Decoder for the 68000 instruction set and the instructions the 68020
// adds beyond it, its full-format addressing modes and long branches, and
// the F-line instructions of the 68040: its floating-point unit, MOVE16 and
// the ones for the caches and the address translation. One instruction at a
// time.
//
// The opcode word alone fixes the operation, the sizes, every register
// number and every addressing mode, so the 65536 opcode words are
// classified once into a table and decode() only reads the extension words
// that follow. How many words those are depends on the model and, for a
// 68020 full-format operand, on the first extension word. Opcodes that the
// model does not have decode as Op::Illegal; the A-line and F-line opcode
// groups decode as Op::ALine and Op::FLine. The table holds nothing of the
// 68040's F-line opcodes: decode_line_f() takes those apart, as most of what
// they do is in the word after the opcode.
//
// The table is a plain array in static storage, filled by decode_init().
// There is no function-local static and so no initialisation guard. Call
// decode_init() once before the first decode(); decode() also calls it if
// nobody has, which is fine from one thread but not safe to race.
//
// decode() is total: it reads only inside the memory it is given, reads at
// most eleven words (22 bytes), and has no unbounded loops.
//
// How an Insn is laid out
// -----------------------
// op, size   The operation and the size it works on. Size::None for
//            instructions without a size. For ADDA, SUBA, CMPA and MOVEA the
//            size is that of the source (Word or Long). MULU, MULS, DIVU
//            and DIVS are Word, CHK is Word or Long, MULL and DIVL are
//            Long, CAS, CMP2 and CHK2 are Byte, Word or Long, LEA and PEA
//            are Long, SWAP is Word, EXT is Word or Long, Scc, TAS, NBCD,
//            ABCD, SBCD, PACK and UNPK are Byte. MOVEQ and EXG are Long.
//            Bcc, BRA and BSR are Byte for the 8-bit displacement, Word
//            for the 16-bit one and Long for the 68020's 32-bit one. BTST,
//            BCHG, BCLR and BSET are Long on a data register and Byte on
//            memory. Shifts and rotates of memory are Word. MOVE_FROM_CCR,
//            STOP and the moves to and from SR and CCR are Word, except
//            ORI/ANDI/EORI to CCR (Byte). LINK is Word or Long. MOVES is
//            Byte, Word or Long; TRAPcc is None without an immediate and
//            Word or Long with one. MOVE_USP, EXTB and MOVEC are Long.
//            UNLK, TRAP, RESET, NOP, RTE, RTR, RTS, TRAPV, RTD, JMP, JSR,
//            the bit field group and the Illegal, ALine and FLine entries
//            are None.
// opcode     The first word as fetched.
// words      The length in 16-bit words, opcode included: 1 to 11. The
//            68000 set gives at most 5; in the 68020 a full-format operand
//            brings up to 5 words, so two of them and the opcode make 11.
//            Illegal, ALine and FLine are always 1.
// cond       The condition field (bits 11-8) of Bcc, DBcc, Scc and TRAPcc,
//            0 to 15 as in the opcode (0 true, 1 false, 2 HI ... 15 LE).
//            BRA is 0 and BSR is 1 by the same rule. 0 for everything else.
// count      The data that sits inside the opcode word: 1 to 8 for ADDQ,
//            SUBQ and the immediate-count shifts and rotates (a count field
//            of 0 means 8), the vector 0 to 15 for TRAP, and 1 for a shift
//            or rotate of memory, which moves by one bit. 0 for everything
//            else, including register-count shifts.
//
// Operands. src and dst are given in assembly order, <src>,<dst>. An
// instruction with a single operand keeps it in dst, except JMP, JSR and
// PEA (the operand is only an address) and MOVE_SR / MOVE_CCR (the operand
// is read), which keep it in src. An unused operand has Mode::None and
// zeroes in reg, value and ext.
//
// Ea::reg    The register number 0 to 7 for Dn, An, AnInd, AnPost, AnPre,
//            AnDisp and AnIndex. 0 for every other mode.
// Ea::value  By mode:
//            Dn, An, AnInd, AnPost, AnPre  not used (0)
//            AnDisp, PcDisp   the 16-bit displacement, sign-extended
//            AnIndex, PcIndex the 8-bit displacement of a brief index
//                             word, sign-extended; for a 68020
//                             full-format word the base displacement, 0
//                             when null, a sign-extended word or a long
//            AbsW             the 16-bit address, sign-extended
//            AbsL             the 32-bit address
//            Imm              the immediate or the field the operand stands
//                             for, see below
//            A PC-relative displacement (PcDisp, PcIndex, and the branch
//            forms below) counts from the address of the extension word
//            that holds it. For a branch, DBcc, or a PC-relative operand
//            right after the opcode that is the instruction address + 2;
//            after another extension word (MOVEM's mask) it is that much
//            further on. The 8-bit displacement inside a short branch
//            counts from instruction address + 2 as well.
// Ea::ext    For AnIndex and PcIndex the index word as fetched. A brief
//            word carries bit 15 An (1) or Dn (0), bits 14-12 the index
//            register, bit 11 a long (1) or sign-extended word (0) index
//            and bits 7-0 the displacement already in value; the 68000
//            ignores the 68020 scale in bits 10-9 and full-format bit 8.
//            A full-format word carries bit 15 An or Dn, bits 14-12 the
//            index register, bit 11 a long or word index, bits 10-9 the
//            scale as 1, 2, 4 or 8, bit 7 the base suppress, bit 6 the
//            index suppress, bits 5-4 the base displacement size, bit 3
//            ignored and bits 2-0 the index/indirect selection. 0 for
//            every other mode.
// Ea::ext_at The byte offset from the opcode word of the first extension
//            word the operand reads, 0 when it reads none. A PC-relative
//            displacement counts from the address of this word.
// Ea::outer  The outer displacement of a full-format index word: 0 when
//            the selection names none or a null one, a sign-extended word
//            or a long otherwise.
// extra      The instruction's own extension words, which come before the
//            operands' and stay 0 for the 68000 set. MOVEC, MOVES, MULL,
//            DIVL, CAS, CMP2, CHK2, the bit field group and PACK/UNPK read
//            one; CAS2 reads two. control_spec(), reg_spec(), muldiv_spec(),
//            field_spec() and cas_spec() take them apart.
//
// Mode::Imm operands are used for more than immediate data:
//  - An immediate operand of an arithmetic or move instruction (MOVE, ADDI,
//    SUBI, CMPI, ORI, ANDI, EORI, ADD ... #, a source #<data>): value is the
//    data zero-extended to the instruction's size, so MOVE.B #-1 has value
//    0xFF; the translator sign-extends where the operation needs it.
//  - MOVEQ: src.value is the 8-bit data sign-extended to 32 bits.
//  - ADDQ, SUBQ, and the shifts and rotates with an immediate count: src
//    is Imm with value 1 to 8, equal to count.
//  - ORI/ANDI/EORI to CCR: src.value is the low byte of the extension
//    word. To SR and for STOP: src.value is the 16-bit word.
//  - BTST, BCHG, BCLR, BSET with a bit number: src.value is the low byte
//    of the extension word.
//  - MOVEM: the register mask word. Reg to memory: src is the mask and dst
//    the address. Memory to reg: src is the address and dst is the mask.
//    The mask word comes before the address's own extension words in the
//    stream. Bit 0 is D0 and bit 15 is A7, except for the -(An) form where
//    bit 0 is A7 and bit 15 is D0.
//  - LINK: src is An, dst is Imm with the displacement sign-extended, 16
//    bits on the 68000 and 32 on the 68020.
//
// Operand pairs by operation:
//  - Branches: Bcc, BRA and BSR have only dst, Mode::PcDisp, value the
//    sign-extended displacement; the target is instruction address + 2 +
//    value. A displacement byte of 0 in the opcode means a 16-bit
//    displacement follows (words 2, size Word); 0xFF is -1 on a 68000 and
//    a 32-bit displacement follows on a 68020 (words 3, size Long). DBcc
//    has src Dn (the counter) and dst PcDisp (16-bit displacement, same
//    target rule).
//  - Shifts and rotates: dst is Dn, src is Imm 1 to 8 (count the same) or
//    Dn holding the count (count 0). Shifts of memory have only dst and
//    count 1.
//  - MOVE_USP: either src An (A -> USP) with dst None, or src None with
//    dst An (USP -> A).
//  - MOVEP: reg to memory has src Dn, dst AnDisp; memory to reg has src
//    AnDisp, dst Dn.
//  - EXG: src and dst are the two registers (Dn or An), src the one in
//    bits 11-9 and dst the one in bits 2-0.
//  - CMPM: both operands AnPost. ABCD, SBCD, ADDX, SUBX: both Dn or both
//    AnPre, src the register in bits 2-0 and dst the one in bits 11-9.
//  - MOVE_FROM_SR has dst only; MOVE_SR and MOVE_CCR have src only.
//  - SWAP, EXT, UNLK: dst only.
//  - MOVE_FROM_CCR and MOVES: dst only. MOVES moves between a register and
//    the effective address; reg_spec() reads the register and the
//    direction from extra[0].
//  - EXTB: dst Dn only.
//  - CHK: src ea and dst Dn. LINK: src An and dst Imm, the displacement
//    sign-extended to 16 or 32 bits.
//  - RTD: dst Imm, the 16-bit displacement sign-extended.
//  - MOVEC: no operands. Bit 0 of the opcode is 1 for general register to
//    control register; control_spec() reads both registers from extra[0].
//  - TRAPcc: cond holds the condition; the Word and Long forms have src
//    Imm, the immediate the condition compares with.
//  - MULL and DIVL: src ea only; muldiv_spec() reads the two register
//    numbers and the signed and wide flags from extra[0].
//  - CAS: dst ea only; cas_spec() reads the two data registers from
//    extra[0]. CAS2 has no operands: cas_spec() reads a register pair and
//    an address flag and register from each of extra[0] and extra[1].
//  - CMP2 and CHK2: src ea only; reg_spec() reads the register from
//    extra[0], whose bit 11 makes the instruction CHK2.
//  - BFTST, BFEXTU, BFEXTS, BFFFO, BFCHG, BFCLR, BFSET and BFINS: dst ea
//    only; field_spec() reads the result or source register and the offset
//    and width from extra[0].
//  - PACK and UNPK: src and dst are Dn or AnPre, src the register in bits
//    2-0 and dst the one in bits 11-9; the adjustment is extra[0].
//
// The 68040's F-line instructions. extra[0] is the word after the opcode
// where there is one; size is Byte, Word or Long for an operand that is an
// integer of that size, Long for a single, and None for the rest.
//  - FOP: every instruction with a result in a floating-point register, and
//    FCMP and FTST. extra[0] is the command word, which float_command()
//    takes apart. src is the operand in memory, a data register or
//    immediate, and None when it is a floating-point register or a constant
//    of FMOVECR.
//  - FSTORE: FMOVE from a floating-point register to dst.
//  - FMOVE_CTL: FMOVE and FMOVEM of the control registers bits 12-10 of
//    extra[0] name, FPCR, FPSR and FPIAR, to dst if bit 13 is set and from
//    src otherwise.
//  - FMOVEM: the data registers, to dst or from src by the same bit. The
//    list in bits 7-0 has FP0 in bit 7, for -(An) in bit 0; with bit 11 set
//    bits 6-4 name the data register that holds the list instead.
//  - FBcc has dst as Bcc does, FDBcc src and dst as DBcc, but its
//    displacement counts from the word after the condition; FScc has dst,
//    FTRAPcc its immediate in src as TRAPcc. cond is the condition, 0 to 31.
//  - FSAVE has dst, FRESTORE src.
//  - An immediate of 8 or 12 bytes has its longs in src.value, src.outer
//    and imm_low, and so do two or three control registers.
//  - MOVE16: src and dst, both AnPost for the form with an extension word,
//    whose bits 14-12 name dst's register.
//  - CINV and CPUSH: bits 7-6 of the opcode are the caches, 1 data and 2
//    instruction, bits 4-3 what is left of them, a line, a page or all.
//    PFLUSH: bits 4-3 of the opcode are the form. src is the address
//    register that names the line or page, as AnInd, where one does; PTEST
//    has one always, and bit 5 of the opcode set for a read.

namespace hombre::m68k {

enum class Op : u8 { Illegal, ABCD, ADD, ADDA, ADDI, ADDQ, ADDX, AND, ANDI, ANDI_CCR, ANDI_SR,
  ASL, ASR, Bcc, BCHG, BCLR, BRA, BSET, BSR, BTST, CHK, CLR, CMP, CMPA, CMPI, CMPM, DBcc, DIVS,
  DIVU, EOR, EORI, EORI_CCR, EORI_SR, EXG, EXT, JMP, JSR, LEA, LINK, LSL, LSR, MOVE, MOVEA,
  MOVE_CCR, MOVE_FROM_SR, MOVE_SR, MOVE_USP, MOVEM, MOVEP, MOVEQ, MULS, MULU, NBCD, NEG, NEGX,
  NOP, NOT, OR, ORI, ORI_CCR, ORI_SR, PEA, RESET, ROL, ROR, ROXL, ROXR, RTE, RTR, RTS, SBCD,
  Scc, STOP, SUB, SUBA, SUBI, SUBQ, SUBX, SWAP, TAS, TRAP, TRAPV, TST, UNLK, ALine, FLine,
  MOVE_FROM_CCR, EXTB, RTD, MOVEC, MOVES, TRAPcc, MULL, DIVL, CAS, CAS2, CHK2, CMP2, BFTST,
  BFEXTU, BFCHG, BFEXTS, BFCLR, BFFFO, BFSET, BFINS, PACK, UNPK, FOP, FSTORE, FMOVE_CTL,
  FMOVEM, FBcc, FDBcc, FScc, FTRAPcc, FSAVE, FRESTORE, MOVE16, CINV, CPUSH, PFLUSH, PTEST };

enum class Size : u8 { None, Byte, Word, Long };

enum class Mode : u8 { Dn, An, AnInd, AnPost, AnPre, AnDisp, AnIndex, AbsW, AbsL, PcDisp, PcIndex,
  Imm, None };

struct Ea {
    Mode mode;
    u8 reg;
    u32 value;      // displacement, address or immediate, see above
    u16 ext;        // index word of AnIndex and PcIndex
    u8 ext_at = 0;  // byte offset from the opcode of the first extension word it reads
    u32 outer = 0;  // outer displacement of a full-format index word
};

struct Insn {
    Op op;
    Size size;
    Ea src;
    Ea dst;
    u8 cond;
    u8 count;
    u16 opcode;
    u8 words;
    u16 extra[2] = {0, 0};  // the instruction's own extension words, read before the operands'
    u32 imm_low = 0;        // the third long of a 12-byte immediate
};

// The extension word of MOVEC: address tells an address register from a
// data register, reg is its number, and control is the control register
// code the instruction names.
struct ControlSpec {
    bool address;
    u8 reg;
    u16 control;
};

inline ControlSpec control_spec(u16 w) {
    return ControlSpec{(w & 0x8000) != 0, static_cast<u8>((w >> 12) & 7),
                       static_cast<u16>(w & 0x0FFF)};
}

// The extension word of MOVES, CHK2 and CMP2: address and reg name the
// general register. flag is set for a MOVES whose register goes to memory,
// and for CHK2 rather than CMP2.
struct RegSpec {
    bool address;
    u8 reg;
    bool flag;
};

inline RegSpec reg_spec(u16 w) {
    return RegSpec{(w & 0x8000) != 0, static_cast<u8>((w >> 12) & 7), (w & 0x0800) != 0};
}

// The extension word of MULL and DIVL: low and high are the register
// numbers in bits 14-12 and 2-0, which MULL names Dl and Dh and DIVL Dq
// and Dr. is_signed selects the signed form, wide the 64-bit result of a
// MULL or the 64-bit dividend of a DIVL.
struct MulDivSpec {
    u8 low;
    u8 high;
    bool is_signed;
    bool wide;
};

inline MulDivSpec muldiv_spec(u16 w) {
    return MulDivSpec{static_cast<u8>((w >> 12) & 7), static_cast<u8>(w & 7),
                      (w & 0x0800) != 0, (w & 0x0400) != 0};
}

// The extension word of the bit field group: reg names the result or
// source register. A set offset_in_reg or width_in_reg takes that number
// from bits 8-6 or 2-0 instead; an immediate width of 0 stays 0 and is 32
// to the instruction.
struct FieldSpec {
    u8 reg;
    bool offset_in_reg;
    u8 offset;
    bool width_in_reg;
    u8 width;
};

inline FieldSpec field_spec(u16 w) {
    bool offset_in_reg = (w & 0x0800) != 0;
    bool width_in_reg = (w & 0x0020) != 0;
    return FieldSpec{static_cast<u8>((w >> 12) & 7), offset_in_reg,
                     static_cast<u8>(offset_in_reg ? ((w >> 6) & 7) : ((w >> 6) & 0x1F)),
                     width_in_reg,
                     static_cast<u8>(width_in_reg ? (w & 7) : (w & 0x1F))};
}

// The extension word of CAS, and either of the two of CAS2: compare and
// update are the Dc and Du registers, address tells an address register
// from a data one, and reg is the address register of CAS2.
struct CasSpec {
    u8 compare;
    u8 update;
    bool address;
    u8 reg;
};

inline CasSpec cas_spec(u16 w) {
    return CasSpec{static_cast<u8>(w & 7), static_cast<u8>((w >> 6) & 7),
                   (w & 0x8000) != 0, static_cast<u8>((w >> 12) & 7)};
}

// The formats of a floating-point operand, as a command word numbers them.
// PackedK is packed decimal with its k-factor in a data register, which only
// an FSTORE has.
enum class FloatFormat : u8 { Long, Single, Extended, Packed, Word, Double, Byte, PackedK };

constexpr u32 float_format_bytes(FloatFormat format) {
    switch (format) {
    case FloatFormat::Byte: return 1;
    case FloatFormat::Word: return 2;
    case FloatFormat::Long:
    case FloatFormat::Single: return 4;
    case FloatFormat::Double: return 8;
    default: return 12;
    }
}

// The command word of FOP and FSTORE. With from_ea the operand comes from
// the effective address and format says what it is; otherwise source is the
// floating-point register it comes from. constant is an FMOVECR, whose
// operation is the number of the constant. For an FSTORE, reg is the source
// and operation the k-factor.
struct FloatCommand {
    bool from_ea;
    bool constant;
    FloatFormat format;
    u8 source;
    u8 reg;
    u8 operation;
};

inline FloatCommand float_command(u16 w) {
    const u8 specifier = static_cast<u8>((w >> 10) & 7);
    const bool from_ea = (w & 0x4000) != 0;
    return FloatCommand{from_ea, (w & 0xFC00) == 0x5C00, static_cast<FloatFormat>(specifier),
                        specifier, static_cast<u8>((w >> 7) & 7), static_cast<u8>(w & 0x7F)};
}

// Fills the opcode table. Runs once; later calls return at once.
inline void decode_init();

// Decodes the instruction at pc. Returns false, with out set to an Illegal
// instruction of 0 words, if pc is odd or any word of the instruction lies
// outside memory. Otherwise returns true, and an opcode that is no
// instruction of the model yields Op::Illegal; the A-line and F-line
// groups yield Op::ALine and Op::FLine, each with words 1. model names the
// processor to decode for; all decode the 68000 set, the 68020 model adds its
// instructions, the full-format addressing modes and long branches, and the
// 68040 model its control registers and F-line instructions to those.
inline bool decode(const GuestMemory& mem, u32 pc, Insn& out,
                   CpuModel model = CpuModel::M68000);

namespace detail {

// How one operand's value is found. Ea reads whatever its mode needs.
enum class Ext : u8 { None, Opc, Ea, Word, WordS, Byte };

// What reading an operand's extension words came to. Reserved is a full
// extension word whose size or index/indirect selection is not valid.
enum class Fetched : u8 { Ok, Fault, Reserved };

// What the opcode word says about the instruction, before the extension
// words are read.
struct Spec {
    Op op = Op::Illegal;
    Size size = Size::None;
    Mode src_mode = Mode::None;
    Mode dst_mode = Mode::None;
    u8 src_reg = 0;
    u8 dst_reg = 0;
    Ext src_ext = Ext::None;
    Ext dst_ext = Ext::None;
    u8 cond = 0;
    u8 imm = 0;             // data held in the opcode word, used by Ext::Opc
    bool dst_first = false;  // the destination's words precede the source's
    bool imm_count = false;  // imm is also reported as Insn::count
    u8 pre = 0;              // own extension words read before the operands'
    bool m020 = false;       // only the 68020 has this instruction
};

// A Spec in seven bytes.
struct Entry {
    u8 op;
    u8 size_flags;  // Size in bits 0-1, dst_first in bit 2, imm_count in bit 3,
                    // pre in bits 4-5, m020 in bit 6
    u8 src;         // mode << 3 | reg
    u8 dst;
    u8 ext;         // source Ext in the low nibble, destination Ext in the high
    u8 cond;
    u8 imm;
};

constexpr u32 mode_bit(Mode m) {
    return 1u << static_cast<u32>(m);
}

constexpr u32 kDn = mode_bit(Mode::Dn);
constexpr u32 kAn = mode_bit(Mode::An);
constexpr u32 kAll = (1u << 12) - 1;
constexpr u32 kData = kAll & ~kAn;
constexpr u32 kDataAlt = kDn | mode_bit(Mode::AnInd) | mode_bit(Mode::AnPost) |
                         mode_bit(Mode::AnPre) | mode_bit(Mode::AnDisp) | mode_bit(Mode::AnIndex) |
                         mode_bit(Mode::AbsW) | mode_bit(Mode::AbsL);
constexpr u32 kMemAlt = kDataAlt & ~kDn;
constexpr u32 kControl = mode_bit(Mode::AnInd) | mode_bit(Mode::AnDisp) |
                         mode_bit(Mode::AnIndex) | mode_bit(Mode::AbsW) | mode_bit(Mode::AbsL) |
                         mode_bit(Mode::PcDisp) | mode_bit(Mode::PcIndex);
constexpr u32 kControlAlt = kControl & ~(mode_bit(Mode::PcDisp) | mode_bit(Mode::PcIndex));
constexpr u32 kMovemStore = (kControl & kDataAlt) | mode_bit(Mode::AnPre);
constexpr u32 kMovemLoad = kControl | mode_bit(Mode::AnPost);

// The 6-bit mode and register field of an opcode, or false if reserved.
inline bool ea_mode(u32 field, Mode& mode) {
    u32 m = (field >> 3) & 7;
    u32 r = field & 7;
    switch (m) {
    case 0: mode = Mode::Dn; return true;
    case 1: mode = Mode::An; return true;
    case 2: mode = Mode::AnInd; return true;
    case 3: mode = Mode::AnPost; return true;
    case 4: mode = Mode::AnPre; return true;
    case 5: mode = Mode::AnDisp; return true;
    case 6: mode = Mode::AnIndex; return true;
    default: break;
    }
    switch (r) {
    case 0: mode = Mode::AbsW; return true;
    case 1: mode = Mode::AbsL; return true;
    case 2: mode = Mode::PcDisp; return true;
    case 3: mode = Mode::PcIndex; return true;
    case 4: mode = Mode::Imm; return true;
    default: return false;
    }
}

inline bool uses_register(Mode m) {
    return static_cast<u32>(m) <= static_cast<u32>(Mode::AnIndex);
}

inline bool take_src(Spec& s, u32 field, u32 allowed) {
    Mode m = Mode::None;
    if (!ea_mode(field, m) || (allowed & mode_bit(m)) == 0) {
        return false;
    }
    s.src_mode = m;
    s.src_reg = uses_register(m) ? static_cast<u8>(field & 7) : 0;
    s.src_ext = Ext::Ea;
    return true;
}

inline bool take_dst(Spec& s, u32 field, u32 allowed) {
    Mode m = Mode::None;
    if (!ea_mode(field, m) || (allowed & mode_bit(m)) == 0) {
        return false;
    }
    s.dst_mode = m;
    s.dst_reg = uses_register(m) ? static_cast<u8>(field & 7) : 0;
    s.dst_ext = Ext::Ea;
    return true;
}

inline void set_src(Spec& s, Mode m, u32 reg, Ext e = Ext::None) {
    s.src_mode = m;
    s.src_reg = static_cast<u8>(reg);
    s.src_ext = e;
}

inline void set_dst(Spec& s, Mode m, u32 reg, Ext e = Ext::None) {
    s.dst_mode = m;
    s.dst_reg = static_cast<u8>(reg);
    s.dst_ext = e;
}

// The size field of bits 7-6 of the arithmetic, logic and shift groups.
inline bool size_field(u32 bits, Size& size) {
    switch (bits) {
    case 0: size = Size::Byte; return true;
    case 1: size = Size::Word; return true;
    case 2: size = Size::Long; return true;
    default: return false;
    }
}

inline Spec simple(Op op) {
    Spec s;
    s.op = op;
    return s;
}

inline Spec classify_bits(u32 w) {
    Spec s;
    if (w == 0x0CFC || w == 0x0EFC) {  // CAS2
        s.op = Op::CAS2;
        s.size = w == 0x0CFC ? Size::Word : Size::Long;
        s.pre = 2;
        s.m020 = true;
        return s;
    }
    switch (w & 0xFFC0) {
    case 0x0AC0:
    case 0x0CC0:
    case 0x0EC0: {  // CAS; the operand size is in bits 10-9
        u32 bits = (w >> 9) & 3;
        s.op = Op::CAS;
        s.size = bits == 1 ? Size::Byte : (bits == 2 ? Size::Word : Size::Long);
        s.pre = 1;
        s.m020 = true;
        return take_dst(s, w & 0x3F, kMemAlt) ? s : Spec{};
    }
    case 0x00C0:
    case 0x02C0:
    case 0x04C0: {  // CMP2, or CHK2 by bit 11 of the extension word
        u32 bits = (w >> 9) & 3;
        s.op = Op::CMP2;
        s.size = bits == 0 ? Size::Byte : (bits == 1 ? Size::Word : Size::Long);
        s.pre = 1;
        s.m020 = true;
        return take_src(s, w & 0x3F, kControl) ? s : Spec{};
    }
    default:
        break;
    }
    if ((w & 0x0F00) == 0x0E00) {  // MOVES
        Size size = Size::None;
        if (!size_field((w >> 6) & 3, size)) {
            return Spec{};
        }
        s.op = Op::MOVES;
        s.size = size;
        s.pre = 1;
        s.m020 = true;
        return take_dst(s, w & 0x3F, kMemAlt) ? s : Spec{};
    }
    if ((w & 0x0100) != 0) {
        u32 opmode = (w >> 6) & 7;
        if (((w >> 3) & 7) == 1) {  // MOVEP
            if (opmode < 4) {
                return Spec{};
            }
            s.op = Op::MOVEP;
            s.size = (opmode & 1) != 0 ? Size::Long : Size::Word;
            if (opmode < 6) {
                set_src(s, Mode::AnDisp, w & 7, Ext::Ea);
                set_dst(s, Mode::Dn, (w >> 9) & 7);
            } else {
                set_src(s, Mode::Dn, (w >> 9) & 7);
                set_dst(s, Mode::AnDisp, w & 7, Ext::Ea);
            }
            return s;
        }
        static const Op kOps[4] = {Op::BTST, Op::BCHG, Op::BCLR, Op::BSET};
        u32 type = (w >> 6) & 3;
        s.op = kOps[type];
        set_src(s, Mode::Dn, (w >> 9) & 7);
        if (!take_dst(s, w & 0x3F, type == 0 ? kData : kDataAlt)) {
            return Spec{};
        }
        s.size = s.dst_mode == Mode::Dn ? Size::Long : Size::Byte;
        return s;
    }

    u32 group = (w >> 9) & 7;
    if (group == 7) {
        return Spec{};
    }
    if (group == 4) {  // static bit operations
        static const Op kOps[4] = {Op::BTST, Op::BCHG, Op::BCLR, Op::BSET};
        u32 type = (w >> 6) & 3;
        s.op = kOps[type];
        set_src(s, Mode::Imm, 0, Ext::Byte);
        if (!take_dst(s, w & 0x3F, type == 0 ? (kData & ~mode_bit(Mode::Imm)) : kDataAlt)) {
            return Spec{};
        }
        s.size = s.dst_mode == Mode::Dn ? Size::Long : Size::Byte;
        return s;
    }

    static const Op kOps[8] = {Op::ORI, Op::ANDI, Op::SUBI, Op::ADDI, Op::Illegal, Op::EORI,
                               Op::CMPI, Op::Illegal};
    Size size = Size::None;
    if (!size_field((w >> 6) & 3, size)) {
        return Spec{};
    }
    Op op = kOps[group];
    if ((w & 0x3F) == 0x3C && (group == 0 || group == 1 || group == 5)) {
        if (size == Size::Long) {
            return Spec{};
        }
        static const Op kCcr[8] = {Op::ORI_CCR, Op::ANDI_CCR, Op::Illegal, Op::Illegal,
                                   Op::Illegal, Op::EORI_CCR, Op::Illegal, Op::Illegal};
        static const Op kSr[8] = {Op::ORI_SR, Op::ANDI_SR, Op::Illegal, Op::Illegal,
                                  Op::Illegal, Op::EORI_SR, Op::Illegal, Op::Illegal};
        s.size = size;
        if (size == Size::Byte) {
            s.op = kCcr[group];
            set_src(s, Mode::Imm, 0, Ext::Byte);
        } else {
            s.op = kSr[group];
            set_src(s, Mode::Imm, 0, Ext::Word);
        }
        return s;
    }
    s.op = op;
    s.size = size;
    set_src(s, Mode::Imm, 0, Ext::Ea);
    u32 allowed = kDataAlt;
    if (group == 6 && size != Size::Byte) {  // 68020 word and long CMPI reach PC memory
        allowed |= kControl;
    }
    if (!take_dst(s, w & 0x3F, allowed)) {
        return Spec{};
    }
    s.m020 = group == 6 && (kDataAlt & mode_bit(s.dst_mode)) == 0;
    return s;
}

inline Spec classify_move(u32 w) {
    Spec s;
    u32 line = w >> 12;
    s.size = line == 1 ? Size::Byte : (line == 3 ? Size::Word : Size::Long);
    if (!take_src(s, w & 0x3F, s.size == Size::Byte ? kData : kAll)) {
        return Spec{};
    }
    u32 dst_mode = (w >> 6) & 7;
    u32 dst_reg = (w >> 9) & 7;
    if (dst_mode == 1) {
        if (s.size == Size::Byte) {
            return Spec{};
        }
        s.op = Op::MOVEA;
        set_dst(s, Mode::An, dst_reg);
        return s;
    }
    s.op = Op::MOVE;
    if (!take_dst(s, (dst_mode << 3) | dst_reg, kDataAlt)) {
        return Spec{};
    }
    return s;
}

inline Spec classify_misc(u32 w) {
    Spec s;
    u32 ea = w & 0x3F;
    if ((w & 0x0100) != 0) {
        u32 opmode = (w >> 6) & 7;
        if (opmode == 7) {
            if ((ea >> 3) == 0 && ((w >> 9) & 7) == 4) {  // EXTB
                s.op = Op::EXTB;
                s.size = Size::Long;
                s.m020 = true;
                set_dst(s, Mode::Dn, w & 7);
                return s;
            }
            s.op = Op::LEA;
            s.size = Size::Long;
            if (!take_src(s, ea, kControl)) {
                return Spec{};
            }
            set_dst(s, Mode::An, (w >> 9) & 7);
            return s;
        }
        if (opmode == 6) {
            s.op = Op::CHK;
            s.size = Size::Word;
            if (!take_src(s, ea, kData)) {
                return Spec{};
            }
            set_dst(s, Mode::Dn, (w >> 9) & 7);
            return s;
        }
        if (opmode == 4) {
            s.op = Op::CHK;
            s.size = Size::Long;
            s.m020 = true;
            if (!take_src(s, ea, kData)) {
                return Spec{};
            }
            set_dst(s, Mode::Dn, (w >> 9) & 7);
            return s;
        }
        return Spec{};
    }

    u32 size_bits = (w >> 6) & 3;
    switch ((w >> 9) & 7) {
    case 0:
    case 1:
    case 2:
    case 3: {
        u32 which = (w >> 9) & 3;
        if (size_bits == 3) {
            // MOVE from SR, then (68010+) from CCR, to CCR, to SR.
            if (which == 1) {
                s.op = Op::MOVE_FROM_CCR;
                s.size = Size::Word;
                s.m020 = true;
                return take_dst(s, ea, kDataAlt) ? s : Spec{};
            }
            s.size = Size::Word;
            if (which == 0) {
                s.op = Op::MOVE_FROM_SR;
                return take_dst(s, ea, kDataAlt) ? s : Spec{};
            }
            s.op = which == 2 ? Op::MOVE_CCR : Op::MOVE_SR;
            return take_src(s, ea, kData) ? s : Spec{};
        }
        static const Op kOps[4] = {Op::NEGX, Op::CLR, Op::NEG, Op::NOT};
        s.op = kOps[which];
        size_field(size_bits, s.size);
        return take_dst(s, ea, kDataAlt) ? s : Spec{};
    }
    case 4:
        switch (size_bits) {
        case 0:
            if ((ea >> 3) == 1) {  // LINK.L
                s.op = Op::LINK;
                s.size = Size::Long;
                s.m020 = true;
                set_src(s, Mode::An, w & 7);
                set_dst(s, Mode::Imm, 0, Ext::Ea);
                return s;
            }
            s.op = Op::NBCD;
            s.size = Size::Byte;
            return take_dst(s, ea, kDataAlt) ? s : Spec{};
        case 1:
            if ((ea >> 3) == 0) {
                s.op = Op::SWAP;
                s.size = Size::Word;
                set_dst(s, Mode::Dn, w & 7);
                return s;
            }
            s.op = Op::PEA;
            s.size = Size::Long;
            return take_src(s, ea, kControl) ? s : Spec{};
        default:
            s.size = size_bits == 2 ? Size::Word : Size::Long;
            if ((ea >> 3) == 0) {
                s.op = Op::EXT;
                set_dst(s, Mode::Dn, w & 7);
                return s;
            }
            s.op = Op::MOVEM;
            set_src(s, Mode::Imm, 0, Ext::Word);
            return take_dst(s, ea, kMovemStore) ? s : Spec{};
        }
    case 5: {
        if (size_bits == 3) {
            s.op = Op::TAS;
            s.size = Size::Byte;
            return take_dst(s, ea, kDataAlt) ? s : Spec{};
        }
        s.op = Op::TST;
        size_field(size_bits, s.size);
        u32 allowed = kDataAlt;
        if (size_bits != 0) {  // the 68020 tests address registers and PC memory
            allowed |= kAn | kControl | mode_bit(Mode::Imm);
        }
        if (!take_dst(s, ea, allowed)) {
            return Spec{};
        }
        s.m020 = (kDataAlt & mode_bit(s.dst_mode)) == 0;
        return s;
    }
    case 6:
        if ((w & 0xFF80) == 0x4C00) {  // MULL and DIVL
            s.op = (w & 0x0040) != 0 ? Op::DIVL : Op::MULL;
            s.size = Size::Long;
            s.pre = 1;
            s.m020 = true;
            return take_src(s, ea, kData) ? s : Spec{};
        }
        if (size_bits < 2) {
            return Spec{};
        }
        s.op = Op::MOVEM;
        s.size = size_bits == 2 ? Size::Word : Size::Long;
        s.dst_first = true;
        set_dst(s, Mode::Imm, 0, Ext::Word);
        return take_src(s, ea, kMovemLoad) ? s : Spec{};
    default:
        break;
    }

    // 0x4Exx
    if (w >= 0x4E40 && w <= 0x4E4F) {
        s.op = Op::TRAP;
        s.imm = static_cast<u8>(w & 15);
        s.imm_count = true;
        return s;
    }
    if (w >= 0x4E50 && w <= 0x4E57) {
        s.op = Op::LINK;
        s.size = Size::Word;
        set_src(s, Mode::An, w & 7);
        set_dst(s, Mode::Imm, 0, Ext::WordS);
        return s;
    }
    if (w >= 0x4E58 && w <= 0x4E5F) {
        s.op = Op::UNLK;
        set_dst(s, Mode::An, w & 7);
        return s;
    }
    if (w >= 0x4E60 && w <= 0x4E6F) {
        s.op = Op::MOVE_USP;
        s.size = Size::Long;
        if ((w & 8) == 0) {
            set_src(s, Mode::An, w & 7);
        } else {
            set_dst(s, Mode::An, w & 7);
        }
        return s;
    }
    switch (w) {
    case 0x4E70: return simple(Op::RESET);
    case 0x4E71: return simple(Op::NOP);
    case 0x4E72:
        s.op = Op::STOP;
        s.size = Size::Word;
        set_src(s, Mode::Imm, 0, Ext::Word);
        return s;
    case 0x4E73: return simple(Op::RTE);
    case 0x4E74:
        s.op = Op::RTD;
        s.m020 = true;
        set_dst(s, Mode::Imm, 0, Ext::WordS);
        return s;
    case 0x4E75: return simple(Op::RTS);
    case 0x4E76: return simple(Op::TRAPV);
    case 0x4E77: return simple(Op::RTR);
    case 0x4E7A:
    case 0x4E7B:
        s.op = Op::MOVEC;
        s.size = Size::Long;
        s.pre = 1;
        s.m020 = true;
        return s;
    default: break;
    }
    if ((w & 0xFF80) == 0x4E80) {
        s.op = (w & 0x40) != 0 ? Op::JMP : Op::JSR;
        return take_src(s, ea, kControl) ? s : Spec{};
    }
    return Spec{};
}

inline Spec classify_quick(u32 w) {
    Spec s;
    u32 size_bits = (w >> 6) & 3;
    if (size_bits == 3) {
        u32 ea = w & 0x3F;
        s.cond = static_cast<u8>((w >> 8) & 15);
        if ((ea >> 3) == 1) {
            s.op = Op::DBcc;
            s.size = Size::Word;
            set_src(s, Mode::Dn, w & 7);
            set_dst(s, Mode::PcDisp, 0, Ext::WordS);
            return s;
        }
        if (ea == 0x3C || ea == 0x3A || ea == 0x3B) {  // TRAPcc
            s.op = Op::TRAPcc;
            s.size = ea == 0x3C ? Size::None : (ea == 0x3A ? Size::Word : Size::Long);
            s.m020 = true;
            if (ea != 0x3C) {
                set_src(s, Mode::Imm, 0, Ext::Ea);
            }
            return s;
        }
        s.op = Op::Scc;
        s.size = Size::Byte;
        return take_dst(s, ea, kDataAlt) ? s : Spec{};
    }
    size_field(size_bits, s.size);
    s.op = (w & 0x0100) != 0 ? Op::SUBQ : Op::ADDQ;
    u32 data = (w >> 9) & 7;
    s.imm = static_cast<u8>(data == 0 ? 8 : data);
    s.imm_count = true;
    set_src(s, Mode::Imm, 0, Ext::Opc);
    u32 allowed = s.size == Size::Byte ? kDataAlt : (kDataAlt | kAn);
    return take_dst(s, w & 0x3F, allowed) ? s : Spec{};
}

inline Spec classify_branch(u32 w) {
    Spec s;
    u32 cond = (w >> 8) & 15;
    s.op = cond == 0 ? Op::BRA : (cond == 1 ? Op::BSR : Op::Bcc);
    s.cond = static_cast<u8>(cond);
    if ((w & 0xFF) == 0) {
        s.size = Size::Word;
        set_dst(s, Mode::PcDisp, 0, Ext::WordS);
    } else {
        s.size = Size::Byte;
        s.imm = static_cast<u8>(w);
        set_dst(s, Mode::PcDisp, 0, Ext::Opc);
    }
    return s;
}

// Lines 8, 9, 12 and 13: OR, SUB, AND and ADD and their relatives.
inline Spec classify_arith(u32 w) {
    Spec s;
    u32 line = w >> 12;
    u32 opmode = (w >> 6) & 7;
    u32 reg = (w >> 9) & 7;
    u32 ea = w & 0x3F;
    u32 ea_mode_bits = (w >> 3) & 7;
    bool pair = ea_mode_bits < 2;  // register-to-register forms
    Size size = Size::None;

    if (line == 8 || line == 12) {  // OR / AND, with their relatives
        bool is_or = line == 8;
        if (is_or && ((w & 0x01F0) == 0x0140 || (w & 0x01F0) == 0x0180)) {  // PACK/UNPK
            s.op = (w & 0x01F0) == 0x0140 ? Op::PACK : Op::UNPK;
            s.size = Size::Byte;
            s.pre = 1;
            s.m020 = true;
            Mode m = (w & 0x0008) != 0 ? Mode::AnPre : Mode::Dn;
            set_src(s, m, w & 7);
            set_dst(s, m, (w >> 9) & 7);
            return s;
        }
        if (opmode == 3 || opmode == 7) {
            s.op = is_or ? (opmode == 3 ? Op::DIVU : Op::DIVS)
                         : (opmode == 3 ? Op::MULU : Op::MULS);
            s.size = Size::Word;
            if (!take_src(s, ea, kData)) {
                return Spec{};
            }
            set_dst(s, Mode::Dn, reg);
            return s;
        }
        if (opmode >= 4 && pair) {
            if (opmode == 4) {  // SBCD / ABCD
                s.op = is_or ? Op::SBCD : Op::ABCD;
                s.size = Size::Byte;
                Mode m = ea_mode_bits == 0 ? Mode::Dn : Mode::AnPre;
                set_src(s, m, w & 7);
                set_dst(s, m, reg);
                return s;
            }
            if (!is_or && (opmode == 5 || opmode == 6)) {
                // EXG: 01000 Dn,Dn / 01001 An,An / 10001 Dn,An
                if (opmode == 5) {
                    Mode m = ea_mode_bits == 0 ? Mode::Dn : Mode::An;
                    s.op = Op::EXG;
                    s.size = Size::Long;
                    set_src(s, m, reg);
                    set_dst(s, m, w & 7);
                    return s;
                }
                if (ea_mode_bits == 1) {
                    s.op = Op::EXG;
                    s.size = Size::Long;
                    set_src(s, Mode::Dn, reg);
                    set_dst(s, Mode::An, w & 7);
                    return s;
                }
            }
            return Spec{};
        }
        s.op = is_or ? Op::OR : Op::AND;
        size_field(opmode & 3, s.size);
        if (opmode < 3) {
            if (!take_src(s, ea, kData)) {
                return Spec{};
            }
            set_dst(s, Mode::Dn, reg);
        } else {
            set_src(s, Mode::Dn, reg);
            if (!take_dst(s, ea, kMemAlt)) {
                return Spec{};
            }
        }
        return s;
    }

    bool add = line == 13;
    if (opmode == 3 || opmode == 7) {
        s.op = add ? Op::ADDA : Op::SUBA;
        s.size = opmode == 3 ? Size::Word : Size::Long;
        if (!take_src(s, ea, kAll)) {
            return Spec{};
        }
        set_dst(s, Mode::An, reg);
        return s;
    }
    size_field(opmode & 3, size);
    s.size = size;
    if (opmode < 3) {
        s.op = add ? Op::ADD : Op::SUB;
        if (!take_src(s, ea, size == Size::Byte ? kData : kAll)) {
            return Spec{};
        }
        set_dst(s, Mode::Dn, reg);
        return s;
    }
    if (pair) {
        s.op = add ? Op::ADDX : Op::SUBX;
        Mode m = ea_mode_bits == 0 ? Mode::Dn : Mode::AnPre;
        set_src(s, m, w & 7);
        set_dst(s, m, reg);
        return s;
    }
    s.op = add ? Op::ADD : Op::SUB;
    set_src(s, Mode::Dn, reg);
    return take_dst(s, ea, kMemAlt) ? s : Spec{};
}

inline Spec classify_compare(u32 w) {
    Spec s;
    u32 opmode = (w >> 6) & 7;
    u32 reg = (w >> 9) & 7;
    u32 ea = w & 0x3F;
    if (opmode == 3 || opmode == 7) {
        s.op = Op::CMPA;
        s.size = opmode == 3 ? Size::Word : Size::Long;
        if (!take_src(s, ea, kAll)) {
            return Spec{};
        }
        set_dst(s, Mode::An, reg);
        return s;
    }
    size_field(opmode & 3, s.size);
    if (opmode < 3) {
        s.op = Op::CMP;
        if (!take_src(s, ea, s.size == Size::Byte ? kData : kAll)) {
            return Spec{};
        }
        set_dst(s, Mode::Dn, reg);
        return s;
    }
    if (((ea >> 3) & 7) == 1) {
        s.op = Op::CMPM;
        set_src(s, Mode::AnPost, w & 7);
        set_dst(s, Mode::AnPost, reg);
        return s;
    }
    s.op = Op::EOR;
    set_src(s, Mode::Dn, reg);
    return take_dst(s, ea, kDataAlt) ? s : Spec{};
}

// Line E with bits 7-6 and 11 set: the 68020 bit field group.
inline Spec classify_field(u32 w) {
    static const Op kOps[8] = {Op::BFTST, Op::BFEXTU, Op::BFCHG, Op::BFEXTS,
                               Op::BFCLR, Op::BFFFO, Op::BFSET, Op::BFINS};
    u32 type = (w >> 8) & 7;
    Spec s;
    s.op = kOps[type];
    s.size = Size::None;
    s.pre = 1;
    s.m020 = true;
    bool alterable = type == 2 || type == 4 || type >= 6;
    if (!take_dst(s, w & 0x3F, kDn | (alterable ? kControlAlt : kControl))) {
        return Spec{};
    }
    return s;
}

inline Spec classify_shift(u32 w) {
    Spec s;
    u32 type;
    if (((w >> 6) & 3) == 3) {  // memory, one bit
        if ((w & 0x0800) != 0) {
            return classify_field(w);
        }
        type = (w >> 9) & 3;
        s.size = Size::Word;
        s.imm = 1;
        s.imm_count = true;
        if (!take_dst(s, w & 0x3F, kMemAlt)) {
            return Spec{};
        }
    } else {
        type = (w >> 3) & 3;
        size_field((w >> 6) & 3, s.size);
        u32 count = (w >> 9) & 7;
        if ((w & 0x20) != 0) {
            set_src(s, Mode::Dn, count);
        } else {
            s.imm = static_cast<u8>(count == 0 ? 8 : count);
            s.imm_count = true;
            set_src(s, Mode::Imm, 0, Ext::Opc);
        }
        set_dst(s, Mode::Dn, w & 7);
    }
    static const Op kLeft[4] = {Op::ASL, Op::LSL, Op::ROXL, Op::ROL};
    static const Op kRight[4] = {Op::ASR, Op::LSR, Op::ROXR, Op::ROR};
    s.op = (w & 0x0100) != 0 ? kLeft[type] : kRight[type];
    return s;
}

inline Spec classify(u32 w) {
    switch (w >> 12) {
    case 0x0: return classify_bits(w);
    case 0x1:
    case 0x2:
    case 0x3: return classify_move(w);
    case 0x4: return classify_misc(w);
    case 0x5: return classify_quick(w);
    case 0x6: return classify_branch(w);
    case 0x7: {
        if ((w & 0x0100) != 0) {
            return Spec{};
        }
        Spec s;
        s.op = Op::MOVEQ;
        s.size = Size::Long;
        s.imm = static_cast<u8>(w);
        set_src(s, Mode::Imm, 0, Ext::Opc);
        set_dst(s, Mode::Dn, (w >> 9) & 7);
        return s;
    }
    case 0x8:
    case 0x9:
    case 0xC:
    case 0xD: return classify_arith(w);
    case 0xA: return simple(Op::ALine);
    case 0xB: return classify_compare(w);
    case 0xE: return classify_shift(w);
    default: return simple(Op::FLine);
    }
}

// The extension words an operand brings with it.
inline u32 ext_words(Mode m, Ext e, Size size) {
    switch (e) {
    case Ext::None:
    case Ext::Opc:
        return 0;
    case Ext::Word:
    case Ext::WordS:
    case Ext::Byte:
        return 1;
    case Ext::Ea:
        switch (m) {
        case Mode::AnDisp:
        case Mode::AnIndex:
        case Mode::AbsW:
        case Mode::PcDisp:
        case Mode::PcIndex:
            return 1;
        case Mode::AbsL:
            return 2;
        case Mode::Imm:
            return size == Size::Long ? 2 : 1;
        default:
            return 0;
        }
    }
    return 0;
}

inline Entry pack(const Spec& s) {
    Entry e;
    e.op = static_cast<u8>(s.op);
    e.size_flags = static_cast<u8>(static_cast<u32>(s.size) | (s.dst_first ? 4u : 0u) |
                                   (s.imm_count ? 8u : 0u) |
                                   (static_cast<u32>(s.pre) << 4) | (s.m020 ? 0x40u : 0u));
    e.src = static_cast<u8>((static_cast<u32>(s.src_mode) << 3) | s.src_reg);
    e.dst = static_cast<u8>((static_cast<u32>(s.dst_mode) << 3) | s.dst_reg);
    e.ext = static_cast<u8>(static_cast<u32>(s.src_ext) | (static_cast<u32>(s.dst_ext) << 4));
    e.cond = s.cond;
    e.imm = s.imm;
    return e;
}

// All zero is an Illegal entry, so an unfilled table decodes safely.
inline Entry g_table[0x10000];
inline bool g_ready = false;

inline u32 sign16(u32 w) {
    return (w & 0x8000) != 0 ? w | 0xFFFF0000u : w;
}

// Reads a null, word or long displacement at pc into out. Size is the
// matching size field: 1 reads nothing, 2 a word, 3 a long.
inline Fetched fetch_disp(const GuestMemory& mem, u32& pc, u32 size, u32& out) {
    if (size == 2) {
        u32 w = 0;
        if (!mem.read16(pc, w)) {
            return Fetched::Fault;
        }
        pc += 2;
        out = sign16(w);
    } else if (size == 3) {
        u32 hi = 0;
        u32 lo = 0;
        if (!mem.read16(pc, hi) || !mem.read16(pc + 2, lo)) {
            return Fetched::Fault;
        }
        pc += 4;
        out = (hi << 16) | lo;
    }
    return Fetched::Ok;
}

// Reads the base and outer displacements of a 68020 full-format index
// word at pc and advances pc past them. The base displacement size and
// the index/indirect selection decide how many words follow; some
// combinations are reserved.
inline Fetched fetch_full(const GuestMemory& mem, u32& pc, Ea& ea, u32 w) {
    u32 bd_size = (w >> 4) & 3;
    u32 iis = w & 7;
    bool index_suppress = (w & 0x40) != 0;
    if (bd_size == 0 || (index_suppress ? (iis & 4) != 0 : iis == 4)) {
        return Fetched::Reserved;
    }
    Fetched status = fetch_disp(mem, pc, bd_size, ea.value);
    if (status == Fetched::Ok && iis != 0) {
        status = fetch_disp(mem, pc, iis & 3, ea.outer);
    }
    return status;
}

// Reads one operand's extension words at pc and advances pc past them.
// start is the opcode's address, from which the first word's offset is
// recorded in ea.ext_at.
inline Fetched fetch(const GuestMemory& mem, u32& pc, Ea& ea, Ext kind, Size size, u8 imm,
                     u32 start, CpuModel model) {
    u32 w = 0;
    u32 w2 = 0;
    switch (kind) {
    case Ext::None:
        return Fetched::Ok;
    case Ext::Opc:
        ea.value = (imm & 0x80u) != 0 ? imm | 0xFFFFFF00u : imm;
        return Fetched::Ok;
    case Ext::Word:
    case Ext::WordS:
    case Ext::Byte:
        ea.ext_at = static_cast<u8>(pc - start);
        if (!mem.read16(pc, w)) {
            return Fetched::Fault;
        }
        pc += 2;
        ea.value = kind == Ext::Word ? w : (kind == Ext::WordS ? sign16(w) : (w & 0xFF));
        return Fetched::Ok;
    case Ext::Ea:
        if (ext_words(ea.mode, Ext::Ea, size) != 0) {
            ea.ext_at = static_cast<u8>(pc - start);
        }
        break;
    }
    switch (ea.mode) {
    case Mode::AnDisp:
    case Mode::PcDisp:
    case Mode::AbsW:
        if (!mem.read16(pc, w)) {
            return Fetched::Fault;
        }
        pc += 2;
        ea.value = sign16(w);
        return Fetched::Ok;
    case Mode::AnIndex:
    case Mode::PcIndex:
        if (!mem.read16(pc, w)) {
            return Fetched::Fault;
        }
        pc += 2;
        ea.ext = static_cast<u16>(w);
        if (from_68020(model) && (w & 0x0100) != 0) {
            return fetch_full(mem, pc, ea, w);
        }
        ea.value = (w & 0x80) != 0 ? (w & 0xFF) | 0xFFFFFF00u : (w & 0xFF);
        return Fetched::Ok;
    case Mode::AbsL:
        if (!mem.read16(pc, w) || !mem.read16(pc + 2, w2)) {
            return Fetched::Fault;
        }
        pc += 4;
        ea.value = (w << 16) | w2;
        return Fetched::Ok;
    case Mode::Imm:
        if (!mem.read16(pc, w)) {
            return Fetched::Fault;
        }
        pc += 2;
        if (size == Size::Long) {
            if (!mem.read16(pc, w2)) {
                return Fetched::Fault;
            }
            pc += 2;
            ea.value = (w << 16) | w2;
        } else {
            ea.value = size == Size::Byte ? (w & 0xFF) : w;
        }
        return Fetched::Ok;
    default:
        return Fetched::Ok;
    }
}

// The control register codes the model defines; any other code is reserved.
// The 68040 has no CAAR, and the registers of its address translation.
inline bool known_control_code(u16 control, CpuModel model) {
    if (model == CpuModel::M68040) {
        return control <= 0x007 || (control >= 0x800 && control <= 0x807 && control != 0x802);
    }
    return control <= 0x002 || (control >= 0x800 && control <= 0x804);
}

// Whether the instruction's own extension words set a bit the manual leaves
// zero, or name a control register the model does not have. Such an
// instruction is Illegal. Bit 15 of a bit field extension word is ignored.
inline bool reserved_extra(Op op, const u16* extra, CpuModel model) {
    switch (op) {
    case Op::MOVEC:
        return !known_control_code(control_spec(extra[0]).control, model);
    case Op::MOVES: return (extra[0] & 0x07FF) != 0;
    case Op::MULL:
    case Op::DIVL: return (extra[0] & 0x03F8) != 0;
    case Op::CAS: return (extra[0] & 0xFE38) != 0;
    case Op::CAS2: return ((extra[0] | extra[1]) & 0x0E38) != 0;
    case Op::CMP2:
    case Op::CHK2: return (extra[0] & 0x07FF) != 0;
    case Op::BFTST:
    case Op::BFCHG:
    case Op::BFCLR:
    case Op::BFSET: return (extra[0] & 0x7000) != 0;  // these name no register
    default: return false;
    }
}

inline void clear(Insn& out) {
    out.op = Op::Illegal;
    out.size = Size::None;
    out.src = Ea{Mode::None, 0, 0, 0, 0, 0};
    out.dst = Ea{Mode::None, 0, 0, 0, 0, 0};
    out.cond = 0;
    out.count = 0;
    out.opcode = 0;
    out.words = 0;
    out.extra[0] = 0;
    out.extra[1] = 0;
    out.imm_low = 0;
}

// Whether the 68040 and its support software have a floating-point
// instruction with the operation in the command word: from 0x40 on the ones
// that round to single or double, which only the 68040 has.
inline bool known_float_operation(u32 operation) {
    // A bit for each operation, 0 to 31, 32 to 63 and so on.
    static constexpr u32 kKnown[4] = {0xF777F75Fu, 0x05FF01FFu, 0x55000033u, 0x000011DDu};
    return (kKnown[operation >> 5] >> (operation & 31) & 1) != 0;
}

inline Mode checked_mode(u32 field, u32 allowed) {
    Mode mode = Mode::None;
    return ea_mode(field, mode) && (allowed & mode_bit(mode)) != 0 ? mode : Mode::None;
}

// What an instruction with a known opcode and command word gives, before its
// operand's extension words. longs is how many longs an immediate has when
// it is one of 8 or 12 bytes or several control registers.
struct LineF {
    Op op = Op::FLine;
    Size size = Size::None;
    Mode src = Mode::None;
    Mode dst = Mode::None;
    u32 longs = 0;
};

inline LineF classify_float_general(u32 w, u32 command) {
    LineF f;
    const u32 ea = w & 0x3F;
    const FloatCommand c = float_command(static_cast<u16>(command));
    const auto operand = [&](u32 allowed) {
        switch (c.format) {
        case FloatFormat::Byte: f.size = Size::Byte; break;
        case FloatFormat::Word: f.size = Size::Word; break;
        case FloatFormat::Long:
        case FloatFormat::Single: f.size = Size::Long; break;
        default:
            f.longs = float_format_bytes(c.format) / 4;
            allowed &= ~kDn;
            break;
        }
        return checked_mode(ea, allowed);
    };
    switch (command >> 13) {
    case 0:  // a floating-point register to another
        if (known_float_operation(c.operation)) {
            f.op = Op::FOP;
        }
        break;
    case 2:  // an operand or a constant to a register
        if (c.constant) {
            f.op = ea == 0 ? Op::FOP : Op::FLine;
        } else if (known_float_operation(c.operation)) {
            f.src = operand(kData);
            f.op = f.src != Mode::None ? Op::FOP : Op::FLine;
        }
        break;
    case 3:  // a register to an operand
        f.dst = operand(kDataAlt);
        f.op = f.dst != Mode::None ? Op::FSTORE : Op::FLine;
        break;
    case 4:
    case 5: {  // control registers
        const u32 list = (command >> 10) & 7;
        const u32 count = (list & 1) + (list >> 1 & 1) + (list >> 2);
        const bool store = (command & 0x2000) != 0;
        u32 allowed = store ? kMemAlt : kData & ~kDn;
        allowed |= (count == 1 ? kDn : 0) | (list == 1 ? kAn : 0);
        const Mode mode = (command & 0x3FF) == 0 && list != 0 ? checked_mode(ea, allowed)
                                                               : Mode::None;
        (store ? f.dst : f.src) = mode;
        f.size = Size::Long;
        f.longs = count;
        f.op = mode != Mode::None ? Op::FMOVE_CTL : Op::FLine;
        break;
    }
    case 6:
    case 7: {  // data registers
        const bool store = (command & 0x2000) != 0;
        const bool up = (command & 0x1000) != 0;
        const u32 allowed = !store ? (up ? kMovemLoad : 0)
                                   : (up ? kControlAlt : mode_bit(Mode::AnPre));
        const Mode mode = (command & 0x700) == 0 ? checked_mode(ea, allowed) : Mode::None;
        (store ? f.dst : f.src) = mode;
        f.op = mode != Mode::None ? Op::FMOVEM : Op::FLine;
        break;
    }
    default:
        break;
    }
    return f;
}

// The F-line opcodes that are not of the floating-point unit.
inline LineF classify_cache(u32 w) {
    LineF f;
    const u32 form = (w >> 3) & 3;
    switch ((w >> 8) & 15) {
    case 4:  // CINV and CPUSH
        if (form != 0) {
            f.op = (w & 0x20) != 0 ? Op::CPUSH : Op::CINV;
            f.src = form != 3 ? Mode::AnInd : Mode::None;
        }
        break;
    case 5:
        if ((w & 0xE0) == 0) {
            f.op = Op::PFLUSH;
            f.src = form < 2 ? Mode::AnInd : Mode::None;
        } else if ((w & 0xD8) == 0x48) {
            f.op = Op::PTEST;
            f.src = Mode::AnInd;
        }
        break;
    case 6:
        if ((w & 0xF8) == 0x20) {
            f.op = Op::MOVE16;
            f.src = Mode::AnPost;
            f.dst = Mode::AnPost;
        } else if ((w & 0xE0) == 0) {
            const Mode reg = form < 2 ? Mode::AnPost : Mode::AnInd;
            f.op = Op::MOVE16;
            f.src = (form & 1) == 0 ? reg : Mode::AbsL;
            f.dst = (form & 1) == 0 ? Mode::AbsL : reg;
        }
        break;
    default:
        break;
    }
    return f;
}

// Decodes the F-line opcode w at pc for a 68040. As decode(), which has
// cleared out and set its opcode.
inline bool decode_line_f(const GuestMemory& mem, u32 pc, u32 w, Insn& out) {
    const u32 ea = w & 0x3F;
    const u8 reg = static_cast<u8>(w & 7);
    u32 next = pc + 2;
    u32 command = 0;
    LineF f;
    out.op = Op::FLine;
    out.words = 1;
    const u32 type = (w >> 6) & 7;
    const bool unit = (w >> 9 & 7) == 1;
    const bool move16 = (w & 0xFFF8) == 0xF620;
    if ((unit && type < 2) || move16) {
        if (!mem.read16(next, command)) {
            clear(out);
            return false;
        }
        next += 2;
    }
    if (!unit) {
        f = classify_cache(w);
        if (move16 && (command & 0x8FFF) != 0x8000) {
            f.op = Op::FLine;
        }
    } else if (type == 0) {
        f = classify_float_general(w, command);
    } else if (type == 1 && command < 32) {
        out.cond = static_cast<u8>(command);
        if ((ea >> 3) == 1) {
            f.op = Op::FDBcc;
            f.size = Size::Word;
            f.src = Mode::Dn;
        } else if (ea >= 0x3A && ea <= 0x3C) {
            f.op = Op::FTRAPcc;
            f.size = ea == 0x3C ? Size::None : (ea == 0x3A ? Size::Word : Size::Long);
            f.src = ea == 0x3C ? Mode::None : Mode::Imm;
        } else {
            f.dst = checked_mode(ea, kDataAlt);
            f.op = f.dst != Mode::None ? Op::FScc : Op::FLine;
            f.size = Size::Byte;
        }
    } else if (type == 2 || type == 3) {
        if (ea < 32) {
            f.op = Op::FBcc;
            f.size = type == 2 ? Size::Word : Size::Long;
            out.cond = static_cast<u8>(ea);
        }
    } else if (type == 4 || type == 5) {
        const bool save = type == 4;
        const Mode mode = checked_mode(ea, save ? kControlAlt | mode_bit(Mode::AnPre) : kMovemLoad);
        (save ? f.dst : f.src) = mode;
        f.op = mode == Mode::None ? Op::FLine : (save ? Op::FSAVE : Op::FRESTORE);
    }
    if (f.op == Op::FLine) {
        out.cond = 0;
        return true;
    }

    Ea src{f.src, uses_register(f.src) ? reg : u8{0}, 0, 0};
    Ea dst{f.dst, uses_register(f.dst) ? reg : u8{0}, 0, 0};
    if (move16) {
        dst.reg = static_cast<u8>((command >> 12) & 7);
    }
    bool ok = true;
    if (f.op == Op::FBcc || f.op == Op::FDBcc) {
        dst = Ea{Mode::PcDisp, 0, 0, 0, static_cast<u8>(next - pc), 0};
        ok = fetch_disp(mem, next, f.size == Size::Long ? 3 : 2, dst.value) == Fetched::Ok;
    } else if (f.src == Mode::Imm && f.longs != 0) {
        src.ext_at = static_cast<u8>(next - pc);
        u32* const parts[3] = {&src.value, &src.outer, &out.imm_low};
        for (u32 i = 0; ok && i < f.longs; ++i) {
            ok = fetch_disp(mem, next, 3, *parts[i]) == Fetched::Ok;
        }
    } else {
        Fetched got = fetch(mem, next, src, Ext::Ea, f.size, 0, pc, CpuModel::M68040);
        if (got == Fetched::Ok) {
            got = fetch(mem, next, dst, Ext::Ea, f.size, 0, pc, CpuModel::M68040);
        }
        if (got == Fetched::Reserved) {
            out.cond = 0;
            out.imm_low = 0;
            return true;
        }
        ok = got == Fetched::Ok;
    }
    if (!ok) {
        clear(out);
        return false;
    }
    out.op = f.op;
    out.size = f.size;
    out.src = src;
    out.dst = dst;
    out.extra[0] = static_cast<u16>(command);
    out.words = static_cast<u8>((next - pc) / 2);
    return true;
}

}

inline void decode_init() {
    if (detail::g_ready) {
        return;
    }
    for (u32 w = 0; w < 0x10000; ++w) {
        detail::g_table[w] = detail::pack(detail::classify(w));
    }
    detail::g_ready = true;
}

inline bool decode(const GuestMemory& mem, u32 pc, Insn& out, CpuModel model) {
    detail::clear(out);
    u32 w = 0;
    if (!mem.read16(pc, w)) {
        return false;
    }
    decode_init();
    const detail::Entry& e = detail::g_table[w];
    out.opcode = static_cast<u16>(w);
    out.words = 1;
    if (e.op == static_cast<u8>(Op::Illegal) ||
        (model == CpuModel::M68000 && (e.size_flags & 0x40) != 0)) {
        return true;
    }

    if (model == CpuModel::M68040 && (w >> 12) == 0xF) {
        return detail::decode_line_f(mem, pc, w, out);
    }

    if (from_68020(model) && (w & 0xFF) == 0xFF &&
        (e.op == static_cast<u8>(Op::BRA) || e.op == static_cast<u8>(Op::BSR) ||
         e.op == static_cast<u8>(Op::Bcc))) {
        u32 hi = 0;
        u32 lo = 0;
        if (!mem.read16(pc + 2, hi) || !mem.read16(pc + 4, lo)) {
            out.opcode = 0;
            out.words = 0;
            return false;
        }
        out.op = static_cast<Op>(e.op);
        out.size = Size::Long;
        out.cond = e.cond;
        out.dst = Ea{Mode::PcDisp, 0, (hi << 16) | lo, 0, 2, 0};
        out.words = 3;
        return true;
    }

    Ea src{static_cast<Mode>(e.src >> 3), static_cast<u8>(e.src & 7), 0, 0};
    Ea dst{static_cast<Mode>(e.dst >> 3), static_cast<u8>(e.dst & 7), 0, 0};
    Size size = static_cast<Size>(e.size_flags & 3);
    detail::Ext src_kind = static_cast<detail::Ext>(e.ext & 15);
    detail::Ext dst_kind = static_cast<detail::Ext>(e.ext >> 4);

    u32 next = pc + 2;
    for (u32 i = 0; i < ((e.size_flags >> 4) & 3); ++i) {
        u32 word = 0;
        if (!mem.read16(next, word)) {
            out.opcode = 0;
            out.words = 0;
            return false;
        }
        out.extra[i] = static_cast<u16>(word);
        next += 2;
    }

    Op op = static_cast<Op>(e.op);
    if (op == Op::CMP2 && (out.extra[0] & 0x0800) != 0) {
        op = Op::CHK2;
    }
    if (detail::reserved_extra(op, out.extra, model)) {
        detail::clear(out);
        out.opcode = static_cast<u16>(w);
        out.words = 1;
        return true;
    }

    detail::Fetched status;
    if ((e.size_flags & 4) != 0) {
        status = detail::fetch(mem, next, dst, dst_kind, size, e.imm, pc, model);
        if (status == detail::Fetched::Ok) {
            status = detail::fetch(mem, next, src, src_kind, size, e.imm, pc, model);
        }
    } else {
        status = detail::fetch(mem, next, src, src_kind, size, e.imm, pc, model);
        if (status == detail::Fetched::Ok) {
            status = detail::fetch(mem, next, dst, dst_kind, size, e.imm, pc, model);
        }
    }
    if (status == detail::Fetched::Fault) {
        out.opcode = 0;
        out.words = 0;
        return false;
    }
    if (status == detail::Fetched::Reserved) {
        detail::clear(out);
        out.opcode = static_cast<u16>(w);
        out.words = 1;
        return true;
    }

    out.op = op;
    out.size = size;
    out.src = src;
    out.dst = dst;
    out.cond = e.cond;
    out.count = (e.size_flags & 8) != 0 ? e.imm : 0;
    out.words = static_cast<u8>((next - pc) / 2);
    return true;
}

}
