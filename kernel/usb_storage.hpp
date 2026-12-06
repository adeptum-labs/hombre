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

}
