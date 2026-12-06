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

#include "../common/types.hpp"

namespace hombre {

// The boot disk and the other hard disks, through INT 13h extended reads
// and writes. Every transfer goes through the bounce buffer below 1 MiB, at
// most 64 sectors at a time, and is tried three times with a disk reset
// between the tries.

// Another hard disk the BIOS reports with 512 byte sectors.
struct DiskDrive {
    u8 number;
    u64 sectors;
    bool removable;
};

// Checks that the BIOS has the extended reads for the drive and that its
// sectors are 512 bytes; stops the boot otherwise.
void disk_init(u8 drive);

// Reads count sectors from lba into dest, anywhere in the first 4 GiB.
// With progress set, prints a dot for every MiB. The signature is the one
// Fat32Device takes.
bool disk_read(void* ctx, u64 lba, u32 count, void* dest);

void disk_show_progress(bool on);

// The boot medium's parameters came from the BIOS. An install is offered
// only when they did.
bool disk_boot_parameters_known();

// The boot medium's sector count; 0 when unknown, which includes a boot
// medium read by cylinder, head and sector.
u64 disk_boot_sectors();

// The disks 0x80 to 0x87 besides the boot disk that support extended access
// and report 512 byte sectors. Returns how many were put in drives.
u32 disk_other_drives(DiskDrive* drives, u32 max);

// Reads or writes count sectors of any drive through the bounce buffer.
bool disk_drive_read(u8 drive, u64 lba, u32 count, void* dest);
bool disk_drive_write(u8 drive, u64 lba, u32 count, const void* src);

}
