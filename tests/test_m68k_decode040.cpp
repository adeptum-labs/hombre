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

// The decoder for a 68040: its F-line instructions, its control registers,
// and that the rest is as on a 68020.

#include "check.hpp"
#include "m68k/decode.hpp"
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

Insn decoded(std::initializer_list<u16> words, CpuModel model = CpuModel::M68040) {
    Image image(words);
    Insn insn{};
    CHECK(decode(image.memory(), 0, insn, model));
    return insn;
}

void check_line_f(std::initializer_list<u16> words) {
    const Insn in = decoded(words);
    CHECK_EQ(in.op, Op::FLine);
    CHECK_EQ(in.words, 1u);
    CHECK_EQ(in.cond, 0u);
    CHECK(in.src.mode == Mode::None && in.dst.mode == Mode::None);
}

void float_operations() {
    Insn in = decoded({0xF200, 0x0522});  // fadd.x fp1,fp2
    CHECK_EQ(in.op, Op::FOP);
    CHECK_EQ(in.words, 2u);
    CHECK_EQ(in.src.mode, Mode::None);
    FloatCommand c = float_command(in.extra[0]);
    CHECK(!c.from_ea && !c.constant);
    CHECK_EQ(c.source, 1u);
    CHECK_EQ(c.reg, 2u);
    CHECK_EQ(c.operation, 0x22u);

    in = decoded({0xF228, 0x54A3, 0x0010});  // fmul.d 16(a0),fp1
    CHECK_EQ(in.op, Op::FOP);
    CHECK_EQ(in.words, 3u);
    CHECK_EQ(in.size, Size::None);
    CHECK_EQ(in.src.mode, Mode::AnDisp);
    CHECK_EQ(in.src.value, 16u);
    CHECK_EQ(in.src.ext_at, 4u);
    c = float_command(in.extra[0]);
    CHECK(c.from_ea);
    CHECK_EQ(c.format, FloatFormat::Double);
    CHECK_EQ(c.reg, 1u);

    in = decoded({0xF203, 0x5000});  // fmove.w d3,fp0
    CHECK_EQ(in.op, Op::FOP);
    CHECK_EQ(in.size, Size::Word);
    CHECK_EQ(in.src.mode, Mode::Dn);
    CHECK_EQ(in.src.reg, 3u);

    in = decoded({0xF23C, 0x4480, 0x3F80, 0x0000});  // fmove.s #1,fp1
    CHECK_EQ(in.words, 4u);
    CHECK_EQ(in.src.mode, Mode::Imm);
    CHECK_EQ(in.src.value, 0x3F800000u);
    in = decoded({0xF23C, 0x5400, 0x1122, 0x3344, 0x5566, 0x7788});  // fmove.d #..,fp0
    CHECK_EQ(in.words, 6u);
    CHECK_EQ(in.src.value, 0x11223344u);
    CHECK_EQ(in.src.outer, 0x55667788u);
    in = decoded({0xF23C, 0x4800, 0x1122, 0x0000, 0x5566, 0x7788, 0x99AA, 0xBBCC});  // .x
    CHECK_EQ(in.words, 8u);
    CHECK_EQ(in.src.value, 0x11220000u);
    CHECK_EQ(in.src.outer, 0x55667788u);
    CHECK_EQ(in.imm_low, 0x99AABBCCu);

    in = decoded({0xF200, 0x5C32});  // fmovecr #$32,fp0
    CHECK_EQ(in.op, Op::FOP);
    CHECK(float_command(in.extra[0]).constant);
    CHECK_EQ(float_command(in.extra[0]).operation, 0x32u);

    in = decoded({0xF210, 0x7480});  // fmove.d fp1,(a0)
    CHECK_EQ(in.op, Op::FSTORE);
    CHECK_EQ(in.dst.mode, Mode::AnInd);
    CHECK_EQ(float_command(in.extra[0]).reg, 1u);

    // Doubles and extendeds do not fit a data register, An is no operand,
    // and memory the pc points at is not written.
    check_line_f({0xF200, 0x5400});
    check_line_f({0xF200, 0x6800});
    check_line_f({0xF208, 0x4400});
    check_line_f({0xF23A, 0x7480, 0x0000});
    // Commands no 68040 or its support software has.
    check_line_f({0xF200, 0x0005});
    check_line_f({0xF200, 0x007F});
    check_line_f({0xF200, 0x2000});
}

void float_moves_of_several_registers() {
    Insn in = decoded({0xF227, 0xE003});  // fmovem.x fp0-fp1,-(sp)
    CHECK_EQ(in.op, Op::FMOVEM);
    CHECK_EQ(in.dst.mode, Mode::AnPre);
    CHECK_EQ(in.dst.reg, 7u);
    in = decoded({0xF21F, 0xD0C0});  // fmovem.x (sp)+,fp0-fp1
    CHECK_EQ(in.op, Op::FMOVEM);
    CHECK_EQ(in.src.mode, Mode::AnPost);
    in = decoded({0xF229, 0xF810, 0x0004});  // fmovem.x d1,4(a1)
    CHECK_EQ(in.op, Op::FMOVEM);
    CHECK_EQ(in.dst.mode, Mode::AnDisp);
    check_line_f({0xF227, 0xF003});  // the list the other way round
    check_line_f({0xF220, 0xD003});  // from -(a0)

    in = decoded({0xF227, 0xBC00});  // fmovem.l fpcr/fpsr/fpiar,-(sp)
    CHECK_EQ(in.op, Op::FMOVE_CTL);
    CHECK_EQ(in.dst.mode, Mode::AnPre);
    in = decoded({0xF200, 0x9000});  // fmove.l d0,fpcr
    CHECK_EQ(in.op, Op::FMOVE_CTL);
    CHECK_EQ(in.src.mode, Mode::Dn);
    in = decoded({0xF209, 0x8400});  // fmove.l a1,fpiar
    CHECK_EQ(in.src.mode, Mode::An);
    in = decoded({0xF23C, 0x9800, 0x0000, 0x0010, 0x0000, 0x0020});  // fmovem.l #..,fpcr/fpsr
    CHECK_EQ(in.words, 6u);
    CHECK_EQ(in.src.value, 0x10u);
    CHECK_EQ(in.src.outer, 0x20u);
    check_line_f({0xF209, 0x9000});  // fpcr from an address register
    check_line_f({0xF200, 0x9800});  // two from one data register
    check_line_f({0xF200, 0x8000});  // none
}

void float_conditions() {
    Insn in = decoded({0xF281, 0x0010});  // fbeq.w
    CHECK_EQ(in.op, Op::FBcc);
    CHECK_EQ(in.cond, 1u);
    CHECK_EQ(in.words, 2u);
    CHECK_EQ(in.dst.value, 16u);
    in = decoded({0xF2CE, 0xFFFF, 0xFFF0});  // fbne.l
    CHECK_EQ(in.op, Op::FBcc);
    CHECK_EQ(in.cond, 14u);
    CHECK_EQ(in.words, 3u);
    CHECK_EQ(in.dst.value, 0xFFFFFFF0u);
    in = decoded({0xF280, 0x0000});  // fnop
    CHECK_EQ(in.op, Op::FBcc);
    in = decoded({0xF24B, 0x000F, 0xFFF0});  // fdbt d3
    CHECK_EQ(in.op, Op::FDBcc);
    CHECK_EQ(in.cond, 15u);
    CHECK_EQ(in.src.reg, 3u);
    CHECK_EQ(in.dst.value, 0xFFFFFFF0u);
    CHECK_EQ(in.dst.ext_at, 4u);
    in = decoded({0xF250, 0x0012});  // fsgt (a0)
    CHECK_EQ(in.op, Op::FScc);
    CHECK_EQ(in.cond, 18u);
    CHECK_EQ(in.dst.mode, Mode::AnInd);
    in = decoded({0xF27C, 0x000F});  // ftrapt
    CHECK_EQ(in.op, Op::FTRAPcc);
    CHECK_EQ(in.words, 2u);
    in = decoded({0xF27B, 0x000F, 0x1234, 0x5678});
    CHECK_EQ(in.words, 4u);
    CHECK_EQ(in.src.value, 0x12345678u);
    check_line_f({0xF2A0, 0x0000});  // no condition 32
    check_line_f({0xF240, 0x0020});
}

void state_frames() {
    Insn in = decoded({0xF327});
    CHECK_EQ(in.op, Op::FSAVE);
    CHECK_EQ(in.dst.mode, Mode::AnPre);
    in = decoded({0xF35F});
    CHECK_EQ(in.op, Op::FRESTORE);
    CHECK_EQ(in.src.mode, Mode::AnPost);
    check_line_f({0xF31F});  // fsave (sp)+
    check_line_f({0xF367});  // frestore -(sp)
    check_line_f({0xF380});
}

void caches_and_lines() {
    Insn in = decoded({0xF620, 0x9000});  // move16 (a0)+,(a1)+
    CHECK_EQ(in.op, Op::MOVE16);
    CHECK_EQ(in.words, 2u);
    CHECK_EQ(in.src.reg, 0u);
    CHECK_EQ(in.dst.reg, 1u);
    CHECK_EQ(in.dst.mode, Mode::AnPost);
    in = decoded({0xF60A, 0x0001, 0x2340});  // move16 $12340,(a2)+
    CHECK_EQ(in.words, 3u);
    CHECK_EQ(in.src.mode, Mode::AbsL);
    CHECK_EQ(in.src.value, 0x12340u);
    CHECK_EQ(in.dst.mode, Mode::AnPost);
    CHECK_EQ(in.dst.reg, 2u);
    in = decoded({0xF611, 0x0001, 0x2340});  // move16 (a1),$12340
    CHECK_EQ(in.src.mode, Mode::AnInd);
    CHECK_EQ(in.dst.mode, Mode::AbsL);
    check_line_f({0xF620, 0x1000});

    CHECK_EQ(decoded({0xF4F8}).op, Op::CPUSH);  // cpusha bc
    CHECK_EQ(decoded({0xF498}).op, Op::CINV);   // cinva ic
    in = decoded({0xF469});                     // cpushl dc,(a1)
    CHECK_EQ(in.op, Op::CPUSH);
    CHECK_EQ(in.src.reg, 1u);
    check_line_f({0xF4C0});
    CHECK_EQ(decoded({0xF518}).op, Op::PFLUSH);  // pflusha
    CHECK_EQ(decoded({0xF50A}).op, Op::PFLUSH);  // pflush (a2)
    in = decoded({0xF56B});                      // ptestr (a3)
    CHECK_EQ(in.op, Op::PTEST);
    CHECK_EQ(in.src.reg, 3u);
    check_line_f({0xF010, 0x4E00});  // pmove, of the 68030
    check_line_f({0xF800});
}

void control_registers() {
    for (u32 code = 0; code < 0x1000; ++code) {
        const bool on020 = code <= 2 || (code >= 0x800 && code <= 0x804);
        const bool on040 = code <= 7 || (code >= 0x800 && code <= 0x807 && code != 0x802);
        const u16 ext = static_cast<u16>(code);
        CHECK_EQ(decoded({0x4E7A, ext}, CpuModel::M68020).op, on020 ? Op::MOVEC : Op::Illegal);
        CHECK_EQ(decoded({0x4E7A, ext}).op, on040 ? Op::MOVEC : Op::Illegal);
    }
}

// Every opcode but the F-line ones as a 68020 has it, and what an opcode
// decodes to stays within its own words.
void the_rest_is_a_68020() {
    u8 pad[22] = {};
    for (u32 opcode = 0; opcode < 0x10000; ++opcode) {
        for (u32 second : {0x0000u, 0x4400u, 0x5800u, 0x7C00u, 0x9C00u, 0xD0FFu, 0xE0FFu}) {
            pad[0] = static_cast<u8>(opcode >> 8);
            pad[1] = static_cast<u8>(opcode);
            pad[2] = static_cast<u8>(second >> 8);
            pad[3] = static_cast<u8>(second);
            Insn in{};
            CHECK(decode(GuestMemory{pad, 22}, 0, in, CpuModel::M68040));
            CHECK_EQ(in.opcode, opcode);
            CHECK(in.words >= 1 && in.words <= 11);
            Insn old{};
            CHECK(decode(GuestMemory{pad, 22}, 0, old, CpuModel::M68020));
            if ((opcode >> 12) != 0xF) {
                CHECK_EQ(in.op, old.op);
                CHECK_EQ(in.words, old.words);
                CHECK_EQ(in.src.value, old.src.value);
                CHECK_EQ(in.dst.value, old.dst.value);
                break;
            }
            CHECK_EQ(old.op, Op::FLine);
            const u32 bytes = in.words * 2u;
            std::vector<u8> exact(pad, pad + bytes);
            if (in.op == Op::FLine && ((opcode >> 9) & 7) == 1) {
                continue;  // known only by the word after it
            }
            Insn again{};
            if (decode(GuestMemory{exact.data(), bytes}, 0, again, CpuModel::M68040)) {
                CHECK_EQ(again.words, in.words);
            } else {
                CHECK_EQ(in.op, Op::FLine);
            }
            if (in.words > 1) {
                Insn cut{};
                CHECK(!decode(GuestMemory{exact.data(), bytes - 2}, 0, cut, CpuModel::M68040));
            }
        }
    }
}

u32 next_random(u32& state) {
    state = state * 1664525u + 1013904223u;
    return state >> 8;
}

// Random F-line instructions have the length objdump gives them, and it knows
// all that the decoder does.
void lengths_agree_with_objdump() {
    if (access(kObjdump, X_OK) != 0) {
        std::fprintf(stderr, "test_m68k_decode040: %s missing, objdump check skipped\n",
                     kObjdump);
        return;
    }
    u32 state = 0x68040u;
    std::vector<Item> items;
    while (items.size() < 30000) {
        u16 filler[11];
        u8 raw[22];
        for (int k = 0; k < 11; ++k) {
            filler[k] = static_cast<u16>(next_random(state));
        }
        filler[0] = static_cast<u16>(0xF000 | (filler[0] & 0x7FF));
        if ((filler[0] & 0x1C0) == 0x040) {
            filler[1] &= 0x1F;
        }
        for (int k = 0; k < 11; ++k) {
            raw[2 * k] = static_cast<u8>(filler[k] >> 8);
            raw[2 * k + 1] = static_cast<u8>(filler[k]);
        }
        Insn in{};
        CHECK(decode(GuestMemory{raw, 22}, 0, in, CpuModel::M68040));
        if (in.op == Op::FLine) {
            continue;
        }
        if (in.op == Op::FOP && in.src.mode == Mode::None && (filler[0] & 0x3F) != 0) {
            continue;  // the field is not used, and objdump wants it clear
        }
        if (in.op == Op::FTRAPcc && in.size != Size::None) {
            continue;  // it forgets the condition's word in the length
        }
        if (in.op == Op::FSTORE) {
            // The k-factor's bits, which it wants clear in the other formats.
            const FloatFormat format = float_command(filler[1]).format;
            filler[1] &= format == FloatFormat::Packed    ? 0xFFFF
                         : format == FloatFormat::PackedK ? 0xFFF0
                                                          : 0xFF80;
        }
        if (in.op == Op::FMOVEM && in.src.mode == Mode::PcIndex) {
            continue;  // it does not know this address, which the manual lists
        }
        if (in.op == Op::FMOVEM && (filler[1] & 0x0800) != 0) {
            filler[1] &= 0xFF70;  // the bits around the register's number
        }
        if (in.op == Op::CINV || in.op == Op::CPUSH || in.op == Op::PFLUSH) {
            if (in.src.mode == Mode::None && (filler[0] & 7) != 0) {
                continue;
            }
            if ((filler[0] & 0xF00) == 0x400 && (filler[0] & 0xC0) == 0) {
                continue;  // no cache at all
            }
        }
        Item item;
        item.words.assign(filler, filler + in.words);
        items.push_back(item);
    }
    constexpr size_t kChunk = 4096;
    size_t start = 0;
    size_t disagreements = 0;
    while (start < items.size()) {
        const size_t count = items.size() - start < kChunk ? items.size() - start : kChunk;
        std::string bad;
        const size_t agreed = run_objdump(items, start, count, "m68k:68040", bad);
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
    float_operations();
    float_moves_of_several_registers();
    float_conditions();
    state_frames();
    caches_and_lines();
    control_registers();
    the_rest_is_a_68020();
    lengths_agree_with_objdump();
    return check::finish("test_m68k_decode040");
}
