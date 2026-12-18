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

#include "lzx_header.hpp"

#include "../crc32.hpp"

namespace hombre {

namespace {

u32 read32(const u8* p) {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24);
}

u32 read32be(const u8* p) {
    return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) |
           (static_cast<u32>(p[2]) << 8) | static_cast<u32>(p[3]);
}

bool append_raw(NothrowArray<char>& out, const u8* src, u32 n) {
    if (n == 0) {
        return true;
    }
    const u32 old = out.size();
    if (old > 0xFFFFFFFFu - n || !out.resize(old + n, 0)) {
        return false;
    }
    for (u32 i = 0; i < n; ++i) {
        out[old + i] = static_cast<char>(src[i]);
    }
    return true;
}

ArchiveError damaged_after(ArchiveIndex& out, u32 entries) {
    if (entries == 0) {
        return ArchiveError::Damaged;
    }
    out.format = ArchiveFormat::Lzx;
    out.damaged = true;
    out.damaged_after = entries;
    return ArchiveError::None;
}

ArchiveError source_failed(ArchiveIndex& out, u32 entries) {
    if (entries == 0) {
        return ArchiveError::Source;
    }
    out.format = ArchiveFormat::Lzx;
    out.damaged = true;
    out.damaged_after = entries;
    return ArchiveError::None;
}

constexpr u32 kHeaderBytes = 31;
constexpr u32 kMaxName = 255;
constexpr u32 kMaxComment = 255;
constexpr u32 kProbeBytes = kHeaderBytes + kMaxName + kMaxComment;
// Items of an open merged group carry this until the closing entry's stream exists.
constexpr u32 kPendingStream = 0xFFFFFFFEu;

}  // namespace

ArchiveError lzx_parse(ArchiveSource& source, const DosStamp& fallback_date, ArchiveIndex& out) {
    out.format = ArchiveFormat::None;
    out.items.clear();
    out.streams.clear();
    out.names.clear();
    out.damaged_after = 0;
    out.damaged = false;
    out.too_large = 0;

    const u64 source_size = source.size();
    if (source_size < 10) {
        return ArchiveError::NotArchive;
    }
    u8 info[10]{};
    if (source.read(0, info, 10) != ArchiveSource::Status::Ok) {
        return ArchiveError::Source;
    }
    if (info[0] != 'L' || info[1] != 'Z' || info[2] != 'X' || info[3] != 0) {
        return ArchiveError::NotArchive;
    }

    bool group_open = false;
    u32 group_first = 0;
    u32 group_total = 0;
    u32 group_names = 0;

    auto rollback_group = [&]() {
        if (group_open) {
            while (out.items.size() > group_first) {
                out.items.pop_back();
            }
            out.names.resize(group_names, 0);
            group_open = false;
            group_total = 0;
        }
    };
    auto damage = [&]() -> ArchiveError {
        rollback_group();
        return damaged_after(out, out.items.size());
    };
    auto source_error = [&]() -> ArchiveError {
        rollback_group();
        return source_failed(out, out.items.size());
    };

    u64 pos = 10;
    while (pos < source_size) {
        const u64 remaining = source_size - pos;
        u8 probe[kProbeBytes];
        const u32 want =
            remaining < kProbeBytes ? static_cast<u32>(remaining) : kProbeBytes;
        if (source.read(pos, probe, want) != ArchiveSource::Status::Ok) {
            return source_error();
        }
        if (want < kHeaderBytes) {
            return damage();
        }
        const u32 name_len = probe[30];
        const u32 comment_len = probe[14];
        const u32 total = kHeaderBytes + name_len + comment_len;
        if (static_cast<u64>(total) > remaining) {
            return damage();
        }

        const u32 stored_header_crc = read32(probe + 26);
        probe[26] = 0;
        probe[27] = 0;
        probe[28] = 0;
        probe[29] = 0;
        u32 header_crc = crc32_update(0xFFFFFFFFu, probe, kHeaderBytes);
        header_crc = crc32_update(header_crc, probe + kHeaderBytes, name_len);
        header_crc = crc32_update(header_crc, probe + kHeaderBytes + name_len, comment_len);
        header_crc ^= 0xFFFFFFFFu;
        if (header_crc != stored_header_crc) {
            return damage();
        }

        const u8* name = probe + kHeaderBytes;
        const u8* comment = name + name_len;
        const u8 attr = probe[0];
        const u32 orig_size = read32(probe + 2);
        const u32 packed_size = read32(probe + 6);
        const u8 pack_mode = probe[11];
        const bool merged = (probe[12] & 1u) != 0;
        const u32 date_word = read32be(probe + 18);
        const u32 data_crc = read32(probe + 22);

        const u64 data_offset = pos + total;
        if (static_cast<u64>(packed_size) > source_size - data_offset) {
            return damage();
        }

        const bool has_data = packed_size != 0;
        if (!has_data && !merged && orig_size != 0) {
            return damage();
        }
        const u32 base_total = group_open ? group_total : 0;
        if ((has_data || merged) && base_total > 0xFFFFFFFFu - orig_size) {
            return damage();
        }

        const u32 names_before = out.names.size();
        const u32 path_offset = names_before;
        if (!append_raw(out.names, name, name_len)) {
            return ArchiveError::NoMemory;
        }
        const u32 note_offset = out.names.size();
        if (!append_raw(out.names, comment, comment_len)) {
            return ArchiveError::NoMemory;
        }

        ArchiveItem item{};
        item.path_offset = path_offset;
        item.path_length = name_len;
        item.note_offset = note_offset;
        item.note_length = comment_len;
        item.size = orig_size;
        item.protection = lzx_protection(attr);
        item.date = lzx_date(date_word, fallback_date);
        item.stream = kNoStream;
        item.stream_offset = 0;
        item.crc = data_crc;
        item.directory = name_len > 0 && name[name_len - 1] == '/';

        const u32 item_index = out.items.size();
        if (has_data) {
            item.stream = kPendingStream;
            item.stream_offset = base_total;
            if (!out.items.push_back(item)) {
                return ArchiveError::NoMemory;
            }
            ArchiveStream stream{};
            stream.data_offset = data_offset;
            stream.packed_size = packed_size;
            stream.size = base_total + orig_size;
            stream.pack_mode = pack_mode;
            const u32 stream_index = out.streams.size();
            if (!out.streams.push_back(stream)) {
                return ArchiveError::NoMemory;
            }
            const u32 first_item = group_open ? group_first : item_index;
            for (u32 i = first_item; i <= item_index; ++i) {
                if (out.items[i].stream == kPendingStream) {
                    out.items[i].stream = stream_index;
                }
            }
            group_open = false;
            group_total = 0;
        } else if (merged) {
            if (!group_open) {
                group_open = true;
                group_first = item_index;
                group_names = names_before;
            }
            group_total = base_total;
            item.stream = kPendingStream;
            item.stream_offset = base_total;
            if (!out.items.push_back(item)) {
                return ArchiveError::NoMemory;
            }
            group_total += orig_size;
        } else {
            if (!out.items.push_back(item)) {
                return ArchiveError::NoMemory;
            }
        }
        pos = data_offset + packed_size;
    }
    if (group_open) {
        rollback_group();
        return damaged_after(out, out.items.size());
    }
    out.format = ArchiveFormat::Lzx;
    return ArchiveError::None;
}

u32 lzx_protection(u8 attribute) {
    const u32 b = attribute;
    const u32 r = (b & 0x01u) == 0 ? 1u : 0u;
    const u32 w = (b & 0x02u) == 0 ? 1u : 0u;
    const u32 d = (b & 0x04u) == 0 ? 1u : 0u;
    const u32 e = (b & 0x08u) == 0 ? 1u : 0u;
    const u32 a = (b >> 4) & 1u;
    const u32 h = (b >> 5) & 1u;
    const u32 s = (b >> 6) & 1u;
    const u32 p = (b >> 7) & 1u;
    return (r << 3) | (w << 2) | (e << 1) | d | (a << 4) | (p << 5) | (s << 6) | (h << 7);
}

DosStamp lzx_date(u32 packed, const DosStamp& fallback) {
    const u32 day = packed >> 27;
    const u32 month = ((packed >> 23) & 0x0Fu) + 1u;
    const u32 year_code = (packed >> 17) & 0x3Fu;
    const u32 hour = (packed >> 12) & 0x1Fu;
    const u32 minute = (packed >> 6) & 0x3Fu;
    const u32 second = packed & 0x3Fu;
    u32 year = 0;
    if (year_code >= 8u && year_code <= 29u) {
        year = year_code + 1970u;
    } else if (year_code >= 58u) {
        year = year_code + 1942u;
    } else if (year_code >= 30u) {
        year = year_code + 1976u;
    } else {
        year = year_code + 2034u;
    }
    if (day < 1u || month > 12u || hour > 23u || minute > 59u || second > 59u ||
        day > detail::days_in_month(year, month)) {
        return fallback;
    }
    return dos_stamp_from_civil(CivilTime{year, month, day, hour, minute, second});
}

}
