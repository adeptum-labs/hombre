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

// The SCSI command descriptors a USB mass storage host sends and the
// parameter data its replies carry: the subset of SBC and SPC a pen drive
// answers during enumeration and sector I/O.

namespace hombre {

namespace scsi_cdb_detail {

constexpr u32 be32(const u8* p) {
    return (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) |
           (static_cast<u32>(p[2]) << 8) | p[3];
}

constexpr u64 be64(const u8* p) {
    return (static_cast<u64>(be32(p)) << 32) | be32(p + 4);
}

constexpr void put_be16(u8* p, u32 v) {
    p[0] = static_cast<u8>(v >> 8);
    p[1] = static_cast<u8>(v);
}

constexpr void put_be32(u8* p, u32 v) {
    p[0] = static_cast<u8>(v >> 24);
    p[1] = static_cast<u8>(v >> 16);
    p[2] = static_cast<u8>(v >> 8);
    p[3] = static_cast<u8>(v);
}

constexpr char ascii(u8 c) {
    return c >= 0x20 && c <= 0x7E ? static_cast<char>(c) : ' ';
}

constexpr void copy_field(const u8* source, usize count, char* out) {
    for (usize i = 0; i < count; ++i) {
        out[i] = ascii(source[i]);
    }
    usize end = count;
    while (end > 0 && out[end - 1] == ' ') {
        --end;
    }
    out[end] = '\0';
}

}

struct Cdb {
    u8 bytes[16] = {};
    u8 length = 0;
};

constexpr Cdb build_inquiry(u8 allocation_length = 36) {
    Cdb cdb;
    cdb.bytes[0] = 0x12;
    cdb.bytes[4] = allocation_length;
    cdb.length = 6;
    return cdb;
}

constexpr Cdb build_test_unit_ready() {
    Cdb cdb;
    cdb.bytes[0] = 0x00;
    cdb.length = 6;
    return cdb;
}

constexpr Cdb build_request_sense(u8 allocation_length = 18) {
    Cdb cdb;
    cdb.bytes[0] = 0x03;
    cdb.bytes[4] = allocation_length;
    cdb.length = 6;
    return cdb;
}

constexpr Cdb build_read_capacity10() {
    Cdb cdb;
    cdb.bytes[0] = 0x25;
    cdb.length = 10;
    return cdb;
}

constexpr Cdb build_read_capacity16() {
    Cdb cdb;
    cdb.bytes[0] = 0x9E;
    cdb.bytes[1] = 0x10;
    cdb.length = 16;
    return cdb;
}

constexpr Cdb build_read10(u32 lba, u16 blocks) {
    Cdb cdb;
    cdb.bytes[0] = 0x28;
    scsi_cdb_detail::put_be32(cdb.bytes + 2, lba);
    scsi_cdb_detail::put_be16(cdb.bytes + 7, blocks);
    cdb.length = 10;
    return cdb;
}

constexpr Cdb build_write10(u32 lba, u16 blocks) {
    Cdb cdb;
    cdb.bytes[0] = 0x2A;
    scsi_cdb_detail::put_be32(cdb.bytes + 2, lba);
    scsi_cdb_detail::put_be16(cdb.bytes + 7, blocks);
    cdb.length = 10;
    return cdb;
}

// READ(16) and WRITE(16) reach blocks past the 32-bit addresses of the
// 10-byte commands.
constexpr Cdb build_read16(u64 lba, u32 blocks) {
    Cdb cdb;
    cdb.bytes[0] = 0x88;
    scsi_cdb_detail::put_be32(cdb.bytes + 2, static_cast<u32>(lba >> 32));
    scsi_cdb_detail::put_be32(cdb.bytes + 6, static_cast<u32>(lba));
    scsi_cdb_detail::put_be32(cdb.bytes + 10, blocks);
    cdb.length = 16;
    return cdb;
}

constexpr Cdb build_write16(u64 lba, u32 blocks) {
    Cdb cdb = build_read16(lba, blocks);
    cdb.bytes[0] = 0x8A;
    return cdb;
}

constexpr Cdb build_synchronize_cache10(u32 lba, u16 blocks) {
    Cdb cdb;
    cdb.bytes[0] = 0x35;
    scsi_cdb_detail::put_be32(cdb.bytes + 2, lba);
    scsi_cdb_detail::put_be16(cdb.bytes + 7, blocks);
    cdb.length = 10;
    return cdb;
}

struct Inquiry {
    u8 peripheral_device_type = 0;
    bool removable = false;
    char vendor[9] = {};
    char product[17] = {};
};

// Reads a standard INQUIRY response, whose additional length field must
// agree with the bytes actually transferred and with the 36 bytes the
// fields below need.
constexpr bool parse_inquiry(const u8* data, usize bytes, Inquiry& out) {
    out = Inquiry{};
    if (data == nullptr || bytes < 36) {
        return false;
    }
    const usize total = 5 + static_cast<usize>(data[4]);
    if (total < 36 || total > bytes) {
        return false;
    }
    out.peripheral_device_type = data[0] & 0x1F;
    out.removable = (data[1] & 0x80) != 0;
    scsi_cdb_detail::copy_field(data + 8, 8, out.vendor);
    scsi_cdb_detail::copy_field(data + 16, 16, out.product);
    return true;
}

struct SenseData {
    u8 response_code = 0;
    u8 key = 0;
    u8 asc = 0;
    u8 ascq = 0;
};

// Reads fixed format sense data (response 0x70 and 0x71) or descriptor
// format sense data (0x72 and 0x73). Fixed format data needs the bytes up to
// the sense code qualifier; an additional length that counts bytes past
// those read, as devices that have more to say give when 18 are asked for,
// is taken as data cut short there. Descriptor format data must fit its
// length field.
constexpr bool parse_sense(const u8* data, usize bytes, SenseData& out) {
    out = SenseData{};
    if (data == nullptr || bytes < 8) {
        return false;
    }
    const u8 response_code = data[0] & 0x7F;
    if (response_code == 0x70 || response_code == 0x71) {
        if (bytes < 14 || data[7] < 10) {
            return false;
        }
        out.response_code = response_code;
        out.key = data[2] & 0x0F;
        out.asc = data[12];
        out.ascq = data[13];
        return true;
    }
    if (response_code == 0x72 || response_code == 0x73) {
        if (data[1] < 6 || 2 + static_cast<usize>(data[1]) > bytes) {
            return false;
        }
        out.response_code = response_code;
        out.key = data[2] & 0x0F;
        out.asc = data[3];
        out.ascq = data[4];
        return true;
    }
    return false;
}

struct Capacity10 {
    u32 last_lba = 0;
    u32 block_size = 0;
};

struct Capacity16 {
    u64 last_lba = 0;
    u32 block_size = 0;
};

constexpr bool parse_capacity10(const u8* data, usize bytes, Capacity10& out) {
    out = Capacity10{};
    if (data == nullptr || bytes < 8) {
        return false;
    }
    out.last_lba = scsi_cdb_detail::be32(data);
    out.block_size = scsi_cdb_detail::be32(data + 4);
    return true;
}

constexpr bool parse_capacity16(const u8* data, usize bytes, Capacity16& out) {
    out = Capacity16{};
    if (data == nullptr || bytes < 12) {
        return false;
    }
    out.last_lba = scsi_cdb_detail::be64(data);
    out.block_size = scsi_cdb_detail::be32(data + 8);
    return true;
}

enum class SenseClass : u8 {
    Ok,
    NotReadyBecomingReady,
    NotReadyNoMedium,
    UnitAttention,
    MediumError,
    DataProtect,
    Other,
};

constexpr SenseClass classify_sense(u8 key, u8 asc, u8 ascq) {
    if (key == 0) {
        return SenseClass::Ok;
    }
    if (key == 2) {
        if (asc == 0x04 && ascq <= 2) {
            return SenseClass::NotReadyBecomingReady;
        }
        if (asc == 0x3A) {
            return SenseClass::NotReadyNoMedium;
        }
        return SenseClass::Other;
    }
    if (key == 6) {
        if (asc == 0x28 || asc == 0x29) {
            return SenseClass::UnitAttention;
        }
        return SenseClass::Other;
    }
    if (key == 3) {
        return SenseClass::MediumError;
    }
    if (key == 7) {
        return SenseClass::DataProtect;
    }
    return SenseClass::Other;
}

}
