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
#include "disk.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"
#include "usb_pipe.hpp"

namespace hombre {

// Opens the first logical unit of each USB mass storage device that the
// host controller drivers configured (usb_keyboard_start brings them up) as
// a Disk of kind "usb": INQUIRY, TEST UNIT READY until the medium is ready,
// READ CAPACITY, then 512-byte sectors over Bulk-Only Transport SCSI
// commands. Stores at most `max` in `out` and returns how many were stored.
// Each device logs "usb: storage N ready S sectors <vendor> <product>" or
// "usb: storage N: <reason>". The DMA pages come from `pages` and stay
// allocated for as long as the disks are used.
u32 usb_storage_open_disks(MmioMapper& mmio, PhysAllocator& pages, Disk* out, u32 max);

// The same over pipes given by the caller, whatever controller they are on.
// The numbers in the log go on from the devices of earlier calls.
u32 usb_storage_open_pipes(const UsbPipe* pipes, u32 count, PhysAllocator& pages, Disk* out,
                           u32 max);

// A device plugged in after boot is opened in steps, each bounded, from the
// main loop's disk poll. usb_storage_begin takes a disk number for the
// pipe, logged as N in "usb: storage N ...", and asks the device what it
// is; false, with the reason logged, when that fails. While it is opened a
// bulk transfer is waited for a second, and the first that times out gives
// the device up, as the main loop waits for each step; once open, reads and
// writes wait as long as on a device from boot. usb_storage_ready
// then sends one TEST UNIT READY per call: Again while the medium becomes
// ready, to be asked again about 100 ms later, at most 50 times; Done once
// it is, with the capacity read and `out` filled, logged as at boot; Failed
// with the reason logged. A failed device's number may be taken again.
enum class UsbOpen : u8 { Done, Again, Failed };

bool usb_storage_begin(const UsbPipe& pipe, PhysAllocator& pages, u32& number);
UsbOpen usb_storage_ready(u32 number, Disk& out);

// The device behind the pipe whose ctx is `pipe_ctx` was pulled out: its
// disk fails every read and write from now on, and "usb: storage N
// removed" is logged. A transfer running on another processor is waited
// for at most 100 ms; past that the disk is marked gone all the same and
// its slot is not given out again before the transfer ended. A disk
// opened at boot keeps its number, as the hard disks keep its Disk; any
// other's number may be taken by the next device. Returns the disk's
// dev.ctx, which names it to usb_volumes_remove, or null when the pipe had
// no open disk. Call it before the controller frees the device.
const void* usb_storage_detach(const void* pipe_ctx);

}
