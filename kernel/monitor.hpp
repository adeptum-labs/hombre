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

#include "../common/cpu_meter.hpp"
#include "../common/library_lock.hpp"
#include "../common/libs/chrome_palette.hpp"
#include "../common/libs/chrome_theme.hpp"
#include "../common/monitor/machine_choice.hpp"
#include "../common/monitor/monitor_request.hpp"
#include "../common/monitor/monitor_snapshot.hpp"
#include "../common/pointer_image.hpp"
#include "../common/types.hpp"
#include "../common/volume.hpp"
#include "framebuffer.hpp"
#include "trap_frame.hpp"

// The system monitor's side of the timer interrupt. All that is called from
// there only reads what the interrupted code keeps.

namespace hombre {

// How often the processors took the system's lock, and what the waits for it
// came to.
struct MonitorLockStats {
    u64 takes = 0;
    u64 waits = 0;
    u64 waited_us = 0;
    u64 longest_us = 0;
    u64 irqs_off_waits = 0;
};

// A task that a processor should be running and does not.
struct MonitorStranded {
    char name[32]{};
    u32 core = 0;
    u64 waited_us = 0;
};

struct MonitorHost {
    // The scheduler slot that the numbered processor runs and its task. False
    // while it only waits: for the lock, or while another processor keeps it
    // out, as under Forbid. Asked without the lock, by each processor of
    // itself.
    bool (*current_task)(u32 core, i32& slot, u32& task_addr) = nullptr;
    // Lets snapshot, inspect and refresh_screen read what the tasks keep: it
    // takes the system's lock if no processor holds it, which leave then
    // drops, or finds the calling processor holding it, and what they read may
    // then be half changed. stranded is asked only with the lock taken. With
    // one processor, which has no lock, enter always answers Taken.
    LockEntry (*enter)() = nullptr;
    void (*leave)() = nullptr;
    // False with one processor, which takes no lock.
    bool (*lock_stats)(MonitorLockStats& out) = nullptr;
    // True once for each task found stranded; asked now and then.
    bool (*stranded)(u64 now_us, MonitorStranded& out) = nullptr;
    // Covers the Amiga display and gives the framebuffer to draw on; false
    // when it cannot be had now.
    bool (*take_screen)(Framebuffer& out) = nullptr;
    // Uncovers the display, for the tasks to draw again.
    void (*give_screen)() = nullptr;
    // Draws the front screen from the interrupt, unless a draw is under way.
    void (*refresh_screen)() = nullptr;
    // Counts the polls of the tasks, which show that they run.
    u32 (*polls)() = nullptr;
    // The Amiga pointer: its shape, its place on the pointer grid and the
    // buttons held.
    void (*pointer)(PointerShape& shape, i32& x, i32& y, u8& buttons) = nullptr;
    // Fills in what the host knows of the machine.
    void (*snapshot)(MonitorSnapshot& out) = nullptr;
    // Fills in only what snapshot says of the tasks and the processors that
    // run them. Needs no lock, for while another processor keeps it: what that
    // one changes meanwhile may be half seen.
    void (*tasks)(MonitorSnapshot& out) = nullptr;
    // The registers of the task in the scheduler slot, if that is still
    // task_addr; frame is what the tick interrupted.
    void (*inspect)(u32 slot, u32 task_addr, const TrapFrame& frame,
                    MonitorInspect& out) = nullptr;
    // Posts a request to suspend, resume or end a task, or to have one
    // processor or all of them run tasks, carried out in normal context. Needs
    // no lock. False when there is no room for it, and it is dropped.
    bool (*rescue)(const MonitorRequest& request) = nullptr;
    // Posts a request to list a directory or put a disk in a drive or take
    // it out, carried out in normal context.
    void (*disk)(const MonitorRequest& request) = nullptr;
    // Sets the master volume, 0 to 100, and whether it is muted. Needs no
    // lock.
    void (*volume)(u32 level, bool muted) = nullptr;
    // The theme the monitor picked: the host saves it and has Intuition
    // repaint the system. Called from the interrupt.
    void (*theme)(chrome::Theme theme) = nullptr;
    // New network settings, to be put in force. Called from the interrupt.
    void (*network)(const MonitorRequest& request) = nullptr;
    // The processor, chip set, floppy speed, keyboard joystick and maximum
    // speed tick the Hardware tab picked, as monitor_prefs codes: the host
    // keeps and saves them, and applies the joystick at once. Called from the
    // interrupt.
    void (*hardware)(u8 cpu, u8 chipset, u8 floppy, u8 joystick, u8 max_speed) = nullptr;
    // The cycles of translated code the numbered processor ran so far, and
    // those of them run while paced; read without a lock, for the speed shown.
    void (*cycles)(u32 core, u64& run, u64& paced) = nullptr;
    // Half a line of the picture a program has on the screen, in microseconds,
    // 0 while none has it. Called from the interrupt.
    u32 (*half_line_us)() = nullptr;
    // Shows a panel over the picture, width by height pens in rows of stride,
    // each pen's 0xRRGGBB in colours; false when it cannot now. hide_panel
    // takes it away; false while it cannot.
    bool (*show_panel)(const u8* pens, u32 width, u32 height, u32 stride,
                       const u32* colours) = nullptr;
    bool (*hide_panel)() = nullptr;
};

void monitor_set_host(const MonitorHost& host);

// Called on every tick of every processor's timer: counts what the processor
// was doing.
void monitor_core_tick();

// Called by a processor as it slows its timer's ticks, and as it has them at
// their normal rate again.
void monitor_core_slowed(bool slow);

// Makes room for the figures of the processors below count, before
// monitor_reserve_task and before any but the first runs. False when there is
// no memory.
bool monitor_reserve_cpus(u32 count);

// Makes room for the CPU counts of the task in the scheduler slot, before the
// task is made: no interrupt allocates. False when there is no memory.
bool monitor_reserve_task(u32 slot);

// Called on every tick of the boot processor's timer.
void monitor_timer_tick(const TrapFrame& frame);

// For the processor that runs a machine stopped by a failure, in place of the
// timer tick: start hands the window to the host that shows the failure, key
// and mouse carry out a report the keyboards brought (key: true when it is
// not the window's, and goes on to the boot log), and tick draws the window
// and writes its log lines. The pumps only record the reports, so that a
// fault in the window leaves the keyboards working.
void monitor_failsafe_start(const MonitorHost& host);
bool monitor_failsafe_key(u8 (&report)[8]);
void monitor_failsafe_mouse(const u8* report, u32 length);
void monitor_failsafe_tick();

// Queues a line for the serial log from an interrupt, which writes it
// between the lines other code writes; dropped when the queue is full.
void monitor_log(const char* text);

// Writes the queued lines at once, for a restart that is about to drop them.
void monitor_log_flush();

// Whether F11 last asked for the figures of the chip set's display to be
// drawn beside its picture.
bool monitor_chipset_figures_wanted();

// Shows the volume over the picture for a moment, in the theme's look; not
// while the monitor's window, which shows it too, is open.
void monitor_show_volume(const Volume& volume);

// The same for the light of the panel, in percent.
void monitor_show_light(u32 percent);

// Whether the monitor's window is open and covers the screen.
bool monitor_window_open();

// The monitor's machine reset, for the dev link and for a warm restart that
// has to give up. Called from the boot CPU's timer interrupt, as the
// monitor calls it.
[[noreturn]] void machine_reset_now();

// The monitor's reboot, for a program that resets the machine.
[[noreturn]] void monitor_reboot();

// The same at the next tick, for a caller that holds locks. Any CPU.
void monitor_reboot_soon();

// The theme the monitor opens with, until the user picks another.
void monitor_set_theme(chrome::Theme theme);

// The 12 DrawInfo pen colours of the default screen, which the monitor
// paints its palette from. Called from task context; only copies.
void monitor_set_pens(const u32 pen_rgb[chrome::kDrawInfoPens]);

}
