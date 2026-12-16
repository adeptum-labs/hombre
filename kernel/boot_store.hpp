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
#include "disk.hpp"
#include "../common/kernel_slot_writer.hpp"
#include "../common/settings_store.hpp"
#include "page_alloc.hpp"

// HOMBRE.CFG on the volume the machine booted from: a USB stick's, or the
// FAT partition of a hard disk Hombre was installed on. The volume is the
// one, among the sticks and hard disks found at boot, whose boot sector
// carries the serial the loader read; where no volume or more than one
// carries it, or the one found cannot or may not be written, settings last
// until the machine is switched off. On a hard disk only HOMBRE.CFG,
// HOMBRE.LOG and HOMBRE.KRN are written, with the FAT and directory sectors
// that making them takes, and only inside the volume's partition.

namespace hombre {

enum class BootStoreState : u8 { Memory, Volume };

// The settings text every writer changes before boot_store_save writes it,
// and that boot_store_open fills from HOMBRE.CFG. Wiped by net_quiesce.
settings::Text& boot_store_text();

// Finds the boot volume by info's serial and reads HOMBRE.CFG into
// boot_store_text when it holds a valid slot; the text is left alone
// otherwise. Logs one "settings:" line, or two for a hard disk. Normal
// context, once, after usb_volumes_find.
BootStoreState boot_store_open(const BootInfo& info, PhysAllocator& pages);

// The boot volume for the floppy images in its root: false when the loader
// named none, no disk or two carry its serial, or it may not be written.
// Logs nothing. Normal context, after usb_volumes_find.
bool boot_store_volume(const BootInfo& info, BootVolume& out);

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

// HOMBRE.KRN on the boot volume: the kernel both loaders start in place of
// KERNEL.ELF while its header is valid. kernel_slot::SlotWriter
// (common/kernel_slot_writer.hpp) says how it is written so that a cut
// leaves either a whole kernel or an invalid slot, and KERNEL.ELF is never
// touched. Both check first that the volume still carries the serial the
// loader read.
//
// boot_store_write_slot writes `bytes` of ELF at `elf`, a kernel the caller
// checked, whose CRC-32 is `crc`, 256 KiB a call: call it again while it
// returns More, with the same arguments, until Done or Failed. error says
// why it failed and lives for good. Normal context only, as it waits for
// the disk.
using kernel_slot::SlotWrite;
SlotWrite boot_store_write_slot(const u8* elf, u32 bytes, u32 crc, const char*& error);

// Zeroes HOMBRE.KRN's first sector, so the loaders use KERNEL.ELF, and checks
// the disk holds the zeros. True as well when there is no HOMBRE.KRN.
// Normal context only.
bool boot_store_clear_slot(const char*& error);

// Whether either of the two has changed HOMBRE.KRN since this kernel
// started, so that the kernel in memory is not the one a loader starts.
// May be called from an interrupt.
bool boot_store_slot_changed();

// Both may be called from an interrupt.
BootStoreState boot_store_state();
u32 boot_store_failures();

}
