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

#include "../m68k_cpu.hpp"
#include "../types.hpp"

// A Kickstart ROM is where programs look for the system's version: its header
// and the ID string exec points to are at 0xF80000. Hombre has no ROM, so
// they are written into the memory the ROM address range shows.

namespace hombre {

// Writes a ROM header for the version and revision, and an ID string, at
// kRomStart, and has the ExecBase at exec_base point to the string. False
// when guest memory does not reach the range.
bool install_rom_image(m68k::GuestMemory& mem, u32 exec_base, u16 version, u16 revision);

}
