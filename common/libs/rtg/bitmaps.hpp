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

#include "../graphics/deep_lock.hpp"
#include "../native.hpp"

// Bitmaps as a graphics card's library describes them to programs.

namespace hombre::rtg {

// The CyberGraphX number of the pixel format of deep bitmaps, which AllocBitMap
// takes too.
constexpr u32 pixfmt_number(PixFmt fmt) {
    return fmt == PixFmt::Lut8 ? 0 : fmt == PixFmt::Rgb16 ? 5 : 11;
}

// What the BitMap at an address is: of one the card draws in, deep says more;
// any other is planar, whatever its depth. Sizes are in pixels.
struct BitmapInfo {
    const DeepBitmap* deep = nullptr;
    u32 width = 0;
    u32 height = 0;
    u32 bytes_per_row = 0;
    // The planes of a planar bitmap, and where the first lies.
    u32 planes = 0;
    u32 first_plane = 0;
};

// All 0 for no bitmap.
BitmapInfo describe_bitmap(const Graphics& graphics, native::Bus& b, u32 bitmap);

// Locks a deep bitmap for the caller and tells where its pixels are; null for
// any other bitmap.
const DeepBitmap* lock_bitmap(Graphics& graphics, native::Bus& b, u32 bitmap,
                              LockedPixels& pixels);

}
