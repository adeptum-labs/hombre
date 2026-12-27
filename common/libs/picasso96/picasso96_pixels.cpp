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

#include "picasso96_internal.hpp"

#include "../graphics/graphics.hpp"
#include "../graphics/lock_set.hpp"
#include "../pixel_access.hpp"
#include "../raster.hpp"

namespace hombre {

using m68k::Machine;
using native::Bus;

using namespace p96;
using namespace pixels;

namespace {

constexpr u32 kAllOnes = 0xFFFFFFFF;

// The low word of a register, all that a UWORD argument is. A place in a
// RastPort may also lie before its first pixel.
u32 word(u32 value) { return value & 0xFFFF; }
i32 place(u32 value) { return static_cast<__INT16_TYPE__>(value & 0xFFFF); }

// The RastPort's bitmap and clip; without a layer, as large a bitmap as a
// blit takes.
raster::RastPortView load_view(Bus& b, u32 rp) {
    raster::RastPortView v = raster::load_rastport(b, rp);
    if (!v.ok && rp != 0 && b.ok() && b.r32(rp + ndk::rp_Layer) == 0) {
        const u32 bitmap = b.r32(rp + ndk::rp_BitMap);
        if (bitmap != 0 && raster::load_bitmap(b, bitmap, v.bitmap, raster::kMaxBlitBytesPerRow,
                                               raster::kMaxBlitRows)) {
            v.bitmap_addr = bitmap;
            v.clip = raster::Clip{0, 0, static_cast<i32>(raster::pixel_width(v.bitmap)) - 1,
                                  static_cast<i32>(v.bitmap.rows) - 1};
            v.ok = b.ok();
        }
    }
    return v;
}

bool shown(Bus& b, const raster::RastPortView& v, i32 x, i32 y) {
    return v.clip.region == 0 || raster::in_clip(b, v.clip, x, y);
}

bool has_colours(const raster::Bitmap& bitmap) {
    return bitmap.deep && bitmap.fmt != PixFmt::Lut8;
}

// The pixel that stands for a colour. A bitmap with alpha keeps the colour's.
void put_colour(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y, u32 argb) {
    if (bitmap.deep && bitmap.fmt == PixFmt::Argb32) {
        chunky::write_value(b, bitmap, static_cast<u32>(x), static_cast<u32>(y), argb);
        return;
    }
    put_xrgb(b, bitmap, x, y, argb & 0xFFFFFF);
}

// The colour of a pixel, or its pen on a bitmap with pens.
u32 colour_at(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y) {
    if (!has_colours(bitmap)) {
        return raster::read_pixel(b, bitmap, x, y);
    }
    return decode(rgb_format(bitmap.fmt),
                  chunky::read_value(b, bitmap, static_cast<u32>(x), static_cast<u32>(y)));
}

// Pixels in memory, as a RenderInfo describes them.
struct Array {
    u32 memory = 0;
    u32 bytes_per_row = 0;
    u32 format = 0;
    u32 pixel_bytes = 0;
};

Array load_array(Bus& b, u32 info) {
    Array array;
    array.memory = b.r32(info + gri_Memory);
    array.bytes_per_row = b.r16(info + gri_BytesPerRow);
    array.format = b.r32(info + gri_RGBFormat);
    array.pixel_bytes = array.memory != 0 && b.ok() ? format_bytes(array.format) : 0;
    return array;
}

// The rows of pixels of an array that a visible area of a bitmap takes, whose
// pixel (x, y) is the array's (from_x, from_y).
struct Rows {
    const Array& array;
    const Area& area;
    u32 from_x, from_y;
    i32 x, y;

    u8* operator()(Bus& b, i32 row) const {
        return array_row(b, array.memory, array.bytes_per_row, u64{from_y} + offset_of(row, y),
                         (u64{from_x} + offset_of(area.x0, x)) * array.pixel_bytes,
                         static_cast<u64>(area.x1 - area.x0 + 1) * array.pixel_bytes);
    }
};

// The components of a TrueColorInfo and the bits each has in the format of a
// bitmap.
struct Components {
    u32 distance = 0;
    u32 bytes_per_row = 0;
    u32 data[3]{};
    u32 bits[3]{8, 8, 8};
};

Components load_components(Bus& b, u32 info, PixFmt fmt) {
    Components c;
    c.distance = b.r32(info + tci_PixelDistance);
    c.bytes_per_row = b.r32(info + tci_BytesPerRow);
    c.data[0] = b.r32(info + tci_RedData);
    c.data[1] = b.r32(info + tci_GreenData);
    c.data[2] = b.r32(info + tci_BlueData);
    if (fmt == PixFmt::Rgb16) {
        c.bits[0] = 5;
        c.bits[1] = 6;
        c.bits[2] = 5;
    }
    return c;
}

// The rows of one component; null where they leave guest memory.
u8* component_row(Bus& b, const Components& c, u32 component, u64 x, u64 y, u32 count) {
    return array_row(b, c.data[component], c.bytes_per_row, y, x * c.distance,
                     u64{count - 1} * c.distance + 1);
}

void report(Graphics& graphics, Bus& b, const raster::RastPortView& v, const Area& area) {
    if (b.ok() && area.x0 <= area.x1 && area.y0 <= area.y1) {
        graphics.report_bitmap(v.bitmap_addr, Rect{area.x0, area.y0, area.x1, area.y1});
    }
}

}

// p96WritePixelArray(info A0, x D0, y D1, rp A1, x D2, y D3, width D4, height
// D5).
void Picasso96Natives::write_pixel_array(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    Graphics& graphics = *of(ctx).graphics_;
    Bus b(m);
    const Array array = load_array(b, m.cpu.a[0]);
    const DrawLock lock(graphics, m.cpu.a[1]);
    const raster::RastPortView v = load_view(b, lock ? m.cpu.a[1] : 0);
    if (!v.ok || array.pixel_bytes == 0) {
        native::set_result(m, 0);
        return;
    }
    const i32 x = place(m.cpu.d[2]) + v.origin_x;
    const i32 y = place(m.cpu.d[3]) + v.origin_y;
    const Area area = visible_area(v, x, y, word(m.cpu.d[4]), word(m.cpu.d[5]));
    const Rows rows{array, area, word(m.cpu.d[0]), word(m.cpu.d[1]), x, y};
    const u32 width = static_cast<u32>(area.x1 - area.x0 + 1);
    const bool same = v.bitmap.deep && array.format == rgb_format(v.bitmap.fmt);
    const bool whole = same && v.clip.region == 0 && area.x0 <= area.x1;
    // The accelerator takes the array when its first and last rows, and so
    // all between, lie in guest memory.
    if (whole) {
        const u8* first = rows(b, area.y0);
        if (first != nullptr && rows(b, area.y1) != nullptr &&
            raster::accel_upload(v.bitmap, static_cast<u32>(area.x0), static_cast<u32>(area.y0),
                                 width, static_cast<u32>(area.y1 - area.y0 + 1), first,
                                 array.bytes_per_row)) {
            report(graphics, b, v, area);
            native::set_result(m, 0);
            return;
        }
    }
    for (i32 row = area.y0; row <= area.y1 && b.ok(); ++row) {
        const u8* from = rows(b, row);
        if (from == nullptr) {
            break;
        }
        if (whole) {
            u8* to = chunky::row(b, v.bitmap, static_cast<u32>(area.x0), static_cast<u32>(row),
                                 width);
            if (to != nullptr) {
                __builtin_memmove(to, from, u64{width} * array.pixel_bytes);
            }
            continue;
        }
        for (i32 column = area.x0; column <= area.x1; ++column, from += array.pixel_bytes) {
            if (!shown(b, v, column, row)) {
                continue;
            }
            const u32 colour = decode(array.format, load(from, array.pixel_bytes));
            if (array.format == RGBFB_CLUT) {
                raster::write_pixel(b, v.bitmap, column, row, colour);
            } else {
                put_colour(b, v.bitmap, column, row, colour);
            }
        }
    }
    report(graphics, b, v, area);
    native::set_result(m, 0);
}

// p96ReadPixelArray(info A0, x D0, y D1, rp A1, x D2, y D3, width D4, height
// D5).
void Picasso96Natives::read_pixel_array(void*, Machine& m) {
    Bus b(m);
    const Array array = load_array(b, m.cpu.a[0]);
    const raster::RastPortView v = load_view(b, m.cpu.a[1]);
    if (!v.ok || array.pixel_bytes == 0) {
        native::set_result(m, 0);
        return;
    }
    const i32 x = place(m.cpu.d[2]) + v.origin_x;
    const i32 y = place(m.cpu.d[3]) + v.origin_y;
    const Area area = visible_area(v, x, y, word(m.cpu.d[4]), word(m.cpu.d[5]));
    const Rows rows{array, area, word(m.cpu.d[0]), word(m.cpu.d[1]), x, y};
    for (i32 row = area.y0; row <= area.y1 && b.ok(); ++row) {
        u8* to = rows(b, row);
        if (to == nullptr) {
            break;
        }
        for (i32 column = area.x0; column <= area.x1; ++column, to += array.pixel_bytes) {
            if (!shown(b, v, column, row)) {
                continue;
            }
            u32 colour = 0;
            if (array.format == RGBFB_CLUT) {
                colour = raster::read_pixel(b, v.bitmap, column, row);
            } else if (has_colours(v.bitmap)) {
                colour = colour_at(b, v.bitmap, column, row);
            } else {
                colour = 0xFF000000 | pixels::read_pixel(b, v.bitmap, column, row, false).xrgb;
            }
            store(to, array.pixel_bytes, encode(array.format, colour));
        }
    }
    native::set_result(m, 0);
}

// p96WritePixel(rp A1, x D0, y D1, colour D2): always 0.
void Picasso96Natives::write_pixel(void* ctx, Machine& m) {
    Graphics& graphics = *of(ctx).graphics_;
    Bus b(m);
    const DrawLock lock(graphics, m.cpu.a[1]);
    const raster::RastPortView v = load_view(b, lock ? m.cpu.a[1] : 0);
    const i32 x = place(m.cpu.d[0]) + v.origin_x;
    const i32 y = place(m.cpu.d[1]) + v.origin_y;
    if (v.ok && inside(b, v.bitmap, v.clip, x, y)) {
        put_colour(b, v.bitmap, x, y, m.cpu.d[2]);
        report(graphics, b, v, Area{x, y, x, y});
    }
    native::set_result(m, 0);
}

// p96ReadPixel(rp A1, x D0, y D1): all ones outside the RastPort.
void Picasso96Natives::read_pixel(void*, Machine& m) {
    Bus b(m);
    const raster::RastPortView v = load_view(b, m.cpu.a[1]);
    const i32 x = place(m.cpu.d[0]) + v.origin_x;
    const i32 y = place(m.cpu.d[1]) + v.origin_y;
    const bool there = v.ok && inside(b, v.bitmap, v.clip, x, y);
    native::set_result(m, there ? colour_at(b, v.bitmap, x, y) : kAllOnes);
}

// p96RectFill(rp A1, left D0, top D1, right D2, bottom D3, colour D4).
void Picasso96Natives::rect_fill(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    Graphics& graphics = *of(ctx).graphics_;
    Bus b(m);
    const DrawLock lock(graphics, m.cpu.a[1]);
    const raster::RastPortView v = load_view(b, lock ? m.cpu.a[1] : 0);
    const i32 left = place(m.cpu.d[0]);
    const i32 top = place(m.cpu.d[1]);
    const i32 right = place(m.cpu.d[2]);
    const i32 bottom = place(m.cpu.d[3]);
    if (!v.ok || left > right || top > bottom) {
        native::set_result(m, 0);
        return;
    }
    const Area area =
        visible_area(v, left + v.origin_x, top + v.origin_y, static_cast<u32>(right - left) + 1,
                     static_cast<u32>(bottom - top) + 1);
    if (area.x0 > area.x1) {
        native::set_result(m, 0);
        return;
    }
    // The pen is looked up once for the whole area.
    const u32 colour = m.cpu.d[4];
    const u32 pen = has_colours(v.bitmap)
                        ? 0
                        : chunky::nearest_pen(v.bitmap.deep ? chunky::palette_of(v.bitmap)
                                                            : chunky::default_palette(),
                                              static_cast<u8>(colour >> 16),
                                              static_cast<u8>(colour >> 8),
                                              static_cast<u8>(colour));
    if (v.bitmap.deep && v.clip.region == 0) {
        const u32 value =
            has_colours(v.bitmap) ? encode(rgb_format(v.bitmap.fmt), colour) : pen;
        if (!raster::accel_fill(v.bitmap, static_cast<u32>(area.x0), static_cast<u32>(area.y0),
                                static_cast<u32>(area.x1 - area.x0 + 1),
                                static_cast<u32>(area.y1 - area.y0 + 1), value)) {
            chunky::fill(b, v.bitmap, area.x0, area.y0, area.x1, area.y1, value, 0xFF);
        }
    } else {
        for (i32 row = area.y0; row <= area.y1 && b.ok(); ++row) {
            for (i32 column = area.x0; column <= area.x1; ++column) {
                if (!shown(b, v, column, row)) {
                    continue;
                }
                if (has_colours(v.bitmap)) {
                    put_colour(b, v.bitmap, column, row, colour);
                } else {
                    raster::write_pixel(b, v.bitmap, column, row, pen);
                }
            }
        }
    }
    report(graphics, b, v, area);
    native::set_result(m, 0);
}

// p96WriteTrueColorData(info A0, x D0, y D1, rp A1, x D2, y D3, width D4,
// height D5): each component has as many bits, in the low end of its byte, as
// the bitmap has for it. Nothing is drawn where there are pens.
void Picasso96Natives::write_true_color_data(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    Graphics& graphics = *of(ctx).graphics_;
    Bus b(m);
    const DrawLock lock(graphics, m.cpu.a[1]);
    const raster::RastPortView v = load_view(b, lock ? m.cpu.a[1] : 0);
    if (!v.ok || !has_colours(v.bitmap)) {
        native::set_result(m, 0);
        return;
    }
    const Components c = load_components(b, m.cpu.a[0], v.bitmap.fmt);
    const i32 x = place(m.cpu.d[2]) + v.origin_x;
    const i32 y = place(m.cpu.d[3]) + v.origin_y;
    const Area area = visible_area(v, x, y, word(m.cpu.d[4]), word(m.cpu.d[5]));
    const u32 width = static_cast<u32>(area.x1 - area.x0 + 1);
    const u64 from_x = u64{word(m.cpu.d[0])} + offset_of(area.x0, x);
    for (i32 row = area.y0; row <= area.y1 && b.ok(); ++row) {
        const u64 from_y = u64{word(m.cpu.d[1])} + offset_of(row, y);
        const u8* const red = component_row(b, c, 0, from_x, from_y, width);
        const u8* const green = component_row(b, c, 1, from_x, from_y, width);
        const u8* const blue = component_row(b, c, 2, from_x, from_y, width);
        if (red == nullptr || green == nullptr || blue == nullptr) {
            break;
        }
        for (u32 i = 0; i < width; ++i) {
            const i32 column = area.x0 + static_cast<i32>(i);
            if (!shown(b, v, column, row)) {
                continue;
            }
            const u64 at = u64{i} * c.distance;
            const u32 value =
                v.bitmap.fmt == PixFmt::Rgb16
                    ? (red[at] & 0x1Fu) << 11 | (green[at] & 0x3Fu) << 5 | (blue[at] & 0x1Fu)
                    : 0xFF000000 | u32{red[at]} << 16 | u32{green[at]} << 8 | blue[at];
            chunky::write_value(b, v.bitmap, static_cast<u32>(column), static_cast<u32>(row),
                                value);
        }
    }
    report(graphics, b, v, area);
    native::set_result(m, 0);
}

// p96ReadTrueColorData(info A0, x D0, y D1, rp A1, x D2, y D3, width D4,
// height D5): the other way round.
void Picasso96Natives::read_true_color_data(void*, Machine& m) {
    Bus b(m);
    const raster::RastPortView v = load_view(b, m.cpu.a[1]);
    if (!v.ok || !has_colours(v.bitmap)) {
        native::set_result(m, 0);
        return;
    }
    const Components c = load_components(b, m.cpu.a[0], v.bitmap.fmt);
    const i32 x = place(m.cpu.d[2]) + v.origin_x;
    const i32 y = place(m.cpu.d[3]) + v.origin_y;
    const Area area = visible_area(v, x, y, word(m.cpu.d[4]), word(m.cpu.d[5]));
    const u32 width = static_cast<u32>(area.x1 - area.x0 + 1);
    const u64 to_x = u64{word(m.cpu.d[0])} + offset_of(area.x0, x);
    for (i32 row = area.y0; row <= area.y1 && b.ok(); ++row) {
        const u64 to_y = u64{word(m.cpu.d[1])} + offset_of(row, y);
        u8* to[3];
        for (u32 i = 0; i < 3; ++i) {
            to[i] = component_row(b, c, i, to_x, to_y, width);
        }
        if (to[0] == nullptr || to[1] == nullptr || to[2] == nullptr) {
            break;
        }
        for (u32 i = 0; i < width; ++i) {
            const i32 column = area.x0 + static_cast<i32>(i);
            if (!shown(b, v, column, row)) {
                continue;
            }
            u32 value = chunky::read_value(b, v.bitmap, static_cast<u32>(column),
                                           static_cast<u32>(row));
            for (u32 component = 3; component != 0; --component) {
                const u32 bits = c.bits[component - 1];
                to[component - 1][u64{i} * c.distance] =
                    static_cast<u8>(value & ((1u << bits) - 1));
                value >>= bits;
            }
        }
    }
    native::set_result(m, 0);
}

// p96BltBitMapTransparentRastPort(source A0, x D0, y D1, rp A1, x D2, y D3,
// width D4, height D5, pen D6): a blit that leaves out the pixels in the
// pen's colour. True when it could be done.
void Picasso96Natives::blt_transparent(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    Graphics& graphics = *of(ctx).graphics_;
    Bus b(m);
    const DrawLock lock(graphics, m.cpu.a[1]);
    const raster::RastPortView v = load_view(b, lock ? m.cpu.a[1] : 0);
    raster::Bitmap source{};
    if (!v.ok || m.cpu.a[0] == 0 ||
        !raster::load_bitmap(b, m.cpu.a[0], source, raster::kMaxBlitBytesPerRow,
                             raster::kMaxBlitRows)) {
        native::set_result(m, 0);
        return;
    }
    // A bitmap without colours of its own has the pens of the one it goes to.
    if (source.deep && source.palette == nullptr) {
        source.palette = v.bitmap.palette;
    }
    const u32 pen = m.cpu.d[6] & 0xFF;
    const u32 clear = has_colours(source) ? chunky::pen_value(source, pen) & 0xFFFFFF : pen;
    const i32 dx = place(m.cpu.d[2]) + v.origin_x - place(m.cpu.d[0]);
    const i32 dy = place(m.cpu.d[3]) + v.origin_y - place(m.cpu.d[1]);
    const Area area = visible_area(v, place(m.cpu.d[2]) + v.origin_x,
                                   place(m.cpu.d[3]) + v.origin_y, word(m.cpu.d[4]),
                                   word(m.cpu.d[5]));
    // Within one bitmap no pixel is read after it was written.
    const bool upward = dy > 0;
    const bool from_right = dy == 0 && dx > 0;
    const i32 last_row = area.y1 - area.y0;
    const i32 last_column = area.x1 - area.x0;
    for (i32 r = 0; r <= last_row && b.ok(); ++r) {
        const i32 y = upward ? area.y1 - r : area.y0 + r;
        for (i32 c = 0; c <= last_column; ++c) {
            const i32 x = from_right ? area.x1 - c : area.x0 + c;
            const i32 from_x = x - dx;
            const i32 from_y = y - dy;
            if (from_x < 0 || from_y < 0 || from_x >= raster::pixel_width(source) ||
                static_cast<u32>(from_y) >= source.rows || !shown(b, v, x, y)) {
                continue;
            }
            if (!has_colours(source)) {
                const u32 own = raster::read_pixel(b, source, from_x, from_y);
                if (own != clear) {
                    raster::write_pixel(b, v.bitmap, x, y, own);
                }
                continue;
            }
            const u32 value = chunky::read_value(b, source, static_cast<u32>(from_x),
                                                 static_cast<u32>(from_y));
            if ((value & 0xFFFFFF) != clear) {
                put_colour(b, v.bitmap, x, y, decode(rgb_format(source.fmt), value));
            }
        }
    }
    report(graphics, b, v, area);
    native::set_result(m, b.ok() ? 1 : 0);
}

}
