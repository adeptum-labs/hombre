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

#include "amiga_hardware.hpp"

namespace hombre {

namespace {

constexpr u32 kCiaEnd = 0xC00000;
constexpr u32 kCustomStart = 0xDFF000;
constexpr u32 kCustomEnd = 0xE00000;

bool is_cia(u32 addr) {
    return addr >= kHardwareStart && addr < kCiaEnd;
}

bool is_custom(u32 addr) {
    return addr >= kCustomStart && addr < kCustomEnd;
}

// The register number is in address bits 8 to 11. CIA-A answers odd bytes
// with bit 12 clear and CIA-B even bytes with bit 13 clear, so a big-endian
// word carries CIA-B in its high byte and CIA-A in its low one.
u32 cia_register(u32 addr) {
    return (addr >> 8) & 0xF;
}

bool selects_cia_a(u32 addr) {
    return (addr & 1) != 0 && (addr & 0x1000) == 0;
}

bool selects_cia_b(u32 addr) {
    return (addr & 1) == 0 && (addr & 0x2000) == 0;
}

}

void AmigaHardware::init(ClockFn clock, void* ctx) {
    clock_ = clock;
    clock_ctx_ = ctx;
    custom_.reset();
    cia_a_.reset(CiaId::A);
    cia_b_.reset(CiaId::B);
}

u32 AmigaHardware::read(u32 addr, u32 size) {
    const u64 now_us = clock_(clock_ctx_);
    if (size == 4) {
        return (read_word(addr, now_us) << 16) | read_word(addr + 2, now_us);
    }
    if (size == 2) {
        return read_word(addr, now_us);
    }
    return read_byte(addr, now_us);
}

void AmigaHardware::write(u32 addr, u32 size, u32 value) {
    const u64 now_us = clock_(clock_ctx_);
    if (size == 4) {
        write_word(addr, static_cast<u16>(value >> 16), now_us);
        write_word(addr + 2, static_cast<u16>(value & 0xFFFF), now_us);
        return;
    }
    if (size == 2) {
        write_word(addr, static_cast<u16>(value & 0xFFFF), now_us);
        return;
    }
    write_byte(addr, static_cast<u8>(value & 0xFF), now_us);
}

u32 AmigaHardware::read_byte(u32 addr, u64 now_us) {
    if (is_cia(addr)) {
        if (selects_cia_a(addr)) {
            return cia_a_.read(cia_register(addr), now_us);
        }
        if (selects_cia_b(addr)) {
            return cia_b_.read(cia_register(addr), now_us);
        }
        return 0;
    }
    if (is_custom(addr)) {
        const u16 word = custom_.read_word(addr & 0x1FE, now_us);
        return static_cast<u32>((addr & 1) != 0 ? (word & 0xFF) : (word >> 8));
    }
    return 0;
}

u32 AmigaHardware::read_word(u32 addr, u64 now_us) {
    if (is_custom(addr)) {
        return custom_.read_word(addr & 0x1FE, now_us);
    }
    return (read_byte(addr, now_us) << 8) | read_byte(addr + 1, now_us);
}

void AmigaHardware::write_byte(u32 addr, u8 value, u64 now_us) {
    if (is_cia(addr)) {
        if (selects_cia_a(addr)) {
            cia_a_.write(cia_register(addr), value, now_us);
        } else if (selects_cia_b(addr)) {
            cia_b_.write(cia_register(addr), value, now_us);
        }
        return;
    }
    if (is_custom(addr)) {
        custom_.write_word(addr & 0x1FE, static_cast<u16>(value) | (static_cast<u16>(value) << 8));
    }
}

void AmigaHardware::write_word(u32 addr, u16 value, u64 now_us) {
    if (is_custom(addr)) {
        custom_.write_word(addr & 0x1FE, value);
        return;
    }
    write_byte(addr, static_cast<u8>(value >> 8), now_us);
    write_byte(addr + 1, static_cast<u8>(value & 0xFF), now_us);
}

}
