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

#include "types.hpp"

// Planar to chunky, a byte of a bitplane at a time: entry v holds the eight
// bits of v as eight bytes of 0 or 1, the leftmost pixel, bit 7, in the
// lowest byte, so that it comes first in memory. Shifted left by the plane's
// number, below 8, and OR-ed together the entries give eight chunky pixels.

namespace hombre {

struct BitSpreadTable {
    u64 entries[256];
};

constexpr BitSpreadTable make_bit_spread_table() {
    BitSpreadTable t{};
    for (u32 v = 0; v < 256; ++v) {
        u64 out = 0;
        for (u32 k = 0; k < 8; ++k) {
            if (((v >> (7 - k)) & 1u) != 0) {
                out |= 1ULL << (k * 8);
            }
        }
        t.entries[v] = out;
    }
    return t;
}

inline constexpr BitSpreadTable kBitSpread = make_bit_spread_table();

}
