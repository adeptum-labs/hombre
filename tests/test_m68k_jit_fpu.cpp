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

// The floating-point instructions of a 68040 as programs run them: operands
// in every format and place, moves of the registers, conditions, exceptions
// and the unit's state frames.

#include "check.hpp"
#include "jit020_rig.hpp"
#include "m68k/frame.hpp"

#include <initializer_list>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;

namespace {

constexpr CpuModel k040 = CpuModel::M68040;

// Bits of FPCR and FPSR.
constexpr u32 kBsun = 0x8000;
constexpr u32 kSnan = 0x4000;
constexpr u32 kOperr = 0x2000;
constexpr u32 kDz = 0x0400;
constexpr u32 kNanBit = 0x01000000;

void check_float(const FpuRegister& r, u32 a, u32 b, u32 c) {
    CHECK_EQ(r.word[0], a);
    CHECK_EQ(r.word[1], b);
    CHECK_EQ(r.word[2], c);
}

void operands_of_every_format() {
    Rig020 r(k040);
    // Each is 3.
    r.put8(kData, 3);
    r.put16(kData + 2, 3);
    r.put32(kData + 4, 3);
    r.put32(kData + 8, 0x40400000);
    r.put32(kData + 12, 0x40080000);
    r.put32(kData + 16, 0);
    r.put32(kData + 20, 0x40000000);
    r.put32(kData + 24, 0xC0000000);
    r.put32(kData + 28, 0);
    r.put32(kData + 32, 0x00000003);
    r.put32(kData + 36, 0);
    r.put32(kData + 40, 0);
    // fmove.b (a0),fp0; fmove.w 2(a0),fp1; fmove.l (a1)+,fp2; fmove.s (a1)+,fp3; fmove.d
    // (a1)+,fp4; fmove.x (a1)+,fp5; fmove.p (a1)+,fp6; fadd.d 12(a0,d0.w*4),fp6
    r.program(kCode, {0xF210, 0x5800, 0xF228, 0x5080, 0x0002, 0xF219, 0x4100, 0xF219, 0x4580,
                      0xF219, 0x5600, 0xF219, 0x4A80, 0xF219, 0x4F00, 0xF230, 0x5722, 0x040C});
    r.cpu().a[0] = kData;
    r.cpu().a[1] = kData + 4;
    CHECK_EQ(r.go(), ExitReason::Halt);
    for (u32 i = 0; i < 6; ++i) {
        check_float(r.cpu().fpu.r[i], 0x40000000, 0xC0000000, 0);
    }
    check_float(r.cpu().fpu.r[6], 0x40010000, 0xC0000000, 0);
    check_float(r.cpu().fpu.r[7], 0x7FFF0000, 0xFFFFFFFF, 0xFFFFFFFF);
    CHECK_EQ(r.cpu().a[1], kData + 44);

    // Data registers and immediates.
    // fmove.b d1,fp0; fmove.w d1,fp1; fmove.l d1,fp2; fmove.s d2,fp3; fmove.w #-2,fp4; fmove.d
    // #0r1.5,fp5; .short 0xF23C,0x4B00; .long 0xBFFB0000,0xCCCCCCCC,0xCCCCCCCD; .short
    // 0xF23C,0x4F80; .long 0x00010001,0x25000000,0
    r.program(0x2000, {0xF201, 0x5800, 0xF201, 0x5080, 0xF201, 0x4100, 0xF202, 0x4580, 0xF23C,
                       0x5200, 0xFFFE, 0xF23C, 0x5680, 0x3FF8, 0x0000, 0x0000, 0x0000, 0xF23C,
                       0x4B00, 0xBFFB, 0x0000, 0xCCCC, 0xCCCC, 0xCCCC, 0xCCCD, 0xF23C, 0x4F80,
                       0x0001, 0x0001, 0x2500, 0x0000, 0x0000, 0x0000});
    r.cpu().d[1] = 0x0001FFFE;
    r.cpu().d[2] = 0xBF800000;
    CHECK_EQ(r.go(0x2000), ExitReason::Halt);
    check_float(r.cpu().fpu.r[0], 0xC0000000, 0x80000000, 0);
    check_float(r.cpu().fpu.r[1], 0xC0000000, 0x80000000, 0);
    check_float(r.cpu().fpu.r[2], 0x400F0000, 0xFFFF0000, 0);
    check_float(r.cpu().fpu.r[3], 0xBFFF0000, 0x80000000, 0);
    check_float(r.cpu().fpu.r[4], 0xC0000000, 0x80000000, 0);
    check_float(r.cpu().fpu.r[5], 0x3FFF0000, 0xC0000000, 0);
    CHECK_EQ(r.cpu().fpu.r[6].word[0], 0xBFFB0000u);
    CHECK_EQ(r.cpu().fpu.r[6].word[1], 0xCCCCCCCCu);
    check_float(r.cpu().fpu.r[7], 0x40020000, 0xC8000000, 0);

    // A byte moves the stack pointer by two.
    // fmove.b fp4,-(sp); fmove.b (sp)+,fp0
    r.program(0x2200, {0xF227, 0x7A00, 0xF21F, 0x5800});
    CHECK_EQ(r.go(0x2200), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.get8(kStack - 2), 0xFEu);
    check_float(r.cpu().fpu.r[0], 0xC0000000, 0x80000000, 0);
}

void stores_of_every_format() {
    Rig020 r(k040);
    // fmove.l #1000,fp0; fmove.w #-8,fp1; fmove.b fp1,d0; fmove.w fp0,d1; fmove.l fp1,d2;
    // fmove.s fp1,d3; fmove.b fp1,(a0)+; fmove.w fp0,1(a0); fmove.l fp0,-(a1); fmove.s
    // fp0,-(a1); fmove.d fp0,-(a1); fmove.x fp0,-(a1); fmove.p fp0,-(a1){#4}; fmove.p
    // fp0,-(a1){d4}
    r.program(kCode, {0xF23C, 0x4000, 0x0000, 0x03E8, 0xF23C, 0x5080, 0xFFF8, 0xF200, 0x7880,
                      0xF201, 0x7000, 0xF202, 0x6080, 0xF203, 0x6480, 0xF218, 0x7880, 0xF228,
                      0x7000, 0x0001, 0xF221, 0x6000, 0xF221, 0x6400, 0xF221, 0x7400, 0xF221,
                      0x6800, 0xF221, 0x6C04, 0xF221, 0x7C40});
    r.cpu().d[0] = r.cpu().d[1] = 0x11111111;
    r.cpu().d[4] = 2;
    r.cpu().a[0] = kData;
    r.cpu().a[1] = kData + 0x100;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x111111F8u);
    CHECK_EQ(r.cpu().d[1], 0x111103E8u);
    CHECK_EQ(r.cpu().d[2], 0xFFFFFFF8u);
    CHECK_EQ(r.cpu().d[3], 0xC1000000u);
    CHECK_EQ(r.get8(kData), 0xF8u);
    CHECK_EQ(r.get16(kData + 2), 0x3E8u);
    CHECK_EQ(r.cpu().a[0], kData + 1);
    CHECK_EQ(r.get32(kData + 0xFC), 1000u);
    CHECK_EQ(r.get32(kData + 0xF8), 0x447A0000u);
    CHECK_EQ(r.get32(kData + 0xF0), 0x408F4000u);
    CHECK_EQ(r.get32(kData + 0xF4), 0u);
    CHECK_EQ(r.get32(kData + 0xE4), 0x40080000u);
    CHECK_EQ(r.get32(kData + 0xE8), 0xFA000000u);
    CHECK_EQ(r.get32(kData + 0xEC), 0u);
    for (u32 at : {0xD8u, 0xCCu}) {
        CHECK_EQ(r.get32(kData + at), 0x00030001u);
        CHECK_EQ(r.get32(kData + at + 4), 0u);
        CHECK_EQ(r.get32(kData + at + 8), 0u);
    }
    CHECK_EQ(r.cpu().a[1], kData + 0xCC);
}

void a_program_works_something_out() {
    // The square root of 2 by Newton's way, against the unit's own.
    Rig020 r(k040);
    // fmove.w #2,fp0; fmove.s #0r1,fp1; moveq #7,d0; 1: fmove.x fp0,fp2; fdiv.x fp1,fp2;
    // fadd.x fp2,fp1; fmul.s #0r0.5,fp1; dbra d0,1b; fsqrt.x fp0,fp3; fsub.x fp3,fp1; fabs.x
    // fp1; fcmp.s #0r1e-18,fp1; fslt d1; fsin.x fp0,fp4; fsincos.x fp0,fp6:fp5; fcmp.x
    // fp4,fp5; fseq d2; fsmove.d #0r1.1,fp7; fmovecr #0,fp0
    r.program(kCode, {0xF23C, 0x5000, 0x0002, 0xF23C, 0x4480, 0x3F80, 0x0000, 0x7007, 0xF200,
                      0x0100, 0xF200, 0x0520, 0xF200, 0x08A2, 0xF23C, 0x44A3, 0x3F00, 0x0000,
                      0x51C8, 0xFFEA, 0xF200, 0x0184, 0xF200, 0x0CA8, 0xF200, 0x0498, 0xF23C,
                      0x44B8, 0x2193, 0x92EF, 0xF241, 0x0014, 0xF200, 0x020E, 0xF200, 0x02B6,
                      0xF200, 0x12B8, 0xF242, 0x0001, 0xF23C, 0x57C0, 0x3FF1, 0x9999, 0x9999,
                      0x999A, 0xF200, 0x5C00});
    CHECK_EQ(r.go(), ExitReason::Halt);
    check_float(r.cpu().fpu.r[3], 0x3FFF0000, 0xB504F333, 0xF9DE6484);
    CHECK_EQ(r.cpu().d[1] & 0xFF, 0xFFu);
    CHECK_EQ(r.cpu().d[2] & 0xFF, 0xFFu);
    check_float(r.cpu().fpu.r[7], 0x3FFF0000, 0x8CCCCD00, 0);
    check_float(r.cpu().fpu.r[0], 0x40000000, 0xC90FDAA2, 0x2168C235);
}

void moves_of_the_registers() {
    Rig020 r(k040);
    const auto set = [&] {
        for (u32 i = 0; i < 8; ++i) {
            r.cpu().fpu.r[i] = FpuRegister{{(0x3FFF + i) << 16, 0x80000000 | i, i}};
        }
        r.cpu().fpu.used = 1;
    };
    set();
    // FP0 has the lowest address whichever way the registers go.
    // fmovem.x fp1/fp3/fp7,-(a0); fmovem.x fp1/fp3/fp7,(a1); fmovem.x (a0),fp4-fp6; fmovem.x
    // (a2)+,fp0-fp1; fmovem.x d0,-(a3); fmovem.x (a3)+,d1
    r.program(kCode, {0xF220, 0xE08A, 0xF211, 0xF051, 0xF210, 0xD00E, 0xF21A, 0xD0C0, 0xF223,
                      0xE800, 0xF21B, 0xD810});
    r.cpu().a[0] = kData + 0x100;
    r.cpu().a[1] = kData + 0x200;
    r.cpu().a[2] = kData + 0x200;
    r.cpu().a[3] = kData + 0x300;
    r.cpu().d[0] = 0xFFFFFF14;  // FP2 and FP4
    r.cpu().d[1] = 0x00000003;  // FP6 and FP7
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[0], kData + 0x100 - 36);
    CHECK_EQ(r.cpu().a[2], kData + 0x200 + 24);
    CHECK_EQ(r.cpu().a[3], kData + 0x300);
    for (u32 at : {kData + 0x100 - 36, kData + 0x200}) {
        CHECK_EQ(r.get32(at), 0x40000000u);
        CHECK_EQ(r.get32(at + 4), 0x80000001u);
        CHECK_EQ(r.get32(at + 12), 0x40020000u);
        CHECK_EQ(r.get32(at + 24), 0x40060000u);
        CHECK_EQ(r.get32(at + 32), 7u);
    }
    check_float(r.cpu().fpu.r[4], 0x40000000, 0x80000001, 1);
    check_float(r.cpu().fpu.r[5], 0x40020000, 0x80000003, 3);
    check_float(r.cpu().fpu.r[0], 0x40000000, 0x80000001, 1);
    check_float(r.cpu().fpu.r[1], 0x40020000, 0x80000003, 3);
    check_float(r.cpu().fpu.r[6], 0x40010000, 0x80000002, 2);
    // FP4 was loaded before the store.
    check_float(r.cpu().fpu.r[7], 0x40000000, 0x80000001, 1);
    CHECK_EQ(r.cpu().fpu.fpiar, 0u);

    // A signalling NaN goes through as it is, and so does an unnormal number.
    r.put32(kData, 0x7FFF1234);
    r.put32(kData + 4, 1);
    r.put32(kData + 8, 2);
    r.put32(kData + 12, 0x20000000);
    r.put32(kData + 16, 3);
    r.put32(kData + 20, 4);
    // fmovem.x 0x4000,fp2-fp3; fmovem.x fp2-fp3,-(a0)
    r.program(0x2000, {0xF238, 0xD030, 0x4000, 0xF220, 0xE00C});
    r.cpu().a[0] = kData + 0x100;
    CHECK_EQ(r.go(0x2000), ExitReason::Halt);
    CHECK_EQ(r.get32(kData + 0xE8), 0x7FFF0000u);
    CHECK_EQ(r.get32(kData + 0xEC), 1u);
    CHECK_EQ(r.get32(kData + 0xF4), 0x20000000u);
    CHECK_EQ(r.get32(kData + 0xFC), 4u);
    CHECK_EQ(r.cpu().fpu.fpsr, 0u);
}

void control_registers() {
    Rig020 r(k040);
    // fmove.l d0,fpcr; fmove.l d0,fpsr; fmove.l a0,fpiar; fmovem.l fpcr/fpsr/fpiar,-(a1);
    // fmove.l fpiar,a2; fmove.l fpsr,d1; fmovem.l (a1)+,fpcr/fpiar; fmove.l fpiar,d2; .short
    // 0xF23C,0x9800; .long 0x10,0x20
    r.program(kCode, {0xF200, 0x9000, 0xF200, 0x8800, 0xF208, 0x8400, 0xF221, 0xBC00, 0xF20A,
                      0xA400, 0xF201, 0xA800, 0xF219, 0x9400, 0xF202, 0xA400, 0xF23C, 0x9800,
                      0x0000, 0x0010, 0x0000, 0x0020});
    r.cpu().d[0] = 0xFFFF00F0;
    r.cpu().a[0] = 0x12345678;
    r.cpu().a[1] = kData + 0x20;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.get32(kData + 0x14), 0x000000F0u);
    CHECK_EQ(r.get32(kData + 0x18), 0x0FFF00F0u);
    CHECK_EQ(r.get32(kData + 0x1C), 0x12345678u);
    CHECK_EQ(r.cpu().a[2], 0x12345678u);
    CHECK_EQ(r.cpu().d[1], 0x0FFF00F0u);
    CHECK_EQ(r.cpu().d[2], 0x0FFF00F0u);
    CHECK_EQ(r.cpu().a[1], kData + 0x1C);
    CHECK_EQ(r.cpu().fpu.fpcr, 0x10u);
    CHECK_EQ(r.cpu().fpu.fpsr, 0x20u);
    // Exceptions a program sets there are not taken.
    // fmove.l #0xFF00,fpcr; fmove.l #0xFF00,fpsr; fnop; fmove.l fpsr,d1
    r.program(0x2000, {0xF23C, 0x9000, 0x0000, 0xFF00, 0xF23C, 0x8800, 0x0000, 0xFF00, 0xF280,
                       0x0000, 0xF201, 0xA800});
    CHECK_EQ(r.go(0x2000), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0xFF00u);
}

void conditions() {
    Rig020 r(k040);
    // fmove.w #1,fp0; moveq #0,d0; fcmp.w #2,fp0; fblt 1f; moveq #99,d0; 1: fbgel 2f; addq.l
    // #1,d0; 2: fsgt (a0)+; fsle -(a1); moveq #3,d1; 3: addq.l #1,d2; fdbgt d1,3b; moveq
    // #3,d3; 4: addq.l #1,d4; fdble d3,4b; ftrapgt; ftrapgtw #1; ftrapgtl #2; fnop
    r.program(kCode, {0xF23C, 0x5000, 0x0001, 0x7000, 0xF23C, 0x5038, 0x0002, 0xF294, 0x0004,
                      0x7063, 0xF2D3, 0x0000, 0x0006, 0x5280, 0xF258, 0x0012, 0xF261, 0x0015,
                      0x7203, 0x5282, 0xF249, 0x0012, 0xFFFA, 0x7603, 0x5284, 0xF24B, 0x0015,
                      0xFFFA, 0xF27C, 0x0012, 0xF27A, 0x0012, 0x0001, 0xF27B, 0x0012, 0x0000,
                      0x0002, 0xF280, 0x0000});
    r.cpu().a[0] = kData;
    r.cpu().a[1] = kData + 4;
    r.put8(kData, 0x55);
    r.cpu().d[2] = r.cpu().d[4] = 0;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);
    CHECK_EQ(r.get8(kData), 0u);
    CHECK_EQ(r.get8(kData + 3), 0xFFu);
    CHECK_EQ(r.cpu().d[1] & 0xFFFF, 0xFFFFu);
    CHECK_EQ(r.cpu().d[2], 4u);
    CHECK_EQ(r.cpu().d[3], 3u);
    CHECK_EQ(r.cpu().d[4], 1u);

    // ftrapltw #1
    r.program(0x2000, {0xF27A, 0x0014, 0x0001});
    CHECK_EQ(r.go(0x2000), ExitReason::Trap);
    CHECK_EQ(r.cpu().trap_number, 7u);
    CHECK_EQ(r.cpu().pc, 0x2006u);
    CHECK_EQ(r.cpu().insn_pc, 0x2000u);
}

void an_unordered_condition_can_trap() {
    Rig020 r(k040);
    // fcmp.x fp1,fp0; fsgt d0; fsogt d1; fbun 1f; moveq #0,d2; 1: nop
    r.program(kCode, {0xF200, 0x0438, 0xF240, 0x0012, 0xF241, 0x0002, 0xF288, 0x0004, 0x7400,
                      0x4E71});
    r.cpu().d[2] = 5;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[2], 5u);
    CHECK_EQ(r.cpu().fpu.fpsr, kNanBit | kBsun | 0x80);
    r.cpu().fpu.fpcr = kBsun;
    CHECK_EQ(r.go(), ExitReason::Trap);
    CHECK_EQ(r.cpu().trap_number, 48u);
    CHECK_EQ(r.cpu().pc, kCode + 4);
    CHECK_EQ(r.cpu().insn_pc, kCode + 4);
    CHECK_EQ(r.cpu().fpu.fpiar, kCode + 4);
}

void an_exception_waits_for_the_next_instruction() {
    Rig020 r(k040);
    // fmove.w #1,fp0; fmove.l #0x2400,fpcr; fdiv.w #0,fp0; addq.l #1,d0; fmove.x fp0,-(a0)
    r.program(kCode, {0xF23C, 0x5000, 0x0001, 0xF23C, 0x9000, 0x0000, 0x2400, 0xF23C, 0x5020,
                      0x0000, 0x5280, 0xF220, 0x6800});
    r.cpu().d[0] = 0;
    r.cpu().a[0] = kData + 0x100;
    CHECK_EQ(r.go(), ExitReason::Trap);
    CHECK_EQ(r.cpu().trap_number, 50u);
    CHECK_EQ(r.cpu().d[0], 1u);
    // At the instruction after, which has done nothing.
    CHECK_EQ(r.cpu().pc, kCode + 22);
    CHECK_EQ(r.cpu().insn_pc, r.cpu().pc);
    CHECK_EQ(r.cpu().a[0], kData + 0x100);
    CHECK_EQ(r.cpu().fpu.fpiar, kCode + 14);
    CHECK_EQ(r.cpu().fpu.fpsr & 0xFFFF, kDz | 0x10);
    check_float(r.cpu().fpu.r[0], 0x3FFF0000, 0x80000000, 0);

    // The handler's FSAVE takes it out of the unit; what it stores goes back
    // with FRESTORE.
    // fsave -(sp); fmove.l fpiar,d1; frestore (sp)+; fnop
    r.program(0x2000, {0xF327, 0xF201, 0xA400, 0xF35F, 0xF280, 0x0000});
    r.cpu().sr = 0x2700;
    r.cpu().a[7] = kStack;
    CHECK_EQ(r.go(0x2000), ExitReason::Trap);
    CHECK_EQ(r.cpu().trap_number, 50u);
    CHECK_EQ(r.cpu().d[1], kCode + 14);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.get32(kStack - 52), 0x41300000u);
    CHECK_EQ(r.get32(kStack - 52 + 0x10), 0x50200000u);
    CHECK_EQ(r.get32(kStack - 52 + 0x18), 0x04000000u);
    CHECK_EQ(r.get32(kStack - 52 + 0x1C), 0x3FFF0000u);

    // Thrown away, the program goes on.
    // fsave -(sp); lea 52(sp),sp; fnop
    r.program(0x2100, {0xF327, 0x4FEF, 0x0034, 0xF280, 0x0000});
    CHECK_EQ(r.go(0x2100), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[7], kStack);
}

void a_store_has_its_exception_at_once() {
    Rig020 r(k040);
    // fmove.l #0x2000,fpcr; fmove.l #100000,fp0; fmove.w fp0,2(a0); moveq #1,d0
    r.program(kCode, {0xF23C, 0x9000, 0x0000, 0x2000, 0xF23C, 0x4000, 0x0001, 0x86A0, 0xF228,
                      0x7000, 0x0002, 0x7001});
    r.cpu().a[0] = kData;
    r.cpu().d[0] = 0;
    CHECK_EQ(r.go(), ExitReason::Trap);
    CHECK_EQ(r.cpu().trap_number, 52u);
    CHECK_EQ(r.cpu().insn_pc, kCode + 16);
    CHECK_EQ(r.cpu().pc, kCode + 22);
    CHECK_EQ(r.cpu().fault_addr, kData + 2);
    CHECK_EQ(r.get16(kData + 2), 0x7FFFu);
    CHECK_EQ(r.cpu().d[0], 0u);
    // fsave -(sp)
    r.program(0x2000, {0xF327});
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(0x2000), ExitReason::Halt);
    CHECK_EQ(r.get32(kStack - 52 + 0x18), 0x04100000u);  // E1 and T
    CHECK_EQ(r.get32(kStack - 52 + 0x28), 0x400F0000u);
    CHECK_EQ(r.cpu().fpu.pending, 0u);
}

void frames_of_the_unit() {
    Rig020 r(k040);
    // fsave (a0); fnop; fbeq 1f; 1: fsave 4(a0); fmove.w #1,fp0; fsave -(a1); frestore (a1)+;
    // fmove.x fp0,fp1; frestore (a0); fsave 8(a0)
    r.program(kCode, {0xF310, 0xF280, 0x0000, 0xF281, 0x0002, 0xF328, 0x0004, 0xF23C, 0x5000,
                      0x0001, 0xF321, 0xF359, 0xF200, 0x0080, 0xF350, 0xF328, 0x0008});
    r.cpu().sr = 0x2700;
    r.cpu().a[0] = kData;
    r.cpu().a[1] = kData + 0x100;
    for (u32 i = 0; i < 12; i += 4) {
        r.put32(kData + i, 0xFFFFFFFF);
    }
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.get32(kData), 0u);
    CHECK_EQ(r.get32(kData + 4), 0u);  // a condition is no use of the unit
    CHECK_EQ(r.get32(kData + 0xFC), 0x41000000u);
    CHECK_EQ(r.cpu().a[1], kData + 0x100);
    CHECK_EQ(r.get32(kData + 8), 0u);
    CHECK_EQ(r.cpu().fpu.used, 0u);

    // A frame of another processor's unit is a format error, and a busy frame
    // of this one is taken whole.
    // frestore (a0)+
    r.program(0x2000, {0xF358});
    r.put32(kData, 0x1F180000);
    CHECK_EQ(r.go(0x2000), ExitReason::Illegal);
    CHECK_EQ(r.cpu().trap_number, 14u);
    CHECK_EQ(r.cpu().a[0], kData);
    for (u32 i = 0; i < 100; i += 4) {
        r.put32(kData + i, 0);
    }
    r.put32(kData, 0x41600000);
    CHECK_EQ(r.go(0x2000), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[0], kData + 100);

    r.cpu().sr = 0;
    CHECK_EQ(r.go(0x2000), ExitReason::Privilege);
    r.cpu().sr = 0;
    CHECK_EQ(r.go(), ExitReason::Privilege);
}

void a_signalling_nan_through_a_store() {
    Rig020 r(k040);
    r.put32(kData, 0x7FFF0000);
    r.put32(kData + 4, 0x80000000);
    r.put32(kData + 8, 1);
    // fmovem.x (a0),fp0; fmove.x fp0,16(a0); fmove.l fpsr,d0; fmove.s fp0,d1
    r.program(kCode, {0xF210, 0xD080, 0xF228, 0x6800, 0x0010, 0xF200, 0xA800, 0xF201, 0x6400});
    r.cpu().a[0] = kData;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.get32(kData + 20), 0xC0000000u);
    CHECK_EQ(r.get32(kData + 24), 1u);
    CHECK_EQ(r.cpu().d[0], kSnan | 0x80);
    CHECK_EQ(r.cpu().d[1], 0x7FC00000u);
}

// With a list in a data register the first registers may be left out: the
// one whose access faults still tells the address of its instruction.
void a_register_list_in_a_register_faults_at_its_instruction() {
    // fmovem.x d0,(a0); fmovem.x (a0),d0; fmovem.x d0,-(a0)
    constexpr u16 kMoves[][2] = {{0xF210, 0xF800}, {0xF210, 0xD800}, {0xF220, 0xE800}};
    for (const auto& words : kMoves) {
        Rig020 r(k040);
        // move.l (a1),d1
        r.program(kCode, {0x2211, words[0], words[1]});
        r.cpu().a[0] = words[0] == 0xF220 ? kTestGuestBytes + 16 : kTestGuestBytes - 4;
        r.cpu().a[1] = kData;
        r.cpu().d[0] = 0x08;
        CHECK_EQ(r.go(), ExitReason::BusError);
        CHECK_EQ(r.cpu().pc, kCode + 2);
    }
}

// Delivers each exception through the vector table and notes its vector.
struct VectorLog {
    Rig020* r = nullptr;
    std::vector<u32> vectors;

    static bool deliver(void* ctx) {
        VectorLog& log = *static_cast<VectorLog*>(ctx);
        CpuState& cpu = log.r->cpu();
        log.vectors.push_back(cpu.trap_number);
        const ExceptionFrame frame =
            exception_frame(k040, cpu.sr, cpu.pc, cpu.trap_number, cpu.insn_pc, cpu.fault_addr);
        cpu.a[7] -= frame.bytes;
        for (u32 i = 0; i < frame.bytes; ++i) {
            log.r->put8(cpu.a[7] + i, frame.data[i]);
        }
        cpu.sr = static_cast<u16>((cpu.sr | 0x2000) & ~0xC000u);
        cpu.pc = log.r->get32(cpu.trap_number * 4);
        return true;
    }
};

// Tracing every instruction, the exception of the floating-point unit alone
// is taken: one before its instruction, which has not run then, and one
// after a store, whose handler looks at the trace bits itself.
void a_floating_point_exception_is_not_traced() {
    struct Case {
        std::initializer_list<u16> words;
        std::vector<u32> vectors;
    };
    const Case cases[] = {
        // fmove.l #$400,fpcr; fmove.w #7,fp0; fdiv.w #0,fp0; fnop
        {{0xF23C, 0x9000, 0x0000, 0x0400, 0xF23C, 0x5000, 0x0007, 0xF23C, 0x5020, 0x0000,
          0xF280, 0x0000},
         {9, 9, 9, 50}},
        // fmove.l #$8000,fpcr; ftst.x fp0; fbgt to the next
        {{0xF23C, 0x9000, 0x0000, 0x8000, 0xF200, 0x003A, 0xF292, 0x0002}, {9, 9, 48}},
        // fmove.l #$2000,fpcr; fmove.l #100000,fp0; fmove.w fp0,(a0)
        {{0xF23C, 0x9000, 0x0000, 0x2000, 0xF23C, 0x4000, 0x0001, 0x86A0, 0xF210, 0x7000},
         {9, 9, 52}},
    };
    for (const Case& c : cases) {
        Rig020 r(k040);
        VectorLog log;
        log.r = &r;
        r.code(0x20000, {0x4E73});  // rte
        r.program(0x20100, {});     // to the end
        r.put32(9 * 4, 0x20000);
        for (u32 vector = 48; vector <= 54; ++vector) {
            r.put32(vector * 4, 0x20100);
        }
        g_jit020.set_exception_hook(VectorLog::deliver, &log);
        r.program(kCode, c.words);
        r.cpu().a[0] = kData;
        r.cpu().sr = 0xA700;
        CHECK_EQ(r.go(), ExitReason::Halt);
        g_jit020.set_exception_hook(nullptr, nullptr);
        CHECK_EQ(log.vectors.size(), c.vectors.size());
        CHECK(log.vectors == c.vectors);
        // The frame keeps the trace bit for the return.
        CHECK_EQ(r.get16(r.cpu().a[7]) & 0x8000u, 0x8000u);
    }
}

void what_the_unit_does_not_have() {
    // An operation with no number, a 68851's instruction and FMOVEM to the
    // wrong way of an address register.
    for (u16 command : {0x0005, 0x0070, 0x2000}) {
        Rig020 r(k040);
        r.program(kCode, {0xF200, command});
        CHECK_EQ(r.go(), ExitReason::Illegal);
        CHECK_EQ(r.cpu().trap_number, 11u);
        CHECK_EQ(r.cpu().pc, kCode);
    }
}

}

int main() {
    operands_of_every_format();
    stores_of_every_format();
    a_program_works_something_out();
    moves_of_the_registers();
    control_registers();
    conditions();
    an_unordered_condition_can_trap();
    an_exception_waits_for_the_next_instruction();
    a_store_has_its_exception_at_once();
    frames_of_the_unit();
    a_signalling_nan_through_a_store();
    a_register_list_in_a_register_faults_at_its_instruction();
    a_floating_point_exception_is_not_traced();
    what_the_unit_does_not_have();
    return check::finish("test_m68k_jit_fpu");
}
