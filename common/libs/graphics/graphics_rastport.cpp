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

#include "../tags.hpp"

namespace hombre {

using namespace graphics_detail;

namespace {

// graphics' gated functions.
constexpr FunctionDef kInitRastPort{graphics_lvo::InitRastPort, "InitRastPort",
                                    GraphicsNatives::init_rastport, 1, {Reg::A1}, false, 0, true};
constexpr FunctionDef kSetAPen{graphics_lvo::SetAPen, "SetAPen", GraphicsNatives::set_apen, 2,
                               {Reg::A1, Reg::D0}, false, 0, true};
constexpr FunctionDef kSetBPen{graphics_lvo::SetBPen, "SetBPen", GraphicsNatives::set_bpen, 2,
                               {Reg::A1, Reg::D0}, false, 0, true};
constexpr FunctionDef kSetDrMd{graphics_lvo::SetDrMd, "SetDrMd", GraphicsNatives::set_drmd, 2,
                               {Reg::A1, Reg::D0}, false, 0, true};
constexpr FunctionDef kMove{graphics_lvo::Move, "Move", GraphicsNatives::move, 3,
                            {Reg::A1, Reg::D0, Reg::D1}, false, 0, true};
constexpr FunctionDef kRectFill{graphics_lvo::RectFill, "RectFill", GraphicsNatives::rect_fill, 5,
                                {Reg::A1, Reg::D0, Reg::D1, Reg::D2, Reg::D3}, false, 0, true};
constexpr FunctionDef kDraw{graphics_lvo::Draw, "Draw", GraphicsNatives::draw, 3,
                            {Reg::A1, Reg::D0, Reg::D1}, false, 0, true};
constexpr FunctionDef kScrollRaster{graphics_lvo::ScrollRaster, "ScrollRaster",
                                    GraphicsNatives::scroll_raster, 7,
                                    {Reg::A1, Reg::D0, Reg::D1, Reg::D2, Reg::D3, Reg::D4,
                                     Reg::D5},
                                    false, 0, true};
constexpr FunctionDef kSetSoftStyle{graphics_lvo::SetSoftStyle, "SetSoftStyle",
                                    GraphicsNatives::set_soft_style, 3,
                                    {Reg::A1, Reg::D0, Reg::D1}, false, 0, true};

// Reads or writes a width by height block of pens, one byte a pen, rows
// modulo bytes apart, at x, y of the RastPort. Pixels outside the bitmap or
// its clip are skipped; read ones there are left as they are in the array.
// The number of pixels the block holds, 0 when it cannot be written for a
// lock another task holds.
u32 pixel_array(Bus& b, Graphics& g, const DisplayState* display, Machine& m, u32 rp, i32 x0,
                i32 y0, i32 width, i32 height, u32 array, u32 modulo, bool write) {
    if (rp == 0 || array == 0 || width <= 0 || height <= 0) {
        return 0;
    }
    const DrawLock lock(g, write ? rp : 0);
    if (!lock) {
        return 0;
    }
    const View v = raster::load_rastport(b, rp);
    if (!v.ok) {
        return 0;
    }
    Rect changed{0, 0, -1, -1};
    for (i32 row = 0; row < height && b.ok(); ++row) {
        u8* bytes = b.bytes_at(array + static_cast<u32>(row) * modulo, static_cast<u32>(width));
        if (bytes == nullptr) {
            break;
        }
        const i32 y = y0 + row + v.origin_y;
        for (i32 col = 0; col < width; ++col) {
            const i32 x = x0 + col + v.origin_x;
            if (!drawable(b, v, x, y)) {
                continue;
            }
            if (write) {
                raster::write_pixel(b, v.bitmap, x, y, bytes[col]);
                changed = unite(changed, Rect{x, y, x, y});
            } else {
                bytes[col] = static_cast<u8>(raster::read_pixel(b, v.bitmap, x, y));
            }
        }
    }
    if (write && changed.x1 >= changed.x0) {
        report(display, m, v, changed);
    }
    return static_cast<u32>(width) * static_cast<u32>(height);
}

}

void GraphicsNatives::clear_screen(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    Graphics& g = of(ctx);
    const u32 rp = m.cpu.a[1];
    if (rp == 0) {
        return;
    }
    Bus b(m);
    const DrawLock lock(g, rp);
    if (!lock) {
        return;
    }
    const View v = raster::load_rastport(b, rp);
    if (!v.ok) {
        return;
    }
    const raster::Pens p = pens(b, rp);
    const i32 x = cp_x(b, rp) + v.origin_x;
    const i32 y = cp_y(b, rp) + v.origin_y;
    Rect dirty = raster::fill_rect(b, v.bitmap, v.clip, Rect{x, y, v.clip.x1, y}, p.bg);
    dirty = unite(dirty, raster::fill_rect(b, v.bitmap, v.clip,
                                           Rect{v.clip.x0, y + 1, v.clip.x1, v.clip.y1},
                                           p.bg));
    if (b.ok()) {
        report(g.display_, m, v, dirty);
    }
}

// ClearEOL(rp A1): clears from the pen position to the right edge of the
// RastPort, over the rows a line of text there takes: TxHeight rows from
// TxBaseline above the pen's line. JAM2 clears to the B pen, every other
// mode to pen 0, through the RastPort's write mask. The pen stays put.
void GraphicsNatives::clear_eol(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    Graphics& g = of(ctx);
    const u32 rp = m.cpu.a[1];
    if (rp == 0) {
        return;
    }
    Bus b(m);
    const DrawLock lock(g, rp);
    if (!lock) {
        return;
    }
    const View v = raster::load_rastport(b, rp);
    if (!v.ok) {
        return;
    }
    const raster::Pens p = pens(b, rp);
    const u32 pen = (p.mode & ndk::JAM2) != 0 ? p.bg : 0;
    const i32 height = static_cast<i32>(b.r16(rp + ndk::rp_TxHeight));
    const i32 baseline = static_cast<i32>(b.r16(rp + ndk::rp_TxBaseline));
    const i32 top = cp_y(b, rp) - baseline + v.origin_y;
    const i32 left = cp_x(b, rp) + v.origin_x;
    const u8 mask = static_cast<u8>(b.r8(rp + ndk::rp_Mask));
    if (!b.ok() || height == 0) {
        return;
    }
    const Rect swath{left, top, v.clip.x1, top + height - 1};
    const Rect dirty = raster::fill_rect(b, v.bitmap, v.clip, swath, pen, mask);
    if (b.ok()) {
        report(g.display_, m, v, dirty);
    }
}

void GraphicsNatives::init_rastport(void* ctx, Machine& m) {
    of(ctx).init_rastport_body(m.cpu.a[1]);
}

void GraphicsNatives::set_rast(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    Graphics& g = of(ctx);
    const u32 rp = m.cpu.a[1];
    if (rp == 0) {
        return;
    }
    Bus b(m);
    const DrawLock lock(g, rp);
    if (!lock) {
        return;
    }
    const View v = raster::load_rastport(b, rp);
    if (!v.ok) {
        return;
    }
    const Rect dirty = raster::fill_rect(b, v.bitmap, v.clip,
                                    Rect{v.clip.x0, v.clip.y0, v.clip.x1, v.clip.y1},
                                    m.cpu.d[0]);
    if (b.ok()) {
        report(g.display_, m, v, dirty);
    }
}

void GraphicsNatives::move(void* ctx, Machine& m) {
    of(ctx).move_body(m.cpu.a[1], static_cast<i16>(m.cpu.d[0]),
                      static_cast<i16>(m.cpu.d[1]));
}

void GraphicsNatives::draw(void* ctx, Machine& m) {
    of(ctx).draw_line_body(m.cpu.a[1], static_cast<i16>(m.cpu.d[0]),
                           static_cast<i16>(m.cpu.d[1]));
}

// PolyDraw(rp A1, count D0, array A0): lines from the pen position
// through count points, WORD x and y pairs.
void GraphicsNatives::poly_draw(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 rp = m.cpu.a[1];
    const u32 array = m.cpu.a[0];
    const u32 count = m.cpu.d[0] & 0xFFFF;
    for (u32 i = 0; i < count && b.ok(); ++i) {
        const i32 x = static_cast<i16>(b.r16(array + i * 4));
        const i32 y = static_cast<i16>(b.r16(array + i * 4 + 2));
        if (b.ok()) {
            g.draw_line(rp, x, y);
        }
    }
}

void GraphicsNatives::rect_fill(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    of(ctx).rect_fill_body(m.cpu.a[1], static_cast<i16>(m.cpu.d[0]),
                           static_cast<i16>(m.cpu.d[1]), static_cast<i16>(m.cpu.d[2]),
                           static_cast<i16>(m.cpu.d[3]));
}

namespace {

// The call of a layer's backfill hook: the hook in A0, a RastPort of the same
// bitmap without a layer in A2 and in A1 the layer, the rectangle to fill in
// the bitmap, and where that lies in the layer.
constexpr u32 bfm_Layer = 0;
constexpr u32 bfm_Bounds = 4;
constexpr u32 bfm_OffsetX = 12;
constexpr u32 bfm_OffsetY = 16;
constexpr u32 BackFillMessage_SIZEOF = 20;
constexpr u32 h_Entry = 8;
constexpr u64 kBackFillBlocks = 1ull << 24;

// False once the program's run has ended.
bool call_backfill(Exec& exec, Machine& m, u32 hook, u32 rp, u32 message) {
    Bus b(m);
    const u32 entry = b.r32(hook + h_Entry);
    if (!b.ok() || m.cpu.exit != m68k::ExitReason::None || !exec.enter_nested_run()) {
        return false;
    }
    u32 d[8];
    u32 a[8];
    std::copy_n(m.cpu.d, 8, d);
    std::copy_n(m.cpu.a, 8, a);
    m.cpu.a[0] = hook;
    m.cpu.a[1] = message;
    m.cpu.a[2] = rp;
    m68k::ExitReason why = m68k::ExitReason::None;
    {
        const GuestRun guest(exec);
        why = m.jit->call_guest(entry, kBackFillBlocks);
    }
    exec.leave_nested_run();
    if (why != m68k::ExitReason::Returned) {
        return false;
    }
    std::copy_n(d, 8, m.cpu.d);
    std::copy_n(a, 8, m.cpu.a);
    return true;
}

// The parts of area the RastPort's clip shows, one call of the hook each. The
// hook may do away with the layer or take itself out of it.
void backfill(Exec& exec, Machine& m, const DisplayState* display, u32 rp, const View& v,
              u32 hook, const Rect& area) {
    Bus b(m);
    Rect parts[raster::kMaxClipRects];
    u32 count = 0;
    raster::walk_clip(b, v.clip, [&](const raster::Clip& clip) {
        const Rect part{std::max({area.x0, clip.x0, 0}), std::max({area.y0, clip.y0, 0}),
                        std::min(area.x1, clip.x1), std::min(area.y1, clip.y1)};
        if (part.x0 <= part.x1 && part.y0 <= part.y1) {
            parts[count++] = part;
        }
        return count < raster::kMaxClipRects;
    });
    const u32 layer = b.r32(rp + ndk::rp_Layer);
    const i32 from_x = v.origin_x - static_cast<i16>(b.r16(layer + ndk::ly_Scroll_X));
    const i32 from_y = v.origin_y - static_cast<i16>(b.r16(layer + ndk::ly_Scroll_Y));
    constexpr u32 kBytes = ndk::RastPort_SIZEOF + BackFillMessage_SIZEOF;
    const u32 bare = b.ok() ? exec.alloc_mem(kBytes, ndk::MEMF_PUBLIC) : 0;
    if (bare == 0) {
        return;
    }
    const u32 message = bare + ndk::RastPort_SIZEOF;
    for (u32 i = 0; i < count; ++i) {
        const Rect& part = parts[i];
        if (b.r32(rp + ndk::rp_Layer) != layer || b.r32(layer + ndk::ly_BackFill) != hook) {
            break;
        }
        for (u32 at = 0; at < ndk::RastPort_SIZEOF; at += 4) {
            b.w32(bare + at, b.r32(rp + at));
        }
        b.w32(bare + ndk::rp_Layer, 0);
        b.w32(message + bfm_Layer, layer);
        b.w16(message + bfm_Bounds, static_cast<u32>(part.x0));
        b.w16(message + bfm_Bounds + 2, static_cast<u32>(part.y0));
        b.w16(message + bfm_Bounds + 4, static_cast<u32>(part.x1));
        b.w16(message + bfm_Bounds + 6, static_cast<u32>(part.y1));
        b.w32(message + bfm_OffsetX, static_cast<u32>(part.x0 - from_x));
        b.w32(message + bfm_OffsetY, static_cast<u32>(part.y0 - from_y));
        if (!b.ok() || !call_backfill(exec, m, hook, bare, message)) {
            break;
        }
        report(display, m, v, part);
    }
    exec.free_mem(bare, kBytes);
}

}

// EraseRect(rp A1, xmin D0, ymin D1, xmax D2, ymax D3): fills the rectangle
// through the RastPort's layer with its backfill hook, or clears it where
// there is none.
void GraphicsNatives::erase_rect(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 rp = m.cpu.a[1];
    if (rp == 0) {
        return;
    }
    Bus b(m);
    const DrawLock lock(g, rp);
    if (!lock) {
        return;
    }
    const View v = raster::load_rastport(b, rp);
    if (!v.ok) {
        return;
    }
    const i32 x0 = static_cast<i16>(m.cpu.d[0]);
    const i32 y0 = static_cast<i16>(m.cpu.d[1]);
    const i32 x1 = static_cast<i16>(m.cpu.d[2]);
    const i32 y1 = static_cast<i16>(m.cpu.d[3]);
    const Rect area{x0 + v.origin_x, y0 + v.origin_y, x1 + v.origin_x, y1 + v.origin_y};
    const u32 layer = b.r32(rp + ndk::rp_Layer);
    const u32 hook = layer != 0 ? b.r32(layer + ndk::ly_BackFill) : 0;
    if (hook == ndk::LAYERS_NOBACKFILL) {
        return;
    }
    if (hook != 0) {
        backfill(*g.exec_, m, g.display_, rp, v, hook, area);
        return;
    }
    const raster::AccelGuard accel;
    const Rect dirty = raster::fill_rect(b, v.bitmap, v.clip, area, 0);
    if (b.ok()) {
        report(g.display_, m, v, dirty);
    }
}

// WritePixelArray8 and ReadPixelArray8(rp A0, xstart D0, ystart D1,
// xstop D2, ystop D3, array A2, temprp A1): a block of pens, rows padded
// to a multiple of 16; the pixels it holds.
void GraphicsNatives::pixel_array8(void* ctx, Machine& m, bool write) {
    Graphics& g = of(ctx);
    Bus b(m);
    const i32 x0 = static_cast<i32>(m.cpu.d[0] & 0xFFFF);
    const i32 y0 = static_cast<i32>(m.cpu.d[1] & 0xFFFF);
    const i32 width = static_cast<i32>(m.cpu.d[2] & 0xFFFF) - x0 + 1;
    const i32 height = static_cast<i32>(m.cpu.d[3] & 0xFFFF) - y0 + 1;
    const u32 modulo = width > 0 ? (static_cast<u32>(width) + 15) & ~15u : 0;
    native::set_result(m, pixel_array(b, g, g.display_, m, m.cpu.a[0], x0, y0, width,
                                      height, m.cpu.a[2], modulo, write));
}

// WritePixelLine8 and ReadPixelLine8(rp A0, xstart D0, ystart D1,
// width D2, array A2, temprp A1): one row of pens.
void GraphicsNatives::pixel_line8(void* ctx, Machine& m, bool write) {
    Graphics& g = of(ctx);
    Bus b(m);
    const i32 width = static_cast<i32>(m.cpu.d[2] & 0xFFFF);
    native::set_result(m, pixel_array(b, g, g.display_, m, m.cpu.a[0],
                                      static_cast<i32>(m.cpu.d[0] & 0xFFFF),
                                      static_cast<i32>(m.cpu.d[1] & 0xFFFF), width, 1,
                                      m.cpu.a[2], static_cast<u32>(width), write));
}

// WriteChunkyPixels(rp A0, xstart D0, ystart D1, xstop D2, ystop D3,
// array A2, bytesperrow D4).
void GraphicsNatives::write_chunky_pixels(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    Bus b(m);
    const i32 x0 = static_cast<i32>(m.cpu.d[0] & 0xFFFF);
    const i32 y0 = static_cast<i32>(m.cpu.d[1] & 0xFFFF);
    pixel_array(b, g, g.display_, m, m.cpu.a[0], x0, y0,
                static_cast<i32>(m.cpu.d[2] & 0xFFFF) - x0 + 1,
                static_cast<i32>(m.cpu.d[3] & 0xFFFF) - y0 + 1, m.cpu.a[2], m.cpu.d[4], true);
}

void GraphicsNatives::read_pixel(void*, Machine& m) {
    const u32 rp = m.cpu.a[1];
    if (rp == 0) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    Bus b(m);
    const View v = raster::load_rastport(b, rp);
    if (!v.ok) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    const i32 x = static_cast<i16>(m.cpu.d[0]) + v.origin_x;
    const i32 y = static_cast<i16>(m.cpu.d[1]) + v.origin_y;
    if (!drawable(b, v, x, y)) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    const u32 pen = raster::read_pixel(b, v.bitmap, x, y);
    native::set_result(m, b.ok() ? pen : 0xFFFFFFFF);
}

void GraphicsNatives::write_pixel(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 rp = m.cpu.a[1];
    if (rp == 0) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    Bus b(m);
    const DrawLock lock(g, rp);
    const View v = lock ? raster::load_rastport(b, rp) : View{};
    if (!v.ok) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    const i32 x = static_cast<i16>(m.cpu.d[0]) + v.origin_x;
    const i32 y = static_cast<i16>(m.cpu.d[1]) + v.origin_y;
    if (!drawable(b, v, x, y)) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    raster::write_pixel(b, v.bitmap, x, y, pens(b, rp).fg);
    if (b.ok()) {
        report(g.display_, m, v, Rect{x, y, x, y});
    }
    native::set_result(m, b.ok() ? 0 : 0xFFFFFFFF);
}

void GraphicsNatives::set_apen(void* ctx, Machine& m) {
    of(ctx).set_a_pen_body(m.cpu.a[1], m.cpu.d[0]);
}

void GraphicsNatives::set_bpen(void* ctx, Machine& m) {
    of(ctx).set_b_pen_body(m.cpu.a[1], m.cpu.d[0]);
}

void GraphicsNatives::set_drmd(void* ctx, Machine& m) {
    of(ctx).set_dr_md_body(m.cpu.a[1], m.cpu.d[0]);
}

void GraphicsNatives::scroll_raster(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    of(ctx).scroll_body(m.cpu.a[1], static_cast<i16>(m.cpu.d[0]),
                        static_cast<i16>(m.cpu.d[1]), static_cast<i16>(m.cpu.d[2]),
                        static_cast<i16>(m.cpu.d[3]), static_cast<i16>(m.cpu.d[4]),
                        static_cast<i16>(m.cpu.d[5]));
}

void GraphicsNatives::rp_attrs(Machine& m, u32 rp, u32 tags, bool set) {
    Bus b(m);
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0 || rp == 0) {
            return;
        }
        const u32 tag = b.r32(item);
        const u32 data = b.r32(item + 4);
        u32 offset = 0;
        switch (tag) {
        case RPTAG_Font:
            if (set) {
                b.w32(rp + ndk::rp_Font, data);
            } else {
                b.w32(data, b.r32(rp + ndk::rp_Font));
            }
            continue;
        case RPTAG_APen:
            offset = ndk::rp_FgPen;
            break;
        case RPTAG_BPen:
            offset = ndk::rp_BgPen;
            break;
        case RPTAG_DrMd:
            offset = ndk::rp_DrawMode;
            break;
        case RPTAG_OutlinePen:
            offset = ndk::rp_AOlPen;
            break;
        case RPTAG_WriteMask:
            offset = ndk::rp_Mask;
            break;
        case RPTAG_MaxPen:
            if (!set) {
                b.w32(data, 255);
            }
            continue;
        case RPTAG_DrawBounds:
            // The whole bitmap: drawing is not recorded.
            if (!set) {
                const u32 bitmap = b.r32(rp + ndk::rp_BitMap);
                const u32 width = bitmap != 0 ? b.r16(bitmap + ndk::bm_BytesPerRow) * 8 : 1;
                const u32 height = bitmap != 0 ? b.r16(bitmap + ndk::bm_Rows) : 1;
                b.w16(data, 0);
                b.w16(data + 2, 0);
                b.w16(data + 4, width - 1);
                b.w16(data + 6, height - 1);
            }
            continue;
        default:
            continue;
        }
        if (set) {
            b.w8(rp + offset, data & 0xFF);
        } else {
            b.w32(data, b.r8(rp + offset));
        }
    }
}

// SetABPenDrMd(rp A1, apen D0, bpen D1, mode D2).
void GraphicsNatives::set_ab_pen_dr_md(void* ctx, Machine& m) {
    of(ctx).set_pens(m.cpu.a[1], m.cpu.d[0] & 0xFF, m.cpu.d[1] & 0xFF, m.cpu.d[2] & 0xFF);
}

// SetOutlinePen(rp A0, pen D0): the old outline pen.
void GraphicsNatives::set_outline_pen(void*, Machine& m) {
    Bus b(m);
    const u32 rp = m.cpu.a[0];
    const u32 old = b.r8(rp + ndk::rp_AOlPen);
    b.w8(rp + ndk::rp_AOlPen, m.cpu.d[0] & 0xFF);
    b.w16(rp + ndk::rp_Flags, b.r16(rp + ndk::rp_Flags) | ndk::AREAOUTLINE);
    if (b.ok()) {
        native::set_result(m, old);
    }
}

// SetWriteMask(rp A0, mask D0): the planes drawing may change.
void GraphicsNatives::set_write_mask(void*, Machine& m) {
    Bus b(m);
    b.w8(m.cpu.a[0] + ndk::rp_Mask, m.cpu.d[0] & 0xFF);
    if (b.ok()) {
        native::set_result(m, 1);
    }
}

void Graphics::init_rastport(u32 rp) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::InitRastPort)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kInitRastPort, base_, args_of<kInitRastPort>(rp)).state !=
            CallState::Refused) {
        return;
    }
    init_rastport_body(rp);
}

// body of: InitRastPort init_rastport
void Graphics::init_rastport_body(u32 rp) {
    if (rp == 0) {
        return;
    }
    Bus b(*machine_);
    for (u32 i = 0; i < ndk::RastPort_SIZEOF; ++i) {
        b.w8(rp + i, 0);
    }
    b.w8(rp + ndk::rp_Mask, 0xFF);
    b.w8(rp + ndk::rp_FgPen, 1);
    b.w8(rp + ndk::rp_BgPen, 0);
    b.w8(rp + ndk::rp_AOlPen, 1);
    b.w8(rp + ndk::rp_DrawMode, ndk::JAM2);
    const u32 font = default_font();
    b.w32(rp + ndk::rp_Font, font);
    b.w16(rp + ndk::rp_TxHeight, b.r16(font + ndk::tf_YSize));
    b.w16(rp + ndk::rp_TxWidth, b.r16(font + ndk::tf_XSize));
    b.w16(rp + ndk::rp_TxBaseline, b.r16(font + ndk::tf_Baseline));
}

void Graphics::set_pens(u32 rp, u32 fg, u32 bg, u32 mode) {
    set_a_pen(rp, fg);
    set_b_pen(rp, bg);
    set_dr_md(rp, mode);
}

u32 Graphics::set_soft_style(u32 rp, u32 style, u32 enable) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::SetSoftStyle)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kSetSoftStyle, base_, args_of<kSetSoftStyle>(rp, style, enable));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return set_soft_style_body(rp, style, enable);
}

// body of: SetSoftStyle set_soft_style
u32 Graphics::set_soft_style_body(u32 rp, u32 style, u32 enable) {
    if (rp == 0) {
        return 0;
    }
    Bus b(*machine_);
    const u32 font = b.r32(rp + ndk::rp_Font);
    const u32 own = font != 0 ? b.r8(font + ndk::tf_Style) : 0;
    const u32 allowed = enable & GraphicsNatives::soft_styles(b, rp);
    const u32 algo = (b.r8(rp + ndk::rp_AlgoStyle) & ~allowed) | (style & allowed);
    b.w8(rp + ndk::rp_AlgoStyle, algo & 0xFF);
    return b.ok() ? (algo | own) & 0xFF : 0;
}

void Graphics::set_a_pen(u32 rp, u32 pen) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::SetAPen)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kSetAPen, base_, args_of<kSetAPen>(rp, pen)).state !=
            CallState::Refused) {
        return;
    }
    set_a_pen_body(rp, pen);
}

// body of: SetAPen set_a_pen set_apen
void Graphics::set_a_pen_body(u32 rp, u32 pen) {
    if (rp == 0) {
        return;
    }
    Bus b(*machine_);
    b.w8(rp + ndk::rp_FgPen, pen);
}

void Graphics::set_b_pen(u32 rp, u32 pen) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::SetBPen)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kSetBPen, base_, args_of<kSetBPen>(rp, pen)).state !=
            CallState::Refused) {
        return;
    }
    set_b_pen_body(rp, pen);
}

// body of: SetBPen set_b_pen set_bpen
void Graphics::set_b_pen_body(u32 rp, u32 pen) {
    if (rp == 0) {
        return;
    }
    Bus b(*machine_);
    b.w8(rp + ndk::rp_BgPen, pen);
}

void Graphics::set_dr_md(u32 rp, u32 mode) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::SetDrMd)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kSetDrMd, base_, args_of<kSetDrMd>(rp, mode)).state !=
            CallState::Refused) {
        return;
    }
    set_dr_md_body(rp, mode);
}

// body of: SetDrMd set_dr_md set_drmd
void Graphics::set_dr_md_body(u32 rp, u32 mode) {
    if (rp == 0) {
        return;
    }
    Bus b(*machine_);
    b.w8(rp + ndk::rp_DrawMode, mode);
}

void Graphics::move(u32 rp, i32 x, i32 y) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::Move)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kMove, base_, args_of<kMove>(rp, x, y)).state !=
            CallState::Refused) {
        return;
    }
    move_body(rp, x, y);
}

// body of: Move move
void Graphics::move_body(u32 rp, i32 x, i32 y) {
    if (rp == 0) {
        return;
    }
    Bus b(*machine_);
    b.w16(rp + ndk::rp_cp_x, static_cast<u32>(x));
    b.w16(rp + ndk::rp_cp_y, static_cast<u32>(y));
}

void Graphics::rect_fill(u32 rp, i32 x0, i32 y0, i32 x1, i32 y1) {
    const raster::AccelGuard accel;
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::RectFill)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kRectFill, base_, args_of<kRectFill>(rp, x0, y0, x1, y1)).state !=
            CallState::Refused) {
        return;
    }
    rect_fill_body(rp, x0, y0, x1, y1);
}

// body of: RectFill rect_fill
void Graphics::rect_fill_body(u32 rp, i32 x0, i32 y0, i32 x1, i32 y1) {
    if (rp == 0) {
        return;
    }
    Bus b(*machine_);
    const DrawLock lock(*this, rp);
    if (!lock) {
        return;
    }
    const View v = raster::load_rastport(b, rp);
    if (!v.ok) {
        return;
    }
    const Rect area{x0 + v.origin_x, y0 + v.origin_y, x1 + v.origin_x, y1 + v.origin_y};
    // An area pattern paints row by row.
    const AreaFill fill = area_fill(b, rp, v);
    if (fill.pattern != 0) {
        Rect dirty{0, 0, -1, -1};
        const i32 top = area.y0 > v.clip.y0 ? area.y0 : v.clip.y0;
        const i32 bottom = area.y1 < v.clip.y1 ? area.y1 : v.clip.y1;
        for (i32 y = top; y <= bottom && b.ok(); ++y) {
            fill_area_span(b, v, fill, y, area.x0, area.x1, dirty);
        }
        if (b.ok()) {
            report(display_, *machine_, v, dirty);
        }
        return;
    }
    const raster::Pens p = pens(b, rp);
    // COMPLEMENT turns over the pen bits the RastPort's mask lets through.
    const Rect dirty = (p.mode & ~ndk::INVERSVID) == ndk::COMPLEMENT
                           ? raster::complement_rect(b, v.bitmap, v.clip, area,
                                                     b.r8(rp + ndk::rp_Mask))
                           : raster::fill_rect(b, v.bitmap, v.clip, area, p.fg,
                                               b.r8(rp + ndk::rp_Mask));
    if (b.ok()) {
        report(display_, *machine_, v, dirty);
    }
}

void Graphics::draw_line(u32 rp, i32 x1, i32 y1) {
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::Draw)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kDraw, base_, args_of<kDraw>(rp, x1, y1)).state !=
            CallState::Refused) {
        return;
    }
    draw_line_body(rp, x1, y1);
}

// body of: Draw draw_line draw
void Graphics::draw_line_body(u32 rp, i32 x1, i32 y1) {
    if (rp == 0) {
        return;
    }
    Bus b(*machine_);
    const DrawLock lock(*this, rp);
    const View v = lock ? raster::load_rastport(b, rp) : View{};
    if (lock && !v.ok) {
        return;
    }
    Rect dirty{0, 0, -1, -1};
    if (v.ok) {
        const raster::Pens p = pens(b, rp);
        dirty = raster::draw_line(b, v.bitmap, v.clip, cp_x(b, rp) + v.origin_x,
                                  cp_y(b, rp) + v.origin_y, x1 + v.origin_x, y1 + v.origin_y,
                                  p.fg, (p.mode & ~ndk::INVERSVID) == ndk::COMPLEMENT,
                                  b.r8(rp + ndk::rp_Mask));
    }
    // The pen moves even where the line cannot be drawn for a lock.
    b.w16(rp + ndk::rp_cp_x, static_cast<u32>(x1));
    b.w16(rp + ndk::rp_cp_y, static_cast<u32>(y1));
    if (b.ok()) {
        report(display_, *machine_, v, dirty);
    }
}

void Graphics::scroll(u32 rp, i32 dx, i32 dy, i32 x0, i32 y0, i32 x1, i32 y1) {
    const raster::AccelGuard accel;
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::ScrollRaster)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kScrollRaster, base_,
                            args_of<kScrollRaster>(rp, dx, dy, x0, y0, x1, y1))
                .state != CallState::Refused) {
        return;
    }
    scroll_body(rp, dx, dy, x0, y0, x1, y1);
}

// body of: ScrollRaster scroll scroll_raster
void Graphics::scroll_body(u32 rp, i32 dx, i32 dy, i32 x0, i32 y0, i32 x1, i32 y1) {
    if (rp == 0) {
        return;
    }
    Bus b(*machine_);
    const DrawLock lock(*this, rp);
    if (!lock) {
        return;
    }
    const View v = raster::load_rastport(b, rp);
    if (!v.ok) {
        return;
    }
    const Rect area{x0 + v.origin_x, y0 + v.origin_y, x1 + v.origin_x, y1 + v.origin_y};
    const Rect dirty =
        raster::scroll_rect(b, v.bitmap, v.clip, dx, dy, area, b.r8(rp + ndk::rp_BgPen));
    if (b.ok()) {
        report(display_, *machine_, v, dirty);
    }
}

}
