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

#include "check.hpp"
#include "install_plan.hpp"
#include "rdb_writer.hpp"

#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 sector_bytes = 512;
constexpr u8 untouched = 0x5A;

using Bytes = std::vector<u8>;

void put_le32(u8* p, u32 value);
void put_le64(u8* p, u64 value);
void reseal_header(Bytes& image, u64 lba);

struct Disk {
    Bytes image;
    u64 fail_read = ~0ull;
    u64 fail_write = ~0ull;
    u64 corrupt_read = ~0ull;
    std::vector<u64> writes{};

    u64 sectors() const { return image.size() / sector_bytes; }
};

bool covers(u64 first, u32 count, u64 sector) {
    return sector >= first && sector - first < count;
}

// A run that touches a failing sector moves nothing.
bool read_sectors(void* ctx, u64 first, u32 count, u8* out) {
    Disk& disk = *static_cast<Disk*>(ctx);
    if (covers(first, count, disk.fail_read) || first + count > disk.sectors()) {
        return false;
    }
    std::memcpy(out, disk.image.data() + first * sector_bytes, count * sector_bytes);
    if (covers(first, count, disk.corrupt_read)) {
        out[(disk.corrupt_read - first) * sector_bytes + 17] ^= 0x40;
    }
    return true;
}

bool write_sectors(void* ctx, u64 first, u32 count, const u8* in) {
    Disk& disk = *static_cast<Disk*>(ctx);
    if (covers(first, count, disk.fail_write) || first + count > disk.sectors()) {
        return false;
    }
    std::memcpy(disk.image.data() + first * sector_bytes, in, count * sector_bytes);
    for (u32 i = 0; i < count; ++i) {
        disk.writes.push_back(first + i);
    }
    return true;
}

InstallSource source_of(Disk& disk) {
    return InstallSource{&read_sectors, &disk, disk.sectors()};
}

InstallTarget target_of(Disk& disk) {
    return InstallTarget{&read_sectors, &write_sectors, &disk};
}

struct Progress {
    u64 calls = 0;
    u64 last = 0;
    u64 total = 0;
};

void record_progress(void* ctx, u64 done, u64 total) {
    Progress& progress = *static_cast<Progress*>(ctx);
    ++progress.calls;
    progress.last = done;
    progress.total = total;
}

InstallOutcome run(Disk& source, Disk& target, u64 target_sectors = 0,
                   InstallProgress progress = nullptr, void* progress_ctx = nullptr,
                   u64 source_sectors = ~0ull) {
    Bytes buffer(install_buffer_bytes);
    const u64 sectors = source_sectors == ~0ull ? source.sectors() : source_sectors;
    return install_boot_medium(InstallSource{&read_sectors, &source, sectors},
                               target_of(target),
                               target_sectors != 0 ? target_sectors : target.sectors(),
                               buffer.data(), progress, progress_ctx);
}

InstallOutcome analyze(Disk& source) {
    u8 sector[sector_bytes];
    return analyze_install_source(source_of(source), sector);
}

void fill_pattern(Bytes& image, u32 seed) {
    u32 x = seed * 2654435761u + 1;
    for (usize i = 0; i < image.size(); ++i) {
        x = x * 1103515245u + 12345u;
        image[i] = static_cast<u8>(x >> 16);
    }
}

Disk mbr_source(u32 first, u32 sectors, u64 image_sectors = 4096) {
    Disk disk{Bytes(image_sectors * sector_bytes, 0)};
    fill_pattern(disk.image, first + sectors);
    write_mbr(disk.image, {{0x0C, first, sectors, true}});
    return disk;
}

Disk gpt_source(u64 last_lba, u64 image_sectors = 4096, u32 seed = 7) {
    Disk disk{Bytes(image_sectors * sector_bytes, 0)};
    fill_pattern(disk.image, seed);
    write_gpt(disk.image, {{64, 2047, true}, {2048, last_lba, true}});
    u8* header = disk.image.data() + sector_bytes;
    put_le64(header + 40, 34);
    put_le64(header + 48, image_sectors - 34);
    reseal_header(disk.image, 1);
    return disk;
}

Disk gpt_without_entries() {
    Disk disk{Bytes(4096 * sector_bytes, 0)};
    fill_pattern(disk.image, 9);
    write_gpt(disk.image, {{0, 0, false}});
    return disk;
}

// A GPT of 128 entries, the most the installer takes, whose array fills
// sectors 2 to 33. Only the first and the last entry are used.
Disk gpt_with_a_full_array(u32 entries = 128) {
    Disk disk = gpt_source(3000);
    u8* array = disk.image.data() + 2 * sector_bytes;
    u8* last = array + (entries - 1) * 128;
    std::memset(array + 128, 0, (entries - 1) * 128);
    std::memcpy(last, array, 128);
    put_le64(last + 32, 2048);
    put_le64(last + 40, 3000);
    u8* header = disk.image.data() + sector_bytes;
    put_le32(header + 80, entries);
    put_le32(header + 88, pc_partitions_detail::crc32(array, entries * 128));
    reseal_header(disk.image, 1);
    return disk;
}

u32 get_le32(const u8* p) {
    return u32{p[0]} | (u32{p[1]} << 8) | (u32{p[2]} << 16) | (u32{p[3]} << 24);
}

u64 get_le64(const u8* p) {
    return u64{get_le32(p)} | (u64{get_le32(p + 4)} << 32);
}

void put_le32(u8* p, u32 value) {
    p[0] = static_cast<u8>(value);
    p[1] = static_cast<u8>(value >> 8);
    p[2] = static_cast<u8>(value >> 16);
    p[3] = static_cast<u8>(value >> 24);
}

void put_le64(u8* p, u64 value) {
    put_le32(p, static_cast<u32>(value));
    put_le32(p + 4, static_cast<u32>(value >> 32));
}

u32 computed_header_crc(const u8* header) {
    u8 copy[sector_bytes];
    std::memcpy(copy, header, sector_bytes);
    const u32 bytes = get_le32(copy + 12);
    put_le32(copy + 16, 0);
    return pc_partitions_detail::crc32(copy, bytes);
}

void reseal_header(Bytes& image, u64 lba) {
    u8* header = image.data() + lba * sector_bytes;
    put_le32(header + 16, computed_header_crc(header));
}

bool sector_is(const Bytes& image, u64 sector, u8 value) {
    for (u32 i = 0; i < sector_bytes; ++i) {
        if (image[sector * sector_bytes + i] != value) {
            return false;
        }
    }
    return true;
}

bool sector_equal(const Bytes& a, const Bytes& b, u64 sector) {
    return std::memcmp(a.data() + sector * sector_bytes, b.data() + sector * sector_bytes,
                       sector_bytes) == 0;
}

bool region_is(const Bytes& image, u64 first, u64 last, u8 value) {
    for (u64 sector = first; sector < last; ++sector) {
        if (!sector_is(image, sector, value)) {
            return false;
        }
    }
    return true;
}

void check_protective_mbr(const Bytes& target, u64 target_sectors) {
    const u8* entry = target.data() + 446;
    CHECK_EQ(entry[0], 0x00);
    CHECK_EQ(entry[4], 0xEE);
    CHECK_EQ(get_le32(entry + 8), 1u);
    CHECK_EQ(get_le32(entry + 12), static_cast<u32>(target_sectors - 1));
    CHECK_EQ(target[510], 0x55);
    CHECK_EQ(target[511], 0xAA);
}

void check_gpt_header(const Bytes& target, u64 lba, u64 my_lba, u64 alternate_lba,
                      u64 entry_lba, u64 target_sectors) {
    const u8* header = target.data() + lba * sector_bytes;
    CHECK(std::memcmp(header, "EFI PART", 8) == 0);
    CHECK_EQ(get_le32(header + 16), computed_header_crc(header));
    CHECK_EQ(get_le64(header + 24), my_lba);
    CHECK_EQ(get_le64(header + 32), alternate_lba);
    CHECK_EQ(get_le64(header + 40), 34u);
    CHECK_EQ(get_le64(header + 48), target_sectors - 34);
    CHECK_EQ(get_le64(header + 72), entry_lba);
    CHECK_EQ(get_le32(header + 80), 2u);
    CHECK_EQ(get_le32(header + 84), 128u);
}

void refuses_a_source_without_a_signature() {
    Disk source{Bytes(4096 * sector_bytes, 0)};
    Disk target{Bytes(8192 * sector_bytes, untouched)};
    const InstallOutcome result = run(source, target);
    CHECK_EQ(result.result, InstallResult::NoSignature);
    CHECK(!result.target_touched);
    CHECK(target.writes.empty());
}

void refuses_extended_partitions() {
    Disk source{Bytes(4096 * sector_bytes, 0)};
    write_mbr(source.image, {{0x05, 64, 1000, false}});
    Disk target{Bytes(8192 * sector_bytes, untouched)};
    const InstallOutcome result = run(source, target);
    CHECK_EQ(result.result, InstallResult::BadMbr);
    CHECK(!result.target_touched);
    CHECK(target.writes.empty());
}

void refuses_a_table_without_a_used_partition() {
    Disk source{Bytes(4096 * sector_bytes, 0)};
    write_mbr(source.image, std::vector<MbrPartitionSpec>{});
    Disk target{Bytes(8192 * sector_bytes, untouched)};
    InstallOutcome result = run(source, target);
    CHECK_EQ(result.result, InstallResult::NoPartition);
    CHECK(!result.target_touched);
    CHECK(target.writes.empty());

    Disk gpt = gpt_without_entries();
    result = run(gpt, target);
    CHECK_EQ(result.result, InstallResult::NoPartition);
    CHECK(!result.target_touched);
    CHECK(target.writes.empty());
}

void refuses_an_image_past_one_gib() {
    Disk mbr{Bytes(4096 * sector_bytes, 0)};
    write_mbr(mbr.image, {{0x0C, 1, 2097152, false}});
    CHECK_EQ(analyze(mbr).result, InstallResult::TooLarge);

    Disk gpt = gpt_source(2097152);
    CHECK_EQ(analyze(gpt).result, InstallResult::TooLarge);
}

void refuses_a_target_that_is_too_small() {
    Disk source = mbr_source(64, 2000);
    Disk target{Bytes(8192 * sector_bytes, untouched)};
    InstallOutcome result = run(source, target, 2000);
    CHECK_EQ(result.result, InstallResult::TargetTooSmall);
    CHECK(!result.target_touched);
    CHECK(target.writes.empty());

    Disk gpt = gpt_source(3000);
    result = run(gpt, target, 3001 + 32);
    CHECK_EQ(result.result, InstallResult::TargetTooSmall);
    CHECK(!result.target_touched);
    CHECK(target.writes.empty());
}

void refuses_a_source_shorter_than_its_table() {
    Disk source = mbr_source(64, 2000);
    Disk target{Bytes(8192 * sector_bytes, untouched)};
    const InstallOutcome result = run(source, target, 0, nullptr, nullptr, 2000);
    CHECK_EQ(result.result, InstallResult::SourceTooShort);
    CHECK(!result.target_touched);
    CHECK(target.writes.empty());
}

void refuses_bad_primary_gpt_headers() {
    Disk target{Bytes(8192 * sector_bytes, untouched)};

    Disk signature = gpt_source(3000);
    signature.image[sector_bytes] = 'X';
    InstallOutcome result = run(signature, target);
    CHECK_EQ(result.result, InstallResult::BadGpt);
    CHECK(!result.target_touched);

    Disk header_crc = gpt_source(3000);
    header_crc.image[sector_bytes + 24] ^= 1;
    result = run(header_crc, target);
    CHECK_EQ(result.result, InstallResult::BadGpt);
    CHECK(!result.target_touched);

    Disk array_crc = gpt_source(3000);
    array_crc.image[2 * sector_bytes + 16] ^= 1;
    result = run(array_crc, target);
    CHECK_EQ(result.result, InstallResult::BadGpt);
    CHECK(!result.target_touched);

    Disk entry_size = gpt_source(3000);
    put_le32(entry_size.image.data() + sector_bytes + 84, 256);
    reseal_header(entry_size.image, 1);
    result = run(entry_size, target);
    CHECK_EQ(result.result, InstallResult::BadGpt);
    CHECK(!result.target_touched);

    Disk entry_count = gpt_source(3000);
    put_le32(entry_count.image.data() + sector_bytes + 80, 129);
    reseal_header(entry_count.image, 1);
    result = run(entry_count, target);
    CHECK_EQ(result.result, InstallResult::BadGpt);
    CHECK(!result.target_touched);

    CHECK(target.writes.empty());
}

// Analyzes a sound source after one header field was changed and the header
// sealed again.
InstallOutcome analyze_with_field(u32 offset, u64 value, bool wide) {
    Disk source = gpt_source(3000);
    u8* field = source.image.data() + sector_bytes + offset;
    if (wide) {
        put_le64(field, value);
    } else {
        put_le32(field, static_cast<u32>(value));
    }
    reseal_header(source.image, 1);
    return analyze(source);
}

void demands_a_primary_gpt_it_can_copy() {
    // The header must say that it is the one in sector 1.
    for (const u64 my_lba : {0ull, 2ull, 4095ull}) {
        const InstallOutcome result = analyze_with_field(24, my_lba, true);
        CHECK_EQ(result.result, InstallResult::BadGpt);
        CHECK_EQ(result.failed_sector, 1u);
    }
    for (const u32 entry_bytes : {0u, 64u, 127u, 129u, 256u, 512u}) {
        CHECK_EQ(analyze_with_field(84, entry_bytes, false).result, InstallResult::BadGpt);
    }
    CHECK_EQ(analyze_with_field(80, 0xFFFFFFFFu, false).result, InstallResult::BadGpt);
    Disk crowded = gpt_with_a_full_array(129);
    CHECK_EQ(analyze(crowded).result, InstallResult::BadGpt);

    // An array in sector 0 is refused even when its CRC holds.
    Disk at_mbr = gpt_source(3000);
    u8* header = at_mbr.image.data() + sector_bytes;
    put_le64(header + 72, 0);
    put_le32(header + 88, pc_partitions_detail::crc32(at_mbr.image.data(), 2 * 128));
    reseal_header(at_mbr.image, 1);
    CHECK_EQ(analyze(at_mbr).result, InstallResult::BadGpt);

    // A wrong signature under a sound CRC, then a wrong CRC over fields that
    // are all sound: byte 56 is in the disk's GUID.
    CHECK_EQ(analyze_with_field(0, 0, true).result, InstallResult::BadGpt);
    Disk header_crc = gpt_source(3000);
    header_crc.image[sector_bytes + 56] ^= 1;
    CHECK_EQ(analyze(header_crc).result, InstallResult::BadGpt);

    CHECK_EQ(analyze_with_field(12, 91, false).result, InstallResult::BadGpt);
    CHECK_EQ(analyze_with_field(12, 512, false).result, InstallResult::Ok);
    Disk long_header = gpt_source(3000);
    put_le32(long_header.image.data() + sector_bytes + 12, 513);
    CHECK_EQ(analyze(long_header).result, InstallResult::BadGpt);

    Disk full = gpt_with_a_full_array();
    const InstallOutcome result = analyze(full);
    CHECK_EQ(result.result, InstallResult::Ok);
    CHECK_EQ(result.extent, 3001u);
}

void names_the_gpt_sector_that_cannot_be_read() {
    // The header, then each sector of the entry array.
    for (u64 sector = 1; sector < 34; ++sector) {
        Disk source = gpt_with_a_full_array();
        source.fail_read = sector;
        const InstallOutcome result = analyze(source);
        CHECK_EQ(result.result, InstallResult::SourceReadError);
        CHECK_EQ(result.failed_sector, sector);
    }
}

void an_entry_array_outside_the_disk_is_a_read_error() {
    InstallOutcome result = analyze_with_field(72, 4096, true);
    CHECK_EQ(result.result, InstallResult::SourceReadError);
    CHECK_EQ(result.failed_sector, 4096u);

    // One that starts on the disk fails at the first sector past it.
    Disk source = gpt_with_a_full_array();
    put_le64(source.image.data() + sector_bytes + 72, 4090);
    reseal_header(source.image, 1);
    result = analyze(source);
    CHECK_EQ(result.result, InstallResult::SourceReadError);
    CHECK_EQ(result.failed_sector, 4096u);

    // An array of no entries is never read, wherever it is said to be.
    Disk empty = gpt_without_entries();
    u8* header = empty.image.data() + sector_bytes;
    put_le64(header + 72, 4096);
    put_le32(header + 80, 0);
    put_le32(header + 88, 0);
    reseal_header(empty.image, 1);
    CHECK_EQ(analyze(empty).result, InstallResult::NoPartition);

    // On the disk, but past the last partition and so not copied.
    Disk beyond = gpt_source(3000);
    std::memcpy(beyond.image.data() + 3001 * sector_bytes,
                beyond.image.data() + 2 * sector_bytes, sector_bytes);
    put_le64(beyond.image.data() + sector_bytes + 72, 3001);
    reseal_header(beyond.image, 1);
    CHECK_EQ(analyze(beyond).result, InstallResult::BadGpt);
}

void refuses_source_read_errors_before_writing() {
    Disk target{Bytes(8192 * sector_bytes, untouched)};

    Disk mbr = mbr_source(64, 2000);
    mbr.fail_read = 0;
    const InstallOutcome first = run(mbr, target);
    CHECK_EQ(first.result, InstallResult::SourceReadError);
    CHECK_EQ(first.failed_sector, 0u);
    CHECK(!first.target_touched);
    CHECK(target.writes.empty());

    Disk gpt = gpt_source(3000);
    gpt.fail_read = 2;
    const InstallOutcome second = run(gpt, target);
    CHECK_EQ(second.result, InstallResult::SourceReadError);
    CHECK_EQ(second.failed_sector, 2u);
    CHECK(!second.target_touched);
    CHECK(target.writes.empty());
}

void installs_an_mbr_image() {
    Disk source = mbr_source(64, 2000);
    Disk target{Bytes(8192 * sector_bytes, untouched)};
    Progress progress;

    const InstallOutcome result = run(source, target, 0, &record_progress, &progress);
    CHECK_EQ(result.result, InstallResult::Ok);
    CHECK_EQ(result.table, InstallTable::Mbr);
    CHECK_EQ(result.extent, 2064u);
    CHECK(result.target_touched);

    CHECK(sector_equal(target.image, source.image, 0));
    for (u64 sector = 1; sector < 2064; ++sector) {
        CHECK(sector_equal(target.image, source.image, sector));
    }
    CHECK(region_is(target.image, 2064, 8192 - 33, untouched));
    CHECK(region_is(target.image, 8192 - 33, 8192, 0));

    CHECK_EQ(target.writes.front(), 0u);
    CHECK_EQ(target.writes.back(), 0u);
    CHECK_EQ(progress.calls, 33u);
    CHECK_EQ(progress.last, 2063u);
    CHECK_EQ(progress.total, 2063u);
}

void an_mbr_image_fills_a_target_of_its_own_size() {
    Disk source = mbr_source(64, 2000);
    Disk target{Bytes(2064 * sector_bytes, untouched)};
    const InstallOutcome result = run(source, target);
    CHECK_EQ(result.result, InstallResult::Ok);
    CHECK(sector_equal(target.image, source.image, 0));
    for (u64 sector = 1; sector < 2064; ++sector) {
        CHECK(sector_equal(target.image, source.image, sector));
    }
}

void installs_a_gpt_image() {
    Disk source = gpt_source(3000);
    Disk target{Bytes(8192 * sector_bytes, untouched)};
    Progress progress;

    const InstallOutcome result = run(source, target, 0, &record_progress, &progress);
    CHECK_EQ(result.result, InstallResult::Ok);
    CHECK_EQ(result.table, InstallTable::Gpt);
    CHECK_EQ(result.extent, 3001u);
    CHECK(result.target_touched);

    check_protective_mbr(target.image, 8192);
    check_gpt_header(target.image, 1, 1, 8191, 2, 8192);
    check_gpt_header(target.image, 8191, 8191, 1, 8192 - 33, 8192);

    CHECK(sector_equal(target.image, source.image, 2));
    for (u64 sector = 3; sector < 3001; ++sector) {
        CHECK(sector_equal(target.image, source.image, sector));
    }
    const u8* array = target.image.data() + 2 * sector_bytes;
    const u32 array_crc =
        pc_partitions_detail::crc32(array, 2 * pc_partitions_detail::gpt_entry_bytes);
    CHECK_EQ(get_le32(target.image.data() + sector_bytes + 88), array_crc);
    CHECK(std::memcmp(target.image.data() + (8192 - 33) * sector_bytes, array,
                      2 * pc_partitions_detail::gpt_entry_bytes) == 0);
    CHECK(region_is(target.image, 8192 - 32, 8192 - 1, 0));

    CHECK(region_is(target.image, 3001, 8192 - 33, untouched));
    CHECK(sector_is(target.image, 4094, untouched));
    CHECK(sector_is(target.image, 4095, untouched));

    CHECK_EQ(target.writes.front(), 0u);
    CHECK_EQ(target.writes.back(), 0u);
    CHECK_EQ(progress.calls, 47u);
    CHECK_EQ(progress.last, 3000u);
    CHECK_EQ(progress.total, 3000u);
}

void a_mid_write_failure_leaves_sector_zero_clear() {
    Disk source = mbr_source(64, 2000);
    Disk target{Bytes(8192 * sector_bytes, untouched)};
    target.fail_write = 5;

    const InstallOutcome result = run(source, target);
    CHECK_EQ(result.result, InstallResult::TargetWriteError);
    CHECK_EQ(result.failed_sector, 5u);
    CHECK(result.target_touched);
    CHECK(sector_is(target.image, 0, 0));
    CHECK(sector_is(target.image, 5, untouched));
    CHECK_EQ(target.writes.size(), 5u);
}

void an_unreadable_sector_late_in_the_source_leaves_the_target_untouched() {
    Disk source = mbr_source(64, 2000);
    source.fail_read = 2000;
    Disk target{Bytes(8192 * sector_bytes, untouched)};

    const InstallOutcome result = run(source, target);
    CHECK_EQ(result.result, InstallResult::SourceReadError);
    CHECK_EQ(result.failed_sector, 2000u);
    CHECK(!result.target_touched);
    CHECK(target.writes.empty());
}

void a_read_back_mismatch_stops_the_install() {
    Disk source = mbr_source(64, 2000);
    Disk target{Bytes(8192 * sector_bytes, untouched)};
    target.corrupt_read = 7;

    const InstallOutcome result = run(source, target);
    CHECK_EQ(result.result, InstallResult::VerifyError);
    CHECK_EQ(result.failed_sector, 7u);
    CHECK(result.target_touched);
    CHECK(sector_is(target.image, 0, 0));
}

void a_read_back_failure_stops_the_install() {
    Disk source = mbr_source(64, 2000);
    Disk target{Bytes(8192 * sector_bytes, untouched)};
    target.fail_read = 7;

    const InstallOutcome result = run(source, target);
    CHECK_EQ(result.result, InstallResult::TargetReadError);
    CHECK_EQ(result.failed_sector, 7u);
    CHECK(result.target_touched);
    CHECK(sector_is(target.image, 0, 0));
}

// A FAT32 volume of volume_sectors sectors at sector volume_first, free but
// for the root directory, with a pattern in every cluster.
constexpr u32 volume_first = 64;
constexpr u32 volume_sectors = 7000;
constexpr u32 volume_reserved = 32;
constexpr u32 volume_fat_sectors = 60;
constexpr u32 volume_data = volume_first + volume_reserved + 2 * volume_fat_sectors;

void set_cluster(Disk& disk, u32 cluster, u32 value) {
    for (u32 fat = 0; fat < 2; ++fat) {
        const u32 start = volume_first + volume_reserved + fat * volume_fat_sectors;
        put_le32(disk.image.data() + start * sector_bytes + cluster * 4, value);
    }
}

void put_fat32_volume(Disk& disk, u32 cluster_sectors) {
    u8* boot = disk.image.data() + volume_first * sector_bytes;
    std::memset(boot, 0, volume_reserved * sector_bytes);
    boot[0] = 0xEB;
    boot[12] = 2; // 512 bytes a sector
    boot[13] = static_cast<u8>(cluster_sectors);
    boot[14] = volume_reserved;
    boot[16] = 2;
    put_le32(boot + 32, volume_sectors);
    put_le32(boot + 36, volume_fat_sectors);
    put_le32(boot + 44, 2);
    boot[66] = 0x29;
    boot[510] = 0x55;
    boot[511] = 0xAA;
    std::memset(boot + volume_reserved * sector_bytes, 0, 2 * volume_fat_sectors * sector_bytes);
    set_cluster(disk, 0, 0x0FFFFFF0);
    set_cluster(disk, 1, 0x0FFFFFFF);
    set_cluster(disk, 2, 0x0FFFFFFF);
}

Disk fat32_source(u32 cluster_sectors = 1) {
    Disk disk = mbr_source(volume_first, volume_sectors, 8192);
    put_fat32_volume(disk, cluster_sectors);
    return disk;
}

// The sectors from 1 up to end that the target does not hold as the source
// does.
u32 sectors_left_out(const Disk& source, const Disk& target, u64 end) {
    u32 count = 0;
    for (u64 sector = 1; sector < end; ++sector) {
        count += sector_equal(target.image, source.image, sector) ? 0 : 1;
    }
    return count;
}

constexpr u64 volume_end = volume_first + volume_sectors;

void passes_over_the_free_space_of_a_fat32_volume() {
    for (const u32 cluster_sectors : {1u, 8u, 128u}) {
        Disk source = fat32_source(cluster_sectors);
        const u32 clusters =
            (volume_sectors - (volume_data - volume_first)) / cluster_sectors;
        const u32 last = clusters + 1;
        const u32 middle = clusters / 2;
        set_cluster(source, middle, 0x0FFFFFF7); // a bad one is not free
        set_cluster(source, last, 0x0FFFFFFF);
        set_cluster(source, middle + 1, 0xF0000000); // free: the top bits do not count
        Disk target{Bytes(16384 * sector_bytes, untouched)};
        Progress progress;
        const InstallOutcome result = run(source, target, 0, &record_progress, &progress);
        CHECK_EQ(result.result, InstallResult::Ok);
        CHECK(sector_equal(target.image, source.image, 0));
        CHECK_EQ(sectors_left_out(source, target, volume_data), 0u);
        for (const u32 cluster : {2u, middle, last}) {
            for (u32 i = 0; i < cluster_sectors; ++i) {
                const u64 sector = volume_data + u64{cluster - 2} * cluster_sectors + i;
                CHECK(sector_equal(target.image, source.image, sector));
            }
        }
        // The sectors after the last whole cluster are no cluster's.
        for (u64 sector = volume_data + u64{clusters} * cluster_sectors; sector < volume_end;
             ++sector) {
            CHECK(sector_equal(target.image, source.image, sector));
        }
        // At most two runs are copied for each end of what is in use.
        CHECK(sectors_left_out(source, target, volume_end) >
              volume_sectors - (volume_data - volume_first) - 3 * cluster_sectors - 8 * 64);
        CHECK(region_is(target.image, volume_end, 16384 - 33, untouched));
        CHECK_EQ(progress.last, volume_end - 1);
        CHECK_EQ(progress.total, volume_end - 1);
    }
}

void a_bad_sector_in_free_space_does_not_stop_the_install() {
    Disk source = fat32_source();
    source.fail_read = volume_end - 1000;
    Disk target{Bytes(16384 * sector_bytes, untouched)};
    target.fail_write = volume_end - 2000;
    CHECK_EQ(run(source, target).result, InstallResult::Ok);
}

void a_fat_that_cannot_be_read_leaves_the_target_untouched() {
    Disk source = fat32_source();
    source.fail_read = volume_first + volume_reserved + 5;
    Disk target{Bytes(16384 * sector_bytes, untouched)};
    const InstallOutcome result = run(source, target);
    CHECK_EQ(result.result, InstallResult::SourceReadError);
    CHECK_EQ(result.failed_sector, source.fail_read);
    CHECK(!result.target_touched);
    CHECK(target.writes.empty());
}

// Installs source, whose image ends at sector end, and wants every sector of
// it copied.
void copies_whole(Disk source, u64 end) {
    Disk target{Bytes(16384 * sector_bytes, untouched)};
    CHECK_EQ(run(source, target).result, InstallResult::Ok);
    CHECK_EQ(sectors_left_out(source, target, end), 0u);
}

void copies_what_it_cannot_tell_free_space_in() {
    // The second FAT is the active one.
    Disk unmirrored = fat32_source();
    unmirrored.image[volume_first * sector_bytes + 40] = 0x81;
    copies_whole(unmirrored, volume_end);

    // The volume reaches past its partition.
    Disk too_long = fat32_source();
    write_mbr(too_long.image, {{0x0C, volume_first, volume_sectors - 1, true}});
    copies_whole(too_long, volume_end - 1);

    // Another partition, which may lie anywhere.
    Disk several = fat32_source();
    write_mbr(several.image, {{0x0C, volume_first, volume_sectors, true},
                              {0x83, volume_first + 5000, 1000, false}});
    copies_whole(several, volume_end);
}

void passes_over_the_free_space_of_a_gpt_volume() {
    Disk source = fat32_source();
    std::memset(source.image.data(), 0, sector_bytes);
    write_gpt(source.image, {{volume_first, volume_end - 1, true}});
    Disk target{Bytes(16384 * sector_bytes, untouched)};
    CHECK_EQ(run(source, target).result, InstallResult::Ok);
    CHECK_EQ(sectors_left_out(source, target, volume_data), 1u); // the header, made anew
    CHECK(sectors_left_out(source, target, volume_end) > 6000);

    // The entry array is copied wherever it lies, for the backup table.
    const u64 array = volume_data + 5000;
    std::memcpy(source.image.data() + array * sector_bytes,
                source.image.data() + 2 * sector_bytes, sector_bytes);
    put_le64(source.image.data() + sector_bytes + 72, array);
    reseal_header(source.image, 1);
    Disk moved{Bytes(16384 * sector_bytes, untouched)};
    CHECK_EQ(run(source, moved).result, InstallResult::Ok);
    CHECK(sector_equal(moved.image, source.image, array));
    CHECK(std::memcmp(moved.image.data() + (16384 - 33) * sector_bytes,
                      source.image.data() + array * sector_bytes, 128) == 0);
}

Bytes node(u8 type, u8 sub_type, const Bytes& payload) {
    Bytes path{type, sub_type, static_cast<u8>(4 + payload.size()), 0};
    path.insert(path.end(), payload.begin(), payload.end());
    return path;
}

Bytes end_node() {
    return Bytes{0x7F, 0xFF, 4, 0};
}

Bytes disk_path() {
    Bytes path = node(0x01, 0x01, {0x00, 0x1F, 0x00});
    const Bytes second = node(0x03, 0x12, {0xAA, 0xBB});
    path.insert(path.end(), second.begin(), second.end());
    const Bytes end = end_node();
    path.insert(path.end(), end.begin(), end.end());
    return path;
}

Bytes partition_path() {
    Bytes path = disk_path();
    path.resize(path.size() - 4);
    const Bytes partition = node(0x03, 0x17, {0x01});
    path.insert(path.end(), partition.begin(), partition.end());
    const Bytes end = end_node();
    path.insert(path.end(), end.begin(), end.end());
    return path;
}

void compares_device_paths() {
    const Bytes disk = disk_path();
    const Bytes partition = partition_path();
    CHECK(device_path_starts_with(disk.data(), partition.data()));
    CHECK(device_path_starts_with(disk.data(), disk.data()));
    CHECK(!device_path_starts_with(partition.data(), disk.data()));

    Bytes different = disk;
    different[8] ^= 1; // the second node's subtype
    CHECK(!device_path_starts_with(different.data(), partition.data()));

    const Bytes ended = end_node();
    CHECK(!device_path_starts_with(disk.data(), ended.data()));
    CHECK(!device_path_starts_with(ended.data(), disk.data()));

    const Bytes short_node{0x01, 0x01, 3, 0};
    CHECK(!device_path_starts_with(short_node.data(), partition.data()));
    const Bytes empty_node{0x01, 0x01, 0, 0};
    CHECK(!device_path_starts_with(empty_node.data(), partition.data()));
    const Bytes huge_node{0x01, 0x01, 0xFF, 0xFF};
    CHECK(!device_path_starts_with(huge_node.data(), partition.data()));
    const Bytes long_end{0x7F, 0xFF, 5, 0, 0};
    CHECK(!device_path_starts_with(long_end.data(), partition.data()));
}

Bytes path_of(std::initializer_list<Bytes> nodes) {
    Bytes path;
    for (const Bytes& node : nodes) {
        path.insert(path.end(), node.begin(), node.end());
    }
    const Bytes end = end_node();
    path.insert(path.end(), end.begin(), end.end());
    return path;
}

void describes_device_paths() {
    char out[24];
    const Bytes pci = path_of({node(0x01, 0x01, {0x00, 0x1F})});
    device_path_describe(pci.data(), out, sizeof out);
    CHECK(std::string(out) == "PCI 31.0");

    const Bytes sata = path_of({node(0x03, 0x12, {0x34, 0x12, 0x00, 0x00, 0x00, 0x00})});
    device_path_describe(sata.data(), out, sizeof out);
    CHECK(std::string(out) == "SATA port 4660");

    const Bytes usb = path_of({node(0x03, 0x05, {})});
    device_path_describe(usb.data(), out, sizeof out);
    CHECK(std::string(out) == "USB");

    const Bytes nvme = path_of({node(0x03, 0x17, {})});
    device_path_describe(nvme.data(), out, sizeof out);
    CHECK(std::string(out) == "NVMe");

    const Bytes unknown = path_of({node(0x02, 0x01, {0x01})});
    device_path_describe(unknown.data(), out, sizeof out);
    CHECK(std::string(out) == "disk");

    const Bytes last_wins = path_of({node(0x01, 0x01, {0x00, 0x1F}),
                                     node(0x03, 0x05, {})});
    device_path_describe(last_wins.data(), out, sizeof out);
    CHECK(std::string(out) == "USB");

    const Bytes malformed{0x01, 0x01, 0x03, 0x00};
    device_path_describe(malformed.data(), out, sizeof out);
    CHECK(std::string(out) == "disk");

    const Bytes huge{0x01, 0x01, 0xFF, 0xFF};
    device_path_describe(huge.data(), out, sizeof out);
    CHECK(std::string(out) == "disk");

    device_path_describe(nullptr, out, sizeof out);
    CHECK(std::string(out) == "disk");

    char small[5];
    device_path_describe(sata.data(), small, sizeof small);
    CHECK(std::string(small) == "SATA");
}

void reads_the_typed_yes() {
    YesLine line;
    CHECK(!line.is_yes());
    line.push('Y');
    line.push('E');
    line.push('S');
    CHECK(line.is_yes());
    line.push('X');
    CHECK(!line.is_yes());
    CHECK(line.backspace());
    CHECK(line.is_yes());

    YesLine long_line;
    for (u32 i = 0; i < 9; ++i) {
        long_line.push(static_cast<char>('a' + i));
    }
    while (long_line.backspace()) {
    }
    long_line.push('Y');
    long_line.push('E');
    long_line.push('S');
    CHECK(long_line.is_yes());

    YesLine lower;
    lower.push('y');
    lower.push('e');
    lower.push('s');
    CHECK(!lower.is_yes());
}

void detects_target_tables() {
    u8 sector[sector_bytes]{};
    CHECK_EQ(partition_table_kind(sector), InstallPartitionTable::None);

    Bytes mbr(sector_bytes, 0);
    write_mbr(mbr, {{0x0C, 64, 100, false}});
    CHECK_EQ(partition_table_kind(mbr.data()), InstallPartitionTable::Mbr);

    Bytes gpt(sector_bytes, 0);
    gpt[446 + 4] = 0xEE;
    gpt[510] = 0x55;
    gpt[511] = 0xAA;
    CHECK_EQ(partition_table_kind(gpt.data()), InstallPartitionTable::Gpt);

    Bytes protective_only(sector_bytes, 0);
    protective_only[446 + 4] = 0xEE;
    CHECK_EQ(partition_table_kind(protective_only.data()), InstallPartitionTable::Gpt);

    CHECK(std::string(partition_table_text(InstallPartitionTable::None)) ==
          "no partition table");
    CHECK(std::string(partition_table_text(InstallPartitionTable::Mbr)) == "MBR");
    CHECK(std::string(partition_table_text(InstallPartitionTable::Gpt)) == "GPT");
}

}

int main() {
    refuses_a_source_without_a_signature();
    refuses_extended_partitions();
    refuses_a_table_without_a_used_partition();
    refuses_an_image_past_one_gib();
    refuses_a_target_that_is_too_small();
    refuses_a_source_shorter_than_its_table();
    refuses_bad_primary_gpt_headers();
    demands_a_primary_gpt_it_can_copy();
    names_the_gpt_sector_that_cannot_be_read();
    an_entry_array_outside_the_disk_is_a_read_error();
    refuses_source_read_errors_before_writing();
    installs_an_mbr_image();
    an_mbr_image_fills_a_target_of_its_own_size();
    installs_a_gpt_image();
    a_mid_write_failure_leaves_sector_zero_clear();
    an_unreadable_sector_late_in_the_source_leaves_the_target_untouched();
    a_read_back_mismatch_stops_the_install();
    a_read_back_failure_stops_the_install();
    passes_over_the_free_space_of_a_fat32_volume();
    a_bad_sector_in_free_space_does_not_stop_the_install();
    a_fat_that_cannot_be_read_leaves_the_target_untouched();
    copies_what_it_cannot_tell_free_space_in();
    passes_over_the_free_space_of_a_gpt_volume();
    compares_device_paths();
    describes_device_paths();
    reads_the_typed_yes();
    detects_target_tables();
    return check::finish("test_install_plan");
}
