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

#pragma once

#include "hardware/rom_image.hpp"
#include "guest_rig.hpp"

#include <utility>
#include <vector>

// A guest machine with exec in it, for the tests of exec and of patching.
namespace exec_rig {

using namespace guest_rig;
using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;

constexpr u32 kCode = 0x1000;
constexpr u32 kCall = 0x1800;
constexpr u32 kSub = 0x3000;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;  // test structures up to 0xFFFF
constexpr u32 kFreeStart = 0x10000;
constexpr u32 kTaskMemEntry = 74;  // tc_MemEntry in a Task

// Static storage, as the kernel keeps them.
Jit g_jit;
Exec g_exec;

// exec initialised over a machine, with the boot stack in A7.
class Rig : public GuestRig {
public:
    explicit Rig(u32 first_free = kFreeStart, CpuModel model = CpuModel::M68000)
        : GuestRig(g_jit, g_exec) {
        setup(first_free, model);
    }

    // Over memory the test owns: kTestGuestBytes of it readable and
    // writable from guest, such as the start of a reservation of the whole
    // 32-bit space.
    Rig(u8* guest, u32 first_free = kFreeStart, CpuModel model = CpuModel::M68000)
        : GuestRig(g_jit, g_exec, GuestMemory{guest, kTestGuestBytes}) {
        setup(first_free, model);
    }

    u32 base() const { return g_exec.exec_base(); }

    ExitReason go(u32 pc = kCode, u64 max_blocks = 1000000) {
        m.cpu.pc = pc;
        return g_jit.run(max_blocks);
    }

    ExitReason call(u32 lib, u32 offset) { return call_to_halt(kCall, lib, offset); }

    ExitReason exec(u32 offset) { return call(base(), offset); }

    // The bytes between MH_LOWER and MH_UPPER of the memory headers whose
    // attributes contain every bit of attributes.
    u32 region_bytes(u32 attributes) const {
        u32 total = 0;
        for (u32 header : walk(g_exec.exec_base() + MemList)) {
            if ((get16(header + MH_ATTRIBUTES) & attributes) == attributes) {
                total += get32(header + MH_UPPER) - get32(header + MH_LOWER);
            }
        }
        return total;
    }

    // The free chunks of exec's first memory header, the fast memory, as
    // (address, bytes).
    std::vector<std::pair<u32, u32>> chunks() const {
        const u32 header = get32(g_exec.exec_base() + MemList + LH_HEAD);
        std::vector<std::pair<u32, u32>> out;
        for (u32 c = get32(header + MH_FIRST); c != 0 && out.size() < 1000; c = get32(c)) {
            out.emplace_back(c, get32(c + MC_BYTES));
        }
        return out;
    }

    // Builds an empty List at the address.
    void new_list(u32 list) {
        put32(list + LH_HEAD, list + LH_TAIL);
        put32(list + LH_TAIL, 0);
        put32(list + LH_TAILPRED, list + LH_HEAD);
        put8(list + LH_TYPE, 0);
    }

    // A Node with the priority and a name stored at name_at.
    void node(u32 at, i64 pri, u32 name_at, const char* name) {
        for (u32 i = 0; i < LN_SIZE; ++i) {
            put8(at + i, 0);
        }
        put8(at + LN_PRI, static_cast<u32>(pri) & 0xFF);
        put32(at + LN_NAME, str(name_at, name));
    }

    // The node addresses from head to tail, checking the back links.
    std::vector<u32> walk(u32 list) const {
        std::vector<u32> out;
        u32 pred = list;
        for (u32 n = get32(list + LH_HEAD); get32(n + LN_SUCC) != 0 && out.size() < 1000;
             n = get32(n + LN_SUCC)) {
            CHECK_EQ(get32(n + LN_PRED), pred);
            out.push_back(n);
            pred = n;
        }
        CHECK_EQ(get32(list + LH_TAILPRED), pred);
        return out;
    }

private:
    void setup(u32 first_free, CpuModel model) {
        g_jit.set_cpu_model(model);
        CHECK(g_exec.init(m, first_free, kTestChipEnd, kTestGuestBytes));
        CHECK(install_system_vectors(m.mem, model));
        m.cpu.a[7] = kStack;
    }
};

}  // namespace exec_rig
