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
#include "trap_frame.hpp"

// Finds a processor that has run with interrupts off for so long that it
// must hang: its timer, which beats on every processor, stays silent. The
// other processors watch each one's beat on their own ticks. One silent for
// a second is asked by an NMI every half second, which tells where it is; one
// that took them all at once for four seconds is stopped, and the machine
// with it, as a failure (failsafe_enter) that names where it hung. One that
// takes an NMI late was held by the machine under it and is watched anew
// (HangWatch). One that does not take it at all is declared hung by its
// watcher, after 20 seconds in a virtual machine, whose host may hold it for
// several, and half a second elsewhere. A processor alone is watched by its
// cycle counter, whose NMI comes every 2^31 cycles, where it has one
// (apic_cycle_nmi_start); without one nothing watches it.

namespace hombre {

// Makes room for the watches of the processors below count. False when there
// is no memory. Before any other processor is online.
bool watchdog_reserve(u32 count);

// Starts the watch, once every processor's timer runs.
void watchdog_arm();

// Called on every timer interrupt of every processor, before its work.
void watchdog_tick(const TrapFrame& frame);

// The calling processor runs, whether or not its timer ticks; nothing before
// its first tick.
void watchdog_alive();

// Called for an NMI while no failure is under way: true when the watch sent
// it, and it was taken care of; it may not return, when it stops a hung
// processor.
bool watchdog_nmi(const TrapFrame& frame);

}
