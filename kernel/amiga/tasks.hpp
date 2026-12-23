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

#include "../task_switch.hpp"

#include "../../common/libs/exec/exec.hpp"

// What exec's tasks run on: their stacks, the processors, and the polls that
// look after the devices between their blocks.
namespace hombre::amiga {

// The stacks of exec's tasks.
extern constinit TaskStacks task_stacks;

// The polls the tasks have made, for the system monitor.
extern constinit volatile u32 task_polls;

// What exec has a task do now and then: the first processor's looks after the
// sound, the input, the disks and the shells' windows.
void task_host_poll(void*);

// Halts a processor no task wants until an interrupt, after a poll. False
// when nothing could wake a task any more.
bool hook_trampoline(void*);

// What is left below the caller of the task stack it runs on, be it a task's
// or a processor's own; all of it as far as anyone can tell on another stack.
u64 host_stack_left(void*);

// What each processor but the boot one runs, on its own stack.
void core_entry(void*);

// The end of the machine's work, for the processor that comes to it: the
// others stop, and the monitor stays on F12 with the last line the log held
// before this one as the reason.
[[noreturn]] void halt_system();

// The boot shell is over, whatever ended it: the boot task sleeps for good,
// and the other tasks, the timer, the network, the dev link and the system
// monitor go on, so F12 still opens the monitor to reboot or change disks.
[[noreturn]] void rest_boot_task(const char* why);

// What ends a Forbid that a program keeps while the user waits for it.
ForbidWatch forbid_watch();

// The clock exec, the chips and the libraries run by.
u64 task_host_now_us(void*);

// What exec's tasks run on: their stacks, the clock, and the polls between
// their blocks.
TaskHost task_host();

}
