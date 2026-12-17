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

#include "check.hpp"
#include "m68k_decode.hpp"
#include "m68k_objdump.hpp"

#include <cstdio>
#include <initializer_list>
#include <string>
#include <unistd.h>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;
using namespace m68k_objdump;

namespace {

struct Image {
    std::vector<u8> bytes;

    Image(std::initializer_list<u16> words) {
        for (u16 w : words) {
            bytes.push_back(static_cast<u8>(w >> 8));
            bytes.push_back(static_cast<u8>(w));
        }
    }

    GuestMemory memory() { return GuestMemory{bytes.data(), static_cast<u32>(bytes.size())}; }
};

bool decodes020(std::initializer_list<u16> words) {
    Image image(words);
    Insn insn{};
    return decode(image.memory(), 0, insn, CpuModel::M68020);
}

Insn decode020(std::initializer_list<u16> words) {
    Image image(words);
    Insn insn{};
    CHECK(decode(image.memory(), 0, insn, CpuModel::M68020));
    return insn;
}

Insn decode_words(std::initializer_list<u16> words) {
    Image image(words);
    Insn insn{};
    CHECK(decode(image.memory(), 0, insn));
    return insn;
}

struct Operand {
    Mode mode;
    u8 reg;
    u16 ext;
    u32 value;
    u32 outer;
    u8 ext_at;
};

void check_operand(const Ea& ea, const Operand& want) {
    CHECK(ea.mode == want.mode);
    CHECK_EQ(ea.reg, want.reg);
    CHECK_EQ(ea.ext, want.ext);
    CHECK_EQ(ea.value, want.value);
    CHECK_EQ(ea.outer, want.outer);
    CHECK_EQ(ea.ext_at, want.ext_at);
}

void check_none(const Ea& ea) {
    check_operand(ea, {Mode::None, 0, 0, 0, 0, 0});
}

void check_illegal_68000(std::initializer_list<u16> words) {
    Insn insn = decode_words(words);
    CHECK(insn.op == Op::Illegal);
    CHECK_EQ(insn.words, 1u);
}

void check_muldiv(const Insn& insn, MulDivSpec want) {
    MulDivSpec spec = muldiv_spec(insn.extra[0]);
    CHECK_EQ(spec.low, want.low);
    CHECK_EQ(spec.high, want.high);
    CHECK(spec.is_signed == want.is_signed);
    CHECK(spec.wide == want.wide);
}

void check_field(const Insn& insn, FieldSpec want) {
    FieldSpec spec = field_spec(insn.extra[0]);
    CHECK_EQ(spec.reg, want.reg);
    CHECK(spec.offset_in_reg == want.offset_in_reg);
    CHECK_EQ(spec.offset, want.offset);
    CHECK(spec.width_in_reg == want.width_in_reg);
    CHECK_EQ(spec.width, want.width);
}

void check_cas(u16 word, CasSpec want) {
    CasSpec spec = cas_spec(word);
    CHECK_EQ(spec.compare, want.compare);
    CHECK_EQ(spec.update, want.update);
    CHECK(spec.address == want.address);
    CHECK_EQ(spec.reg, want.reg);
}

void check_reg(const Insn& insn, RegSpec want) {
    RegSpec spec = reg_spec(insn.extra[0]);
    CHECK(spec.address == want.address);
    CHECK_EQ(spec.reg, want.reg);
    CHECK(spec.flag == want.flag);
}

void arithmetic_and_field_instructions() {
    Insn mull_dn = decode020({0x4C01, 0x2800});
    CHECK(mull_dn.op == Op::MULL);
    CHECK(mull_dn.size == Size::Long);
    CHECK_EQ(mull_dn.words, 2u);
    check_operand(mull_dn.src, {Mode::Dn, 1, 0, 0, 0, 0});
    check_none(mull_dn.dst);
    check_muldiv(mull_dn, {2, 0, true, false});

    Insn mull_wide = decode020({0x4C01, 0x2403});
    CHECK(mull_wide.op == Op::MULL);
    CHECK_EQ(mull_wide.words, 2u);
    check_muldiv(mull_wide, {2, 3, false, true});

    Insn mull_ind = decode020({0x4C10, 0x5C04});
    CHECK(mull_ind.op == Op::MULL);
    CHECK_EQ(mull_ind.words, 2u);
    check_operand(mull_ind.src, {Mode::AnInd, 0, 0, 0, 0, 0});
    check_muldiv(mull_ind, {5, 4, true, true});

    Insn mull_imm = decode020({0x4C3C, 0x1402, 0x0000, 0x0003});
    CHECK(mull_imm.op == Op::MULL);
    CHECK_EQ(mull_imm.words, 4u);
    CHECK_EQ(mull_imm.extra[0], 0x1402u);
    check_operand(mull_imm.src, {Mode::Imm, 0, 0, 3, 0, 4});

    Insn divl_32 = decode020({0x4C41, 0x2002});
    CHECK(divl_32.op == Op::DIVL);
    CHECK_EQ(divl_32.words, 2u);
    check_muldiv(divl_32, {2, 2, false, false});

    Insn divl_signed = decode020({0x4C41, 0x2C03});
    CHECK(divl_signed.op == Op::DIVL);
    check_muldiv(divl_signed, {2, 3, true, true});

    Insn divl_unsigned = decode020({0x4C41, 0x2003});
    CHECK(divl_unsigned.op == Op::DIVL);
    check_muldiv(divl_unsigned, {2, 3, false, false});

    Insn divl_imm = decode020({0x4C7C, 0x5804, 0x0000, 0x0007});
    CHECK(divl_imm.op == Op::DIVL);
    CHECK_EQ(divl_imm.words, 4u);
    check_operand(divl_imm.src, {Mode::Imm, 0, 0, 7, 0, 4});
    check_muldiv(divl_imm, {5, 4, true, false});

    Insn mull_reserved = decode020({0x4C01, 0x2BF8});
    CHECK(mull_reserved.op == Op::Illegal);
    CHECK_EQ(mull_reserved.words, 1u);

    Insn divl_reserved = decode020({0x4C41, 0x23F8});
    CHECK(divl_reserved.op == Op::Illegal);
    CHECK_EQ(divl_reserved.words, 1u);

    Insn cas_byte = decode020({0x0AD0, 0x0081});
    CHECK(cas_byte.op == Op::CAS);
    CHECK(cas_byte.size == Size::Byte);
    CHECK_EQ(cas_byte.words, 2u);
    check_none(cas_byte.src);
    check_operand(cas_byte.dst, {Mode::AnInd, 0, 0, 0, 0, 0});
    check_cas(cas_byte.extra[0], {1, 2, false, 0});

    Insn cas_word = decode020({0x0CD8, 0x0081});
    CHECK(cas_word.op == Op::CAS);
    CHECK(cas_word.size == Size::Word);
    check_operand(cas_word.dst, {Mode::AnPost, 0, 0, 0, 0, 0});

    Insn cas_long = decode020({0x0EE7, 0x0081});
    CHECK(cas_long.op == Op::CAS);
    CHECK(cas_long.size == Size::Long);
    check_operand(cas_long.dst, {Mode::AnPre, 7, 0, 0, 0, 0});

    Insn cas_reserved = decode020({0x0AD0, 0xFE3F});
    CHECK(cas_reserved.op == Op::Illegal);
    CHECK_EQ(cas_reserved.words, 1u);

    Insn cas2_word = decode020({0x0CFC, 0x80C1, 0x9102});
    CHECK(cas2_word.op == Op::CAS2);
    CHECK(cas2_word.size == Size::Word);
    CHECK_EQ(cas2_word.words, 3u);
    check_none(cas2_word.src);
    check_none(cas2_word.dst);
    check_cas(cas2_word.extra[0], {1, 3, true, 0});
    check_cas(cas2_word.extra[1], {2, 4, true, 1});

    Insn cas2_long = decode020({0x0EFC, 0x4080, 0xD0C1});
    CHECK(cas2_long.op == Op::CAS2);
    CHECK(cas2_long.size == Size::Long);
    CHECK_EQ(cas2_long.words, 3u);
    check_cas(cas2_long.extra[0], {0, 2, false, 4});
    check_cas(cas2_long.extra[1], {1, 3, true, 5});

    Insn cas2_reserved = decode020({0x0CFC, 0x7FFF, 0x7FFF});
    CHECK(cas2_reserved.op == Op::Illegal);
    CHECK_EQ(cas2_reserved.words, 1u);

    Insn chk2 = decode020({0x04D0, 0x3800});
    CHECK(chk2.op == Op::CHK2);
    CHECK(chk2.size == Size::Long);
    CHECK_EQ(chk2.words, 2u);
    check_operand(chk2.src, {Mode::AnInd, 0, 0, 0, 0, 0});
    check_none(chk2.dst);
    check_reg(chk2, {false, 3, true});

    Insn cmp2 = decode020({0x00D1, 0xA000});
    CHECK(cmp2.op == Op::CMP2);
    CHECK(cmp2.size == Size::Byte);
    CHECK_EQ(cmp2.words, 2u);
    check_operand(cmp2.src, {Mode::AnInd, 1, 0, 0, 0, 0});
    check_reg(cmp2, {true, 2, false});

    Insn cmp2_pc = decode020({0x02FA, 0x0000, 0x0004});
    CHECK(cmp2_pc.op == Op::CMP2);
    CHECK(cmp2_pc.size == Size::Word);
    CHECK_EQ(cmp2_pc.words, 3u);
    check_operand(cmp2_pc.src, {Mode::PcDisp, 0, 0, 4, 0, 4});

    Insn chk2_reserved = decode020({0x04D0, 0x3FFF});
    CHECK(chk2_reserved.op == Op::Illegal);
    CHECK_EQ(chk2_reserved.words, 1u);

    Insn cmp2_reserved = decode020({0x00D1, 0xA001});
    CHECK(cmp2_reserved.op == Op::Illegal);
    CHECK_EQ(cmp2_reserved.words, 1u);

    Insn bftst = decode020({0xE8C0, 0x0108});
    CHECK(bftst.op == Op::BFTST);
    CHECK(bftst.size == Size::None);
    CHECK_EQ(bftst.words, 2u);
    check_operand(bftst.dst, {Mode::Dn, 0, 0, 0, 0, 0});
    check_field(bftst, {0, false, 4, false, 8});

    Insn bfextu = decode020({0xE9D0, 0x3862});
    CHECK(bfextu.op == Op::BFEXTU);
    CHECK_EQ(bfextu.words, 2u);
    check_operand(bfextu.dst, {Mode::AnInd, 0, 0, 0, 0, 0});
    check_field(bfextu, {3, true, 1, true, 2});

    Insn bfexts = decode020({0xEBE9, 0x4780, 0x0002});
    CHECK(bfexts.op == Op::BFEXTS);
    CHECK_EQ(bfexts.words, 3u);
    check_operand(bfexts.dst, {Mode::AnDisp, 1, 0, 2, 0, 4});
    check_field(bfexts, {4, false, 30, false, 0});

    Insn bfffo = decode020({0xEDC5, 0x6000});
    CHECK(bfffo.op == Op::BFFFO);
    check_operand(bfffo.dst, {Mode::Dn, 5, 0, 0, 0, 0});
    check_field(bfffo, {6, false, 0, false, 0});

    Insn bfins = decode020({0xEFD2, 0x7003});
    CHECK(bfins.op == Op::BFINS);
    CHECK_EQ(bfins.words, 2u);
    check_operand(bfins.dst, {Mode::AnInd, 2, 0, 0, 0, 0});
    check_field(bfins, {7, false, 0, false, 3});

    Insn bfchg = decode020({0xEAD0, 0x01C2});
    CHECK(bfchg.op == Op::BFCHG);
    CHECK_EQ(bfchg.words, 2u);
    check_operand(bfchg.dst, {Mode::AnInd, 0, 0, 0, 0, 0});

    Insn bfclr = decode020({0xECC1, 0x0885});
    CHECK(bfclr.op == Op::BFCLR);
    CHECK_EQ(bfclr.words, 2u);
    check_operand(bfclr.dst, {Mode::Dn, 1, 0, 0, 0, 0});
    check_field(bfclr, {0, true, 2, false, 5});

    Insn bfset = decode020({0xEEF8, 0x0001, 0x1000});
    CHECK(bfset.op == Op::BFSET);
    CHECK_EQ(bfset.words, 3u);
    check_operand(bfset.dst, {Mode::AbsW, 0, 0, 0x1000, 0, 4});

    Insn field_extu = decode020({0xE9C0, 0x97C0});
    CHECK(field_extu.op == Op::BFEXTU);
    CHECK_EQ(field_extu.words, 2u);
    check_operand(field_extu.dst, {Mode::Dn, 0, 0, 0, 0, 0});
    check_field(field_extu, {1, false, 31, false, 0});

    Insn bftst_top = decode020({0xE8C0, 0x8108});
    CHECK(bftst_top.op == Op::BFTST);
    CHECK_EQ(bftst_top.words, 2u);
    check_operand(bftst_top.dst, {Mode::Dn, 0, 0, 0, 0, 0});
    check_field(bftst_top, {0, false, 4, false, 8});

    Insn bfexts_top = decode020({0xEBE9, 0xC780, 0x0002});
    CHECK(bfexts_top.op == Op::BFEXTS);
    CHECK_EQ(bfexts_top.words, 3u);
    check_operand(bfexts_top.dst, {Mode::AnDisp, 1, 0, 2, 0, 4});
    check_field(bfexts_top, {4, false, 30, false, 0});

    Insn bfchg_top = decode020({0xEAD0, 0x81C2});
    CHECK(bfchg_top.op == Op::BFCHG);
    CHECK_EQ(bfchg_top.words, 2u);
    check_operand(bfchg_top.dst, {Mode::AnInd, 0, 0, 0, 0, 0});
    check_field(bfchg_top, {0, false, 7, false, 2});

    Insn bfffo_top = decode020({0xEDC5, 0xE000});
    CHECK(bfffo_top.op == Op::BFFFO);
    CHECK_EQ(bfffo_top.words, 2u);
    check_operand(bfffo_top.dst, {Mode::Dn, 5, 0, 0, 0, 0});
    check_field(bfffo_top, {6, false, 0, false, 0});

    Insn bfclr_top = decode020({0xECC1, 0x8885});
    CHECK(bfclr_top.op == Op::BFCLR);
    CHECK_EQ(bfclr_top.words, 2u);
    check_operand(bfclr_top.dst, {Mode::Dn, 1, 0, 0, 0, 0});
    check_field(bfclr_top, {0, true, 2, false, 5});

    Insn bfset_top = decode020({0xEEF8, 0x8001, 0x1000});
    CHECK(bfset_top.op == Op::BFSET);
    CHECK_EQ(bfset_top.words, 3u);
    check_operand(bfset_top.dst, {Mode::AbsW, 0, 0, 0x1000, 0, 4});
    check_field(bfset_top, {0, false, 0, false, 1});

    Insn bfins_top = decode020({0xEFE9, 0xD922, 0x0000});
    CHECK(bfins_top.op == Op::BFINS);
    CHECK_EQ(bfins_top.words, 3u);
    check_operand(bfins_top.dst, {Mode::AnDisp, 1, 0, 0, 0, 4});
    check_field(bfins_top, {5, true, 4, true, 2});

    Insn bfins_plain = decode020({0xEFE9, 0x5922, 0x0000});
    CHECK(bfins_plain.op == Op::BFINS);
    CHECK_EQ(bfins_plain.words, 3u);
    check_operand(bfins_plain.dst, {Mode::AnDisp, 1, 0, 0, 0, 4});
    check_field(bfins_plain, {5, true, 4, true, 2});

    Insn bftst_bit14 = decode020({0xE8C0, 0x4108});
    CHECK(bftst_bit14.op == Op::Illegal);
    CHECK_EQ(bftst_bit14.words, 1u);

    Insn bfchg_bit14 = decode020({0xEAD0, 0x41C2});
    CHECK(bfchg_bit14.op == Op::Illegal);
    CHECK_EQ(bfchg_bit14.words, 1u);

    Insn bfclr_bit14 = decode020({0xECC1, 0x4885});
    CHECK(bfclr_bit14.op == Op::Illegal);
    CHECK_EQ(bfclr_bit14.words, 1u);

    Insn bfset_bit14 = decode020({0xEEF8, 0x4001, 0x1000});
    CHECK(bfset_bit14.op == Op::Illegal);
    CHECK_EQ(bfset_bit14.words, 1u);

    Insn field_pc = decode020({0xEAFA, 0x0000, 0x0004});
    CHECK(field_pc.op == Op::Illegal);
    CHECK_EQ(field_pc.words, 1u);

    Insn pack_pre = decode020({0x8348, 0x3030});
    CHECK(pack_pre.op == Op::PACK);
    CHECK(pack_pre.size == Size::Byte);
    CHECK_EQ(pack_pre.words, 2u);
    check_operand(pack_pre.src, {Mode::AnPre, 0, 0, 0, 0, 0});
    check_operand(pack_pre.dst, {Mode::AnPre, 1, 0, 0, 0, 0});
    CHECK_EQ(pack_pre.extra[0], 0x3030u);

    Insn pack_dn = decode020({0x8340, 0x0000});
    CHECK(pack_dn.op == Op::PACK);
    CHECK_EQ(pack_dn.words, 2u);
    check_operand(pack_dn.src, {Mode::Dn, 0, 0, 0, 0, 0});
    check_operand(pack_dn.dst, {Mode::Dn, 1, 0, 0, 0, 0});

    Insn unpk_dn = decode020({0x8782, 0x3030});
    CHECK(unpk_dn.op == Op::UNPK);
    CHECK_EQ(unpk_dn.words, 2u);
    check_operand(unpk_dn.src, {Mode::Dn, 2, 0, 0, 0, 0});
    check_operand(unpk_dn.dst, {Mode::Dn, 3, 0, 0, 0, 0});
    CHECK_EQ(unpk_dn.extra[0], 0x3030u);

    Insn unpk_pre = decode020({0x878A, 0x0000});
    CHECK(unpk_pre.op == Op::UNPK);
    CHECK_EQ(unpk_pre.words, 2u);
    check_operand(unpk_pre.src, {Mode::AnPre, 2, 0, 0, 0, 0});
    check_operand(unpk_pre.dst, {Mode::AnPre, 3, 0, 0, 0, 0});

    check_illegal_68000({0x4C01, 0x2800});
    check_illegal_68000({0x4C41, 0x2002});
    check_illegal_68000({0x0AD0, 0x0081});
    check_illegal_68000({0x0CFC, 0x80C1, 0x9102});
    check_illegal_68000({0x04D0, 0x3800});
    check_illegal_68000({0xE8C0, 0x0108});
    check_illegal_68000({0xE8C0, 0x8108});
    check_illegal_68000({0x8348, 0x3030});
    check_illegal_68000({0x8782, 0x3030});
}

void brief_index_words() {
    Insn scaled = decode020({0x2030, 0x1C08});  // move.l (8,a0,d1.l*4),d0
    CHECK(scaled.op == Op::MOVE);
    CHECK_EQ(scaled.words, 2u);
    check_operand(scaled.src, {Mode::AnIndex, 0, 0x1C08, 8, 0, 2});

    Insn plain = decode020({0x2030, 0x1200});  // move.l (a0,d1.w*2),d0
    CHECK(plain.op == Op::MOVE);
    CHECK_EQ(plain.words, 2u);
    check_operand(plain.src, {Mode::AnIndex, 0, 0x1200, 0, 0, 2});
}

void full_format_base_displacements() {
    Insn long_disp = decode020({0x2030, 0x1F30, 0x1234, 0x5678});
    CHECK(long_disp.op == Op::MOVE);
    CHECK_EQ(long_disp.words, 4u);
    check_operand(long_disp.src, {Mode::AnIndex, 0, 0x1F30, 0x12345678, 0, 2});

    Insn word_disp = decode020({0x2030, 0x1120, 0x1234});
    CHECK(word_disp.op == Op::MOVE);
    CHECK_EQ(word_disp.words, 3u);
    check_operand(word_disp.src, {Mode::AnIndex, 0, 0x1120, 0x1234, 0, 2});

    Insn absolute = decode020({0x2030, 0x01E1, 0x1000});  // move.l ([0x1000]),d0
    CHECK(absolute.op == Op::MOVE);
    CHECK_EQ(absolute.words, 3u);
    check_operand(absolute.src, {Mode::AnIndex, 0, 0x01E1, 0x1000, 0, 2});

    Insn bare = decode020({0x2030, 0x0151});  // move.l ([a0]),d0
    CHECK(bare.op == Op::MOVE);
    CHECK_EQ(bare.words, 2u);
    check_operand(bare.src, {Mode::AnIndex, 0, 0x0151, 0, 0, 2});

    Insn no_indirect = decode020({0x2030, 0x1D90});  // move.l (d1.l*4),d0
    CHECK(no_indirect.op == Op::MOVE);
    CHECK_EQ(no_indirect.words, 2u);
    check_operand(no_indirect.src, {Mode::AnIndex, 0, 0x1D90, 0, 0, 2});
}

void full_format_outer_displacements() {
    Insn post = decode020({0x2030, 0x1D22, 0x0010, 0x0020});
    CHECK(post.op == Op::MOVE);
    CHECK_EQ(post.words, 4u);
    check_operand(post.src, {Mode::AnIndex, 0, 0x1D22, 0x10, 0x20, 2});

    Insn pre = decode020({0x2030, 0x1D26, 0x0010, 0x0020});
    CHECK(pre.op == Op::MOVE);
    CHECK_EQ(pre.words, 4u);
    check_operand(pre.src, {Mode::AnIndex, 0, 0x1D26, 0x10, 0x20, 2});

    Insn long_outer = decode020({0x2030, 0x0173, 0x1234, 0x5678, 0x0765, 0x4321});
    CHECK(long_outer.op == Op::MOVE);
    CHECK_EQ(long_outer.words, 6u);
    check_operand(long_outer.src, {Mode::AnIndex, 0, 0x0173, 0x12345678, 0x07654321, 2});

    Insn negative = decode020({0x2030, 0x1912, 0xFFFC});  // move.l ([a0,d1.l],-4),d0
    CHECK(negative.op == Op::MOVE);
    CHECK_EQ(negative.words, 3u);
    check_operand(negative.src, {Mode::AnIndex, 0, 0x1912, 0, 0xFFFFFFFC, 2});
}

void pc_relative_full_format() {
    Insn i = decode020({0x203B, 0x23A2, 0x0100, 0x0008});
    CHECK(i.op == Op::MOVE);
    CHECK_EQ(i.words, 4u);
    check_operand(i.src, {Mode::PcIndex, 0, 0x23A2, 0x100, 8, 2});
}

void both_operands_can_be_full_format() {
    Insn i = decode020({0x23B0, 0x0173, 0x1234, 0x5678, 0x0765, 0x4321,
                        0x0173, 0x1234, 0x5678, 0x0765, 0x4321});
    CHECK(i.op == Op::MOVE);
    CHECK_EQ(i.words, 11u);
    check_operand(i.src, {Mode::AnIndex, 0, 0x0173, 0x12345678, 0x07654321, 2});
    check_operand(i.dst, {Mode::AnIndex, 1, 0x0173, 0x12345678, 0x07654321, 12});
}

void long_branches() {
    Insn bra = decode020({0x60FF, 0x0000, 0x00FE});
    CHECK(bra.op == Op::BRA);
    CHECK(bra.size == Size::Long);
    CHECK_EQ(bra.words, 3u);
    CHECK(bra.dst.mode == Mode::PcDisp);
    CHECK_EQ(bra.dst.value, 0xFEu);
    CHECK_EQ(bra.dst.ext_at, 2u);

    Insn bsr = decode020({0x61FF, 0x0001, 0x0000});
    CHECK(bsr.op == Op::BSR);
    CHECK(bsr.size == Size::Long);
    CHECK_EQ(bsr.words, 3u);
    CHECK_EQ(bsr.dst.value, 0x10000u);
    CHECK_EQ(bsr.dst.ext_at, 2u);

    Insn beq = decode020({0x67FF, 0xFFFD, 0xFFFE});
    CHECK(beq.op == Op::Bcc);
    CHECK_EQ(beq.cond, 7u);
    CHECK(beq.size == Size::Long);
    CHECK_EQ(beq.words, 3u);
    CHECK_EQ(beq.dst.value, 0xFFFDFFFEu);
    CHECK_EQ(beq.dst.ext_at, 2u);
}

void reserved_full_format_words_are_illegal() {
    for (u16 ext : {0x0100u, 0x0114u, 0x0155u}) {
        Insn i = decode020({0x2030, ext});
        CHECK(i.op == Op::Illegal);
        CHECK_EQ(i.words, 1u);
    }
}

void the_68000_model_is_unchanged() {
    Insn index = decode_words({0x2030, 0x0173});
    CHECK_EQ(index.words, 2u);
    check_operand(index.src, {Mode::AnIndex, 0, 0x0173, 0x73, 0, 2});

    Insn bra = decode_words({0x60FF});
    CHECK(bra.op == Op::BRA);
    CHECK(bra.size == Size::Byte);
    CHECK_EQ(bra.words, 1u);
    CHECK_EQ(bra.dst.value, 0xFFFFFFFFu);
}

void truncated_instructions_fail() {
    CHECK(!decodes020({0x60FF, 0x0000}));
    CHECK(!decodes020({0x2030, 0x1D26, 0x0010}));
}

void control_and_simple_instructions() {
    Insn ccr_dn = decode020({0x42C0});
    CHECK(ccr_dn.op == Op::MOVE_FROM_CCR);
    CHECK(ccr_dn.size == Size::Word);
    CHECK_EQ(ccr_dn.words, 1u);
    check_none(ccr_dn.src);
    check_operand(ccr_dn.dst, {Mode::Dn, 0, 0, 0, 0, 0});

    Insn ccr_ind = decode020({0x42D0});
    CHECK(ccr_ind.op == Op::MOVE_FROM_CCR);
    check_operand(ccr_ind.dst, {Mode::AnInd, 0, 0, 0, 0, 0});

    Insn ccr_post = decode020({0x42D8});
    CHECK(ccr_post.op == Op::MOVE_FROM_CCR);
    check_operand(ccr_post.dst, {Mode::AnPost, 0, 0, 0, 0, 0});

    Insn extb = decode020({0x49C3});
    CHECK(extb.op == Op::EXTB);
    CHECK(extb.size == Size::Long);
    CHECK_EQ(extb.words, 1u);
    check_operand(extb.dst, {Mode::Dn, 3, 0, 0, 0, 0});

    Insn chk = decode020({0x4501});
    CHECK(chk.op == Op::CHK);
    CHECK(chk.size == Size::Long);
    CHECK_EQ(chk.words, 1u);
    check_operand(chk.src, {Mode::Dn, 1, 0, 0, 0, 0});
    check_operand(chk.dst, {Mode::Dn, 2, 0, 0, 0, 0});

    Insn chk_ind = decode020({0x4F10});
    CHECK(chk_ind.op == Op::CHK);
    CHECK(chk_ind.size == Size::Long);
    check_operand(chk_ind.src, {Mode::AnInd, 0, 0, 0, 0, 0});
    check_operand(chk_ind.dst, {Mode::Dn, 7, 0, 0, 0, 0});

    Insn link = decode020({0x480E, 0xFFFF, 0x0000});
    CHECK(link.op == Op::LINK);
    CHECK(link.size == Size::Long);
    CHECK_EQ(link.words, 3u);
    check_operand(link.src, {Mode::An, 6, 0, 0, 0, 0});
    check_operand(link.dst, {Mode::Imm, 0, 0, 0xFFFF0000u, 0, 2});

    Insn link_neg = decode020({0x480D, 0xFFFF, 0xFFF8});
    CHECK(link_neg.op == Op::LINK);
    CHECK(link_neg.size == Size::Long);
    CHECK_EQ(link_neg.words, 3u);
    check_operand(link_neg.src, {Mode::An, 5, 0, 0, 0, 0});
    check_operand(link_neg.dst, {Mode::Imm, 0, 0, 0xFFFFFFF8u, 0, 2});

    Insn rtd = decode020({0x4E74, 0x0008});
    CHECK(rtd.op == Op::RTD);
    CHECK(rtd.size == Size::None);
    CHECK_EQ(rtd.words, 2u);
    check_operand(rtd.dst, {Mode::Imm, 0, 0, 8, 0, 2});

    Insn rtd_neg = decode020({0x4E74, 0xFFFC});
    CHECK(rtd_neg.op == Op::RTD);
    CHECK_EQ(rtd_neg.words, 2u);
    check_operand(rtd_neg.dst, {Mode::Imm, 0, 0, 0xFFFFFFFCu, 0, 2});

    Insn movec = decode020({0x4E7A, 0x0801});
    CHECK(movec.op == Op::MOVEC);
    CHECK(movec.size == Size::Long);
    CHECK_EQ(movec.words, 2u);
    CHECK_EQ(movec.extra[0], 0x0801u);
    check_none(movec.src);
    check_none(movec.dst);
    ControlSpec to_data = control_spec(movec.extra[0]);
    CHECK(!to_data.address);
    CHECK_EQ(to_data.reg, 0u);
    CHECK_EQ(to_data.control, 0x801u);

    Insn to_control = decode020({0x4E7B, 0x9801});
    CHECK(to_control.op == Op::MOVEC);
    CHECK_EQ(to_control.words, 2u);
    ControlSpec to_control_spec = control_spec(to_control.extra[0]);
    CHECK(to_control_spec.address);
    CHECK_EQ(to_control_spec.reg, 1u);
    CHECK_EQ(to_control_spec.control, 0x801u);

    for (u16 ext : {0x7002u, 0x8000u, 0x2804u}) {
        Insn i = decode020({0x4E7A, ext});
        CHECK(i.op == Op::MOVEC);
        CHECK_EQ(i.words, 2u);
        CHECK_EQ(i.extra[0], ext);
    }

    for (u16 ext : {0x0003u, 0x0805u, 0x0808u}) {
        Insn i = decode020({0x4E7A, ext});
        CHECK(i.op == Op::Illegal);
        CHECK_EQ(i.words, 1u);
        check_none(i.src);
        check_none(i.dst);
    }

    Insn moves = decode020({0x0E90, 0x1000});
    CHECK(moves.op == Op::MOVES);
    CHECK(moves.size == Size::Long);
    CHECK_EQ(moves.words, 2u);
    CHECK_EQ(moves.extra[0], 0x1000u);
    check_none(moves.src);
    check_operand(moves.dst, {Mode::AnInd, 0, 0, 0, 0, 0});
    RegSpec to_memory = reg_spec(moves.extra[0]);
    CHECK(!to_memory.address);
    CHECK_EQ(to_memory.reg, 1u);
    CHECK(!to_memory.flag);

    Insn moves_word = decode020({0x0E59, 0x2800});
    CHECK(moves_word.op == Op::MOVES);
    CHECK(moves_word.size == Size::Word);
    check_operand(moves_word.dst, {Mode::AnPost, 1, 0, 0, 0, 0});
    RegSpec from_memory = reg_spec(moves_word.extra[0]);
    CHECK(!from_memory.address);
    CHECK_EQ(from_memory.reg, 2u);
    CHECK(from_memory.flag);

    Insn moves_dn = decode020({0x0E80, 0x1000});
    CHECK(moves_dn.op == Op::Illegal);
    CHECK_EQ(moves_dn.words, 1u);

    Insn moves_bad = decode020({0x0E90, 0x17FF});
    CHECK(moves_bad.op == Op::Illegal);
    CHECK_EQ(moves_bad.words, 1u);

    Insn trap_none = decode020({0x57FC});
    CHECK(trap_none.op == Op::TRAPcc);
    CHECK(trap_none.size == Size::None);
    CHECK_EQ(trap_none.cond, 7u);
    CHECK_EQ(trap_none.words, 1u);

    Insn trap_word = decode020({0x56FA, 0x1234});
    CHECK(trap_word.op == Op::TRAPcc);
    CHECK(trap_word.size == Size::Word);
    CHECK_EQ(trap_word.cond, 6u);
    CHECK_EQ(trap_word.words, 2u);
    check_operand(trap_word.src, {Mode::Imm, 0, 0, 0x1234u, 0, 2});

    Insn trap_long = decode020({0x52FB, 0x1234, 0x5678});
    CHECK(trap_long.op == Op::TRAPcc);
    CHECK(trap_long.size == Size::Long);
    CHECK_EQ(trap_long.cond, 2u);
    CHECK_EQ(trap_long.words, 3u);
    check_operand(trap_long.src, {Mode::Imm, 0, 0, 0x12345678u, 0, 2});

    Insn tst_an = decode020({0x4A88});
    CHECK(tst_an.op == Op::TST);
    CHECK(tst_an.size == Size::Long);
    CHECK_EQ(tst_an.words, 1u);
    check_operand(tst_an.dst, {Mode::An, 0, 0, 0, 0, 0});

    Insn tst_an_word = decode020({0x4A49});
    CHECK(tst_an_word.op == Op::TST);
    CHECK(tst_an_word.size == Size::Word);
    check_operand(tst_an_word.dst, {Mode::An, 1, 0, 0, 0, 0});

    Insn tst_bad = decode020({0x4A08});
    CHECK(tst_bad.op == Op::Illegal);
    CHECK_EQ(tst_bad.words, 1u);

    Insn tst_pc = decode020({0x4A7A, 0x0004});
    CHECK(tst_pc.op == Op::TST);
    CHECK(tst_pc.size == Size::Word);
    CHECK_EQ(tst_pc.words, 2u);
    check_operand(tst_pc.dst, {Mode::PcDisp, 0, 0, 4, 0, 2});

    Insn tst_imm = decode020({0x4ABC, 0x0000, 0x0000});
    CHECK(tst_imm.op == Op::TST);
    CHECK(tst_imm.size == Size::Long);
    CHECK_EQ(tst_imm.words, 3u);
    check_operand(tst_imm.dst, {Mode::Imm, 0, 0, 0, 0, 2});

    Insn cmp_pc = decode020({0x0C7A, 0x0005, 0x0006});
    CHECK(cmp_pc.op == Op::CMPI);
    CHECK(cmp_pc.size == Size::Word);
    CHECK_EQ(cmp_pc.words, 3u);
    check_operand(cmp_pc.src, {Mode::Imm, 0, 0, 5, 0, 2});
    check_operand(cmp_pc.dst, {Mode::PcDisp, 0, 0, 6, 0, 4});

    Insn cmp_index = decode020({0x0CBB, 0x1234, 0x5678, 0x02FC});
    CHECK(cmp_index.op == Op::CMPI);
    CHECK(cmp_index.size == Size::Long);
    CHECK_EQ(cmp_index.words, 4u);
    check_operand(cmp_index.src, {Mode::Imm, 0, 0, 0x12345678u, 0, 2});
    check_operand(cmp_index.dst, {Mode::PcIndex, 0, 0x02FC, 0xFFFFFFFCu, 0, 6});

    Insn bkpt = decode020({0x484B});
    CHECK(bkpt.op == Op::Illegal);
    CHECK_EQ(bkpt.words, 1u);

    Insn callm = decode020({0x06D0, 0x0004});
    CHECK(callm.op == Op::Illegal);
    CHECK_EQ(callm.words, 1u);

    Insn rtm = decode020({0x06C1});
    CHECK(rtm.op == Op::Illegal);
    CHECK_EQ(rtm.words, 1u);
}

void the_68000_model_keeps_them_illegal() {
    check_illegal_68000({0x42C0});
    check_illegal_68000({0x42D0});
    check_illegal_68000({0x42D8});
    check_illegal_68000({0x49C3});
    check_illegal_68000({0x4501});
    check_illegal_68000({0x4F10});
    check_illegal_68000({0x480E, 0xFFFF, 0x0000});
    check_illegal_68000({0x480D, 0xFFFF, 0xFFF8});
    check_illegal_68000({0x4E74, 0x0008});
    check_illegal_68000({0x4E74, 0xFFFC});
    check_illegal_68000({0x4E7A, 0x0801});
    check_illegal_68000({0x4E7B, 0x9801});
    check_illegal_68000({0x4E7A, 0x7002});
    check_illegal_68000({0x4E7A, 0x8000});
    check_illegal_68000({0x4E7A, 0x2804});
    check_illegal_68000({0x0E90, 0x1000});
    check_illegal_68000({0x0E59, 0x2800});
    check_illegal_68000({0x57FC});
    check_illegal_68000({0x56FA, 0x1234});
    check_illegal_68000({0x52FB, 0x1234, 0x5678});
    check_illegal_68000({0x4A88});
    check_illegal_68000({0x4A49});
    check_illegal_68000({0x4A7A, 0x0004});
    check_illegal_68000({0x4ABC, 0x0000, 0x0000});
    check_illegal_68000({0x0C7A, 0x0005, 0x0006});
    check_illegal_68000({0x0CBB, 0x1234, 0x5678, 0x02FC});
}

// Every table entry on its own: a sane length, operands only where there
// is an instruction, and no read outside a memory sized to the length.
void every_opcode_is_consistent_020() {
    decode_init();
    u8 pad[22] = {};
    for (u32 opcode = 0; opcode < 0x10000; ++opcode) {
        pad[0] = static_cast<u8>(opcode >> 8);
        pad[1] = static_cast<u8>(opcode);
        Insn insn{};
        CHECK(decode(GuestMemory{pad, 22}, 0, insn, CpuModel::M68020));
        CHECK_EQ(insn.opcode, opcode);
        CHECK(insn.words >= 1 && insn.words <= 11);
        if (insn.op == Op::Illegal || insn.op == Op::ALine || insn.op == Op::FLine) {
            CHECK_EQ(insn.words, 1u);
            CHECK(insn.src.mode == Mode::None);
            CHECK(insn.dst.mode == Mode::None);
        }
        if ((opcode >> 12) == 0xA) {
            CHECK(insn.op == Op::ALine);
        }
        if ((opcode >> 12) == 0xF) {
            CHECK(insn.op == Op::FLine);
        }

        // Exactly the instruction's own bytes decode; one word less does not.
        u32 bytes = insn.words * 2u;
        std::vector<u8> exact(pad, pad + bytes);
        Insn again{};
        CHECK(decode(GuestMemory{exact.data(), bytes}, 0, again, CpuModel::M68020));
        CHECK_EQ(again.words, insn.words);
        if (insn.words > 1) {
            Insn cut{};
            CHECK(!decode(GuestMemory{exact.data(), bytes - 2}, 0, cut, CpuModel::M68020));
        }
    }
}

u32 next_random(u32& state) {
    state = state * 1664525u + 1013904223u;
    return state >> 8;
}

// Walks a seeded stream holding every opcode once and compares instruction
// boundaries with objdump, as the 68000 walk does. The filler may set bit 8
// of an index word, which makes it a 68020 full-format word. A disagreement
// ends the pass and the next one starts after the opcode involved, so one
// fault cannot hide another.
void lengths_agree_with_objdump_020() {
    if (access(kObjdump, X_OK) != 0) {
        std::fprintf(stderr, "test_m68k_decode020: %s missing, objdump check skipped\n",
                     kObjdump);
        return;
    }
    decode_init();
    u32 state = 0x68020u;
    std::vector<u32> order(0x10000);
    for (u32 i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    for (u32 i = order.size() - 1; i > 0; --i) {
        u32 j = next_random(state) % (i + 1);
        u32 tmp = order[i];
        order[i] = order[j];
        order[j] = tmp;
    }

    std::vector<Item> items;
    for (u32 opcode : order) {
        u16 filler[11] = {static_cast<u16>(opcode)};
        for (int k = 1; k < 11; ++k) {
            filler[k] = static_cast<u16>(next_random(state));
        }
        u8 raw[22];
        for (int k = 0; k < 11; ++k) {
            raw[2 * k] = static_cast<u8>(filler[k] >> 8);
            raw[2 * k + 1] = static_cast<u8>(filler[k]);
        }
        Insn insn{};
        CHECK(decode(GuestMemory{raw, 22}, 0, insn, CpuModel::M68020));
        if (insn.op == Op::Illegal || insn.op == Op::ALine || insn.op == Op::FLine) {
            continue;
        }
        Item item;
        item.words.assign(filler, filler + insn.words);
        if (insn.op >= Op::BFTST && insn.op <= Op::BFINS) {
            // objdump rejects a set bit 15 in a bit field extension word; the
            // decoder ignores it, so the comparison leaves the bit clear.
            item.words[1] &= 0x7FFF;
        }
        items.push_back(item);
    }
    CHECK(items.size() > 20000);

    constexpr size_t kChunk = 4096;
    size_t start = 0;
    size_t disagreements = 0;
    while (start < items.size()) {
        size_t count = items.size() - start < kChunk ? items.size() - start : kChunk;
        std::string bad;
        size_t agreed = run_objdump(items, start, count, "m68k:68020", bad);
        if (agreed == count) {
            start += count;
            continue;
        }
        if (disagreements++ < 20) {
            std::fprintf(stderr, "%s\n", bad.c_str());
        }
        start += agreed + 1;
    }
    CHECK_EQ(disagreements, 0u);
}

}

int main() {
    brief_index_words();
    full_format_base_displacements();
    full_format_outer_displacements();
    pc_relative_full_format();
    both_operands_can_be_full_format();
    long_branches();
    reserved_full_format_words_are_illegal();
    the_68000_model_is_unchanged();
    truncated_instructions_fail();
    control_and_simple_instructions();
    the_68000_model_keeps_them_illegal();
    arithmetic_and_field_instructions();
    every_opcode_is_consistent_020();
    lengths_agree_with_objdump_020();
    return check::finish("test_m68k_decode020");
}
