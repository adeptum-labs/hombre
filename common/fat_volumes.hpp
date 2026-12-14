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

// The disk's 512 byte sector of each of the first `count` 512 byte pieces of
// a file, for a caller that writes the file in place; window numbering, as
// fat_disk_write takes it. Refused while FAT mirroring is off, as the chain
// read from the first FAT may be stale, and for a chain that gives a sector
// twice, where a write of one part of the file would change another.
inline Fat32Error fat_file_sectors(Fat32Reader& reader, const Fat32File& file, u32 lba_bytes,
                                   u64* out, u32 count) {
    if (reader.geometry().one_fat_active || lba_bytes < 512 || lba_bytes % 512 != 0 ||
        u64{count} * 512 > file.size) {
        return Fat32Error::BadGeometry;
    }
    const u32 scale = lba_bytes / 512;
    const u32 cluster = reader.cluster_bytes();
    for (u32 offset = 0; offset < count * 512u; offset += cluster) {
        u64 lba = 0;
        const Fat32Error error = reader.file_sector(file, offset, lba);
        if (error != Fat32Error::Ok) {
            return error;
        }
        // A cluster's sectors follow one another on the disk.
        for (u32 i = offset / 512; i < count && i < (offset + cluster) / 512; ++i) {
            out[i] = lba * scale + (i * 512u - offset) / 512;
        }
    }
    // A few thousand sectors at most, looked at once per insert.
    for (u32 i = 0; i < count; ++i) {
        for (u32 j = i + 1; j < count; ++j) {
            if (out[i] == out[j]) {
                return Fat32Error::BadChain;
            }
        }
    }
    return Fat32Error::Ok;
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

// A stretch of a disk, from sector `first` up to but not including `end`,
// both counted in 512 byte sectors. Read and written through it, the disk
// gives nothing outside the stretch and takes no write there, so a volume
// whose boot sector says more than its partition holds still cannot reach
// what lies beside it.
struct DiskStretch {
    DiskRead read = nullptr;
    DiskWrite write = nullptr;
    void* ctx = nullptr;
    u64 first = 0;
    u64 end = 0;
};

inline bool disk_stretch_read(void* ctx, u64 sector, u8* out) {
    const DiskStretch& stretch = *static_cast<const DiskStretch*>(ctx);
    return stretch.read != nullptr && sector >= stretch.first && sector < stretch.end &&
           stretch.read(stretch.ctx, sector, out);
}

inline bool disk_stretch_write(void* ctx, u64 sector, const u8* data) {
    const DiskStretch& stretch = *static_cast<const DiskStretch*>(ctx);
    return stretch.write != nullptr && sector >= stretch.first && sector < stretch.end &&
           stretch.write(stretch.ctx, sector, data);
}

// The window of a disk of lba_bytes sectors that reaches only the stretch,
// which must outlive it. It has a write only when `writable` and the
// stretch has one.
inline FatDiskWindow fat_stretch_window(DiskStretch& stretch, u32 lba_bytes, bool writable) {
    FatDiskWindow window{&disk_stretch_read, &stretch, stretch.end, lba_bytes};
    if (writable && stretch.write != nullptr) {
        window.write = &disk_stretch_write;
    }
    return window;
}

// Sectors of a disk, counted in 512 byte sectors: `count` from `first`.
struct SectorRange {
    u64 first = 0;
    u64 count = 0;
};

inline bool sector_ranges_overlap(const SectorRange& a, const SectorRange& b) {
    return a.count != 0 && b.count != 0 && a.first < b.first + b.count &&
           b.first < a.first + a.count;
}

// Why a FAT volume on a disk that may hold other systems is not to be
// written, or Ok.
enum class FatVolumeFit : u8 {
    Ok,
    NotMounted,       // the reader is not mounted on the volume
    MirroringOff,     // FAT32 keeps one FAT active, which a writer may not follow
    PastPartition,    // the FATs or the data area end past the partition
    FsInfoMisplaced,  // the FSInfo sector is not among the reserved sectors
    Overlaps,         // the partition shares sectors with another one in use
    OthersUnknown,    // the disk's other partitions could not all be read
};

inline const char* to_string(FatVolumeFit fit) {
    switch (fit) {
    case FatVolumeFit::Ok: return "ok";
    case FatVolumeFit::NotMounted: return "it does not mount";
    case FatVolumeFit::MirroringOff: return "its FATs are not mirrored";
    case FatVolumeFit::PastPartition: return "it reaches past its partition";
    case FatVolumeFit::FsInfoMisplaced: return "its FSInfo sector is misplaced";
    case FatVolumeFit::Overlaps: return "its partition overlaps another";
    case FatVolumeFit::OthersUnknown: return "its disk's other partitions are unknown";
    }
    return "unknown";
}

// Checks that every sector a FatWriter on the volume, which reader has
// mounted, may write lies inside the volume's partition and that the
// partition shares no sector with any of the `count` ranges in `others`,
// such as the Amiga partitions of the same disk.
inline FatVolumeFit fat_volume_fit(const Fat32Reader& reader, const FatVolume& volume,
                                   const SectorRange* others, u32 count) {
    const FatGeometry geometry = reader.geometry();
    if (geometry.cluster_count == 0 || geometry.sector_bytes < 512 ||
        geometry.sector_bytes % 512 != 0) {
        return FatVolumeFit::NotMounted;
    }
    const u64 scale = geometry.sector_bytes / 512;
    if (geometry.partition_lba * scale != volume.start_lba) {
        return FatVolumeFit::NotMounted;
    }
    if (geometry.one_fat_active) {
        return FatVolumeFit::MirroringOff;
    }
    const u64 used = u64{geometry.data_start} +
                     u64{geometry.cluster_count} * geometry.sectors_per_cluster;
    if (used * scale > volume.sectors) {
        return FatVolumeFit::PastPartition;
    }
    if (geometry.fsinfo_sector != 0 && geometry.fsinfo_sector >= geometry.fat_start) {
        return FatVolumeFit::FsInfoMisplaced;
    }
    const SectorRange own{volume.start_lba, volume.sectors};
    for (u32 i = 0; i < count; ++i) {
        if (sector_ranges_overlap(own, others[i])) {
            return FatVolumeFit::Overlaps;
        }
    }
    return FatVolumeFit::Ok;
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
