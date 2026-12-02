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

namespace hombre {

// A small read-only FAT32 reader: enough to find a file in the root
// directory of a FAT32 volume, such as an EFI system partition, and read it
// whole. Names are matched by their 8.3 short name, case-insensitively; long
// names are skipped. It allocates nothing and keeps two sector buffers of
// its own.

// Reads `count` sectors of the disk from `lba` into dest; false on an I/O
// error.
struct Fat32Device {
    bool (*read)(void* ctx, u64 lba, u32 count, void* dest);
    void* ctx;
};

enum class Fat32Error : u8 {
    Ok,
    ReadFailed,
    NoSignature,
    NotFat32,
    BadGeometry,
    NotFound,
    IsDirectory,
    BadChain,
    TooLarge,
};

inline const char* to_string(Fat32Error error) {
    switch (error) {
    case Fat32Error::Ok:
        return "ok";
    case Fat32Error::ReadFailed:
        return "disk read failed";
    case Fat32Error::NoSignature:
        return "no boot sector signature";
    case Fat32Error::NotFat32:
        return "not a FAT32 volume";
    case Fat32Error::BadGeometry:
        return "bad FAT32 geometry";
    case Fat32Error::NotFound:
        return "file not found";
    case Fat32Error::IsDirectory:
        return "is a directory";
    case Fat32Error::BadChain:
        return "bad cluster chain";
    case Fat32Error::TooLarge:
        return "file larger than its buffer";
    }
    return "unknown error";
}

struct Fat32File {
    u32 first_cluster = 0;
    u32 size = 0;
    u8 attributes = 0;
};

class Fat32Reader {
public:
    static constexpr u32 kMaxSectorBytes = 4096;

    // Reads the boot sector of the volume that starts at partition_lba on
    // a disk of sector_bytes sectors and checks that it is FAT32: a FAT32
    // BPB with no fixed root directory and no 16-bit FAT size.
    Fat32Error mount(const Fat32Device& device, u64 partition_lba, u32 sector_bytes) {
        device_ = device;
        start_ = partition_lba;
        mounted_ = false;
        fat_sector_ = ~0u;
        if (device.read == nullptr || sector_bytes < 512 || sector_bytes > kMaxSectorBytes ||
            (sector_bytes & (sector_bytes - 1)) != 0) {
            return Fat32Error::BadGeometry;
        }
        sector_bytes_ = sector_bytes;
        if (!device_.read(device_.ctx, start_, 1, sector_)) {
            return Fat32Error::ReadFailed;
        }
        if (sector_[510] != 0x55 || sector_[511] != 0xAA) {
            return Fat32Error::NoSignature;
        }
        const u32 bytes_per_sector = u16_at(sector_ + 11);
        sectors_per_cluster_ = sector_[13];
        const u32 reserved = u16_at(sector_ + 14);
        const u32 fats = sector_[16];
        const u32 root_entries = u16_at(sector_ + 17);
        const u32 total16 = u16_at(sector_ + 19);
        const u32 fat_size16 = u16_at(sector_ + 22);
        const u32 total32 = u32_at(sector_ + 32);
        fat_size_ = u32_at(sector_ + 36);
        root_cluster_ = u32_at(sector_ + 44);

        if (root_entries != 0 || fat_size16 != 0 || fat_size_ == 0) {
            return Fat32Error::NotFat32;
        }
        const u32 total = total16 != 0 ? total16 : total32;
        if (bytes_per_sector != sector_bytes || sectors_per_cluster_ == 0 ||
            (sectors_per_cluster_ & (sectors_per_cluster_ - 1)) != 0 || reserved == 0 ||
            fats == 0 || fats > 4) {
            return Fat32Error::BadGeometry;
        }
        fat_start_ = reserved;
        const u64 data_start = u64{reserved} + u64{fats} * fat_size_;
        if (data_start >= total) {
            return Fat32Error::BadGeometry;
        }
        data_start_ = static_cast<u32>(data_start);
        cluster_count_ = (total - data_start_) / sectors_per_cluster_;
        // Every cluster needs its four bytes in the FAT, past the two
        // reserved entries.
        const u64 fat_entries = u64{fat_size_} * (sector_bytes_ / 4);
        if (cluster_count_ == 0 || fat_entries < u64{cluster_count_} + 2 ||
            !valid_cluster(root_cluster_)) {
            return Fat32Error::BadGeometry;
        }
        mounted_ = true;
        return Fat32Error::Ok;
    }

    u32 cluster_bytes() const { return sectors_per_cluster_ * sector_bytes_; }

    // Looks a name such as "KERNEL.ELF" up in the root directory.
    Fat32Error find_in_root(const char* name, Fat32File& out) {
        if (!mounted_) {
            return Fat32Error::BadGeometry;
        }
        char wanted[11];
        if (!short_name(name, wanted)) {
            return Fat32Error::NotFound;
        }
        u32 cluster = root_cluster_;
        for (u32 visited = 0; visited <= cluster_count_; ++visited) {
            for (u32 s = 0; s < sectors_per_cluster_; ++s) {
                if (!device_.read(device_.ctx, cluster_lba(cluster) + s, 1, sector_)) {
                    return Fat32Error::ReadFailed;
                }
                for (u32 at = 0; at < sector_bytes_; at += 32) {
                    const u8* entry = sector_ + at;
                    if (entry[0] == 0x00) {
                        return Fat32Error::NotFound;
                    }
                    const u8 attributes = entry[11];
                    if (entry[0] == 0xE5 || (attributes & 0x0F) == 0x0F ||
                        (attributes & 0x08) != 0 || !same_name(entry, wanted)) {
                        continue;
                    }
                    if ((attributes & 0x10) != 0) {
                        return Fat32Error::IsDirectory;
                    }
                    out.first_cluster = u32{u16_at(entry + 20)} << 16 | u16_at(entry + 26);
                    out.size = u32_at(entry + 28);
                    out.attributes = attributes;
                    return Fat32Error::Ok;
                }
            }
            u32 next = 0;
            const Fat32Error error = next_cluster(cluster, next);
            if (error != Fat32Error::Ok) {
                return error;
            }
            if (next == 0) {
                return Fat32Error::NotFound;
            }
            cluster = next;
        }
        return Fat32Error::BadChain;
    }

    // Reads the whole file into dest, which holds capacity bytes. Clusters
    // that follow each other on the disk are read in one request.
    Fat32Error read_file(const Fat32File& file, u8* dest, u32 capacity) {
        if (!mounted_) {
            return Fat32Error::BadGeometry;
        }
        if (file.size > capacity) {
            return Fat32Error::TooLarge;
        }
        if (file.size == 0) {
            return Fat32Error::Ok;
        }
        if (!valid_cluster(file.first_cluster)) {
            return Fat32Error::BadChain;
        }
        const u32 cluster_size = cluster_bytes();
        u32 done = 0;
        u32 cluster = file.first_cluster;
        u32 visited = 0;
        while (done < file.size) {
            // A run of consecutive clusters, no longer than the file needs.
            const u32 run_start = cluster;
            u32 run = 1;
            u32 next = 0;
            for (;;) {
                if (++visited > cluster_count_) {
                    return Fat32Error::BadChain;
                }
                const Fat32Error error = next_cluster(cluster, next);
                if (error != Fat32Error::Ok) {
                    return error;
                }
                const u64 covered = u64{done} + u64{run} * cluster_size;
                if (next != cluster + 1 || covered >= file.size) {
                    break;
                }
                cluster = next;
                ++run;
            }
            const u32 left = file.size - done;
            const u64 run_bytes = u64{run} * cluster_size;
            const u32 bytes = run_bytes < left ? static_cast<u32>(run_bytes) : left;
            const Fat32Error error = read_run(run_start, bytes, dest + done);
            if (error != Fat32Error::Ok) {
                return error;
            }
            done += bytes;
            if (done < file.size) {
                if (next == 0) {
                    return Fat32Error::BadChain;
                }
                cluster = next;
            }
        }
        return Fat32Error::Ok;
    }

private:
    static u16 u16_at(const u8* p) { return static_cast<u16>(p[0] | p[1] << 8); }

    static u32 u32_at(const u8* p) {
        return static_cast<u32>(p[0]) | static_cast<u32>(p[1]) << 8 |
               static_cast<u32>(p[2]) << 16 | static_cast<u32>(p[3]) << 24;
    }

    static char upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; }

    // "kernel.elf" becomes "KERNEL  ELF"; false for a name that is no 8.3
    // name.
    static bool short_name(const char* name, char out[11]) {
        for (u32 i = 0; i < 11; ++i) {
            out[i] = ' ';
        }
        u32 i = 0;
        u32 at = 0;
        for (; name[i] != '\0' && name[i] != '.'; ++i) {
            if (at == 8) {
                return false;
            }
            out[at++] = upper(name[i]);
        }
        if (at == 0) {
            return false;
        }
        if (name[i] == '.') {
            ++i;
            at = 8;
            for (; name[i] != '\0'; ++i) {
                if (at == 11 || name[i] == '.') {
                    return false;
                }
                out[at++] = upper(name[i]);
            }
        }
        return true;
    }

    static bool same_name(const u8* entry, const char wanted[11]) {
        for (u32 i = 0; i < 11; ++i) {
            // 0x05 stands for a first byte of 0xE5.
            const u8 c = i == 0 && entry[0] == 0x05 ? 0xE5 : entry[i];
            if (upper(static_cast<char>(c)) != wanted[i]) {
                return false;
            }
        }
        return true;
    }

    bool valid_cluster(u32 cluster) const {
        return cluster >= 2 && cluster - 2 < cluster_count_;
    }

    u64 cluster_lba(u32 cluster) const {
        return start_ + data_start_ + u64{cluster - 2} * sectors_per_cluster_;
    }

    // The cluster after `cluster`, or 0 at the end of the chain.
    Fat32Error next_cluster(u32 cluster, u32& next) {
        const u32 entries_per_sector = sector_bytes_ / 4;
        const u32 sector = cluster / entries_per_sector;
        if (sector != fat_sector_) {
            if (!device_.read(device_.ctx, start_ + fat_start_ + sector, 1, fat_)) {
                fat_sector_ = ~0u;
                return Fat32Error::ReadFailed;
            }
            fat_sector_ = sector;
        }
        const u32 value = u32_at(fat_ + (cluster % entries_per_sector) * 4) & 0x0FFFFFFF;
        if (value >= 0x0FFFFFF8) {
            next = 0;
            return Fat32Error::Ok;
        }
        if (!valid_cluster(value)) {
            return Fat32Error::BadChain;
        }
        next = value;
        return Fat32Error::Ok;
    }

    // Reads `bytes` from the clusters starting at `cluster`; a partial last
    // sector goes through the sector buffer.
    Fat32Error read_run(u32 cluster, u32 bytes, u8* dest) {
        const u64 lba = cluster_lba(cluster);
        const u32 whole = bytes / sector_bytes_;
        const u32 tail = bytes % sector_bytes_;
        if (whole > 0 && !device_.read(device_.ctx, lba, whole, dest)) {
            return Fat32Error::ReadFailed;
        }
        if (tail > 0) {
            if (!device_.read(device_.ctx, lba + whole, 1, sector_)) {
                return Fat32Error::ReadFailed;
            }
            for (u32 i = 0; i < tail; ++i) {
                dest[whole * sector_bytes_ + i] = sector_[i];
            }
        }
        return Fat32Error::Ok;
    }

    Fat32Device device_{};
    u64 start_ = 0;
    u32 sector_bytes_ = 512;
    u32 sectors_per_cluster_ = 0;
    u32 fat_start_ = 0;
    u32 fat_size_ = 0;
    u32 data_start_ = 0;
    u32 cluster_count_ = 0;
    u32 root_cluster_ = 0;
    u32 fat_sector_ = ~0u;
    bool mounted_ = false;
    alignas(16) u8 sector_[kMaxSectorBytes]{};
    alignas(16) u8 fat_[kMaxSectorBytes]{};
};

}
