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

// What a 68040 has beyond a 68020 but for its floating-point unit: its
// control registers, exception frames, and the instructions for its caches
// and address translation.

#include "check.hpp"
#include "jit020_rig.hpp"
#include "m68k/frame.hpp"

using namespace hombre;
using namespace hombre::m68k;

namespace {

constexpr CpuModel k040 = CpuModel::M68040;

void movec_keeps_the_bits_each_register_has() {
    struct Case {
        u16 code;
        u32 kept;
    };
    const Case cases[] = {{0x000, 7},          {0x001, 7},          {0x002, 0x80008000},
                          {0x003, 0xC000},     {0x004, 0xFFFFE364}, {0x005, 0xFFFFE364},
                          {0x006, 0xFFFFE364}, {0x007, 0xFFFFE364}, {0x800, 0xFFFFFFFF},
                          {0x801, 0xFFFFFFFF}, {0x803, 0xFFFFFFFF}, {0x804, 0xFFFFFFFF},
                          {0x805, 0xFFFFFFF7}, {0x806, 0xFFFFFE00}, {0x807, 0xFFFFFE00}};
    Rig020 r(k040);
    for (const Case& c : cases) {
        // movec d1,<code> ; movec <code>,a2
        r.program(kCode, {0x4E7B, static_cast<u16>(0x1000 | c.code), 0x4E7A,
                          static_cast<u16>(0xA000 | c.code)});
        r.cpu().sr = 0x2700;
        r.cpu().d[1] = 0xFFFFFFFF;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().a[2], c.kept);
        r.cpu().sr = 0x2700;
        r.cpu().d[1] = 0;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().a[2], 0u);
        r.cpu().sr = 0;
        CHECK_EQ(r.go(), ExitReason::Privilege);
        g_jit020.cache_cleared();
    }
    // A 68020's cache address register is not one of them.
    r.program(kCode, {0x4E7A, 0x0802});
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(), ExitReason::Illegal);
    CHECK_EQ(r.cpu().trap_number, 4u);
}

void the_68020_keeps_its_cacr() {
    Rig020 r(CpuModel::M68020);
    r.program(kCode, {0x4E7B, 0x1002, 0x4E7A, 0x2002});
    r.cpu().sr = 0x2700;
    r.cpu().d[1] = 0xFFFFFFF3;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[2], 3u);
}

void rte_takes_the_frames_of_a_68040() {
    struct Case {
        u16 format;
        u32 bytes;
    };
    for (const Case& c : {Case{0x0000, 8}, Case{0x2000, 12}, Case{0x3000, 12}, Case{0x4000, 16},
                          Case{0x7000, 60}}) {
        Rig020 r(k040);
        r.program(kCode, {0x4E73});
        r.program(0x2000, {0x7007});  // moveq #7,d0
        r.put16(kStack, 0x2704);
        r.put32(kStack + 2, 0x2000);
        r.put16(kStack + 6, static_cast<u16>(c.format | 0xC0));
        r.cpu().sr = 0x2700;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 7u);
        CHECK_EQ(r.cpu().a[7], kStack + c.bytes);
        CHECK_EQ(frame_bytes_for_format(c.format, k040), c.bytes);
    }
    for (u32 format : {0x5000u, 0x6000u, 0x8000u, 0xB000u}) {
        Rig020 r(k040);
        r.program(kCode, {0x4E73});
        r.put16(kStack + 6, static_cast<u16>(format));
        r.cpu().sr = 0x2700;
        CHECK_EQ(r.go(), ExitReason::Illegal);
        CHECK_EQ(r.cpu().trap_number, 14u);
        CHECK_EQ(r.cpu().a[7], kStack);
    }
    // The 68020 of this machine takes none of the new ones.
    for (u32 format : {0x1000u, 0x3000u, 0x4000u, 0x7000u}) {
        Rig020 r(CpuModel::M68020);
        r.program(kCode, {0x4E73});
        r.put16(kStack + 6, static_cast<u16>(format));
        r.cpu().sr = 0x2700;
        CHECK_EQ(r.go(), ExitReason::Illegal);
        CHECK_EQ(r.cpu().trap_number, 14u);
    }
}

void rte_goes_on_under_a_throwaway_frame() {
    Rig020 r(k040);
    r.program(kCode, {0x4E73});
    r.program(0x2000, {0x7007});
    r.put16(kStack, 0x3700);
    r.put32(kStack + 2, 0x3000);
    r.put16(kStack + 6, 0x1064);
    r.put16(kStack + 8, 0x2008);
    r.put32(kStack + 10, 0x2000);
    r.put16(kStack + 14, 0x0064);
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 7u);
    CHECK_EQ(r.cpu().a[7], kStack + 16);
    CHECK_EQ(r.cpu().sr & 0xFF00u, 0x2000u);
}

void move16_moves_an_aligned_line() {
    Rig020 r(k040);
    for (u32 i = 0; i < 48; ++i) {
        r.put8(kData + i, static_cast<u8>(i + 1));
    }
    // move16 (a0)+,(a1)+ with both off the line's start
    r.program(kCode, {0xF620, 0x9000});
    r.cpu().a[0] = kData + 0x15;
    r.cpu().a[1] = kData + 0x108;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[0], kData + 0x25);
    CHECK_EQ(r.cpu().a[1], kData + 0x118);
    CHECK_EQ(r.get32(kData + 0x100), 0x11121314u);
    CHECK_EQ(r.get32(kData + 0x10C), 0x1D1E1F20u);
    CHECK_EQ(r.get32(kData + 0x110), 0u);

    // move16 (a0)+,(a0)+ moves a0 once
    r.program(0x2000, {0xF620, 0x8000});
    r.cpu().a[0] = kData;
    CHECK_EQ(r.go(0x2000), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[0], kData + 16);

    // move16 (a2)+,$4200 ; move16 $4200,(a3) ; move16 (a2),$4220 ; move16 $4220,(a3)+
    r.program(0x2100, {0xF602, 0x0000, 0x4200, 0xF61B, 0x0000, 0x4200, 0xF612, 0x0000, 0x4220,
                       0xF60B, 0x0000, 0x4240});
    r.put32(0x4240, 0xCAFEF00D);
    r.cpu().a[2] = kData;
    r.cpu().a[3] = 0x4300;
    CHECK_EQ(r.go(0x2100), ExitReason::Halt);
    CHECK_EQ(r.cpu().a[2], kData + 16);
    CHECK_EQ(r.cpu().a[3], 0x4310u);
    CHECK_EQ(r.get32(0x4200), 0x01020304u);
    CHECK_EQ(r.get32(0x4220), 0x11121314u);
    CHECK_EQ(r.get32(0x4300), 0xCAFEF00Du);

    // Without memory there the registers stay as they were.
    r.program(0x2200, {0xF620, 0x9000});
    r.cpu().a[0] = kData;
    r.cpu().a[1] = 0x70000000;
    CHECK_EQ(r.go(0x2200), ExitReason::BusError);
    CHECK_EQ(r.cpu().a[0], kData);
    CHECK_EQ(r.cpu().a[1], 0x70000000u);
}

void cache_instructions_need_supervisor_mode() {
    for (u16 opcode : {0xF4F8, 0xF498, 0xF4D8, 0xF468, 0xF518, 0xF508, 0xF548, 0xF568}) {
        Rig020 r(k040);
        r.program(kCode, {opcode, 0x7001});
        r.cpu().a[0] = kData + 0x123;
        r.cpu().sr = 0x2700;
        CHECK_EQ(r.go(), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 1u);
        r.cpu().sr = 0x0700;
        CHECK_EQ(r.go(), ExitReason::Privilege);
        CHECK_EQ(r.cpu().trap_number, 8u);
        CHECK_EQ(r.cpu().pc, kCode);
    }
}

void cpush_shows_the_translator_new_code() {
    Rig020 r(k040);
    r.program(0x2000, {0x7001});
    CHECK_EQ(r.go(0x2000), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);
    r.put16(0x2000, 0x7002);  // behind the translator's back
    CHECK_EQ(r.go(0x2000), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 1u);
    r.program(kCode, {0xF4F8});  // cpusha bc
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.go(0x2000), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 2u);
}

void ptest_finds_an_address_at_itself() {
    Rig020 r(k040);
    r.program(kCode, {0xF569, 0x4E7A, 0x0805});  // ptestr (a1) ; movec mmusr,d0
    r.cpu().a[1] = 0x00123456;
    r.cpu().sr = 0x2700;
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x00123001u);
}

void a_68020_has_none_of_them() {
    for (u16 opcode : {0xF620, 0xF4F8, 0xF518, 0xF568, 0xF200, 0xF280, 0xF327}) {
        Rig020 r(CpuModel::M68020);
        r.program(kCode, {opcode, 0x9000});
        r.cpu().sr = 0x2700;
        CHECK_EQ(r.go(), ExitReason::Illegal);
        CHECK_EQ(r.cpu().trap_number, 11u);
        CHECK_EQ(r.cpu().pc, kCode);
    }
}

void frames_name_what_the_68040_names() {
    // An FMOVE out of the registers that overflowed: pc past the instruction.
    ExceptionFrame f = exception_frame(k040, 0x2004, 0x1004, 53, 0x1000, 0x12345678);
    CHECK_EQ(f.bytes, 12u);
    CHECK_EQ(f.data[6], 0x30u);
    CHECK_EQ(f.data[7], 53u * 4);
    CHECK_EQ(f.data[8], 0x12u);
    CHECK_EQ(f.data[11], 0x78u);
    // One before its instruction, and a trap.
    f = exception_frame(k040, 0x2004, 0x1000, 50, 0x1000);
    CHECK_EQ(f.bytes, 8u);
    CHECK_EQ(f.data[6], 0u);
    CHECK_EQ(f.data[7], 200u);
    f = exception_frame(k040, 0x2004, 0x1004, 5, 0x1000);
    CHECK_EQ(f.bytes, 12u);
    CHECK_EQ(f.data[6], 0x20u);
}

}

int main() {
    movec_keeps_the_bits_each_register_has();
    the_68020_keeps_its_cacr();
    rte_takes_the_frames_of_a_68040();
    rte_goes_on_under_a_throwaway_frame();
    move16_moves_an_aligned_line();
    cache_instructions_need_supervisor_mode();
    cpush_shows_the_translator_new_code();
    ptest_finds_an_address_at_itself();
    a_68020_has_none_of_them();
    frames_name_what_the_68040_names();
    return check::finish("test_m68k_jit040");
}
