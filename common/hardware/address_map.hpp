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

#include "../types.hpp"

// The guest address range that holds hardware instead of memory: the CIAs
// from 0xA00000 and the custom chips from 0xDFF000. The last 512 KiB, where a
// Kickstart ROM sits, show the memory under them and ignore writes. Everything
// else in the range reads zero and ignores writes.

namespace hombre {

inline constexpr u32 kHardwareStart = 0xA00000;
// Where the CIAs' addresses end.
inline constexpr u32 kCiaEnd = 0xC00000;
inline constexpr u32 kCustomStart = 0xDFF000;
inline constexpr u32 kCustomEnd = 0xE00000;
inline constexpr u32 kHardwareEnd = 0x1000000;
inline constexpr u32 kRomStart = 0xF80000;

}
