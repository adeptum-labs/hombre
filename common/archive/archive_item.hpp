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
#include "archive_source.hpp"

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

// The input of one open LHA decoder, held by the LhaStream that opened it.
// Its address is handed to the decoder, so it must not move while the decoder
// lives.
struct LhaCursor {
    ArchiveSource* source = nullptr;
    u64 end = 0;               // end of the packed range in the source
    u64 consumed = 0;          // source offset of the next byte not yet handed to lhasa
    u8* buffer = nullptr;      // one input chunk, owned by the live decoder
    u32 buffer_pos = 0, buffer_len = 0;
    ArchiveSource::Status failure = ArchiveSource::Status::Ok;   // first source failure
};

struct ArchiveStream {
    u64 data_offset = 0;
    u64 packed_size = 0;
    u32 size = 0;
    u8 pack_mode = 0;
    char method[6]{};
    ArchiveSource* source = nullptr;   // where the packed bytes lie; set by the parser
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
