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

// The ECS chip set as a PAL or an NTSC machine has it. The beam runs at the
// colour clock: a PAL line is 227 colour clocks and a frame 313 lines; NTSC
// lines alternate between 228 and 227 colour clocks and a frame is 263
// lines. Every frame is a long one. The E clock runs at a fifth of the
// colour clock.

namespace hombre {

enum class VideoStandard : u8 {
    Ntsc = 0,
    Pal = 1,
};

struct StandardTiming {
    u32 colour_clock_hz;
    u32 lines_per_frame;
    // The colour clocks of the first line of a pair, and of the pair.
    u32 first_line_clocks;
    u32 line_pair_clocks;
    // VPOSR bits 8 to 14: an ECS Agnus, 8372, of that standard.
    u16 agnus_id;
    u8 vblank_hz;
    u8 supply_hz;
};

inline constexpr StandardTiming kPalTiming{3546895, 313, 227, 454, 0x20, 50, 50};
inline constexpr StandardTiming kNtscTiming{3579545, 263, 228, 455, 0x30, 60, 60};

constexpr const StandardTiming& timing_of(VideoStandard standard) {
    return standard == VideoStandard::Pal ? kPalTiming : kNtscTiming;
}

constexpr u32 eclock_hz(VideoStandard standard) {
    return timing_of(standard).colour_clock_hz / 5;
}

struct ChipsetIdentity {
    static constexpr u16 kDeniseId = 0xFC;
};

struct BeamPosition {
    u32 line;
    u32 hpos;
};

// Lines begun and the position in the line, colour clocks after a line
// pair began.
struct LineCount {
    u64 lines;
    u32 hpos;
};

constexpr LineCount lines_after(const StandardTiming& t, u64 clocks) {
    const u64 pairs = clocks / t.line_pair_clocks;
    const u32 in_pair = static_cast<u32>(clocks % t.line_pair_clocks);
    if (in_pair < t.first_line_clocks) {
        return {pairs * 2, in_pair};
    }
    return {pairs * 2 + 1, in_pair - t.first_line_clocks};
}

// The colour clock at which line n begins, counted from a line pair.
constexpr u64 line_start(const StandardTiming& t, u64 n) {
    return (n / 2) * t.line_pair_clocks + ((n & 1) != 0 ? t.first_line_clocks : 0);
}

// What to do with the machine's standard, current, while a program has the
// copper and BEAMCON0's PAL bit says pal: the system last wrote the bit for
// the standard written, and taken says the program's bit already picked the
// standard. A bit as the system wrote it is the system's, not a pick: the
// system's standard may have changed since, and then the bit follows it.
// A bit the program changed picks its standard.
enum class StandardStep : u8 {
    Keep,
    FollowSystem,  // write the bit for current
    Pick,          // select the bit's standard
};

constexpr StandardStep program_standard_step(bool pal, VideoStandard written, bool taken,
                                             VideoStandard current) {
    const VideoStandard wanted = pal ? VideoStandard::Pal : VideoStandard::Ntsc;
    if (!taken && wanted == written) {
        return wanted == current ? StandardStep::Keep : StandardStep::FollowSystem;
    }
    return wanted == current ? StandardStep::Keep : StandardStep::Pick;
}

}
