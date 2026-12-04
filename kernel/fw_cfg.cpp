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

#include "fw_cfg.hpp"

#include "../common/fw_cfg_dir.hpp"
#include "../common/port_io.hpp"

namespace hombre {

namespace {

constexpr u16 kSelectorPort = 0x510;
constexpr u16 kDataPort = 0x511;
constexpr u16 kSignatureSelector = 0;
constexpr u16 kDirectorySelector = 0x19;
constexpr u32 kReadableDirectoryBytes = 16 * 1024;

constinit u8 directory[kReadableDirectoryBytes]{};

void select(u16 selector) {
    outw(kSelectorPort, selector);
}

u8 data() {
    return inb(kDataPort);
}

void read_bytes(u8* out, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        out[i] = data();
    }
}

u32 read_be32() {
    u32 value = 0;
    for (u32 i = 0; i < 4; ++i) {
        value = (value << 8) | data();
    }
    return value;
}

void write_be32(u8* bytes, u32 value) {
    bytes[0] = static_cast<u8>(value >> 24);
    bytes[1] = static_cast<u8>(value >> 16);
    bytes[2] = static_cast<u8>(value >> 8);
    bytes[3] = static_cast<u8>(value);
}

// The signature is the first thing an fw_cfg answers; a machine without one
// reads something else, often all ones.
bool qemu_fw_cfg() {
    select(kSignatureSelector);
    return data() == 'Q' && data() == 'E' && data() == 'M' && data() == 'U';
}

}

bool fw_cfg_file(const char* name, u8* out, u32 capacity, u32& bytes) {
    bytes = 0;
    if (name == nullptr || out == nullptr || !qemu_fw_cfg()) {
        return false;
    }
    // The directory is a big-endian count of entries, which follow it.
    select(kDirectorySelector);
    const u32 count = read_be32();
    if (count > (kReadableDirectoryBytes - 4) / fw_cfg::kEntryBytes) {
        return false;
    }
    write_be32(directory, count);
    read_bytes(directory + 4, count * fw_cfg::kEntryBytes);
    fw_cfg::FileEntry entry{};
    if (!fw_cfg::find_file(directory, 4 + count * fw_cfg::kEntryBytes, name, entry) ||
        entry.size > capacity) {
        return false;
    }
    select(entry.select);
    read_bytes(out, entry.size);
    bytes = entry.size;
    return true;
}

}
