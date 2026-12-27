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

// The formats of pixels in a program's arrays, for the libraries of graphics
// cards: one table with the layout of each and the numbers cybergraphics
// (RECTFMT_) and Picasso96API (RGBFB_) know it by, and colours in them. A
// colour is 0xAARRGGBB; formats without alpha give an opaque one.

namespace hombre::rtg {

enum class ArrayFormat : u8 {
    None,
    Clut,
    R8G8B8,
    B8G8R8,
    R5G6B5PC,
    R5G5B5PC,
    A8R8G8B8,
    A8B8G8R8,
    R8G8B8A8,
    B8G8R8A8,
    R5G6B5,
    R5G5B5,
    B5G6R5PC,
    B5G5R5PC,
    Grey8,
    // That of the bitmap the array goes to or comes from, alpha included.
    OfBitmap,
};

enum class PixelKind : u8 { None, Pen, Grey, Colour };

// Where a component lies in a pixel's value; no bits when it has none.
struct Component {
    u8 shift = 0;
    u8 bits = 0;
};

// A library's number for a format it does not have.
constexpr u32 kNoNumber = 0xFFFFFFFF;

struct ArrayFormatInfo {
    ArrayFormat format;
    u32 rgbfb;
    u32 rectfmt;
    PixelKind kind = PixelKind::None;
    // Bytes of a pixel; the PC formats have them the other way round.
    u8 bytes = 0;
    bool swapped = false;
    Component red{}, green{}, blue{}, alpha{};
};

// In the order of ArrayFormat.
constexpr ArrayFormatInfo kArrayFormats[] = {
    {ArrayFormat::None, 0, kNoNumber},
    {ArrayFormat::Clut, 1, 3, PixelKind::Pen, 1},
    {ArrayFormat::R8G8B8, 2, 0, PixelKind::Colour, 3, false, {16, 8}, {8, 8}, {0, 8}},
    {ArrayFormat::B8G8R8, 3, kNoNumber, PixelKind::Colour, 3, false, {0, 8}, {8, 8}, {16, 8}},
    {ArrayFormat::R5G6B5PC, 4, kNoNumber, PixelKind::Colour, 2, true, {11, 5}, {5, 6}, {0, 5}},
    {ArrayFormat::R5G5B5PC, 5, kNoNumber, PixelKind::Colour, 2, true, {10, 5}, {5, 5}, {0, 5}},
    {ArrayFormat::A8R8G8B8, 6, 2, PixelKind::Colour, 4, false, {16, 8}, {8, 8}, {0, 8}, {24, 8}},
    {ArrayFormat::A8B8G8R8, 7, kNoNumber, PixelKind::Colour, 4, false, {0, 8}, {8, 8}, {16, 8},
     {24, 8}},
    {ArrayFormat::R8G8B8A8, 8, 1, PixelKind::Colour, 4, false, {24, 8}, {16, 8}, {8, 8}, {0, 8}},
    {ArrayFormat::B8G8R8A8, 9, kNoNumber, PixelKind::Colour, 4, false, {8, 8}, {16, 8}, {24, 8},
     {0, 8}},
    {ArrayFormat::R5G6B5, 10, kNoNumber, PixelKind::Colour, 2, false, {11, 5}, {5, 6}, {0, 5}},
    {ArrayFormat::R5G5B5, 11, kNoNumber, PixelKind::Colour, 2, false, {10, 5}, {5, 5}, {0, 5}},
    {ArrayFormat::B5G6R5PC, 12, kNoNumber, PixelKind::Colour, 2, true, {0, 5}, {5, 6}, {11, 5}},
    {ArrayFormat::B5G5R5PC, 13, kNoNumber, PixelKind::Colour, 2, true, {0, 5}, {5, 5}, {10, 5}},
    {ArrayFormat::Grey8, kNoNumber, 4, PixelKind::Grey, 1},
    {ArrayFormat::OfBitmap, kNoNumber, 5},
};
constexpr u32 kArrayFormatCount = sizeof kArrayFormats / sizeof kArrayFormats[0];

constexpr const ArrayFormatInfo& info_of(ArrayFormat format) {
    return kArrayFormats[static_cast<u32>(format)];
}

static_assert([] {
    for (u32 i = 0; i < kArrayFormatCount; ++i) {
        if (kArrayFormats[i].format != static_cast<ArrayFormat>(i)) {
            return false;
        }
    }
    return true;
}());

// The format a library has under a number, None when it has none there.
constexpr ArrayFormat from_rgbfb(u32 number) {
    for (const ArrayFormatInfo& info : kArrayFormats) {
        if (info.rgbfb == number && number != kNoNumber) {
            return info.format;
        }
    }
    return ArrayFormat::None;
}

constexpr ArrayFormat from_rectfmt(u32 number) {
    for (const ArrayFormatInfo& info : kArrayFormats) {
        if (info.rectfmt == number && number != kNoNumber) {
            return info.format;
        }
    }
    return ArrayFormat::None;
}

// Calls work(tag) with the format as tag.value, a constant, so that a loop over
// pixels is made for each format instead of looking at it for every one.
template <ArrayFormat kFormat>
struct FormatTag {
    static constexpr ArrayFormat value = kFormat;
};

template <u32 kFirst = 0, typename Work>
inline void with_format(ArrayFormat format, Work work) {
    if constexpr (kFirst < kArrayFormatCount) {
        if (static_cast<u32>(format) == kFirst) {
            work(FormatTag<static_cast<ArrayFormat>(kFirst)>{});
        } else {
            with_format<kFirst + 1>(format, work);
        }
    }
}

// The format of the pixels of a deep bitmap.
constexpr ArrayFormat array_format(PixFmt fmt) {
    return fmt == PixFmt::Lut8    ? ArrayFormat::Clut
           : fmt == PixFmt::Rgb16 ? ArrayFormat::R5G6B5
                                  : ArrayFormat::A8R8G8B8;
}

// Finds the deep bitmaps whose pixels have the format; false when none do.
constexpr bool bitmap_format(ArrayFormat format, PixFmt& fmt) {
    for (const PixFmt has : {PixFmt::Lut8, PixFmt::Rgb16, PixFmt::Argb32}) {
        if (array_format(has) == format) {
            fmt = has;
            return true;
        }
    }
    return false;
}

constexpr u32 swap_bytes(u32 value) { return (value & 0xFF) << 8 | (value >> 8 & 0xFF); }

// The bits of a component, at the low end, and such bits in its place.
constexpr u32 taken(Component at, u32 value) { return value >> at.shift & ((1u << at.bits) - 1); }
constexpr u32 placed(Component at, u32 bits) { return (bits & ((1u << at.bits) - 1)) << at.shift; }

// A component as eight bits, its top ones repeated below when it has fewer.
constexpr u32 widened(Component at, u32 value) {
    const u32 v = taken(at, value);
    return v << (8 - at.bits) | v >> (2 * at.bits - 8);
}

constexpr u32 narrowed(Component at, u32 eight_bits) {
    return (eight_bits & 0xFF) >> (8 - at.bits) << at.shift;
}

// The value of a colour in the format, as the 68000 reads a pixel of it from
// memory, in its low bits. A pen for CLUT, the mean of the components for a
// grey; 0 for a format without a value. Inline, as decode is, so that nothing
// of a constant format is looked up for each pixel.
[[gnu::always_inline]] constexpr u32 encode(const ArrayFormatInfo& format, u32 argb) {
    switch (format.kind) {
    case PixelKind::Pen:
        return argb & 0xFF;
    case PixelKind::Grey:
        return ((argb >> 16 & 0xFF) + (argb >> 8 & 0xFF) + (argb & 0xFF)) / 3;
    case PixelKind::Colour: {
        const u32 value = narrowed(format.red, argb >> 16) | narrowed(format.green, argb >> 8) |
                          narrowed(format.blue, argb) |
                          (format.alpha.bits != 0 ? narrowed(format.alpha, argb >> 24) : 0);
        return format.swapped ? swap_bytes(value) : value;
    }
    case PixelKind::None:
        break;
    }
    return 0;
}

// The colour of a value of the format; the pen itself for CLUT.
[[gnu::always_inline]] constexpr u32 decode(const ArrayFormatInfo& format, u32 value) {
    switch (format.kind) {
    case PixelKind::Pen:
        return value & 0xFF;
    case PixelKind::Grey:
        return 0xFF000000 | (value & 0xFF) * 0x010101u;
    case PixelKind::Colour: {
        const u32 v = format.swapped ? swap_bytes(value) : value;
        return (format.alpha.bits != 0 ? widened(format.alpha, v) : 0xFFu) << 24 |
               widened(format.red, v) << 16 | widened(format.green, v) << 8 |
               widened(format.blue, v);
    }
    case PixelKind::None:
        break;
    }
    return 0;
}

// A pixel of bytes bytes in an array, up to 4.
inline u32 load(const u8* at, u32 bytes) {
    switch (bytes) {
    case 1:
        return at[0];
    case 2:
        return u32{at[0]} << 8 | at[1];
    case 3:
        return u32{at[0]} << 16 | u32{at[1]} << 8 | at[2];
    case 4:
        return u32{at[0]} << 24 | u32{at[1]} << 16 | u32{at[2]} << 8 | at[3];
    default:
        return 0;
    }
}

inline void store(u8* at, u32 bytes, u32 value) {
    switch (bytes) {
    case 4:
        *at++ = static_cast<u8>(value >> 24);
        [[fallthrough]];
    case 3:
        *at++ = static_cast<u8>(value >> 16);
        [[fallthrough]];
    case 2:
        *at++ = static_cast<u8>(value >> 8);
        [[fallthrough]];
    case 1:
        *at = static_cast<u8>(value);
        break;
    default:
        break;
    }
}

}
