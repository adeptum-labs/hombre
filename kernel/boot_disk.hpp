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
#include "../common/boot_info.hpp"
#include "../common/warm_boot.hpp"
#include "disk.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"

namespace hombre {

class Dos;
class Exec;
struct MonitorRequest;
struct MonitorSnapshot;

// Finds the boot drive on the PCI bus (the allocator and the MMIO mapper are
// already running, see mem_init), reads the drive, unpacks it when it is a
// DMS archive, mounts the Amiga volume, prints the root directory and
// S/Startup-Sequence on the serial console and runs C:Version from it as
// translated 68000 code (see m68k_run_command). When nothing can boot, it
// waits at the sad disk for a disk in DF0:, from the monitor, the dev link's
// insert or a new medium, and boots that as if it had been there at
// power-on. A paired PC
// that asks the dev link for dos work there starts the system without a
// disk instead: RAM: and the drives, no Startup-Sequence, no C:Version.
// Call it after the loader's lower-half mapping is gone: it uses the direct
// map only.
void boot_disk_run(const BootInfo& info, PhysAllocator& pages, MmioMapper& mmio);

// Shows the sad disk for good, for a boot block whose program has ended.
[[noreturn]] void boot_disk_halt(const BootInfo& info);

// Looks at the floppy drives, at most once a second, and gives dos the disk
// of a drive whose medium has changed since it was last read: a different
// disk, none, or one that does not mount. Call it from the kernel's polling;
// it does nothing before boot_disk_run has set the drives up.
void boot_disk_poll_media(Dos* dos);

// Remembers a disk request of the monitor. The timer interrupt may call it;
// boot_disk_poll carries the request out.
void boot_disk_request(const MonitorRequest& request);

// Carries out the dev link's floppy change or the pending disk request, or
// one chunk of an insert under way, and publishes the result for the
// monitor. It does nothing but say that a request waits while
// exec.forbidden(), so no task is inside a file system operation. Call it
// from normal context.
void boot_disk_poll(Dos* dos, Exec& exec);

// The same for a boot that has no exec to ask, as the sad disk's loop has
// none.
void boot_disk_poll(Dos* dos);

// Whether a floppy drive holds a disk.
bool boot_disk_has_image(u32 drive);

// A copy of the volume the system booted from; false while none was found.
bool boot_disk_boot_volume(BootVolume& out);

// The hard disk partition of that device name, and with index its number
// among the partitions; nullptr when there is none.
const AdfVolume* boot_disk_partition(const char* device, u32* index);

// The DOS volume id of the partition with that number.
u32 boot_disk_partition_volume_id(u32 index);

// Puts a line in the monitor's status text; loading says the listing is
// still being made.
void boot_disk_publish_status(const char* text, bool loading);

// For a warm restart, which may run in interrupt context with every other
// CPU stopped: what each floppy drive holds and where it came from, the
// boot file list the browser shows (nullptr with count 0 for none), and
// the reset of every virtio-blk device, floppy and hard disk, so none
// writes to memory once the next kernel reuses it, false when a reset did
// not complete. None of them allocates.
void boot_disk_warm_drives(warm_boot::DriveState (&out)[kBootInfoDrives]);
const BootFile* boot_disk_files(u32& count);
bool boot_disk_quiesce();

// Copies the published listing and status into the monitor's snapshot. The
// timer interrupt calls it; it only copies what boot_disk_poll wrote.
void boot_disk_snapshot(MonitorSnapshot& out);

// Disk DMA changed the sectors of mask on a track of the drive's image; they
// are saved by the next poll. From any processor.
void boot_disk_dma_written(u32 drive, u32 track, u32 mask);

}
