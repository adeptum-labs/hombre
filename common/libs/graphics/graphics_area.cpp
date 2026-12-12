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

#include "graphics_internal.hpp"

namespace hombre {

using namespace graphics_detail;

namespace {

// --- area fill ---------------------------------------------------------------

// struct AreaInfo
constexpr u32 ai_VctrTbl = 0;
constexpr u32 ai_VctrPtr = 4;
constexpr u32 ai_FlagTbl = 8;
constexpr u32 ai_FlagPtr = 12;
constexpr u32 ai_Count = 16;
constexpr u32 ai_MaxCount = 18;
constexpr u32 ai_FirstX = 20;
constexpr u32 ai_FirstY = 22;

// What each vector of the table is: the first point of a polygon, a
// further point, or the centre and then the radii of an ellipse.
constexpr u8 kAreaMove = 1;
constexpr u8 kAreaDraw = 0;
constexpr u8 kAreaEllipse = 2;
constexpr u8 kAreaRadii = 3;

// The most vectors one AreaEnd fills, and the longest polygon it takes.
constexpr u32 kMaxAreaVectors = 1024;
constexpr u32 kMaxPolygon = 256;

// A line of an area fill's edge, pixel by pixel through its pattern.
void fill_area_line(Bus& b, const View& v, const AreaFill& f, i32 x0, i32 y0, i32 x1, i32 y1,
                    Rect& dirty) {
    if (f.pattern == 0) {
        dirty = unite(dirty, raster::draw_line(b, v.bitmap, v.clip, x0, y0, x1, y1, f.pen));
        return;
    }
    const i32 dx = x1 > x0 ? x1 - x0 : x0 - x1;
    const i32 dy = y1 > y0 ? y1 - y0 : y0 - y1;
    const i32 sx = x0 < x1 ? 1 : -1;
    const i32 sy = y0 < y1 ? 1 : -1;
    i32 err = dx - dy;
    for (i32 x = x0, y = y0;; ) {
        fill_area_span(b, v, f, y, x, x, dirty);
        if (x == x1 && y == y1) {
            break;
        }
        const i32 e2 = 2 * err;
        if (e2 > -dy) {
            err -= dy;
            x += sx;
        }
        if (e2 < dx) {
            err += dx;
            y += sy;
        }
    }
}

// Fills the polygon of n points (bitmap coordinates) by the even-odd rule,
// its edges included: a shape too thin to hold a pixel between its edges,
// or one that runs out and back along the same line, still shows whole.
void fill_polygon(Bus& b, const View& v, const i32* xs, const i32* ys, u32 n,
                  const AreaFill& fill, Rect& dirty) {
    if (n < 2) {
        return;
    }
    for (u32 i = 0; i < n; ++i) {
        const u32 j = (i + 1) % n;
        fill_area_line(b, v, fill, xs[i], ys[i], xs[j], ys[j], dirty);
    }
    if (n < 3) {
        return;
    }
    i32 top = ys[0];
    i32 bottom = ys[0];
    for (u32 i = 1; i < n; ++i) {
        top = ys[i] < top ? ys[i] : top;
        bottom = ys[i] > bottom ? ys[i] : bottom;
    }
    top = top < v.clip.y0 ? v.clip.y0 : top;
    bottom = bottom > v.clip.y1 ? v.clip.y1 : bottom;
    for (i32 y = top; y <= bottom; ++y) {
        i32 cross[kMaxPolygon];
        u32 count = 0;
        for (u32 i = 0; i < n && count < kMaxPolygon; ++i) {
            const u32 j = (i + 1) % n;
            const i32 ya = ys[i];
            const i32 yb = ys[j];
            if (ya == yb) {
                continue;
            }
            const bool upward = ya < yb;
            const i32 y0 = upward ? ya : yb;
            const i32 y1 = upward ? yb : ya;
            if (y < y0 || y >= y1) {
                continue;
            }
            const i32 x0 = upward ? xs[i] : xs[j];
            const i32 x1 = upward ? xs[j] : xs[i];
            cross[count++] = x0 + static_cast<i32>((static_cast<i64>(x1 - x0) * (y - y0)) /
                                                   (y1 - y0));
        }
        for (u32 i = 1; i < count; ++i) {
            const i32 key = cross[i];
            u32 k = i;
            while (k > 0 && cross[k - 1] > key) {
                cross[k] = cross[k - 1];
                --k;
            }
            cross[k] = key;
        }
        for (u32 i = 0; i + 1 < count; i += 2) {
            fill_area_span(b, v, fill, y, cross[i], cross[i + 1], dirty);
        }
    }
    // The bottom edge rows and lowest points the half-open rule leaves
    // out, so the outline and the fill meet.
    for (u32 i = 0; i < n; ++i) {
        if (ys[i] >= v.clip.y0 && ys[i] <= v.clip.y1) {
            fill_area_span(b, v, fill, ys[i], xs[i], xs[i], dirty);
        }
        const u32 j = (i + 1) % n;
        if (ys[i] == ys[j] && ys[i] >= v.clip.y0 && ys[i] <= v.clip.y1) {
            const i32 a = xs[i] < xs[j] ? xs[i] : xs[j];
            const i32 c = xs[i] < xs[j] ? xs[j] : xs[i];
            fill_area_span(b, v, fill, ys[i], a, c, dirty);
        }
    }
}

// The points of an ellipse with radii a and b around (cx, cy), one call of
// visit(y, x_left, x_right) per row of the outline, top to bottom.
template <typename Visit>
void ellipse_rows(i32 cx, i32 cy, i32 a, i32 rb, Visit visit) {
    if (a < 0 || rb < 0) {
        return;
    }
    if (rb == 0) {
        visit(cy, cx - a, cx + a);
        return;
    }
    const i64 a2 = static_cast<i64>(a) * a;
    const i64 b2 = static_cast<i64>(rb) * rb;
    for (i32 dy = -rb; dy <= rb; ++dy) {
        // The widest x with x^2/a^2 + dy^2/b^2 <= 1.
        const i64 rest = a2 * (b2 - static_cast<i64>(dy) * dy);
        i64 x = 0;
        while ((x + 1) * (x + 1) * b2 <= rest) {
            ++x;
        }
        visit(cy + dy, cx - static_cast<i32>(x), cx + static_cast<i32>(x));
    }
}

// The ellipses one AreaEnd fills together.
struct AreaEllipseShape {
    i32 cx, cy, a, b;
};
constexpr u32 kMaxAreaEllipses = 64;

// Fills the ellipses together by the even-odd rule, as one area: an
// ellipse inside another leaves a hole, so two make a ring.
void fill_ellipses(Bus& b, const View& v, const AreaEllipseShape* shapes, u32 count,
                   const AreaFill& fill, Rect& dirty) {
    if (count == 0) {
        return;
    }
    i32 top = shapes[0].cy - shapes[0].b;
    i32 bottom = shapes[0].cy + shapes[0].b;
    for (u32 i = 1; i < count; ++i) {
        top = shapes[i].cy - shapes[i].b < top ? shapes[i].cy - shapes[i].b : top;
        bottom = shapes[i].cy + shapes[i].b > bottom ? shapes[i].cy + shapes[i].b : bottom;
    }
    top = top < v.clip.y0 ? v.clip.y0 : top;
    bottom = bottom > v.clip.y1 ? v.clip.y1 : bottom;
    for (i32 y = top; y <= bottom; ++y) {
        // Each ellipse the row crosses gives where its span starts and
        // where the pixel after it is; filling between alternate ones is
        // the even-odd rule.
        i32 edges[kMaxAreaEllipses * 2];
        u32 n = 0;
        for (u32 i = 0; i < count; ++i) {
            const AreaEllipseShape& e = shapes[i];
            const i32 dy = y - e.cy;
            if (dy < -e.b || dy > e.b) {
                continue;
            }
            i32 x = e.a;
            if (e.b != 0) {
                const i64 a2 = static_cast<i64>(e.a) * e.a;
                const i64 b2 = static_cast<i64>(e.b) * e.b;
                const i64 rest = a2 * (b2 - static_cast<i64>(dy) * dy);
                i64 w = 0;
                while ((w + 1) * (w + 1) * b2 <= rest) {
                    ++w;
                }
                x = static_cast<i32>(w);
            }
            edges[n++] = e.cx - x;
            edges[n++] = e.cx + x + 1;
        }
        for (u32 i = 1; i < n; ++i) {
            const i32 key = edges[i];
            u32 k = i;
            while (k > 0 && edges[k - 1] > key) {
                edges[k] = edges[k - 1];
                --k;
            }
            edges[k] = key;
        }
        for (u32 i = 0; i + 1 < n; i += 2) {
            fill_area_span(b, v, fill, y, edges[i], edges[i + 1] - 1, dirty);
        }
    }
}

void outline_polygon(Bus& b, const View& v, const i32* xs, const i32* ys, u32 n, u32 pen,
                     Rect& dirty) {
    for (u32 i = 0; i + 1 < n || (n > 2 && i < n); ++i) {
        const u32 j = (i + 1) % n;
        dirty = unite(dirty, raster::draw_line(b, v.bitmap, v.clip, xs[i], ys[i], xs[j], ys[j],
                                               pen));
        if (n <= 2) {
            break;
        }
    }
}

}

void GraphicsNatives::init_area(void*, Machine& m) {
    Bus b(m);
    const u32 ai = m.cpu.a[0];
    const u32 table = m.cpu.a[1];
    const u32 max = m.cpu.d[0] & 0xFFFF;
    if (ai == 0) {
        return;
    }
    b.w32(ai + ai_VctrTbl, table);
    b.w32(ai + ai_VctrPtr, table);
    b.w32(ai + ai_FlagTbl, table + max * 4);
    b.w32(ai + ai_FlagPtr, table + max * 4);
    b.w16(ai + ai_Count, 0);
    b.w16(ai + ai_MaxCount, max);
    b.w16(ai + ai_FirstX, 0);
    b.w16(ai + ai_FirstY, 0);
}

// Appends a vector to the AreaInfo of rp: 0, or -1 when it is full.
i32 GraphicsNatives::add_vector(Bus& b, u32 rp, i32 x, i32 y, u8 kind) {
    const u32 ai = b.r32(rp + ndk::rp_AreaInfo);
    if (ai == 0 || !b.ok()) {
        return -1;
    }
    const u32 count = b.r16(ai + ai_Count);
    if (count >= b.r16(ai + ai_MaxCount)) {
        return -1;
    }
    const u32 table = b.r32(ai + ai_VctrTbl);
    const u32 flags = b.r32(ai + ai_FlagTbl);
    b.w16(table + count * 4, static_cast<u32>(x));
    b.w16(table + count * 4 + 2, static_cast<u32>(y));
    b.w8(flags + count, kind);
    b.w16(ai + ai_Count, count + 1);
    b.w32(ai + ai_VctrPtr, table + (count + 1) * 4);
    b.w32(ai + ai_FlagPtr, flags + count + 1);
    if (kind == kAreaMove) {
        b.w16(ai + ai_FirstX, static_cast<u32>(x));
        b.w16(ai + ai_FirstY, static_cast<u32>(y));
    }
    b.w16(rp + ndk::rp_cp_x, static_cast<u32>(x));
    b.w16(rp + ndk::rp_cp_y, static_cast<u32>(y));
    return b.ok() ? 0 : -1;
}

void GraphicsNatives::area_move(void*, Machine& m) {
    Bus b(m);
    native::set_result(m, static_cast<u32>(add_vector(b, m.cpu.a[1],
                                                      static_cast<i16>(m.cpu.d[0]),
                                                      static_cast<i16>(m.cpu.d[1]), kAreaMove)));
}

void GraphicsNatives::area_draw(void*, Machine& m) {
    Bus b(m);
    native::set_result(m, static_cast<u32>(add_vector(b, m.cpu.a[1],
                                                      static_cast<i16>(m.cpu.d[0]),
                                                      static_cast<i16>(m.cpu.d[1]), kAreaDraw)));
}

void GraphicsNatives::area_ellipse(void*, Machine& m) {
    Bus b(m);
    const u32 rp = m.cpu.a[1];
    const u32 ai = b.r32(rp + ndk::rp_AreaInfo);
    if (ai == 0 || b.r16(ai + ai_Count) + 2 > b.r16(ai + ai_MaxCount)) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    add_vector(b, rp, static_cast<i16>(m.cpu.d[0]), static_cast<i16>(m.cpu.d[1]),
               kAreaEllipse);
    const i32 r = add_vector(b, rp, static_cast<i16>(m.cpu.d[2]),
                             static_cast<i16>(m.cpu.d[3]), kAreaRadii);
    native::set_result(m, static_cast<u32>(r));
}

// Fills every polygon and ellipse gathered since the last AreaEnd with
// the A pen, outlines them with the outline pen when AREAOUTLINE is
// set, and empties the table.
void GraphicsNatives::area_end(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 rp = m.cpu.a[1];
    const u32 ai = b.r32(rp + ndk::rp_AreaInfo);
    if (rp == 0 || ai == 0 || !b.ok()) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    // Where the lock cannot be had the table empties and nothing fills.
    const DrawLock lock(g, rp);
    const View v = lock ? raster::load_rastport(b, rp) : View{};
    u32 count = b.r16(ai + ai_Count);
    count = count > kMaxAreaVectors ? kMaxAreaVectors : count;
    const u32 table = b.r32(ai + ai_VctrTbl);
    const u32 flags = b.r32(ai + ai_FlagTbl);
    const AreaFill fill = area_fill(b, rp, v);
    const u32 outline = b.r8(rp + ndk::rp_AOlPen);
    const bool outlined = (b.r16(rp + ndk::rp_Flags) & ndk::AREAOUTLINE) != 0;
    Rect dirty{0, 0, -1, -1};
    i32 xs[kMaxPolygon];
    i32 ys[kMaxPolygon];
    u32 n = 0;
    AreaEllipseShape ellipses[kMaxAreaEllipses];
    u32 ellipse_count = 0;
    auto flush = [&]() {
        if (n > 0 && v.ok) {
            fill_polygon(b, v, xs, ys, n, fill, dirty);
            if (outlined) {
                outline_polygon(b, v, xs, ys, n, outline, dirty);
            }
        }
        n = 0;
    };
    for (u32 i = 0; i < count && b.ok(); ++i) {
        const u8 kind = static_cast<u8>(b.r8(flags + i));
        const i32 x = static_cast<i16>(b.r16(table + i * 4)) + v.origin_x;
        const i32 y = static_cast<i16>(b.r16(table + i * 4 + 2)) + v.origin_y;
        if (kind == kAreaEllipse && i + 1 < count) {
            flush();
            const i32 ra = static_cast<i16>(b.r16(table + (i + 1) * 4));
            const i32 rb = static_cast<i16>(b.r16(table + (i + 1) * 4 + 2));
            if (ellipse_count < kMaxAreaEllipses && ra >= 0 && rb >= 0) {
                ellipses[ellipse_count++] = AreaEllipseShape{x, y, ra, rb};
            }
            ++i;
            continue;
        }
        if (kind == kAreaMove) {
            flush();
        }
        if (n < kMaxPolygon) {
            xs[n] = x;
            ys[n] = y;
            ++n;
        }
    }
    flush();
    if (v.ok) {
        fill_ellipses(b, v, ellipses, ellipse_count, fill, dirty);
        for (u32 e = 0; outlined && e < ellipse_count; ++e) {
            const AreaEllipseShape& s = ellipses[e];
            ellipse_rows(s.cx, s.cy, s.a, s.b, [&](i32 row, i32 x0, i32 x1) {
                fill_span(b, v, row, x0, x0, outline, dirty);
                fill_span(b, v, row, x1, x1, outline, dirty);
            });
        }
    }
    b.w16(ai + ai_Count, 0);
    b.w32(ai + ai_VctrPtr, table);
    b.w32(ai + ai_FlagPtr, flags);
    if (b.ok() && v.ok) {
        report(g.display_, m, v, dirty);
    }
    native::set_result(m, 0);
}

// Flood(rp A1, mode D2, x D0, y D1): fills the pixels that join the
// start point along rows and columns, with mode 0 those not of the
// outline pen and with mode 1 those of the start point's pen, as an
// area fill paints; FALSE for a start point that cannot be drawn. Needs
// no TmpRas.
void GraphicsNatives::flood(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 rp = m.cpu.a[1];
    const DrawLock lock(g, rp);
    const View v = rp != 0 && lock ? raster::load_rastport(b, rp) : View{};
    const i32 start_x = static_cast<i16>(m.cpu.d[0]) + v.origin_x;
    const i32 start_y = static_cast<i16>(m.cpu.d[1]) + v.origin_y;
    const bool one_pen = m.cpu.d[2] != 0;
    if (!v.ok || !drawable(b, v, start_x, start_y)) {
        native::set_result(m, 0);
        return;
    }
    const AreaFill fill = area_fill(b, rp, v);
    const u32 matched = one_pen ? raster::read_pixel(b, v.bitmap, start_x, start_y)
                                : b.r8(rp + ndk::rp_AOlPen);
    const i32 width = static_cast<i32>(raster::pixel_width(v.bitmap));
    const i32 height = static_cast<i32>(v.bitmap.rows);
    // The pixels already filled, which match no more whatever their pen.
    std::vector<bool> done(static_cast<usize>(width) * static_cast<usize>(height));
    const auto open = [&](i32 x, i32 y) {
        return drawable(b, v, x, y) && !done[static_cast<usize>(y) * width + x] &&
               (raster::read_pixel(b, v.bitmap, x, y) == matched) == one_pen;
    };
    struct Point {
        i32 x;
        i32 y;
    };
    std::vector<Point> seeds{{start_x, start_y}};
    Rect dirty{0, 0, -1, -1};
    while (!seeds.empty() && b.ok()) {
        const Point seed = seeds.back();
        seeds.pop_back();
        if (!open(seed.x, seed.y)) {
            continue;
        }
        i32 left = seed.x;
        i32 right = seed.x;
        while (open(left - 1, seed.y)) {
            --left;
        }
        while (open(right + 1, seed.y)) {
            ++right;
        }
        for (i32 x = left; x <= right; ++x) {
            done[static_cast<usize>(seed.y) * width + x] = true;
        }
        fill_area_span(b, v, fill, seed.y, left, right, dirty);
        // One seed for every run of open pixels above and below.
        for (const i32 y : {seed.y - 1, seed.y + 1}) {
            bool in_run = false;
            for (i32 x = left; x <= right; ++x) {
                const bool is_open = open(x, y);
                if (is_open && !in_run) {
                    seeds.push_back({x, y});
                }
                in_run = is_open;
            }
        }
    }
    if (b.ok()) {
        report(g.display_, m, v, dirty);
    }
    native::set_result(m, b.ok() ? 1 : 0);
}

// The outline of an ellipse in the A pen.
void GraphicsNatives::draw_ellipse(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 rp = m.cpu.a[1];
    const DrawLock lock(g, rp);
    if (!lock) {
        return;
    }
    const View v = raster::load_rastport(b, rp);
    if (!v.ok) {
        return;
    }
    const i32 cx = static_cast<i16>(m.cpu.d[0]) + v.origin_x;
    const i32 cy = static_cast<i16>(m.cpu.d[1]) + v.origin_y;
    const i32 ra = static_cast<i16>(m.cpu.d[2]);
    const i32 rb = static_cast<i16>(m.cpu.d[3]);
    const u32 pen = b.r8(rp + ndk::rp_FgPen);
    Rect dirty{0, 0, -1, -1};
    i32 prev_left = 0;
    i32 prev_right = 0;
    bool first = true;
    ellipse_rows(cx, cy, ra, rb, [&](i32 row, i32 x0, i32 x1) {
        if (first || row == cy + rb) {
            // The top and bottom rows are drawn whole.
            fill_span(b, v, row, x0, x1, pen, dirty);
        } else {
            // Each side runs from this row's edge to the one above, so a
            // steep part of the outline has no gaps.
            fill_span(b, v, row, x0 < prev_left ? x0 : prev_left,
                      x0 < prev_left ? prev_left - 1 : x0, pen, dirty);
            fill_span(b, v, row, x1 > prev_right ? prev_right + 1 : x1,
                      x1 > prev_right ? x1 : prev_right, pen, dirty);
        }
        prev_left = x0;
        prev_right = x1;
        first = false;
    });
    if (b.ok()) {
        report(g.display_, m, v, dirty);
    }
}

// A TmpRas only records its buffer: fills need no scratch plane here.
void GraphicsNatives::init_tmp_ras(void*, Machine& m) {
    Bus b(m);
    const u32 tr = m.cpu.a[0];
    if (tr != 0) {
        b.w32(tr, m.cpu.a[1]);
        b.w32(tr + 4, m.cpu.d[0]);
    }
    native::set_result(m, tr);
}

}
