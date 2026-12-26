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
#include "failsafe.hpp"

namespace hombre {

// Halts the calling CPU for good, with interrupts off, and takes it out of the
// online CPUs, so that no TLB shootdown waits for it. For an ordinary end of
// its work.
[[noreturn]] void halt_cpu();

// Makes the calling CPU the one that reports a fatal error, and stops the
// others: it sends every other online CPU an NMI, gives them 10 ms to halt,
// then takes the serial port from whoever held it and ends a cut off line. A
// CPU that comes second halts here for good, but for the boot CPU, which
// takes over what remains of the machine (failsafe_take_over). Call it before
// printing what went wrong; calling it again on the reporting CPU does
// nothing.
void panic_begin();

// panic_begin, then writes which CPU reports and how many it stopped, and
// stops the machine for good (failsafe_enter). The reason shown is the line
// the log took last: the caller writes why first.
[[noreturn]] void panic();

// panic, for a failure that is not a panic's: an exception, a hang or a boot
// with nothing left to run. One that comes while the calling CPU reports a
// failure already is a fault in that report (failsafe_report_failed).
[[noreturn]] void panic_with(Failure failure);

// panic_with, for a caller that counted its entry into the report itself
// (failsafe_report_entered).
[[noreturn]] void panic_report(Failure failure);

// True once a CPU reports a fatal error.
bool panic_underway();

// The number of no CPU.
inline constexpr u32 kNoCpu = ~u32{0};

// The CPU that reports, kNoCpu while none does.
u32 panic_reporter();

// Makes the calling CPU the one that reports, for the boot CPU that took the
// machine over from the one that did: a warm restart it starts then finds
// the others stopped already.
void panic_adopt();

// What an NMI does once panic_underway: halts the CPU for good, unless it is
// the one that reports, which goes on, or the boot CPU, which takes over.
void panic_nmi();

}
