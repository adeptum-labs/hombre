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

#include "usb_volumes.hpp"

#include "../common/block_cache.hpp"
#include "../common/fat_volumes.hpp"
#include "../common/serial.hpp"
#include "hard_disks.hpp"

namespace hombre {

namespace {

// One stick as the volumes read it: the whole disk through its cache.
struct UsbDisk {
    BlockCache* cache;
    FatDiskWindow window;
};

struct UsbVolume {
    UsbDisk* disk;
    FatVolume volume;
    char device[kFatVolumeNameBytes];
};

constinit UsbDisk usb_disks[kMaxUsbDisks]{};
constinit UsbVolume usb_volumes[kMaxUsbVolumes]{};
constinit u32 volume_count = 0;
// The reader the boot's scan mounts each partition with to try it.
constinit Fat32Reader scan_reader{};

bool read_cached(void* ctx, u64 sector, u8* out) {
    return static_cast<BlockCache*>(ctx)->read(sector, out);
}

bool is_usb(const Disk& disk) {
    const char* kind = disk.kind;
    return kind != nullptr && kind[0] == 'u' && kind[1] == 's' && kind[2] == 'b' &&
           kind[3] == '\0';
}

const UsbVolume* find_volume(const char* name) {
    u32 index = 0;
    if (!fat_volume_index(name, index) || index >= volume_count) {
        return nullptr;
    }
    return &usb_volumes[index];
}

}

void usb_volumes_find(const Disk* disks, u32 count) {
    volume_count = 0;
    u32 disk_count = 0;
    for (u32 n = 0; n < count && n < kMaxHardDisks && disk_count < kMaxUsbDisks; ++n) {
        const Disk& disk = disks[n];
        BlockCache* cache = hard_disk_cache(n);
        if (disk.dev.read == nullptr || !is_usb(disk) || cache == nullptr) {
            continue;
        }
        UsbDisk& usb = usb_disks[disk_count++];
        usb.cache = cache;
        usb.window = FatDiskWindow{&read_cached, cache, disk.sectors, disk.lba_bytes};
        FatVolume found[kMaxUsbVolumes];
        const u32 room = kMaxUsbVolumes - volume_count;
        const u32 added = fat_volumes_find(usb.window, scan_reader, found, room);
        for (u32 i = 0; i < added; ++i) {
            UsbVolume& volume = usb_volumes[volume_count];
            volume.disk = &usb;
            volume.volume = found[i];
            fat_volume_name(volume_count, volume.device);
            ++volume_count;
            serial::write("hd");
            serial::write_dec(n);
            serial::write(": ");
            serial::write(volume.device);
            serial::write(": FAT volume, ");
            serial::write_dec(found[i].sectors);
            serial::write(" sectors\n");
        }
    }
}

u32 usb_volume_count() {
    return volume_count;
}

const char* usb_volume_device(u32 i) {
    return i < volume_count ? usb_volumes[i].device : "";
}

bool usb_volume_exists(const char* name) {
    return find_volume(name) != nullptr;
}

Fat32Error usb_volume_mount(const char* name, Fat32Reader& reader) {
    const UsbVolume* volume = find_volume(name);
    if (volume == nullptr) {
        return Fat32Error::NotFound;
    }
    return fat_volume_mount(reader, volume->disk->window, volume->volume);
}

}
