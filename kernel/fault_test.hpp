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

// The shell's fault command, "fault <kind> [cpu]", run by the task that typed
// it, whose stack ends at stack_bottom. In the task: pf, gp and ud fault,
// panic panics, stack overflows the task's stack onto its guard page, and
// loop runs for good with interrupts on, the system's lock held. Inside the
// timer interrupt of processor cpu: irq faults and spin runs for good with
// interrupts off; nmi does so inside an NMI, which no further NMI reaches;
// stall holds the processor for five seconds with interrupts on but none
// let through, as a machine that does not run it does.
// False for words that name no fault. The shell carries out "fault halt"
// itself: the end of the machine's work, as when the boot shell ends before
// the system started.
bool fault_test_command(const char* args, u64 stack_bottom);

// Called on every timer tick of every processor: does what was armed for it.
void fault_test_tick();

// Called for every NMI before anything else looks at it: runs for good when
// the nmi fault sent it.
void fault_test_nmi();

#endif

}
