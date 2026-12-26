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
    CHECK_EQ(r.get16(r.base() + AttnFlags), 0x000Fu);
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
    cache_control_sets_the_enables_of_a_68040();
    return check::finish("test_exec_040");
}
