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
#include "../common/types.hpp"
#include "trap_frame.hpp"

// What the machine does once the kernel has failed: a CPU exception it
// cannot recover from, a panic, a processor that hangs with interrupts off,
// or a boot that cannot go on. Every task stops for good, since none can be
// trusted to run on, and the boot CPU then runs only what it takes to show
// what failed and to start the machine again: the keyboards, the system
// monitor on F12, the boot log and the network with the dev link. Nothing is
// written to a disk from here.

namespace hombre {

enum class FailureKind : u8 {
    // A CPU exception or an interrupt no handler expects.
    Exception,
    // A check in the kernel found its state broken (panic).
    Panic,
    // A processor ran for too long with interrupts off.
    Hang,
    // The boot ended with nothing left to run.
    Stopped,
};

struct Failure {
    FailureKind kind = FailureKind::Panic;
    // The processor it happened on.
    u32 cpu = 0;
    // Exception: the vector, the error code and the address the CPU faulted
    // on (CR2), which only a page fault sets.
    u64 vector = 0;
    u64 error = 0;
    u64 address = 0;
    // Exception and Hang: where the processor was.
    u64 rip = 0;
    bool has_rip = false;
    // Hang: for how long.
    u64 hung_ms = 0;
};

// Keeps where the framebuffer is, for the monitor to draw on. Call at the
// start of kmain.
void failsafe_init(const BootInfo& info);

// The end of every fatal path, for the processor that reports the failure
// once panic_begin has stopped the others and the dump is written. On an
// application processor it hands the machine to the boot CPU when that one
// answers, and runs it itself only when it does not. Never returns.
[[noreturn]] void failsafe_enter(const Failure& failure);

// What the boot CPU does when another one reports a failure: from the NMI
// that stops it, or from a panic of its own that came second. It waits for
// the report to be written, then takes the machine over. Never returns.
[[noreturn]] void failsafe_take_over();

// Makes room for the reports of the CPUs below count. False when there is no
// memory. Before any other CPU is online: a report allocates nothing.
bool failsafe_reserve(u32 count);

// Counts an entry of the calling CPU into the report of a failure and
// returns how many there were: 1 for the first, which keeps `failure` as
// what is reported. One past the first comes from a fault in the report.
// panic_with and the exception dump call it before anything else.
u32 failsafe_report_entered(const Failure& failure);

// For an entry past the first: the report faulted. The second goes on
// without the screen's log and the sound, straight to the work that
// remains; the third leaves only the PS/2 keyboard's Ctrl+Alt+Del. A panic
// in the work that remains turns its part off, as a fault does. Never
// returns.
[[noreturn]] void failsafe_report_failed(const Failure& failure);

// The last line the log holds, kept as the reason of the next failure: a
// panic's caller writes why before it calls panic.
void failsafe_note_reason();

// True once the machine stopped for good.
bool failsafe_active();

// trap_dispatch asks this first. Once the machine stopped, the processor that
// runs what remains ends its interrupts here, and a fault in that work turns
// the part that faulted off and starts the rest again: true when the trap was
// taken care of.
bool failsafe_trap(TrapFrame& frame);

}
