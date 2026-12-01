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

#include "chipset.hpp"

namespace hombre {

namespace {

constexpr u32 kAllTodBits = 0xFFFFFF;

u8 load8(u8& value) {
    return __atomic_load_n(&value, __ATOMIC_RELAXED);
}

void store8(u8& value, u8 written) {
    __atomic_store_n(&value, written, __ATOMIC_RELAXED);
}

u32 load32(u32& value) {
    return __atomic_load_n(&value, __ATOMIC_RELAXED);
}

void store32(u32& value, u32 written) {
    __atomic_store_n(&value, written, __ATOMIC_RELAXED);
}

}

void Cia::reset(CiaId id) {
    store8(is_a_, static_cast<u8>(id == CiaId::A ? 1 : 0));
    for (u32 reg = 0; reg < 16; ++reg) {
        store8(shadow_[reg], 0);
    }
    store32(tod_offset_, 0);
    store8(tod_stopped_, 0);
    store32(tod_stopped_value_, 0);
    store8(tod_latched_, 0);
    store32(tod_latched_value_, 0);
    for (u32 byte = 0; byte < 3; ++byte) {
        store8(alarm_[byte], 0);
    }
}

u32 Cia::rate_count(u64 now_us) {
    const u64 period = load8(is_a_) != 0 ? ChipsetIdentity::kFrameUs : ChipsetIdentity::kLineUs;
    return static_cast<u32>((now_us / period) & kAllTodBits);
}

u32 Cia::live_tod(u64 now_us) {
    if (load8(tod_stopped_) != 0) {
        return load32(tod_stopped_value_) & kAllTodBits;
    }
    return (rate_count(now_us) + load32(tod_offset_)) & kAllTodBits;
}

u8 Cia::read(u32 reg, u64 now_us) {
    reg &= 0xF;
    if (reg >= 8 && reg <= 10) {
        return read_tod(reg, now_us);
    }
    if (reg == 0 && load8(is_a_) != 0) {
        return static_cast<u8>(0xFC | (load8(shadow_[0]) & 0x03));
    }
    // TODO: count the timers
    return load8(shadow_[reg]);
}

u8 Cia::read_tod(u32 reg, u64 now_us) {
    // The high byte read takes the whole value; registers 8, 9 and 10 report
    // it until a read of register 8 releases the latch.
    if (reg == 10 && load8(tod_latched_) == 0) {
        store32(tod_latched_value_, live_tod(now_us));
        store8(tod_latched_, 1);
    }
    const bool latched = load8(tod_latched_) != 0;
    const u32 value = latched ? load32(tod_latched_value_) : live_tod(now_us);
    const u8 byte = static_cast<u8>((value >> ((reg - 8) * 8)) & 0xFF);
    if (latched && reg == 8) {
        store8(tod_latched_, 0);
    }
    return byte;
}

void Cia::write(u32 reg, u8 value, u64 now_us) {
    reg &= 0xF;
    if (reg >= 8 && reg <= 10) {
        write_tod(reg, value, now_us);
        return;
    }
    store8(shadow_[reg], value);
}

void Cia::write_tod(u32 reg, u8 value, u64 now_us) {
    if ((load8(shadow_[15]) & 0x80) != 0) {
        store8(alarm_[reg - 8], value);
        return;
    }
    const u32 shift = (reg - 8) * 8;
    const u32 mask = u32{0xFF} << shift;
    const u32 insert = static_cast<u32>(value) << shift;
    const bool stopped = load8(tod_stopped_) != 0;
    // A stopped counter keeps its frozen value, a running one its present value.
    const u32 base = stopped ? load32(tod_stopped_value_) : live_tod(now_us);
    const u32 updated = (base & ~mask) | (insert & mask);
    if (reg == 10) {
        store32(tod_stopped_value_, updated & kAllTodBits);
        store8(tod_stopped_, 1);
        return;
    }
    if (reg == 9 && stopped) {
        store32(tod_stopped_value_, updated & kAllTodBits);
        return;
    }
    // Register 8 restarts a stopped counter, and a write of 8 or 9 keeps a
    // running one going from the value it now holds.
    store32(tod_offset_, (updated - rate_count(now_us)) & kAllTodBits);
    store8(tod_stopped_, 0);
}

}
