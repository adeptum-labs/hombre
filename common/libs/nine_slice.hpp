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

#include "chrome_paint.hpp"

namespace hombre::chrome {

// A skin's indexed picture. Index 0 leaves the pixel untouched, 1 + n is
// the chrome pen kChromeBase + n of chrome_palette.hpp, and the next
// kCallerPens indexes name the pens the caller passes to paint_nine_slice;
// a caller pen of 0 leaves the pixel untouched.
constexpr u8 kCallerPen = static_cast<u8>(1 + kChromeCount);
constexpr u32 kCallerPens = 4;

// The chrome pen a picture role names.
constexpr u8 chrome_pen_of_role(u8 role) {
    return static_cast<u8>(kChromeBase + role - 1);
}

struct NineSlice {
    const u8* pixels;
    u16 width;
    u16 height;
    u8 left;
    u8 top;
    u8 right;
    u8 bottom;
    u16 min_width;
    u16 min_height;
    const NineSlice* small;
    u8 small_pen;  // the outline of the small shape; 0 when there is none
};

// Draws the picture over box: its slices are copied 1:1 and its middle is
// sampled nearest-neighbour. Below its minimum size the small shape is
// drawn instead.
void paint_nine_slice(const Surface&, const NineSlice&, const Rect&, const Look&, u8 caller_pen);
void paint_nine_slice(const Surface&, const NineSlice&, const Rect&, const Look&,
                      const u8 (&caller_pens)[kCallerPens]);

}
