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

#include "../../pixel_format.hpp"
#include "../../types.hpp"

// The pixel formats Picasso96 numbers, and colours in them. A colour is
// 0xAARRGGBB; formats without alpha give an opaque one.

namespace hombre::p96 {

constexpr u32 RGBFB_NONE = 0;
constexpr u32 RGBFB_CLUT = 1;
constexpr u32 RGBFB_R8G8B8 = 2;
constexpr u32 RGBFB_B8G8R8 = 3;
constexpr u32 RGBFB_R5G6B5PC = 4;
constexpr u32 RGBFB_R5G5B5PC = 5;
constexpr u32 RGBFB_A8R8G8B8 = 6;
constexpr u32 RGBFB_A8B8G8R8 = 7;
constexpr u32 RGBFB_R8G8B8A8 = 8;
constexpr u32 RGBFB_B8G8R8A8 = 9;
constexpr u32 RGBFB_R5G6B5 = 10;
constexpr u32 RGBFB_R5G5B5 = 11;
constexpr u32 RGBFB_B5G6R5PC = 12;
constexpr u32 RGBFB_B5G5R5PC = 13;

// The formats of the bitmaps Hombre has.
constexpr u32 kBitmapFormats = 1u << RGBFB_CLUT | 1u << RGBFB_R5G6B5 | 1u << RGBFB_A8R8G8B8;

constexpr u32 rgb_format(PixFmt fmt) {
    return fmt == PixFmt::Lut8    ? RGBFB_CLUT
           : fmt == PixFmt::Rgb16 ? RGBFB_R5G6B5
                                  : RGBFB_A8R8G8B8;
}

constexpr bool has_bitmaps(u32 format) {
    return format < 32 && (kBitmapFormats >> format & 1) != 0;
}

// The bytes of a pixel in an array, 0 for the planar and the YUV formats,
// which no array here has.
constexpr u32 format_bytes(u32 format) {
    switch (format) {
    case RGBFB_CLUT:
        return 1;
    case RGBFB_R5G6B5PC:
    case RGBFB_R5G5B5PC:
    case RGBFB_R5G6B5:
    case RGBFB_R5G5B5:
    case RGBFB_B5G6R5PC:
    case RGBFB_B5G5R5PC:
        return 2;
    case RGBFB_R8G8B8:
    case RGBFB_B8G8R8:
        return 3;
    case RGBFB_A8R8G8B8:
    case RGBFB_A8B8G8R8:
    case RGBFB_R8G8B8A8:
    case RGBFB_B8G8R8A8:
        return 4;
    default:
        return 0;
    }
}

constexpr u32 swap_bytes(u32 value) { return (value & 0xFF) << 8 | (value >> 8 & 0xFF); }

// Red and blue in each other's place.
constexpr u32 swap_red_blue(u32 argb) {
    return (argb & 0xFF00FF00) | (argb & 0xFF) << 16 | (argb >> 16 & 0xFF);
}

// Three components of five bits, or five, six and five.
constexpr u32 pack16(u32 argb, bool six) {
    const u32 r = argb >> 19 & 0x1F;
    const u32 g = argb >> (six ? 10 : 11) & (six ? 0x3F : 0x1F);
    const u32 b = argb >> 3 & 0x1F;
    return six ? r << 11 | g << 5 | b : r << 10 | g << 5 | b;
}

constexpr u32 unpack16(u32 value, bool six) {
    const u32 r = value >> (six ? 11 : 10) & 0x1F;
    const u32 g = value >> 5 & (six ? 0x3F : 0x1F);
    const u32 b = value & 0x1F;
    return 0xFF000000 | (r << 3 | r >> 2) << 16 |
           (six ? g << 2 | g >> 4 : g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
}

// The value of a colour in the format, as the 68000 reads a pixel of it from
// memory: in its low bits, three bytes for the 24-bit formats. A pen for
// CLUT; 0 for a format without a value.
constexpr u32 encode(u32 format, u32 argb) {
    switch (format) {
    case RGBFB_CLUT:
        return argb & 0xFF;
    case RGBFB_R8G8B8:
        return argb & 0xFFFFFF;
    case RGBFB_B8G8R8:
        return swap_red_blue(argb) & 0xFFFFFF;
    case RGBFB_A8R8G8B8:
        return argb;
    case RGBFB_A8B8G8R8:
        return swap_red_blue(argb);
    case RGBFB_R8G8B8A8:
        return argb << 8 | argb >> 24;
    case RGBFB_B8G8R8A8:
        return swap_red_blue(argb) << 8 | argb >> 24;
    case RGBFB_R5G6B5:
        return pack16(argb, true);
    case RGBFB_R5G5B5:
        return pack16(argb, false);
    case RGBFB_R5G6B5PC:
        return swap_bytes(pack16(argb, true));
    case RGBFB_R5G5B5PC:
        return swap_bytes(pack16(argb, false));
    case RGBFB_B5G6R5PC:
        return swap_bytes(pack16(swap_red_blue(argb), true));
    case RGBFB_B5G5R5PC:
        return swap_bytes(pack16(swap_red_blue(argb), false));
    default:
        return 0;
    }
}

// The colour of a value of the format; the pen itself for CLUT.
constexpr u32 decode(u32 format, u32 value) {
    switch (format) {
    case RGBFB_CLUT:
        return value & 0xFF;
    case RGBFB_R8G8B8:
        return 0xFF000000 | value;
    case RGBFB_B8G8R8:
        return 0xFF000000 | swap_red_blue(value);
    case RGBFB_A8R8G8B8:
        return value;
    case RGBFB_A8B8G8R8:
        return swap_red_blue(value);
    case RGBFB_R8G8B8A8:
        return value >> 8 | value << 24;
    case RGBFB_B8G8R8A8:
        return swap_red_blue(value >> 8 | value << 24);
    case RGBFB_R5G6B5:
        return unpack16(value, true);
    case RGBFB_R5G5B5:
        return unpack16(value, false);
    case RGBFB_R5G6B5PC:
        return unpack16(swap_bytes(value), true);
    case RGBFB_R5G5B5PC:
        return unpack16(swap_bytes(value), false);
    case RGBFB_B5G6R5PC:
        return swap_red_blue(unpack16(swap_bytes(value), true));
    case RGBFB_B5G5R5PC:
        return swap_red_blue(unpack16(swap_bytes(value), false));
    default:
        return 0;
    }
}

// A pixel of bytes bytes in an array.
inline u32 load(const u8* at, u32 bytes) {
    u32 value = 0;
    for (u32 i = 0; i < bytes; ++i) {
        value = value << 8 | at[i];
    }
    return value;
}

inline void store(u8* at, u32 bytes, u32 value) {
    for (u32 i = bytes; i != 0; --i) {
        at[i - 1] = static_cast<u8>(value);
        value >>= 8;
    }
}

}
