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

#include "../common/block_cache.hpp"
#include "../common/fat32_reader.hpp"
#include "../common/fat_volumes.hpp"
#include "../common/types.hpp"
#include "../common/usb_volume_table.hpp"
#include "disk.hpp"
#include "page_alloc.hpp"

namespace hombre {

// The FAT volumes of the USB sticks, which the monitor's browser offers as
// USB0:, USB1: and on beside BOOT: and the hard disk partitions. Every FAT
// partition of a stick that mounts is one volume. A stick with no FAT
// partition gives none.
//
// Numbering: a volume takes the lowest USB<n>: number no other volume
// holds. The volumes of the sticks found at boot are therefore numbered in
// the order of the sticks and of the partitions on each: a stick with two
// FAT partitions gives USB0: and USB1:, and the next stick's first is
// USB2:. A stick plugged in later gets the lowest numbers free then, which
// may be ones a stick pulled out before gave up; the other volumes keep
// theirs. At most kMaxUsbSticks sticks and kMaxUsbVolumes volumes are
// offered at a time.
//
// A stick plugged in after boot is only offered here, to the browser: its
// Amiga partitions are not mounted for dos, and it gets no scsi.device
// unit. A stick present at boot keeps the hard disk volumes and units it
// got then; once it is pulled out their reads fail, and when it comes back
// it is a new stick for the browser only.
//
// Everything here runs in the main loop's disk poll, as the browser and the
// inserts that read the volumes do, never in an interrupt. A stick that is
// pulled out makes the reads of a volume mounted from it fail from then on,
// even once its slot holds another stick: see UsbVolumeMount.

// Finds the volumes of the disks of kind "usb" among the first `count` of
// `disks`, at most kMaxUsbSticks of them, reading through the caches
// hard_disks_mount put in front of them. Logs "hdN: USBm: FAT volume, S
// sectors" for each volume found. The disks must stay as they are while
// the volumes are used.
void usb_volumes_find(const Disk* disks, u32 count);

// Adds the volumes of a stick opened after boot as storage disk `number`,
// read through a cache of the stick slot's own, whose pages come from
// `pages` the first time the slot is used and stay with it. Logs
// "usb: storage N: USBm: FAT volume, S sectors" for each, or why there is
// none. Returns how many were added.
u32 usb_volumes_add(const Disk& disk, u32 number, PhysAllocator& pages);

// Drops the volumes of the stick whose disk has `key` as its dev.ctx, and
// logs "usb: USBm: volume removed" for each. Mounts of them fail from now.
void usb_volumes_remove(const void* key);

// Counts the changes since boot, so a listing of the volumes can tell it
// is out of date.
u32 usb_volumes_changes();

u32 usb_volume_count();

// The device name of volume i, in the order of their numbers: "USB0" and
// on, without its colon.
const char* usb_volume_device(u32 i);

// True when name, without regard to case, is one of the volumes' devices.
bool usb_volume_exists(const char* name);

// Mounts the named volume with reader, through `mount`, which must outlive
// the reader's use of it. Its reads go to the USB stick, so this is never
// called from an interrupt. With writable, the mount also writes when the
// stick may be written, and ends with the volume's partition.
Fat32Error usb_volume_mount(const char* name, Fat32Reader& reader, UsbVolumeMount& mount,
                            bool writable = false);

// The cache of the named volume's stick, to flush after writes; nullptr
// without the volume.
BlockCache* usb_volume_cache(const char* name);

// Counts the volumes whose boot sector carries `serial`, among those of the
// sticks that usb_volumes_find saw, and fills out with the first. Its window
// writes through the stick's cache, and has no write function when the stick
// cannot be written. Reads the sticks.
u32 usb_volumes_with_serial(u32 serial, BootVolume& out);

}
