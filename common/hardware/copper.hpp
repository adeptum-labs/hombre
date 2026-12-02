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

#include "bitplanes.hpp"
#include "chipset.hpp"
#include "custom_chips.hpp"

// The copper, run for a whole frame at a time. A frame starts at COP1LC, as
// the chip restarts there at every vertical blank, and the copper's MOVEs
// write the registers the processor writes, so a colour the frame ends with
// is the one the next frame starts with. A strobe of COPJMP1 or COPJMP2 by
// the processor restarts the copper within the frame it lands in, which a
// copper run once a frame cannot place: it changes nothing that lasts.
//
// The beam moves on 4 colour clocks for every instruction and on to the
// place a WAIT names, so a list that loops for ever ends with the frame;
// a cap on the instructions bounds it besides. A fetch outside chip memory,
// or from the hardware's addresses within it, stops the copper for the
// frame, as does a MOVE to a register it may not write.
//
// What the frame shows is, for each line, the background colour, COLOR00,
// as segments of the line, and over it the bitplanes the line fetches, in
// the colours set when its fetch starts (bitplanes.hpp). The bitplane DMA
// moves the plane pointers on line by line as on the chips, so a list
// that does not load them again goes on where the last frame stopped.
// Sprites are not shown.

namespace hombre {

inline constexpr u32 kCopperMaxInstructions = 16384;
inline constexpr u32 kCopperMaxSegments = 16;
inline constexpr u32 kCopperMaxLines = 313;

// Chip memory from address 0, size bytes of it, as the copper fetches it.
// Another processor may change it meanwhile: each word is one load.
struct CopperMemory {
    const u8* base;
    u32 size;

    bool read_word(u32 addr, u16& out) const;
};

// The colour from colour clock hpos of its line on.
struct CopperSegment {
    u8 hpos;
    u16 rgb;

    bool operator==(const CopperSegment&) const = default;
};

// A line's segments, in order; the first starts at colour clock 0. A line
// with more changes than it keeps has its last change in its last segment.
struct CopperLine {
    u32 count;
    CopperSegment segments[kCopperMaxSegments];

    u16 colour_at(u32 hpos) const;
    bool operator==(const CopperLine& other) const;
};

struct CopperFrame {
    u32 lines;
    u32 instructions;
    CopperLine line[kCopperMaxLines];
    BitplaneLine bitplanes[kCopperMaxLines];
};

// Runs the list at COP1LC for one frame of timing, which out receives, as
// the video frame numbered frame. The registers it writes are the only other
// effect. Copper DMA must be on.
void run_copper_frame(const CopperMemory& memory, CustomChips& chips,
                      const StandardTiming& timing, CopperFrame& out, u64 frame = 0);

// The part of the beam the chip set's display shows: the lines of a normal
// display of the standard, from line 0x2C, and 320 low resolution pixels
// from DIWSTRT's usual 0x81.
inline constexpr u32 kWindowWidth = 320;

struct DisplayWindow {
    u32 first_line;
    u32 height;
};

DisplayWindow display_window(VideoStandard standard);

// The 0xRRGGBB colours of the kWindowWidth pixels a line shows: its
// background and its bitplanes.
void window_row(const CopperLine& line, const BitplaneLine& planes, u32* rgb);

// The window's lines as last drawn, to tell which a new frame changes.
class WindowTracker {
public:
    static constexpr u32 kMaxRows = 256;

    // Everything is to be drawn again.
    void invalidate();

    // Whether row now shows something else than line and planes, which it
    // then shows. A row past kMaxRows always has.
    bool changed(u32 row, const CopperLine& line, const BitplaneLine& planes);

private:
    CopperLine rows_[kMaxRows]{};
    BitplaneLine planes_[kMaxRows]{};
    bool known_[kMaxRows]{};
};

}
