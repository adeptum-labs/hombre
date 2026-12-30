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

#include "libs/potgo_resource/potgo_resource.hpp"
#include "libs/exec/exec.hpp"
#include "check.hpp"
#include "guest_rig.hpp"

#include <vector>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace guest_rig;

namespace {

constexpr u32 kCall = 0x1800;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;  // test structures up to 0xFFFF
constexpr u32 kFreeStart = 0x10000;

// Static storage, as the kernel keeps them.
Jit g_jit;
Exec g_exec;
PotgoResource g_potgo;

// What WritePotgo handed on, in order.
std::vector<u16> g_written;

void note_write(void*, u16 value) { g_written.push_back(value); }

// The shared rig with exec and potgo.resource over it.
class Rig : public GuestRig {
public:
    Rig() : GuestRig(g_jit, g_exec) {
        g_written.clear();
        CHECK(g_exec.init(m, kFreeStart, kTestChipEnd, kTestGuestBytes));
        CHECK(g_potgo.init(m, g_exec, &note_write, nullptr));
        m.cpu.a[7] = kStack;
    }

    // Calls the vector with D0 and D1 set; D0 is what it gave.
    u32 fn(u32 lvo, u32 d0, u32 d1 = 0) { return call(g_potgo.base(), lvo, d0, d1); }

    u32 call(u32 base, u32 lvo, u32 d0, u32 d1) {
        m.cpu.d[0] = d0;
        m.cpu.d[1] = d1;
        m.cpu.a[7] = kStack;
        CHECK_EQ(call_to_halt(kCall, base, lvo), ExitReason::Halt);
        return m.cpu.d[0];
    }
};

// potgo.resource is on the resource list.
void potgo_resource_is_on_the_list() {
    Rig r;
    r.m.cpu.a[1] = r.str(kData, "potgo.resource");
    const u32 base = r.call(g_exec.exec_base(), exec_lvo::OpenResource, 0, 0);
    CHECK(base != 0);
    CHECK_EQ(base, g_potgo.base());
    CHECK_EQ(r.get8(base + LN_TYPE), static_cast<u32>(NT_RESOURCE));
}

// One owner at a time: the DAT lines asked for and free, each with the OUT
// bit above it, and nothing at all once they are taken.
void one_owner_gets_the_lines_it_asks_for() {
    Rig r;
    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 0xF000), 0xF000u);
    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 0xF000), 0u);
    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 0x0F00), 0x0F00u);
    r.fn(potgo_lvo::FreePotBits, 0xF000);
    // No OUT bit asked for, so none comes back.
    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 0x5000), 0x5000u);
}

// A line already taken is not given again; the free one comes with its OUT.
void a_partly_taken_call_gets_only_what_is_free() {
    Rig r;
    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 0x0100), 0x0100u);
    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 0x0F00), 0x0C00u);
}

// START comes only when every DAT line in use is an output one, and while it
// is taken only lines asked for as outputs are given.
void start_comes_last_and_goes_first() {
    Rig r;
    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 0xFF01), 0xFF01u);
    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 1), 0u);
    r.fn(potgo_lvo::FreePotBits, 0xFF01);

    // An input line keeps START away.
    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 0x0100), 0x0100u);
    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 1), 0u);
    r.fn(potgo_lvo::FreePotBits, 0x0100);

    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 1), 1u);
    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 0x0100), 0u);
    CHECK_EQ(r.fn(potgo_lvo::AllocPotBits, 0x0300), 0x0300u);
}

// WritePotgo keeps what it wrote and hands on the bits that changed.
void write_potgo_keeps_what_it_wrote() {
    Rig r;
    r.fn(potgo_lvo::WritePotgo, 0xFF00, 0xF000);
    r.fn(potgo_lvo::WritePotgo, 0x0F01, 0x0F01);
    r.fn(potgo_lvo::WritePotgo, 0, 0x0100);
    const std::vector<u16> expected = {0xF000, 0xFF01, 0xFE00};
    CHECK(g_written == expected);
}

}  // namespace

int main() {
    potgo_resource_is_on_the_list();
    one_owner_gets_the_lines_it_asks_for();
    a_partly_taken_call_gets_only_what_is_free();
    start_comes_last_and_goes_first();
    write_potgo_keeps_what_it_wrote();
    return check::finish("test_potgo_resource");
}
