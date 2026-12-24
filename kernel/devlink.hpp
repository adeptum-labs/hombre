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
#include "../common/devlink/link_settings.hpp"
#include "../common/devlink/link_status.hpp"
#include "../common/monitor/monitor_request.hpp"
#include "../common/settings_store.hpp"
#include "page_alloc.hpp"

// The dev link: a PC that was paired once sends programs and kernels to this
// machine over TCP port 6510, encrypted and authenticated with Noise XX. It
// runs on lwIP's raw API inside the network tick, under the stack's lock;
// its slow work (keys, the boot volume) runs where net_poll_save runs.

namespace hombre {

// From net_start, after the settings were read and before the stack runs.
// Keeps the settings and, when the link is on and a key exists, listens
// from the next tick on.
void devlink_start(const BootInfo& info, PhysAllocator& pages, const devlink::LinkSettings& s);

// From net_tick, under the network lock, after the stack's poll.
void devlink_tick(u64 now_us);

// From the boot CPU's timer interrupt, right after net_tick, with the
// network lock free: carries out a restart the link answered for, once the
// answer has left. A single load when there is none.
void devlink_restart_tick();

// From the boot CPU's timer interrupt, right after net_tick, with the
// network lock free: reads the display for a SHOT a tick posted, a slice at
// a time. A single load when none is posted.
void devlink_shot_tick();

// From net_poll_save, in normal context: makes the key, saves changed
// settings to the boot volume through stored_text, and works out the running
// kernel's CRC a slice at a time.
void devlink_poll_normal(settings::Text& stored_text);

// From the failsafe, once the machine stopped after a failure: the link
// goes on with PING, LOG, SHOT, REBOOT and a kernel sent for BOOT, and refuses
// whatever needs a task or writes a disk, a save under way included.
void devlink_failsafe_start();

// From the failsafe's rounds, outside the network lock, in place of
// devlink_poll_normal: the checks of a received kernel and of a restart
// into it, nothing that writes the boot volume.
void devlink_failsafe_poll();

// From net_request, in the boot CPU's interrupt: only records the request,
// which the next tick applies.
void devlink_request(const MonitorRequest& request);

// From net_snapshot, in the boot CPU's interrupt: what the tick last
// published.
void devlink_snapshot(devlink::DevLinkStatus& out);

// From net_quiesce, with the stack stopped: drops the connection without a
// word on the wire and wipes the keys.
void devlink_quiesce();

// The dos work the link hands the DevLink task, one job at a time: the tick
// posts it, the task takes it, does it and gives the result back, and the
// tick sends the answer.
struct DevLinkJob {
    enum Kind : u8 { PutFile, Run };
    Kind kind;
    char path[256];
    char args[512];
    // PutFile: the bytes to write, which stay put until the job is done.
    const u8* data;
    u32 bytes;
};

// How a Run went.
struct DevLinkRunResult {
    bool loaded;    // false: the program could not be loaded
    bool stopped;   // it did not return: a budget, a fault or an End
    u32 rc;
    char text[96];  // why it stopped, as the serial log says it
};

// From amiga/consoles.cpp once the DevLink task is started: jobs are taken
// from then on. Until then the link answers them with "not ready".
void devlink_task_started();

// Whether a paired PC asks, right now, for a job that needs dos before the
// DevLink task ran. The sad disk then starts the system without a disk, so
// that the task runs. The ask belongs to the connection that made it: it
// lapses after a few seconds without being repeated and when the
// connection ends, and none is kept while the System screen is open.
bool devlink_system_wanted();

// For the DevLink task in amiga/consoles.cpp. It takes the posted job, if
// any, and then gives its result with devlink_job_done (PutFile) or
// devlink_job_done_run (Run).
bool devlink_take_job(DevLinkJob& out);
void devlink_job_done(bool ok, const char* error_text);
void devlink_job_done_run(const DevLinkRunResult& result);

// What a program the link runs writes to its console. Never waits for
// long: what does not fit the output ring is counted and reported as lost.
void devlink_output(const u8* data, u32 bytes);

// A floppy change the link asks for: an image to put in a drive, or an
// eject. boot_disk_poll carries it out where it carries out the monitor's,
// with the same checks, at the sad disk too, where no DevLink task runs.
struct DevLinkDiskJob {
    // ReserveArchive finds room for an archive's bytes and answers the PC's
    // MOUNT_ARCHIVE; MountArchive mounts what the data frames brought;
    // UnmountArchive takes an archive volume away.
    enum Kind : u8 { Insert, Eject, ReserveArchive, MountArchive, UnmountArchive };
    Kind kind;
    u32 drive;
    // Insert: the image, which stays put until the job is done.
    const u8* data;
    u32 bytes;
    // The archives: the file's name as sent, or the device to unmount.
    char name[256];
};

// For boot_disk_poll. It takes the posted disk job, if any, and gives its
// result straight away: ok, or the reason the PC is told. A job not taken
// within a few seconds is withdrawn and answered "drive busy", with the
// reason boot_disk_poll last gave devlink_disk_waits (nullptr: none).
bool devlink_take_disk_job(DevLinkDiskJob& out);
void devlink_disk_job_done(bool ok, const char* text);
void devlink_disk_waits(const char* why);

// For the ReserveArchive job: the blocks, count of them each block_bytes
// long, the tick copies an archive's data frames into. Giving them is the
// go-ahead the PC waits for: call it before devlink_disk_job_done(true).
// The blocks stay put until the MountArchive job is done.
void devlink_archive_blocks(u8* const* blocks, u32 count, u32 block_bytes);

// The result of a MountArchive job that went well: what the PC is told.
// Instead of devlink_disk_job_done.
void devlink_disk_mounted(const char* device, const char* volume, u32 files,
                          u32 damaged_after);

// While an UnmountArchive job waits for its volume, the text a request that
// wants the disk mailbox is refused with; nullptr when the wait is over.
void devlink_disk_holds(const char* text);

// From the boot CPU's task poll: true once for each posted job, when the
// DevLink task is to be woken, and once for each BREAK of a run, when its
// process gets Ctrl+C.
bool devlink_job_posted();
bool devlink_break_wanted();

}
