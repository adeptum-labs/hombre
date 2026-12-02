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

#include "../common/types.hpp"

namespace hombre {

// The registers a real-mode BIOS call starts with and returns with. Laid out
// as stage2_entry.S expects it.
struct BiosRegs {
    u32 eax;
    u32 ebx;
    u32 ecx;
    u32 edx;
    u32 esi;
    u32 edi;
    u32 ebp;
    u32 eflags;
    u16 ds;
    u16 es;
};

static_assert(sizeof(BiosRegs) == 36);

inline constexpr u32 kFlagCarry = 1;

// A real-mode segment and offset for an address below 1 MiB.
inline u16 real_segment(const void* p) {
    return static_cast<u16>(reinterpret_cast<usize>(p) >> 4);
}

inline u16 real_offset(const void* p) {
    return static_cast<u16>(reinterpret_cast<usize>(p) & 0xF);
}

}

extern "C" {

// Runs INT vector in real mode, interrupts enabled, with the registers in
// *regs, and stores the registers it returns with back into *regs. The
// caller's stack and every buffer the BIOS is given must lie below 1 MiB.
void bios_call(hombre::u32 vector, hombre::BiosRegs* regs);

// Returns to real mode for good and halts with interrupts on, so the
// keyboard can still reset the machine.
[[noreturn]] void bios_halt();

struct LongModeJump {
    hombre::u64 entry;
    hombre::u64 stack;
    hombre::u64 info;
};

// Enables PAE with the CR4 bits given, loads the PML4, sets EFER.LME and
// paging and jumps to jump->entry in 64-bit mode on jump->stack with
// jump->info in RDI and a zero return address. Interrupts must be off.
[[noreturn]] void enter_long_mode(hombre::u32 pml4, hombre::u32 cr4, const LongModeJump* jump);

}
