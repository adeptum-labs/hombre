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

#include "../common/bios_memory.hpp"
#include "../common/types.hpp"

namespace hombre {

// The steps of stage 2 that talk to the processor and the BIOS. Each logs
// what it found and stops the boot with a message when it cannot go on.

// Stops unless the processor has long mode. Returns the CR4 bits the
// kernel is to find set besides PAE: those the UEFI firmware sets too, as
// far as this processor has them.
u32 check_processor();

// Enables the A20 line: by INT 15h, port 0x92 or the keyboard controller,
// checking after each.
void enable_a20();

// Reads the memory map from INT 15h E820, or E801 when there is no E820.
void read_memory_map(BiosMemory& memory);

}
