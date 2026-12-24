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

#include "../dos/dos.hpp"
#include "../graphics/lock_set.hpp"
#include "../tags.hpp"

namespace hombre {

using namespace picture_dt_detail;

namespace {

// Attributes (datatypes/datatypesclass.h, datatypes/pictureclass.h).
constexpr u32 DTA_Title = DTA_Dummy + 20;
constexpr u32 DTA_ErrorLevel = DTA_Dummy + 32;
constexpr u32 DTA_ErrorNumber = DTA_Dummy + 33;
constexpr u32 DTA_NominalVert = DTA_Dummy + 124;
constexpr u32 DTA_NominalHoriz = DTA_Dummy + 125;

// struct DTSpecialInfo, which datatypesclass keeps for every object.
constexpr u32 si_VisVert = 54;
constexpr u32 si_TotVert = 58;
constexpr u32 si_VisHoriz = 74;
constexpr u32 si_TotHoriz = 78;

// A LUT8 bitmap of a graphics card, as AllocBitMap's BMF_SPECIALFMT asks
// for one with PIXFMT_LUT8 in the flags' top byte.
constexpr u32 BMF_SPECIALFMT = 0x80;
constexpr u32 PIXFMT_LUT8 = 0;

// Remapped pixels are worked on in runs of this many, and other tasks get
// a turn after about every kYieldPixels of them.
constexpr u32 kYieldPixels = 65536;

// Squared distances of colours above this get a second pen to mix with.
constexpr u32 kMixThreshold = 2000;

constexpr u32 kErrorLevelFail = 20;
constexpr u32 DTERROR_INVALID_DATA = 2008;

u32 distance(const Rgb& a, const Rgb& b) {
    const i32 dr = i32{a.r} - b.r;
    const i32 dg = i32{a.g} - b.g;
    const i32 db = i32{a.b} - b.b;
    return static_cast<u32>(dr * dr + dg * dg + db * db);
}

Rgb mix(const Rgb& a, const Rgb& b) {
    return Rgb{static_cast<u8>((a.r + b.r) / 2), static_cast<u8>((a.g + b.g) / 2),
               static_cast<u8>((a.b + b.b) / 2)};
}

}

// Lets other tasks run now and then while a large picture is worked on:
// every kYieldPixels pixels, counted by whole rows of width. What the
// layout holds then is the DTSpecialInfo's lock, which drawing only
// attempts, and the pens it obtained; the source, and the destination
// dest when one is named, may be gone when the others are done. False
// when the run ended or the source or the destination is no longer the
// one it was, which then is not touched again.
bool PictureDataType::Ops::pause(u32 y, u32 width, const Source& src, u32 dest) {
    const u32 rows = width >= kYieldPixels ? 1 : kYieldPixels / (width != 0 ? width : 1);
    if (y == 0 || y % rows != 0) {
        return !stopped();
    }
    p.exec_->yield_in_native();
    return !stopped() && same_source(src) && (dest == 0 || get(kDest) == dest);
}

// Which colour indexes the pixels of a planar or indexed source use.
bool PictureDataType::Ops::used_indexes(const Source& src, u32 width, u32 height,
                                        bool (&used)[kMaxPens]) {
    for (bool& u : used) {
        u = false;
    }
    u8 run[kRun];
    for (u32 y = 0; y < height; ++y) {
        if (!pause(y, width, src)) {
            return false;
        }
        for (u32 x = 0; x < width; x += kRun) {
            const u32 count = width - x < kRun ? width - x : kRun;
            if (!read_index_run(src, y, x, count, run)) {
                return false;
            }
            for (u32 i = 0; i < count; ++i) {
                used[run[i]] = true;
            }
        }
    }
    return !stopped();
}

// Which colour cube indexes a true colour source dithered into levels
// levels uses.
bool PictureDataType::Ops::used_cube(const Source& src, u32 levels, bool (&used)[kMaxPens]) {
    for (bool& u : used) {
        u = false;
    }
    Colours colours;
    load_colours(colours);
    Pixel run[kRun];
    for (u32 y = 0; y < src.height; ++y) {
        if (!pause(y, src.width, src)) {
            return false;
        }
        for (u32 x = 0; x < src.width; x += kRun) {
            const u32 count = src.width - x < kRun ? src.width - x : kRun;
            if (!read_pixels(src, y, x, count, colours, run)) {
                return false;
            }
            for (u32 i = 0; i < count; ++i) {
                used[remap::cube_index(run[i].colour.r, run[i].colour.g, run[i].colour.b,
                                       x + i, y, levels)] = true;
            }
        }
    }
    return !stopped();
}

Rgb PictureDataType::Ops::creg(u32 index) {
    const u32 at = get(kCRegs) + index * 12;
    return Rgb{static_cast<u8>(b.r32(at) >> 24), static_cast<u8>(b.r32(at + 4) >> 24),
               static_cast<u8>(b.r32(at + 8) >> 24)};
}

// Pens for the used colours on the screen's ColorMap: the best each one
// ObtainBestPenA gives, or, when it gives none, the nearest FindColor
// finds without holding it; with a sparse table only the nearest of its
// pens. Then, where the best pen is far from the colour, a second pen
// that mixed with it in a checkerboard comes nearer. False when there is
// no memory for the call's tags.
bool PictureDataType::Ops::choose_pens(u32 screen, const bool (&used)[kMaxPens], Mapping& map) {
    const u32 cm = b.r32(screen + sc_ViewPort + vp_ColorMap);
    put(kColorMap, cm);
    const u32 colours = b.r16(data + kNumColors) < kMaxPens ? b.r16(data + kNumColors)
                                                             : kMaxPens;
    for (u32 i = 0; i < kMaxPens; ++i) {
        map.value[i] = i;
    }
    if (get(kColours) == 0 || cm == 0) {
        for (u32 i = 0; i < kMaxPens; ++i) {
            map.second[i] = i;
        }
        return true;
    }
    const u32 ct = get(kColorTable);
    const u32 ct2 = get(kColorTable2);
    const u32 gregs = get(kGRegs);
    Rgb pen_rgb[kMaxPens];
    bool known[kMaxPens] = {};
    if ((flags() & kSparse) != 0 && get(kSparseTable) != 0) {
        const u32 sparse = get(kSparseTable);
        const u32 count = b.r16(data + kNumSparse) < kMaxPens ? b.r16(data + kNumSparse)
                                                               : kMaxPens;
        for (u32 i = 0; i < colours; ++i) {
            if (!used[i]) {
                continue;
            }
            const Rgb want = creg(i);
            u32 best = 0xFFFFFFFF;
            for (u32 k = 0; k < count; ++k) {
                const u32 pen = b.r8(sparse + k);
                Rgb have;
                if (!p.graphics_->color_of(cm, pen, have.r, have.g, have.b)) {
                    continue;
                }
                const u32 d = distance(want, have);
                if (d < best) {
                    best = d;
                    map.value[i] = pen;
                }
            }
        }
    } else {
        Scratch tags(*p.exec_, 16);
        if (tags.at() == 0) {
            return false;
        }
        b.w32(tags.at(), OBP_Precision);
        b.w32(tags.at() + 4, get(kPrecision));
        b.w32(tags.at() + 8, tags::kTagDone);
        const u32 list = get(kAllocated);
        u32 held = 0;
        for (u32 i = 0; i < colours && !stopped(); ++i) {
            if (!used[i]) {
                continue;
            }
            const u32 at = get(kCRegs) + i * 12;
            LibraryCall args;
            args.a[0] = cm;
            args.d[1] = b.r32(at);
            args.d[2] = b.r32(at + 4);
            args.d[3] = b.r32(at + 8);
            args.a[1] = tags.at();
            u32 pen = gfx(graphics_lvo::ObtainBestPenA, args);
            if (pen < kMaxPens) {
                b.w8(list + held, pen);
                b.w16(data + kNumAlloc, ++held);
            } else {
                LibraryCall find;
                find.a[3] = cm;
                find.d[1] = args.d[1];
                find.d[2] = args.d[2];
                find.d[3] = args.d[3];
                find.d[4] = 0xFFFFFFFF;
                pen = gfx(graphics_lvo::FindColor, find);
                if (pen >= kMaxPens || stopped()) {
                    continue;
                }
            }
            map.value[i] = pen;
            LibraryCall rgb;
            rgb.a[0] = cm;
            rgb.d[0] = pen;
            rgb.d[1] = 1;
            rgb.a[1] = gregs + i * 12;
            gfx(graphics_lvo::GetRGB32, rgb);
            pen_rgb[i] = Rgb{static_cast<u8>(b.r32(gregs + i * 12) >> 24),
                             static_cast<u8>(b.r32(gregs + i * 12 + 4) >> 24),
                             static_cast<u8>(b.r32(gregs + i * 12 + 8) >> 24)};
            known[i] = true;
        }
    }
    for (u32 i = 0; i < kMaxPens; ++i) {
        map.second[i] = map.value[i];
        map.converts = map.converts || map.value[i] != i;
    }
    if (map.converts && (flags() & kSparse) == 0) {
        for (u32 i = 0; i < colours; ++i) {
            if (!used[i] || !known[i]) {
                continue;
            }
            const Rgb want = creg(i);
            u32 best = distance(want, pen_rgb[i]);
            if (best <= kMixThreshold) {
                continue;
            }
            for (u32 j = 0; j < colours; ++j) {
                if (!used[j] || !known[j]) {
                    continue;
                }
                const u32 d = distance(want, mix(pen_rgb[i], pen_rgb[j]));
                if (d < best) {
                    best = d;
                    map.second[i] = map.value[j];
                }
            }
        }
    }
    for (u32 i = 0; i < colours; ++i) {
        if (used[i]) {
            b.w8(ct + i, map.value[i]);
            b.w8(ct2 + i, map.second[i]);
        }
    }
    return b.ok();
}

// A deep destination of true colour shows each index in its own colour;
// GRegs then holds the colours of CRegs and ColorTable the indexes.
void PictureDataType::Ops::true_colours(PixFmt fmt, Mapping& map) {
    const u32 colours = b.r16(data + kNumColors) < kMaxPens ? b.r16(data + kNumColors)
                                                             : kMaxPens;
    const bool tables = get(kColours) != 0;
    for (u32 i = 0; i < kMaxPens; ++i) {
        const Rgb c = tables && i < colours ? creg(i) : Rgb{};
        map.value[i] = encode_rgb(fmt, c.r, c.g, c.b);
        map.second[i] = map.value[i];
        if (tables && i < colours) {
            for (u32 k = 0; k < 12; k += 4) {
                b.w32(get(kGRegs) + i * 12 + k, b.r32(get(kCRegs) + i * 12 + k));
            }
            b.w8(get(kColorTable) + i, i);
            b.w8(get(kColorTable2) + i, i);
        }
    }
    map.converts = true;
}

// The pen of a true colour pixel on a palette destination: the colour
// cube index the dither gives it, through the pens chosen for the
// indexes. The second table is the first's, so no mixing comes on top
// of the dither.
u32 PictureDataType::Ops::cube_pen(const Pixel& pixel, u32 x, u32 y, const Mapping& map) {
    const u32 index = remap::cube_index(pixel.colour.r, pixel.colour.g, pixel.colour.b, x, y,
                                        map.levels);
    return ((x + y) & 1) == 0 ? map.value[index] : map.second[index];
}

// The value a true colour pixel takes in a destination of fmt, or with
// planar set in a planar one: its colour, with its alpha when alpha is
// set, on ARGB32, dithered on RGB16, the pen of its cube index else.
u32 PictureDataType::Ops::true_colour_value(PixFmt fmt, bool planar, const Pixel& pixel, u32 x,
                                            u32 y,
                                            const Mapping& map, bool alpha) {
    if (planar || fmt == PixFmt::Lut8) {
        return cube_pen(pixel, x, y, map);
    }
    if (fmt == PixFmt::Rgb16) {
        return remap::rgb16(pixel.colour.r, pixel.colour.g, pixel.colour.b, x, y);
    }
    return (alpha ? u32{pixel.alpha} << 24 : 0xFF000000u) | (u32{pixel.colour.r} << 16) |
           (u32{pixel.colour.g} << 8) | pixel.colour.b;
}

// The source's pixels through the mapping into the destination: planar
// pens, LUT8 pens or true colour values, the second table's on every
// other pixel of a checkerboard; a true colour source is dithered into
// the destination's colours or colour cube. Each pixel's value is had
// once and then set in every plane.
bool PictureDataType::Ops::convert(const Source& src, u32 dest, u32 width, u32 height,
                                   const Mapping& map) {
    // A program that locked the destination keeps it until it unlocks.
    const DrawLock lock(*p.graphics_, 0, dest);
    if (!lock) {
        return false;
    }
    const DeepBitmap* deep = p.graphics_->deep(dest);
    Planar dst;
    if (deep == nullptr && !load_planar(b, dest, dst)) {
        return false;
    }
    const PixFmt fmt = deep != nullptr ? deep->fmt : PixFmt::Lut8;
    const u32 bpp = deep != nullptr ? bytes_per_pixel(fmt) : 0;
    const u32 deep_pixels = deep != nullptr ? deep->pixels : 0;
    const u32 deep_row = deep != nullptr ? deep->bytes_per_row : 0;
    const bool true_colour = src.kind == SourceKind::Argb;
    const bool alpha = masking() == mskHasAlpha;
    Colours colours;
    if (true_colour) {
        load_colours(colours);
    }
    Pixel pixels[kRun];
    u8 indexes[kRun];
    u32 values[kRun];
    for (u32 y = 0; y < height; ++y) {
        if (!pause(y, width, src, dest)) {
            return false;
        }
        for (u32 x = 0; x < width; x += kRun) {
            const u32 count = width - x < kRun ? width - x : kRun;
            if (true_colour) {
                if (!read_pixels(src, y, x, count, colours, pixels)) {
                    return false;
                }
                for (u32 i = 0; i < count; ++i) {
                    values[i] = true_colour_value(fmt, deep == nullptr, pixels[i], x + i, y,
                                                  map, alpha);
                }
            } else {
                if (!read_index_run(src, y, x, count, indexes)) {
                    return false;
                }
                for (u32 i = 0; i < count; ++i) {
                    values[i] = ((x + i + y) & 1) == 0 ? map.value[indexes[i]]
                                                       : map.second[indexes[i]];
                }
            }
            if (deep != nullptr) {
                u8* row = b.bytes_at(deep_pixels + y * deep_row + x * bpp, count * bpp);
                if (row == nullptr) {
                    return false;
                }
                for (u32 i = 0; i < count; ++i) {
                    store_pixel(fmt, row + i * bpp, values[i]);
                }
                continue;
            }
            const u32 first = x >> 3;
            const u32 bytes = ((x + count - 1) >> 3) - first + 1;
            for (u32 plane = 0; plane < dst.depth; ++plane) {
                u8* row = b.bytes_at(dst.planes[plane] + y * dst.bytes_per_row + first,
                                     bytes);
                if (row == nullptr) {
                    return false;
                }
                for (u32 i = 0; i < count; ++i) {
                    const u32 at = x + i;
                    const u8 bit = static_cast<u8>(0x80 >> (at & 7));
                    u8& cell = row[(at >> 3) - first];
                    cell = static_cast<u8>(((values[i] >> plane) & 1) != 0 ? cell | bit
                                                                           : cell & ~bit);
                }
            }
        }
    }
    return true;
}

// The table of the destination depth's colour cube, its colours in
// ColorRegisters and CRegs, and the number of colours the frame names.
bool PictureDataType::Ops::make_cube(u32 levels) {
    const u32 colours = levels * levels * levels;
    make_colour_tables(colours);
    b.w16(data + kNumColors, colours);
    const u32 registers = get(kColours);
    const u32 cregs = get(kCRegs);
    if (registers == 0 || cregs == 0) {
        return false;
    }
    for (u32 i = 0; i < colours; ++i) {
        u8 red = 0, green = 0, blue = 0;
        remap::cube_colour(i, levels, red, green, blue);
        b.w8(registers + i * 3, red);
        b.w8(registers + i * 3 + 1, green);
        b.w8(registers + i * 3 + 2, blue);
        b.w32(cregs + i * 12, u32{red} * 0x01010101u);
        b.w32(cregs + i * 12 + 4, u32{green} * 0x01010101u);
        b.w32(cregs + i * 12 + 8, u32{blue} * 0x01010101u);
    }
    const u32 info = frame_info();
    if (info != 0) {
        b.w32(info + fri_ColorMap, cregs);
    }
    return b.ok();
}

// The mask plane a translucent chunky source is drawn through: a bit
// set where the alpha is at least half, or where the index is not the
// transparent one. It has the rows of a planar destination, or of a
// bitmap as wide as the picture.
u32 PictureDataType::Ops::make_mask(const Source& src, u32 dest) {
    const bool true_colour = src.kind == SourceKind::Argb;
    Colours colours;
    load_colours(colours);
    u32 stride = ((src.width + 15) / 16) * 2;
    if (dest != 0 && p.graphics_->deep(dest) == nullptr) {
        const u32 rows = b.r16(dest + bm_BytesPerRow);
        if (rows != 0) {
            stride = rows;
        }
    }
    const u64 bytes = u64{stride} * src.height;
    if (bytes == 0 || bytes > 0xFFFFFFFFu || u64{stride} * 8 < src.width) {
        return ERROR_NO_FREE_STORE;
    }
    const u32 plane = p.exec_->alloc_mem(static_cast<u32>(bytes), MEMF_CHIP | MEMF_CLEAR);
    if (plane == 0) {
        return ERROR_NO_FREE_STORE;
    }
    const auto fail = [&](u32 error) {
        p.exec_->free_mem(plane, static_cast<u32>(bytes));
        return stopped() ? 0 : error;
    };
    Pixel pixels[kRun];
    u8 indexes[kRun];
    for (u32 y = 0; y < src.height; ++y) {
        if (!pause(y, src.width, src, dest)) {
            return fail(DTERROR_INVALID_DATA);
        }
        for (u32 x = 0; x < src.width; x += kRun) {
            const u32 count = src.width - x < kRun ? src.width - x : kRun;
            const bool read = true_colour
                                  ? read_pixels(src, y, x, count, colours, pixels)
                                  : read_index_run(src, y, x, count, indexes);
            u8* row = b.bytes_at(plane + y * stride + (x >> 3), (count + 7) >> 3);
            if (!read || row == nullptr) {
                return fail(DTERROR_INVALID_DATA);
            }
            for (u32 i = 0; i < count; ++i) {
                const bool set = true_colour ? pixels[i].alpha >= 128
                                             : indexes[i] != colours.transparent;
                if (set) {
                    row[i >> 3] = static_cast<u8>(row[i >> 3] | (0x80u >> (i & 7)));
                }
            }
        }
    }
    if (!b.ok()) {
        return fail(0);
    }
    put(kMaskPlane, plane);
    put(kMaskBytes, static_cast<u32>(bytes));
    return 0;
}

// A bitmap of width by height and depth, for the screen's bitmap as its
// friend when the object asks for one, of the pixel format flags name
// when they have BMF_SPECIALFMT.
u32 PictureDataType::Ops::alloc_destination(u32 width, u32 height, u32 depth, u32 flags,
                                            u32 friend_bitmap) {
    if (width == 0 || height == 0 || depth == 0) {
        return 0;
    }
    LibraryCall args;
    args.d[0] = width;
    args.d[1] = height;
    args.d[2] = depth;
    args.d[3] = BMF_CLEAR | flags;
    args.a[0] = get(kUseFriend) != 0 ? friend_bitmap : 0;
    return gfx(graphics_lvo::AllocBitMap, args);
}

// The destination of a chunky source: a bitmap for the screen made the
// way the planar path makes one, its pixels taken from the buffer. An
// indexed source keeps its indexes, in a planar bitmap of its depth or
// a LUT8 one on a deep screen, when it is not remapped or has no screen
// to be remapped for; a true colour one without a screen keeps its
// pixels in an ARGB32 bitmap. What is translucent is recorded first.
u32 PictureDataType::Ops::make_pixel_destination(const Source& src, u32 screen) {
    const u32 mask = masking();
    bool translucent = false;
    bool used[kMaxPens];
    if (src.kind == SourceKind::Indexed) {
        if (!used_indexes(src, src.width, src.height, used)) {
            return stopped() ? 0 : DTERROR_INVALID_DATA;
        }
        translucent = mask == mskHasTransparentColor && transparent() < kMaxPens &&
                      used[transparent()];
    } else if (mask == mskHasAlpha || mask == mskHasTransparentColor) {
        if (!any_translucent(src, translucent)) {
            return stopped() ? 0 : DTERROR_INVALID_DATA;
        }
    }
    u32 record = flags();
    record = translucent ? record | kTranslucent : record;
    record = src.kind == SourceKind::Argb && mask == mskHasAlpha ? record | kAlphaSource
                                                                 : record;
    put(kFlags, record);
    const bool keep_indexes =
        src.kind == SourceKind::Indexed && (screen == 0 || (flags() & kRemap) == 0);
    const u32 screen_bitmap = screen != 0 ? screen + sc_BitMap : 0;
    const u32 screen_depth =
        screen != 0 ? b.r8(b.r32(screen + sc_RastPort + rp_BitMap) + bm_Depth) : 0;
    DeepBitmap* screen_deep = screen != 0 ? p.graphics_->deep(screen_bitmap) : nullptr;
    u32 dest = 0;
    if (keep_indexes && screen_deep != nullptr) {
        const bool same = screen_deep->fmt == PixFmt::Lut8;
        dest = alloc_destination(src.width, src.height, 8,
                                 same ? 0 : BMF_SPECIALFMT | (PIXFMT_LUT8 << 24),
                                 same ? screen_bitmap : 0);
        // Its pens show in the screen's colours.
        if (DeepBitmap* made = p.graphics_->deep(dest)) {
            made->palette = screen_deep->palette;
            made->colormap = screen_deep->colormap;
        }
    } else if (keep_indexes) {
        dest = alloc_destination(src.width, src.height, src.depth, 0, screen_bitmap);
    } else if (screen == 0) {
        dest = alloc_destination(src.width, src.height, 32, 0, 0);
    } else {
        u32 depth = src.depth;
        if (src.kind == SourceKind::Argb) {
            depth = screen_deep != nullptr
                        ? (screen_deep->fmt == PixFmt::Argb32
                               ? 24
                               : (screen_deep->fmt == PixFmt::Rgb16 ? 16 : 8))
                        : screen_depth;
        } else {
            depth = screen_depth > src.depth ? screen_depth : src.depth;
            if (screen_deep == nullptr && depth > 8) {
                depth = 8;
            }
        }
        dest = alloc_destination(src.width, src.height, depth, 0, screen_bitmap);
    }
    if (dest == 0) {
        return ERROR_NO_FREE_STORE;
    }
    put(kDest, dest);
    const DeepBitmap* deep = p.graphics_->deep(dest);
    Mapping map;
    if (keep_indexes) {
        for (u32 i = 0; i < kMaxPens; ++i) {
            map.value[i] = i;
            map.second[i] = i;
        }
    } else if (src.kind == SourceKind::Indexed) {
        if (deep != nullptr && deep->fmt != PixFmt::Lut8) {
            true_colours(deep->fmt, map);
        } else if (!choose_pens(screen, used, map)) {
            return ERROR_NO_FREE_STORE;
        }
    } else if (screen != 0 && (deep == nullptr || deep->fmt == PixFmt::Lut8)) {
        const u32 levels = remap::levels(deep != nullptr ? 8 : screen_depth);
        if (!make_cube(levels)) {
            return ERROR_NO_FREE_STORE;
        }
        if (!used_cube(src, levels, used)) {
            return stopped() ? 0 : DTERROR_INVALID_DATA;
        }
        if (!choose_pens(screen, used, map)) {
            return ERROR_NO_FREE_STORE;
        }
        for (u32 i = 0; i < kMaxPens; ++i) {
            map.second[i] = map.value[i];
        }
        const u32 first = get(kColorTable);
        const u32 second = get(kColorTable2);
        for (u32 i = 0; first != 0 && second != 0 && i < levels * levels * levels; ++i) {
            b.w8(first + i, map.value[i]);
            b.w8(second + i, map.value[i]);
        }
        map.levels = levels;
    }
    if (!convert(src, dest, src.width, src.height, map)) {
        return stopped() ? 0 : DTERROR_INVALID_DATA;
    }
    return translucent ? make_mask(src, dest) : 0;
}

// The destination of a first layout: the source itself, or a bitmap
// made for the screen the source is remapped or copied into. 0, or the
// error that left the picture without a remapped destination.
u32 PictureDataType::Ops::make_destination(u32 screen) {
    put(kFlags, flags() & ~(kTranslucent | kAlphaSource));
    const Source pixels = load_source();
    if (pixels.kind == SourceKind::Indexed || pixels.kind == SourceKind::Argb) {
        return make_pixel_destination(pixels, screen);
    }
    const u32 source = get(kSource);
    const bool remap = (flags() & kRemap) != 0;
    if (screen == 0) {
        if (!remap) {
            put(kFlags, flags() | kAlias);
        }
        return 0;
    }
    const u32 screen_bitmap = screen + sc_BitMap;
    const u32 screen_depth = b.r8(b.r32(screen + sc_RastPort + rp_BitMap) + bm_Depth);
    const u32 depth8 = b.r8(data + kHeader + bmh_Depth);
    const bool deeper = get(kScreen) != 0 && depth8 < screen_depth;
    const bool planar_source = pixels.kind == SourceKind::Planar;
    if ((!remap && !deeper) || !planar_source) {
        put(kFlags, flags() | kAlias);
        return 0;
    }
    const Planar& src = pixels.planar;
    const u32 width = header16(bmh_Width);
    const u32 height = header16(bmh_Height);
    u32 depth = screen_depth > depth8 ? screen_depth : depth8;
    if (p.graphics_->deep(screen_bitmap) == nullptr && depth > 8) {
        depth = 8;
    }
    const u32 dest = alloc_destination(width, height, depth, 0, screen_bitmap);
    if (dest == 0) {
        // A copy that cannot be had leaves the source to be shown.
        if (!remap) {
            put(kFlags, flags() | kAlias);
            return 0;
        }
        return ERROR_NO_FREE_STORE;
    }
    put(kDest, dest);
    const u32 w = width < src.bytes_per_row * 8 ? width : src.bytes_per_row * 8;
    const u32 h = height < src.rows ? height : src.rows;
    if (!remap) {
        LibraryCall blit;
        blit.a[0] = source;
        blit.a[1] = dest;
        blit.d[4] = w;
        blit.d[5] = h;
        blit.d[6] = kCopy;
        blit.d[7] = 0xFF;
        gfx(graphics_lvo::BltBitMap, blit);
        return 0;
    }
    bool used[kMaxPens];
    if (!used_indexes(pixels, w, h, used)) {
        return stopped() ? 0 : DTERROR_INVALID_DATA;
    }
    Mapping map;
    const DeepBitmap* deep = p.graphics_->deep(dest);
    if (deep != nullptr && deep->fmt != PixFmt::Lut8) {
        true_colours(deep->fmt, map);
    } else if (!choose_pens(screen, used, map)) {
        return ERROR_NO_FREE_STORE;
    }
    if (!convert(pixels, dest, w, h, map)) {
        return stopped() ? 0 : DTERROR_INVALID_DATA;
    }
    return 0;
}

// One line for each first layout: the picture and what shows it.
void PictureDataType::Ops::log_layout(u32 error) {
    LogLine line;
    line.text("picture.datatype: ").dec(header16(bmh_Width)).text("x")
        .dec(header16(bmh_Height)).text("x").dec(b.r8(data + kHeader + bmh_Depth));
    const u32 dest = get(kDest);
    const DeepBitmap* deep = p.graphics_->deep(dest);
    if (error != 0) {
        line.text(" not remapped, error ").dec(error);
    } else if (dest == 0) {
        line.text(" not shown");
    } else if ((flags() & kAlias) != 0) {
        line.text(" shown as it is");
    } else if (deep != nullptr) {
        line.text(" on a deep bitmap of ").dec(bytes_per_pixel(deep->fmt) * 8).text(" bits");
    } else {
        line.text(" on ").dec(b.r8(dest + bm_Depth)).text(" planes, ")
            .dec(b.r16(data + kNumAlloc)).text(" pens");
    }
    line.send();
}

// DTM_ASYNCLAYOUT, and the work of DTM_PROCLAYOUT: a first layout
// remaps the source for the screen; every layout sets the visible and
// total sizes from the domain and the picture. 1 when the destination
// could be had.
u32 PictureDataType::Ops::layout(u32 msg) {
    const u32 ginfo = b.r32(msg + 4);
    const u32 initial = b.r32(msg + 8);
    const u32 si = special_info();
    if (si == 0 || !b.ok()) {
        return 0;
    }
    exec(exec_lvo::ObtainSemaphore, si + si_Lock);
    if (stopped()) {
        return 0;
    }
    b.w32(si + si_Flags, b.r32(si + si_Flags) | DTSIF_LAYOUT);
    const u32 name = attr(DTA_ObjName);
    const u32 domain = attr(DTA_Domain);
    if (stopped()) {
        return 0;
    }
    u32 screen = get(kScreen);
    if (screen == 0 && ginfo != 0) {
        screen = b.r32(ginfo + gi_Screen);
    }
    bool first = false;
    u32 error = 0;
    if (initial != 0 && has_source()) {
        first = true;
        release_remap();
        error = make_destination(screen);
        if (stopped()) {
            return 0;
        }
        if ((flags() & kAlias) != 0) {
            put(kFlags, flags() & ~kFreeSource);
            put(kDest, get(kSource));
        }
        log_layout(error);
        wait_blit();
        if ((flags() & kFreeSource) != 0) {
            if (get(kOwnedSource) != 0) {
                free_bitmap(get(kOwnedSource));
                put(kOwnedSource, 0);
                put(kSource, 0);
            }
            free_pixel_data();
        }
    }
    b.w32(si + si_Flags, b.r32(si + si_Flags) & ~DTSIF_LAYOUT);
    if (domain != 0) {
        b.w32(si + si_VisVert, static_cast<u32>(static_cast<i16>(b.r16(domain + 6))));
        b.w32(si + si_TotVert, header16(bmh_Height));
        b.w32(si + si_VisHoriz, static_cast<u32>(static_cast<i16>(b.r16(domain + 4))));
        b.w32(si + si_TotHoriz, header16(bmh_Width));
    }
    if (first && !stopped()) {
        const u32 pairs[] = {GA_ID,           gadget_id(),
                             DTA_NominalVert, header16(bmh_Height),
                             DTA_NominalHoriz, header16(bmh_Width),
                             DTA_ErrorLevel,  error == 0 ? 0 : kErrorLevelFail,
                             DTA_ErrorNumber, error,
                             DTA_Title,       name};
        notify(pairs, 6, ginfo);
    }
    exec(exec_lvo::ReleaseSemaphore, si + si_Lock);
    return error == 0 && !stopped() ? 1 : 0;
}

}
