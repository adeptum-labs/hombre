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

namespace hombre {

// A 12-bit 0x0RGB as 0xRRGGBB, each 4 bits doubled: what an OCS or ECS
// Denise shows, and what Lisa keeps of a write with LOCT clear. Bits 15 to
// 12 are dropped.
constexpr u32 rgb12(u16 colour) {
    const u32 high = static_cast<u32>(colour & 0xF00) << 12 |
                     static_cast<u32>(colour & 0x0F0) << 8 |
                     static_cast<u32>(colour & 0x00F) << 4;
    return high | high >> 4;
}

// The 4 bits of each level as the low half of the 8: a write with LOCT set.
constexpr u32 rgb12_low(u16 colour) {
    return static_cast<u32>(colour & 0xF00) << 8 |
           static_cast<u32>(colour & 0x0F0) << 4 |
           static_cast<u32>(colour & 0x00F);
}

// The high 4 bits of each level as 0x0RGB.
constexpr u16 rgb12_of(u32 rgb) {
    return static_cast<u16>(((rgb >> 12) & 0x0F00) | ((rgb >> 8) & 0x00F0) |
                            ((rgb >> 4) & 0x000F));
}

// Extra half bright as Denise makes it: each 4-bit level shifted down one.
constexpr u32 halved_denise(u32 rgb) { return ((rgb >> 5) & 0x070707) * 0x11; }

// As Lisa makes it: each 8-bit level shifted down one.
constexpr u32 halved_lisa(u32 rgb) { return (rgb >> 1) & 0x7F7F7F; }

}
