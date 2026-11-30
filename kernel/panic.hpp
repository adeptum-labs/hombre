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

namespace hombre {

// Halts the calling CPU for good, with interrupts off, and takes it out of the
// online CPUs, so that no TLB shootdown waits for it. For an ordinary end of
// its work.
[[noreturn]] void halt_cpu();

// Makes the calling CPU the one that reports a fatal error, and stops the
// others: it sends every other online CPU an NMI, gives them 10 ms to halt,
// then takes the serial port from whoever held it and ends a cut off line. A
// CPU that comes second halts here for good. Call it before printing what went
// wrong; calling it again on the reporting CPU does nothing.
void panic_begin();

// panic_begin, then writes which CPU reports and how many it stopped, and
// halts.
[[noreturn]] void panic();

// True once a CPU reports a fatal error.
bool panic_underway();

// What an NMI does once panic_underway: halts the CPU for good, unless it is
// the one that reports, which goes on.
void panic_nmi();

}
