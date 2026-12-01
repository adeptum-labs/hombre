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

// A PAL ECS machine: 312 lines of 64 us each make a 19968 us frame, and
// every line holds 227 colour clocks. Agnus and Denise report themselves
// through the custom register numbers held here.

namespace hombre {

struct ChipsetIdentity {
    static constexpr u32 kLinesPerFrame = 312;
    static constexpr u32 kColourClocksPerLine = 227;
    static constexpr u32 kLineUs = 64;
    static constexpr u32 kFrameUs = kLinesPerFrame * kLineUs;
    static constexpr u16 kAgnusId = 0x20;
    static constexpr u16 kDeniseId = 0xFC;
};

struct BeamPosition {
    u32 line;
    u32 hpos;
};

inline BeamPosition beam_at(u64 now_us) {
    const u32 in_frame = static_cast<u32>(now_us % ChipsetIdentity::kFrameUs);
    const u32 in_line = in_frame % ChipsetIdentity::kLineUs;
    return {in_frame / ChipsetIdentity::kLineUs,
            in_line * ChipsetIdentity::kColourClocksPerLine / ChipsetIdentity::kLineUs};
}

}
