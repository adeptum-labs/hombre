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

#include "../m68k_pace.hpp"
#include "bitplanes.hpp"

// The share of the chip bus a line's bitplane fetch leaves the processor:
// the even colour clocks of a line the fetch takes, and the processor's
// share of a frame's even slots in 1/1024.

namespace hombre {

inline constexpr u32 kEvenSlotsPerLine = 114;  // h = 0, 2, ..., 226

// The even colour clocks (h = 0, 2, ..., 226) of a line whose fetch starts
// at colour clock start that the fetch takes: the slots a processor could
// otherwise use. It applies fetch_takes_slot, unchanged, to every even h in
// [start, start + fetch.clocks), and a line with planes 0 takes none.
u32 fetch_even_slots(const PlaneFetch& fetch, u32 start);

// The processor's share of a frame's even slots, in 1/1024: 1024 less the
// taken share rounded up, at least m68k::kBusFreeLeast and at most m68k::kBusFreeOne;
// lines 0 gives m68k::kBusFreeOne.
u32 bus_free(u64 taken, u32 lines);

}
