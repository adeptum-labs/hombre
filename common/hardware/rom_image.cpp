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

// The handlers fit between the system handler at 0x80 and the header's end.
constexpr u32 kRomImageBytes = 0x100;

constexpr u16 kMoveWordImmediate = 0x33FC;   // MOVE.W #imm,(xxx).L
constexpr u16 kMoveByteToD0 = 0x1039;        // MOVE.B (xxx).L,D0
constexpr u16 kRte = 0x4E73;
constexpr u32 kIntreq = 0x00DFF09C;
constexpr u32 kAutovectors = 0x60;
constexpr u32 kFirstVector = 0x08;
constexpr u32 kLastVector = 0xBC;

// What an autovector's stub acknowledges: the INTREQ bits of its level, and
// the CIA ICR whose read takes the request back for levels 2 and 6.
struct AutovectorHandler {
    u16 ack;
    u32 cia_icr;
};

constexpr AutovectorHandler kAutovectorHandlers[] = {
    {0x0007, 0}, {0x0008, 0x00BFED01}, {0x0070, 0}, {0x0780, 0},
    {0x1800, 0}, {0x2000, 0x00BFDD00}, {0, 0},
};

}

bool install_system_vectors(m68k::GuestMemory& mem) {
    if (!mem.range_ok(kRomStart, kRomImageBytes) ||
        !mem.range_ok(kFirstVector, kLastVector + 4 - kFirstVector)) {
        return false;
    }
    bool ok = mem.write16(kSystemHandler, kRte);
    u32 at = kSystemHandler + 2;
    for (u32 level = 1; level <= 7; ++level) {
        const AutovectorHandler& handler = kAutovectorHandlers[level - 1];
        const u32 stub = at;
        if (handler.ack != 0) {
            ok = mem.write16(at, kMoveWordImmediate) && ok;
            ok = mem.write16(at + 2, handler.ack) && ok;
            ok = mem.write32(at + 4, kIntreq) && ok;
            at += 8;
        }
        if (handler.cia_icr != 0) {
            ok = mem.write16(at, kMoveByteToD0) && ok;
            ok = mem.write32(at + 2, handler.cia_icr) && ok;
            at += 6;
        }
        ok = mem.write16(at, kRte) && ok;
        at += 2;
        ok = mem.write32(kAutovectors + level * 4, stub) && ok;
    }
    for (u32 vector = kFirstVector; vector <= kLastVector; vector += 4) {
        if (vector >= kAutovectors + 4 && vector <= kAutovectors + 7 * 4) {
            continue;
        }
        ok = mem.write32(vector, kSystemHandler) && ok;
    }
    return ok;
}

bool install_rom_image(m68k::GuestMemory& mem, u32 exec_base, u16 version, u16 revision) {
    const u32 rom = kRomStart;
    if (!mem.range_ok(rom, kRomImageBytes) || !mem.range_ok(exec_base + kLibIdString, 4)) {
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
