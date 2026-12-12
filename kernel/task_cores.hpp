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

// The processors that run Amiga tasks, numbered from 0 without a gap, the boot
// processor first, and what exec asks of them beside its task switches: the
// lock of the system's code, their numbers, kicks, halts, serialising and
// waits, their timer ticks, and the end of the machine's work.

#pragma once

#include "../common/library_lock.hpp"
#include "../common/libs/exec/exec.hpp"
#include "../common/m68k_jit.hpp"
#include "../common/types.hpp"
#include "task_switch.hpp"
#include "trap_frame.hpp"

namespace hombre {

// What a processor was doing at its last timer tick: the registers the system
// monitor shows of a task that runs there.
struct CoreSample {
    u64 rip = 0;
    u64 rsp = 0;
    u64 rflags = 0;
    u64 r15 = 0;
};

// Numbers the online processors and gives each but the boot one a stack in
// stacks, as its context kCoreContext plus its number, on which it calls enter
// once task_cores_start sends it there; enter must not return.
// Returns how many are to run tasks: 1 where only the boot one is. Call once,
// on the boot processor.
u32 task_cores_prepare(TaskStacks& stacks, void (*enter)(void*));

// Gives host what several processors need beside its task switches: the lock
// and every service after it. Only when task_cores_prepare found several.
void task_cores_host(TaskHost& host);

// Sends every processor but the boot one on its way, interrupts on.
void task_cores_start();

// The lock of the system's code, which task_cores_host hands out.
LibraryLock<>& task_cores_lock();

// Drops that lock, which the caller holds, and wakes the processor that halts
// for it and is to have it next. For a holder outside exec.
void task_cores_unlock();

// How many processors task_cores_prepare found to run tasks.
u32 task_cores_count();

// How often a wait for the lock found interrupts off and had to look on
// instead of halting.
u32 task_cores_parks_with_irqs_off();

// The calling processor's number among them; false for one that runs none.
bool task_cores_self(u32& core);

// Whether the processor with the APIC id is one of them.
bool task_cores_include(u32 apic_id);

// For every processor's timer tick, with what it interrupted: at the end of a
// time slice the translator ends the processor's chain of blocks, the one
// processor's too where only one runs tasks. Nothing for a processor that runs
// none.
void task_cores_tick(const TrapFrame& frame, bool slice_end, m68k::Jit& jit);

// The last tick of processor core, which is not the caller's. False where
// there is none to give.
bool task_cores_sample(u32 core, CoreSample& out);

// What the translator needs to halt a processor in a loop that only waits:
// a halt ends at any interrupt, the next timer tick at the latest, and a wake
// is an interrupt from another processor. The boot processor never halts.
m68k::Jit::IdleHooks task_cores_idle_hooks();

// Ends the work of the machine: the caller, which holds the lock, halts for
// good, and every other processor does as it next looks for the lock or comes
// out of a halt, which the caller interrupts.
[[noreturn]] void task_cores_halt_machine();

}
