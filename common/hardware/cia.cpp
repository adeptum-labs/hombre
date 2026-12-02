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

#include "cia.hpp"

namespace hombre {

namespace {

constexpr u32 kAllTodBits = 0xFFFFFF;
constexpr u32 kBitsPerByte = 8;

}

void Cia::reset(u8 input_mask, u8 input_levels) {
    input_mask_.store(input_mask);
    input_levels_.store(input_levels);
    for (u32 reg = 0; reg < 16; ++reg) {
        shadow_[reg].store(0);
    }
    tod_offset_.store(0);
    tod_stopped_.store(0);
    tod_stopped_value_.store(0);
    tod_latched_.store(0);
    tod_latched_value_.store(0);
    for (u32 byte = 0; byte < 3; ++byte) {
        alarm_[byte].store(0);
    }
    interrupt_mask_.store(0);
}

u32 Cia::rate_count(u64 pulses) {
    return static_cast<u32>(pulses & kAllTodBits);
}

u32 Cia::live_tod(u64 pulses) {
    if (tod_stopped_.load() != 0) {
        return tod_stopped_value_.load() & kAllTodBits;
    }
    return (rate_count(pulses) + tod_offset_.load()) & kAllTodBits;
}

u8 Cia::read_pra() {
    const u8 mask = input_mask_.load();
    return static_cast<u8>((shadow_[PRA].load() & ~mask) | (input_levels_.load() & mask));
}

void Cia::set_input(u8 bits, bool high) {
    if (high) {
        input_levels_.fetch_or(bits);
    } else {
        input_levels_.fetch_and(static_cast<u8>(~bits));
    }
}

u8 Cia::read(u32 reg, u64 pulses) {
    reg &= kRegisterMask;
    if (reg >= TODLO && reg <= TODHI) {
        return read_tod(reg, pulses);
    }
    if (reg == PRA) {
        return read_pra();
    }
    if (reg == ICR) {
        return 0;
    }
    // TODO: count the timers
    return shadow_[reg].load();
}

u8 Cia::read_tod(u32 reg, u64 pulses) {
    // The high byte read takes the whole value; the three time of day
    // registers report it until a read of the low byte releases the latch.
    if (reg == TODHI && tod_latched_.load() == 0) {
        tod_latched_value_.store(live_tod(pulses));
        tod_latched_.store(1);
    }
    const bool latched = tod_latched_.load() != 0;
    const u32 value = latched ? tod_latched_value_.load() : live_tod(pulses);
    const u8 byte = static_cast<u8>((value >> ((reg - TODLO) * kBitsPerByte)) & 0xFF);
    if (latched && reg == TODLO) {
        tod_latched_.store(0);
    }
    return byte;
}

void Cia::write(u32 reg, u8 value, u64 pulses) {
    reg &= kRegisterMask;
    if (reg >= TODLO && reg <= TODHI) {
        write_tod(reg, value, pulses);
        return;
    }
    if (reg == ICR) {
        write_icr(value);
        return;
    }
    shadow_[reg].store(value);
}

void Cia::write_icr(u8 value) {
    const u8 bits = value & kIcrMask;
    if ((value & kSetClear) != 0) {
        interrupt_mask_.fetch_or(bits);
    } else {
        interrupt_mask_.fetch_and(static_cast<u8>(~bits));
    }
}

void Cia::write_tod(u32 reg, u8 value, u64 pulses) {
    if ((shadow_[CRB].load() & kCrbAlarm) != 0) {
        alarm_[reg - TODLO].store(value);
        return;
    }
    const u32 shift = (reg - TODLO) * kBitsPerByte;
    const u32 mask = u32{0xFF} << shift;
    const u32 insert = static_cast<u32>(value) << shift;
    const bool stopped = tod_stopped_.load() != 0;
    // A stopped counter keeps its frozen value, a running one its present value.
    const u32 base = stopped ? tod_stopped_value_.load() : live_tod(pulses);
    const u32 updated = (base & ~mask) | (insert & mask);
    if (reg == TODHI) {
        tod_stopped_value_.store(updated & kAllTodBits);
        tod_stopped_.store(1);
        return;
    }
    if (reg == TODMID && stopped) {
        tod_stopped_value_.store(updated & kAllTodBits);
        return;
    }
    // The low byte restarts a stopped counter, and a write of the low or middle
    // byte keeps a running one going from the value it now holds.
    tod_offset_.store((updated - rate_count(pulses)) & kAllTodBits);
    tod_stopped_.store(0);
}

}
