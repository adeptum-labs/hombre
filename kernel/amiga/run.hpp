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

#include "../../common/amiga_fs.hpp"
#include "../../common/boot_info.hpp"
#include "../../common/libs/dos/dos.hpp"
#include "../../common/monitor/monitor_prefs.hpp"
#include "../page_alloc.hpp"
#include "../trap_frame.hpp"

namespace hombre {

// The time stamp counter ticks one of the boot processor's timer interrupts
// took, for the figures of the chip set's display.
void m68k_interrupt_took(u64 ticks);

// Called on every processor's timer tick, with what it interrupted and
// whether the tick ends a time slice.
void m68k_timer_tick(const TrapFrame& frame, bool slice_end);

// Called on every processor's timer tick with interrupts off, because the
// boot processor's own tick can be held up in a handler for 100 ms and more;
// a pump more than kHdaTickPumpUs late renders the whole mix here, and the
// stream watcher looks at every tick.
void m68k_audio_tick();

// Called on a processor's timer interrupt that is no tick, which only ended
// a halt.
void m68k_timer_wake();

// Called when a wait-loop halt ended late, with how far past the line it
// waited for it woke, in microseconds.
void m68k_beam_wake_late(u64 us);

// Whether a program has the chip set's display: its picture is shown, or its
// copper list runs. Read without the lock, for a guess.
bool m68k_display_taken();

// Called on the boot processor's timer tick once the USB devices are
// pumped: moves the mouse's reports on and the pointer on the monitor with
// them, unless the display is busy, so that the pointer follows the mouse
// within a tick whatever the tasks do. Intuition still learns of moves and
// buttons from the tasks' poll.
void m68k_pointer_tick();

// The size in pixels of the front Amiga screen the pointer is on, 0 and 0
// before the Amiga display is up.
void m68k_pointer_frame(u32& width, u32& height);

// For a CPU exception at rip: where the run continues to end with a bus
// error when rip lies in translated code, which reaches only guest memory
// and the state of its run; 0 when the exception is the kernel's.
u64 m68k_code_fault_exit(u64 rip);

// The name of the task the processor cpu_id ran, for the account of a
// failure; false when the system has not started or that processor ran no
// task. Reads exec's tables without the lock, as they were when the machine
// stopped.
bool m68k_task_of_cpu(u32 cpu_id, char (&name)[32]);

// Runs the 68000 program at `path` on the boot volume with the argument
// line `args`, as translated code over exec and dos. The guest gets the
// memory the PC can spare, up to the guest's limit, seen through a 32-bit
// address bus, and the program runs as long as it needs.
//
// The serial console shows "m68k: running <path>", the program's output
// (bytes outside printable ASCII other than newline and tab show as '.'),
// then "m68k: <path> returned <d0>", or "m68k: <exit reason> at pc=0x<pc>"
// ("budget exhausted" for the block budget), or "m68k: could not load
// <path>". Diagnostics of the native libraries appear as lines of their
// own. A setup step that fails logs one "m68k: " line.
//
// With several processors online its tasks run on all of them. It does not
// return once the system has started: when the boot shell ends, the boot task
// sleeps and the other tasks go on. When a setup step fails it returns with
// one processor; with several it logs "halting" and stops the machine as a
// failure does, leaving the monitor on F12.
//
// Call it once per boot, after mem_init and after the lower half is gone.
// drives holds the volume in each drive. With none to boot from, DF0: is
// empty, the shell starts in RAM: and an empty path runs no program. The
// volumes must stay mounted, and their images in memory, for good.
void m68k_run_command(const BootInfo& info, PhysAllocator& pages, const Drives& drives,
                      const char* path, const char* args);

// Sets the master volume everything Hombre plays is scaled by.
void set_master_volume(const Volume& volume);

// Carries out a press of a keyboard's volume key and has the new volume saved.
// Needs no lock; called from the timer interrupt.
void press_volume_key(VolumeKey key);

// The master volume in `out`; true when it was set, false while it is still
// the default.
bool chosen_master_volume(Volume& out);

// Points a floppy drive's model at a new image, or at none, before the image
// it held is given back. Ignored until the machine is set up, which hands
// the model the images the drives hold then.
void set_floppy_model_image(u32 drive, const u8* image, u32 bytes);
// The image a drive's model reads was written.
void floppy_model_written(u32 drive);
// Lets a program write the disk in the drive by disk DMA, into image; null
// protects it again.
void set_floppy_model_writable(u32 drive, u8* image);

// Runs the boot block of the disk in DF0: as trackdisk.device hands it over:
// opens the device, reads the first 1024 bytes and calls the code at offset
// 12 with A1 at the request and A6 at SysBase. The machine is the program's
// from then on; when it ends, the sad disk stays on screen.
[[noreturn]] void m68k_run_boot_block(const BootInfo& info, PhysAllocator& pages,
                                     const Drives& drives);

}
