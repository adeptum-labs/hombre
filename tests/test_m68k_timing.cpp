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
#include "m68k/timing.hpp"
#include "check.hpp"

using namespace hombre;
using namespace hombre::m68k;

namespace {

constexpr u32 kAt = 0x100;

Insn decoded(std::initializer_list<u16> words, CpuModel model) {
    std::vector<u8> bytes(kAt + 32, 0);
    u32 at = kAt;
    for (u16 word : words) {
        bytes[at++] = static_cast<u8>(word >> 8);
        bytes[at++] = static_cast<u8>(word);
    }
    const GuestMemory memory{bytes.data(), static_cast<u32>(bytes.size())};
    Insn in{};
    CHECK(decode(memory, kAt, in, model));
    return in;
}

// Checks both cycle counts of one instruction. For a branch taken is
// cycles() and other fall_cycles(); for anything else they are equal.
void check_time(std::initializer_list<u16> words, CpuModel model, u32 taken, u32 other) {
    const Insn in = decoded(words, model);
    CHECK_EQ(timing::cycles(in, model), taken);
    CHECK_EQ(timing::fall_cycles(in, model), other);
}

void check_time(std::initializer_list<u16> words, CpuModel model, u32 cycles) {
    check_time(words, model, cycles, cycles);
}

void both(std::initializer_list<u16> words, u32 on_68000, u32 on_68020) {
    check_time(words, CpuModel::M68000, on_68000);
    check_time(words, CpuModel::M68020, on_68020);
}

timing::Accesses accesses_of(std::initializer_list<u16> words, CpuModel model) {
    return timing::accesses(decoded(words, model), model);
}

void check_accesses(std::initializer_list<u16> words, CpuModel model, u32 total) {
    CHECK_EQ(accesses_of(words, model).total(), total);
}

// Tables 8-1 to 8-3: effective addresses and MOVE.
void move_takes_source_and_destination_times() {
    both({0x4E71}, 4, 2);                   // nop
    both({0x70FF}, 4, 2);                   // moveq #-1,d0
    both({0x2200}, 4, 2);                   // move.l d0,d1
    both({0x22D8}, 20, 8);                  // move.l (a0)+,(a1)+
    both({0x3020}, 10, 7);                  // move.w -(a0),d0
    both({0x2250}, 12, 6);                  // movea.l (a0),a1
    both({0x303C, 0x0001}, 8, 4);           // move.w #1,d0
    both({0x203C, 0x1234, 0x5678}, 12, 6);  // move.l #$12345678,d0
    both({0x3080}, 8, 4);                   // move.w d0,(a0)
    both({0x3100}, 8, 5);                   // move.w d0,-(a0)
    both({0x3140, 0x0004}, 12, 5);          // move.w d0,4(a0)
    both({0x3180, 0x1010}, 14, 7);          // move.w d0,(0,a0,d1.w)
    both({0x31C0, 0x1234}, 12, 4);          // move.w d0,($1234).w
    both({0x33C0, 0x1234, 0x5678}, 16, 6);  // move.w d0,($12345678).l
}

// Table 8-4: arithmetic and logic.
void arithmetic_adds_its_effective_address() {
    both({0xD041}, 4, 2);            // add.w d1,d0
    both({0xD081}, 8, 2);            // add.l d1,d0
    both({0xD090}, 14, 6);           // add.l (a0),d0
    both({0xD190}, 20, 8);           // add.l d0,(a0)
    both({0x9041}, 4, 2);            // sub.w d1,d0
    both({0xC041}, 4, 2);            // and.w d1,d0
    both({0x8041}, 4, 2);            // or.w d1,d0
    both({0xB340}, 4, 2);            // eor.w d1,d0
    both({0xB390}, 20, 8);           // eor.l d1,(a0)
    both({0xB041}, 4, 2);            // cmp.w d1,d0
    both({0xB090}, 14, 6);           // cmp.l (a0),d0
    both({0xB1D0}, 14, 6);           // cmpa.l (a0),a0
    both({0xD0C0}, 8, 2);            // adda.w d0,a0
    both({0xD1D0}, 14, 6);           // adda.l (a0),a0
    both({0x91C1}, 8, 2);            // suba.l d1,a0
}

// Table 8-5: immediates and quick operands.
void immediates_have_their_own_times() {
    both({0x0640, 0x0001}, 8, 4);            // addi.w #1,d0
    both({0x0680, 0x0001, 0x0000}, 16, 6);   // addi.l #$10000,d0
    both({0x0240, 0x0001}, 8, 4);            // andi.w #1,d0
    both({0x0280, 0x0000, 0x0001}, 16, 6);   // andi.l #1,d0
    both({0x0C80, 0x0000, 0x0001}, 14, 6);   // cmpi.l #1,d0
    both({0x0050, 0x0001}, 16, 10);          // ori.w #1,(a0)
    both({0x0C50, 0x0001}, 12, 10);          // cmpi.w #1,(a0)
    both({0x0690, 0x0000, 0x0001}, 28, 12);  // addi.l #1,(a0)
    both({0x5240}, 4, 2);                    // addq.w #1,d0
    both({0x5288}, 6, 2);                    // addq.l #1,a0
    both({0x5248}, 8, 2);                    // addq.w #1,a0
    both({0x5250}, 12, 8);                   // addq.w #1,(a0)
    both({0x5390}, 20, 8);                   // subq.l #1,(a0)
    both({0x003C, 0x0001}, 20, 12);          // ori.b #1,ccr
    both({0x027C, 0x2700}, 20, 12);          // andi.w #$2700,sr
}

// Table 8-6: single operand instructions.
void single_operand_instructions() {
    both({0x4240}, 4, 2);   // clr.w d0
    both({0x4290}, 20, 8);  // clr.l (a0)
    both({0x4440}, 4, 2);   // neg.w d0
    both({0x4640}, 4, 2);   // not.w d0
    both({0x4A90}, 12, 6);  // tst.l (a0)
    both({0x56C0}, 6, 4);   // sne d0, true
    both({0x56D0}, 12, 10); // sne (a0)
    both({0x4800}, 6, 4);   // nbcd d0: 68020 has no row
    both({0x4810}, 12, 4);  // nbcd (a0): 68020 has no row
    both({0x4AC0}, 4, 4);   // tas d0: 68020 has no row
    both({0x4AD0}, 18, 4);  // tas (a0): 68020 has no row
    check_time({0x4090}, CpuModel::M68000, 20);  // negx.l (a0): 68020 fallback
    check_time({0x4090}, CpuModel::M68020, 4);
}

// Table 8-7: shifts and rotates.
void shifts_and_rotates() {
    both({0xE748}, 12, 4);  // lsl.w #3,d0
    both({0xE388}, 10, 4);  // lsl.l #1,d0
    both({0xE660}, 14, 4);  // asr.w d3,d0, count assumed 4
    both({0xE7D0}, 12, 10); // rol.w (a0)
    both({0xE340}, 8, 8);   // asl.w #1,d0
    both({0xE350}, 8, 12);  // roxl.w #1,d0
}

// Table 8-8: bit operations.
void bit_operations() {
    both({0x0101}, 6, 4);           // btst d0,d1
    both({0x0510}, 8, 8);           // btst d2,(a0)
    both({0x0342}, 8, 4);           // bchg d1,d2
    both({0x0390}, 12, 10);         // bclr d1,(a0)
    both({0x08C0, 0x0005}, 12, 4);  // bset #5,d0
    both({0x0890, 0x0005}, 16, 10); // bclr #5,(a0)
    both({0x0810, 0x0005}, 12, 8);  // btst #5,(a0)
}

// Table 8-9: conditional instructions and branches.
void conditional_instructions() {
    check_time({0x67FE}, CpuModel::M68000, 10, 8);  // beq.s
    check_time({0x6600, 0xFFFE}, CpuModel::M68000, 10, 12);  // bne.w
    check_time({0x60FE}, CpuModel::M68000, 10, 10);  // bra.s
    check_time({0x61FE}, CpuModel::M68000, 18, 18);  // bsr.s
    check_time({0x51C8, 0xFFFE}, CpuModel::M68000, 10, 14);  // dbf d0,back
    check_time({0x67FE}, CpuModel::M68020, 6, 4);  // beq.s
    check_time({0x6600, 0xFFFE}, CpuModel::M68020, 6, 4);  // bne.w
    check_time({0x60FE}, CpuModel::M68020, 6, 6);  // bra.s
    check_time({0x61FE}, CpuModel::M68020, 7, 7);  // bsr.s
    check_time({0x51C8, 0xFFFE}, CpuModel::M68020, 6, 10);  // dbf d0,back
    check_time({0x60FF, 0x0000, 0x0000}, CpuModel::M68020, 6, 6);  // bra.l
}

// Table 8-10: control addressing modes.
void control_addressing_modes() {
    both({0x4ED0}, 8, 6);                    // jmp (a0)
    both({0x4E90}, 16, 9);                   // jsr (a0)
    both({0x4EE8, 0x0004}, 10, 6);           // jmp 4(a0)
    both({0x4EB9, 0x1234, 0x5678}, 20, 11);  // jsr ($12345678).l
    both({0x43D0}, 4, 4);                    // lea (a0),a1
    both({0x4850}, 12, 7);                   // pea (a0)
}

// Table 8-10: MOVEM.
void movem_multiplies_the_register_count() {
    both({0x48E7, 0xFFFE}, 128, 49);      // movem.l d0-d7/a0-a6,-(sp)
    both({0x4C98, 0x0003}, 20, 18);       // movem.w (a0)+,d0-d1
    both({0x48D0, 0x0003}, 24, 10);       // movem.l d0/d1,(a0)
}

// Table 8-11: multiprecision arithmetic.
void multiprecision_arithmetic() {
    both({0xD380}, 8, 4);   // addx.l d0,d1
    both({0xD348}, 18, 16); // addx.w -(a0),-(a1)
    both({0xB348}, 12, 8);  // cmpm.w (a0)+,(a1)+
    both({0xC300}, 6, 4);   // abcd d0,d1
    both({0x8308}, 18, 16); // sbcd -(a0),-(a1)
}

// Tables 8-12 to 8-14: miscellaneous instructions.
void miscellaneous_instructions() {
    both({0x0188, 0x0004}, 16, 6);  // movep.w d0,4(a0), 68020 fallback
    both({0x01C8, 0x0004}, 24, 6);  // movep.l d0,4(a0), 68020 fallback
    both({0x0108, 0x0004}, 16, 6);  // movep.w 4(a0),d0, 68020 fallback
    both({0x46C0}, 12, 8);          // move.w d0,sr
    both({0x44D0}, 16, 12);         // move.w (a0),ccr
    both({0x40C0}, 6, 4);           // move.w sr,d0
    both({0x40D0}, 12, 8);          // move.w sr,(a0)
    both({0x4380}, 10, 8);          // chk.w d0,d1
    both({0xC141}, 6, 2);           // exg d0,d1
    both({0x4880}, 4, 4);           // ext.w d0
    both({0x48C0}, 4, 4);           // ext.l d0
    both({0x4E56, 0xFFFC}, 16, 5);  // link a6,#-4
    both({0x4E5E}, 12, 6);          // unlk a6
    both({0x4E60}, 4, 4);           // move a0,usp, 68020 fallback
    both({0x4E70}, 132, 4);         // reset, 68020 fallback
    both({0x4E73}, 20, 20);         // rte
    both({0x4E75}, 16, 10);         // rts
    both({0x4E76}, 4, 4);           // trapv, 68020 fallback
    both({0x4E77}, 20, 14);         // rtr
    both({0x4E72, 0x2700}, 4, 6);   // stop, 68020 fallback
    both({0x4840}, 4, 4);           // swap d0
    both({0x4E40}, 34, 20);         // trap #0
    both({0xA123}, 0, 0);           // a-line native
}

// Instructions of the 68020 table.
void the_68020_table() {
    check_time({0x4E74, 0x0004}, CpuModel::M68020, 10);          // rtd #4
    check_time({0x49C0}, CpuModel::M68020, 4);                   // extb.l d0
    check_time({0x42C0}, CpuModel::M68020, 4);                   // move.w ccr,d0
    check_time({0x0690, 0x0000, 0x0001}, CpuModel::M68020, 12);  // addi.l #1,(a0)
    check_time({0xC1D0}, CpuModel::M68020, 31);                  // muls.w (a0),d0
    check_time({0xC1D0}, CpuModel::M68000, 74);
    check_time({0xC0F0, 0x1010}, CpuModel::M68020, 34);          // mulu.w 0(a0,d0.w),d0
    check_time({0x4C00, 0x0800}, CpuModel::M68020, 43);          // mull.l d0, signed
    check_time({0x4C40, 0x0000}, CpuModel::M68020, 78);          // divl.l d0, unsigned
    check_time({0x4C40, 0x0800}, CpuModel::M68020, 90);          // divl.l d0, signed
    check_time({0x0ED0, 0x0000}, CpuModel::M68020, 16);          // cas.l (a0)
    check_time({0x0EFC, 0x0000, 0x0000}, CpuModel::M68020, 24);  // cas2.l
    check_time({0xE8C0, 0x0000}, CpuModel::M68020, 6);           // bftst d0
    check_time({0xE8D0, 0x0000}, CpuModel::M68020, 15);          // bftst (a0)
    check_time({0xEDC0, 0x0000}, CpuModel::M68020, 20);          // bfffo d0
    check_time({0xEFC0, 0x0000}, CpuModel::M68020, 10);          // bfins d0
    check_time({0xEFD0, 0x0000}, CpuModel::M68020, 19);          // bfins (a0)
    check_time({0x8340, 0x0000}, CpuModel::M68020, 6);           // pack d0,d1
    check_time({0x8348, 0x0000}, CpuModel::M68020, 13);          // pack -(a0),-(a1)
    check_time({0x8380, 0x0000}, CpuModel::M68020, 6);           // unpk d0,d1
    check_time({0x4E7A, 0x0000}, CpuModel::M68020, 6);           // movec
    check_time({0x0E10, 0x0000}, CpuModel::M68020, 12);          // moves.b (a0)
    check_time({0x02D0, 0x0000}, CpuModel::M68020, 20);          // cmp2.w (a0)
    check_time({0x02D0, 0x0800}, CpuModel::M68020, 22);          // chk2.w (a0)
    check_time({0x4E90}, CpuModel::M68020, 9);                   // jsr (a0)
    check_time({0x4EB9, 0x1234, 0x5678}, CpuModel::M68020, 11);  // jsr abs.l
}

// Cache-case effective addresses of the 68020.
void the_68020_effective_addresses() {
    check_time({0x2030, 0x1010}, CpuModel::M68020, 9);            // move.l (0,a0,d1.w),d0
    check_time({0x2030, 0x0120, 0x0004}, CpuModel::M68020, 13);   // full, base word
    check_time({0x2030, 0x0132, 0x0000, 0x0004, 0x0008},
           CpuModel::M68020, 17);                             // full, base long + outer word
}

// The fallback for instructions without a table row.
void the_68040_table() {
    const auto time = [](std::initializer_list<u16> words, u32 cycles) {
        check_time(words, CpuModel::M68040, cycles);
    };
    time({0x2001}, 1);                          // move.l d1,d0
    time({0x2010}, 1);                          // move.l (a0),d0
    time({0x2290}, 2);                          // move.l (a0),(a1)
    time({0x2030, 0x1000}, 3);                  // move.l (a0,d1.w),d0
    time({0x203A, 0x0010}, 3);                  // move.l (16,pc),d0
    time({0xD090}, 1);                          // add.l (a0),d0
    time({0xC0C1}, 14);                         // mulu.w d1,d0
    time({0x4C01, 0x0800}, 20);                 // muls.l d1,d0
    time({0x80C1}, 27);                         // divu.w d1,d0
    time({0xE388}, 2);                          // lsl.l #1,d0
    time({0xE3A8}, 3);                          // lsl.l d1,d0
    time({0x4E75}, 5);                          // rts
    time({0x4E73}, 13);                         // rte
    time({0x4ED0}, 3);                          // jmp (a0)
    time({0x4EE8, 0x0010}, 4);                  // jmp (16,a0)
    time({0x48E7, 0xC0C0}, 6);                  // movem.l d0-d1/a0-a1,-(a7)
    time({0x48E7, 0x00C0}, 5);                  // movem.l a0-a1,-(a7)
    time({0xF620, 0x9000}, 8);                  // move16 (a0)+,(a1)+
    check_time({0x66FE}, CpuModel::M68040, 2, 3);          // bne.s
    check_time({0x51C8, 0xFFFE}, CpuModel::M68040, 3, 4);  // dbf d0,back

    time({0xF200, 0x0022}, 3);                  // fadd.x fp0,fp0
    time({0xF200, 0x0066}, 3);                  // fdadd.x fp0,fp0
    time({0xF200, 0x0023}, 5);                  // fmul.x fp0,fp0
    time({0xF200, 0x0020}, 38);                 // fdiv.x fp0,fp0
    time({0xF200, 0x0041}, 103);                // fssqrt.x fp0,fp0
    time({0xF210, 0x4822}, 4);                  // fadd.x (a0),fp0
    time({0xF210, 0x4022}, 11);                 // fadd.l (a0),fp0
    time({0xF210, 0x5400}, 3);                  // fmove.d (a0),fp0
    time({0xF210, 0x7400}, 3);                  // fmove.d fp0,(a0)
    time({0xF227, 0xE03F}, 32);                 // fmovem.x fp0-fp5,-(a7)
    check_time({0xF294, 0xFFFE}, CpuModel::M68040, 7, 6);  // fblt.w

    check_accesses({0x2290}, CpuModel::M68040, 2);
    check_accesses({0xF210, 0x5400}, CpuModel::M68040, 2);  // a double
    check_accesses({0xF210, 0x7800}, CpuModel::M68040, 1);  // a byte
    check_accesses({0xF227, 0xE03F}, CpuModel::M68040, 18);
    check_accesses({0xF620, 0x9000}, CpuModel::M68040, 8);
    check_accesses({0xF200, 0x0022}, CpuModel::M68040, 0);
}

void fallback_times() {
    check_time({0xF000}, CpuModel::M68000, 8);
    check_time({0xF000}, CpuModel::M68020, 4);
    check_time({0x4AFC}, CpuModel::M68000, 8);
    check_time({0x4AFC}, CpuModel::M68020, 4);
    check_time({0x4E72, 0x2700}, CpuModel::M68020, 6);
    check_time({0x4E72, 0x2700}, CpuModel::M68000, 4);
}

// Chip bus accesses: the (r/w) columns of tables 8-1 to 8-14.
void chip_bus_accesses() {
    const timing::Accesses dbf = accesses_of({0x51CF, 0xFFFE}, CpuModel::M68000);
    CHECK_EQ(dbf.fetch, 2u);  // dbf d7,* taken, words 2
    CHECK_EQ(dbf.total(), 2u);
    check_accesses({0x66FE}, CpuModel::M68000, 2);          // bne.s taken
    check_accesses({0x3200}, CpuModel::M68000, 1);          // move.w d0,d1
    check_accesses({0x22D8}, CpuModel::M68000, 5);          // move.l (a0)+,(a1)+
    // move.w #$1234,$dff180
    check_accesses({0x33FC, 0x1234, 0x00DF, 0xF180}, CpuModel::M68000, 5);
    check_accesses({0x4250}, CpuModel::M68000, 3);          // clr.w (a0)
    check_accesses({0xD190}, CpuModel::M68000, 5);          // add.l d0,(a0)
    check_accesses({0xC0D0}, CpuModel::M68000, 2);          // mulu.w (a0),d0
    check_accesses({0x48E7, 0x00FF}, CpuModel::M68000, 18); // movem.l d0-d7,-(sp)
    check_accesses({0x4CDF, 0x00FF}, CpuModel::M68000, 19); // movem.l (sp)+,d0-d7
    check_accesses({0x6100, 0x0004}, CpuModel::M68000, 4);  // bsr.w
    check_accesses({0x4E90}, CpuModel::M68000, 4);          // jsr (a0)
    check_accesses({0x4E75}, CpuModel::M68000, 4);          // rts
    check_accesses({0x4E73}, CpuModel::M68000, 5);          // rte
    check_accesses({0x4850}, CpuModel::M68000, 3);          // pea (a0)
    check_accesses({0x4E56, 0xFFF8}, CpuModel::M68000, 4);  // link a6,#-8
    check_accesses({0x4E5E}, CpuModel::M68000, 3);          // unlk a6
    check_accesses({0x43E8, 0x0004}, CpuModel::M68000, 2);  // lea 4(a0),a1
    check_accesses({0x08D0, 0x0003}, CpuModel::M68000, 4);  // bset #3,(a0)
    check_accesses({0xB348}, CpuModel::M68000, 3);          // cmpm.w (a0)+,(a1)+
    check_accesses({0xE748}, CpuModel::M68000, 1);          // lsl.w #3,d0

    const timing::Accesses move_l = accesses_of({0x2010}, CpuModel::M68020);
    CHECK_EQ(move_l.fetch, 0);  // move.l (a0),d0
    CHECK_EQ(move_l.src, 1);
    const timing::Accesses movem = accesses_of({0x48E7, 0x00FF}, CpuModel::M68020);
    CHECK_EQ(movem.dst, 8);  // movem.l d0-d7,-(sp)
    check_accesses({0xA000}, CpuModel::M68000, 0);  // a-line native
    check_accesses({0xA000}, CpuModel::M68020, 0);
}

}

int main() {
    move_takes_source_and_destination_times();
    arithmetic_adds_its_effective_address();
    immediates_have_their_own_times();
    single_operand_instructions();
    shifts_and_rotates();
    bit_operations();
    conditional_instructions();
    control_addressing_modes();
    movem_multiplies_the_register_count();
    multiprecision_arithmetic();
    miscellaneous_instructions();
    the_68020_table();
    the_68020_effective_addresses();
    the_68040_table();
    fallback_times();
    chip_bus_accesses();
    return check::finish("test_m68k_timing");
}
