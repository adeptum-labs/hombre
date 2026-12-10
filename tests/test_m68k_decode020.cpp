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

#include <initializer_list>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;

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
    every_opcode_is_consistent_020();
    return check::finish("test_m68k_decode020");
}
