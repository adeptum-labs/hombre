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

#include "../../types.hpp"

// Splits one axis of a scaled copy into pieces the engine samples exactly.
// The step between source pixels is rounded up in 2^-20 units so the
// accumulated error stays below one source pixel for a limited number of
// destination pixels; each piece starts again with an exact start.

namespace hombre::gfx::g80 {

enum class ScaleConvention : u8 {
    Center,
    Corner,
};

struct ScaleTile {
    u32 first = 0;  // first destination pixel, relative to the box
    u32 count = 0;  // pixels along this axis
    i64 src = 0;    // source start in 2^-20 units
    u64 du = 0;     // source step in 2^-20 units
};

constexpr u32 kMaxScaleTiles = 160;

struct ScalePlan {
    ScaleTile tiles[kMaxScaleTiles];
    u32 count = 0;
    bool valid = false;
};

// Covers count destination pixels from first with tiles, for a source of
// source pixels stretched onto a box of box pixels. first and count are
// measured from the box origin and must lie inside it.
ScalePlan plan_scaled_blit(ScaleConvention convention, u32 source, u32 box, u32 first, u32 count);

// The two 32-bit halves of a signed 32.32 fixed-point number.
constexpr void split_fixed(i64 value, u32& fraction, u32& integer) {
    fraction = static_cast<u32>(value);
    integer = static_cast<u32>(value >> 32);
}

}
