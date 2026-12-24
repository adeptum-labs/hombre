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

#include "../../high_figures.hpp"
#include "../../private_spaces.hpp"
#include "../../types.hpp"

namespace hombre {

class Dos;
class Exec;

inline constexpr char kAvailTemplate[] = "CHIP/S,FAST/S,TOTAL/S,FLUSH/S";
// Room for everything Avail prints at once.
inline constexpr u32 kAvailTextBytes = 2048;

struct AvailSwitches {
    bool chip = false;
    bool fast = false;
    bool total = false;
    bool flush = false;
};

// What Avail prints: exec's AvailMem answers, through any patch on it,
// and the memory past the guest.
struct AvailFigures {
    u32 chip_total = 0;
    u32 chip_free = 0;
    u32 chip_largest = 0;
    u32 fast_total = 0;
    u32 fast_free = 0;
    u32 fast_largest = 0;
    HighFigures high{};         // high.pool == 0: no pool, the 3.1 table alone
    bool has_private = false;   // exec offers the running task private memory
    PrivateFigures priv{};      // in units of kPrivateUnit
};

// Where Avail writes, and where it reads the answer to "?".
struct AvailIo {
    void* ctx = nullptr;
    void (*write)(void* ctx, const char* text) = nullptr;
    // One line typed, without its newline; false at the end of the input.
    bool (*read_line)(void* ctx, char* out, u32 size) = nullptr;
};

// The six AvailMem answers in the 3.1 order, then the high and private
// figures.
AvailFigures read_avail_figures(Exec& exec);

// Writes what Avail prints for the switches into out, NUL-terminated, and
// returns its return code: 0, or 5 when two of CHIP, FAST and TOTAL are
// given.
u32 format_avail(const AvailSwitches& s, const AvailFigures& f, char* out, u32 size);

// The Avail command for the running task: parses args, flushes, reads,
// prints. Returns 0, 5, or 20 when the arguments do not fit the template,
// with IoErr set and the fault text printed.
u32 run_avail(Dos& dos, Exec& exec, const char* args, const AvailIo& io);

}
