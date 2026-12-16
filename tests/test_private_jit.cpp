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
#include "exec_rig.hpp"
#include "fake_private.hpp"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;
using fake_private::Reservation;

namespace {

constexpr u32 kPrivateCode = 0x3000;

void translated_code_reaches_up_to_the_limit() {
    Reservation res(kTestGuestBytes);
    CHECK(mprotect(res.base + kPrivateWindowStart, kPrivateUnit, PROT_READ | PROT_WRITE) == 0);
    Rig r(res.base);
    // MOVE.L D0,(A0); JMP $400.w
    r.code(kPrivateCode, {0x2080, 0x4EF8, 0x0400});
    r.cpu().d[0] = 0x12345678;
    r.cpu().a[0] = kPrivateWindowStart;
    CHECK_EQ(r.go(kPrivateCode), ExitReason::BusError);
    CHECK_EQ(res.base[kPrivateWindowStart], 0u);
    g_jit.set_reach_limit(kPrivateWindowEnd);
    r.cpu().a[0] = kPrivateWindowStart;
    CHECK_EQ(r.go(kPrivateCode), ExitReason::Halt);
    CHECK_EQ(res.base[kPrivateWindowStart], 0x12u);
    CHECK_EQ(res.base[kPrivateWindowStart + 3], 0x78u);
}

// Over a reservation: whether the translator runs CAS2 inline or through
// swap_paused, the host memory behind the address is there.
void cas2_reaches_private_memory() {
    Reservation res(kTestGuestBytes);
    u8* const window = res.base + kPrivateWindowStart;
    CHECK(mprotect(window, kPrivateUnit, PROT_READ | PROT_WRITE) == 0);
    Rig r(res.base, kFreeStart, CpuModel::M68020);
    r.m.reach = PrivateReach{&fake_private::unit_reach, res.base};
    window[3] = 0x11;
    window[19] = 0x22;
    // CAS2.L D0:D1,D2:D3,(A0):(A1); JMP $400.w
    r.code(kPrivateCode, {0x0EFC, 0x8080, 0x90C1, 0x4EF8, 0x0400});
    r.cpu().d[0] = 0x11;
    r.cpu().d[1] = 0x22;
    r.cpu().d[2] = 0xAAAAAAAA;
    r.cpu().d[3] = 0xBBBBBBBB;
    r.cpu().a[0] = kPrivateWindowStart;
    r.cpu().a[1] = kPrivateWindowStart + 16;
    // A task without private memory gets the bus error it gets today.
    CHECK_EQ(r.go(kPrivateCode), ExitReason::BusError);
    CHECK_EQ(window[3], 0x11u);
    g_jit.set_reach_limit(kPrivateWindowEnd);
    CHECK_EQ(r.go(kPrivateCode), ExitReason::Halt);
    CHECK_EQ(window[0], 0xAAu);
    CHECK_EQ(window[3], 0xAAu);
    CHECK_EQ(window[16], 0xBBu);
    CHECK((r.cpu().sr & 4) != 0);  // Z: both compared equal
}

void copy_mem_and_lists_take_private_memory() {
    std::vector<u8> window(kPrivateUnit, 0);
    Rig r;
    r.m.reach = PrivateReach{&fake_private::buffer_reach, &window};
    window[0] = 'P';
    window[3] = 'V';
    r.cpu().d[0] = 64;
    r.cpu().d[1] = MEMF_PUBLIC;
    CHECK_EQ(r.exec(exec_lvo::AllocMem), ExitReason::Halt);
    const u32 buffer = r.cpu().d[0];
    CHECK(buffer != 0);
    r.cpu().a[0] = kPrivateWindowStart;
    r.cpu().a[1] = buffer;
    r.cpu().d[0] = 4;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::Halt);
    CHECK_EQ(r.get8(buffer), u32{'P'});
    CHECK_EQ(r.get8(buffer + 3), u32{'V'});
    r.cpu().a[0] = buffer;
    r.cpu().a[1] = kPrivateWindowStart + 100;
    r.cpu().d[0] = 4;
    CHECK_EQ(r.exec(exec_lvo::CopyMemQuick), ExitReason::Halt);
    CHECK_EQ(window[100], u32{'P'});
    // A list in private memory.
    r.cpu().a[0] = kPrivateWindowStart + 0x1000;
    CHECK_EQ(r.exec(exec_lvo::NewMinList), ExitReason::Halt);
    CHECK_EQ(window[0x1003], 0x04u);  // lh_Head: the list's tail node
    r.cpu().a[0] = kPrivateWindowStart + 0x1000;
    r.cpu().a[1] = kPrivateWindowStart + 0x2000;
    CHECK_EQ(r.exec(exec_lvo::AddTail), ExitReason::Halt);
    r.cpu().a[0] = kPrivateWindowStart + 0x1000;
    CHECK_EQ(r.exec(exec_lvo::RemHead), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], kPrivateWindowStart + 0x2000);
    // Past what the program has: a bus error, as anywhere outside memory.
    r.cpu().a[0] = kPrivateWindowStart + kPrivateUnit - 2;
    r.cpu().a[1] = buffer;
    r.cpu().d[0] = 4;
    CHECK_EQ(r.exec(exec_lvo::CopyMem), ExitReason::BusError);
}

void other_functions_refuse_it() {
    std::vector<u8> window(kPrivateUnit, 0);
    Rig r;
    r.m.reach = PrivateReach{&fake_private::buffer_reach, &window};
    window[0] = 'x';
    r.cpu().a[1] = kPrivateWindowStart;
    CHECK_EQ(r.exec(exec_lvo::FindPort), ExitReason::BusError);
}

}  // namespace

int main() {
    translated_code_reaches_up_to_the_limit();
    cas2_reaches_private_memory();
    copy_mem_and_lists_take_private_memory();
    other_functions_refuse_it();
    return check::finish("test_private_jit");
}
