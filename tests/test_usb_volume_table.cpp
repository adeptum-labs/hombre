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
#include "usb_volume_table.hpp"

#include <cstring>

using namespace hombre;

namespace {

FatVolume volume_at(u64 start) {
    return FatVolume{start, 1000};
}

// Volumes found at boot are numbered in the order they are added.
void boot_order() {
    UsbVolumeTable table;
    u32 number = 99;
    CHECK(table.add(0, volume_at(2048), number));
    CHECK_EQ(number, 0u);
    CHECK(table.add(0, volume_at(8192), number));
    CHECK_EQ(number, 1u);
    CHECK(table.add(1, volume_at(2048), number));
    CHECK_EQ(number, 2u);
    CHECK_EQ(table.count(), 3u);
    CHECK_EQ(table.nth(0)->number, 0u);
    CHECK_EQ(table.nth(2)->stick, 1u);
    CHECK(table.nth(3) == nullptr);
    CHECK_EQ(table.find(1)->volume.start_lba, 8192u);
}

// A number an unplugged stick gave up goes to the next volume added, and
// the volumes after it keep theirs.
void unplug_frees_numbers() {
    UsbVolumeTable table;
    u32 number = 0;
    table.add(0, volume_at(1), number);
    table.add(1, volume_at(2), number);
    table.add(1, volume_at(3), number);
    table.add(2, volume_at(4), number);
    u32 removed[kMaxUsbVolumes] = {};
    CHECK_EQ(table.remove_stick(1, removed), 2u);
    CHECK_EQ(removed[0], 1u);
    CHECK_EQ(removed[1], 2u);
    CHECK_EQ(table.count(), 2u);
    CHECK(table.find(1) == nullptr);
    CHECK_EQ(table.find(3)->stick, 2u);
    // The listing goes by number: USB0:, then USB3:.
    CHECK_EQ(table.nth(0)->number, 0u);
    CHECK_EQ(table.nth(1)->number, 3u);
    CHECK(table.add(3, volume_at(5), number));
    CHECK_EQ(number, 1u);
    CHECK(table.add(3, volume_at(6), number));
    CHECK_EQ(number, 2u);
    CHECK(table.add(3, volume_at(7), number));
    CHECK_EQ(number, 4u);
    CHECK_EQ(table.remove_stick(7, removed), 0u);
}

void full_table() {
    UsbVolumeTable table;
    u32 number = 0;
    for (u32 i = 0; i < kMaxUsbVolumes; ++i) {
        CHECK(table.add(i % kMaxUsbSticks, volume_at(i), number));
        CHECK_EQ(number, i);
    }
    CHECK(!table.add(0, volume_at(99), number));
    u32 removed[kMaxUsbVolumes] = {};
    CHECK_EQ(table.remove_stick(2, removed), 2u);
    CHECK(table.add(0, volume_at(99), number));
    CHECK_EQ(number, 2u);
    table.clear();
    CHECK_EQ(table.count(), 0u);
}

// A disk of 512-byte sectors in memory that counts its reads.
struct MemoryDisk {
    u8 sectors[64][512];
    u32 reads = 0;
    u32 writes = 0;
};

bool read_memory(void* ctx, u64 sector, u8* out) {
    MemoryDisk& disk = *static_cast<MemoryDisk*>(ctx);
    if (sector >= 64) {
        return false;
    }
    ++disk.reads;
    std::memcpy(out, disk.sectors[sector], 512);
    return true;
}

bool write_memory(void* ctx, u64 sector, const u8* data) {
    MemoryDisk& disk = *static_cast<MemoryDisk*>(ctx);
    if (sector >= 64) {
        return false;
    }
    ++disk.writes;
    std::memcpy(disk.sectors[sector], data, 512);
    return true;
}

// A write reaches the stick only while it is the one mounted, and only one
// that may be written.
void write_guard() {
    static MemoryDisk disk{};
    UsbStickState state{true, 7};
    UsbVolumeMount mount;
    mount.stick = FatDiskWindow{&read_memory, &disk, 64, 512};
    mount.state = &state;
    mount.generation = state.generation;
    u8 data[512] = {0xA5};
    CHECK(!usb_volume_mount_write(mount, 3, data));
    mount.stick.write = &write_memory;
    CHECK(usb_volume_mount_write(mount, 3, data));
    CHECK_EQ(disk.sectors[3][0], 0xA5u);
    state.generation = 8;
    CHECK(!usb_volume_mount_write(mount, 3, data));
    state.generation = 7;
    state.present = false;
    CHECK(!usb_volume_mount_write(mount, 3, data));
    CHECK_EQ(disk.writes, 1u);
}

// The mount reads the stick while it is the one mounted, and fails, without
// reaching the disk, once it is gone or its slot holds another.
void mount_guard() {
    static MemoryDisk disk{};
    disk.sectors[3][0] = 0x5A;
    const FatDiskWindow window{&read_memory, &disk, 64, 512};
    UsbStickState state{true, 7};
    UsbVolumeMount mount;
    mount.stick = window;
    mount.state = &state;
    mount.generation = state.generation;
    mount.guarded = FatDiskWindow{&usb_volume_mount_read, &mount, 64, 512};
    u8 out[512] = {};
    CHECK(mount.guarded.read(mount.guarded.ctx, 3, out));
    CHECK_EQ(out[0], 0x5Au);
    CHECK_EQ(disk.reads, 1u);
    state.present = false;
    CHECK(!mount.guarded.read(mount.guarded.ctx, 3, out));
    // The slot taken by the next stick.
    state.present = true;
    state.generation = 8;
    CHECK(!mount.guarded.read(mount.guarded.ctx, 3, out));
    CHECK_EQ(disk.reads, 1u);
    // An empty mount reads nothing.
    UsbVolumeMount empty;
    CHECK(!usb_volume_mount_read(&empty, 0, out));
    // Mounting a stick that is gone fails before any read.
    Fat32Reader reader;
    UsbStickState gone{false, 1};
    UsbVolumeMount later;
    CHECK(usb_volume_mount_on(later, window, gone, FatVolume{0, 64}, reader) ==
          Fat32Error::NotFound);
    CHECK_EQ(disk.reads, 1u);
}

}

int main() {
    boot_order();
    unplug_frees_numbers();
    full_table();
    mount_guard();
    write_guard();
    return check::finish("test_usb_volume_table");
}
