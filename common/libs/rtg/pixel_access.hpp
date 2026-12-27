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
#include "../raster.hpp"

// Pixels of a RastPort by their colours: the area a rectangle covers inside
// the clip, what a bitmap stores for a colour, and the rows of an array in the
// program's memory.

namespace hombre::rtg {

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

// Whether a colour written to a bitmap with alpha brings its own, and one read
// tells it: without, pixels are written opaque and the alpha read is 0.
enum class Alpha : u8 { None, Kept };

// Whether the pixels are colours, not pens.
inline bool has_colours(const raster::Bitmap& bitmap) {
    return bitmap.deep && bitmap.fmt != PixFmt::Lut8;
}

inline const u32* pens_of(const raster::Bitmap& bitmap) {
    return bitmap.deep ? chunky::palette_of(bitmap) : chunky::default_palette();
}

// What a pixel of the bitmap holds: the value in a deep one's memory, the pen
// on planes.

// The pen nearest to a colour.
[[gnu::noinline]] inline u32 nearest_pen(const raster::Bitmap& bitmap, u32 rgb) {
    return chunky::nearest_pen(pens_of(bitmap), static_cast<u8>(rgb >> 16),
                               static_cast<u8>(rgb >> 8), static_cast<u8>(rgb));
}

// The value of a colour on bitmaps of the format, one with colours.
template <PixFmt kFmt>
u32 value_of(u32 argb, Alpha alpha) {
    if constexpr (kFmt == PixFmt::Argb32) {
        return alpha == Alpha::Kept ? argb : 0xFF000000 | argb;
    }
    return encode_rgb(kFmt, static_cast<u8>(argb >> 16), static_cast<u8>(argb >> 8),
                      static_cast<u8>(argb));
}

// That of a colour, the nearest pen where there are pens.
inline u32 stored_colour(const raster::Bitmap& bitmap, u32 argb, Alpha alpha) {
    if (!has_colours(bitmap)) {
        return nearest_pen(bitmap, argb);
    }
    return bitmap.fmt == PixFmt::Rgb16 ? value_of<PixFmt::Rgb16>(argb, alpha)
                                       : value_of<PixFmt::Argb32>(argb, alpha);
}

inline u32 stored_pen(const raster::Bitmap& bitmap, u32 pen) {
    return has_colours(bitmap) ? chunky::pen_value(bitmap, pen) : pen & 0xFF;
}

// The colour of a value on bitmaps of the format, opaque unless they have
// alpha.
template <PixFmt kFmt>
u32 colour_of_value(u32 value) {
    if constexpr (kFmt == PixFmt::Argb32) {
        return value;
    }
    u8 r = 0, g = 0, b = 0;
    decode_rgb(kFmt, value, r, g, b);
    return 0xFF000000 | u32{r} << 16 | u32{g} << 8 | b;
}

// The colour of what a pixel holds.
inline u32 colour_of(const raster::Bitmap& bitmap, u32 stored) {
    if (!has_colours(bitmap)) {
        return 0xFF000000 | (pens_of(bitmap)[stored & 0xFF] & 0xFFFFFF);
    }
    return bitmap.fmt == PixFmt::Rgb16 ? colour_of_value<PixFmt::Rgb16>(stored)
                                       : colour_of_value<PixFmt::Argb32>(stored);
}

// The pen of what a pixel holds, the nearest one to a colour.
inline u32 pen_of(const raster::Bitmap& bitmap, u32 stored) {
    return has_colours(bitmap) ? nearest_pen(bitmap, colour_of(bitmap, stored)) : stored;
}

inline u32 stored_at(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y) {
    return bitmap.deep ? chunky::read_value(b, bitmap, static_cast<u32>(x), static_cast<u32>(y))
                       : raster::read_pixel(b, bitmap, x, y);
}

inline void store_at(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y, u32 stored) {
    if (bitmap.deep) {
        chunky::write_value(b, bitmap, static_cast<u32>(x), static_cast<u32>(y), stored);
    } else {
        raster::write_pixel(b, bitmap, x, y, stored);
    }
}

// Loops over a row of a deep bitmap of one format.
template <PixFmt kFmt, typename Stored>
void store_values(u8* to, u32 count, Stored stored) {
    for (u32 i = 0; i < count; ++i, to += bytes_per_pixel(kFmt)) {
        store_pixel(kFmt, to, stored(i));
    }
}

template <PixFmt kFmt, typename Take>
void load_values(const u8* from, u32 count, Take take) {
    for (u32 i = 0; i < count; ++i, from += bytes_per_pixel(kFmt)) {
        take(i, load_pixel(kFmt, from));
    }
}

// Stores stored(i) in count pixels of a row from (x, y).
template <typename Stored>
void write_run(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y, u32 count, Stored stored) {
    if (!bitmap.deep) {
        for (u32 i = 0; i < count; ++i) {
            raster::write_pixel(b, bitmap, x + static_cast<i32>(i), y, stored(i));
        }
        return;
    }
    u8* to = chunky::row(b, bitmap, static_cast<u32>(x), static_cast<u32>(y), count);
    if (to == nullptr) {
        return;
    }
    switch (bitmap.fmt) {
    case PixFmt::Lut8:
        return store_values<PixFmt::Lut8>(to, count, stored);
    case PixFmt::Rgb16:
        return store_values<PixFmt::Rgb16>(to, count, stored);
    case PixFmt::Argb32:
        return store_values<PixFmt::Argb32>(to, count, stored);
    }
}

// Gives take(i, stored) what count pixels of a row from (x, y) hold.
template <typename Take>
void read_run(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y, u32 count, Take take) {
    if (!bitmap.deep) {
        for (u32 i = 0; i < count; ++i) {
            take(i, raster::read_pixel(b, bitmap, x + static_cast<i32>(i), y));
        }
        return;
    }
    const u8* from = chunky::row(b, bitmap, static_cast<u32>(x), static_cast<u32>(y), count);
    if (from == nullptr) {
        return;
    }
    switch (bitmap.fmt) {
    case PixFmt::Lut8:
        return load_values<PixFmt::Lut8>(from, count, take);
    case PixFmt::Rgb16:
        return load_values<PixFmt::Rgb16>(from, count, take);
    case PixFmt::Argb32:
        return load_values<PixFmt::Argb32>(from, count, take);
    }
}

// The same with colours: colour(i) for a pixel to write, take(i, argb) for one
// that was read.
template <typename Colour>
void write_colours(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y, u32 count, Alpha alpha,
                   Colour colour) {
    if (!has_colours(bitmap)) {
        write_run(b, bitmap, x, y, count, [&](u32 i) { return nearest_pen(bitmap, colour(i)); });
        return;
    }
    u8* to = chunky::row(b, bitmap, static_cast<u32>(x), static_cast<u32>(y), count);
    if (to == nullptr) {
        return;
    }
    if (bitmap.fmt == PixFmt::Rgb16) {
        store_values<PixFmt::Rgb16>(to, count, [colour, alpha](u32 i) {
            return value_of<PixFmt::Rgb16>(colour(i), alpha);
        });
    } else {
        store_values<PixFmt::Argb32>(to, count, [colour, alpha](u32 i) {
            return value_of<PixFmt::Argb32>(colour(i), alpha);
        });
    }
}

template <typename Take>
void read_colours(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y, u32 count, Alpha alpha,
                  Take take) {
    const u32 kept = alpha == Alpha::Kept ? 0xFFFFFFFF : 0x00FFFFFF;
    if (!has_colours(bitmap)) {
        read_run(b, bitmap, x, y, count,
                 [&](u32 i, u32 pen) { take(i, colour_of(bitmap, pen) & kept); });
        return;
    }
    const u8* from = chunky::row(b, bitmap, static_cast<u32>(x), static_cast<u32>(y), count);
    if (from == nullptr) {
        return;
    }
    if (bitmap.fmt == PixFmt::Rgb16) {
        load_values<PixFmt::Rgb16>(from, count, [take, kept](u32 i, u32 value) {
            take(i, colour_of_value<PixFmt::Rgb16>(value) & kept);
        });
    } else {
        load_values<PixFmt::Argb32>(from, count, [take, kept](u32 i, u32 value) {
            take(i, colour_of_value<PixFmt::Argb32>(value) & kept);
        });
    }
}

// bytes bytes of row y of an array, x_bytes into it; null when they are not all
// in guest memory.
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
