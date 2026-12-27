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

#include "../native.hpp"
#include "array_format.hpp"
#include "pixel_access.hpp"

// What the libraries of graphics cards do with pixels, once for all of them: a
// library unpacks its registers, structures and tags, and shapes what it
// gives back. Where two libraries want something else of the same operation,
// their Rules say so.

namespace hombre {

class Graphics;

namespace rtg {

// Where the libraries differ.
struct Rules {
    Alpha alpha = Alpha::None;
    // Whether a RastPort without a layer may have as large a bitmap as a blit
    // takes, not only as large as other drawing does.
    bool large_bitmaps = false;
    // Whether a single pixel can be written on planes.
    bool writes_planar_pixel = false;
    // Whether reading a single pixel gives the pen where there are pens.
    bool reads_pens = false;
};

// A rectangle of a RastPort, whose corner may lie outside it.
struct Target {
    u32 rp = 0;
    i32 x = 0;
    i32 y = 0;
    u32 width = 0;
    u32 height = 0;
};

// Pixels in the program's memory from the one at (x, y) on.
struct PixelArray {
    u32 memory = 0;
    u32 bytes_per_row = 0;
    u32 x = 0;
    u32 y = 0;
    ArrayFormat format = ArrayFormat::None;
};

// The components of such pixels, apart or side by side, with distance bytes
// from one pixel to the next: red, green and blue.
struct ComponentArray {
    u32 data[3]{};
    u32 distance = 0;
    u32 bytes_per_row = 0;
    u32 x = 0;
    u32 y = 0;
};

// These draw what of the target lies inside the RastPort's clip and shows
// there, and give the number of pixels done. Nothing is done for an array
// without memory or a format the bitmap cannot take.
u32 write_array(Graphics& graphics, Bus& b, const Rules& rules, const PixelArray& from,
                const Target& to);
u32 read_array(Bus& b, const Rules& rules, const PixelArray& to, const Target& from);

// Writes the colours a table of 256 longwords has for the bytes of the array.
u32 write_indexed(Graphics& graphics, Bus& b, const Rules& rules, const PixelArray& from,
                  u32 table, const Target& to);

// Stretches width by height pixels from the array's start over the target.
u32 scale_array(Graphics& graphics, Bus& b, const Rules& rules, const PixelArray& from, u32 width,
                u32 height, const Target& to);

// Each component has as many bits, in the low end of its byte, as the bitmap
// has for it. Nothing is done where there are pens.
u32 write_components(Graphics& graphics, Bus& b, const Rules& rules, const ComponentArray& from,
                     const Target& to);
u32 read_components(Bus& b, const Rules& rules, const ComponentArray& to, const Target& from);

u32 fill(Graphics& graphics, Bus& b, const Rules& rules, const Target& area, u32 argb);
u32 invert(Graphics& graphics, Bus& b, const Rules& rules, const Target& area);

// Copies to the target the pixels of its RastPort from (x, y) on.
u32 move(Graphics& graphics, Bus& b, const Rules& rules, i32 x, i32 y, const Target& to);

// Copies the pixels of a bitmap from (x, y) on, but not those in the pen's
// colour. False when the bitmap or the RastPort cannot be drawn on.
bool copy_transparent(Graphics& graphics, Bus& b, const Rules& rules, u32 bitmap, i32 x, i32 y,
                      u32 pen, const Target& to);

// Sets the bits of the first plane of mask, a BitMap, where the target has the
// colour, and clears the others.
void extract_colour(Graphics& graphics, Bus& b, const Rules& rules, u32 rgb, u32 mask,
                    const Target& from);

void write_pixel(Graphics& graphics, Bus& b, const Rules& rules, u32 rp, i32 x, i32 y, u32 argb);
// All ones for a pixel that is not there.
u32 read_pixel(Bus& b, const Rules& rules, u32 rp, i32 x, i32 y);

}

}
