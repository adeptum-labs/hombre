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

#include "rom_image.hpp"

#include "address_map.hpp"

namespace hombre {

namespace {

constexpr u32 kLibIdString = 24;  // in a library node
constexpr u32 kIdStringAt = 0x30;
constexpr u32 kMaxIdString = 64;

}

bool install_rom_image(m68k::GuestMemory& mem, u32 exec_base, u16 version, u16 revision) {
    const u32 rom = kRomStart;
    if (!mem.range_ok(rom, 0x100) || !mem.range_ok(exec_base + kLibIdString, 4)) {
        return false;
    }
    u32 old = 0;
    mem.read32(exec_base + kLibIdString, old);
    // The header of a 512 KiB ROM: its tag ($1111 is a 256 KiB one), a jump,
    // the version and revision.
    mem.write16(rom + 0, 0x1114);
    mem.write16(rom + 2, 0x4EF9);
    mem.write32(rom + 4, rom + 0x10);
    mem.write32(rom + 8, 0);
    mem.write16(rom + 12, version);
    mem.write16(rom + 14, revision);
    mem.write16(rom + 20, version);
    mem.write16(rom + 22, revision);
    u32 length = 0;
    for (; length + 1 < kMaxIdString; ++length) {
        u8 c = 0;
        if (old == 0 || !mem.range_ok(old + length, 1)) {
            break;
        }
        c = mem.base[old + length];
        if (c == 0) {
            break;
        }
        mem.base[rom + kIdStringAt + length] = c;
    }
    mem.base[rom + kIdStringAt + length] = 0;
    mem.write32(exec_base + kLibIdString, rom + kIdStringAt);
    return true;
}

}
