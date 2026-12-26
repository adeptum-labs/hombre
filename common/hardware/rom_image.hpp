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

#include "../m68k/cpu.hpp"
#include "../types.hpp"

#include "../address_map.hpp"

// A Kickstart ROM is where programs look for the system's version: its header
// and the ID string exec points to are at 0xF80000. Hombre has no ROM, so
// they are written into the memory the ROM address range shows. Beside the
// header lie the handlers of the system's exception vectors: the one the
// vectors a program has not taken point at, which exec never executes, and
// one for each autovector that acknowledges its interrupt level.

namespace hombre {

// The handler at the ROM header's side that the vectors a program has not
// taken point at. exec sends an exception to tc_TrapCode instead.
inline constexpr u32 kSystemHandler = kRomStart + 0x80;

// Where the system's handlers end: the end of what is written at kRomStart.
inline constexpr u32 kSystemHandlersEnd = kRomStart + 0x100;

// Writes a ROM header for the version and revision, and an ID string, at
// kRomStart, and has the ExecBase at exec_base point to the string. False
// when guest memory does not reach the range.
bool install_rom_image(m68k::GuestMemory& mem, u32 exec_base, u16 version, u16 revision);

// Writes the system's exception vectors and their handlers into the ROM
// range: the vectors 0x08 to 0xBC that are no autovectors point at
// kSystemHandler, as do those of a 68040's floating-point unit, 0xC0 to 0xD8,
// for that model, and the autovectors 0x64 to 0x7C at stubs that clear their
// level's INTREQ bits and return with RTE, reading the CIA's ICR for levels 2
// and 6. Installing them again puts back what a program changed. False when
// guest memory does not reach the ranges.
bool install_system_vectors(m68k::GuestMemory& mem,
                            m68k::CpuModel model = m68k::CpuModel::M68000);

}
