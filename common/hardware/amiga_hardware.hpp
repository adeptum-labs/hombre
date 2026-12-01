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

#include "cia.hpp"
#include "custom_chips.hpp"

// The Amiga's hardware addresses: the CIAs from 0xA00000 and the custom
// chips from 0xDFF000. Everything else in the range reads zero and ignores
// writes. After init(), read() and write() may be called from any processor:
// each samples the clock once, and the chips keep their state in atomics.

namespace hombre {

inline constexpr u32 kHardwareStart = 0xA00000;
inline constexpr u32 kHardwareEnd = 0x1000000;

class AmigaHardware {
public:
    using ClockFn = u64 (*)(void* ctx);

    void init(ClockFn clock, void* ctx);
    u32 read(u32 addr, u32 size);
    void write(u32 addr, u32 size, u32 value);

private:
    u32 read_byte(u32 addr, u64 now_us);
    u32 read_word(u32 addr, u64 now_us);
    void write_byte(u32 addr, u8 value, u64 now_us);
    void write_word(u32 addr, u16 value, u64 now_us);

    CustomChips custom_;
    Cia cia_a_;
    Cia cia_b_;
    ClockFn clock_;
    void* clock_ctx_;
};

}
