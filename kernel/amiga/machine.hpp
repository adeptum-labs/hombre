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

#include "../amiga_display.hpp"
#include "../page_alloc.hpp"

#include "../../common/chipset_stats.hpp"
#include "../../common/console_keys.hpp"
#include "../../common/hardware/amiga_hardware.hpp"
#include "../../common/hardware/chipset.hpp"
#include "../../common/hid_mouse.hpp"
#include "../../common/libs/audio_device/audio_device.hpp"
#include "../../common/libs/bsdsocket/bsdsocket.hpp"
#include "../../common/libs/cia_resource/cia_resource.hpp"
#include "../../common/libs/con_handler.hpp"
#include "../../common/libs/dos/dos.hpp"
#include "../../common/libs/exec/exec.hpp"
#include "../../common/libs/gfx.hpp"
#include "../../common/libs/graphics/graphics.hpp"
#include "../../common/libs/input_device/input_device.hpp"
#include "../../common/libs/intuition/intuition.hpp"
#include "../../common/libs/workbench/workbench.hpp"
#include "../../common/m68k/jit.hpp"
#include "../../common/shell.hpp"
#include "../../common/shell_commands.hpp"
#include "../../common/shell_window.hpp"

// The machine programs run on: the translator, the chips and the libraries,
// which run.cpp makes and starts and the other sources here share.
namespace hombre::amiga {

inline constexpr u64 page_size = 4096;

// The byte Ctrl+Backslash types, which ends a console's input.
inline constexpr u8 ctrl_backslash = 0x1C;
// The signal Ctrl+C sends.
inline constexpr u32 sigbreakf_ctrl_c = 1u << 12;

// The keys a console holds until its reader takes them.
inline constexpr u32 key_queue_cap = 64;

// All the state is constant initialised, so it sits in .bss (or .data)
// without a constructor run.
//
// The machine programs run on, its translator and its chips.
extern constinit m68k::Machine machine;
extern constinit m68k::Jit jit;
extern constinit AmigaHardware amiga_hardware;
// The kernel's memory.
extern constinit PhysAllocator* page_allocator;

// The libraries, devices and resources that other code calls too.
extern constinit Exec exec;
extern constinit Dos dos;
extern constinit Intuition intuition;
extern constinit AudioDevice audio_device;
extern constinit InputDevice input_device;
extern constinit CiaResource cia_resource;
extern constinit BsdSocket bsdsocket;

// The front screen as graphics.library shows it, the display that draws it,
// and the pointer on it.
extern constinit DisplayState display;
extern constinit AmigaDisplay amiga_display;
extern constinit PointerState pointer;

// Whether the Amiga display is up.
extern constinit volatile bool amiga_display_ready;
// The libraries and the boot shell's screen are up, so the boot task's end
// need not stop the machine.
extern constinit bool system_started;

// A boot block is running and the host's keyboard and mouse drive the chips.
extern constinit bool boot_input_live;

// The figures of the last whole span shown, and whether there are any.
extern constinit ChipsetFigures chipset_figures;
extern constinit bool chipset_figures_known;

// The task that last wrote the copper's location or DMA registers, which
// gets them back from Hombre when it ends without giving them back itself.
extern constinit volatile u32 copper_owner;

// The task that last wrote INTENA. While it runs, the interrupts it enabled
// there go to the handlers it put at the autovectors, until it ends.
extern constinit volatile u32 interrupt_owner;

// The level 2 and 3 autovectors as the system keeps them, given back the
// same way.
extern constinit u32 system_level2_vector;
extern constinit u32 system_level3_vector;

// Where the autovectors of levels 2 and 3 lie.
inline constexpr u32 kLevel2Vector = 0x68;
inline constexpr u32 kLevel3Vector = 0x6C;

struct Console;

// What a shell's line editor callbacks look up from their context.
struct TypedShell {
    Console* console = nullptr;
};

// One shell: its window, its console callbacks and buffers, its command
// process, and the line editor and builtins that run on it.
struct Console {
    ShellWindow shell;
    CsiFilter filter;
    u8 key_queue[key_queue_cap]{};
    u32 key_head = 0;
    u32 key_count = 0;
    bool mid_line = false;
    bool command_running = false;
    bool line_mode = false;
    bool input_wait = false;
    bool open = false;
    // The system monitor ended the shell at its prompt: it ends as EndCLI.
    bool end_requested = false;
    u8 index = 0;
    u32 process = 0;
    u32 cli = 0;
    Shell line_editor;
    // A command line the shell runs as it starts, as if typed.
    char first_line[Workbench::kMaxCommand]{};
    ShellCommands commands;
    TypedShell typed{};
    ShellHost host{};      // what its lines and scripts run through
    bool break_script = false;  // Ctrl+D asks a running script to stop
    // The system monitor ended a command of the script that runs: the
    // whole script stops.
    bool stop_script = false;
    // Where the next command's input and output go, from <, > and >>.
    char redirect_in[Shell::kMaxLine + 1]{};
    char redirect_out[Shell::kMaxLine + 1]{};
    bool redirect_append = false;
    u32 out_handle = 0;      // where builtins print, when not the console
    u32 capture_handle = 0;  // where a backquoted command's output goes
};

// The shells, too large for the kernel image, which must fit below the first
// memory the firmware keeps: start() puts them in pages. Empty until then.
struct Consoles {
    Console* at = nullptr;

    Console& operator[](u32 index) const { return at[index]; }
    Console* begin() const { return at; }
    Console* end() const { return at == nullptr ? at : at + Dos::kMaxConsoles; }
};

extern constinit Consoles consoles;

// The console the last keyboard report went to.
extern constinit u8 last_active_console;

// Whether what reached the serial log so far ends a line.
extern constinit bool serial_at_line_start;

// Takes the waiters in [from, to) off the list.
void unlink_console_waiters(u64 from, u64 to);

// The native libraries' diagnostics, one line each. They can carry names
// from the guest, so they go through the printable filter.
void log_line(const char* line);

// The console of the active window: its shell's console, or the console
// whose process opened the window; the last console keys went to when there
// is no such console.
Console& active_console();

// Signals each task whose wait on its console is over.
void wake_console_waiters();

void key_queue_push(Console& c, u8 ch);

// Applies the maximum speed tick at once. Runs in the monitor's interrupt,
// so it takes no lock and logs nothing; the monitor logs the new speed.
void apply_max_speed(bool max_speed);

// Wakes the DevLink task for a job the dev link posted, and gives the run
// it does Ctrl+C for a BREAK from the PC.
void poll_link_task();

// Tells the program that owns INTENA at once that the hardware asks for an
// interrupt, instead of at the next tick.
void post_program_interrupt();

// For the tick and the early wake of each processor: the processor running
// the task that enabled the interrupt takes it before its next block, and
// wakes for that task's next audio request. Raised every tick while
// requested, so one lost to a task switch comes again.
void raise_program_interrupt();

// Whether a program has the copper on a list of its own.
bool program_copper_running();

}
