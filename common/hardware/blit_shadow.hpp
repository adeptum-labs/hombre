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

#include "blitter.hpp"

// Chip memory as the bitplane DMA sees it while the processor's blits run.
//
// Hombre does a processor's blit whole when BLTSIZE is written, up to
// kWriteBlitWords (blitter.hpp); the rows of a bigger one run on in memory a
// tick at a time. The chips write its destination a word at a time, one
// blit after the other, on the bus cycles the bitplane DMA and the memory
// refresh leave them, so a line the beam reaches meanwhile shows the words
// the blitter has not reached as they were. A game that redraws a buffer
// still on show below the beam counts on that: the blitter stays behind the
// beam.
//
// The shadow keeps the words each recorded blit overwrites as they were
// before it, and runs the blits one after the other in beam time as the
// fetches of the lines ask: each word of a blit takes its cycles, and a line
// leaves the blitter the colour clocks its bitplane fetch and the refresh do
// not take. The processor and the other DMA are left out. Beam time counts
// colour clocks from the frame's start, 227 a line, over the frames as one
// count.

namespace hombre {

inline constexpr u32 kBeamLineClocks = 227;

class BlitShadow {
public:
    // A blit the shadow keeps.
    struct Blit {
        BlitWrites writes;
        u64 start;
        // Where its words start in the buffer, and the cycles it has had.
        u32 at;
        u64 cycles;
        // The lowest and the highest address it writes.
        u32 low;
        u32 high;
    };

    // The words the shadow keeps the blits' words in, capacity of them, and
    // the room for most blits of them at once; without either it keeps
    // none.
    void set_buffer(u16* words, u32 capacity, Blit* blits, u32 most);

    // Forgets every blit: memory shows as it is.
    void clear();

    // A blit that writes writes, started at beam time start, over the chip
    // memory of size bytes from base, which still holds what the blit
    // overwrites. It runs after the blits recorded before; when there is no
    // room for it, the first of them ends at once. One that writes nothing,
    // whose rows overlap, or that the buffer cannot keep, is not kept: it
    // shows done at once.
    void record(const u8* base, u32 size, const BlitWrites& writes, u64 start);

    // Runs the blits on to beam time clock, through lines whose bitplane
    // fetch takes busy colour clocks each.
    void run_to(u64 clock, u32 busy);

    // Whether a blit still to write words writes any from low to high.
    bool touches(u32 low, u32 high) const;

    // The word at addr as the bitplane DMA reads it now, when a blit has yet
    // to write it: what memory held before the first blit still to write it.
    // False when memory holds it.
    bool unwritten(u32 addr, u16& out) const;

    // Whether a blit is still to write words.
    bool running() const { return count_ != 0; }

private:
    // The word of blit addr is, in the order it writes them; false when it
    // writes none at addr.
    static bool index_of(const Blit& blit, u32 addr, u32& out);
    void drop_first();

    u16* buffer_ = nullptr;
    u32 capacity_ = 0;
    // The blits, the first one running, in a ring from first_; the words
    // they keep in a ring from the first blit's at, used_ of them.
    Blit* blits_ = nullptr;
    u32 most_ = 0;
    u32 first_ = 0;
    u32 count_ = 0;
    u32 used_ = 0;
    // How far the blits have run.
    u64 clock_ = 0;
};
}
