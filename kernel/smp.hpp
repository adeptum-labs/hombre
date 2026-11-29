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

namespace hombre {

// The most CPUs the kernel starts, the boot core included.
inline constexpr u32 kMaxCpus = 32;

// Starts every enabled application processor the MADT lists and leaves each
// in an interrupt-enabled halt loop. Call once, after the boot core's APIC
// is up and interrupts are on, and before the boot disk work.
void smp_start_aps(const BootInfo& info);

// True when the application processor with this APIC id has marked itself
// online.
bool smp_cpu_online(u32 apic_id);

}
