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

#include "../common/fat32_reader.hpp"
#include "../common/types.hpp"
#include "disk.hpp"

namespace hombre {

// The FAT volumes of the USB sticks, which the monitor's browser offers as
// USB0:, USB1: and on beside BOOT: and the hard disk partitions. Every FAT
// partition of a stick that mounts is one volume, numbered in the order of
// the sticks and of the partitions on each: a stick with two FAT partitions
// gives USB0: and USB1:, and the next stick's first is USB2:. A stick with
// no FAT partition gives none.
//
// Only the sticks present at boot are looked at: a stick plugged in later
// is not seen, and one pulled out makes its volume's reads fail, which the
// browser reports as it does any read error.

constexpr u32 kMaxUsbDisks = 4;
constexpr u32 kMaxUsbVolumes = 8;

// Finds the volumes of the disks of kind "usb" among the first `count` of
// `disks`, at most kMaxUsbDisks of them, reading through the caches
// hard_disks_mount put in front of them. Logs "hdN: USBm: FAT volume, S
// sectors" for each volume found. The disks must stay as they are while
// the volumes are used.
void usb_volumes_find(const Disk* disks, u32 count);

u32 usb_volume_count();

// The device name of volume i, "USB0" and on, without its colon.
const char* usb_volume_device(u32 i);

// True when name, without regard to case, is one of the volumes' devices.
bool usb_volume_exists(const char* name);

// Mounts the named volume with reader. Its reads go to the USB stick, so
// this is never called from an interrupt.
Fat32Error usb_volume_mount(const char* name, Fat32Reader& reader);

}
