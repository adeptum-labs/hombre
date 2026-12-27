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

#include "pixel_ops.hpp"

#include "../graphics/graphics.hpp"
#include "../graphics/lock_set.hpp"

namespace hombre::rtg {

namespace {

constexpr u32 kAllOnes = 0xFFFFFFFF;

u32 width_of(const Area& area) { return static_cast<u32>(area.x1 - area.x0 + 1); }
u32 height_of(const Area& area) { return static_cast<u32>(area.y1 - area.y0 + 1); }
bool empty(const Area& area) { return area.x0 > area.x1 || area.y0 > area.y1; }

raster::RastPortView load_view(Bus& b, const Rules& rules, u32 rp) {
    raster::RastPortView v = raster::load_rastport(b, rp);
    if (rules.large_bitmaps && !v.ok && rp != 0 && b.ok() && b.r32(rp + ndk::rp_Layer) == 0) {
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

Area area_of(const raster::RastPortView& v, const Target& t) {
    return visible_area(v, t.x + v.origin_x, t.y + v.origin_y, t.width, t.height);
}

// A RastPort locked for drawing. Work the accelerator has queued ends before
// the drawing does.
struct Canvas {
    const raster::AccelGuard accel;
    Graphics& graphics;
    Bus& b;
    const DrawLock lock;
    const raster::RastPortView v;

    Canvas(Graphics& g, Bus& bus, const Rules& rules, u32 rp)
        : graphics(g), b(bus), lock(g, rp), v(load_view(bus, rules, lock ? rp : 0)) {}

    // Shows what was drawn, and gives how much that was.
    u32 drawn(const Area& area, u32 pixels) const {
        if (pixels != 0 && b.ok()) {
            graphics.report_bitmap(v.bitmap_addr, Rect{area.x0, area.y0, area.x1, area.y1});
        }
        return pixels;
    }
};

// The pixels of row y of a visible area that show where a region clips. The
// region is walked once for each stretch of the row, not for each pixel.
class ShownRow {
public:
    ShownRow(Bus& b, const raster::RastPortView& v, i32 y) : b_(b), clip_(v.clip), y_(y) {}

    bool shows(i32 x) {
        if (clip_.region == 0) {
            return true;
        }
        if (x < from_ || x >= to_) {
            look(x);
        }
        return shows_;
    }

    // The first pixel, not before begin, and past the last one, not beyond
    // end, of those around x that all show or all do not.
    i32 alike_from(i32 x, i32 begin) {
        if (clip_.region == 0) {
            return begin;
        }
        shows(x);
        return from_ > begin ? from_ : begin;
    }
    i32 alike_to(i32 x, i32 end) {
        if (clip_.region == 0) {
            return end;
        }
        shows(x);
        return to_ < end ? to_ : end;
    }

private:
    void look(i32 x) {
        shows_ = false;
        from_ = -0x7FFFFFFF;
        to_ = 0x7FFFFFFF;
        raster::walk_clip(b_, clip_, [&](const raster::Clip& part) {
            if (y_ < part.y0 || y_ > part.y1) {
                return true;
            }
            if (x >= part.x0 && x <= part.x1) {
                shows_ = true;
                from_ = part.x0;
                to_ = part.x1 + 1;
                return false;
            }
            if (part.x0 > x && part.x0 < to_) {
                to_ = part.x0;
            }
            if (part.x1 < x && part.x1 >= from_) {
                from_ = part.x1 + 1;
            }
            return true;
        });
    }

    Bus& b_;
    const raster::Clip& clip_;
    i32 y_;
    // The stretch looked at last.
    i32 from_ = 0;
    i32 to_ = 0;
    bool shows_ = false;
};

// Calls run(x, count) for each stretch of row y of a visible area that shows,
// and gives the number of pixels in them.
template <typename Run>
u32 for_each_run(Bus& b, const raster::RastPortView& v, const Area& area, i32 y, Run run) {
    ShownRow row(b, v, y);
    u32 done = 0;
    for (i32 x = area.x0; x <= area.x1;) {
        const i32 end = row.alike_to(x, area.x1 + 1);
        if (row.shows(x)) {
            const u32 count = static_cast<u32>(end - x);
            run(x, count);
            done += count;
        }
        x = end;
    }
    return done;
}

// Where the pixels of a visible area lie in rows of the program's memory: the
// target's corner, at (x, y) of the bitmap, at column first_x of row first_y,
// distance bytes a pixel, of which the first bytes count.
struct Rows {
    u32 memory, bytes_per_row, first_x, first_y, distance, bytes;
    const Area& area;
    i32 x, y;

    Rows(const PixelArray& array, u32 pixel_bytes, const Area& visible,
         const raster::RastPortView& v, const Target& t)
        : memory(array.memory), bytes_per_row(array.bytes_per_row), first_x(array.x),
          first_y(array.y), distance(pixel_bytes), bytes(pixel_bytes), area(visible),
          x(t.x + v.origin_x), y(t.y + v.origin_y) {}
    Rows(const ComponentArray& array, u32 component, const Area& visible,
         const raster::RastPortView& v, const Target& t)
        : memory(array.data[component]), bytes_per_row(array.bytes_per_row), first_x(array.x),
          first_y(array.y), distance(array.distance), bytes(1), area(visible),
          x(t.x + v.origin_x), y(t.y + v.origin_y) {}

    // The area's first pixel in a row, null when the row is not all in guest
    // memory.
    u8* operator()(Bus& b, i32 row) const {
        return array_row(b, memory, bytes_per_row, u64{first_y} + offset_of(row, y),
                         (u64{first_x} + offset_of(area.x0, x)) * distance,
                         u64{width_of(area) - 1} * distance + bytes);
    }
};

// Calls run(at, x, y, count) for each stretch that shows, its pixels in the
// rows from at on, until a row leaves guest memory.
template <typename Run>
u32 for_each_array_run(Bus& b, const raster::RastPortView& v, const Area& area, const Rows& rows,
                       Run run) {
    u32 done = 0;
    for (i32 y = area.y0; y <= area.y1 && b.ok(); ++y) {
        u8* const row = rows(b, y);
        if (row == nullptr) {
            break;
        }
        done += for_each_run(b, v, area, y, [&](i32 x, u32 count) {
            run(row + u64{static_cast<u32>(x - area.x0)} * rows.distance, x, y, count);
        });
    }
    return done;
}

// An array's format for one bitmap.
struct Conversion {
    const ArrayFormatInfo& format;
    Alpha alpha;
    // The array holds just what the bitmap does.
    bool same;

    static Conversion of(ArrayFormat format, Alpha alpha, const raster::Bitmap& bitmap) {
        const ArrayFormat own = bitmap.deep ? array_format(bitmap.fmt) : ArrayFormat::None;
        if (format == ArrayFormat::OfBitmap) {
            return {info_of(own), Alpha::Kept, bitmap.deep};
        }
        const ArrayFormatInfo& info = info_of(format);
        return {info, alpha,
                bitmap.deep && format == own && (alpha == Alpha::Kept || info.alpha.bits == 0)};
    }
};

// The colour or pen of the pixel of a format at at, and one put there.
template <ArrayFormat kFormat>
u32 pixel_at(const u8* at) {
    return decode(info_of(kFormat), load(at, info_of(kFormat).bytes));
}

template <ArrayFormat kFormat>
void put_pixel(u8* at, u32 colour) {
    store(at, info_of(kFormat).bytes, encode(info_of(kFormat), colour));
}

template <ArrayFormat kFormat>
constexpr bool kHasPens = info_of(kFormat).kind == PixelKind::Pen;

template <ArrayFormat kFormat>
void write_converted(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y, u32 count, const u8* at,
                     Alpha alpha) {
    constexpr u32 kBytes = info_of(kFormat).bytes;
    if constexpr (kHasPens<kFormat>) {
        write_run(b, bitmap, x, y, count, [&bitmap, at](u32 i) {
            return stored_pen(bitmap, pixel_at<kFormat>(at + u64{i} * kBytes));
        });
    } else {
        write_colours(b, bitmap, x, y, count, alpha,
                      [at](u32 i) { return pixel_at<kFormat>(at + u64{i} * kBytes); });
    }
}

template <ArrayFormat kFormat>
void read_converted(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y, u32 count, u8* at,
                    Alpha alpha) {
    constexpr u32 kBytes = info_of(kFormat).bytes;
    if constexpr (kHasPens<kFormat>) {
        read_run(b, bitmap, x, y, count, [&bitmap, at](u32 i, u32 stored) {
            put_pixel<kFormat>(at + u64{i} * kBytes, pen_of(bitmap, stored));
        });
    } else {
        read_colours(b, bitmap, x, y, count, alpha, [at](u32 i, u32 argb) {
            put_pixel<kFormat>(at + u64{i} * kBytes, argb);
        });
    }
}

// Has the accelerator take an array already in the bitmap's format, when all
// its rows lie in guest memory. A region's holes have no rectangle of their
// own.
bool upload(Bus& b, const raster::RastPortView& v, const Area& area, const Rows& rows) {
    if (v.clip.region != 0 || empty(area)) {
        return false;
    }
    const u8* const first = rows(b, area.y0);
    for (i32 y = area.y0; y <= area.y1; ++y) {
        if (rows(b, y) == nullptr) {
            return false;
        }
    }
    return raster::accel_upload(v.bitmap, static_cast<u32>(area.x0), static_cast<u32>(area.y0),
                                width_of(area), height_of(area), first, rows.bytes_per_row);
}

// How far a copy moves pixels. Within one bitmap none may be read after it was
// written, which rows and pixels in this order see to.
struct Shift {
    i64 dx, dy;

    bool from_bottom() const { return dy > 0; }
    bool from_right() const { return dy == 0 && dx > 0; }
};

// Calls copy(from_x, from_y, x, y, count) for each stretch of a visible area
// that shows and whose source lies in the bitmap from, and gives how many
// pixels copy said it drew.
template <typename Copy>
u32 copy_area(Bus& b, const raster::RastPortView& v, const Area& area, const raster::Bitmap& from,
              const Shift& shift, Copy copy) {
    // The columns with a source.
    const i64 past = raster::pixel_width(from) + shift.dx;
    const i32 first = shift.dx > area.x0 ? static_cast<i32>(shift.dx) : area.x0;
    const i32 last = past <= area.x1 ? static_cast<i32>(past - 1) : area.x1;
    u32 done = 0;
    for (i32 r = 0; r <= area.y1 - area.y0 && b.ok(); ++r) {
        const i32 y = shift.from_bottom() ? area.y1 - r : area.y0 + r;
        const i64 from_y = y - shift.dy;
        if (from_y < 0 || from_y >= from.rows) {
            continue;
        }
        ShownRow row(b, v, y);
        const auto stretch = [&](i32 x, i32 end) {
            if (row.shows(x)) {
                done += copy(static_cast<i32>(x - shift.dx), static_cast<i32>(from_y), x, y,
                             static_cast<u32>(end - x));
            }
        };
        if (shift.from_right()) {
            for (i32 end = last + 1; end > first;) {
                const i32 x = row.alike_from(end - 1, first);
                stretch(x, end);
                end = x;
            }
            continue;
        }
        for (i32 x = first; x <= last;) {
            const i32 end = row.alike_to(x, last + 1);
            stretch(x, end);
            x = end;
        }
    }
    return done;
}

// A row of a bitmap from (x, y), whose pixels are what the bitmap holds.
class StoredRow {
public:
    StoredRow(Bus& b, const raster::Bitmap& bitmap, i32 x, i32 y, u32 count)
        : b_(b), bitmap_(bitmap), x_(x), y_(y), step_(chunky::bpp(bitmap)),
          at_(bitmap.deep ? chunky::row(b, bitmap, static_cast<u32>(x), static_cast<u32>(y), count)
                          : nullptr) {}

    // False for a deep row that is not all in guest memory.
    bool there() const { return !bitmap_.deep || at_ != nullptr; }
    u32 get(u32 i) const {
        return at_ != nullptr ? load_pixel(bitmap_.fmt, at_ + u64{i} * step_)
                              : raster::read_pixel(b_, bitmap_, x_ + static_cast<i32>(i), y_);
    }
    void put(u32 i, u32 stored) const {
        if (at_ != nullptr) {
            store_pixel(bitmap_.fmt, at_ + u64{i} * step_, stored);
        } else {
            raster::write_pixel(b_, bitmap_, x_ + static_cast<i32>(i), y_, stored);
        }
    }

private:
    Bus& b_;
    const raster::Bitmap& bitmap_;
    i32 x_, y_;
    u32 step_;
    u8* at_;
};

}

u32 write_array(Graphics& graphics, Bus& b, const Rules& rules, const PixelArray& from,
                const Target& to) {
    const Canvas canvas(graphics, b, rules, to.rp);
    const raster::RastPortView& v = canvas.v;
    const Conversion conversion = Conversion::of(from.format, rules.alpha, v.bitmap);
    if (!v.ok || from.memory == 0 || conversion.format.bytes == 0) {
        return 0;
    }
    const Area area = area_of(v, to);
    const Rows rows(from, conversion.format.bytes, area, v, to);
    if (conversion.same && upload(b, v, area, rows)) {
        return canvas.drawn(area, width_of(area) * height_of(area));
    }
    return canvas.drawn(
        area, for_each_array_run(b, v, area, rows, [&](const u8* at, i32 x, i32 y, u32 count) {
            const u32 bytes = conversion.format.bytes;
            if (!conversion.same) {
                with_format(conversion.format.format, [&](auto tag) {
                    write_converted<tag.value>(b, v.bitmap, x, y, count, at, conversion.alpha);
                });
            } else if (u8* row = chunky::row(b, v.bitmap, static_cast<u32>(x),
                                             static_cast<u32>(y), count)) {
                __builtin_memmove(row, at, u64{count} * bytes);
            }
        }));
}

u32 read_array(Bus& b, const Rules& rules, const PixelArray& to, const Target& from) {
    const raster::RastPortView v = load_view(b, rules, from.rp);
    const Conversion conversion = Conversion::of(to.format, rules.alpha, v.bitmap);
    if (!v.ok || to.memory == 0 || conversion.format.bytes == 0) {
        return 0;
    }
    const Area area = area_of(v, from);
    const Rows rows(to, conversion.format.bytes, area, v, from);
    return for_each_array_run(b, v, area, rows, [&](u8* at, i32 x, i32 y, u32 count) {
        const u32 bytes = conversion.format.bytes;
        if (!conversion.same) {
            with_format(conversion.format.format, [&](auto tag) {
                read_converted<tag.value>(b, v.bitmap, x, y, count, at, conversion.alpha);
            });
        } else if (const u8* row = chunky::row(b, v.bitmap, static_cast<u32>(x),
                                               static_cast<u32>(y), count)) {
            __builtin_memmove(at, row, u64{count} * bytes);
        }
    });
}

u32 write_indexed(Graphics& graphics, Bus& b, const Rules& rules, const PixelArray& from,
                  u32 table, const Target& to) {
    const Canvas canvas(graphics, b, rules, to.rp);
    const raster::RastPortView& v = canvas.v;
    if (!v.ok || from.memory == 0 || table == 0) {
        return 0;
    }
    const Area area = area_of(v, to);
    const Rows rows(from, 1, area, v, to);
    return canvas.drawn(
        area, for_each_array_run(b, v, area, rows, [&](const u8* at, i32 x, i32 y, u32 count) {
            write_colours(b, v.bitmap, x, y, count, rules.alpha,
                          [&b, at, table](u32 i) { return b.r32(table + u32{at[i]} * 4); });
        }));
}

u32 scale_array(Graphics& graphics, Bus& b, const Rules& rules, const PixelArray& from, u32 width,
                u32 height, const Target& to) {
    const Canvas canvas(graphics, b, rules, to.rp);
    const raster::RastPortView& v = canvas.v;
    const Conversion conversion = Conversion::of(from.format, rules.alpha, v.bitmap);
    const u32 bytes = conversion.format.bytes;
    if (!v.ok || from.memory == 0 || bytes == 0 || width == 0 || height == 0) {
        return 0;
    }
    const Area area = area_of(v, to);
    const i32 left = to.x + v.origin_x;
    const i32 top = to.y + v.origin_y;
    u32 done = 0;
    with_format(conversion.format.format, [&](auto tag) {
        bool in_memory = true;
        for (i32 y = area.y0; y <= area.y1 && in_memory; ++y) {
            ShownRow shown(b, v, y);
            const u64 row = from.y + offset_of(y, top) * height / to.height;
            for (i32 x = area.x0; x <= area.x1 && in_memory; ++x) {
                if (!shown.shows(x)) {
                    continue;
                }
                const u64 column = from.x + offset_of(x, left) * width / to.width;
                const u8* const at =
                    array_row(b, from.memory, from.bytes_per_row, row, column * bytes, bytes);
                in_memory = at != nullptr;
                if (in_memory) {
                    const u32 pixel = pixel_at<tag.value>(at);
                    const u32 stored = kHasPens<tag.value>
                                           ? stored_pen(v.bitmap, pixel)
                                           : stored_colour(v.bitmap, pixel, conversion.alpha);
                    store_at(b, v.bitmap, x, y, stored);
                    ++done;
                }
            }
        }
    });
    return canvas.drawn(area, done);
}

u32 write_components(Graphics& graphics, Bus& b, const Rules& rules, const ComponentArray& from,
                     const Target& to) {
    const Canvas canvas(graphics, b, rules, to.rp);
    const raster::RastPortView& v = canvas.v;
    if (!v.ok || !has_colours(v.bitmap)) {
        return 0;
    }
    const Area area = area_of(v, to);
    u32 done = 0;
    for (i32 y = area.y0; y <= area.y1 && b.ok(); ++y) {
        const u8* rows[3];
        for (u32 c = 0; c < 3; ++c) {
            rows[c] = Rows(from, c, area, v, to)(b, y);
        }
        if (rows[0] == nullptr || rows[1] == nullptr || rows[2] == nullptr) {
            break;
        }
        done += for_each_run(b, v, area, y, [&](i32 x, u32 count) {
            const u64 first = u64{static_cast<u32>(x - area.x0)} * from.distance;
            with_format(array_format(v.bitmap.fmt), [&](auto tag) {
                write_run(b, v.bitmap, x, y, count,
                          [red = rows[0] + first, green = rows[1] + first, blue = rows[2] + first,
                           distance = u64{from.distance}](u32 i) {
                              constexpr const ArrayFormatInfo& kOwn = info_of(decltype(tag)::value);
                              const u64 at = i * distance;
                              return encode(kOwn, 0xFF000000) | placed(kOwn.red, red[at]) |
                                     placed(kOwn.green, green[at]) | placed(kOwn.blue, blue[at]);
                          });
            });
        });
    }
    return canvas.drawn(area, done);
}

u32 read_components(Bus& b, const Rules& rules, const ComponentArray& to, const Target& from) {
    const raster::RastPortView v = load_view(b, rules, from.rp);
    if (!v.ok || !has_colours(v.bitmap)) {
        return 0;
    }
    const Area area = area_of(v, from);
    u32 done = 0;
    for (i32 y = area.y0; y <= area.y1 && b.ok(); ++y) {
        u8* rows[3];
        for (u32 c = 0; c < 3; ++c) {
            rows[c] = Rows(to, c, area, v, from)(b, y);
        }
        if (rows[0] == nullptr || rows[1] == nullptr || rows[2] == nullptr) {
            break;
        }
        done += for_each_run(b, v, area, y, [&](i32 x, u32 count) {
            const u64 first = u64{static_cast<u32>(x - area.x0)} * to.distance;
            with_format(array_format(v.bitmap.fmt), [&](auto tag) {
                read_run(b, v.bitmap, x, y, count,
                         [red = rows[0] + first, green = rows[1] + first, blue = rows[2] + first,
                          distance = u64{to.distance}](u32 i, u32 stored) {
                             constexpr const ArrayFormatInfo& kOwn = info_of(decltype(tag)::value);
                             const u64 at = i * distance;
                             red[at] = static_cast<u8>(taken(kOwn.red, stored));
                             green[at] = static_cast<u8>(taken(kOwn.green, stored));
                             blue[at] = static_cast<u8>(taken(kOwn.blue, stored));
                         });
            });
        });
    }
    return done;
}

u32 fill(Graphics& graphics, Bus& b, const Rules& rules, const Target& to, u32 argb) {
    const Canvas canvas(graphics, b, rules, to.rp);
    const raster::RastPortView& v = canvas.v;
    if (!v.ok) {
        return 0;
    }
    const Area area = area_of(v, to);
    if (empty(area)) {
        return 0;
    }
    // A pen is looked up once for the whole area.
    const u32 stored = stored_colour(v.bitmap, argb, rules.alpha);
    if (v.clip.region == 0 &&
        raster::accel_fill(v.bitmap, static_cast<u32>(area.x0), static_cast<u32>(area.y0),
                           width_of(area), height_of(area), stored)) {
        return canvas.drawn(area, width_of(area) * height_of(area));
    }
    u32 done = 0;
    for (i32 y = area.y0; y <= area.y1 && b.ok(); ++y) {
        done += for_each_run(b, v, area, y, [&](i32 x, u32 count) {
            write_run(b, v.bitmap, x, y, count, [stored](u32) { return stored; });
        });
    }
    return canvas.drawn(area, done);
}

u32 invert(Graphics& graphics, Bus& b, const Rules& rules, const Target& to) {
    const Canvas canvas(graphics, b, rules, to.rp);
    const raster::RastPortView& v = canvas.v;
    if (!v.ok) {
        return 0;
    }
    const Area area = area_of(v, to);
    u32 done = 0;
    for (i32 y = area.y0; y <= area.y1 && b.ok(); ++y) {
        done += for_each_run(b, v, area, y, [&](i32 x, u32 count) {
            if (v.bitmap.deep) {
                chunky::complement(b, v.bitmap, x, y, i64{x} + count - 1, y, 0xFF);
                return;
            }
            write_run(b, v.bitmap, x, y, count, [&](u32 i) {
                return raster::read_pixel(b, v.bitmap, x + static_cast<i32>(i), y) ^ 0xFF;
            });
        });
    }
    return canvas.drawn(area, done);
}

u32 move(Graphics& graphics, Bus& b, const Rules& rules, i32 x, i32 y, const Target& to) {
    const Canvas canvas(graphics, b, rules, to.rp);
    const raster::RastPortView& v = canvas.v;
    if (!v.ok) {
        return 0;
    }
    const Area area = area_of(v, to);
    const Shift shift{i64{to.x} - x, i64{to.y} - y};
    return canvas.drawn(
        area, copy_area(b, v, area, v.bitmap, shift,
                        [&](i32 from_x, i32 from_y, i32 at_x, i32 at_y, u32 count) {
                            const StoredRow from(b, v.bitmap, from_x, from_y, count);
                            const StoredRow at(b, v.bitmap, at_x, at_y, count);
                            for (u32 n = 0; from.there() && at.there() && n < count; ++n) {
                                const u32 i = shift.from_right() ? count - 1 - n : n;
                                at.put(i, from.get(i));
                            }
                            return count;
                        }));
}

bool copy_transparent(Graphics& graphics, Bus& b, const Rules& rules, u32 bitmap, i32 x, i32 y,
                      u32 pen, const Target& to) {
    const Canvas canvas(graphics, b, rules, to.rp);
    const raster::RastPortView& v = canvas.v;
    raster::Bitmap from{};
    if (!v.ok || bitmap == 0 ||
        !raster::load_bitmap(b, bitmap, from, raster::kMaxBlitBytesPerRow,
                             raster::kMaxBlitRows)) {
        return false;
    }
    // A bitmap without colours of its own has the pens of the one it goes to.
    if (from.deep && from.palette == nullptr) {
        from.palette = v.bitmap.palette;
    }
    const bool colours = has_colours(from);
    const u32 compared = colours ? 0x00FFFFFF : 0xFFFFFFFF;
    const u32 clear = stored_pen(from, pen) & compared;
    const Area area = area_of(v, to);
    const Shift shift{i64{to.x} + v.origin_x - x, i64{to.y} + v.origin_y - y};
    const u32 done = copy_area(
        b, v, area, from, shift, [&](i32 from_x, i32 from_y, i32 at_x, i32 at_y, u32 count) {
            const StoredRow source(b, from, from_x, from_y, count);
            const StoredRow at(b, v.bitmap, at_x, at_y, count);
            u32 drawn = 0;
            for (u32 n = 0; source.there() && at.there() && n < count; ++n) {
                const u32 i = shift.from_right() ? count - 1 - n : n;
                const u32 stored = source.get(i);
                if ((stored & compared) == clear) {
                    continue;
                }
                at.put(i, colours ? stored_colour(v.bitmap, colour_of(from, stored), rules.alpha)
                                  : stored_pen(v.bitmap, stored));
                ++drawn;
            }
            return drawn;
        });
    canvas.drawn(area, done);
    return b.ok();
}

void extract_colour(Graphics& graphics, Bus& b, const Rules& rules, u32 rgb, u32 mask,
                    const Target& from) {
    const raster::RastPortView v = load_view(b, rules, from.rp);
    const DrawLock lock(graphics, 0, mask);
    if (!lock || !v.ok || mask == 0) {
        return;
    }
    const u32 bytes_per_row = b.r16(mask + ndk::bm_BytesPerRow);
    const u32 rows = b.r16(mask + ndk::bm_Rows);
    const u32 plane = b.r32(mask + ndk::bm_Planes);
    if (!b.ok() || plane == 0 || bytes_per_row == 0) {
        return;
    }
    const Area area = area_of(v, from);
    const i64 mask_width = static_cast<i64>(bytes_per_row) * 8;
    for (i32 y = area.y0; y <= area.y1 && static_cast<u32>(y) < rows && b.ok(); ++y) {
        ShownRow row(b, v, y);
        for (i32 x = area.x0; x <= area.x1 && x < mask_width; ++x) {
            const bool match =
                row.shows(x) &&
                (colour_of(v.bitmap, stored_at(b, v.bitmap, x, y)) & 0xFFFFFF) == rgb;
            const u32 at = plane + static_cast<u32>(y) * bytes_per_row + (static_cast<u32>(x) >> 3);
            const u32 bit = 0x80u >> (static_cast<u32>(x) & 7);
            const u32 byte = b.r8(at);
            b.w8(at, match ? (byte | bit) : (byte & ~bit));
        }
    }
}

void write_pixel(Graphics& graphics, Bus& b, const Rules& rules, u32 rp, i32 x, i32 y, u32 argb) {
    const Canvas canvas(graphics, b, rules, rp);
    const raster::RastPortView& v = canvas.v;
    const i32 at_x = x + v.origin_x;
    const i32 at_y = y + v.origin_y;
    if (v.ok && (v.bitmap.deep || rules.writes_planar_pixel) &&
        inside(b, v.bitmap, v.clip, at_x, at_y)) {
        store_at(b, v.bitmap, at_x, at_y, stored_colour(v.bitmap, argb, rules.alpha));
        canvas.drawn(Area{at_x, at_y, at_x, at_y}, 1);
    }
}

u32 read_pixel(Bus& b, const Rules& rules, u32 rp, i32 x, i32 y) {
    const raster::RastPortView v = load_view(b, rules, rp);
    const i32 at_x = x + v.origin_x;
    const i32 at_y = y + v.origin_y;
    if (!v.ok || !inside(b, v.bitmap, v.clip, at_x, at_y)) {
        return kAllOnes;
    }
    const u32 stored = stored_at(b, v.bitmap, at_x, at_y);
    if (rules.reads_pens && !has_colours(v.bitmap)) {
        return stored;
    }
    const u32 colour = colour_of(v.bitmap, stored);
    return rules.alpha == Alpha::Kept ? colour : colour & 0xFFFFFF;
}

}
