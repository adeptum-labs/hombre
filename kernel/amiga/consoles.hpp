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

#include "../page_alloc.hpp"

#include "../../common/console_keys.hpp"
#include "../../common/libs/dos/dos.hpp"
#include "../../common/libs/workbench/workbench.hpp"
#include "../../common/nothrow_array.hpp"
#include "../../common/shell/shell.hpp"
#include "../../common/shell/shell_commands.hpp"
#include "../../common/shell/shell_window.hpp"

// The shells and their windows, the commands and scripts they run, and the
// console of the dev link.
namespace hombre::amiga {

// The byte Ctrl+Backslash types, which ends a console's input.
inline constexpr u8 ctrl_backslash = 0x1C;

// The keys a console holds until its reader takes them.
inline constexpr u32 key_queue_cap = 64;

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
    // The one command line of a console that is no shell, as Execute Command
    // runs it: with no prompt, and a window only once something is printed.
    bool one_command = false;
    // The boot shell while its Startup-Sequence has printed nothing: its
    // window opens at the first it prints or reads, or at its prompt.
    bool window_waits = false;
    char first_line[Workbench::kMaxCommand]{};
    // The script NewShell's FROM names for a new shell to begin with; empty
    // for S:Shell-Startup.
    char startup_file[Dos::kMaxPath]{};
    ShellCommands commands;
    TypedShell typed{};
    ShellHost host{};      // what its lines and scripts run through
    bool break_script = false;  // Ctrl+D asks a running script to stop
    // The system monitor ended a command of the script that runs: the
    // whole script stops.
    bool stop_script = false;
    u32 script_depth = 0;  // script runners at work, one inside the other
    // QUIT or Ctrl+D stopped a script that ran inside another one's line, and
    // it returned quit_code: the runner of that line stops as well.
    bool quit_inside = false;
    u32 quit_code = 0;
    // A script's line runs now: an Execute without < or > leaves its script in
    // queued_script, for the runner to go on with, instead of running it.
    bool script_line = false;
    bool script_queued = false;
    NothrowArray<char> queued_script;
    // Whether the failure of a script's or the one command is told already.
    bool failure_told = false;
    // Where the next command's input and output go, from <, > and >>.
    char redirect_in[Shell::kMaxLine + 1]{};
    char redirect_out[Shell::kMaxLine + 1]{};
    bool redirect_append = false;
    u32 out_handle = 0;      // where builtins print, when not the console
    u32 capture_handle = 0;  // where a backquoted command's output goes
};

// The shells, too large for the kernel image, which must fit below the first
// memory the firmware keeps: make_consoles puts them in pages. Empty until
// then.
struct Consoles {
    Console* at = nullptr;

    Console& operator[](u32 index) const { return at[index]; }
    Console* begin() const { return at; }
    Console* end() const { return at == nullptr ? at : at + Dos::kMaxConsoles; }
};

extern constinit Consoles consoles;

// Puts the consoles in pages of their own. False without memory for them.
bool make_consoles(PhysAllocator& pages);

// Logs what the builtin word returned.
void log_builtin(const Console& c, const char* word);

// The console the last keyboard report went to.
extern constinit u8 last_active_console;

// Takes the waiters in [from, to) off the list.
void unlink_console_waiters(u64 from, u64 to);

// Whether what reached the serial log so far ends a line.
extern constinit bool serial_at_line_start;

// The native libraries' diagnostics, one line each. They can carry names
// from the guest, so they go through the printable filter.
void log_line(const char* line);

// What a program writes to a console. Newlines and tabs are kept.
void console_write(void* ctx, const u8* data, u32 bytes);

// Prints a builtin's or a script's text where the console's output goes now;
// ctx is the console's TypedShell.
void shell_print(void* ctx, const char* text);

// The close gadget of its window, or an End from the system monitor while
// it waits at its prompt, ends a shell as EndCLI does. A command that runs
// finishes first.
bool shell_closing(const Console& c);

// Logs what part of its text a shell's window shows.
void on_shell_view(void*, u32 view);

// The console of the active window: its shell's console, or the console
// whose process opened the window; the last console keys went to when there
// is no such console.
Console& active_console();

// Halts the processor until an interrupt. With several processors the lock is
// dropped meanwhile.
void wait_for_interrupt();

// Signals each task whose wait on its console is over.
void wake_console_waiters();

void key_queue_clear(Console& c);

void key_queue_push(Console& c, u8 ch);

// Wakes the DevLink task for a job the dev link posted, and gives the run
// it does Ctrl+C for a BREAK from the PC.
void poll_link_task();

// Registers a console's output and input with dos.
void register_console(u8 index);

// Starts the DevLink task, which does the dev link's dos work in a process
// of its own on the link console. Without it the link answers such
// requests with "not ready".
void start_link_task();

// The system's own windows on the screen a redraw of the Workbench reaches:
// a shell's text, and the CON: and RAW: windows' terminals.
void redraw_system_windows(void*, u32 screen);

// Runs the command in the console's process and reports on serial how it
// went. False when the program cannot be loaded; any other end is reported
// and counts as run.
bool execute(Console& c, const char* path, const char* args, u32 input = 0, u32 output = 0);

// Prints the prompt of the shell on the console.
void write_shell_prompt(Console& c);

// The console's line editor and builtins, set up before its first line.
void init_console_shell(Console& c);

// The system monitor's End of a task that runs no 68000 code: a shell's
// ends that shell.
bool end_shell_of(void*, u32 task);

// NewShell WINDOW,FROM: opens a shell that runs the script FROM names, or
// S:Shell-Startup, before its first prompt. WINDOW describes its window as a
// CON:, NEWCON: or RAW: name does. The shell edits its line in each of them,
// and does not act on WAIT, AUTO, SCREEN and ALT. False for a WINDOW of
// another device.
bool open_new_shell(void* ctx, const char* args);

// Runs Execute Command's line, with an output window if it prints.
bool run_with_output_window(void* ctx, const char* command);

// Opens the window of a console that has waited for something to show.
void need_window(Console& c);

// Opens the boot shell's window. False when it could not be opened.
bool open_boot_window(Console& boot);

// A program may close the boot shell's window under it, as games that take
// the machine over do with the window they were started from. The shell
// then gets a window again once the program is over, rather than going on
// with no window, or the boot ending. True when it did.
bool reopen_boot_shell(Console& boot);

// EndCLI in the boot shell: its window closes and the other windows, the
// Workbench's among them, go on running. Keys reach the console of the
// active window; with no keyboard there is nothing more to run.
void end_boot_shell(Console& boot);

// Reads the keyboard for good: keys go to the line editor, Enter runs the
// line. Console 0 never returns; another console returns when its shell
// ends and leaves its console free for a new shell.
void shell_loop(Console& c);

// RAM:'s drawers and assigns that no Startup-Sequence made.
void make_ram_defaults();

}
