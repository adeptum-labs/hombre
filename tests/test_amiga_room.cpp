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
#include "amiga_room.hpp"
#include "check.hpp"

#include <cstring>
#include <vector>

using namespace hombre;

namespace {

struct PcDisk {
    std::vector<u8> bytes;
    bool read_only = false;
    u64 fail_at = ~0ull;
    u32 flushes = 0;
    u32 bad_flush = ~0u;

    explicit PcDisk(u32 sectors) : bytes(usize{sectors} * 512, 0xA5) {
        std::memset(bytes.data() + 446, 0, 64);
        bytes[510] = 0x55;
        bytes[511] = 0xAA;
        bytes[0] = 0xFA;
    }
    u64 sectors() const { return bytes.size() / 512; }
    void part(u32 n, u8 type, u32 first, u32 count) {
        u8* entry = bytes.data() + 446 + 16 * n;
        entry[4] = type;
        amiga_room_detail::put_le32(entry + 8, first);
        amiga_room_detail::put_le32(entry + 12, count);
    }
    bool writable() const { return !read_only; }
    bool read(u64 sector, u8* out) {
        std::memcpy(out, bytes.data() + sector * 512, 512);
        return true;
    }
    bool write(u64 sector, const u8* data) {
        if (sector == fail_at) {
            return false;
        }
        std::memcpy(bytes.data() + sector * 512, data, 512);
        return true;
    }
    bool flush() { return flushes++ != bad_flush; }
};

bool read_disk(void* ctx, u64 sector, u8* out) {
    return static_cast<PcDisk*>(ctx)->read(sector, out);
}

constexpr u64 kAll = ~0ull;
constexpr u32 kSectors = 131072;  // 64 MiB

void the_partition_takes_the_room_after_the_others() {
    PcDisk disk(kSectors);
    disk.part(0, 0x0C, 2048, 30001);
    const std::vector<u8> before = disk.bytes;
    const AmigaRoom found = find_amiga_room(disk, disk.sectors());
    CHECK(found.result == AmigaRoomResult::Ok);
    CHECK(disk.bytes == before);
    const AmigaRoom made = make_amiga_room(disk, disk.sectors(), kAll);
    CHECK(made.result == AmigaRoomResult::Ok);
    CHECK_EQ(made.first, 32768u);
    CHECK_EQ(made.sectors, kSectors - 32768u);
    CHECK_EQ(made.entry, 1u);
    // Only the entry and the cleared start changed.
    for (usize i = 0; i < before.size(); ++i) {
        const bool entry = i >= 462 && i < 478;
        const bool start = i >= usize{32768} * 512 && i < usize{32768 + 128} * 512;
        if (!entry && !start && disk.bytes[i] != before[i]) {
            CHECK_EQ(i, usize{0});
        }
    }
    // The boot finds it as a disk of the Amiga's without partitions.
    AmigaPartitions partitions{};
    CHECK(find_amiga_partitions(&read_disk, &disk, disk.sectors(), partitions) == RdbError::Ok);
    CHECK_EQ(partitions.container_count, 1u);
    CHECK_EQ(partitions.containers[0].first, 32768u);
    CHECK_EQ(partitions.count, 0u);
    CHECK(make_amiga_room(disk, disk.sectors(), kAll).result == AmigaRoomResult::NoRoom);
}

// Nothing is written when there may be something the table does not tell of.
void doubtful_disks_are_left_alone() {
    const auto refused = [](auto&& change) {
        PcDisk disk(kSectors);
        disk.part(0, 0x0C, 2048, 30720);
        change(disk);
        const std::vector<u8> before = disk.bytes;
        CHECK(make_amiga_room(disk, disk.sectors(), kAll).result == AmigaRoomResult::BadTable);
        CHECK(disk.bytes == before);
    };
    // An entry of type 0 with sectors, or with a boot flag alone.
    refused([](PcDisk& d) { d.part(1, 0, 0, 60000); });
    refused([](PcDisk& d) { d.bytes[446 + 16] = 0x80; });
    // A Rigid Disk Block beside the table.
    refused([](PcDisk& d) { std::memcpy(d.bytes.data() + 3 * 512, "RDSK", 4); });
    // A FAT volume longer than its partition.
    const auto fat = [](PcDisk& d, u32 sectors) {
        u8* boot = d.bytes.data() + 2048 * 512;
        std::memset(boot, 0, 512);
        const u8 start[] = {0xEB, 0x58, 0x90, 'M', 'S', 'D', 'O', 'S', '5', '.', '0',
                            0x00, 0x02, 0x01, 0x20, 0x00, 0x02};
        std::memcpy(boot, start, sizeof start);
        boot[21] = 0xF8;
        amiga_room_detail::put_le32(boot + 32, sectors);
        std::memcpy(boot + 82, "FAT32   ", 8);
        boot[510] = 0x55;
        boot[511] = 0xAA;
        CHECK(pc_partitions_detail::fat_boot_sector(boot));
    };
    refused([&](PcDisk& d) { fat(d, 30721); });
    PcDisk fits(kSectors);
    fits.part(0, 0x0C, 2048, 30720);
    fat(fits, 30720);
    CHECK(find_amiga_room(fits, fits.sectors()).result == AmigaRoomResult::Ok);
}

// An extended partition is one stretch, whatever is in it.
void extended_partitions_are_kept() {
    for (const u8 type : {0x05, 0x0F, 0x85}) {
        PcDisk disk(kSectors);
        disk.part(0, 0x83, 2048, 2048);
        disk.part(2, type, 4096, 61440);
        const AmigaRoom room = find_amiga_room(disk, disk.sectors());
        CHECK_EQ(room.first, 65536u);
        CHECK_EQ(room.entry, 1u);
    }
}

void a_table_not_confirmed_is_told_of() {
    PcDisk disk(kSectors);
    disk.part(0, 0x0C, 2048, 30720);
    disk.bad_flush = 0;
    const std::vector<u8> before = disk.bytes;
    CHECK(make_amiga_room(disk, disk.sectors(), kAll).result == AmigaRoomResult::Io);
    CHECK(std::memcmp(disk.bytes.data(), before.data(), 512) == 0);
    disk.flushes = 0;
    disk.bad_flush = 1;
    CHECK(make_amiga_room(disk, disk.sectors(), kAll).result == AmigaRoomResult::Unsure);
}

void a_smaller_one_leaves_room_for_the_next() {
    PcDisk disk(kSectors);
    disk.part(0, 0x0C, 2048, 30720);
    const AmigaRoom first = make_amiga_room(disk, disk.sectors(), 20000);
    CHECK_EQ(first.first, 32768u);
    CHECK_EQ(first.sectors, 20480u);
    const AmigaRoom second = make_amiga_room(disk, disk.sectors(), 1);
    CHECK_EQ(second.first, 32768u + 20480u);
    CHECK_EQ(second.sectors, amiga_room_detail::kLeastSectors);
    CHECK_EQ(second.entry, 2u);
    AmigaPartitions partitions{};
    CHECK(find_amiga_partitions(&read_disk, &disk, disk.sectors(), partitions) == RdbError::Ok);
    CHECK_EQ(partitions.container_count, 2u);
}

void the_largest_gap_is_taken() {
    PcDisk disk(kSectors);
    disk.part(0, 0x83, 90112, 20480);
    disk.part(2, 0x07, 4096, 4096);
    const AmigaRoom room = find_amiga_room(disk, disk.sectors());
    CHECK(room.result == AmigaRoomResult::Ok);
    CHECK_EQ(room.first, 8192u);
    CHECK_EQ(room.sectors, 90112u - 8192u);
    CHECK_EQ(room.entry, 1u);
    // In front of the only partition.
    PcDisk late(kSectors);
    late.part(3, 0x07, 100000, kSectors - 100000);
    const AmigaRoom front = find_amiga_room(late, late.sectors());
    CHECK_EQ(front.first, 2048u);
    CHECK_EQ(front.sectors, 98304u - 2048u + 0u);
}

void a_large_disk_is_counted_right() {
    PcDisk disk(2048);
    disk.part(0, 0x0C, 2048, 129024);
    AmigaRoom room = amiga_room_in(disk.bytes.data(), 234441648);
    CHECK_EQ(room.first, 131072u);
    CHECK_EQ(room.sectors, 234440704u - 131072u);
    room = amiga_room_in(disk.bytes.data(), 0x200000000ull);
    CHECK(room.result == AmigaRoomResult::Ok);
    CHECK_EQ(u64{room.first} + room.sectors, 0xFFFFF800ull);
}

void other_disks_are_left_alone() {
    PcDisk full(kSectors);
    for (u32 i = 0; i < 4; ++i) {
        full.part(i, 0x83, 2048 + i * 4096, 4096);
    }
    PcDisk packed(kSectors);
    packed.part(0, 0x83, 2048, kSectors - 2048);
    PcDisk gpt(kSectors);
    gpt.part(0, 0xEE, 1, kSectors - 1);
    PcDisk none(kSectors);
    none.bytes[510] = 0;
    PcDisk empty(kSectors);
    PcDisk bad(kSectors);
    bad.part(0, 0x83, 2048, kSectors);
    PcDisk locked(kSectors);
    locked.part(0, 0x83, 2048, 4096);
    locked.read_only = true;
    const auto refuses = [](PcDisk& disk, AmigaRoomResult why) {
        const std::vector<u8> before = disk.bytes;
        CHECK(make_amiga_room(disk, disk.sectors(), kAll).result == why);
        CHECK(disk.bytes == before);
    };
    refuses(full, AmigaRoomResult::Full);
    refuses(packed, AmigaRoomResult::NoRoom);
    refuses(gpt, AmigaRoomResult::Gpt);
    refuses(none, AmigaRoomResult::NoTable);
    refuses(empty, AmigaRoomResult::BadTable);
    refuses(bad, AmigaRoomResult::BadTable);
    refuses(locked, AmigaRoomResult::ReadOnly);
}

void a_failed_write_leaves_the_table() {
    PcDisk disk(kSectors);
    disk.part(0, 0x0C, 2048, 30720);
    const std::vector<u8> table(disk.bytes.begin(), disk.bytes.begin() + 512);
    disk.fail_at = 32768 + 5;
    CHECK(make_amiga_room(disk, disk.sectors(), kAll).result == AmigaRoomResult::Io);
    CHECK(std::equal(table.begin(), table.end(), disk.bytes.begin()));
}

}

int main() {
    the_partition_takes_the_room_after_the_others();
    a_smaller_one_leaves_room_for_the_next();
    doubtful_disks_are_left_alone();
    extended_partitions_are_kept();
    a_table_not_confirmed_is_told_of();
    the_largest_gap_is_taken();
    a_large_disk_is_counted_right();
    other_disks_are_left_alone();
    a_failed_write_leaves_the_table();
    return check::finish("test_amiga_room");
}
