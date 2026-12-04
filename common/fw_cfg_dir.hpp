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

#include "types.hpp"

// QEMU's fw_cfg file directory: a big-endian count of 64-byte entries, each
// of them a file's big-endian size, the selector that reads it, two bytes
// the machine keeps and a 56-byte name padded with zeroes.

namespace hombre::fw_cfg {

struct FileEntry {
    u16 select;
    u32 size;
};

inline constexpr u32 kEntryBytes = 64;
inline constexpr u32 kNameBytes = 56;
inline constexpr u32 kNameAt = 8;

constexpr u32 read_be32(const u8* bytes) {
    return (u32{bytes[0]} << 24) | (u32{bytes[1]} << 16) | (u32{bytes[2]} << 8) | bytes[3];
}

// Finds the entry of name in a directory of bytes. False when the count
// promises more entries than bytes holds, or no entry has that name.
constexpr bool find_file(const u8* directory, u32 bytes, const char* name, FileEntry& out) {
    if (bytes < 4) {
        return false;
    }
    const u32 count = read_be32(directory);
    if (count > (bytes - 4) / kEntryBytes) {
        return false;
    }
    for (u32 i = 0; i < count; ++i) {
        const u8* const entry = directory + 4 + i * kEntryBytes;
        u32 at = 0;
        while (at < kNameBytes && static_cast<char>(entry[kNameAt + at]) == name[at]) {
            if (name[at] == '\0') {
                out.size = read_be32(entry);
                out.select = static_cast<u16>((u16{entry[4]} << 8) | entry[5]);
                return true;
            }
            ++at;
        }
    }
    return false;
}

}
