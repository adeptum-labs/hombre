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

// exec on a 68040: the AttnFlags and CACR it reports, and the frames it
// stacks and pops.

#include "exec_rig.hpp"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

u32 make_test_task(Rig& r, u32 at = kData) {
    for (u32 i = 0; i < TC_SIZE; ++i) {
        r.put8(at + i, 0);
    }
    r.put8(at + LN_TYPE, NT_TASK);
    r.put32(at + TC_SIGALLOC, 0x0000FFFF);
    g_exec.set_this_task(at);
    return at;
}

void attn_flags_report_a_68040() {
    Rig r(kFreeStart, CpuModel::M68040);
    CHECK_EQ(r.get16(r.base() + AttnFlags), 0x007Fu);
}

void supervisor_reads_the_registers_of_a_68040() {
    Rig r(kFreeStart, CpuModel::M68040);
    // MOVE.W 6(A7),D1 ; MOVEC TC,D0 ; MOVEC VBR,D2 ; RTE
    r.code(kSub, {0x322F, 0x0006, 0x4E7A, 0x0003, 0x4E7A, 0x2801, 0x4E73});
    r.cpu().a[5] = kSub;
    r.cpu().d[0] = 0x55;
    r.cpu().d[2] = 0x55;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.cpu().d[1], 0x0020u);
    CHECK_EQ(r.cpu().d[2], 0u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

void the_vector_table_is_at_the_vbr() {
    Rig r(kFreeStart, CpuModel::M68040);
    make_test_task(r);
    // MOVEQ #-1,D0 ; CHK.W #5,D0 ; MOVEQ #1,D2 ; JMP $400.w
    r.code(kCode, {0x70FF, 0x41BC, 0x0005, 0x7401, 0x4EF8, 0x0400});
    // MOVE.W 6(A7),D1 ; MOVE.L 8(A7),D3 ; RTE
    r.code(kSub, {0x322F, 0x0006, 0x262F, 0x0008, 0x4E73});
    g_jit.control().vbr = 0x9800;
    r.put32(0x9800 + 6 * 4, kSub);
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0x2018u);
    CHECK_EQ(r.cpu().d[3], kCode + 2);
    CHECK_EQ(r.cpu().d[2], 1u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

// FMOVE of a number a word does not hold, with the exception for that on:
// the handler finds the operand's address in a frame of format 3, and the
// unit free once FSAVE has taken the exception out.
void a_floating_point_exception_reaches_its_vector() {
    Rig r(kFreeStart, CpuModel::M68040);
    make_test_task(r);
    // fmove.l #$2000,fpcr ; fmove.l #100000,fp0 ; fmove.w fp0,(a0) ; fmove.x fp0,fp1
    // moveq #1,d2 ; jmp $400.w
    r.code(kCode, {0xF23C, 0x9000, 0x0000, 0x2000, 0xF23C, 0x4000, 0x0001, 0x86A0, 0xF210,
                   0x7000, 0xF200, 0x0080, 0x7401, 0x4EF8, 0x0400});
    // move.w 6(sp),d1 ; move.l 8(sp),d3 ; fsave -(sp) ; move.l (sp),d4
    // lea 52(sp),sp ; rte
    r.code(kSub, {0x322F, 0x0006, 0x262F, 0x0008, 0xF327, 0x2817, 0x4FEF, 0x0034, 0x4E73});
    g_jit.control().vbr = 0x9800;
    r.put32(0x9800 + 52 * 4, kSub);
    r.cpu().sr = 0;
    r.cpu().a[0] = kSub + 0x100;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0x30D0u);
    CHECK_EQ(r.cpu().d[3], kSub + 0x100);
    CHECK_EQ(r.cpu().d[4], 0x41300000u);
    CHECK_EQ(r.cpu().d[2], 1u);
    CHECK_EQ(r.get16(kSub + 0x100), 0x7FFFu);
    CHECK_EQ(r.cpu().a[7], kStack);
}

// With no handler in the table it goes to the task's tc_TrapCode, below its
// number, and the instruction it was taken before runs after it.
void a_floating_point_exception_reaches_tc_trapcode() {
    Rig r(kFreeStart, CpuModel::M68040);
    const u32 task = make_test_task(r);
    r.put32(task + TC_TRAPCODE, kSub);
    // fmove.l #$400,fpcr ; fmove.w #7,fp0 ; fdiv.w #0,fp0 ; fmove.l fp0,d4
    // moveq #1,d2 ; jmp $400.w
    r.code(kCode, {0xF23C, 0x9000, 0x0000, 0x0400, 0xF23C, 0x5000, 0x0007, 0xF23C, 0x5020,
                   0x0000, 0xF204, 0x6000, 0x7401, 0x4EF8, 0x0400});
    // move.l (sp)+,d1 ; move.w 6(sp),d3 ; fsave -(sp) ; lea 52(sp),sp ; rte
    r.code(kSub, {0x221F, 0x362F, 0x0006, 0xF327, 0x4FEF, 0x0034, 0x4E73});
    r.cpu().sr = 0;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 50u);
    CHECK_EQ(r.cpu().d[3], 0x00C8u);
    CHECK_EQ(r.cpu().d[4], 7u);
    CHECK_EQ(r.cpu().d[2], 1u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

void cache_control_sets_the_enables_of_a_68040() {
    Rig r(kFreeStart, CpuModel::M68040);
    r.cpu().d[0] = 0x0101;  // both caches on
    r.cpu().d[1] = 0x0101;
    CHECK_EQ(r.exec(exec_lvo::CacheControl), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(g_jit.control().cacr, 0x80008000u);
    r.cpu().d[0] = 0;
    r.cpu().d[1] = 0x0100;  // the data cache off
    CHECK_EQ(r.exec(exec_lvo::CacheControl), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x0101u);
    CHECK_EQ(g_jit.control().cacr, 0x00008000u);
}

}

int main() {
    attn_flags_report_a_68040();
    supervisor_reads_the_registers_of_a_68040();
    the_vector_table_is_at_the_vbr();
    a_floating_point_exception_reaches_its_vector();
    a_floating_point_exception_reaches_tc_trapcode();
    cache_control_sets_the_enables_of_a_68040();
    return check::finish("test_exec_040");
}
