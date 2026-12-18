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

#include "page_alloc.hpp"

namespace hombre {

class Dos;
class HighPool;
struct DevLinkDiskJob;
struct MonitorRequest;
struct MonitorSnapshot;

// Where the archive cache and the sources of archives in memory take their
// blocks: the high pool, or without one pages of the kernel's own, kept
// above the floor the kernel needs. Call it before dos.init.
void archive_mounts_init(Dos& dos, HighPool* pool, PhysAllocator& pages);

// Mounts what lies in ARCHIVES/ on the boot volume: each directory LH<n> or
// LZ<n> holds one archive file, which becomes the device of that name. Call
// it after dos.init, so the volumes exist before the startup sequence.
void archive_mounts_boot(Dos& dos);

// Looks at the sources of the mounted archives and says once when one has
// gone. Mounts and unmounts only when changes_ok. Call it from the polling
// that carries out the disk requests; dos may be null.
void archive_mounts_poll(Dos* dos, bool changes_ok);

// Carries out a monitor request of the Disks tab: MountArchive, and the
// unmounts. Publishes the outcome as the monitor's status line. Call it from
// the polling that carries out the disk requests.
void archive_mounts_request(Dos& dos, const MonitorRequest& request);

// Carries out the dev link's archive jobs: reserving the blocks a transfer
// fills, mounting what it brought, and unmounting. Each ends with one of
// devlink_disk_job_done and devlink_disk_mounted, an unmount that waits
// when its volume is free. Call it from the polling that carries out the
// link's disk jobs.
void archive_mounts_link_job(Dos& dos, const DevLinkDiskJob& job);

// Copies the window of the monitor's archive rows that starts at first_row
// into the snapshot, with the total. The monitor's timer interrupt calls it;
// it only copies what archive_mounts_poll published.
void archive_mounts_snapshot(MonitorSnapshot& out, u32 first_row);

}
