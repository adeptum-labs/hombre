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

#include "../libs/gfx.hpp"
#include "../pixel_format.hpp"
#include "../types.hpp"

// What a 2D accelerator draws into, and the operations it offers. A surface
// is an offset into video memory with a row pitch; the deep formats keep
// pixels as pixel_format.hpp stores them, and Bgrx32 and Rgbx32 hold the
// host-order 32-bit pixels row_to_framebuffer writes with bgrx true and
// false. The operations take rectangles already clipped to the surface and
// return false for a format or surface they cannot take, so that the caller
// can draw it its own way.

namespace hombre::gfx {

enum class SurfaceFormat : u8 {
    Lut8,
    Rgb16,
    Argb32,
    Bgrx32,
    Rgbx32,
};

constexpr bool is_deep(SurfaceFormat format) {
    return format != SurfaceFormat::Bgrx32 && format != SurfaceFormat::Rgbx32;
}

// The PixFmt a deep format stores; a scan-out format has none.
constexpr PixFmt pix_fmt(SurfaceFormat format) {
    return format == SurfaceFormat::Rgb16 ? PixFmt::Rgb16
           : format == SurfaceFormat::Argb32 ? PixFmt::Argb32
                                             : PixFmt::Lut8;
}

constexpr u32 bytes_per_pixel(SurfaceFormat format) {
    return format == SurfaceFormat::Lut8 ? 1u : format == SurfaceFormat::Rgb16 ? 2u : 4u;
}

inline u32 load_pixel(SurfaceFormat format, const u8* at) {
    if (is_deep(format)) {
        return hombre::load_pixel(pix_fmt(format), at);
    }
    u32 value = 0;
    __builtin_memcpy(&value, at, sizeof(value));
    return value;
}

inline void store_pixel(SurfaceFormat format, u8* at, u32 value) {
    if (is_deep(format)) {
        hombre::store_pixel(pix_fmt(format), at, value);
        return;
    }
    __builtin_memcpy(at, &value, sizeof(value));
}

constexpr u32 swap_red_blue(u32 xrgb) {
    return ((xrgb & 0xFFu) << 16) | (xrgb & 0xFF00u) | ((xrgb >> 16) & 0xFFu);
}

// The colour 0x00RRGGBB of a stored pixel, through the palette on Lut8.
inline u32 xrgb_of(SurfaceFormat format, u32 value, const u32* lut_xrgb) {
    switch (format) {
    case SurfaceFormat::Lut8:
        return lut_xrgb[value & 0xFF] & 0x00FFFFFFu;
    case SurfaceFormat::Rgb16:
    case SurfaceFormat::Argb32: {
        u8 r = 0, g = 0, b = 0;
        decode_rgb(pix_fmt(format), value, r, g, b);
        return (u32{r} << 16) | (u32{g} << 8) | b;
    }
    case SurfaceFormat::Bgrx32:
        return value & 0x00FFFFFFu;
    case SurfaceFormat::Rgbx32:
        return swap_red_blue(value);
    }
    return 0;
}

// The pixel a Bgrx32 or Rgbx32 surface stores for a colour.
constexpr u32 scanout_pixel(SurfaceFormat format, u32 xrgb) {
    return format == SurfaceFormat::Bgrx32 ? xrgb & 0x00FFFFFFu : swap_red_blue(xrgb);
}

struct Surface {
    u32 offset = 0;  // bytes into video memory
    u32 pitch = 0;   // bytes from one row to the next
    u32 width = 0;
    u32 height = 0;
    SurfaceFormat format = SurfaceFormat::Lut8;
};

// The box in the destination that a whole source image maps to.
struct Box {
    i32 x = 0;
    i32 y = 0;
    u32 w = 0;
    u32 h = 0;
};

struct AccelCaps {
    bool hardware = false;
    bool cpu_coherent = false;
    u32 pitch_align = 1;
    u32 offset_align = 1;
};

struct Accel2D {
    AccelCaps caps{};
    void* ctx = nullptr;

    // value is stored the way the surface's format stores pixels.
    bool (*fill)(void* ctx, const Surface& surface, u32 x, u32 y, u32 w, u32 h, u32 value) =
        nullptr;

    // The formats must be equal; overlapping moves are safe in every
    // direction.
    bool (*copy)(void* ctx, const Surface& src, u32 sx, u32 sy, const Surface& dst, u32 dx, u32 dy,
                 u32 w, u32 h) = nullptr;

    // Scales the whole source image onto box, drawing the part inside clip.
    // A destination equal to the source keeps its pixels; a scan-out
    // destination converts to its format, with lut_xrgb for a Lut8 source.
    bool (*scaled_copy)(void* ctx, const Surface& src, const Surface& dst, const Box& box,
                        const Rect& clip, const u32* lut_xrgb) = nullptr;

    // Copies rows in the destination's format, src_pitch bytes apart.
    bool (*upload)(void* ctx, const Surface& dst, u32 x, u32 y, u32 w, u32 h, const u8* src,
                   u32 src_pitch) = nullptr;

    u64 (*fence)(void* ctx) = nullptr;
    void (*wait)(void* ctx, u64 fence) = nullptr;
};

}
