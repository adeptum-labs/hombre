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

#include "guest_rig.hpp"
#include "m68k/jit.hpp"

// A machine of one processor that runs small programs, on a 68020 unless
// asked for a 68000. One rig at a time: they share the translator.

constexpr hombre::u32 kCode = 0x1000;
constexpr hombre::u32 kData = 0x4000;
constexpr hombre::u32 kStack = 0x8000;
constexpr hombre::u16 kX = 0x10;
constexpr hombre::u16 kN = 0x08;
constexpr hombre::u16 kZ = 0x04;
constexpr hombre::u16 kV = 0x02;
constexpr hombre::u16 kC = 0x01;

// Static storage, as the kernel keeps it.
inline hombre::m68k::Jit g_jit020;

class Rig020 : public guest_rig::GuestBytes {
public:
    explicit Rig020(hombre::m68k::CpuModel model = hombre::m68k::CpuModel::M68020,
                    hombre::usize region_bytes = 1 << 20)
        : code_(region_bytes) {
        m.cpu = hombre::m68k::CpuState{};
        m.mem = hombre::m68k::GuestMemory{guest_, kTestGuestBytes};
        m.jit = nullptr;
        CHECK(g_jit020.init(code_.region(), m));
        g_jit020.set_cpu_model(model);
        m.cpu.a[7] = kStack;
    }

    hombre::m68k::Machine m;

    hombre::m68k::CpuState& cpu() { return m.cpu; }

    // The words, then JMP $400.w (the Halt stub), at the address.
    hombre::u32 program(hombre::u32 at, std::initializer_list<hombre::u16> words) {
        at = code(at, words);
        return code(at, {0x4EF8, 0x0400});
    }

    hombre::m68k::ExitReason go(hombre::u32 pc = kCode, hombre::u64 max_blocks = 100000) {
        m.cpu.pc = pc;
        m.cpu.exit = hombre::m68k::ExitReason::None;
        return g_jit020.run(max_blocks);
    }

private:
    guest_rig::CodePages code_;
};
