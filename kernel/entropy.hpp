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

namespace hombre {

// Installs the generator's hooks and seeds it from what this machine has:
// RDSEED and RDRAND when the CPU offers them, the timing jitter of memory
// work and of port reads, the drift of the RTC's own crystal against the
// TSC, and the RTC and boot data for uniqueness alone. Takes some
// milliseconds, never more than a few tens. Logs which sources it took and
// whether the generator is seeded; never what they gave. The boot CPU runs
// it once, after clock_init and before the other CPUs start.
void entropy_init(const BootInfo& info);

// From the boot CPU's timer: while the generator is not seeded, a batch of
// jitter samples once a second.
void entropy_tick();

}
