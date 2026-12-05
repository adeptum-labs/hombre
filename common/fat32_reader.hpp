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
// directory of a FAT32 volume, such as an EFI system partition, read it
// whole and list the directory with its long names. A lookup matches the
// 8.3 short name, case-insensitively; a listing prefers the VFAT long name
// and falls back to the short one. It allocates nothing and keeps its two
// sector buffers and the long name it assembles of its own.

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

// Gets each file of a directory, by its long name when it has a valid one
// and by its 8.3 name otherwise.
using Fat32NameVisitor = void (*)(void* ctx, const char16_t* name, const Fat32File& file);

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

    // Visits the ordinary files of the root directory. A long name is used
    // when its entries are complete and match the short entry's checksum;
    // otherwise the 8.3 name, with its dot, stands in. Directories, volume
    // labels and deleted entries are skipped.
    Fat32Error list_root(Fat32NameVisitor visit, void* ctx) {
        if (!mounted_ || visit == nullptr) {
            return Fat32Error::BadGeometry;
        }
        reset_long_name();
        u32 cluster = root_cluster_;
        for (u32 visited = 0; visited <= cluster_count_; ++visited) {
            for (u32 s = 0; s < sectors_per_cluster_; ++s) {
                if (!device_.read(device_.ctx, cluster_lba(cluster) + s, 1, sector_)) {
                    return Fat32Error::ReadFailed;
                }
                for (u32 at = 0; at < sector_bytes_; at += 32) {
                    const u8* entry = sector_ + at;
                    if (entry[0] == 0x00) {
                        return Fat32Error::Ok;
                    }
                    const u8 attributes = entry[11];
                    if (entry[0] == 0xE5) {
                        reset_long_name();
                        continue;
                    }
                    if ((attributes & 0x0F) == 0x0F) {
                        add_long_entry(entry);
                        continue;
                    }
                    if ((attributes & 0x08) != 0 || (attributes & 0x10) != 0) {
                        reset_long_name();
                        continue;
                    }
                    Fat32File file;
                    file.first_cluster = u32{u16_at(entry + 20)} << 16 | u16_at(entry + 26);
                    file.size = u32_at(entry + 28);
                    file.attributes = attributes;
                    char16_t short_text[13];
                    if (long_name_complete(entry)) {
                        visit(ctx, long_name_, file);
                    } else {
                        short_name_text(entry, short_text);
                        visit(ctx, short_text, file);
                    }
                    reset_long_name();
                }
            }
            u32 next = 0;
            const Fat32Error error = next_cluster(cluster, next);
            if (error != Fat32Error::Ok) {
                return error;
            }
            if (next == 0) {
                return Fat32Error::Ok;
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

    static constexpr u32 kLongNameChars = 255;
    static constexpr u32 kLongNameEntries = kLongNameChars / 13 + 1;

    void reset_long_name() {
        long_name_active_ = false;
        long_name_checksum_ = 0;
        long_name_next_ = 0;
        long_name_end_ = 0;
    }

    // Adds one VFAT long name entry: the first carries the end-of-name flag
    // and the highest sequence number, the ones after it count down.
    bool add_long_entry(const u8* entry) {
        const u8 sequence = entry[0] & 0x1F;
        const bool last = (entry[0] & 0x40) != 0;
        if (sequence == 0 || sequence > kLongNameEntries) {
            reset_long_name();
            return false;
        }
        if (last) {
            long_name_active_ = true;
            long_name_checksum_ = entry[13];
            long_name_next_ = sequence - 1;
            long_name_end_ = sequence * 13;
        } else {
            if (!long_name_active_ || sequence != long_name_next_ ||
                entry[13] != long_name_checksum_) {
                reset_long_name();
                return false;
            }
            long_name_next_ = sequence - 1;
        }
        const u32 base = (sequence - 1) * 13;
        for (u32 chunk = 0; chunk < 3; ++chunk) {
            const u32 offset = chunk == 0 ? 1 : chunk == 1 ? 14 : 28;
            const u32 start = chunk == 0 ? 0 : chunk == 1 ? 5 : 11;
            const u32 chars = chunk == 0 ? 5 : chunk == 1 ? 6 : 2;
            for (u32 i = 0; i < chars; ++i) {
                const u32 index = base + start + i;
                const u16 c = u16_at(entry + offset + i * 2);
                if (index >= kLongNameChars) {
                    if (c != 0) {
                        reset_long_name();
                        return false;
                    }
                    continue;
                }
                long_name_[index] = static_cast<char16_t>(c);
            }
        }
        return true;
    }

    // The VFAT checksum of the eleven name bytes a long name belongs to.
    static u8 short_name_checksum(const u8* entry) {
        u8 sum = 0;
        for (u32 i = 0; i < 11; ++i) {
            sum = static_cast<u8>(((sum & 1) << 7) + (sum >> 1) + entry[i]);
        }
        return sum;
    }

    bool long_name_complete(const u8* short_entry) {
        if (!long_name_active_ || long_name_next_ != 0 ||
            short_name_checksum(short_entry) != long_name_checksum_) {
            return false;
        }
        long_name_[long_name_end_ < kLongNameChars ? long_name_end_ : kLongNameChars] = u'\0';
        return long_name_[0] != u'\0';
    }

    // The short entry's 8.3 name with its dot, trailing spaces dropped.
    static void short_name_text(const u8* entry, char16_t* out) {
        u32 base = 8;
        while (base > 0 && entry[base - 1] == ' ') {
            --base;
        }
        u32 extension = 3;
        while (extension > 0 && entry[8 + extension - 1] == ' ') {
            --extension;
        }
        u32 at = 0;
        for (u32 i = 0; i < base; ++i) {
            const u8 c = i == 0 && entry[0] == 0x05 ? 0xE5 : entry[i];
            out[at++] = static_cast<char16_t>(c);
        }
        if (extension > 0) {
            out[at++] = u'.';
            for (u32 i = 0; i < extension; ++i) {
                out[at++] = static_cast<char16_t>(entry[8 + i]);
            }
        }
        out[at] = u'\0';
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
    bool long_name_active_ = false;
    u8 long_name_checksum_ = 0;
    u8 long_name_next_ = 0;
    u32 long_name_end_ = 0;
    char16_t long_name_[kLongNameChars + 1]{};
    alignas(16) u8 sector_[kMaxSectorBytes]{};
    alignas(16) u8 fat_[kMaxSectorBytes]{};
};

}
