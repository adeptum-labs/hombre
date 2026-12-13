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

#include "../common/boot_info.hpp"
#include "../common/settings_store.hpp"
#include "page_alloc.hpp"

// HOMBRE.CFG on the volume the machine booted from: a USB stick's, or the
// FAT partition of a hard disk Hombre was installed on. The volume is the
// one, among the sticks and hard disks found at boot, whose boot sector
// carries the serial the loader read; where no volume or more than one
// carries it, or the one found cannot or may not be written, settings last
// until the machine is switched off. On a hard disk only HOMBRE.CFG and
// HOMBRE.LOG are written, with the FAT and directory sectors that making
// them takes, and only inside the volume's partition.

namespace hombre {

enum class BootStoreState : u8 { Memory, Volume };

// Finds the boot volume by info's serial and reads HOMBRE.CFG into text when
// it holds a valid slot; text is left alone otherwise. Logs one "settings:"
// line, or two for a hard disk. Normal context, once, after usb_volumes_find.
BootStoreState boot_store_open(const BootInfo& info, PhysAllocator& pages, settings::Text& text);

// Writes text as the file's next slot, making HOMBRE.CFG first when it is
// missing, and flushes. Normal context only, as it waits for the disk.
// False, logged and counted, when it fails.
bool boot_store_save(const settings::Text& text);

// Reads the file at path, '/'-separated from the root of the boot volume,
// into pages of its own below 4 GiB and gives their address and the file's
// size. False, with nothing allocated, when the boot volume was not found,
// the file is missing, empty or cannot be read, or it holds more than
// max_bytes.
// The caller frees (bytes + 4095) / 4096 pages at phys. Normal context
// only, after boot_store_open, as it waits for the disk.
bool boot_store_read_file(const char* path, PhysAllocator& pages, u64 max_bytes, u64& phys,
                          u32& bytes);

// Writes the newest serial log, oldest line first, to HOMBRE.LOG on the boot
// volume: 65536 bytes, made at that size when missing and rewritten in place,
// the text padded with spaces and ended by a line "-- end --". Logs whether
// it worked. Normal context only, as it waits for the disk.
bool boot_store_save_log();

// Both may be called from an interrupt.
BootStoreState boot_store_state();
u32 boot_store_failures();

}
