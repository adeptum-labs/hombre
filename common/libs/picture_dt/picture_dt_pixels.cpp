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

#include "picture_dt_internal.hpp"

namespace hombre {

using namespace picture_dt_detail;

namespace {

// The interface modes of PDTA_SourceMode and PDTA_DestMode, and the formats
// and masking kinds of the V43 pixel array messages.
constexpr u32 PBPAFMT_RGB = 0;
constexpr u32 PBPAFMT_RGBA = 1;
constexpr u32 PBPAFMT_ARGB = 2;

}

// PDTM_WRITEPIXELARRAY: the caller's pixels into the chunky source
// buffer, which the first write makes from the header's size and
// depth. 1 when all of them were stored.
u32 PictureDataType::Ops::write_pixel_array(u32 msg) {
    if (get(kSourceMode) != PMODE_V43) {
        return 0;
    }
    const u32 pixels = b.r32(msg + 4);
    const u32 format = b.r32(msg + 8);
    const u32 mod = b.r32(msg + 12);
    const u32 left = b.r32(msg + 16);
    const u32 top = b.r32(msg + 20);
    const u32 width = b.r32(msg + 24);
    const u32 height = b.r32(msg + 28);
    if (pixels == 0 || width == 0 || height == 0 || format > PBPAFMT_GREY8) {
        return 0;
    }
    if (!ensure_pixel_buffer(format)) {
        return 0;
    }
    const u32 input_bytes = format == PBPAFMT_RGB ? 3 : format <= PBPAFMT_ARGB ? 4 : 1;
    const u64 row_bytes = u64{width} * input_bytes;
    if ((height > 1 && mod < row_bytes) || u64{left} + width > get(kPixelWidth) ||
        u64{top} + height > get(kPixelHeight)) {
        return 0;
    }
    const bool indexed = get(kPixelDepth) <= 8;
    if (indexed && format == PBPAFMT_GREY8 && (flags() & kGrey) == 0) {
        make_grey_palette();
        put(kFlags, flags() | kGrey);
    }
    // The buffer, which the loop checks is still there each time other
    // tasks had a turn.
    const Source target = load_source();
    const u32 buffer = get(kPixelData);
    const u32 stored_bytes = indexed ? 1 : 4;
    const u32 row_stored = get(kPixelWidth) * stored_bytes;
    Colours colours;
    load_colours(colours);
    const bool keyed = colours.masking == mskHasTransparentColor;
    for (u32 y = 0; y < height; ++y) {
        if (!pause(y, width, target)) {
            return 0;
        }
        const u64 from = u64{pixels} + u64{y} * mod;
        if (from + row_bytes > 0x100000000ull) {
            return 0;
        }
        const u64 to = u64{buffer} + u64{top + y} * row_stored + u64{left} * stored_bytes;
        if (to + u64{width} * stored_bytes > 0x100000000ull) {
            return 0;
        }
        const u8* in = b.bytes_at(static_cast<u32>(from), static_cast<u32>(row_bytes));
        u8* out = b.bytes_at(static_cast<u32>(to), width * stored_bytes);
        if (in == nullptr || out == nullptr) {
            return 0;
        }
        if (indexed) {
            for (u32 i = 0; i < width; ++i) {
                out[i] = in[i];
            }
            continue;
        }
        for (u32 i = 0; i < width; ++i) {
            u32 red = 0, green = 0, blue = 0, alpha = 255;
            switch (format) {
            case PBPAFMT_RGB:
                red = in[i * 3];
                green = in[i * 3 + 1];
                blue = in[i * 3 + 2];
                break;
            case PBPAFMT_RGBA:
                red = in[i * 4];
                green = in[i * 4 + 1];
                blue = in[i * 4 + 2];
                alpha = in[i * 4 + 3];
                break;
            case PBPAFMT_ARGB:
                alpha = in[i * 4];
                red = in[i * 4 + 1];
                green = in[i * 4 + 2];
                blue = in[i * 4 + 3];
                break;
            case PBPAFMT_LUT8: {
                const u32 index = in[i];
                red = colours.of[index].r;
                green = colours.of[index].g;
                blue = colours.of[index].b;
                alpha = keyed && index == colours.transparent ? 0 : 255;
                break;
            }
            case PBPAFMT_GREY8:
                red = green = blue = in[i];
                break;
            }
            out[i * 4] = static_cast<u8>(alpha);
            out[i * 4 + 1] = static_cast<u8>(red);
            out[i * 4 + 2] = static_cast<u8>(green);
            out[i * 4 + 3] = static_cast<u8>(blue);
        }
    }
    return b.ok() ? 1 : 0;
}

// PDTM_READPIXELARRAY: the source's pixels, planar or chunky, in the
// caller's format. LUT8 needs an indexed source to have an index to
// give. 1 when all of them were read.
u32 PictureDataType::Ops::read_pixel_array(u32 msg) {
    const Source src = load_source();
    if (src.kind == SourceKind::None) {
        return 0;
    }
    const u32 pixels = b.r32(msg + 4);
    const u32 format = b.r32(msg + 8);
    const u32 mod = b.r32(msg + 12);
    const u32 left = b.r32(msg + 16);
    const u32 top = b.r32(msg + 20);
    const u32 width = b.r32(msg + 24);
    const u32 height = b.r32(msg + 28);
    if (pixels == 0 || width == 0 || height == 0 || format > PBPAFMT_GREY8 ||
        (format == PBPAFMT_LUT8 && src.kind == SourceKind::Argb)) {
        return 0;
    }
    u32 source_width = src.width;
    u32 source_height = src.height;
    if (src.kind == SourceKind::Planar) {
        const u32 across = header16(bmh_Width);
        const u32 down = header16(bmh_Height);
        source_width = across < source_width ? across : source_width;
        source_height = down < source_height ? down : source_height;
    }
    const u32 output_bytes = format == PBPAFMT_RGB ? 3 : format <= PBPAFMT_ARGB ? 4 : 1;
    const u64 row_bytes = u64{width} * output_bytes;
    if ((height > 1 && mod < row_bytes) || u64{left} + width > source_width ||
        u64{top} + height > source_height) {
        return 0;
    }
    Colours colours;
    load_colours(colours);
    const u32 mask = colours.masking;
    const u32 see_through = colours.transparent;
    Pixel run[kRun];
    for (u32 y = 0; y < height; ++y) {
        if (!pause(y, width, src)) {
            return 0;
        }
        for (u32 x = 0; x < width; x += kRun) {
            const u32 count = width - x < kRun ? width - x : kRun;
            if (!read_pixels(src, top + y, left + x, count, colours, run)) {
                return 0;
            }
            const u64 to = u64{pixels} + u64{y} * mod + u64{x} * output_bytes;
            if (to + u64{count} * output_bytes > 0x100000000ull) {
                return 0;
            }
            u8* out = b.bytes_at(static_cast<u32>(to), count * output_bytes);
            if (out == nullptr) {
                return 0;
            }
            for (u32 i = 0; i < count; ++i) {
                const u32 alpha = src.kind == SourceKind::Argb
                                      ? (mask == mskHasAlpha ? run[i].alpha : 255)
                                      : (mask == mskHasTransparentColor &&
                                                 run[i].index == see_through
                                             ? 0
                                             : 255);
                u8* at = out + i * output_bytes;
                switch (format) {
                case PBPAFMT_RGB:
                    at[0] = run[i].colour.r;
                    at[1] = run[i].colour.g;
                    at[2] = run[i].colour.b;
                    break;
                case PBPAFMT_RGBA:
                    at[0] = run[i].colour.r;
                    at[1] = run[i].colour.g;
                    at[2] = run[i].colour.b;
                    at[3] = static_cast<u8>(alpha);
                    break;
                case PBPAFMT_ARGB:
                    at[0] = static_cast<u8>(alpha);
                    at[1] = run[i].colour.r;
                    at[2] = run[i].colour.g;
                    at[3] = run[i].colour.b;
                    break;
                case PBPAFMT_GREY8:
                    at[0] = remap::luma(run[i].colour.r, run[i].colour.g,
                                        run[i].colour.b);
                    break;
                case PBPAFMT_LUT8:
                    at[0] = run[i].index;
                    break;
                }
            }
        }
    }
    return b.ok() ? 1 : 0;
}

}
