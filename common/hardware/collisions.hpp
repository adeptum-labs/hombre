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
#include "custom_chips.hpp"
#include "sprites.hpp"

// The collision detection of OCS, ECS and AGA: the bits of CLXDAT that the
// lines of a frame set as the beam passes them, under CLXCON and CLXCON2 as
// they stand then.
//
// Sprites count in four groups: sprite 0 with sprite 1, 2 with 3, 4 with 5
// and 6 with 7. A group holds the pixels of its even sprite whose two bits
// are not both 0, and those of its odd sprite too when CLXCON's ENSP bit of
// that sprite is set, attached or not. The odd planes, 1, 3 and 5, match
// where every one of them that CLXCON's ENBP bits enable has the value its
// MVBP bit gives, the even planes, 2, 4 and 6, alike; a plane the line does
// not fetch is 0, and a set without an enabled plane matches everywhere.
// Single and dual playfields, low and high resolution count alike, a sprite's
// low resolution pixel over both of its high resolution columns. CLXDAT
// collects, until it is read:
//   bit 0       the odd planes match where the even planes do;
//   bits 1 to 4 group 0 to 3 has a pixel where the odd planes match;
//   bits 5 to 8 group 0 to 3 has a pixel where the even planes match;
//   bits 9 to 14 two groups have pixels at one place: 0 and 1, 0 and 2,
//               0 and 3, 1 and 2, 1 and 3, 2 and 3.
// With no plane enabled at all, bits 0 to 8 are all set, sprites or not, as
// the manual's "a bitplane collision will always be detected" reads.
// Bit 15 is not used and reads 1.
//
// Where: only on lines whose bitplanes are shown, inside the display
// window, and from the line's first fetched pixel on; the playfield bits
// besides only up to the end of the data the line fetched, delays included.
// Nothing collides in the border, nor on lines without planes, as FS-UAE
// shows; the manual does not say.
//
// Under AGA CLXCON2's ENBP7 and ENBP8 (bits 6 and 7) and MVBP7 and MVBP8
// (bits 0 and 1) add planes 7 and 8: plane 7 to the odd set, plane 8 to the
// even set. A CLXCON write clears CLXCON2. Sprites collide over their whole
// width. A high resolution sprite pixel covers one position, and two super
// high resolution sprite pixels share one. SH1 moves a sprite by one position
// and SH0 is not seen.

namespace hombre {

// The CLXDAT bits line sets with planes and sprites under clxcon and
// clxcon2. Bits in known are taken to be found already: work that finds only
// them is skipped, and they may or may not come back.
u16 line_collisions(const BitplaneLine& planes, const SpriteLine& sprites, u16 clxcon,
                    u16 known = 0, u16 clxcon2 = 0);

// The lines of a frame whose collisions went to CLXDAT, from its first on.
// Run under the lock that the processor reading CLXDAT holds, so that the
// bits it takes as known are not cleared meanwhile.
class FrameCollisions {
public:
    // A new frame, none of whose lines collided yet.
    void restart() { lines_ = 0; }
    // Adds the collisions of the lines from the last one taken up to last
    // to chips' CLXDAT, once a program reads it; until then nothing, and the
    // lines wait.
    void run_to(const BitplaneLine* planes, const SpriteLine* sprites, u32 last,
                CustomChips& chips);
    u32 lines() const { return lines_; }

private:
    u32 lines_ = 0;
};

}
