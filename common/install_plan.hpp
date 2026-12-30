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
#include "format.hpp"
#include "pc_partitions.hpp"
#include "types.hpp"

namespace hombre {

// Copies the image the machine booted from onto another disk. An MBR image
// is copied through the end of its last partition; a GPT image also gets a
// backup table that fits the target, and its protective MBR covers the
// target. Extended MBR partitions are not copied, no image larger than 1 GiB
// is copied, and nothing is written before the whole source table has been
// read and checked.
//
// Most of a boot medium is free space, and the firmware of a PC may move only
// a few hundred KiB a second. When the image's one partition is a FAT32
// volume, a run that holds nothing but free clusters is neither read nor
// written: the target keeps what it held there, as after a deleted file.
//
// The read and write callbacks move runs of up to install_chunk_sectors 512
// byte sectors, and buffer is a caller supplied area of install_buffer_bytes.
// Sector 0 of the target is zeroed before the copy and written last, so an
// install that stops part way leaves a disk that does not boot. Every write
// is read back and compared. A run that fails is gone through again a sector
// at a time, which names the sector at fault.

enum class InstallTable : u8 {
    Mbr,
    Gpt,
};

enum class InstallResult : u8 {
    Ok,
    NoSignature,      // source sector 0 has no 0x55AA
    BadMbr,           // an extended or unusable primary MBR entry
    BadGpt,           // the source's primary GPT is not understood
    NoPartition,      // the source table has no used entry
    TooLarge,         // the image reaches past 1 GiB
    SourceTooShort,   // the boot medium is shorter than its table says
    TargetTooSmall,   // the target cannot hold the image and a GPT's backup
    SourceReadError,  // the source could not be read at failed_sector
    TargetReadError,  // the target could not be read at failed_sector
    TargetWriteError, // the target could not be written at failed_sector
    VerifyError,      // the target did not read back what was written
};

struct InstallOutcome {
    InstallResult result = InstallResult::NoSignature;
    InstallTable table = InstallTable::Mbr;
    u64 extent = 0;        // image sectors, sector 0 included
    u64 failed_sector = 0; // set by the read, write and verify errors
    // The first sector of the one partition in the table; 0 when there are
    // more.
    u64 only_partition = 0;
    // Set when the first write to the target is attempted, which is the
    // zeroing of sector 0.
    bool target_touched = false;

    bool ok() const { return result == InstallResult::Ok; }
};

// Reads count sectors; false on an I/O error.
using InstallRead = bool (*)(void* ctx, u64 sector, u32 count, u8* out);
// Writes count sectors; false on an I/O error.
using InstallWrite = bool (*)(void* ctx, u64 sector, u32 count, const u8* in);
// Called after each run copied or passed over, with the sectors done so far
// out of total.
using InstallProgress = void (*)(void* ctx, u64 done, u64 total);

struct InstallSource {
    InstallRead read;
    void* ctx;
    u64 sectors = 0;  // size of the boot medium, 0 when unknown
};

struct InstallTarget {
    InstallRead read;
    InstallWrite write;
    void* ctx;
};

inline constexpr u64 install_max_sectors = 2097152;
// A GPT's backup header and its 32 sector entry array.
inline constexpr u64 install_gpt_tail_sectors = 33;
inline constexpr u64 install_sector_bytes = 512;
inline constexpr u32 install_chunk_sectors = 64;
// A bit for each run of the largest image.
inline constexpr u32 install_map_bytes =
    static_cast<u32>(install_max_sectors / install_chunk_sectors / 8);
// One run being copied, after it the same run read back, and the map of the
// runs to copy.
inline constexpr u32 install_buffer_bytes =
    static_cast<u32>(2 * install_chunk_sectors * install_sector_bytes) + install_map_bytes;

inline const char* install_result_text(InstallResult result) {
    switch (result) {
    case InstallResult::Ok: return "ok";
    case InstallResult::NoSignature: return "the boot medium has no partition table";
    case InstallResult::BadMbr: return "the boot medium's partition table cannot be copied";
    case InstallResult::BadGpt: return "the boot medium's GPT cannot be copied";
    case InstallResult::NoPartition: return "the boot medium has no used partition";
    case InstallResult::TooLarge: return "the boot medium is larger than 1 GiB";
    case InstallResult::SourceTooShort:
        return "the boot medium is shorter than its partition table says";
    case InstallResult::TargetTooSmall: return "the target is too small";
    case InstallResult::SourceReadError: return "cannot read the boot medium";
    case InstallResult::TargetReadError: return "cannot read back the target";
    case InstallResult::TargetWriteError: return "cannot write the target";
    case InstallResult::VerifyError: return "the target did not read back what was written";
    }
    return "unknown error";
}

enum class InstallPartitionTable : u8 {
    None,
    Mbr,
    Gpt,
};

// What the target's sector 0 says. A protective entry marks GPT; otherwise
// the MBR signature marks MBR.
inline InstallPartitionTable partition_table_kind(const u8* sector) {
    if (sector == nullptr) {
        return InstallPartitionTable::None;
    }
    if (pc_partitions_detail::mbr_protective(sector)) {
        return InstallPartitionTable::Gpt;
    }
    if (pc_partitions_detail::mbr_signature(sector)) {
        return InstallPartitionTable::Mbr;
    }
    return InstallPartitionTable::None;
}

inline const char* partition_table_text(InstallPartitionTable table) {
    switch (table) {
    case InstallPartitionTable::None: return "no partition table";
    case InstallPartitionTable::Mbr: return "MBR";
    case InstallPartitionTable::Gpt: return "GPT";
    }
    return "no partition table";
}

// Collects the text typed at the erase question. Its length counts every
// character, so a line that was typed long and then shortened to three
// characters is still read as YES.
struct YesLine {
    static constexpr u32 kCapacity = 32;
    char text[kCapacity]{};
    u32 length = 0;

    void push(char c) {
        if (length < kCapacity) {
            text[length] = c;
        }
        ++length;
    }

    bool backspace() {
        if (length == 0) {
            return false;
        }
        --length;
        return true;
    }

    bool is_yes() const {
        return length == 3 && text[0] == 'Y' && text[1] == 'E' && text[2] == 'S';
    }
};

namespace install_detail {

using pc_partitions_detail::gpt_entry_bytes;
using pc_partitions_detail::mbr_entries;
using pc_partitions_detail::mbr_entry_base;
using pc_partitions_detail::mbr_entry_bytes;
using pc_partitions_detail::sector_bytes;
inline constexpr u32 gpt_entries_max = 128;

// A fixed output buffer for the short device descriptions.
class Text {
public:
    Text(char* out, usize capacity) : out_(out), capacity_(capacity) {
        if (capacity_ != 0) {
            out_[0] = '\0';
        }
    }

    Text& add(const char* text) {
        for (; *text != '\0' && length_ + 1 < capacity_; ++text) {
            out_[length_++] = *text;
        }
        if (capacity_ != 0) {
            out_[length_] = '\0';
        }
        return *this;
    }

    Text& add_dec(u64 value) {
        char digits[21];
        if (format_u64(digits, sizeof digits, value, 10) != 0) {
            add(digits);
        }
        return *this;
    }

private:
    char* out_;
    usize capacity_;
    usize length_ = 0;
};

inline void put_le32(u8* p, u32 value) {
    p[0] = static_cast<u8>(value);
    p[1] = static_cast<u8>(value >> 8);
    p[2] = static_cast<u8>(value >> 16);
    p[3] = static_cast<u8>(value >> 24);
}

inline void put_le64(u8* p, u64 value) {
    put_le32(p, static_cast<u32>(value));
    put_le32(p + 4, static_cast<u32>(value >> 32));
}

// The header CRC covers HeaderSize bytes with the CRC field read as zero.
inline void seal_gpt_header(u8* header) {
    const u32 bytes = pc_partitions_detail::le32(header + 12);
    put_le32(header + 16, 0);
    put_le32(header + 16, pc_partitions_detail::crc32(header, bytes));
}

using pc_partitions_detail::GptHeader;
using pc_partitions_detail::GptRead;

// Reads the primary header, which must be one the installer can copy: in
// sector 1, with an array of at most 128 entries of 128 bytes.
inline GptRead read_gpt_header(const InstallSource& source, u8* sector, GptHeader& out,
                               u64& failed_sector) {
    failed_sector = 1;
    if (!source.read(source.ctx, 1, 1, sector)) {
        return GptRead::Io;
    }
    if (!pc_partitions_detail::parse_gpt_header(sector, out) || out.my_lba != 1 ||
        out.entry_lba == 0 || out.entry_count > gpt_entries_max ||
        out.entry_size != gpt_entry_bytes) {
        return GptRead::Bad;
    }
    return GptRead::Ok;
}

inline u64 gpt_array_sectors(const GptHeader& header) {
    return (u64{header.entry_count} * gpt_entry_bytes + sector_bytes - 1) / sector_bytes;
}

// Reads the primary entry array a sector at a time, checking its CRC and
// remembering the last LBA any used entry reaches and where the only one
// starts, 0 when several are used. Entry size and the start of the array are
// sector aligned, so each entry lies in one sector.
inline GptRead read_gpt_entries(const InstallSource& source, const GptHeader& header, u8* sector,
                                bool& used, u64& only_first, u64& last_lba,
                                u64& failed_sector) {
    const u64 bytes = u64{header.entry_count} * gpt_entry_bytes;
    u32 crc = 0xFFFFFFFFu;
    u64 done = 0;
    used = false;
    only_first = 0;
    last_lba = 0;
    while (done < bytes) {
        const u64 at = header.entry_lba + done / sector_bytes;
        if (!source.read(source.ctx, at, 1, sector)) {
            failed_sector = at;
            return GptRead::Io;
        }
        const u64 left = bytes - done;
        const usize take = static_cast<usize>(left < sector_bytes ? left : sector_bytes);
        crc = pc_partitions_detail::crc32_update(crc, sector, take);
        for (u32 i = 0; i < 4; ++i) {
            const u64 index = done / gpt_entry_bytes + i;
            if (index >= header.entry_count) {
                break;
            }
            const u8* entry = sector + i * gpt_entry_bytes;
            if (!pc_partitions_detail::gpt_used(entry)) {
                continue;
            }
            only_first = used ? 0 : pc_partitions_detail::le64(entry + 32);
            used = true;
            const u64 last = pc_partitions_detail::le64(entry + 40);
            if (last > last_lba) {
                last_lba = last;
            }
        }
        done += take;
    }
    if ((crc ^ 0xFFFFFFFFu) != header.array_crc) {
        return GptRead::Bad;
    }
    return GptRead::Ok;
}

inline InstallOutcome analyze_mbr(const u8* sector) {
    InstallOutcome out{};
    out.table = InstallTable::Mbr;
    u64 extent = 0;
    bool used = false;
    for (u32 i = 0; i < mbr_entries; ++i) {
        const u8* entry = sector + mbr_entry_base + i * mbr_entry_bytes;
        if (entry[4] == 0) {
            continue;
        }
        const u32 first = pc_partitions_detail::le32(entry + 8);
        out.only_partition = used ? 0 : first;
        used = true;
        if (first == 0 || pc_partitions_detail::mbr_extended(entry)) {
            out.result = InstallResult::BadMbr;
            return out;
        }
        const u64 end = u64{first} + pc_partitions_detail::le32(entry + 12);
        if (end > extent) {
            extent = end;
        }
    }
    if (!used) {
        out.result = InstallResult::NoPartition;
        return out;
    }
    if (extent == 0) {
        out.result = InstallResult::BadMbr;
        return out;
    }
    if (extent > install_max_sectors) {
        out.result = InstallResult::TooLarge;
        return out;
    }
    out.extent = extent;
    out.result = InstallResult::Ok;
    return out;
}

inline InstallOutcome analyze_gpt(const InstallSource& source, u8* sector) {
    InstallOutcome out{};
    out.table = InstallTable::Gpt;
    out.result = InstallResult::BadGpt;
    u32 protective = 0;
    for (u32 i = 0; i < mbr_entries; ++i) {
        if (sector[mbr_entry_base + i * mbr_entry_bytes + 4] ==
            pc_partitions_detail::mbr_type_gpt) {
            ++protective;
        }
    }
    if (protective != 1) {
        return out;
    }
    GptHeader header{};
    const GptRead header_read = read_gpt_header(source, sector, header, out.failed_sector);
    if (header_read == GptRead::Io) {
        out.result = InstallResult::SourceReadError;
        return out;
    }
    if (header_read != GptRead::Ok) {
        return out;
    }
    bool used = false;
    u64 only_first = 0;
    u64 last_lba = 0;
    const GptRead entries_read = read_gpt_entries(source, header, sector, used, only_first,
                                                  last_lba, out.failed_sector);
    if (entries_read == GptRead::Io) {
        out.result = InstallResult::SourceReadError;
        return out;
    }
    if (entries_read != GptRead::Ok) {
        return out;
    }
    if (!used) {
        out.result = InstallResult::NoPartition;
        return out;
    }
    if (last_lba >= install_max_sectors) {
        out.result = InstallResult::TooLarge;
        return out;
    }
    const u64 extent = last_lba + 1;
    const u64 array_sectors = gpt_array_sectors(header);
    if (header.entry_lba >= extent || array_sectors > extent - header.entry_lba) {
        return out;
    }
    out.extent = extent;
    out.only_partition = only_first;
    out.result = InstallResult::Ok;
    return out;
}

inline bool failed(InstallOutcome& out, InstallResult result, u64 sector) {
    out.result = result;
    out.failed_sector = sector;
    return false;
}

inline bool read_run(const InstallSource& source, u64 first, u32 count, u8* data,
                     InstallOutcome& out) {
    if (source.read(source.ctx, first, count, data)) {
        return true;
    }
    for (u32 i = 0; i < count; ++i) {
        if (!source.read(source.ctx, first + i, 1, data + i * sector_bytes)) {
            return failed(out, InstallResult::SourceReadError, first + i);
        }
    }
    return true;
}

// Writes a run and compares what the target then holds, reading it into
// check, which is as large as data.
inline bool write_verified(const InstallTarget& target, u64 first, u32 count, const u8* data,
                           u8* check, InstallOutcome& out) {
    if (!target.write(target.ctx, first, count, data)) {
        for (u32 i = 0; i < count; ++i) {
            if (!target.write(target.ctx, first + i, 1, data + i * sector_bytes)) {
                return failed(out, InstallResult::TargetWriteError, first + i);
            }
        }
    }
    if (!target.read(target.ctx, first, count, check)) {
        for (u32 i = 0; i < count; ++i) {
            if (!target.read(target.ctx, first + i, 1, check + i * sector_bytes)) {
                return failed(out, InstallResult::TargetReadError, first + i);
            }
        }
    }
    for (u32 i = 0; i < count; ++i) {
        if (__builtin_memcmp(check + i * sector_bytes, data + i * sector_bytes,
                             sector_bytes) != 0) {
            return failed(out, InstallResult::VerifyError, first + i);
        }
    }
    return true;
}

inline u32 run_length(u64 first, u64 end) {
    const u64 left = end - first;
    return left < install_chunk_sectors ? static_cast<u32>(left) : install_chunk_sectors;
}

// The runs of the image that are copied, a bit each. The first run starts at
// sector 1: sector 0 is written on its own.
class RunMap {
public:
    explicit RunMap(u8* bits) : bits_(bits) {}

    void fill(bool copied) { __builtin_memset(bits_, copied ? 0xFF : 0, install_map_bytes); }

    // Marks the runs that hold the sectors from first up to end.
    void mark(u64 first, u64 end) {
        if (first == 0) {
            first = 1;
        }
        if (first >= end) {
            return;
        }
        const u32 last = run_of(end - 1);
        for (u32 run = run_of(first); run <= last; ++run) {
            bits_[run / 8] = static_cast<u8>(bits_[run / 8] | 1u << run % 8);
        }
    }

    bool copied(u64 sector) const {
        const u32 run = run_of(sector);
        return (bits_[run / 8] >> run % 8 & 1) != 0;
    }

private:
    static u32 run_of(u64 sector) {
        return static_cast<u32>((sector - 1) / install_chunk_sectors);
    }

    u8* bits_;
};

// Marks what the image holds: everything outside the clusters of its FAT32
// volume, and the clusters in use. An image of several partitions, of another
// file system or with a volume that reaches past its partition is marked
// whole. buffer holds one run. False when the FAT cannot be read.
inline bool map_runs(const InstallSource& source, u8* buffer, RunMap& map, InstallOutcome& out) {
    map.fill(true);
    if (out.only_partition == 0) {
        return true;
    }
    // Not on the stack: a loader's is small.
    static constinit Fat32Reader volume;
    InstallSource from = source;
    const Fat32Device device{[](void* ctx, u64 lba, u32 count, void* dest) {
                                 const InstallSource& medium = *static_cast<InstallSource*>(ctx);
                                 return medium.read(medium.ctx, lba, count,
                                                    static_cast<u8*>(dest));
                             },
                             &from};
    if (volume.mount(device, out.only_partition, sector_bytes) != Fat32Error::Ok) {
        return true;
    }
    const FatGeometry fat = volume.geometry();
    const u64 data = out.only_partition + fat.data_start;
    const u64 data_end = data + u64{fat.cluster_count} * fat.sectors_per_cluster;
    if (fat.fat16 || fat.one_fat_active || data_end > out.extent) {
        return true;
    }

    map.fill(false);
    map.mark(1, data);
    map.mark(data_end, out.extent);
    constexpr u32 entry_bytes = 4;
    constexpr u32 sector_entries = static_cast<u32>(sector_bytes / entry_bytes);
    constexpr u32 entry_mask = 0x0FFFFFFF;  // the top four bits are reserved
    constexpr u32 first_cluster = 2;
    const u32 entries = fat.cluster_count + first_cluster;
    const u64 fat_first = out.only_partition + fat.fat_start;
    const u64 fat_end = fat_first + (entries + sector_entries - 1) / sector_entries;
    u32 entry = 0;
    for (u64 at = fat_first; at < fat_end;) {
        const u32 count = run_length(at, fat_end);
        if (!read_run(source, at, count, buffer, out)) {
            return false;
        }
        for (u32 i = 0; i < count * sector_entries && entry < entries; ++i, ++entry) {
            if (entry >= first_cluster &&
                (pc_partitions_detail::le32(buffer + i * entry_bytes) & entry_mask) != 0) {
                const u64 cluster =
                    data + u64{entry - first_cluster} * fat.sectors_per_cluster;
                map.mark(cluster, cluster + fat.sectors_per_cluster);
            }
        }
        at += count;
    }
    return true;
}

}

inline InstallOutcome analyze_install_source(const InstallSource& source, u8* sector) {
    InstallOutcome out{};
    out.result = InstallResult::SourceReadError;
    if (!source.read(source.ctx, 0, 1, sector)) {
        return out;
    }
    if (!pc_partitions_detail::mbr_signature(sector)) {
        out.result = InstallResult::NoSignature;
        return out;
    }
    if (pc_partitions_detail::mbr_protective(sector)) {
        return install_detail::analyze_gpt(source, sector);
    }
    return install_detail::analyze_mbr(sector);
}

inline u64 install_required_sectors(const InstallOutcome& outcome) {
    return outcome.extent + (outcome.table == InstallTable::Gpt ? install_gpt_tail_sectors : 0);
}

inline InstallOutcome install_boot_medium(const InstallSource& source, const InstallTarget& target,
                                          u64 target_sectors, u8* buffer,
                                          InstallProgress progress = nullptr,
                                          void* progress_ctx = nullptr) {
    using namespace install_detail;
    u8* const check = buffer + install_chunk_sectors * sector_bytes;
    InstallOutcome out = analyze_install_source(source, buffer);
    if (!out.ok()) {
        return out;
    }
    if (source.sectors != 0 && out.extent > source.sectors) {
        out.result = InstallResult::SourceTooShort;
        return out;
    }
    if (target_sectors < install_required_sectors(out)) {
        out.result = InstallResult::TargetTooSmall;
        return out;
    }

    // Everything the fix-ups need is read before the first write.
    u8 first_sector[sector_bytes]{};
    if (!source.read(source.ctx, 0, 1, first_sector)) {
        out.result = InstallResult::SourceReadError;
        out.failed_sector = 0;
        return out;
    }
    u8 header[sector_bytes]{};
    GptHeader gpt{};
    u32 protective = 0;
    if (out.table == InstallTable::Gpt) {
        const GptRead header_read = read_gpt_header(source, header, gpt, out.failed_sector);
        if (header_read == GptRead::Io) {
            out.result = InstallResult::SourceReadError;
            return out;
        }
        if (header_read != GptRead::Ok) {
            out.result = InstallResult::BadGpt;
            return out;
        }
        u32 protective_count = 0;
        for (u32 i = 0; i < mbr_entries; ++i) {
            if (first_sector[mbr_entry_base + i * mbr_entry_bytes + 4] ==
                pc_partitions_detail::mbr_type_gpt) {
                protective = i;
                ++protective_count;
            }
        }
        const u64 array_sectors = gpt_array_sectors(gpt);
        if (protective_count != 1 || gpt.entry_lba >= out.extent ||
            array_sectors > out.extent - gpt.entry_lba) {
            out.result = InstallResult::BadGpt;
            return out;
        }
    }

    RunMap map(check + install_chunk_sectors * sector_bytes);
    if (!map_runs(source, buffer, map, out)) {
        return out;
    }
    if (out.table == InstallTable::Gpt) {
        // The backup table is made from the array the target holds.
        map.mark(gpt.entry_lba, gpt.entry_lba + gpt_array_sectors(gpt));
    }

    // Read all that is copied once before the target is touched, so a medium
    // that cannot be read changes nothing.
    for (u64 at = 1; at < out.extent;) {
        const u32 count = run_length(at, out.extent);
        if (map.copied(at) && !read_run(source, at, count, buffer, out)) {
            return out;
        }
        at += count;
    }

    out.target_touched = true;
    __builtin_memset(buffer, 0, sector_bytes);
    if (!write_verified(target, 0, 1, buffer, check, out)) {
        return out;
    }
    for (u64 at = 1; at < out.extent;) {
        const u32 count = run_length(at, out.extent);
        if (map.copied(at) && (!read_run(source, at, count, buffer, out) ||
                               !write_verified(target, at, count, buffer, check, out))) {
            return out;
        }
        at += count;
        if (progress != nullptr) {
            progress(progress_ctx, at - 1, out.extent - 1);
        }
    }

    if (out.table == InstallTable::Mbr) {
        u64 at = target_sectors > install_gpt_tail_sectors
                     ? target_sectors - install_gpt_tail_sectors
                     : 0;
        if (at < out.extent) {
            at = out.extent;
        }
        __builtin_memset(buffer, 0, install_chunk_sectors * sector_bytes);
        while (at < target_sectors) {
            const u32 count = run_length(at, target_sectors);
            if (!write_verified(target, at, count, buffer, check, out)) {
                return out;
            }
            at += count;
        }
        if (!write_verified(target, 0, 1, first_sector, check, out)) {
            return out;
        }
        out.result = InstallResult::Ok;
        return out;
    }

    const u64 backup_header = target_sectors - 1;
    const u64 last_usable = target_sectors - 34;
    const u64 backup_array = target_sectors - install_gpt_tail_sectors;
    put_le64(header + 32, backup_header);
    put_le64(header + 48, last_usable);
    seal_gpt_header(header);
    if (!write_verified(target, 1, 1, header, check, out)) {
        return out;
    }

    const u64 array_sectors = gpt_array_sectors(gpt);
    constexpr u32 array_room = static_cast<u32>(install_gpt_tail_sectors) - 1;
    static_assert(array_room <= install_chunk_sectors);
    __builtin_memset(buffer, 0, array_room * sector_bytes);
    if (!target.read(target.ctx, gpt.entry_lba, static_cast<u32>(array_sectors), buffer)) {
        failed(out, InstallResult::TargetReadError, gpt.entry_lba);
        return out;
    }
    if (!write_verified(target, backup_array, array_room, buffer, check, out)) {
        return out;
    }

    __builtin_memcpy(buffer, header, sector_bytes);
    put_le64(buffer + 24, backup_header);
    put_le64(buffer + 32, pc_partitions_detail::le64(header + 24));
    put_le64(buffer + 72, backup_array);
    seal_gpt_header(buffer);
    if (!write_verified(target, backup_header, 1, buffer, check, out)) {
        return out;
    }

    const u64 mbr_sectors =
        backup_header > 0xFFFFFFFFu ? 0xFFFFFFFFu : backup_header;
    put_le32(first_sector + mbr_entry_base + protective * mbr_entry_bytes + 12,
             static_cast<u32>(mbr_sectors));
    if (!write_verified(target, 0, 1, first_sector, check, out)) {
        return out;
    }
    out.result = InstallResult::Ok;
    return out;
}

// The UEFI device path comparison: true when disk_path, without its end
// node, is a node by node prefix of image_path. Node lengths are checked
// against a bound, so a malformed path ends the walk instead of running on.
inline constexpr usize device_path_limit = 4096;

// Describes a UEFI device path by its last node the loader names: a PCI
// function, a SATA port, USB or NVMe. Nothing recognised reads as "disk";
// a malformed node ends the walk, keeping what was found before it.
inline void device_path_describe(const u8* path, char* out, usize capacity) {
    install_detail::Text text(out, capacity);
    if (path == nullptr || capacity == 0) {
        text.add("disk");
        return;
    }
    char best[24];
    install_detail::Text best_text(best, sizeof best);
    best_text.add("disk");
    usize at = 0;
    while (at + 4 <= device_path_limit) {
        const u8 type = path[at];
        const u8 sub_type = path[at + 1];
        const u16 bytes =
            static_cast<u16>(path[at + 2] | static_cast<u16>(path[at + 3]) << 8);
        if (bytes < 4 || bytes > device_path_limit - at) {
            break;
        }
        if (type == 0x7F) {
            break;
        }
        if (type == 0x01 && sub_type == 0x01 && bytes >= 6) {
            install_detail::Text node(best, sizeof best);
            node.add("PCI ").add_dec(path[at + 5]).add(".").add_dec(path[at + 4]);
        } else if (type == 0x03 && sub_type == 0x12 && bytes >= 6) {
            const u32 port =
                static_cast<u32>(path[at + 4]) | static_cast<u32>(path[at + 5]) << 8;
            install_detail::Text node(best, sizeof best);
            node.add("SATA port ").add_dec(port);
        } else if (type == 0x03 && sub_type == 0x05) {
            install_detail::Text node(best, sizeof best);
            node.add("USB");
        } else if (type == 0x03 && sub_type == 0x17) {
            install_detail::Text node(best, sizeof best);
            node.add("NVMe");
        }
        at += bytes;
    }
    text.add(best);
}

inline bool device_path_starts_with(const u8* disk_path, const u8* image_path) {
    usize disk = 0;
    usize image = 0;
    bool matched = false;
    while (disk + 4 <= device_path_limit && image + 4 <= device_path_limit) {
        const u16 disk_bytes =
            static_cast<u16>(disk_path[disk + 2] | static_cast<u16>(disk_path[disk + 3]) << 8);
        const u16 image_bytes =
            static_cast<u16>(image_path[image + 2] | static_cast<u16>(image_path[image + 3]) << 8);
        if (disk_bytes < 4 || image_bytes < 4 || disk_bytes > device_path_limit - disk ||
            image_bytes > device_path_limit - image) {
            return false;
        }
        if (disk_path[disk] == 0x7F) {
            return matched && disk_bytes == 4;
        }
        if (disk_path[disk] != image_path[image] ||
            disk_path[disk + 1] != image_path[image + 1] || disk_bytes != image_bytes ||
            __builtin_memcmp(disk_path + disk, image_path + image, disk_bytes) != 0) {
            return false;
        }
        matched = true;
        disk += disk_bytes;
        image += image_bytes;
    }
    return false;
}

}
