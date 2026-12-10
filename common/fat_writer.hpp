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
#include "types.hpp"

namespace hombre {

enum class FatWriteError : u8 {
    Ok,
    NotMounted,
    ReadOnly,
    ReadFailed,
    WriteFailed,
    BadName,
    Exists,
    NoSpace,
    RootFull,
    BadRange,
};

inline const char* to_string(FatWriteError error) {
    switch (error) {
    case FatWriteError::Ok:
        return "ok";
    case FatWriteError::NotMounted:
        return "not mounted";
    case FatWriteError::ReadOnly:
        return "read-only";
    case FatWriteError::ReadFailed:
        return "disk read failed";
    case FatWriteError::WriteFailed:
        return "disk write failed";
    case FatWriteError::BadName:
        return "bad file name";
    case FatWriteError::Exists:
        return "file exists";
    case FatWriteError::NoSpace:
        return "no room on the volume";
    case FatWriteError::RootFull:
        return "root directory full";
    case FatWriteError::BadRange:
        return "bad range";
    }
    return "unknown error";
}

// Creates a file in the root directory of a mounted FAT16 or FAT32 volume and
// overwrites sectors inside a file's size, a boot stick's HOMBRE.CFG above
// all. A new file's clusters are zeroed first, then its chain goes into every
// FAT copy, then the FSInfo free count becomes unknown and the directory
// entry is written last: a power cut or a pulled stick part way leaves no
// entry that points at a half-written file, at most clusters no file owns.
// It allocates nothing, keeps one sector of its own and leaves flushing to
// the caller.
class FatWriter {
public:
    static constexpr u32 kEntryBytes = 32;
    static constexpr u8 kArchive = 0x20;

    FatWriteError create_file(Fat32Reader& reader, const char* name, u32 bytes, u16 dos_date,
                              u16 dos_time, Fat32File& out) {
        const Fat32Device& device = reader.device();
        const FatGeometry geometry = reader.geometry();
        if (device.read == nullptr || geometry.cluster_count == 0) {
            return FatWriteError::NotMounted;
        }
        if (device.write == nullptr || geometry.one_fat_active) {
            return FatWriteError::ReadOnly;
        }
        char short_name[11];
        if (name == nullptr || !fat_short_name(name, short_name)) {
            return FatWriteError::BadName;
        }
        Fat32File existing;
        const Fat32Error found = reader.find_in_root(name, existing);
        if (found == Fat32Error::Ok || found == Fat32Error::IsDirectory) {
            return FatWriteError::Exists;
        }
        if (found != Fat32Error::NotFound) {
            return read_error(found);
        }

        const u32 cluster_bytes = geometry.sector_bytes * geometry.sectors_per_cluster;
        const u64 wanted = (u64{bytes} + cluster_bytes - 1) / cluster_bytes;
        if (wanted > geometry.cluster_count) {
            return FatWriteError::NoSpace;
        }
        const u32 clusters = static_cast<u32>(wanted);
        u32 first = 0;
        FatWriteError error =
            clusters == 0 ? FatWriteError::Ok : find_run(device, geometry, clusters, first);
        if (error == FatWriteError::Ok && clusters != 0) {
            error = zero_run(device, geometry, first, clusters);
        }
        if (error == FatWriteError::Ok && clusters != 0) {
            error = write_chain(device, geometry, first, clusters);
        }
        if (error == FatWriteError::Ok) {
            error = mark_fsinfo_unknown(device, geometry);
        }
        if (error == FatWriteError::Ok) {
            error = write_entry(device, geometry, short_name, first, bytes, dos_date, dos_time);
            // A full root stays full: the clusters go back rather than being
            // lost at every attempt.
            if (error == FatWriteError::RootFull && clusters != 0 &&
                write_chain(device, geometry, first, clusters, true) != FatWriteError::Ok) {
                error = FatWriteError::WriteFailed;
            }
        }
        reader.forget_cache();
        if (error == FatWriteError::Ok) {
            out.first_cluster = first;
            out.size = bytes;
            out.attributes = kArchive;
        }
        return error;
    }

    FatWriteError write(Fat32Reader& reader, const Fat32File& file, u32 offset, const u8* data,
                        u32 bytes) {
        const Fat32Device& device = reader.device();
        const FatGeometry geometry = reader.geometry();
        if (device.read == nullptr || geometry.cluster_count == 0) {
            return FatWriteError::NotMounted;
        }
        if (device.write == nullptr || geometry.one_fat_active) {
            return FatWriteError::ReadOnly;
        }
        if (offset % geometry.sector_bytes != 0 || bytes % geometry.sector_bytes != 0 ||
            offset > file.size || bytes > file.size - offset) {
            return FatWriteError::BadRange;
        }
        if (bytes != 0 && data == nullptr) {
            return FatWriteError::BadRange;
        }
        u32 done = 0;
        while (done < bytes) {
            u64 lba = 0;
            const Fat32Error error = reader.file_sector(file, offset + done, lba);
            if (error == Fat32Error::NotFound) {
                return FatWriteError::BadRange;
            }
            if (error != Fat32Error::Ok) {
                return read_error(error);
            }
            if (!device.write(device.ctx, lba, 1, data + done)) {
                return FatWriteError::WriteFailed;
            }
            done += geometry.sector_bytes;
        }
        return FatWriteError::Ok;
    }

private:
    static constexpr u32 kFat32Mask = 0x0FFFFFFF;
    static constexpr u32 kFat32End = 0x0FFFFFFF;
    static constexpr u16 kFat16End = 0xFFFF;
    static constexpr u32 kFsInfoLead = 0x41615252;
    static constexpr u32 kFsInfoStructure = 0x61417272;
    static constexpr u32 kFreeCountUnknown = 0xFFFFFFFF;

    static u16 u16_at(const u8* p) { return static_cast<u16>(p[0] | p[1] << 8); }

    static u32 u32_at(const u8* p) {
        return static_cast<u32>(p[0]) | static_cast<u32>(p[1]) << 8 |
               static_cast<u32>(p[2]) << 16 | static_cast<u32>(p[3]) << 24;
    }

    static void put16(u8* p, u16 value) {
        p[0] = static_cast<u8>(value);
        p[1] = static_cast<u8>(value >> 8);
    }

    static void put32(u8* p, u32 value) {
        p[0] = static_cast<u8>(value);
        p[1] = static_cast<u8>(value >> 8);
        p[2] = static_cast<u8>(value >> 16);
        p[3] = static_cast<u8>(value >> 24);
    }

    static FatWriteError read_error(Fat32Error error) {
        return error == Fat32Error::BadGeometry ? FatWriteError::NotMounted
                                                : FatWriteError::ReadFailed;
    }

    // The first free run of `clusters` entries in the first FAT.
    FatWriteError find_run(const Fat32Device& device, const FatGeometry& geometry, u32 clusters,
                           u32& first) {
        const u32 entry_bytes = geometry.fat16 ? 2 : 4;
        const u32 entries = geometry.sector_bytes / entry_bytes;
        u32 run_start = 0;
        u32 run = 0;
        u32 loaded = ~0u;
        for (u32 cluster = 2; cluster - 2 < geometry.cluster_count; ++cluster) {
            const u32 sector = cluster / entries;
            if (sector != loaded) {
                if (!device.read(device.ctx, geometry.partition_lba + geometry.fat_start + sector,
                                 1, sector_)) {
                    return FatWriteError::ReadFailed;
                }
                loaded = sector;
            }
            const u8* entry = sector_ + (cluster % entries) * entry_bytes;
            const u32 value = geometry.fat16 ? u16_at(entry) : (u32_at(entry) & kFat32Mask);
            if (value != 0) {
                run = 0;
                continue;
            }
            if (run == 0) {
                run_start = cluster;
            }
            if (++run == clusters) {
                first = run_start;
                return FatWriteError::Ok;
            }
        }
        return FatWriteError::NoSpace;
    }

    // Zeroing before the chain exists keeps a file from ever seeing the
    // medium's old bytes.
    FatWriteError zero_run(const Fat32Device& device, const FatGeometry& geometry, u32 first,
                           u32 clusters) {
        for (u32 i = 0; i < Fat32Reader::kMaxSectorBytes; ++i) {
            sector_[i] = 0;
        }
        const u32 chunk = Fat32Reader::kMaxSectorBytes / geometry.sector_bytes;
        u64 lba = geometry.partition_lba + geometry.data_start +
                  u64{first - 2} * geometry.sectors_per_cluster;
        u64 left = u64{clusters} * geometry.sectors_per_cluster;
        while (left != 0) {
            const u32 count = left < chunk ? static_cast<u32>(left) : chunk;
            if (!device.write(device.ctx, lba, count, sector_)) {
                return FatWriteError::WriteFailed;
            }
            lba += count;
            left -= count;
        }
        return FatWriteError::Ok;
    }

    // Writes the run's chain into every FAT copy, or with `release` marks its
    // clusters free again, keeping the top four bits of each FAT32 entry.
    FatWriteError write_chain(const Fat32Device& device, const FatGeometry& geometry, u32 first,
                              u32 clusters, bool release = false) {
        const u32 entry_bytes = geometry.fat16 ? 2 : 4;
        const u32 entries = geometry.sector_bytes / entry_bytes;
        const u32 last = first + clusters - 1;
        for (u32 fat = 0; fat < geometry.fats; ++fat) {
            const u64 base =
                geometry.partition_lba + geometry.fat_start + u64{fat} * geometry.fat_size;
            for (u32 sector = first / entries; sector <= last / entries; ++sector) {
                if (!device.read(device.ctx, base + sector, 1, sector_)) {
                    return FatWriteError::ReadFailed;
                }
                const u32 begin = sector * entries > first ? sector * entries : first;
                const u32 end = sector * entries + entries < last + 1 ? sector * entries + entries
                                                                     : last + 1;
                for (u32 cluster = begin; cluster < end; ++cluster) {
                    u8* entry = sector_ + (cluster % entries) * entry_bytes;
                    if (geometry.fat16) {
                        const u16 next = release           ? 0
                                         : cluster == last ? kFat16End
                                                           : static_cast<u16>(cluster + 1);
                        put16(entry, next);
                    } else {
                        const u32 next = release           ? 0
                                         : cluster == last ? kFat32End
                                                           : cluster + 1;
                        put32(entry, (u32_at(entry) & 0xF0000000u) | next);
                    }
                }
                if (!device.write(device.ctx, base + sector, 1, sector_)) {
                    return FatWriteError::WriteFailed;
                }
            }
        }
        return FatWriteError::Ok;
    }

    // The free count cannot follow every write cheaply, so it becomes
    // unknown; a sector without the FSInfo signatures is left alone.
    FatWriteError mark_fsinfo_unknown(const Fat32Device& device, const FatGeometry& geometry) {
        if (geometry.fat16 || geometry.fsinfo_sector == 0) {
            return FatWriteError::Ok;
        }
        const u64 lba = geometry.partition_lba + geometry.fsinfo_sector;
        if (!device.read(device.ctx, lba, 1, sector_)) {
            return FatWriteError::ReadFailed;
        }
        if (u32_at(sector_) != kFsInfoLead || u32_at(sector_ + 484) != kFsInfoStructure) {
            return FatWriteError::Ok;
        }
        put32(sector_ + 488, kFreeCountUnknown);
        if (!device.write(device.ctx, lba, 1, sector_)) {
            return FatWriteError::WriteFailed;
        }
        return FatWriteError::Ok;
    }

    // The first free slot of the sector already in sector_; RootFull when it
    // has none.
    FatWriteError place_entry(const Fat32Device& device, u64 lba, u32 count, const char* name,
                              u32 first, u32 bytes, u16 dos_date, u16 dos_time) {
        for (u32 i = 0; i < count; ++i) {
            u8* entry = sector_ + i * kEntryBytes;
            if (entry[0] != 0x00 && entry[0] != 0xE5) {
                continue;
            }
            for (u32 c = 0; c < 11; ++c) {
                entry[c] = static_cast<u8>(name[c]);
            }
            entry[11] = kArchive;
            entry[12] = 0;
            entry[13] = 0;
            put16(entry + 14, dos_time);
            put16(entry + 16, dos_date);
            put16(entry + 18, dos_date);
            put16(entry + 20, static_cast<u16>(first >> 16));
            put16(entry + 22, dos_time);
            put16(entry + 24, dos_date);
            put16(entry + 26, static_cast<u16>(first));
            put32(entry + 28, bytes);
            return device.write(device.ctx, lba, 1, sector_) ? FatWriteError::Ok
                                                             : FatWriteError::WriteFailed;
        }
        return FatWriteError::RootFull;
    }

    // The first free entry of the root: the FAT16 fixed region or the FAT32
    // root chain, which is never extended.
    FatWriteError write_entry(const Fat32Device& device, const FatGeometry& geometry,
                              const char* name, u32 first, u32 bytes, u16 dos_date,
                              u16 dos_time) {
        const u32 entries = geometry.sector_bytes / kEntryBytes;
        if (geometry.fat16) {
            u32 remaining = geometry.root_entries;
            for (u32 sector = 0; sector < geometry.root_sectors && remaining != 0; ++sector) {
                const u64 lba = geometry.partition_lba + geometry.root_start + sector;
                if (!device.read(device.ctx, lba, 1, sector_)) {
                    return FatWriteError::ReadFailed;
                }
                const u32 count = remaining < entries ? remaining : entries;
                const FatWriteError placed =
                    place_entry(device, lba, count, name, first, bytes, dos_date, dos_time);
                if (placed != FatWriteError::RootFull) {
                    return placed;
                }
                remaining -= count;
            }
            return FatWriteError::RootFull;
        }
        u32 cluster = geometry.root_cluster;
        for (u32 visited = 0; visited <= geometry.cluster_count; ++visited) {
            for (u32 sector = 0; sector < geometry.sectors_per_cluster; ++sector) {
                const u64 lba = geometry.partition_lba + geometry.data_start +
                                u64{cluster - 2} * geometry.sectors_per_cluster + sector;
                if (!device.read(device.ctx, lba, 1, sector_)) {
                    return FatWriteError::ReadFailed;
                }
                const FatWriteError placed =
                    place_entry(device, lba, entries, name, first, bytes, dos_date, dos_time);
                if (placed != FatWriteError::RootFull) {
                    return placed;
                }
            }
            u32 next = 0;
            const FatWriteError error = next_cluster(device, geometry, cluster, next);
            if (error != FatWriteError::Ok) {
                return error;
            }
            if (next == 0) {
                return FatWriteError::RootFull;
            }
            cluster = next;
        }
        return FatWriteError::RootFull;
    }

    FatWriteError next_cluster(const Fat32Device& device, const FatGeometry& geometry, u32 cluster,
                               u32& next) {
        const u32 entries = geometry.sector_bytes / 4;
        const u64 lba = geometry.partition_lba + geometry.fat_start + cluster / entries;
        if (!device.read(device.ctx, lba, 1, sector_)) {
            return FatWriteError::ReadFailed;
        }
        const u32 value = u32_at(sector_ + (cluster % entries) * 4) & kFat32Mask;
        if (value >= 0x0FFFFFF8u) {
            next = 0;
            return FatWriteError::Ok;
        }
        if (value < 2 || value - 2 >= geometry.cluster_count) {
            return FatWriteError::ReadFailed;
        }
        next = value;
        return FatWriteError::Ok;
    }

    u8 sector_[Fat32Reader::kMaxSectorBytes];
};

}
