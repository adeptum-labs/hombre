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

#include "../chipset_stats.hpp"
#include "../devlink/link_status.hpp"
#include "../format.hpp"
#include "../net/net_types.hpp"
#include "../net/wifi_types.hpp"
#include "../per_core.hpp"
#include "../sched.hpp"
#include "../types.hpp"

#include <new>
#include <utility>

namespace hombre {

struct MonitorCpu {
    // The processor's number, as the task list names it, for one that runs
    // tasks; the others are numbered after those.
    u32 number = 0;
    bool started = false;
    u32 busy_permille = 0;
    // Tenths of a MHz the processor's 68k code ran at over the last seconds;
    // 0 for none.
    u32 speed_tenths = 0;
};

struct MonitorTask {
    u32 slot = 0;
    u32 task_addr = 0;
    char name[32]{};
    TaskState state = TaskState::Free;
    bool suspended = false;
    i8 priority = 0;
    u32 cpu_permille = 0;
    bool forbid = false;
    bool disable = false;
    // The processor that runs it and the one it last ran on, -1 for none.
    i32 core = -1;
    i32 last_core = -1;
    // A program that took the machine over: its own interrupts and display.
    // It holds Forbid as such programs do, and is not a task to warn of.
    bool owns_machine = false;
};

constexpr u32 kMonitorCoreText = 8;

// The core column of the task list: the processor that runs the task, in
// brackets the one it last ran on, a dash for a task that never ran.
inline void monitor_core_text(const MonitorTask& task, char (&out)[kMonitorCoreText]) {
    const i32 core = task.core >= 0 ? task.core : task.last_core;
    u32 length = 0;
    if (core < 0) {
        out[length++] = '-';
    } else {
        const bool last = task.core < 0;
        if (last) {
            out[length++] = '(';
        }
        length += static_cast<u32>(
            format_u64(out + length, kMonitorCoreText - length, static_cast<u64>(core), 10));
        if (last) {
            out[length++] = ')';
        }
    }
    out[length] = '\0';
}

struct MonitorInspect {
    bool valid = false;
    u32 slot = 0;
    u32 task_addr = 0;
    char name[32]{};
    bool pc_exact = false;
    u32 d[8]{};
    u32 a[8]{};
    u32 pc = 0;
    u16 sr = 0;
    char native[32]{};
    bool has_x86 = false;
    u64 rip = 0;
    u64 rsp = 0;
    u64 rflags = 0;
};

struct MonitorDrive {
    bool inserted = false;
    char volume[32]{};
};

enum class MonitorArchiveState : u8 {
    Ok,
    SourceGone,  // the file the archive lies in has gone away
    Waiting,     // an unmount waits for open files and locks
    Damaged,     // headers ended early
};

// One mounted archive, as the Disks tab lists it.
struct MonitorArchive {
    char device[8]{};   // "LH0", no colon
    char volume[32]{};
    char source[64]{};  // where the archive file lies
    u32 files = 0;
    MonitorArchiveState state = MonitorArchiveState::Ok;
};

struct MonitorEntry {
    char name[32]{};
    bool is_dir = false;
};

struct MonitorListing {
    char path[256]{};
    MonitorEntry entries[256]{};
    u32 count = 0;
    bool truncated = false;
    bool loading = false;
    char error[64]{};
};

struct MonitorNetwork {
    net::IfaceStatus wired{};
    net::IfaceSettings wired_settings{};  // in force; what the Network tab edits
    bool saved_on_boot_volume = false;  // false: they last until power off
    u32 save_failures = 0;

    // The wireless side: what the card reports, what the Network tab edits,
    // and the networks the last scan found.
    net::IfaceStatus wifi{};
    net::IfaceSettings wifi_settings{};
    net::wifi::WifiStatus wifi_radio{};
    net::wifi::ScanEntry networks[net::wifi::kMaxScanEntries]{};
    u32 network_count = 0;
    char wifi_lines[3][80]{};  // the last WiFi log lines, oldest first

    devlink::DevLinkStatus devlink{};
};

struct MonitorSnapshot {
    // The tasks the view can list; tasks_total counts them all.
    static constexpr u32 kMaxRows = 512;
    static constexpr u32 kDriveCount = 4;
    static constexpr u32 kMaxEntries = 256;

    // The machine's processors, cpu_count of them. Whoever fills it in makes
    // room for them first; clear_snapshot keeps it.
    PerCore<MonitorCpu> cpus;
    u32 cpu_count = 0;
    // How many processors may run tasks, and whether only the first one does.
    u32 task_cores = 1;
    bool one_core = false;

    u32 chip_free = 0;
    u32 chip_total = 0;
    u32 fast_free = 0;
    u32 fast_total = 0;
    u32 heap_used = 0;
    u32 heap_size = 0;
    u64 physical_free = 0;
    u64 physical_total = 0;
    u32 code_used = 0;
    u32 code_total = 0;

    MonitorTask tasks[kMaxRows]{};
    u32 task_count = 0;
    u32 tasks_total = 0;

    MonitorInspect inspect{};

    MonitorDrive drives[kDriveCount]{};

    MonitorListing listing{};

    // The Disks tab's archives: the most rows its layout shows. The window
    // starts at archive_first, which the monitor asks for before it takes the
    // snapshot, and holds archive_count rows of the archive_total mounted.
    static constexpr u32 kArchiveRows = 22;
    MonitorArchive archives[kArchiveRows]{};
    u32 archive_first = 0;
    u32 archive_count = 0;
    u32 archive_total = 0;

    MonitorNetwork network{};

    // The master volume, 0 to 100, and whether it is muted; without a sound
    // card there is nothing to turn.
    bool sound_present = false;
    u32 volume = 100;
    bool muted = false;

    char status[80]{};
    // The machine stopped after a failure: a line each of what failed, where
    // and what can still be done, shown in place of the tasks, none of which
    // runs any more.
    static constexpr u32 kFailureLines = 6;
    static constexpr u32 kFailureColumns = 72;
    u32 failure_lines = 0;
    char failure[kFailureLines][kFailureColumns]{};
    u64 uptime_us = 0;
    // A program has the chip set's display: the figures of its last whole
    // second there.
    bool chipset_shown = false;
    ChipsetFigures chipset{};
    // The Hardware tab: the processor, chip set, floppy speed, keyboard
    // joystick and maximum speed tick chosen for the next start, as
    // monitor_prefs codes; and what the session that started has, if one has.
    u8 cpu_choice = 0;
    u8 chipset_choice = 1;
    u8 floppy_choice = 1;
    u8 joystick_choice = 1;
    u8 max_speed_choice = 0;
    bool hardware_started = false;
    u8 running_cpu = 2;
    bool running_auto = false;
    u8 running_chipset = 1;
    u8 running_floppy = 1;
    bool running_max_speed = false;
    // The maximum speed tick applies to the running session at once.
    bool max_speed_live = false;
    // The largest of the processors' speeds, 0 when none is busy.
    u32 running_speed_tenths = 0;
};

// Makes the snapshot as new, but keeps the room its processors have: it is
// made once, as they start, and a stopped machine can make none. In place, as
// a snapshot of this size does not fit an interrupt's stack.
inline void clear_snapshot(MonitorSnapshot& out) {
    PerCore<MonitorCpu> cpus = std::move(out.cpus);
    cpus.clear();
    out.~MonitorSnapshot();
    new (&out) MonitorSnapshot{};
    out.cpus = std::move(cpus);
}

}
