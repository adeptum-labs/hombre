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

#include "../common/amiga_fs.hpp"
#include "../common/amiga_room.hpp"
#include "../common/disk_unit.hpp"
#include "../common/rdb.hpp"
#include "disk.hpp"
#include "page_alloc.hpp"

namespace hombre {

// A hard disk partition: its volume, the dos device name it is given, and the
// partition data dos needs to make a device node of it later. One that holds
// no volume yet, as a new one before Format, has only its place in volume.
struct HardVolume {
    AdfVolume volume;
    bool mounted;
    char device[32];
    i32 boot_pri;
    bool bootable;
    bool writable;
    u32 env[envec::longs];
    // The scsi.device unit that holds the partition, ~0u for none.
    u32 unit;
};

constexpr u32 kMaxHardDisks = 8;
constexpr u32 kMaxHardVolumes = 8;

// Scans each disk for Amiga partitions, reads them through a sector cache
// and mounts their volumes, logging what it finds. At most `max` volumes, and
// never more than kMaxHardVolumes, are stored in `out`; the disk's caches
// stay allocated for as long as the volumes are used. Each stretch of a disk
// that belongs to the Amiga becomes a scsi.device unit in `units`, read and
// written through the same cache. Disk entries without a read device, such
// as slots that hold no disk, are skipped. Returns the number of volumes
// mounted.
u32 hard_disks_mount(const Disk* disks, u32 disk_count, PhysAllocator& pages, HardVolume* out,
                     u32 max, DiskUnits& units);

// The sector cache hard_disks_mount put in front of disk n, which every
// reader of the disk goes through, or null when it has none.
BlockCache* hard_disk_cache(u32 n);

// What disk n is and how many sectors it has, null for no such disk; the room
// it has for an Amiga partition, and the making of one, which the next boot
// finds.
const char* hard_disk_kind(u32 n, u64& sectors);
AmigaRoom hard_disk_room(u32 n);
AmigaRoom hard_disk_make_room(u32 n, u64 sectors);

class HighPool;

// Rebuilds each mounted hard disk's cache in memory of the pool, mapped at
// a window of the kernel's own, and gives back the kernel pages it had.
// The caches start empty: they only ever held what the disks hold. Runs
// before tasks start.
void hard_disks_use_high_memory(PhysAllocator& pages, HighPool& pool);

// The bytes of the pool the hard disks' caches hold.
u64 hard_disks_high_cache_bytes();

// The first FAT volume hard_disks_with_serial found, and whether it may be
// written.
struct HardBootVolume {
    BootVolume boot{};
    // Its disk's number, as in the "hdN:" lines.
    u32 disk = 0;
    // Why the volume may not be written, Ok when it may.
    FatVolumeFit fit = FatVolumeFit::NotMounted;
    bool read_only = false;
};

// Counts the FAT volumes whose boot sector carries `serial` on the disks
// hard_disks_mount mounted, USB sticks left out, and fills out with the
// first. Its window reaches only the volume's partition, through the disk's
// cache, and has a write only when the disk can be written and the volume
// fits its partition without touching an Amiga partition or scsi.device
// unit of the disk. Reads the disks.
u32 hard_disks_with_serial(u32 serial, HardBootVolume& out);

}
