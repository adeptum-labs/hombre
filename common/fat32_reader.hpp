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

// A small read-only FAT16 and FAT32 reader: enough to find a file, list a
// directory with its long names and read a file whole or in ranges, such as
// the floppy images on a USB stick. The FAT type is the one the Microsoft
// specification derives from the cluster count. A lookup matches the 8.3
// short name, case-insensitively; a listing prefers the VFAT long name and
// falls back to the short one. It allocates nothing and keeps its two sector
// buffers and the long name it assembles of its own.

// Reads `count` sectors of the disk from `lba` into dest, or writes them
// from src through write; false on an I/O error.
struct Fat32Device {
    bool (*read)(void* ctx, u64 lba, u32 count, void* dest);
    void* ctx;
    bool (*write)(void* ctx, u64 lba, u32 count, const void* src) = nullptr;  // null: read-only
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
        return "not a FAT16 or FAT32 volume";
    case Fat32Error::BadGeometry:
        return "bad FAT volume geometry";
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
    // The entry's last write as FAT stores it (local time): the date as
    // year-1980 << 9 | month << 5 | day, the time as hour << 11 | minute << 5
    // | second / 2. Both 0 for the root and for a file found by no entry.
    u16 write_date = 0;
    u16 write_time = 0;
};

// Where the parts of a mounted volume lie, in sectors counted from the
// start of the partition.
struct FatGeometry {
    bool fat16;
    u32 sector_bytes, sectors_per_cluster, fats, fat_start, fat_size;
    u32 root_start, root_sectors, root_entries, root_cluster, data_start, cluster_count;
    u32 fsinfo_sector;  // FAT32 BPB offset 48; 0 on FAT16 or when 0 or 0xFFFF
    bool one_fat_active;  // FAT32 with mirroring off: the first FAT may be stale
    u64 partition_lba;
};

// Gets each file of a directory, by its long name when it has a valid one
// and by its 8.3 name otherwise.
using Fat32NameVisitor = void (*)(void* ctx, const char16_t* name, const Fat32File& file);

// Gets each file and directory of a directory, named the same way.
using Fat32DirVisitor = Fat32NameVisitor;

// "hombre.cfg" becomes "HOMBRE  CFG"; false for no name, a base name over
// 8 or an extension over 3 characters, or a character outside
// A-Z 0-9 _ - ! # $ % & ' ( ) @ ^ ` { } ~.
inline bool fat_short_name(const char* name, char (&out)[11]) {
    const auto fold = [](char c) {
        const char up = c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
        const bool allowed = (up >= 'A' && up <= 'Z') || (up >= '0' && up <= '9') ||
                             up == '_' || up == '-' || up == '!' || up == '#' || up == '$' ||
                             up == '%' || up == '&' || up == '\'' || up == '(' || up == ')' ||
                             up == '@' || up == '^' || up == '`' || up == '{' || up == '}' ||
                             up == '~';
        return allowed ? up : '\0';
    };
    for (u32 i = 0; i < 11; ++i) {
        out[i] = ' ';
    }
    u32 i = 0;
    u32 at = 0;
    for (; name[i] != '\0' && name[i] != '.'; ++i) {
        const char c = fold(name[i]);
        if (at == 8 || c == '\0') {
            return false;
        }
        out[at++] = c;
    }
    if (at == 0) {
        return false;
    }
    if (name[i] == '.') {
        ++i;
        at = 8;
        for (; name[i] != '\0'; ++i) {
            const char c = fold(name[i]);
            if (at == 11 || c == '\0') {
                return false;
            }
            out[at++] = c;
        }
    }
    return true;
}

// The volume serial of a boot sector: the FAT32 one (16-bit FAT size 0 and
// 0x29 at 66) at 67, else the FAT16 one (0x29 at 38) at 39. False without
// the 0x55AA signature at 510.
inline bool fat_boot_sector_serial(const u8* sector, u32& serial) {
    if (sector[510] != 0x55 || sector[511] != 0xAA) {
        return false;
    }
    if (sector[22] == 0 && sector[23] == 0 && sector[66] == 0x29) {
        serial = static_cast<u32>(sector[67]) | static_cast<u32>(sector[68]) << 8 |
                 static_cast<u32>(sector[69]) << 16 | static_cast<u32>(sector[70]) << 24;
        return true;
    }
    if (sector[38] != 0x29) {
        return false;
    }
    serial = static_cast<u32>(sector[39]) | static_cast<u32>(sector[40]) << 8 |
             static_cast<u32>(sector[41]) << 16 | static_cast<u32>(sector[42]) << 24;
    return true;
}

class Fat32Reader {
public:
    static constexpr u32 kMaxSectorBytes = 4096;

    // Reads the boot sector of the volume that starts at partition_lba on
    // a disk of sector_bytes sectors. A boot sector laid out for FAT32 (no
    // 16-bit FAT size, no fixed root directory and the FAT32 extended boot
    // signature) is FAT32 whatever its cluster count, as some tools write
    // small FAT32 volumes. Otherwise the FAT type follows the cluster count
    // the Microsoft specification defines: fewer than 4085 clusters is FAT12,
    // which is refused, fewer than 65525 is FAT16 and the rest is FAT32.
    Fat32Error mount(const Fat32Device& device, u64 partition_lba, u32 sector_bytes) {
        device_ = device;
        start_ = partition_lba;
        mounted_ = false;
        fat16_ = false;
        fats_ = 0;
        fsinfo_sector_ = 0;
        serial_ = 0;
        serial_known_ = false;
        fat_sector_ = ~0u;
        cached_first_cluster_ = 0;
        cached_size_ = 0;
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
        serial_known_ = fat_boot_sector_serial(sector_, serial_);
        const u32 bytes_per_sector = u16_at(sector_ + 11);
        sectors_per_cluster_ = sector_[13];
        const u32 reserved = u16_at(sector_ + 14);
        const u32 fats = sector_[16];
        const u32 root_entries = u16_at(sector_ + 17);
        const u32 total16 = u16_at(sector_ + 19);
        const u32 fat_size16 = u16_at(sector_ + 22);
        const u32 total32 = u32_at(sector_ + 32);
        const u32 fat_size32 = u32_at(sector_ + 36);
        const u32 root_cluster = u32_at(sector_ + 44);
        const u32 fsinfo = u16_at(sector_ + 48);

        if (bytes_per_sector != sector_bytes || sectors_per_cluster_ == 0 ||
            (sectors_per_cluster_ & (sectors_per_cluster_ - 1)) != 0 || reserved == 0 ||
            fats == 0 || fats > 4) {
            return Fat32Error::BadGeometry;
        }
        // A FAT16 volume has a fixed root directory after the FATs, counted
        // in the data area the cluster count divides; a FAT32 volume has none.
        const u32 fat_size = fat_size16 != 0 ? fat_size16 : fat_size32;
        const u32 total = total16 != 0 ? total16 : total32;
        const u32 root_sectors =
            (root_entries * 32 + bytes_per_sector - 1) / bytes_per_sector;
        if (fat_size == 0) {
            return Fat32Error::NotFat32;
        }
        const u64 data_start = u64{reserved} + u64{fats} * fat_size + root_sectors;
        if (data_start >= total) {
            return Fat32Error::BadGeometry;
        }
        const u32 cluster_count =
            static_cast<u32>((u64{total} - data_start) / sectors_per_cluster_);
        const bool fat32_layout = fat_size16 == 0 && root_entries == 0 && fat_size32 != 0 &&
                                  (sector_[kExtendedSignatureOffset] == 0x28 ||
                                   sector_[kExtendedSignatureOffset] == 0x29);
        if (!fat32_layout && cluster_count < kFat12Clusters) {
            return Fat32Error::NotFat32;
        }
        fat16_ = !fat32_layout && cluster_count < kFat16Clusters;
        if (fat16_) {
            if (root_entries == 0 || fat_size16 == 0) {
                return Fat32Error::NotFat32;
            }
        } else if (root_entries != 0 || fat_size16 != 0 || root_cluster < 2 ||
                   root_cluster - 2 >= cluster_count) {
            return Fat32Error::NotFat32;
        }
        fat_start_ = reserved;
        fats_ = fats;
        fat_size_ = fat_size;
        root_start_ = reserved + fats * fat_size;
        root_entries_ = fat16_ ? root_entries : 0;
        root_sectors_ = fat16_ ? root_sectors : 0;
        root_cluster_ = fat16_ ? 0 : root_cluster;
        data_start_ = static_cast<u32>(data_start);
        cluster_count_ = cluster_count;
        fsinfo_sector_ = fat16_ || fsinfo == 0 || fsinfo == 0xFFFF ? 0 : fsinfo;
        one_fat_active_ = !fat16_ && (sector_[40] & 0x80) != 0;
        // Every cluster needs its entry in the FAT, past the two reserved
        // ones: two bytes on FAT16, four on FAT32.
        const u32 entry_bytes = fat16_ ? 2 : 4;
        const u64 fat_entries = u64{fat_size_} * (sector_bytes_ / entry_bytes);
        if (cluster_count_ == 0 || fat_entries < u64{cluster_count_} + 2) {
            return Fat32Error::BadGeometry;
        }
        mounted_ = true;
        return Fat32Error::Ok;
    }

    FatGeometry geometry() const {
        FatGeometry out{};
        out.fat16 = fat16_;
        out.sector_bytes = sector_bytes_;
        out.sectors_per_cluster = sectors_per_cluster_;
        out.fats = fats_;
        out.fat_start = fat_start_;
        out.fat_size = fat_size_;
        out.root_start = root_start_;
        out.root_sectors = root_sectors_;
        out.root_entries = root_entries_;
        out.root_cluster = root_cluster_;
        out.data_start = data_start_;
        out.cluster_count = cluster_count_;
        out.fsinfo_sector = fsinfo_sector_;
        out.one_fat_active = one_fat_active_;
        out.partition_lba = start_;
        return out;
    }

    // The serial of the boot sector read at mount; false when it has none.
    bool volume_serial(u32& out) const {
        if (!mounted_ || !serial_known_) {
            return false;
        }
        out = serial_;
        return true;
    }

    const Fat32Device& device() const { return device_; }

    u32 cluster_bytes() const { return sectors_per_cluster_ * sector_bytes_; }

    // Looks a name such as "KERNEL.ELF" up in the root directory.
    Fat32Error find_in_root(const char* name, Fat32File& out) {
        if (!mounted_) {
            return Fat32Error::BadGeometry;
        }
        char wanted[11];
        if (!fat_short_name(name, wanted)) {
            return Fat32Error::NotFound;
        }
        RootFind find{wanted, false, Fat32File{}};
        const Fat32Error error = walk_directory(0, &find_root_entry, &find);
        if (error != Fat32Error::Ok) {
            return error;
        }
        if (!find.found) {
            return Fat32Error::NotFound;
        }
        if ((find.file.attributes & 0x10) != 0) {
            return Fat32Error::IsDirectory;
        }
        out = find.file;
        return Fat32Error::Ok;
    }

    // Visits the ordinary files of the root directory. A long name is used
    // when its entries are complete and match the short entry's checksum;
    // otherwise the 8.3 name, with its dot, stands in. Directories, volume
    // labels and deleted entries are skipped.
    Fat32Error list_root(Fat32NameVisitor visit, void* ctx) {
        if (!mounted_ || visit == nullptr) {
            return Fat32Error::BadGeometry;
        }
        NamePass pass{visit, ctx, false};
        return walk_directory(0, &pass_name, &pass);
    }

    // Visits every ordinary file and directory of dir, whose first_cluster 0
    // means the volume's root. Volume labels, deleted entries and the '.'
    // and '..' entries are skipped; names follow the same long name rules.
    Fat32Error list_dir(const Fat32File& dir, Fat32DirVisitor visit, void* ctx) {
        if (!mounted_ || visit == nullptr) {
            return Fat32Error::BadGeometry;
        }
        NamePass pass{visit, ctx, true};
        return walk_directory(dir.first_cluster, &pass_name, &pass);
    }

    // Looks a '/'-separated path up from the root. A component matches a
    // long name first and an 8.3 name after it, without regard to ASCII
    // case; a leading or trailing slash and repeated slashes are ignored,
    // and an empty path names the root.
    Fat32Error find_path(const char* path, Fat32File& out) {
        if (!mounted_) {
            return Fat32Error::BadGeometry;
        }
        Fat32File current;
        current.attributes = 0x10;
        const char* p = path;
        while (*p == '/') {
            ++p;
        }
        while (*p != '\0') {
            u32 length = 0;
            while (p[length] != '\0' && p[length] != '/') {
                ++length;
            }
            PathFind find{p, length, false, Fat32File{}, false, Fat32File{}};
            const Fat32Error error = walk_directory(current.first_cluster, &path_entry, &find);
            if (error != Fat32Error::Ok) {
                return error;
            }
            if (find.long_found) {
                current = find.long_file;
            } else if (find.short_found) {
                current = find.short_file;
            } else {
                return Fat32Error::NotFound;
            }
            p += length;
            while (*p == '/') {
                ++p;
            }
            if (*p != '\0' && (current.attributes & 0x10) == 0) {
                return Fat32Error::NotFound;
            }
        }
        out = current;
        return Fat32Error::Ok;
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

    // Reads up to length bytes at offset from the file into dest and counts
    // them in got; a range that runs past the file ends at its size. The
    // chain is walked from the start or, for a range past the last one, from
    // the cluster that read left off at. Clusters that follow each other on
    // the disk are read in one request.
    Fat32Error read_at(const Fat32File& file, u32 offset, u8* dest, u32 length, u32& got) {
        got = 0;
        if (!mounted_) {
            return Fat32Error::BadGeometry;
        }
        if (offset >= file.size || length == 0) {
            return Fat32Error::Ok;
        }
        if (dest == nullptr) {
            return Fat32Error::BadGeometry;
        }
        if (!valid_cluster(file.first_cluster)) {
            return Fat32Error::BadChain;
        }
        const u32 left = file.size - offset;
        const u32 want = length < left ? length : left;
        const u32 cluster_size = cluster_bytes();
        const u32 start_index = offset / cluster_size;

        u32 index = 0;
        u32 cluster = file.first_cluster;
        if (cached_first_cluster_ == file.first_cluster && cached_size_ == file.size &&
            cached_index_ <= start_index) {
            index = cached_index_;
            cluster = cached_cluster_;
        }
        u32 visited = 0;
        while (index < start_index) {
            if (++visited > cluster_count_) {
                return Fat32Error::BadChain;
            }
            u32 next = 0;
            const Fat32Error error = next_cluster(cluster, next);
            if (error != Fat32Error::Ok) {
                return error;
            }
            if (next == 0) {
                return Fat32Error::BadChain;
            }
            cluster = next;
            ++index;
        }

        u32 done = 0;
        while (done < want) {
            const u32 within = (offset + done) % cluster_size;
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
                const u64 covered = u64{done} + u64{run} * cluster_size - within;
                if (next != cluster + 1 || covered >= want) {
                    break;
                }
                cluster = next;
                ++run;
            }
            const u64 run_bytes = u64{run} * cluster_size - within;
            const u32 bytes = run_bytes < want - done ? static_cast<u32>(run_bytes) : want - done;
            const Fat32Error error = read_bytes(cluster_lba(run_start), within, bytes, dest + done);
            if (error != Fat32Error::Ok) {
                return error;
            }
            cached_first_cluster_ = file.first_cluster;
            cached_size_ = file.size;
            cached_index_ = index + run - 1;
            cached_cluster_ = run_start + run - 1;
            done += bytes;
            got = done;
            if (done < want) {
                if (next == 0) {
                    return Fat32Error::BadChain;
                }
                cluster = next;
                index += run;
            }
        }
        return Fat32Error::Ok;
    }

    // The device LBA of the sector holding byte offset of the file, out to
    // the end of its last cluster. NotFound past that, BadChain for a
    // broken chain.
    Fat32Error file_sector(const Fat32File& file, u32 offset, u64& lba) {
        if (!mounted_) {
            return Fat32Error::BadGeometry;
        }
        const u32 cluster_size = cluster_bytes();
        const u32 clusters = file.size == 0 ? 0 : (file.size - 1) / cluster_size + 1;
        const u32 index = offset / cluster_size;
        if (index >= clusters) {
            return Fat32Error::NotFound;
        }
        if (!valid_cluster(file.first_cluster)) {
            return Fat32Error::BadChain;
        }
        u32 cluster = file.first_cluster;
        for (u32 i = 0; i < index; ++i) {
            u32 next = 0;
            const Fat32Error error = next_cluster(cluster, next);
            if (error != Fat32Error::Ok) {
                return error;
            }
            if (next == 0) {
                return Fat32Error::BadChain;
            }
            cluster = next;
        }
        lba = cluster_lba(cluster) + (offset % cluster_size) / sector_bytes_;
        return Fat32Error::Ok;
    }

    // A writer changed the FAT: drop the cached sector and cluster chain.
    void forget_cache() {
        fat_sector_ = ~0u;
        cached_first_cluster_ = 0;
        cached_size_ = 0;
    }

private:
    static u16 u16_at(const u8* p) { return static_cast<u16>(p[0] | p[1] << 8); }

    static u32 u32_at(const u8* p) {
        return static_cast<u32>(p[0]) | static_cast<u32>(p[1]) << 8 |
               static_cast<u32>(p[2]) << 16 | static_cast<u32>(p[3]) << 24;
    }

    static constexpr u32 kLongNameChars = 255;
    static constexpr u32 kLongNameEntries = kLongNameChars / 13 + 1;
    static constexpr u32 kEntryBytes = 32;
    // The cluster counts at which the Microsoft specification puts the FAT
    // type boundaries between FAT12, FAT16 and FAT32.
    static constexpr u32 kFat12Clusters = 4085;
    // The boot signature of the FAT32 extended boot record.
    static constexpr u32 kExtendedSignatureOffset = 66;
    static constexpr u32 kFat16Clusters = 65525;

    // What find_in_root looks for and what it found.
    struct RootFind {
        const char* wanted;
        bool found;
        Fat32File file;
    };

    // One path component being looked for: a long name match wins over a
    // short name match seen earlier in the directory.
    struct PathFind {
        const char* component;
        u32 length;
        bool long_found;
        Fat32File long_file;
        bool short_found;
        Fat32File short_file;
    };

    // A visitor for the public listings and whether directories go to it.
    struct NamePass {
        Fat32NameVisitor visit;
        void* ctx;
        bool directories;
    };

    // Visits one directory entry, with its long name when it has a valid one
    // and always with its 8.3 name; false stops the walk.
    using WalkVisitor = bool (*)(void* ctx, const u8* entry, const char16_t* long_name,
                                 const char16_t* short_name, const Fat32File& file);

    static bool pass_name(void* ctx, const u8*, const char16_t* long_name,
                          const char16_t* short_name, const Fat32File& file) {
        NamePass& pass = *static_cast<NamePass*>(ctx);
        if (!pass.directories && (file.attributes & 0x10) != 0) {
            return true;
        }
        pass.visit(pass.ctx, long_name != nullptr ? long_name : short_name, file);
        return true;
    }

    static bool find_root_entry(void* ctx, const u8* entry, const char16_t*, const char16_t*,
                                const Fat32File& file) {
        RootFind& find = *static_cast<RootFind*>(ctx);
        if (!same_name(entry, find.wanted)) {
            return true;
        }
        find.found = true;
        find.file = file;
        return false;
    }

    static bool same_component(const char16_t* name, const char* text, u32 length) {
        for (u32 i = 0; i < length; ++i) {
            if (name[i] == u'\0' || name[i] > 0x7F) {
                return false;
            }
            if (upper(static_cast<char>(name[i])) != upper(text[i])) {
                return false;
            }
        }
        return name[length] == u'\0';
    }

    static bool path_entry(void* ctx, const u8*, const char16_t* long_name,
                           const char16_t* short_name, const Fat32File& file) {
        PathFind& find = *static_cast<PathFind*>(ctx);
        if (long_name != nullptr && same_component(long_name, find.component, find.length)) {
            find.long_found = true;
            find.long_file = file;
            return false;
        }
        if (!find.short_found && same_component(short_name, find.component, find.length)) {
            find.short_found = true;
            find.short_file = file;
        }
        return true;
    }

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

    // The short entry's 8.3 name with its dot, trailing spaces dropped. The
    // case bits Windows NT keeps in byte 12 of the entry, 0x08 for the base
    // name and 0x10 for the extension, show a name saved in lower case,
    // such as "games", as it was saved rather than as "GAMES".
    static void short_name_text(const u8* entry, char16_t* out) {
        const auto shown = [](u8 c, bool lower) {
            return static_cast<char16_t>(lower && c >= 'A' && c <= 'Z' ? c + 32 : c);
        };
        const bool lower_base = (entry[12] & 0x08) != 0;
        const bool lower_extension = (entry[12] & 0x10) != 0;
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
            out[at++] = shown(c, lower_base);
        }
        if (extension > 0) {
            out[at++] = u'.';
            for (u32 i = 0; i < extension; ++i) {
                out[at++] = shown(entry[8 + i], lower_extension);
            }
        }
        out[at] = u'\0';
    }

    static char upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; }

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

    // Visits the entries of one directory sector; false when the directory
    // ends before the sector does.
    bool walk_sector(const u8* entries, u32 count, WalkVisitor visit, void* ctx, bool& stop) {
        for (u32 n = 0; n < count; ++n) {
            const u8* entry = entries + n * kEntryBytes;
            if (entry[0] == 0x00) {
                return false;
            }
            if (entry[0] == 0xE5) {
                reset_long_name();
                continue;
            }
            const u8 attributes = entry[11];
            if ((attributes & 0x0F) == 0x0F) {
                add_long_entry(entry);
                continue;
            }
            if ((attributes & 0x08) != 0 || entry[0] == '.') {
                reset_long_name();
                continue;
            }
            Fat32File file;
            file.first_cluster = u32{u16_at(entry + 20)} << 16 | u16_at(entry + 26);
            file.size = u32_at(entry + 28);
            file.attributes = attributes;
            file.write_time = u16_at(entry + 22);
            file.write_date = u16_at(entry + 24);
            char16_t short_text[13];
            short_name_text(entry, short_text);
            const bool has_long = long_name_complete(entry);
            const bool more = visit(ctx, entry, has_long ? long_name_ : nullptr, short_text, file);
            reset_long_name();
            if (!more) {
                stop = true;
                return true;
            }
        }
        return true;
    }

    // Walks a directory whose first_cluster 0 means the volume's root, in
    // either FAT's layout. The chain bound ends a looping directory.
    Fat32Error walk_directory(u32 first_cluster, WalkVisitor visit, void* ctx) {
        reset_long_name();
        if (first_cluster == 0) {
            if (fat16_) {
                return walk_fixed_root(visit, ctx);
            }
            first_cluster = root_cluster_;
        }
        const u32 entries_per_sector = sector_bytes_ / kEntryBytes;
        u32 cluster = first_cluster;
        if (!valid_cluster(cluster)) {
            return Fat32Error::BadChain;
        }
        for (u32 visited = 0; visited <= cluster_count_; ++visited) {
            for (u32 s = 0; s < sectors_per_cluster_; ++s) {
                if (!device_.read(device_.ctx, cluster_lba(cluster) + s, 1, sector_)) {
                    return Fat32Error::ReadFailed;
                }
                bool stop = false;
                const bool more = walk_sector(sector_, entries_per_sector, visit, ctx, stop);
                if (stop || !more) {
                    return Fat32Error::Ok;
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

    // The fixed root directory of a FAT16 volume, whose entry count bounds
    // the walk rather than a cluster chain.
    Fat32Error walk_fixed_root(WalkVisitor visit, void* ctx) {
        const u32 entries_per_sector = sector_bytes_ / kEntryBytes;
        u32 remaining = root_entries_;
        for (u32 s = 0; s < root_sectors_ && remaining > 0; ++s) {
            if (!device_.read(device_.ctx, start_ + root_start_ + s, 1, sector_)) {
                return Fat32Error::ReadFailed;
            }
            const u32 count = remaining < entries_per_sector ? remaining : entries_per_sector;
            bool stop = false;
            const bool more = walk_sector(sector_, count, visit, ctx, stop);
            if (stop || !more) {
                return Fat32Error::Ok;
            }
            remaining -= count;
        }
        return Fat32Error::Ok;
    }

    // The cluster after `cluster`, or 0 at the end of the chain. A FAT16
    // entry is sixteen bits and its end of chain starts at 0xFFF8.
    Fat32Error next_cluster(u32 cluster, u32& next) {
        const u32 entry_bytes = fat16_ ? 2 : 4;
        const u32 entries_per_sector = sector_bytes_ / entry_bytes;
        const u32 sector = cluster / entries_per_sector;
        if (sector != fat_sector_) {
            if (!device_.read(device_.ctx, start_ + fat_start_ + sector, 1, fat_)) {
                fat_sector_ = ~0u;
                return Fat32Error::ReadFailed;
            }
            fat_sector_ = sector;
        }
        const u8* entry = fat_ + (cluster % entries_per_sector) * entry_bytes;
        const u32 value = fat16_ ? u16_at(entry) : u32_at(entry) & 0x0FFFFFFF;
        const u32 end_of_chain = fat16_ ? 0xFFF8 : 0x0FFFFFF8;
        if (value >= end_of_chain) {
            next = 0;
            return Fat32Error::Ok;
        }
        if (!valid_cluster(value)) {
            return Fat32Error::BadChain;
        }
        next = value;
        return Fat32Error::Ok;
    }

    // Reads `bytes` at `skip` bytes into the sectors starting at `lba`; the
    // parts of the first and last sector go through the sector buffer.
    Fat32Error read_bytes(u64 lba, u32 skip, u32 bytes, u8* dest) {
        u32 within = skip % sector_bytes_;
        u64 sector = lba + skip / sector_bytes_;
        u32 done = 0;
        if (within != 0) {
            if (!device_.read(device_.ctx, sector, 1, sector_)) {
                return Fat32Error::ReadFailed;
            }
            const u32 take = bytes < sector_bytes_ - within ? bytes : sector_bytes_ - within;
            for (u32 i = 0; i < take; ++i) {
                dest[i] = sector_[within + i];
            }
            done = take;
            ++sector;
        }
        const u32 whole = (bytes - done) / sector_bytes_;
        if (whole > 0) {
            if (!device_.read(device_.ctx, sector, whole, dest + done)) {
                return Fat32Error::ReadFailed;
            }
            done += whole * sector_bytes_;
            sector += whole;
        }
        if (done < bytes) {
            if (!device_.read(device_.ctx, sector, 1, sector_)) {
                return Fat32Error::ReadFailed;
            }
            for (u32 i = 0; done < bytes; ++done, ++i) {
                dest[done] = sector_[i];
            }
        }
        return Fat32Error::Ok;
    }

    // Reads `bytes` from the clusters starting at `cluster`.
    Fat32Error read_run(u32 cluster, u32 bytes, u8* dest) {
        return read_bytes(cluster_lba(cluster), 0, bytes, dest);
    }

    Fat32Device device_{};
    u64 start_ = 0;
    u32 sector_bytes_ = 512;
    u32 sectors_per_cluster_ = 0;
    u32 fats_ = 0;
    u32 fat_start_ = 0;
    u32 fat_size_ = 0;
    u32 data_start_ = 0;
    u32 cluster_count_ = 0;
    u32 root_cluster_ = 0;
    u32 root_start_ = 0;
    u32 root_entries_ = 0;
    u32 root_sectors_ = 0;
    u32 fat_sector_ = ~0u;
    u32 fsinfo_sector_ = 0;
    bool one_fat_active_ = false;
    u32 serial_ = 0;
    u32 cached_first_cluster_ = 0;
    u32 cached_size_ = 0;
    u32 cached_index_ = 0;
    u32 cached_cluster_ = 0;
    bool mounted_ = false;
    bool fat16_ = false;
    bool serial_known_ = false;
    bool long_name_active_ = false;
    u8 long_name_checksum_ = 0;
    u8 long_name_next_ = 0;
    u32 long_name_end_ = 0;
    char16_t long_name_[kLongNameChars + 1]{};
    alignas(16) u8 sector_[kMaxSectorBytes]{};
    alignas(16) u8 fat_[kMaxSectorBytes]{};
};

}
