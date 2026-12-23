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

#include "../types.hpp"

#include "../address_map.hpp"
#include "cia.hpp"
#include "custom_chips.hpp"

// How the board decodes a hardware address to a chip's register, and which
// reads return something that moves on by itself: the beam's position and
// what the beam has drawn into, and a CIA's timers and time of day. A read of
// those that comes late misses values. Everything else is an input, a count of
// input, or a flag that stays until the program deals with it, which a late
// read still sees. The paddle counters and the serial and disk byte ports are
// among them as they read the same here whenever they are read.

namespace hombre {

// VPOSR and VHPOSR, the registers that report the beam position.
inline constexpr u32 kBeamRegistersStart = kCustomStart + CustomChips::VPOSR;
inline constexpr u32 kBeamRegistersEnd = kCustomStart + CustomChips::VHPOSR + 2;

// The register number is in address bits 8 to 11. CIA-A answers odd bytes
// with bit 12 clear and CIA-B even bytes with bit 13 clear, so a big-endian
// word carries CIA-B in its high byte and CIA-A in its low one.
constexpr u32 cia_register(u32 addr) {
    return (addr >> 8) & Cia::kRegisterMask;
}

constexpr bool selects_cia_a(u32 addr) {
    return (addr & 1) != 0 && (addr & 0x1000) == 0;
}

constexpr bool selects_cia_b(u32 addr) {
    return (addr & 1) == 0 && (addr & 0x2000) == 0;
}

// The custom chip registers repeat from their start to their end.
constexpr u32 custom_register(u32 addr) {
    return addr & CustomChips::kRegisterMask;
}

constexpr bool reads_a_counter_at(u32 addr) {
    if (addr >= kCustomStart && addr < kCustomEnd) {
        const u32 reg = custom_register(addr);
        return reg == CustomChips::VPOSR || reg == CustomChips::VHPOSR ||
               reg == CustomChips::CLXDAT;
    }
    if (addr >= kHardwareStart && addr < kCiaEnd) {
        const u32 reg = cia_register(addr);
        return (selects_cia_a(addr) || selects_cia_b(addr)) && reg >= Cia::TALO &&
               reg <= Cia::TODHI;
    }
    return false;
}

// Whether any byte of a read of bytes at addr is of such a register.
constexpr bool reads_a_counter(u32 addr, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        if (reads_a_counter_at(addr + i)) {
            return true;
        }
    }
    return false;
}

}
