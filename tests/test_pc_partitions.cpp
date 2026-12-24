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

#include "pc_partitions.hpp"
#include "check.hpp"
#include "rdb_writer.hpp"

#include <cstring>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 sector_bytes = 512;

struct Disk {
    std::vector<u8> image;
    bool fail = false;
    u32 reads = 0;

    u64 sectors() const { return image.size() / sector_bytes; }
};

bool read_sector(void* ctx, u64 sector, u8* out) {
    Disk& disk = *static_cast<Disk*>(ctx);
    ++disk.reads;
    if (disk.fail || sector >= disk.sectors()) {
        return false;
    }
    std::memcpy(out, disk.image.data() + static_cast<usize>(sector) * sector_bytes,
                sector_bytes);
    return true;
}

RdbError scan(Disk& disk, AmigaPartitions& out) {
    return find_amiga_partitions(read_sector, &disk, disk.sectors(), out);
}

RdbGeometry geometry(u32 cylinders) {
    RdbGeometry g;
    g.heads = 2;
    g.sectors = 16;
    g.cylinders = cylinders;
    return g;
}

RdbGeometry small_geometry() {
    RdbGeometry g;
    g.heads = 1;
    g.sectors = 16;
    g.cylinders = 32;
    return g;
}

void place(std::vector<u8>& disk, u64 lba, const std::vector<u8>& image) {
    std::memcpy(disk.data() + static_cast<usize>(lba) * sector_bytes, image.data(),
                image.size());
}

FatScan fat_scan(Disk& disk, FatPartition* parts, u32 max, u32& count,
                 u32 lba_bytes = sector_bytes) {
    return find_fat_partitions(read_sector, &disk, parts, max, disk.sectors(), count, lba_bytes);
}

// The first sector of a FAT16 volume with a boot code jump, a sane BPB and
// the signature, which is all the superfloppy check looks at.
void make_superfloppy(std::vector<u8>& image, u32 total16 = 2048) {
    u8* sector = image.data();
    sector[0] = 0xEB;
    sector[1] = 0x3C;
    sector[2] = 0x90;
    sector[11] = 0;
    sector[12] = 2;  // 512 bytes per sector
    sector[13] = 1;  // one sector per cluster
    sector[14] = 1;  // one reserved sector
    sector[16] = 2;  // two FATs
    sector[17] = 0;
    sector[18] = 2;  // 512 root entries
    sector[19] = static_cast<u8>(total16);
    sector[20] = static_cast<u8>(total16 >> 8);
    sector[21] = 0xF8;
    sector[22] = 1;  // one FAT sector
    sector[510] = 0x55;
    sector[511] = 0xAA;
}

constexpr u8 kBasicData[16] = {0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44,
                               0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7};
constexpr u8 kEfiSystem[16] = {0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
                               0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B};

// Recomputes a GPT header's CRC after its fields were changed.
void fix_gpt_header(std::vector<u8>& image, u64 lba, u32 lba_bytes = sector_bytes) {
    u8* header = image.data() + static_cast<usize>(lba) * lba_bytes;
    header[16] = 0;
    header[17] = 0;
    header[18] = 0;
    header[19] = 0;
    const u32 crc = pc_partitions_detail::crc32(header, 92);
    header[16] = static_cast<u8>(crc);
    header[17] = static_cast<u8>(crc >> 8);
    header[18] = static_cast<u8>(crc >> 16);
    header[19] = static_cast<u8>(crc >> 24);
}

void put_u32(u8* p, u32 value) {
    p[0] = static_cast<u8>(value);
    p[1] = static_cast<u8>(value >> 8);
    p[2] = static_cast<u8>(value >> 16);
    p[3] = static_cast<u8>(value >> 24);
}

void put_u64(u8* p, u64 value) {
    put_u32(p, static_cast<u32>(value));
    put_u32(p + 4, static_cast<u32>(value >> 32));
}

// Gives the GPT entry and the copy of it in the backup array a type GUID and
// rewrites both headers with the new array CRC.
void set_gpt_type(std::vector<u8>& image, u32 index, const u8 (&guid)[16],
                  u32 lba_bytes = sector_bytes) {
    const u64 sectors = image.size() / lba_bytes;
    u8* array = image.data() + 2 * lba_bytes;
    u8* backup = image.data() + static_cast<usize>(sectors - 2) * lba_bytes;
    std::memcpy(array + index * 128, guid, 16);
    std::memcpy(backup + index * 128, guid, 16);
    const u32 count = pc_partitions_detail::le32(image.data() + lba_bytes + 80);
    const u32 crc = pc_partitions_detail::crc32(array, count * 128);
    write_gpt_header(image, 1, 2, count, crc, 1, sectors - 1, lba_bytes);
    write_gpt_header(image, sectors - 1, sectors - 2, count, crc, sectors - 1, 1, lba_bytes);
}

void a_whole_disk_rdb_is_found() {
    RdbPartitionSpec hidden{"DH9", 2, 25};
    hidden.no_mount = true;
    RdbPartitionSpec sys{"DH0", 26, 51, 0x444F5303u, 1, true};
    RdbPartitionSpec work{"Work", 52, 99, 0x444F5301u, 0, false};
    Disk d{build_rdb_disk(geometry(100), {hidden, sys, work})};
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::None);
    CHECK_EQ(parts.count, 2u);
    CHECK_EQ(parts.skipped, 1u);

    CHECK_EQ(parts.list[0].source, PartitionSource::WholeDisk);
    CHECK_EQ(parts.list[0].disk_first_sector, u64{26} * 32);
    CHECK(std::strcmp(parts.list[0].part.name, "DH0") == 0);
    CHECK_EQ(parts.list[0].part.boot_pri, 1);
    CHECK_EQ(parts.list[0].part.dos_type, 0x444F5303u);

    CHECK_EQ(parts.list[1].source, PartitionSource::WholeDisk);
    CHECK_EQ(parts.list[1].disk_first_sector, u64{52} * 32);
    CHECK(std::strcmp(parts.list[1].part.name, "Work") == 0);

    CHECK_EQ(parts.container_count, 1u);
    CHECK_EQ(parts.containers[0].first, 0u);
    CHECK_EQ(parts.containers[0].sectors, d.sectors());
    CHECK_EQ(parts.containers[0].source, PartitionSource::WholeDisk);
}

void a_bare_dos_volume_is_one_partition() {
    Disk d{std::vector<u8>(2048 * sector_bytes, 0)};
    d.image[0] = 'D';
    d.image[1] = 'O';
    d.image[2] = 'S';
    d.image[3] = 3;
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::None);
    CHECK_EQ(parts.count, 1u);
    CHECK_EQ(parts.skipped, 0u);
    CHECK_EQ(parts.list[0].source, PartitionSource::WholeDisk);
    CHECK_EQ(parts.list[0].disk_first_sector, 0u);
    CHECK_EQ(parts.list[0].part.dos_type, 0x444F5303u);
    CHECK(std::strcmp(parts.list[0].part.name, "DH0") == 0);
    CHECK_EQ(parts.container_count, 1u);
}

void an_rdb_inside_an_mbr_partition_is_found() {
    std::vector<u8> rdb = build_rdb_disk(geometry(100), {RdbPartitionSpec{"Work", 52, 99}});
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    place(d.image, 100, rdb);
    const u32 sectors = static_cast<u32>(rdb.size() / sector_bytes);
    write_mbr(d.image, {{0x30, 100, sectors, false}, {0x07, 5000, 100, false}});
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::Mbr);
    CHECK_EQ(parts.count, 1u);
    CHECK_EQ(parts.skipped, 0u);
    CHECK_EQ(parts.list[0].source, PartitionSource::Mbr);
    CHECK_EQ(parts.list[0].disk_first_sector, u64{100} + u64{52} * 32);
    CHECK(std::strcmp(parts.list[0].part.name, "Work") == 0);
    // The NTFS partition is no container.
    CHECK_EQ(parts.container_count, 1u);
    CHECK_EQ(parts.containers[0].first, 100u);
    CHECK_EQ(parts.containers[0].sectors, u64{sectors});
    CHECK_EQ(parts.containers[0].source, PartitionSource::Mbr);
}

void an_empty_amiga_mbr_partition_is_a_container() {
    Disk d{std::vector<u8>(4096 * sector_bytes, 0)};
    write_mbr(d.image, {{0x76, 64, 2000, false}, {0x83, 2064, 1000, false}});
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.count, 0u);
    CHECK_EQ(parts.container_count, 1u);
    CHECK_EQ(parts.containers[0].first, 64u);
    CHECK_EQ(parts.containers[0].sectors, 2000u);
}

void a_damaged_rdb_in_an_amiga_mbr_partition_is_no_container() {
    std::vector<u8> rdb = build_rdb_disk(geometry(100), {RdbPartitionSpec{"Work", 52, 99}});
    rdb[20] ^= 1;
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    place(d.image, 100, rdb);
    write_mbr(d.image, {{0x30, 100, static_cast<u32>(rdb.size() / sector_bytes), false}});
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.container_count, 0u);
}

void only_gpt_partitions_with_an_rdb_are_containers() {
    std::vector<u8> rdb = build_rdb_disk(geometry(100), {RdbPartitionSpec{"GPT0", 52, 99}});
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    place(d.image, 4096, rdb);
    write_gpt(d.image, {{64, 2047, true}, {4096, 7295, true}});
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.container_count, 1u);
    CHECK_EQ(parts.containers[0].first, 4096u);
    CHECK_EQ(parts.containers[0].sectors, 3200u);
    CHECK_EQ(parts.containers[0].source, PartitionSource::Gpt);
}

void a_disk_with_unknown_data_is_no_container() {
    Disk d{std::vector<u8>(2048 * sector_bytes, 0)};
    d.image[127 * sector_bytes + 5] = 1;
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::NoPartitions);
    CHECK_EQ(parts.container_count, 0u);
}

void logical_amiga_partitions_are_found_through_the_ebr_chain() {
    std::vector<u8> first = build_rdb_disk(small_geometry(), {RdbPartitionSpec{"Log0", 2, 31}});
    std::vector<u8> second = build_rdb_disk(small_geometry(), {RdbPartitionSpec{"Log1", 2, 31}});
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    place(d.image, 2112, first);
    place(d.image, 3136, second);
    write_mbr(d.image, {{0x0F, 2048, 2048, false}});
    write_mbr_sector(d.image, 2048, {{0x76, 64, 512, false}, {0x0F, 1024, 1024, false}});
    write_mbr_sector(d.image, 3072, {{0x30, 64, 512, false}});
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::Mbr);
    CHECK_EQ(parts.count, 2u);
    CHECK_EQ(parts.skipped, 0u);
    CHECK_EQ(parts.list[0].source, PartitionSource::Mbr);
    CHECK_EQ(parts.list[0].disk_first_sector, u64{2112} + 32);
    CHECK(std::strcmp(parts.list[0].part.name, "Log0") == 0);
    CHECK_EQ(parts.list[1].source, PartitionSource::Mbr);
    CHECK_EQ(parts.list[1].disk_first_sector, u64{3136} + 32);
    CHECK(std::strcmp(parts.list[1].part.name, "Log1") == 0);
}

void an_ebr_chain_that_loops_ends() {
    std::vector<u8> rdb = build_rdb_disk(small_geometry(), {RdbPartitionSpec{"Log0", 2, 31}});
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    place(d.image, 2112, rdb);
    write_mbr(d.image, {{0x05, 2048, 2048, false}});
    write_mbr_sector(d.image, 2048, {{0x76, 64, 512, false}, {0x05, 1024, 1024, false}});
    // The second EBR's link points back at the start of the extended partition.
    write_mbr_sector(d.image, 3072, {{0, 0, 0, false}, {0x05, 0, 1024, false}});
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.count, 1u);
    CHECK_EQ(parts.list[0].disk_first_sector, u64{2112} + 32);
    CHECK(d.reads < 100u);
}

void an_rdb_inside_a_gpt_partition_is_found() {
    std::vector<u8> rdb = build_rdb_disk(geometry(100), {RdbPartitionSpec{"GPT0", 52, 99}});
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    place(d.image, 4096, rdb);
    write_gpt(d.image, {{64, 2047, true}, {4096, 7295, true}});
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::Gpt);
    CHECK_EQ(parts.count, 1u);
    CHECK_EQ(parts.skipped, 0u);
    CHECK_EQ(parts.list[0].source, PartitionSource::Gpt);
    CHECK_EQ(parts.list[0].disk_first_sector, u64{4096} + u64{52} * 32);
    CHECK(std::strcmp(parts.list[0].part.name, "GPT0") == 0);
}

void a_gpt_with_4096_byte_sectors_is_found() {
    // A 4 MiB disk of 1024 sectors of 4096 bytes. The partition starts at
    // LBA 256, which is our sector 2048.
    std::vector<u8> rdb = build_rdb_disk(geometry(100), {RdbPartitionSpec{"GPT0", 52, 99}});
    Disk d{std::vector<u8>(1024 * 4096, 0)};
    place(d.image, 2048, rdb);
    write_gpt(d.image, {{256, 1021, true}}, 4096);
    AmigaPartitions parts;
    CHECK_EQ(find_amiga_partitions(read_sector, &d, d.sectors(), parts, 4096), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::Gpt);
    CHECK_EQ(parts.count, 1u);
    CHECK_EQ(parts.skipped, 0u);
    CHECK_EQ(parts.list[0].disk_first_sector, u64{2048} + u64{52} * 32);

    // Read as 512 byte LBAs the GPT header is not at LBA 1, and the RDB is
    // not at the disk's start, so nothing is found.
    CHECK_EQ(scan(d, parts), RdbError::NoPartitions);
    CHECK_EQ(parts.count, 0u);
}

void an_mbr_with_4096_byte_sectors_is_found() {
    std::vector<u8> rdb = build_rdb_disk(geometry(100), {RdbPartitionSpec{"MBR0", 52, 99}});
    Disk d{std::vector<u8>(1024 * 4096, 0)};
    place(d.image, 800, rdb);
    write_mbr(d.image, {{0x30, 100, 800, false}}, 4096);
    AmigaPartitions parts;
    CHECK_EQ(find_amiga_partitions(read_sector, &d, d.sectors(), parts, 4096), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::Mbr);
    CHECK_EQ(parts.count, 1u);
    CHECK_EQ(parts.list[0].disk_first_sector, u64{800} + u64{52} * 32);
}

void a_logical_sector_size_that_is_not_a_multiple_of_512_is_refused() {
    Disk d{std::vector<u8>(64 * sector_bytes, 0)};
    AmigaPartitions parts;
    CHECK_EQ(find_amiga_partitions(read_sector, &d, d.sectors(), parts, 520),
             RdbError::Unsupported);
}

// A disk of 4 TiB: its first 4096 sectors and 4096 sectors from `high` on
// are kept, and every other sector reads as zeroes.
struct SparseDisk {
    std::vector<u8> low;
    std::vector<u8> high_part;
    u64 high;
    u64 sectors;
};

bool read_sparse(void* ctx, u64 sector, u8* out) {
    const SparseDisk& d = *static_cast<SparseDisk*>(ctx);
    if (sector >= d.sectors) {
        return false;
    }
    std::memset(out, 0, sector_bytes);
    if (sector < d.low.size() / sector_bytes) {
        std::memcpy(out, d.low.data() + sector * sector_bytes, sector_bytes);
    } else if (sector >= d.high && sector - d.high < d.high_part.size() / sector_bytes) {
        std::memcpy(out, d.high_part.data() + (sector - d.high) * sector_bytes, sector_bytes);
    }
    return true;
}

void a_gpt_partition_past_2_tib_is_found() {
    const u64 high = 5000000000ull;
    SparseDisk d{std::vector<u8>(4096 * sector_bytes, 0),
                 build_rdb_disk(geometry(100), {RdbPartitionSpec{"Big0", 52, 99}}), high,
                 8000000000ull};
    write_gpt(d.low, {{high, high + 3199, true}});
    AmigaPartitions parts;
    CHECK_EQ(find_amiga_partitions(read_sparse, &d, d.sectors, parts), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::Gpt);
    CHECK_EQ(parts.count, 1u);
    CHECK_EQ(parts.list[0].disk_first_sector, high + u64{52} * 32);
    CHECK(std::strcmp(parts.list[0].part.name, "Big0") == 0);
}

void a_bad_primary_gpt_header_falls_back_to_the_backup() {
    std::vector<u8> rdb = build_rdb_disk(geometry(100), {RdbPartitionSpec{"GPT0", 52, 99}});
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    place(d.image, 4096, rdb);
    write_gpt(d.image, {{64, 2047, true}, {4096, 7295, true}});
    d.image[sector_bytes + 24] ^= 1;  // MyLBA, covered by the header CRC.
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::Gpt);
    CHECK_EQ(parts.count, 1u);
    CHECK_EQ(parts.list[0].source, PartitionSource::Gpt);
    CHECK_EQ(parts.list[0].disk_first_sector, u64{4096} + u64{52} * 32);
    CHECK(std::strcmp(parts.list[0].part.name, "GPT0") == 0);
}

void a_gpt_with_bad_entry_arrays_falls_back_to_the_whole_disk() {
    RdbGeometry g = geometry(100);
    g.rdsk_block = 8;
    Disk d{build_rdb_disk(g, {RdbPartitionSpec{"Disk", 52, 99}})};
    const u64 sectors = d.sectors();
    write_gpt(d.image, {{100, 200, true}});
    d.image[2 * sector_bytes] ^= 1;
    d.image[(sectors - 2) * sector_bytes] ^= 1;
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::None);
    CHECK_EQ(parts.count, 1u);
    CHECK_EQ(parts.list[0].source, PartitionSource::WholeDisk);
    CHECK_EQ(parts.list[0].disk_first_sector, u64{52} * 32);
    CHECK(std::strcmp(parts.list[0].part.name, "Disk") == 0);
}

void a_bare_dos_volume_inside_a_gpt_partition_is_ignored() {
    Disk d{std::vector<u8>(4096 * sector_bytes, 0)};
    d.image[100 * sector_bytes] = 'D';
    d.image[100 * sector_bytes + 1] = 'O';
    d.image[100 * sector_bytes + 2] = 'S';
    d.image[100 * sector_bytes + 3] = 1;
    write_gpt(d.image, {{100, 200, true}});
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::Gpt);
    CHECK_EQ(parts.count, 0u);
    CHECK_EQ(parts.skipped, 0u);
}

void an_mbr_without_amiga_partitions_is_understood() {
    Disk d{std::vector<u8>(4096 * sector_bytes, 0)};
    write_mbr(d.image, {{0x07, 100, 1000, false}});
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::Mbr);
    CHECK_EQ(parts.count, 0u);
}

void a_blank_disk_has_no_partitions() {
    Disk d{std::vector<u8>(2048 * sector_bytes, 0)};
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::NoPartitions);
    CHECK_EQ(parts.table, PcTable::None);
    CHECK_EQ(parts.count, 0u);
    // Blank, so the Amiga may set it up.
    CHECK_EQ(parts.container_count, 1u);
    CHECK_EQ(parts.containers[0].sectors, d.sectors());
}

void a_read_error_on_sector_0_is_io() {
    Disk d{build_rdb_disk(geometry(100), {RdbPartitionSpec{"DH0", 2, 99}})};
    d.fail = true;
    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Io);
}

void fat_types_in_an_mbr_and_its_extended_chain_are_found() {
    const u8 types[] = {0x04, 0x06, 0x0B, 0x0C, 0x0E, 0x14, 0x16, 0x1B, 0x1C, 0x1E};
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    // The MBR holds four primary entries, three FAT types and an extended
    // partition; the remaining types are its logical partitions.
    write_mbr(d.image, {{types[0], 64, 32, false},
                        {types[1], 128, 32, false},
                        {types[2], 192, 32, false},
                        {0x0F, 4096, 4096, false}});
    for (u32 i = 0; i < 6; ++i) {
        write_mbr_sector(d.image, 4096 + i * 512,
                         {{types[3 + i], 64, 32, false}, {0x0F, 512 * (i + 1), 512, false}});
    }
    write_mbr_sector(d.image, 4096 + 6 * 512, {{types[9], 64, 32, false}});

    FatPartition parts[12];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, parts, 12, count), FatScan::Ok);
    CHECK_EQ(count, 10u);
    for (u32 i = 0; i < 3; ++i) {
        CHECK_EQ(parts[i].type, u32{types[i]});
        CHECK_EQ(parts[i].start_lba, 64u + i * 64);
        CHECK_EQ(parts[i].sector_count, 32u);
        CHECK_EQ(parts[i].kind, FatPartitionKind::Mbr);
    }
    for (u32 i = 0; i < 7; ++i) {
        CHECK_EQ(parts[3 + i].type, u32{types[3 + i]});
        CHECK_EQ(parts[3 + i].start_lba, 4096u + i * 512 + 64);
        CHECK_EQ(parts[3 + i].sector_count, 32u);
        CHECK_EQ(parts[3 + i].kind, FatPartitionKind::Mbr);
    }
}

void an_extended_fat_chain_that_loops_ends() {
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    write_mbr(d.image, {{0x0F, 2048, 2048, false}});
    write_mbr_sector(d.image, 2048, {{0x0B, 64, 512, false}, {0x05, 1024, 1024, false}});
    write_mbr_sector(d.image, 3072, {{0, 0, 0, false}, {0x05, 0, 1024, false}});
    FatPartition parts[4];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 1u);
    CHECK_EQ(parts[0].start_lba, 2112u);
    CHECK(d.reads < 100u);
}

void fat_partitions_outside_the_disk_are_ignored() {
    Disk d{std::vector<u8>(2048 * sector_bytes, 0)};
    // The entry runs past the disk, so the MBR is invalid and not scanned.
    write_mbr(d.image, {{0x0B, 2000, 1000, false}});
    FatPartition parts[4];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 0u);

    // A valid MBR whose logical partition lies outside the extended one.
    write_mbr(d.image, {{0x0C, 100, 100, false}, {0x0F, 500, 500, false}});
    write_mbr_sector(d.image, 500, {{0x0B, 600, 100, false}});
    CHECK_EQ(fat_scan(d, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 1u);
    CHECK_EQ(parts[0].type, 0x0Cu);
    CHECK_EQ(parts[0].start_lba, 100u);
}

void a_fat_boot_sector_is_a_superfloppy() {
    Disk d{std::vector<u8>(4096 * sector_bytes, 0)};
    make_superfloppy(d.image);
    FatPartition parts[4];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 1u);
    CHECK_EQ(parts[0].kind, FatPartitionKind::Superfloppy);
    CHECK_EQ(parts[0].start_lba, 0u);
    CHECK_EQ(parts[0].sector_count, d.sectors());
    CHECK_EQ(parts[0].type, 0u);
}

void a_fat_boot_sector_with_a_used_mbr_entry_is_no_superfloppy() {
    Disk d{std::vector<u8>(4096 * sector_bytes, 0)};
    make_superfloppy(d.image);
    write_mbr_sector(d.image, 0, {{0x83, 100, 100, false}});
    FatPartition parts[4];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 0u);
}

void a_hostile_boot_sector_is_no_superfloppy() {
    Disk d{std::vector<u8>(1024 * sector_bytes, 0)};
    make_superfloppy(d.image);
    d.image[11] = 123;  // a bytes-per-sector no FAT volume has
    d.image[12] = 0;
    FatPartition parts[4];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 0u);

    // The signature alone does not make a boot sector.
    d.image[11] = 0;
    d.image[12] = 2;
    d.image[0] = 0x90;
    CHECK_EQ(fat_scan(d, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 0u);
}

void fat_partitions_in_a_gpt_are_found() {
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    // The last two entries lie about their extent: the third ends before it
    // starts, the fourth runs past the disk.
    write_gpt(d.image,
              {{64, 2047, true}, {4096, 7295, true}, {500, 400, true}, {1000, 8192, true}});
    set_gpt_type(d.image, 0, kBasicData);
    set_gpt_type(d.image, 1, kEfiSystem);
    set_gpt_type(d.image, 2, kBasicData);
    set_gpt_type(d.image, 3, kEfiSystem);
    FatPartition parts[4];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 2u);
    CHECK_EQ(parts[0].kind, FatPartitionKind::Gpt);
    CHECK_EQ(parts[0].start_lba, 64u);
    CHECK_EQ(parts[0].sector_count, 1984u);
    CHECK_EQ(parts[0].type, 0u);
    CHECK_EQ(parts[1].start_lba, 4096u);
    CHECK_EQ(parts[1].sector_count, 3200u);
}

void gpt_entries_that_cross_a_sector_boundary_are_found() {
    // Three entries of 384 bytes: the first is unused, the second runs past
    // the disk and the third ends in the sector after the one it starts in.
    constexpr u32 entry_bytes = 384;
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    place(d.image, 4096, build_rdb_disk(geometry(100), {RdbPartitionSpec{"GPT0", 52, 99}}));
    write_gpt(d.image, {});
    u8* array = d.image.data() + 2 * sector_bytes;
    std::memcpy(array + entry_bytes, kBasicData, 16);
    put_u64(array + entry_bytes + 32, 1000);
    put_u64(array + entry_bytes + 40, 8192);
    std::memcpy(array + 2 * entry_bytes, kBasicData, 16);
    put_u64(array + 2 * entry_bytes + 32, 4096);
    put_u64(array + 2 * entry_bytes + 40, 7295);
    array[3 * entry_bytes - 1] = 0x5A;
    u8* header = d.image.data() + sector_bytes;
    put_u32(header + 80, 3);
    put_u32(header + 84, entry_bytes);
    put_u32(header + 88, pc_partitions_detail::crc32(array, 3 * entry_bytes));
    fix_gpt_header(d.image, 1);

    FatPartition fat[4];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, fat, 4, count), FatScan::Ok);
    CHECK_EQ(count, 1u);
    CHECK_EQ(fat[0].start_lba, 4096u);
    CHECK_EQ(fat[0].sector_count, 3200u);

    AmigaPartitions parts;
    CHECK_EQ(scan(d, parts), RdbError::Ok);
    CHECK_EQ(parts.table, PcTable::Gpt);
    CHECK_EQ(parts.count, 1u);
    CHECK_EQ(parts.list[0].disk_first_sector, u64{4096} + u64{52} * 32);

    // The walk itself passes over the unused entry and hands out whole ones.
    u32 used = 0;
    u8 last_byte = 0;
    const pc_partitions_detail::TableDisk disk{read_sector, &d, 1, d.sectors()};
    pc_partitions_detail::for_each_gpt_entry(disk, 1, [&](u64, u64, const u8* entry) {
        ++used;
        last_byte = entry[entry_bytes - 1];
    });
    CHECK_EQ(used, 2u);
    CHECK_EQ(last_byte, 0x5A);
}

void only_the_amiga_scan_takes_a_gpt_entry_from_sector_0() {
    RdbGeometry g = geometry(100);
    g.rdsk_block = 8;
    Disk d{build_rdb_disk(g, {RdbPartitionSpec{"GPT0", 52, 99}})};
    write_gpt(d.image, {{0, d.sectors() - 1, true}});
    set_gpt_type(d.image, 0, kBasicData);
    AmigaPartitions amiga;
    CHECK_EQ(scan(d, amiga), RdbError::Ok);
    CHECK_EQ(amiga.table, PcTable::Gpt);
    CHECK_EQ(amiga.count, 1u);
    FatPartition fat[4];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, fat, 4, count), FatScan::Ok);
    CHECK_EQ(count, 0u);

    // Not even that scan takes one that ends past the disk.
    write_gpt(d.image, {{0, d.sectors(), true}});
    CHECK_EQ(scan(d, amiga), RdbError::Ok);
    CHECK_EQ(amiga.table, PcTable::Gpt);
    CHECK_EQ(amiga.count, 0u);
}

void a_bad_primary_gpt_header_uses_the_backup() {
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    write_gpt(d.image, {{100, 199, true}});
    set_gpt_type(d.image, 0, kBasicData);
    d.image[sector_bytes + 24] ^= 1;  // MyLBA, covered by the header CRC.
    FatPartition parts[4];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 1u);
    CHECK_EQ(parts[0].start_lba, 100u);
    CHECK_EQ(parts[0].sector_count, 100u);
}

void a_gpt_that_lies_about_its_entry_array_is_refused() {
    // An entry count past the limit, in both headers.
    Disk d{std::vector<u8>(8192 * sector_bytes, 0)};
    write_gpt(d.image, {{100, 199, true}});
    set_gpt_type(d.image, 0, kBasicData);
    put_u32(d.image.data() + sector_bytes + 80, 100000);
    fix_gpt_header(d.image, 1);
    put_u32(d.image.data() + (d.sectors() - 1) * sector_bytes + 80, 100000);
    fix_gpt_header(d.image, d.sectors() - 1);
    FatPartition parts[4];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 0u);

    // An entry array outside the disk.
    Disk e{std::vector<u8>(8192 * sector_bytes, 0)};
    write_gpt(e.image, {{100, 199, true}});
    set_gpt_type(e.image, 0, kBasicData);
    put_u64(e.image.data() + sector_bytes + 72, e.sectors());
    fix_gpt_header(e.image, 1);
    put_u64(e.image.data() + (e.sectors() - 1) * sector_bytes + 72, e.sectors());
    fix_gpt_header(e.image, e.sectors() - 1);
    CHECK_EQ(fat_scan(e, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 0u);

    // Entry arrays whose CRC does not hold, in both copies.
    Disk f{std::vector<u8>(8192 * sector_bytes, 0)};
    write_gpt(f.image, {{100, 199, true}});
    set_gpt_type(f.image, 0, kBasicData);
    f.image[2 * sector_bytes] ^= 1;
    f.image[(f.sectors() - 2) * sector_bytes] ^= 1;
    CHECK_EQ(fat_scan(f, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 0u);
}

void fat_partitions_with_4096_byte_sectors_are_found() {
    Disk d{std::vector<u8>(1024 * 4096, 0)};
    write_mbr(d.image, {{0x0C, 100, 800, false}}, 4096);
    FatPartition parts[4];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, parts, 4, count, 4096), FatScan::Ok);
    CHECK_EQ(count, 1u);
    CHECK_EQ(parts[0].start_lba, 800u);
    CHECK_EQ(parts[0].sector_count, 6400u);

    // A GPT entry, whose LBAs and lengths scale the same way.
    Disk g{std::vector<u8>(1024 * 4096, 0)};
    write_gpt(g.image, {{256, 1021, true}}, 4096);
    set_gpt_type(g.image, 0, kBasicData, 4096);
    CHECK_EQ(fat_scan(g, parts, 4, count, 4096), FatScan::Ok);
    CHECK_EQ(count, 1u);
    CHECK_EQ(parts[0].start_lba, 2048u);
    CHECK_EQ(parts[0].sector_count, 6128u);
}

void a_read_error_while_finding_fat_partitions_is_io() {
    Disk d{std::vector<u8>(1024 * sector_bytes, 0)};
    d.fail = true;
    FatPartition parts[4];
    u32 count = 0;
    CHECK_EQ(fat_scan(d, parts, 4, count), FatScan::Io);
}

void a_zero_sector_disk_has_no_fat_partitions() {
    Disk d;
    FatPartition parts[4];
    u32 count = 7;
    CHECK_EQ(fat_scan(d, parts, 4, count), FatScan::Ok);
    CHECK_EQ(count, 0u);
    CHECK_EQ(d.reads, 0u);
}

void a_logical_sector_size_that_is_not_a_multiple_of_512_is_unsupported() {
    Disk d{std::vector<u8>(64 * sector_bytes, 0)};
    FatPartition parts[4];
    u32 count = 0;
    CHECK_EQ(find_fat_partitions(read_sector, &d, parts, 4, d.sectors(), count, 520),
             FatScan::Unsupported);
}

}

int main() {
    a_whole_disk_rdb_is_found();
    a_bare_dos_volume_is_one_partition();
    an_rdb_inside_an_mbr_partition_is_found();
    an_empty_amiga_mbr_partition_is_a_container();
    a_damaged_rdb_in_an_amiga_mbr_partition_is_no_container();
    only_gpt_partitions_with_an_rdb_are_containers();
    a_disk_with_unknown_data_is_no_container();
    logical_amiga_partitions_are_found_through_the_ebr_chain();
    an_ebr_chain_that_loops_ends();
    an_rdb_inside_a_gpt_partition_is_found();
    a_gpt_with_4096_byte_sectors_is_found();
    an_mbr_with_4096_byte_sectors_is_found();
    a_logical_sector_size_that_is_not_a_multiple_of_512_is_refused();
    a_gpt_partition_past_2_tib_is_found();
    a_bad_primary_gpt_header_falls_back_to_the_backup();
    a_gpt_with_bad_entry_arrays_falls_back_to_the_whole_disk();
    a_bare_dos_volume_inside_a_gpt_partition_is_ignored();
    an_mbr_without_amiga_partitions_is_understood();
    a_blank_disk_has_no_partitions();
    a_read_error_on_sector_0_is_io();
    fat_types_in_an_mbr_and_its_extended_chain_are_found();
    an_extended_fat_chain_that_loops_ends();
    fat_partitions_outside_the_disk_are_ignored();
    a_fat_boot_sector_is_a_superfloppy();
    a_fat_boot_sector_with_a_used_mbr_entry_is_no_superfloppy();
    a_hostile_boot_sector_is_no_superfloppy();
    fat_partitions_in_a_gpt_are_found();
    gpt_entries_that_cross_a_sector_boundary_are_found();
    only_the_amiga_scan_takes_a_gpt_entry_from_sector_0();
    a_bad_primary_gpt_header_uses_the_backup();
    a_gpt_that_lies_about_its_entry_array_is_refused();
    fat_partitions_with_4096_byte_sectors_are_found();
    a_read_error_while_finding_fat_partitions_is_io();
    a_zero_sector_disk_has_no_fat_partitions();
    a_logical_sector_size_that_is_not_a_multiple_of_512_is_unsupported();
    return check::finish("test_pc_partitions");
}
