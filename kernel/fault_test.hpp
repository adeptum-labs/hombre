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

#include "../common/types.hpp"

// The failures the fault-test kernel 6 provokes on demand once the system
// runs, for the checks that the machine still opens the monitor after each.
// Other kernels have none of it.

namespace hombre {

#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 6

// Makes room for the CPUs below count. False when there is no memory.
bool fault_test_reserve(u32 count);

// The shell's fault command, "fault <kind> [cpu]", run by the task that typed
// it, whose stack ends at stack_bottom. In the task: pf, gp and ud fault,
// panic panics, stack overflows the task's stack onto its guard page, and
// loop runs for good with interrupts on, the system's lock held. Inside the
// timer interrupt of processor cpu: irq faults and spin runs for good with
// interrupts off; nmi does so inside an NMI, which no further NMI reaches;
// stall holds the processor for five seconds with interrupts on but none
// let through, as a machine that does not run it does; held does so for
// seven seconds with interrupts off, and not even an NMI let through.
//
// The rest fault in the task as pf does, after arming a failure in the
// work the failsafe does after it: warm faults in the warm restart after
// the APIC is quiet, warmhang hangs there with interrupts off; report faults
// once in the failsafe's start, report2 every time; monitor faults in the
// monitor's part of each round and monhang hangs there once with interrupts
// off; usb faults in the USB part; round faults in each round outside any
// part; xlock leaves the xHCI controller's lock taken.
// False for words that name no fault. The shell carries out "fault halt"
// itself: the end of the machine's work, as when the boot shell ends before
// the system started.
bool fault_test_command(const char* args, u64 stack_bottom);

// Called on every timer tick of every processor: does what was armed for it.
void fault_test_tick();

// Called for every NMI before anything else looks at it: runs for good when
// the nmi fault sent it, and for a while when held did, which then was all it
// was for: true.
bool fault_test_nmi();

// The places the failsafe's own work is made to fail.
enum class FaultSpot : u32 { None, Restart, Report, Monitor, Usb, Round };

// Called at each spot: faults, or hangs with interrupts off, when the fault
// command armed that spot.
void fault_test_spot(FaultSpot spot);

#endif

}
