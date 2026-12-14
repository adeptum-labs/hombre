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

constexpr u64 kPageBytes = 4096;
// A stick plugged in after boot is only browsed, so its cache is smaller
// than the hard disks' own.
constexpr u32 kHotCacheEntries = 1024;

constexpr u64 pages_for(u64 bytes) {
    return (bytes + kPageBytes - 1) / kPageBytes;
}

// One stick as the volumes read it: the whole disk through a cache, the
// hard disks' one for a stick found at boot, the slot's own for one
// plugged in later.
struct Stick {
    bool used = false;
    const void* key = nullptr;
    BlockCache* cache = nullptr;
    FatDiskWindow window{};
    UsbStickState state{};
    bool writable = false;
};

constinit Stick sticks[kMaxUsbSticks]{};
// The caches of the sticks plugged in after boot, one per slot once used.
constinit BlockCache hot_caches[kMaxUsbSticks]{};
constinit bool hot_cache_ready[kMaxUsbSticks]{};
constinit BlockCache::Entry* hot_entries[kMaxUsbSticks]{};
constinit u32* hot_buckets[kMaxUsbSticks]{};
constinit u8* hot_data[kMaxUsbSticks]{};
constinit UsbVolumeTable table{};
constinit char names[kMaxUsbVolumes][kFatVolumeNameBytes]{};
constinit u32 changes = 0;
// The reader the scans mount each partition with to try it.
constinit Fat32Reader scan_reader{};

bool read_cached(void* ctx, u64 sector, u8* out) {
    return static_cast<BlockCache*>(ctx)->read(sector, out);
}

bool write_cached(void* ctx, u64 sector, const u8* data) {
    return static_cast<BlockCache*>(ctx)->write(sector, data);
}

bool is_usb(const Disk& disk) {
    const char* kind = disk.kind;
    return kind != nullptr && kind[0] == 'u' && kind[1] == 's' && kind[2] == 'b' &&
           kind[3] == '\0';
}

// Lets the window write the stick, up to the end of the volume's partition:
// a boot sector may claim more than its partition has.
void allow_writes(FatDiskWindow& window, const FatVolume& volume) {
    const u64 end = volume.start_lba + volume.sectors;
    if (end < window.sectors) {
        window.sectors = end;
    }
    window.write = &write_cached;
}

void name_all() {
    for (u32 n = 0; n < kMaxUsbVolumes; ++n) {
        fat_volume_name(n, names[n]);
    }
}

const UsbVolumeTable::Entry* find_volume(const char* name) {
    u32 number = 0;
    if (!fat_volume_index(name, number)) {
        return nullptr;
    }
    return table.find(number);
}

// Takes the next free slot for a stick read through `cache`. Every slot
// change makes a new generation, so no mount of the slot's last stick
// reads this one.
Stick* take_slot(u32& index, const void* key, BlockCache* cache, const Disk& disk) {
    for (u32 i = 0; i < kMaxUsbSticks; ++i) {
        Stick& stick = sticks[i];
        if (stick.used) {
            continue;
        }
        index = i;
        stick.used = true;
        stick.key = key;
        stick.cache = cache;
        stick.window = FatDiskWindow{&read_cached, cache, disk.sectors, disk.lba_bytes};
        stick.writable = !disk.read_only && cache->writable();
        stick.state.present = true;
        ++stick.state.generation;
        return &stick;
    }
    return nullptr;
}

bool free_slot(u32& index) {
    for (u32 i = 0; i < kMaxUsbSticks; ++i) {
        if (!sticks[i].used) {
            index = i;
            return true;
        }
    }
    return false;
}

// Finds the stick's volumes and adds them to the table. Logs each after
// `prefix`, which ends in ": ".
u32 add_volumes(Stick& stick, u32 index, void (*prefix)(u32), u32 prefix_value) {
    FatVolume found[kMaxUsbVolumes];
    const u32 count = fat_volumes_find(stick.window, scan_reader, found, kMaxUsbVolumes);
    u32 added = 0;
    for (u32 i = 0; i < count; ++i) {
        u32 number = 0;
        if (!table.add(index, found[i], number)) {
            prefix(prefix_value);
            serial::write("no room for another USB volume\n");
            break;
        }
        ++added;
        prefix(prefix_value);
        serial::write(names[number]);
        serial::write(": FAT volume, ");
        serial::write_dec(found[i].sectors);
        serial::write(" sectors\n");
    }
    return added;
}

void hard_disk_prefix(u32 n) {
    serial::write("hd");
    serial::write_dec(n);
    serial::write(": ");
}

void storage_prefix(u32 n) {
    serial::write("usb: storage ");
    serial::write_dec(n);
    serial::write(": ");
}

// The cache of a stick slot for sticks plugged in after boot, set up to
// read `disk`. Its pages are taken the first time and kept.
BlockCache* hot_cache(u32 index, const Disk& disk, PhysAllocator& pages) {
    if (!hot_cache_ready[index]) {
        const u64 entries =
            pages.alloc_pages(pages_for(sizeof(BlockCache::Entry) * kHotCacheEntries));
        const u64 buckets =
            pages.alloc_pages(pages_for(sizeof(u32) * BlockCache::buckets_for(kHotCacheEntries)));
        const u64 data = pages.alloc_pages(
            pages_for(static_cast<u64>(BlockCache::kSectorBytes) * kHotCacheEntries));
        if (entries == 0 || buckets == 0 || data == 0) {
            // What was taken stays taken, as for the hard disks' caches.
            return nullptr;
        }
        hot_entries[index] = reinterpret_cast<BlockCache::Entry*>(pages.to_ptr(entries));
        hot_buckets[index] = reinterpret_cast<u32*>(pages.to_ptr(buckets));
        hot_data[index] = pages.to_ptr(data);
        hot_cache_ready[index] = true;
    }
    BlockCache& cache = hot_caches[index];
    cache.init(disk.dev, hot_entries[index], hot_buckets[index], hot_data[index],
               kHotCacheEntries);
    return &cache;
}

}

void usb_volumes_find(const Disk* disks, u32 count) {
    name_all();
    table.clear();
    for (u32 n = 0; n < count && n < kMaxHardDisks; ++n) {
        const Disk& disk = disks[n];
        BlockCache* cache = hard_disk_cache(n);
        if (disk.dev.read == nullptr || !is_usb(disk) || cache == nullptr) {
            continue;
        }
        u32 index = 0;
        Stick* stick = take_slot(index, disk.dev.ctx, cache, disk);
        if (stick == nullptr) {
            break;
        }
        add_volumes(*stick, index, &hard_disk_prefix, n);
    }
}

u32 usb_volumes_add(const Disk& disk, u32 number, PhysAllocator& pages) {
    if (names[0][0] == '\0') {
        name_all();
    }
    u32 index = 0;
    if (!free_slot(index)) {
        storage_prefix(number);
        serial::write("no room for another USB stick\n");
        return 0;
    }
    BlockCache* cache = hot_cache(index, disk, pages);
    if (cache == nullptr) {
        storage_prefix(number);
        serial::write("no memory for the stick's cache\n");
        return 0;
    }
    Stick* stick = take_slot(index, disk.dev.ctx, cache, disk);
    const u32 added = add_volumes(*stick, index, &storage_prefix, number);
    if (added == 0) {
        storage_prefix(number);
        serial::write("no FAT volume\n");
    }
    ++changes;
    return added;
}

void usb_volumes_remove(const void* key) {
    if (key == nullptr) {
        return;
    }
    for (u32 i = 0; i < kMaxUsbSticks; ++i) {
        Stick& stick = sticks[i];
        if (!stick.used || stick.key != key) {
            continue;
        }
        u32 removed[kMaxUsbVolumes] = {};
        const u32 count = table.remove_stick(i, removed);
        for (u32 n = 0; n < count; ++n) {
            serial::write("usb: ");
            serial::write(names[removed[n]]);
            serial::write(": volume removed\n");
        }
        // Every mount of the stick fails from here on.
        stick.state.present = false;
        ++stick.state.generation;
        stick.used = false;
        stick.key = nullptr;
        stick.cache = nullptr;
        stick.window = FatDiskWindow{};
        ++changes;
    }
}

u32 usb_volumes_changes() {
    return changes;
}

u32 usb_volume_count() {
    return table.count();
}

const char* usb_volume_device(u32 i) {
    const UsbVolumeTable::Entry* entry = table.nth(i);
    return entry != nullptr ? names[entry->number] : "";
}

bool usb_volume_exists(const char* name) {
    return find_volume(name) != nullptr;
}

Fat32Error usb_volume_mount(const char* name, Fat32Reader& reader, UsbVolumeMount& mount,
                            bool writable) {
    mount = UsbVolumeMount{};
    const UsbVolumeTable::Entry* volume = find_volume(name);
    if (volume == nullptr) {
        return Fat32Error::NotFound;
    }
    const Stick& stick = sticks[volume->stick];
    FatDiskWindow window = stick.window;
    if (writable && stick.writable) {
        allow_writes(window, volume->volume);
    }
    return usb_volume_mount_on(mount, window, stick.state, volume->volume, reader);
}

BlockCache* usb_volume_cache(const char* name) {
    const UsbVolumeTable::Entry* volume = find_volume(name);
    return volume != nullptr ? sticks[volume->stick].cache : nullptr;
}

u32 usb_volumes_with_serial(u32 serial, BootVolume& out) {
    u32 matches = 0;
    for (u32 i = 0; i < table.count(); ++i) {
        const UsbVolumeTable::Entry* entry = table.nth(i);
        if (entry == nullptr) {
            continue;
        }
        Stick& stick = sticks[entry->stick];
        u32 found = 0;
        if (fat_volume_mount(scan_reader, stick.window, entry->volume) != Fat32Error::Ok ||
            !scan_reader.volume_serial(found) || found != serial) {
            continue;
        }
        if (matches++ == 0) {
            out = BootVolume{stick.cache, stick.window, entry->volume};
            if (stick.writable) {
                allow_writes(out.window, entry->volume);
            }
        }
    }
    return matches;
}

}
