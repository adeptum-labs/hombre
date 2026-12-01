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

#include "relaxed.hpp"

// One 8520 as the board wires it: the 24-bit time of day counter, the port A
// data register and the interrupt mask behave, and every other register reads
// back what was written to it. The counter ticks once per tod_tick_us, and the
// input mask says which port A bits are inputs at the levels given.

namespace hombre {

class Cia {
public:
    static constexpr u32 kRegisterMask = 0xF;

    static constexpr u32 PRA = 0x0;
    static constexpr u32 TODLO = 0x8;
    static constexpr u32 TODMID = 0x9;
    static constexpr u32 TODHI = 0xA;
    static constexpr u32 ICR = 0xD;
    static constexpr u32 CRB = 0xF;

    static constexpr u8 kCrbAlarm = 0x80;
    static constexpr u8 kSetClear = 0x80;
    static constexpr u8 kIcrMask = 0x1F;

    void reset(u32 tod_tick_us, u8 input_mask, u8 input_levels);
    u8 read(u32 reg, u64 now_us);
    void write(u32 reg, u8 value, u64 now_us);

private:
    u32 rate_count(u64 now_us);
    u32 live_tod(u64 now_us);
    u8 read_pra();
    u8 read_tod(u32 reg, u64 now_us);
    void write_tod(u32 reg, u8 value, u64 now_us);
    void write_icr(u8 value);

    Relaxed<u32> tod_tick_us_;
    Relaxed<u8> input_mask_;
    Relaxed<u8> input_levels_;
    Relaxed<u8> shadow_[16];
    Relaxed<u32> tod_offset_;
    Relaxed<u8> tod_stopped_;
    Relaxed<u32> tod_stopped_value_;
    Relaxed<u8> tod_latched_;
    Relaxed<u32> tod_latched_value_;
    Relaxed<u8> alarm_[3];
    Relaxed<u8> interrupt_mask_;
};

}
