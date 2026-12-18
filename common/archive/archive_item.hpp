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

#include "../dos_date.hpp"
#include "../nothrow_array.hpp"
#include "../types.hpp"

namespace hombre {

enum class ArchiveFormat : u8 { None, Lha, Lzx };

inline constexpr u32 kNoStream = ~u32{0};

struct ArchiveItem {
    u32 path_offset = 0, path_length = 0;
    u32 note_offset = 0, note_length = 0;
    u32 size = 0;
    u32 protection = 0;
    DosStamp date{};
    u32 stream = kNoStream;
    u32 stream_offset = 0;
    u32 crc = 0;
    bool directory = false;
};

struct ArchiveStream {
    u64 data_offset = 0;
    u64 packed_size = 0;
    u32 size = 0;
    u8 pack_mode = 0;
    char method[6]{};
};

enum class ArchiveError : u8 { None, NotArchive, Damaged, NoMemory, Source };

struct ArchiveIndex {
    ArchiveFormat format = ArchiveFormat::None;
    NothrowArray<ArchiveItem> items;
    NothrowArray<ArchiveStream> streams;
    NothrowArray<char> names;
    u32 damaged_after = 0;
    bool damaged = false;
    u32 too_large = 0;
};

inline const char* path_of(const ArchiveIndex& index, const ArchiveItem& item) {
    return index.names.empty() ? "" : index.names.begin() + item.path_offset;
}

inline const char* note_of(const ArchiveIndex& index, const ArchiveItem& item) {
    return index.names.empty() ? "" : index.names.begin() + item.note_offset;
}

}
