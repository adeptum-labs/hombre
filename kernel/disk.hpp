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
#include "../common/fat_volumes.hpp"

namespace hombre {

// A hard disk as the kernel sees it, whatever the driver behind it: 512 byte
// sectors through one device, read-only when the medium or the device says
// so. `lba_bytes` is the disk's own logical sector size, which its MBR or
// GPT counts in. `kind` names the driver in the log.
struct Disk {
    SectorDevice dev;
    u64 sectors;
    u32 lba_bytes;
    bool read_only;
    const char* kind;
};

// A FAT volume of a disk found at boot, with what it takes to write to it:
// the disk's cache, which every reader and writer of the disk goes through,
// and a window that has no write function when the volume may not be
// written.
struct BootVolume {
    BlockCache* cache = nullptr;
    FatDiskWindow window{};
    FatVolume volume{};
};

}
