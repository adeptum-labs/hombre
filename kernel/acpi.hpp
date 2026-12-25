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

#include "../common/acpi_madt.hpp"
#include "../common/acpi_timers.hpp"
#include "../common/boot_info.hpp"

namespace hombre {

// Reads the ACPI tables once, at boot and outside interrupt context, into the
// list that the timer interrupt and the monitor read, and logs what it found.
void acpi_init(const BootInfo& info);

// The processors the boot found; empty when there is no ACPI.
const AcpiProcessorList& acpi_processors();

// Reads physical memory for a walk of the tables. After acpi_init.
AcpiRead acpi_reader();

// The HPET and the ACPI PM timer the boot found; empty when there are none.
const AcpiTimers& acpi_timers();

}
