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
// colour clock. The chips answer as OCS, ECS or AGA, and Hombre's chips
// answer as AGA, as the machine was set up (CustomChips::set_chipset).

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

// The chip sets the machine can have. ECS is 0, so that chips held in
// zeroed memory start as the ECS ones the machine always had.
enum class Chipset : u8 {
    Ecs = 0,
    Ocs = 1,
    Aga = 2,
    // Hombre's chips: AGA to every program, with what Hombre adds on top.
    Hombre = 3,
};

// The chip sets in the order each adds to the one before: OCS, ECS, AGA,
// Hombre. A machine has every feature of the levels below its own.
constexpr u32 chipset_level(Chipset chipset) {
    switch (chipset) {
    case Chipset::Ocs:
        return 0;
    case Chipset::Ecs:
        return 1;
    case Chipset::Aga:
        return 2;
    case Chipset::Hombre:
        return 3;
    }
    return 1;
}
constexpr bool chipset_at_least(Chipset chips, Chipset level) {
    return chipset_level(chips) >= chipset_level(level);
}

// The Agnus or Alice in VPOSR bits 14 to 8 (HRM App. C p. 299; AGA
// specification, VPOSR): an original Agnus, 8367 PAL or 8361 NTSC, is 0x00
// or 0x10; an ECS 8372 0x20 or 0x30; Alice, revisions 3 and 4, 0x23 or 0x33.
constexpr u16 agnus_id_of(Chipset chipset, VideoStandard standard) {
    const bool pal = standard == VideoStandard::Pal;
    if (chipset_at_least(chipset, Chipset::Aga)) {
        return pal ? 0x23 : 0x33;
    }
    if (chipset_at_least(chipset, Chipset::Ecs)) {
        return timing_of(standard).agnus_id;
    }
    return pal ? 0x00 : 0x10;
}

// DENISEID (HRM App. C p. 299; AGA specification, LISAID): the ECS Denise
// reads 0xFC and Lisa 0xF8, whose low bits 1 and 2 are low for the ECS and
// AGA features. The original Denise has no register there; a read gets
// 0xFFFF, which has neither.
constexpr u16 denise_id_of(Chipset chipset) {
    if (chipset_at_least(chipset, Chipset::Aga)) {
        return 0x00F8;
    }
    if (chipset_at_least(chipset, Chipset::Ecs)) {
        return 0x00FC;
    }
    return 0xFFFF;
}

// GfxBase ChipRevBits0 for the chips: GFXF_HR_AGNUS and GFXF_HR_DENISE for
// ECS, with GFXF_AA_ALICE and GFXF_AA_LISA for AGA.
constexpr u8 chip_rev_bits(Chipset chipset) {
    if (chipset_at_least(chipset, Chipset::Aga)) {
        return 0xF;
    }
    if (chipset_at_least(chipset, Chipset::Ecs)) {
        return 0x3;
    }
    return 0x0;
}

// GfxBase MemType for ChipRevBits0: BANDWIDTH_4X, a 32-bit bus with double
// CAS cycles, with GFXF_AA_ALICE; BANDWIDTH_1X otherwise.
constexpr u8 chip_memory_type(u8 chip_rev_bits) {
    return (chip_rev_bits & 0x4) != 0 ? 3 : 0;
}

// The BPLCON0 bits an original Agnus and Denise have: 15 to 8, and LPEN,
// LACE and ERSY in 3 to 1 (HRM App. A p. 271, App. C p. 300). ECSENA,
// SHRES and UHRES came with ECS, BPU3 and BYPASS with AGA.
inline constexpr u16 kOcsBplcon0Mask = 0xFF0E;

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

// The line DIWSTOP's window stops before: bits 15 to 8, plus 0x100 when bit
// 15 is clear, V8 the complement of V7 (HRM, DIWSTOP).
constexpr u32 window_stop_line(u16 diwstop) {
    return (diwstop >> 8) + ((diwstop & 0x8000) != 0 ? 0 : 0x100);
}

// What a program's display window does to the machine's standard while the
// program has the copper.
enum class WindowStep : u8 {
    Bit,      // BEAMCON0's bit or the system decides, as program_standard_step says
    Keep,     // the window made the machine PAL and it stays so
    PickPal,  // the window makes an NTSC machine PAL
};

// A program that has the copper and has not picked a standard with BEAMCON0
// asks for PAL with a display window that stops below the last line of an
// NTSC frame, the only way a program of the OCS years had of saying it was
// made for PAL; once the window made the machine PAL it stays PAL while the
// program has the copper, whatever window it opens next, as a PAL Amiga
// would, until the program writes the bit itself (bit_changed). window_took
// says the window already made the machine PAL.
constexpr WindowStep program_window_step(u16 diwstop, bool bit_changed, bool window_took,
                                         VideoStandard current) {
    if (bit_changed) {
        return WindowStep::Bit;
    }
    if (window_took) {
        return WindowStep::Keep;
    }
    if (current == VideoStandard::Ntsc &&
        window_stop_line(diwstop) > kNtscTiming.lines_per_frame) {
        return WindowStep::PickPal;
    }
    return WindowStep::Bit;
}

}
