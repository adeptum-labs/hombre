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

#include "lha_header.hpp"

namespace hombre {

namespace {

u16 read16(const u8* p) {
    return static_cast<u16>(p[0]) | static_cast<u16>(static_cast<u16>(p[1]) << 8);
}

u32 read32(const u8* p) {
    return static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) | (static_cast<u32>(p[3]) << 24);
}

u64 read64(const u8* p) {
    return static_cast<u64>(read32(p)) | (static_cast<u64>(read32(p + 4)) << 32);
}

u16 crc16_arc(const u8* data, usize n) {
    u16 crc = 0;
    for (usize i = 0; i < n; ++i) {
        crc ^= data[i];
        for (u8 bit = 0; bit < 8; ++bit) {
            crc = (crc & 1u) != 0u ? static_cast<u16>((crc >> 1) ^ 0xA001u)
                                   : static_cast<u16>(crc >> 1);
        }
    }
    return crc;
}

bool looks_like_method(const u8* p) {
    if (p[2] != '-' || p[6] != '-') {
        return false;
    }
    return p[3] == 'l' || (p[3] == 'p' && p[4] == 'm');
}

DosStamp stamp_from_unix(u64 secs) {
    const u64 days = secs / 86400;
    if (days < static_cast<u64>(detail::kAmigaEpochDays)) {
        return DosStamp{0u, 0u, 0u};
    }
    return DosStamp{static_cast<u32>(days - static_cast<u64>(detail::kAmigaEpochDays)),
                    static_cast<u32>((secs % 86400u) / 60u),
                    static_cast<u32>((secs % 60u) * TICKS_PER_SECOND)};
}

DosStamp stamp_from_filetime(u64 ticks) {
    constexpr u64 kEpochDiff = 11644473600ull;
    const u64 secs = ticks / 10000000ull;
    return stamp_from_unix(secs > kEpochDiff ? secs - kEpochDiff : 0u);
}

DosStamp stamp_from_dos(u16 time, u16 date, const DosStamp& fallback) {
    const u32 hour = time >> 11;
    const u32 minute = (time >> 5) & 0x3fu;
    const u32 second = (time & 0x1fu) * 2u;
    const u32 year = 1980u + (date >> 9);
    const u32 month = (date >> 5) & 0x0fu;
    const u32 day = date & 0x1fu;
    if ((time == 0 && date == 0) || month < 1u || month > 12u || day < 1u ||
        day > detail::days_in_month(year, month) || hour > 23u || minute > 59u ||
        second > 59u) {
        return fallback;
    }
    return dos_stamp_from_civil(CivilTime{year, month, day, hour, minute, second});
}

struct ExtFields {
    bool has_name = false;
    u32 name_off = 0;
    u32 name_len = 0;
    bool has_dir = false;
    u32 dir_off = 0;
    u32 dir_len = 0;
    bool has_note = false;
    u32 note_off = 0;
    u32 note_len = 0;
    bool has_note71 = false;
    u32 note71_off = 0;
    u32 note71_len = 0;
    bool has_attr = false;
    u8 attr_low = 0;
    bool has_sizes = false;
    u64 packed = 0;
    u64 original = 0;
    bool has_unix_time = false;
    u32 unix_time = 0;
    bool has_filetime = false;
    u64 filetime = 0;
    bool has_crc = false;
    u32 crc_off = 0;
    u32 crc_len = 0;
};

void apply_ext(const u8* header, u8 type, u32 data_off, u32 data_len, ExtFields& out) {
    const u8* data = header + data_off;
    switch (type) {
    case 0x00:
        if (data_len >= 2 && !out.has_crc) {
            out.has_crc = true;
            out.crc_off = data_off;
            out.crc_len = data_len;
        }
        break;
    case 0x01:
        out.has_name = true;
        out.name_off = data_off;
        out.name_len = data_len;
        break;
    case 0x02:
        out.has_dir = true;
        out.dir_off = data_off;
        out.dir_len = data_len;
        break;
    case 0x3f:
        out.has_note = true;
        out.note_off = data_off;
        out.note_len = data_len;
        break;
    case 0x40:
        if (data_len >= 1) {
            out.has_attr = true;
            out.attr_low = data[0];
        }
        break;
    case 0x41:
        if (data_len >= 16) {
            out.has_filetime = true;
            out.filetime = read64(data + 8);
        }
        break;
    case 0x42:
        if (data_len >= 16) {
            out.has_sizes = true;
            out.packed = read64(data);
            out.original = read64(data + 8);
        }
        break;
    case 0x54:
        if (data_len >= 4) {
            out.has_unix_time = true;
            out.unix_time = read32(data);
        }
        break;
    case 0x71:
        out.has_note71 = true;
        out.note71_off = data_off;
        out.note71_len = data_len;
        break;
    default:
        break;
    }
}

bool is_separator(u8 c) {
    return c == '\\' || c == '/' || c == 0xFF;
}

bool append_text(NothrowArray<char>& out, const u8* src, u32 n, bool path) {
    if (n == 0) {
        return true;
    }
    const u32 old = out.size();
    if (old > 0xFFFFFFFFu - n || !out.resize(old + n, 0)) {
        return false;
    }
    for (u32 i = 0; i < n; ++i) {
        out[old + i] = path && is_separator(src[i]) ? '/' : static_cast<char>(src[i]);
    }
    return true;
}

ArchiveError damaged_after(ArchiveIndex& out, u32 entries) {
    if (entries == 0) {
        return ArchiveError::Damaged;
    }
    out.format = ArchiveFormat::Lha;
    out.damaged = true;
    out.damaged_after = entries;
    return ArchiveError::None;
}

ArchiveError source_failed(ArchiveIndex& out, u32 entries) {
    if (entries == 0) {
        return ArchiveError::Source;
    }
    out.format = ArchiveFormat::Lha;
    out.damaged = true;
    out.damaged_after = entries;
    return ArchiveError::None;
}

}  // namespace

ArchiveError lha_parse(ArchiveSource& source, const DosStamp& fallback_date, ArchiveIndex& out) {
    out.format = ArchiveFormat::None;
    out.items.clear();
    out.streams.clear();
    out.names.clear();
    out.damaged_after = 0;
    out.damaged = false;
    out.too_large = 0;

    const u64 source_size = source.size();
    if (source_size == 0) {
        return ArchiveError::NotArchive;
    }

    NothrowArray<u8> header;
    u64 pos = 0;
    u32 entries = 0;

    while (pos < source_size) {
        const u64 remaining = source_size - pos;
        u8 probe[32]{};
        const u32 probe_n = remaining < 32 ? static_cast<u32>(remaining) : 32;
        if (source.read(pos, probe, probe_n) != ArchiveSource::Status::Ok) {
            return source_failed(out, entries);
        }
        if (probe[0] == 0) {
            out.format = ArchiveFormat::Lha;
            return ArchiveError::None;
        }

        const bool method_ok = probe_n >= 7 && looks_like_method(probe);
        if (probe_n < 21) {
            if (entries == 0 && !method_ok) {
                return ArchiveError::NotArchive;
            }
            return damaged_after(out, entries);
        }

        const u8 level = probe[20];
        bool structural = false;
        if (level <= 1) {
            structural = probe[0] >= 22 && static_cast<u32>(probe[0]) + 2 <= probe_n &&
                         (probe[2] == '-' || probe[6] == '-');
        } else if (level == 2) {
            structural = read16(probe) >= 26;
        } else if (level == 3) {
            structural = read16(probe) == 4;
        }
        if (!method_ok && !(level <= 3 && structural)) {
            if (entries == 0) {
                return ArchiveError::NotArchive;
            }
            return damaged_after(out, entries);
        }
        if (!method_ok || level > 3) {
            return damaged_after(out, entries);
        }

        u32 base_size = 0;
        if (level <= 1) {
            const u32 hsize = probe[0];
            if (hsize < 22) {
                return damaged_after(out, entries);
            }
            base_size = hsize + 2;
        } else if (level == 2) {
            base_size = read16(probe);
            if (base_size < 26) {
                return damaged_after(out, entries);
            }
        } else {
            if (read16(probe) != 4 || probe_n < 32) {
                return damaged_after(out, entries);
            }
            base_size = read32(probe + 24);
            if (base_size < 32) {
                return damaged_after(out, entries);
            }
        }
        if (base_size > remaining) {
            return damaged_after(out, entries);
        }

        header.clear();
        if (!header.resize(base_size, 0)) {
            return ArchiveError::NoMemory;
        }
        const u32 from_probe = probe_n < base_size ? probe_n : base_size;
        for (u32 i = 0; i < from_probe; ++i) {
            header[i] = probe[i];
        }
        if (base_size > from_probe) {
            if (source.read(pos + from_probe, header.begin() + from_probe,
                            base_size - from_probe) != ArchiveSource::Status::Ok) {
                return source_failed(out, entries);
            }
        }
        if (level <= 1) {
            u32 sum = 0;
            for (u32 i = 2; i < base_size; ++i) {
                sum += header[i];
            }
            if (static_cast<u8>(sum) != header[1]) {
                return damaged_after(out, entries);
            }
        }

        const u8* base = header.begin();
        char method[5]{};
        for (u32 i = 0; i < 5; ++i) {
            method[i] = static_cast<char>(base[2 + i]);
        }
        const u32 packed_field = read32(base + 7);
        const u32 orig_field = read32(base + 11);
        const u16 dos_time = read16(base + 15);
        const u16 dos_date = read16(base + 17);
        const u32 unix_time = read32(base + 15);
        const u8 attr_byte = base[19];
        u32 field_name_len = 0;
        u16 crc_data = 0;
        u8 os_id = 'A';
        if (level <= 1) {
            field_name_len = base[21];
            const u32 need = (level == 0 ? 24u : 27u) + field_name_len;
            if (base_size < need) {
                return damaged_after(out, entries);
            }
            crc_data = read16(base + 22 + field_name_len);
            if (level == 1) {
                os_id = base[24 + field_name_len];
            }
        } else {
            crc_data = read16(base + 21);
            os_id = base[23];
        }

        ExtFields ext{};
        u64 packed_len = 0;
        u64 orig_size = orig_field;
        u64 data_offset = 0;
        u64 next_pos = 0;

        if (level == 0) {
            packed_len = packed_field;
            data_offset = pos + base_size;
            if (packed_len > source_size - data_offset) {
                return damaged_after(out, entries);
            }
            next_pos = data_offset + packed_len;
        } else if (level == 1) {
            u32 ext_size = read16(base + 25 + field_name_len);
            while (ext_size != 0) {
                const u32 old_size = header.size();
                // The extensions are part of the packed size the header
                // states, so they cannot run on past it.
                if (ext_size < 3 || old_size > 0xFFFFFFFFu - ext_size ||
                    old_size > remaining || ext_size > remaining - old_size ||
                    u64(old_size - base_size) + ext_size > packed_field) {
                    return damaged_after(out, entries);
                }
                if (!header.resize(old_size + ext_size, 0)) {
                    return ArchiveError::NoMemory;
                }
                if (source.read(pos + old_size, header.begin() + old_size, ext_size) !=
                    ArchiveSource::Status::Ok) {
                    return source_failed(out, entries);
                }
                const u8* ext_ptr = header.begin() + old_size;
                const u32 next_ext = read16(ext_ptr + ext_size - 2);
                apply_ext(header.begin(), ext_ptr[0], old_size + 1, ext_size - 3, ext);
                ext_size = next_ext;
            }
            const u32 ext_bytes = header.size() - base_size;
            if (packed_field < ext_bytes) {
                return damaged_after(out, entries);
            }
            packed_len = packed_field - ext_bytes;
            if (ext.has_sizes) {
                orig_size = ext.original;
            }
            data_offset = pos + header.size();
            if (packed_len > source_size - data_offset) {
                return damaged_after(out, entries);
            }
            next_pos = data_offset + packed_len;
        } else {
            u32 cursor = level == 2 ? 26u : 32u;
            u32 ext_size = level == 2 ? read16(base + 24) : read32(base + 28);
            const u32 overhead = level == 2 ? 3u : 5u;
            while (ext_size != 0) {
                if (ext_size < overhead || cursor > base_size || ext_size > base_size - cursor) {
                    return damaged_after(out, entries);
                }
                const u8* ext_ptr = base + cursor;
                const u32 next_ext =
                    level == 2 ? read16(ext_ptr + ext_size - 2) : read32(ext_ptr + ext_size - 4);
                apply_ext(base, ext_ptr[0], cursor + 1, ext_size - overhead, ext);
                cursor += ext_size;
                ext_size = next_ext;
            }
            if (!ext.has_crc) {
                return damaged_after(out, entries);
            }
            // The extension holds the CRC first, whatever else follows it.
            const u16 stored = read16(base + ext.crc_off);
            header[ext.crc_off] = 0;
            header[ext.crc_off + 1] = 0;
            if (crc16_arc(header.begin(), base_size) != stored) {
                return damaged_after(out, entries);
            }
            packed_len = ext.has_sizes ? ext.packed : packed_field;
            orig_size = ext.has_sizes ? ext.original : orig_field;
            data_offset = pos + base_size;
            if (packed_len > source_size - data_offset) {
                return damaged_after(out, entries);
            }
            next_pos = data_offset + packed_len;
        }

        if (orig_size > 0xFFFFFFFFull) {
            if (out.too_large != 0xFFFFFFFFu) {
                ++out.too_large;
            }
            ++entries;
            pos = next_pos;
            continue;
        }

        DosStamp date = level <= 1 ? stamp_from_dos(dos_time, dos_date, fallback_date)
                                   : stamp_from_unix(unix_time);
        if (ext.has_unix_time) {
            date = stamp_from_unix(ext.unix_time);
        }
        if (ext.has_filetime) {
            date = stamp_from_filetime(ext.filetime);
        }

        const u32 attr = ext.has_attr ? ext.attr_low : attr_byte;
        u32 protection = 0;
        if (os_id == 'A' || level == 0) {
            protection = attr;
            if (level == 0 && protection == 0x20u) {
                protection = 0;
            }
        } else if ((attr & 1u) != 0u) {
            protection = 0x05u;  // W and D denied
        }

        const u8* hbeg = header.begin();
        const u8* name_ptr = nullptr;
        u32 name_len = 0;
        const u8* note_ptr = nullptr;
        u32 note_len = 0;
        if (level <= 1) {
            const u8* field = hbeg + 22;
            u32 split = 0;
            while (split < field_name_len && field[split] != 0) {
                ++split;
            }
            name_ptr = field;
            name_len = split;
            if (split < field_name_len) {
                note_ptr = field + split + 1;
                note_len = field_name_len - split - 1;
            }
        } else {
            if (ext.has_name) {
                name_ptr = hbeg + ext.name_off;
                name_len = ext.name_len;
            }
            if (ext.has_note) {
                note_ptr = hbeg + ext.note_off;
                note_len = ext.note_len;
            } else if (ext.has_note71) {
                note_ptr = hbeg + ext.note71_off;
                note_len = ext.note71_len;
            }
        }
        if (note_len > 79) {
            note_len = 79;
        }

        const u8* dir_ptr = ext.has_dir ? hbeg + ext.dir_off : nullptr;
        u32 dir_len = ext.has_dir ? ext.dir_len : 0;
        if (dir_len > 0 && is_separator(dir_ptr[dir_len - 1])) {
            --dir_len;
        }

        const bool method_lhd = method[0] == '-' && method[1] == 'l' && method[2] == 'h' &&
                                method[3] == 'd' && method[4] == '-';
        const bool method_lh0 = method[0] == '-' && method[1] == 'l' && method[2] == 'h' &&
                                method[3] == '0' && method[4] == '-';
        const bool amiga_dir = level >= 1 && method_lh0 && orig_size == 0 && packed_len == 0 &&
                               os_id == 'A' && name_len == 0 && ext.has_dir && ext.dir_len > 0;
        // Amiga LhA writes an empty directory as an empty file whose name ends in a separator.
        const bool marked_dir = orig_size == 0 && packed_len == 0 && name_len > 0 &&
                                is_separator(name_ptr[name_len - 1]);
        const bool directory = method_lhd || amiga_dir || marked_dir;

        const u32 orig32 = static_cast<u32>(orig_size);
        const u64 path_need = static_cast<u64>(dir_len) + (dir_len > 0 && name_len > 0 ? 1u : 0u) +
                              name_len;
        if (path_need > 0xFFFFFFFFu || out.names.size() > 0xFFFFFFFFu - static_cast<u32>(path_need) ||
            out.names.size() + static_cast<u32>(path_need) > 0xFFFFFFFFu - note_len) {
            return ArchiveError::NoMemory;
        }
        if (!out.names.reserve(out.names.size() + static_cast<u32>(path_need) + note_len)) {
            return ArchiveError::NoMemory;
        }
        const u32 path_offset = out.names.size();
        if (!append_text(out.names, dir_ptr, dir_len, true)) {
            return ArchiveError::NoMemory;
        }
        if (dir_len > 0 && name_len > 0) {
            const char slash = '/';
            if (!append_text(out.names, reinterpret_cast<const u8*>(&slash), 1, false)) {
                return ArchiveError::NoMemory;
            }
        }
        if (!append_text(out.names, name_ptr, name_len, true)) {
            return ArchiveError::NoMemory;
        }
        const u32 path_length = out.names.size() - path_offset;
        const u32 note_offset = out.names.size();
        if (!append_text(out.names, note_ptr, note_len, false)) {
            return ArchiveError::NoMemory;
        }

        u32 stream_index = kNoStream;
        if (!directory) {
            ArchiveStream stream{};
            stream.data_offset = data_offset;
            stream.packed_size = packed_len;
            stream.size = orig32;
            stream.pack_mode = 0;
            for (u32 i = 0; i < 5; ++i) {
                stream.method[i] = method[i];
            }
            stream.cursor.source = &source;
            stream.cursor.consumed = data_offset;
            stream.cursor.end = data_offset + packed_len;
            stream_index = out.streams.size();
            if (!out.streams.push_back(stream)) {
                return ArchiveError::NoMemory;
            }
        }

        ArchiveItem item{};
        item.path_offset = path_offset;
        item.path_length = path_length;
        item.note_offset = note_offset;
        item.note_length = note_len;
        item.size = orig32;
        item.protection = protection;
        item.date = date;
        item.stream = stream_index;
        item.stream_offset = 0;
        item.crc = crc_data;
        item.directory = directory;
        if (!out.items.push_back(item)) {
            return ArchiveError::NoMemory;
        }
        ++entries;
        pos = next_pos;
    }

    out.format = ArchiveFormat::Lha;
    return ArchiveError::None;
}

}
