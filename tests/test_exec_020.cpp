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

// exec on a 68020: the frames it stacks, the vector table at VBR, and the
// AttnFlags and CACR it reports.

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

// The words at kCode, then JMP $400.w (the Halt stub).
void program(Rig& r, std::initializer_list<u16> words) {
    r.code(r.code(kCode, words), {0x4EF8, 0x0400});
}

void attn_flags_report_a_68020() {
    Rig r(kFreeStart, CpuModel::M68020);
    CHECK_EQ(r.get16(r.base() + AttnFlags), 3u);
}

void supervisor_stacks_a_format_0_frame() {
    Rig r(kFreeStart, CpuModel::M68020);
    // MOVE.W 6(A7),D1 ; RTE
    r.code(kSub, {0x322F, 0x0006, 0x4E73});
    r.cpu().a[5] = kSub;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0x0020u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

void supervisor_function_reads_the_vbr() {
    Rig r(kFreeStart, CpuModel::M68020);
    // MOVEC VBR,D0 ; RTE
    r.code(kSub, {0x4E7A, 0x0801, 0x4E73});
    r.cpu().a[5] = kSub;
    r.cpu().d[0] = 0x55;
    CHECK_EQ(r.exec(exec_lvo::Supervisor), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

void a_trap_takes_a_format_0_frame_through_its_vector() {
    Rig r(kFreeStart, CpuModel::M68020);
    make_test_task(r);
    // TRAP #0 ; MOVEQ #1,D2 ; JMP $400.w
    program(r, {0x4E40, 0x7401});
    // MOVE.W 6(A7),D1 ; RTE
    r.code(kSub, {0x322F, 0x0006, 0x4E73});
    r.put32(0x80, kSub);
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0x0080u);
    CHECK_EQ(r.cpu().d[2], 1u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

void a_chk_takes_a_format_2_frame() {
    Rig r(kFreeStart, CpuModel::M68020);
    make_test_task(r);
    // MOVEQ #-1,D0 ; CHK.W #5,D0 ; MOVEQ #1,D2 ; JMP $400.w
    program(r, {0x70FF, 0x41BC, 0x0005, 0x7401});
    // MOVE.W 6(A7),D1 ; MOVE.L 8(A7),D3 ; RTE
    r.code(kSub, {0x322F, 0x0006, 0x262F, 0x0008, 0x4E73});
    r.put32(6 * 4, kSub);
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0x2018u);
    CHECK_EQ(r.cpu().d[3], kCode + 2);
    CHECK_EQ(r.cpu().d[2], 1u);
}

void the_vbr_moves_the_vector_table() {
    Rig r(kFreeStart, CpuModel::M68020);
    make_test_task(r);
    // TRAP #0 ; MOVEQ #1,D2 ; JMP $400.w
    program(r, {0x4E40, 0x7401});
    // MOVE.W 6(A7),D1 ; RTE
    r.code(kSub, {0x322F, 0x0006, 0x4E73});
    g_jit.control().vbr = 0x9800;
    r.put32(0x9800 + 0x80, kSub);
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0x0080u);
    CHECK_EQ(r.cpu().d[2], 1u);
    // The table at 0 is not read.
    r.put32(0x80, 0);
    r.cpu().a[7] = kStack;
    r.cpu().sr = 0x0004;
    r.cpu().d[2] = 0;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[2], 1u);
}

void trap_code_gets_the_number_on_a_68020_frame() {
    Rig r(kFreeStart, CpuModel::M68020);
    const u32 task = make_test_task(r);
    // SUBQ.L #4,SP ; PMOVE CRP,(SP) ; ADDQ.L #4,SP ; MOVEQ #1,D1 ; JMP $400.w
    r.code(kCode, {0x598F, 0xF017, 0x4E00, 0x588F, 0x7201, 0x4EF8, 0x0400});
    // MOVE.L (SP)+,D0 ; ADDQ.L #4,2(SP) ; MOVE.W 6(SP),D4 ; RTE
    r.code(kSub, {0x201F, 0x58AF, 0x0002, 0x382F, 0x0006, 0x4E73});
    r.put32(task + TC_TRAPCODE, kSub);
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 11u);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.cpu().d[4], 0x002Cu);
    CHECK_EQ(r.cpu().a[7], kStack);

    // Without a handler of its own the default trap declines it.
    r.put32(task + TC_TRAPCODE, 0);
    r.cpu().a[7] = kStack;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.go(kCode), ExitReason::Illegal);
    CHECK_EQ(r.cpu().pc, kCode + 2);
    CHECK_EQ(r.cpu().trap_number, 11u);
    CHECK_EQ(r.cpu().d[1], 0u);
}

void an_interrupt_stacks_a_format_0_frame() {
    Rig r(kFreeStart, CpuModel::M68020);
    make_test_task(r);
    r.code(kCode, {0x7201, 0x4EF8, 0x0400});         // MOVEQ #1,D1 ; JMP $400.w
    r.code(kSub, {0x322F, 0x0006, 0x4EF8, 0x0400});  // MOVE.W 6(A7),D1 ; JMP $400.w
    r.put32(0x78, kSub);
    r.cpu().sr = 0x0004;
    r.cpu().pc = kCode;
    CHECK(g_exec.enter_interrupt(6));
    u32 lower = 0;
    u32 upper = 0;
    CHECK(g_exec.supervisor_stack_of(0, lower, upper));
    CHECK_EQ(r.cpu().pc, kSub);
    CHECK_EQ(r.cpu().a[7], upper - 8);
    CHECK_EQ(r.get16(upper - 2), 0x0078u);
    CHECK_EQ(r.go(r.cpu().pc), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[1], 0x0078u);
}

void a_68020_trap_banks_with_a_format_0_frame() {
    Rig r(kFreeStart, CpuModel::M68020);
    const u32 task = make_test_task(r);
    r.put32(task + TC_SPLOWER, kStack - 0x4000);
    r.put32(task + TC_SPUPPER, kStack);
    constexpr u32 kOwnSsp = kData + 0x800;
    for (u32 at = kStack - 32; at < kStack; at += 4) {
        r.put32(at, 0x5A5A5A5A);
    }
    // TRAP #0 ; MOVEQ #1,D1 ; TRAP #1 ; MOVEQ #2,D2 ; JMP $400.w
    r.code(kCode, {0x4E40, 0x7201, 0x4E41, 0x7402, 0x4EF8, 0x0400});
    // MOVE.L SP,D4 ; LEA kOwnSsp.l,SP ; MOVE.W #0,SR ; JMP kCode+2.w
    r.code(kSub, {0x280F, 0x4FF9, 0x0000, static_cast<u16>(kOwnSsp), 0x46FC, 0x0000, 0x4EF8,
                  kCode + 2});
    // MOVE.L SP,D5 ; RTE
    r.code(kSub + 0x40, {0x2A0F, 0x4E73});
    r.put32(0x80, kSub);
    r.put32(0x84, kSub + 0x40);
    r.cpu().sr = 0x0004;
    CHECK_EQ(r.go(kCode), ExitReason::Halt);
    u32 lower = 0;
    u32 upper = 0;
    CHECK(g_exec.supervisor_stack_of(0, lower, upper));
    CHECK_EQ(upper - lower, 0x4000u);
    CHECK_EQ(r.cpu().d[4], upper - 8);
    CHECK_EQ(r.get16(upper - 2), 0x0080u);
    CHECK_EQ(r.cpu().d[1], 1u);
    CHECK_EQ(r.cpu().d[5], kOwnSsp - 8);
    CHECK_EQ(r.cpu().d[2], 2u);
    CHECK_EQ(r.cpu().a[7], kStack);
    CHECK_EQ(r.cpu().banked, 1u);
    CHECK_EQ(r.cpu().ssp, kOwnSsp);
    for (u32 at = kStack - 32; at < kStack; at += 4) {
        CHECK_EQ(r.get32(at), 0x5A5A5A5Au);
    }
}

void cache_control_clears_and_keeps_cacr() {
    Rig r(kFreeStart, CpuModel::M68020);
    r.cpu().d[0] = 1;
    r.cpu().d[1] = 1;
    CHECK_EQ(r.exec(exec_lvo::CacheControl), ExitReason::Halt);
    CHECK_EQ(g_jit.control().cacr, 1u);

    // MOVE.L 4.W,A6 ; JSR $3000.W ; MOVE.W #$7002,$3000.W ; MOVEQ #8,D0 ;
    // MOVEQ #8,D1 ; JSR -648(A6) ; JSR $3000.W ; JMP $400.W
    r.code(kSub, {0x7001, 0x4E75});  // MOVEQ #1,D0 ; RTS
    r.code(kCode, {0x2C78, 0x0004, 0x4EB8, kSub, 0x31FC, 0x7002, kSub, 0x7008, 0x7208,
                   0x4EAE, disp(exec_lvo::CacheControl), 0x4EB8, kSub, 0x4EF8, 0x0400});
    CHECK_EQ(r.go(), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 2u);
    CHECK_EQ(r.cpu().a[7], kStack);
}

}

int main() {
    attn_flags_report_a_68020();
    supervisor_stacks_a_format_0_frame();
    supervisor_function_reads_the_vbr();
    a_trap_takes_a_format_0_frame_through_its_vector();
    a_chk_takes_a_format_2_frame();
    the_vbr_moves_the_vector_table();
    trap_code_gets_the_number_on_a_68020_frame();
    an_interrupt_stacks_a_format_0_frame();
    a_68020_trap_banks_with_a_format_0_frame();
    cache_control_clears_and_keeps_cacr();
    return check::finish("test_exec_020");
}
