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

#include "pc_partitions.hpp"

namespace hombre {

// Makes room for the Amiga on a PC disk: one more partition in its MBR, over
// the largest stretch no partition has. HDToolBox then divides it as it does a
// disk of its own.
enum class AmigaRoomResult : u8 {
    Ok,
    Io,
    NoTable,   // neither an MBR nor a GPT
    Gpt,
    BadTable,  // an MBR this does not understand
    Full,      // the MBR has no entry left
    NoRoom,
    ReadOnly,
    Unsure,    // the table was sent, but the disk did not confirm it
};

struct AmigaRoom {
    AmigaRoomResult result = AmigaRoomResult::NoTable;
    u32 entry = 0;  // of the MBR
    u32 first = 0;
    u32 sectors = 0;
};

inline const char* amiga_room_text(AmigaRoomResult result) {
    switch (result) {
    case AmigaRoomResult::Ok: return "room for an Amiga partition";
    case AmigaRoomResult::Io: return "cannot be read or written";
    case AmigaRoomResult::NoTable: return "has no PC partition table";
    case AmigaRoomResult::Gpt: return "has a GPT, which is not supported here";
    case AmigaRoomResult::BadTable: return "has a partition table that makes no sense";
    case AmigaRoomResult::Full: return "has four partitions already";
    case AmigaRoomResult::NoRoom: return "has no room left";
    case AmigaRoomResult::ReadOnly: return "cannot be written";
    case AmigaRoomResult::Unsure:
        return "did not confirm its new partition: restart and look before trying again";
    }
    return "";
}

namespace amiga_room_detail {

inline constexpr u32 kAlign = 2048;
inline constexpr u32 kLeastSectors = 16384;  // 8 MiB
inline constexpr u32 kRdbSectors = 16;       // a Rigid Disk Block is in one of these

inline void put_le32(u8* p, u32 value) {
    for (u32 i = 0; i < 4; ++i) {
        p[i] = static_cast<u8>(value >> (8 * i));
    }
}

inline u8* entry_at(u8* sector, u32 n) {
    using namespace pc_partitions_detail;
    return sector + mbr_entry_base + n * mbr_entry_bytes;
}

// An entry is free when it is all zeros. One of type 0 that still tells of a
// boot flag or sectors, as on some hybrid CD images, means something to
// somebody.
inline bool entry_blank(const u8* entry) {
    for (u32 i = 0; i < pc_partitions_detail::mbr_entry_bytes; ++i) {
        if (entry[i] != 0) {
            return false;
        }
    }
    return true;
}

// Whether the sector starts a FAT volume of more sectors than that.
inline bool fat_longer_than(const u8* sector, u32 sectors) {
    if (!pc_partitions_detail::fat_boot_sector(sector)) {
        return false;
    }
    const u32 small = static_cast<u32>(sector[19]) | static_cast<u32>(sector[20]) << 8;
    const u32 total = small != 0 ? small : pc_partitions_detail::le32(sector + 32);
    return total > sectors;
}

}

// Where the new partition goes, by the disk's first sector. An MBR counts in
// 32 bits, so what lies past 2 TiB is left out.
inline AmigaRoom amiga_room_in(u8* sector, u64 disk_sectors) {
    using namespace amiga_room_detail;
    using namespace pc_partitions_detail;
    AmigaRoom room{};
    if (!mbr_signature(sector) || fat_boot_sector(sector) || looks_like_amiga_volume(sector)) {
        return room;
    }
    if (mbr_protective(sector)) {
        room.result = AmigaRoomResult::Gpt;
        return room;
    }
    if (!valid_mbr(sector, disk_sectors) || !mbr_used(sector)) {
        room.result = AmigaRoomResult::BadTable;
        return room;
    }
    room.entry = mbr_entries;
    for (u32 i = 0; i < mbr_entries; ++i) {
        const u8* entry = entry_at(sector, i);
        if (entry[4] != 0) {
            continue;
        }
        if (!entry_blank(entry)) {
            room.result = AmigaRoomResult::BadTable;
            return room;
        }
        if (room.entry == mbr_entries) {
            room.entry = i;
        }
    }
    if (room.entry == mbr_entries) {
        room.result = AmigaRoomResult::Full;
        return room;
    }
    const u64 end = disk_sectors < 0xFFFFFFFFu ? disk_sectors : 0xFFFFFFFFu;
    // A gap starts at the first track or right after a partition.
    for (u32 i = 0; i <= mbr_entries; ++i) {
        u64 from = kAlign;
        if (i < mbr_entries) {
            const u8* entry = entry_at(sector, i);
            if (entry[4] == 0) {
                continue;
            }
            const u64 after = u64{le32(entry + 8)} + le32(entry + 12);
            from = (after + kAlign - 1) / kAlign * kAlign;
        }
        u64 to = end;
        for (u32 j = 0; j < mbr_entries; ++j) {
            const u8* other = entry_at(sector, j);
            const u64 first = le32(other + 8);
            const u64 last = first + le32(other + 12);
            if (other[4] != 0 && last > from && first < to) {
                to = first > from ? first : from;
            }
        }
        to = to / kAlign * kAlign;
        if (to > from && to - from > room.sectors) {
            room.first = static_cast<u32>(from);
            room.sectors = static_cast<u32>(to - from);
        }
    }
    room.result = room.sectors >= kLeastSectors ? AmigaRoomResult::Ok : AmigaRoomResult::NoRoom;
    return room;
}

// Device has read, write, flush and writable, as a BlockCache has.
template <typename Device>
AmigaRoom find_amiga_room(Device& disk, u64 disk_sectors) {
    using namespace pc_partitions_detail;
    u8 sector[sector_bytes];
    AmigaRoom room{};
    if (!disk.read(0, sector)) {
        room.result = AmigaRoomResult::Io;
        return room;
    }
    room = amiga_room_in(sector, disk_sectors);
    if (room.result != AmigaRoomResult::Ok) {
        return room;
    }
    // What the table does not tell of may lie in the room: a FAT volume longer
    // than its partition, or the partitions of a Rigid Disk Block beside it.
    u8 other[sector_bytes];
    for (u32 i = 0; i < mbr_entries; ++i) {
        const u8* entry = amiga_room_detail::entry_at(sector, i);
        if (entry[4] == 0) {
            continue;
        }
        if (!disk.read(le32(entry + 8), other)) {
            room.result = AmigaRoomResult::Io;
            return room;
        }
        if (amiga_room_detail::fat_longer_than(other, le32(entry + 12))) {
            room.result = AmigaRoomResult::BadTable;
            return room;
        }
    }
    for (u32 i = 1; i < amiga_room_detail::kRdbSectors; ++i) {
        if (!disk.read(i, other)) {
            room.result = AmigaRoomResult::Io;
            return room;
        }
        if (__builtin_memcmp(other, "RDSK", 4) == 0) {
            room.result = AmigaRoomResult::BadTable;
            return room;
        }
    }
    if (!disk.writable()) {
        room.result = AmigaRoomResult::ReadOnly;
    }
    return room;
}

// Makes a partition of `wanted` sectors, or of all the room when that is less.
// Its start is cleared first, so that nothing left from before is taken for
// the Amiga's; the table goes out last, in one sector, with the other entries
// as they were.
template <typename Device>
AmigaRoom make_amiga_room(Device& disk, u64 disk_sectors, u64 wanted) {
    using namespace amiga_room_detail;
    using namespace pc_partitions_detail;
    AmigaRoom room = find_amiga_room(disk, disk_sectors);
    if (room.result != AmigaRoomResult::Ok) {
        return room;
    }
    if (wanted < room.sectors) {
        const u64 least = wanted > kLeastSectors ? wanted : kLeastSectors;
        const u64 aligned = (least + kAlign - 1) / kAlign * kAlign;
        room.sectors = aligned < room.sectors ? static_cast<u32>(aligned) : room.sectors;
    }
    const auto failed = [&room] {
        room.result = AmigaRoomResult::Io;
        return room;
    };
    u8 sector[sector_bytes]{};
    for (u32 i = 0; i < blank_sectors; ++i) {
        if (!disk.write(u64{room.first} + i, sector)) {
            return failed();
        }
    }
    if (!disk.flush() || !disk.read(0, sector)) {
        return failed();
    }
    u8* entry = entry_at(sector, room.entry);
    // The CHS fields of a partition that is reached by its LBA only.
    constexpr u8 kNoChs[3] = {0xFE, 0xFF, 0xFF};
    entry[0] = 0;
    __builtin_memcpy(entry + 1, kNoChs, 3);
    entry[4] = mbr_type_amithlon;
    __builtin_memcpy(entry + 5, kNoChs, 3);
    put_le32(entry + 8, room.first);
    put_le32(entry + 12, room.sectors);
    if (!disk.write(0, sector) || !disk.flush()) {
        room.result = AmigaRoomResult::Unsure;
    }
    return room;
}

}
