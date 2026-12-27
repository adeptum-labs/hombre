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

#include "native.hpp"
#include "raster.hpp"

// Pixels of a RastPort for the libraries whose calls name colours instead of
// pens: the area a rectangle covers inside the clip, a pixel by its colour or
// its pen, and the rows of an array in the program's memory.

namespace hombre::pixels {

using native::Bus;

namespace chunky = raster::chunky;

// Inclusive corners; empty when x0 is past x1.
struct Area {
    i32 x0 = 0;
    i32 y0 = 0;
    i32 x1 = -1;
    i32 y1 = -1;
};

// value - origin, well defined even when the two lie at opposite ends of
// the signed range.
inline u64 offset_of(i32 value, i32 origin) {
    return static_cast<u64>(static_cast<i64>(value) - origin);
}

// The part of [x, x + width) x [y, y + height) inside the RastPort's clip and
// its bitmap, in bitmap coordinates.
inline Area visible_area(const raster::RastPortView& v, i32 x, i32 y, u32 width, u32 height) {
    if (width == 0 || height == 0) {
        return Area{};
    }
    const i64 bitmap_width = raster::pixel_width(v.bitmap);
    const i64 bitmap_height = v.bitmap.rows;
    i64 left = x > v.clip.x0 ? x : v.clip.x0;
    i64 top = y > v.clip.y0 ? y : v.clip.y0;
    i64 right = static_cast<i64>(x) + width - 1;
    i64 bottom = static_cast<i64>(y) + height - 1;
    if (right > v.clip.x1) {
        right = v.clip.x1;
    }
    if (bottom > v.clip.y1) {
        bottom = v.clip.y1;
    }
    if (left < 0) {
        left = 0;
    }
    if (top < 0) {
        top = 0;
    }
    if (right >= bitmap_width) {
        right = bitmap_width - 1;
    }
    if (bottom >= bitmap_height) {
        bottom = bitmap_height - 1;
    }
    if (left > right || top > bottom) {
        return Area{};
    }
    return Area{static_cast<i32>(left), static_cast<i32>(top), static_cast<i32>(right),
                static_cast<i32>(bottom)};
}

inline bool inside(Bus& b, const raster::Bitmap& bitmap, const raster::Clip& clip, i32 x, i32 y) {
    return x >= 0 && y >= 0 && x < raster::pixel_width(bitmap) &&
           static_cast<u32>(y) < bitmap.rows && raster::in_clip(b, clip, x, y);
}

inline void put_xrgb(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y, u32 xrgb) {
    if (bitmap.deep) {
        chunky::write_value(b, bitmap, static_cast<u32>(x), static_cast<u32>(y),
                            chunky::rgb_value(bitmap, xrgb));
        return;
    }
    raster::write_pixel(b, bitmap, x, y,
                        chunky::nearest_pen(chunky::default_palette(),
                                            static_cast<u8>(xrgb >> 16),
                                            static_cast<u8>(xrgb >> 8),
                                            static_cast<u8>(xrgb)));
}

inline void copy_pixel(Bus& b, const raster::Bitmap& bitmap, i32 source_x, i32 source_y,
                       i32 dest_x, i32 dest_y) {
    if (bitmap.deep) {
        chunky::write_value(b, bitmap, static_cast<u32>(dest_x), static_cast<u32>(dest_y),
                            chunky::read_value(b, bitmap, static_cast<u32>(source_x),
                                               static_cast<u32>(source_y)));
        return;
    }
    raster::write_pixel(b, bitmap, dest_x, dest_y,
                        raster::read_pixel(b, bitmap, source_x, source_y));
}

struct Pixel {
    u32 value = 0;
    u32 pen = 0;
    u32 xrgb = 0;
};

inline Pixel read_pixel(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y, bool want_pen) {
    Pixel pixel;
    if (!bitmap.deep) {
        pixel.pen = raster::read_pixel(b, bitmap, x, y);
        pixel.xrgb = chunky::default_palette()[pixel.pen & 0xFF] & 0xFFFFFF;
        return pixel;
    }
    pixel.value = chunky::read_value(b, bitmap, static_cast<u32>(x), static_cast<u32>(y));
    pixel.xrgb = chunky::value_rgb(bitmap, pixel.value);
    if (want_pen) {
        pixel.pen = chunky::read_pen(b, bitmap, static_cast<u32>(x), static_cast<u32>(y));
    }
    return pixel;
}

inline u8* array_row(Bus& b, u32 base, u32 modulo, u64 y, u64 x_bytes, u64 bytes) {
    if (y > 0xFFFFFFFFu || x_bytes > 0xFFFFFFFFu || bytes > 0xFFFFFFFFu) {
        return nullptr;
    }
    const u64 offset = y * modulo;
    if (offset > 0xFFFFFFFFu) {
        return nullptr;
    }
    const u64 at = u64{base} + offset + x_bytes;
    if (at > 0xFFFFFFFFu) {
        return nullptr;
    }
    return b.bytes_at(static_cast<u32>(at), static_cast<u32>(bytes));
}

}
