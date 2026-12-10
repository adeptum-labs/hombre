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

#include "fat32_reader.hpp"
#include "pc_partitions.hpp"
#include "types.hpp"

// The FAT volumes of a disk read a 512 byte sector at a time, such as a USB
// stick, as the monitor's browser shows them: each FAT partition the
// reader mounts is one volume, named USB0, USB1 and on in the order of the
// disks and of the partitions on each disk.

namespace hombre {

using DiskWrite = bool (*)(void* ctx, u64 sector, const u8* data);

// A whole disk of `sectors` 512 byte sectors whose own logical sectors,
// which its partition table and its FAT volumes count in, are lba_bytes
// long. A null write makes it read-only.
struct FatDiskWindow {
    DiskRead read = nullptr;
    void* ctx = nullptr;
    u64 sectors = 0;
    u32 lba_bytes = 512;
    DiskWrite write = nullptr;
};

// A FAT volume of a disk: start_lba and sectors count 512 byte sectors, as
// find_fat_partitions gives them.
struct FatVolume {
    u64 start_lba = 0;
    u64 sectors = 0;
};

inline constexpr u32 kFatVolumeNameBytes = 8;

// The Fat32Device read of a FatDiskWindow: `count` of the disk's logical
// sectors from `lba`, read as the 512 byte sectors they are made of. A read
// past the end of the disk fails without reading anything.
inline bool fat_disk_read(void* ctx, u64 lba, u32 count, void* dest) {
    const FatDiskWindow& disk = *static_cast<const FatDiskWindow*>(ctx);
    if (disk.read == nullptr || disk.lba_bytes < 512 || disk.lba_bytes % 512 != 0) {
        return false;
    }
    const u64 scale = disk.lba_bytes / 512;
    const u64 first = lba * scale;
    const u64 total = u64{count} * scale;
    if (lba > disk.sectors / scale || first + total > disk.sectors) {
        return false;
    }
    u8* out = static_cast<u8*>(dest);
    for (u64 i = 0; i < total; ++i) {
        if (!disk.read(disk.ctx, first + i, out + i * 512)) {
            return false;
        }
    }
    return true;
}

// The Fat32Device write of a FatDiskWindow: `count` of the disk's logical
// sectors from `lba`, written as the 512 byte sectors they are made of. A
// write past the end of the disk fails without writing anything.
inline bool fat_disk_write(void* ctx, u64 lba, u32 count, const void* src) {
    const FatDiskWindow& disk = *static_cast<const FatDiskWindow*>(ctx);
    if (disk.write == nullptr || disk.lba_bytes < 512 || disk.lba_bytes % 512 != 0) {
        return false;
    }
    const u64 scale = disk.lba_bytes / 512;
    const u64 first = lba * scale;
    const u64 total = u64{count} * scale;
    if (lba > disk.sectors / scale || first + total > disk.sectors) {
        return false;
    }
    const u8* in = static_cast<const u8*>(src);
    for (u64 i = 0; i < total; ++i) {
        if (!disk.write(disk.ctx, first + i, in + i * 512)) {
            return false;
        }
    }
    return true;
}

// Mounts the volume with reader; the window must outlive the reader's use.
inline Fat32Error fat_volume_mount(Fat32Reader& reader, FatDiskWindow& disk,
                                   const FatVolume& volume) {
    if (disk.lba_bytes < 512 || disk.lba_bytes % 512 != 0) {
        return Fat32Error::BadGeometry;
    }
    const u32 scale = disk.lba_bytes / 512;
    Fat32Device device{&fat_disk_read, &disk};
    if (disk.write != nullptr) {
        device.write = &fat_disk_write;
    }
    return reader.mount(device, volume.start_lba / scale, disk.lba_bytes);
}

// Stores in out, at most max of them, the FAT partitions of the disk that
// reader mounts, in table order, and returns how many it stored. reader is
// left mounted on whichever volume it tried last.
inline u32 fat_volumes_find(FatDiskWindow& disk, Fat32Reader& reader, FatVolume* out, u32 max) {
    constexpr u32 kMaxPartitions = 8;
    FatPartition partitions[kMaxPartitions];
    u32 found = 0;
    if (find_fat_partitions(disk.read, disk.ctx, partitions, kMaxPartitions, disk.sectors, found,
                            disk.lba_bytes) != FatScan::Ok) {
        // An I/O error part way may still leave the partitions before it.
        if (found == 0) {
            return 0;
        }
    }
    u32 count = 0;
    for (u32 i = 0; i < found && count < max; ++i) {
        const FatVolume volume{partitions[i].start_lba, partitions[i].sector_count};
        if (fat_volume_mount(reader, disk, volume) == Fat32Error::Ok) {
            out[count++] = volume;
        }
    }
    return count;
}

// "USB0" for index 0 and on.
inline void fat_volume_name(u32 index, char (&out)[kFatVolumeNameBytes]) {
    char digits[11];
    u32 n = 0;
    do {
        digits[n++] = static_cast<char>('0' + index % 10);
        index /= 10;
    } while (index != 0);
    u32 at = 0;
    out[at++] = 'U';
    out[at++] = 'S';
    out[at++] = 'B';
    while (n > 0 && at + 1 < sizeof out) {
        out[at++] = digits[--n];
    }
    out[at] = '\0';
}

// The index a device name such as "usb1" names, without regard to case;
// false for any other name.
inline bool fat_volume_index(const char* name, u32& index) {
    const auto fold = [](char c) {
        return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    };
    if (fold(name[0]) != 'U' || fold(name[1]) != 'S' || fold(name[2]) != 'B') {
        return false;
    }
    const char* p = name + 3;
    if (*p < '0' || *p > '9' || (*p == '0' && p[1] != '\0')) {
        return false;
    }
    u32 value = 0;
    for (; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9' || value > 99999) {
            return false;
        }
        value = value * 10 + static_cast<u32>(*p - '0');
    }
    index = value;
    return true;
}

// How many of count serials equal wanted, and in first the index of the
// first of them.
inline u32 fat_serial_matches(const u32* serials, u32 count, u32 wanted, u32& first) {
    u32 matches = 0;
    first = 0;
    for (u32 i = 0; i < count; ++i) {
        if (serials[i] != wanted) {
            continue;
        }
        if (matches == 0) {
            first = i;
        }
        ++matches;
    }
    return matches;
}

}
