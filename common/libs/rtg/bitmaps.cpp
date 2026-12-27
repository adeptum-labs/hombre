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

#include "bitmaps.hpp"

#include "../graphics/graphics.hpp"

namespace hombre::rtg {

BitmapInfo describe_bitmap(const Graphics& graphics, native::Bus& b, u32 bitmap) {
    BitmapInfo info;
    info.deep = graphics.deep(bitmap);
    if (info.deep != nullptr) {
        info.width = info.deep->width;
        info.height = info.deep->height;
        info.bytes_per_row = info.deep->bytes_per_row;
    } else if (bitmap != 0) {
        info.bytes_per_row = b.r16(bitmap + ndk::bm_BytesPerRow);
        info.width = info.bytes_per_row * 8;
        info.height = b.r16(bitmap + ndk::bm_Rows);
        info.planes = b.r8(bitmap + ndk::bm_Depth);
        info.first_plane = b.r32(bitmap + ndk::bm_Planes);
    }
    return info;
}

const DeepBitmap* lock_bitmap(Graphics& graphics, native::Bus& b, u32 bitmap,
                              LockedPixels& pixels) {
    const DeepBitmap* deep = lock_deep_bitmap(graphics, bitmap) ? graphics.deep(bitmap) : nullptr;
    if (deep != nullptr) {
        pixels = locked_pixels(b, *deep);
    }
    return deep;
}

}
