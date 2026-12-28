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

#include "../../image/remap.hpp"

namespace hombre {

using namespace graphics_detail;

namespace {

// graphics' gated functions.
constexpr FunctionDef kBltBitMap{graphics_lvo::BltBitMap, "BltBitMap",
                                 GraphicsNatives::blt_bitmap, 11,
                                 {Reg::A0, Reg::D0, Reg::D1, Reg::A1, Reg::D2, Reg::D3,
                                  Reg::D4, Reg::D5, Reg::D6, Reg::D7, Reg::A2},
                                 false, 0, true};
constexpr FunctionDef kBltBitMapRastPort{graphics_lvo::BltBitMapRastPort,
                                         "BltBitMapRastPort",
                                         GraphicsNatives::blt_bitmap_rastport, 9,
                                         {Reg::A0, Reg::D0, Reg::D1, Reg::A1, Reg::D2, Reg::D3,
                                          Reg::D4, Reg::D5, Reg::D6},
                                         false, 0, true};
constexpr FunctionDef kBltMaskBitMapRastPort{graphics_lvo::BltMaskBitMapRastPort,
                                             "BltMaskBitMapRastPort",
                                             GraphicsNatives::blt_mask_bitmap_rastport, 10,
                                             {Reg::A0, Reg::D0, Reg::D1, Reg::A1, Reg::D2,
                                              Reg::D3, Reg::D4, Reg::D5, Reg::D6, Reg::A2},
                                             false, 0, true};
constexpr FunctionDef kCopySBitMap{graphics_lvo::CopySBitMap, "CopySBitMap",
                                   GraphicsNatives::copy_sbitmap, 1, {Reg::A0}, false, 0, true};
constexpr FunctionDef kSyncSBitMap{graphics_lvo::SyncSBitMap, "SyncSBitMap",
                                   GraphicsNatives::sync_sbitmap, 1, {Reg::A0}, false, 0, true};

// The bytes of one row of the one-plane mask BltMaskBitMapRastPort takes:
// a planar source's own row, or the row of a bitmap as wide as a deep one.
u32 mask_stride(const raster::Bitmap& src) {
    return src.deep ? ((static_cast<u32>(raster::pixel_width(src)) + 15) / 16) * 2
                    : src.bytes_per_row;
}

bool mask_bit_set(Bus& b, u32 mask, u32 stride, i32 x, i32 y) {
    const u32 at = mask + static_cast<u32>(y) * stride + (static_cast<u32>(x) >> 3);
    return ((b.r8(at) >> (7 - (static_cast<u32>(x) & 7))) & 1) != 0;
}

// Every mask byte the rectangle reads is in guest memory before any of it
// is drawn, so a bad mask leaves the destination as it was.
bool mask_in_bus(Bus& b, u32 mask, u32 stride, i32 sx, i32 sy, i32 width, i32 height) {
    const u32 first = static_cast<u32>(sx) >> 3;
    const u32 last = (static_cast<u32>(sx) + static_cast<u32>(width) - 1) >> 3;
    const u32 bytes = last - first + 1;
    for (i32 r = 0; r < height; ++r) {
        const u64 at = u64{mask} + u64{static_cast<u32>(sy + r)} * stride + first;
        if (at + bytes > 0x100000000ull) {
            return false;
        }
        if (b.bytes_at(static_cast<u32>(at), bytes) == nullptr) {
            return false;
        }
    }
    return true;
}

}

// ClipBlit(src rp A0, x D0, y D1, dst rp A1, x D2, y D3, width D4,
// height D5, minterm D6): from the source rastport's bitmap, offset by
// its layer. Parts of the source that other windows cover are copied
// as they are on the screen.
void GraphicsNatives::clip_blit(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    Graphics& g = of(ctx);
    Bus b(m);
    const auto word = [&](u32 r) { return static_cast<i32>(static_cast<i16>(r & 0xFFFF)); };
    // The source starts where its layer lies in the bitmap: a window's
    // at its place in the window's own bitmap, any other at its place on
    // the screen.
    const View v = raster::load_rastport(b, m.cpu.a[0]);
    if (!b.ok() || !v.ok) {
        return;
    }
    g.blt_bitmap_rastport(v.bitmap_addr, word(m.cpu.d[0]) + v.origin_x,
                          word(m.cpu.d[1]) + v.origin_y, m.cpu.a[1], word(m.cpu.d[2]),
                          word(m.cpu.d[3]), word(m.cpu.d[4]), word(m.cpu.d[5]),
                          m.cpu.d[6] & 0xFF);
}

// SyncSBitMap(layer A0), CopySBitMap(layer A0).
void GraphicsNatives::sync_sbitmap(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    of(ctx).sync_super_bitmap_body(m.cpu.a[0]);
}

void GraphicsNatives::copy_sbitmap(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    of(ctx).copy_super_bitmap_body(m.cpu.a[0]);
}

// BltBitMapRastPort(src A0, x D0, y D1, rp A1, x D2, y D3, width D4,
// height D5, minterm D6).
void GraphicsNatives::blt_bitmap_rastport(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    const auto word = [&](u32 r) { return static_cast<i32>(static_cast<i16>(r & 0xFFFF)); };
    of(ctx).blt_bitmap_rastport_body(m.cpu.a[0], word(m.cpu.d[0]), word(m.cpu.d[1]),
                                     m.cpu.a[1], word(m.cpu.d[2]), word(m.cpu.d[3]),
                                     word(m.cpu.d[4]), word(m.cpu.d[5]), m.cpu.d[6] & 0xFF);
}

// BltMaskBitMapRastPort(src A0, x D0, y D1, rp A1, x D2, y D3, width
// D4, height D5, minterm D6, mask A2).
void GraphicsNatives::blt_mask_bitmap_rastport(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    const auto word = [&](u32 r) { return static_cast<i32>(static_cast<i16>(r & 0xFFFF)); };
    of(ctx).blt_mask_bitmap_rastport_body(m.cpu.a[0], word(m.cpu.d[0]), word(m.cpu.d[1]),
                                          m.cpu.a[1], word(m.cpu.d[2]), word(m.cpu.d[3]),
                                          word(m.cpu.d[4]), word(m.cpu.d[5]),
                                          m.cpu.d[6] & 0xFF, m.cpu.a[2]);
}

// BltBitMap(src A0, x D0, y D1, dst A1, x D2, y D3, width D4, height
// D5, minterm D6, mask D7, tempA A2): WORD positions and sizes.
void GraphicsNatives::blt_bitmap(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    const auto word = [&](u32 r) { return static_cast<i32>(static_cast<i16>(r & 0xFFFF)); };
    native::set_result(m,
                       of(ctx).blt_bitmap_body(m.cpu.a[0], word(m.cpu.d[0]),
                                               word(m.cpu.d[1]), m.cpu.a[1],
                                               word(m.cpu.d[2]), word(m.cpu.d[3]),
                                               word(m.cpu.d[4]), word(m.cpu.d[5]),
                                               m.cpu.d[6] & 0xFF, m.cpu.d[7] & 0xFF));
}

// BltClear: clears the memory block, D0 bytes long, or, with bit 1 of
// the flags in D1, D0's upper word rows of its lower word bytes. The
// blit is always done when it returns.
void GraphicsNatives::blt_clear(void*, Machine& m) {
    const u32 count = m.cpu.d[0];
    const u32 bytes = (m.cpu.d[1] & 2) != 0 ? (count >> 16) * (count & 0xFFFF) : count;
    Bus b(m);
    const u32 memory = m.cpu.a[1];
    for (u32 i = 0; i < bytes && b.ok(); ++i) {
        b.w8(memory + i, 0);
    }
}

namespace {

// struct BitScaleArgs (graphics/scale.h).
constexpr u32 bsa_SrcX = 0;
constexpr u32 bsa_SrcY = 2;
constexpr u32 bsa_SrcWidth = 4;
constexpr u32 bsa_SrcHeight = 6;
constexpr u32 bsa_XSrcFactor = 8;
constexpr u32 bsa_YSrcFactor = 10;
constexpr u32 bsa_DestX = 12;
constexpr u32 bsa_DestY = 14;
constexpr u32 bsa_DestWidth = 16;
constexpr u32 bsa_DestHeight = 18;
constexpr u32 bsa_XDestFactor = 20;
constexpr u32 bsa_YDestFactor = 22;
constexpr u32 bsa_SrcBitMap = 24;
constexpr u32 bsa_DestBitMap = 28;

u32 scaled(u32 size, u32 numerator, u32 denominator) {
    return denominator != 0 ? (size * numerator / denominator) & 0xFFFF : 0;
}

void copy_pixel(Bus& b, const raster::Bitmap& src, u32 sx, u32 sy, const raster::Bitmap& dst,
                u32 dx, u32 dy) {
    if (src.deep && dst.deep) {
        const u32 value = raster::chunky::read_value(b, src, sx, sy);
        raster::chunky::write_value(b, dst, dx, dy,
                            src.fmt == dst.fmt
                                ? value
                                : raster::chunky::rgb_value(dst, raster::chunky::value_rgb(src, value)));
        return;
    }
    raster::write_pixel(b, dst, static_cast<i32>(dx), static_cast<i32>(dy),
                        raster::read_pixel(b, src, static_cast<i32>(sx), static_cast<i32>(sy)));
}

// The pixel of a source side the pixel at at of a scaled one shows: the one
// under its middle.
u32 scale_source(u32 at, u32 source, u32 dest) {
    return static_cast<u32>((u64{at} * 2 + 1) * source / (u64{dest} * 2));
}

}

// ScalerDiv(factor D0, numerator D1, denominator D2).
void GraphicsNatives::scaler_div(void*, Machine& m) {
    native::set_result(m, scaled(m.cpu.d[0] & 0xFFFF, m.cpu.d[1] & 0xFFFF, m.cpu.d[2] & 0xFFFF));
}

// BitMapScale(args A0): a rectangle of one bitmap at another size in
// another. A pixel keeps its pen, or its colour between deep bitmaps.
void GraphicsNatives::bitmap_scale(void* ctx, Machine& m) {
    const raster::AccelGuard accel;
    Graphics& g = of(ctx);
    Bus b(m);
    const u32 args = m.cpu.a[0];
    const auto word = [&](u32 at) { return b.r16(args + at); };
    const u32 src_w = word(bsa_SrcWidth);
    const u32 src_h = word(bsa_SrcHeight);
    const u32 width = scaled(src_w, word(bsa_XDestFactor), word(bsa_XSrcFactor));
    const u32 height = scaled(src_h, word(bsa_YDestFactor), word(bsa_YSrcFactor));
    b.w16(args + bsa_DestWidth, width);
    b.w16(args + bsa_DestHeight, height);
    const u32 dst_addr = b.r32(args + bsa_DestBitMap);
    const DrawLock lock(g, 0, dst_addr);
    raster::Bitmap src{};
    View v{};
    v.bitmap_addr = dst_addr;
    if (!lock || !b.ok() ||
        !raster::load_bitmap(b, b.r32(args + bsa_SrcBitMap), src, raster::kMaxBlitBytesPerRow,
                             raster::kMaxBlitRows) ||
        !raster::load_bitmap(b, dst_addr, v.bitmap, raster::kMaxBlitBytesPerRow,
                             raster::kMaxBlitRows)) {
        return;
    }
    const u32 sx = word(bsa_SrcX);
    const u32 sy = word(bsa_SrcY);
    const u32 dx = word(bsa_DestX);
    const u32 dy = word(bsa_DestY);
    const raster::Bitmap& dst = v.bitmap;
    const u32 dst_w = static_cast<u32>(raster::pixel_width(dst));
    const u32 columns = dx < dst_w ? std::min(width, dst_w - dx) : 0;
    const u32 rows = dy < dst.rows ? std::min(height, static_cast<u32>(dst.rows) - dy) : 0;
    for (u32 row = 0; row < rows && b.ok(); ++row) {
        const u32 from_y = sy + scale_source(row, src_h, height);
        for (u32 column = 0; column < columns; ++column) {
            const u32 from_x = sx + scale_source(column, src_w, width);
            if (from_x < raster::pixel_width(src) && from_y < src.rows) {
                copy_pixel(b, src, from_x, from_y, dst, dx + column, dy + row);
            }
        }
    }
    if (b.ok() && columns != 0 && rows != 0) {
        report(g.display_, m, v,
               Rect{static_cast<i32>(dx), static_cast<i32>(dy),
                    static_cast<i32>(dx + columns - 1), static_cast<i32>(dy + rows - 1)});
    }
}

// BltTemplate(source A0, bit x D0, modulo D1, rp A1, x D2, y D3, width
// D4, height D5): a one-bit template drawn with the rastport's pens and
// draw mode, as text is: set bits in the foreground pen, clear ones in
// the background pen under JAM2, COMPLEMENT flipping instead.
void GraphicsNatives::blt_template(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 rp = m.cpu.a[1];
    const u32 source = m.cpu.a[0];
    if (rp == 0 || source == 0) {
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
    const u32 first_bit = m.cpu.d[0] & 0xF;
    const i32 modulo = static_cast<i16>(m.cpu.d[1]);
    const i32 x0 = static_cast<i16>(m.cpu.d[2]) + v.origin_x;
    const i32 y0 = static_cast<i16>(m.cpu.d[3]) + v.origin_y;
    const i32 width = static_cast<i16>(m.cpu.d[4]);
    const i32 height = static_cast<i16>(m.cpu.d[5]);
    const bool inverse = (p.mode & ndk::INVERSVID) != 0;
    for (i32 row = 0; row < height && b.ok(); ++row) {
        const u32 line = source + static_cast<u32>(row * modulo);
        for (i32 col = 0; col < width && b.ok(); ++col) {
            const u32 bit = first_bit + static_cast<u32>(col);
            const bool set = ((b.r8(line + bit / 8) >> (7 - bit % 8)) & 1) != 0;
            const bool on = set != inverse;
            const i32 x = x0 + col;
            const i32 y = y0 + row;
            if (!drawable(b, v, x, y)) {
                continue;
            }
            if ((p.mode & ndk::COMPLEMENT) != 0) {
                if (on) {
                    raster::write_pixel(b, v.bitmap, x, y,
                                        ~raster::read_pixel(b, v.bitmap, x, y) & 0xFF);
                }
            } else if (on) {
                raster::write_pixel(b, v.bitmap, x, y, p.fg);
            } else if ((p.mode & ndk::JAM2) != 0) {
                raster::write_pixel(b, v.bitmap, x, y, p.bg);
            }
        }
    }
    if (b.ok() && width > 0 && height > 0) {
        report(g.display_, m, v, Rect{x0, y0, x0 + width - 1, y0 + height - 1});
    }
}

// BltPattern(rp A1, mask A0, xMin D0, yMin D1, xMax D2, yMax D3, bytes a
// row of the mask D4): fills the box as RectFill does, but only under the
// set bits of the mask, whose first bit lies at xMin, yMin.
void GraphicsNatives::blt_pattern(void* ctx, Machine& m) {
    Graphics& g = of(ctx);
    const u32 mask = m.cpu.a[0];
    const u32 rp = m.cpu.a[1];
    if (rp == 0) {
        return;
    }
    const raster::AccelGuard accel;
    Bus b(m);
    const DrawLock lock(g, rp);
    if (!lock) {
        return;
    }
    const View v = raster::load_rastport(b, rp);
    if (!v.ok) {
        return;
    }
    AreaFill fill = area_fill(b, rp, v);
    fill.mask = static_cast<u8>(b.r8(rp + ndk::rp_Mask));
    // Without a pattern every bit of it counts as set.
    const bool plain = fill.pattern == 0;
    const bool complement = plain && (fill.mode & ndk::COMPLEMENT) != 0;
    if (plain && (fill.mode & ndk::INVERSVID) != 0) {
        if (complement || (fill.mode & ndk::JAM2) == 0) {
            return;
        }
        fill.pen = fill.bg;
    }
    const i32 x0 = static_cast<i16>(m.cpu.d[0]) + v.origin_x;
    const i32 y0 = static_cast<i16>(m.cpu.d[1]) + v.origin_y;
    const i32 x1 = static_cast<i16>(m.cpu.d[2]) + v.origin_x;
    const i32 y1 = static_cast<i16>(m.cpu.d[3]) + v.origin_y;
    const i32 row_bytes = static_cast<i16>(m.cpu.d[4]);
    Rect dirty{0, 0, -1, -1};
    const auto paint = [&](i32 y, i32 from, i32 to) {
        if (complement) {
            dirty = unite(dirty, raster::complement_rect(b, v.bitmap, v.clip,
                                                         Rect{from, y, to, y}, fill.mask));
        } else {
            fill_area_span(b, v, fill, y, from, to, dirty);
        }
    };
    for (i32 y = y0; y <= y1 && b.ok(); ++y) {
        if (mask == 0) {
            paint(y, x0, x1);
            continue;
        }
        const u32 line = mask + static_cast<u32>((y - y0) * row_bytes);
        const auto set = [&](i32 x) {
            const u32 bit = static_cast<u32>(x - x0);
            return ((b.r8(line + bit / 8) >> (7 - bit % 8)) & 1) != 0;
        };
        for (i32 x = x0; x <= x1 && b.ok();) {
            if (!set(x)) {
                ++x;
                continue;
            }
            i32 end = x;
            while (end < x1 && set(end + 1)) {
                ++end;
            }
            paint(y, x, end);
            x = end + 1;
        }
    }
    if (b.ok()) {
        report(g.display_, m, v, dirty);
    }
}

u32 Graphics::blt_bitmap(u32 src_addr, i32 sx, i32 sy, u32 dst_addr, i32 dx, i32 dy,
                         i32 width, i32 height, u32 minterm, u32 mask) {
    const raster::AccelGuard accel;
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::BltBitMap)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kBltBitMap, base_,
            args_of<kBltBitMap>(src_addr, sx, sy, dst_addr, dx, dy, width, height, minterm,
                                mask, 0));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return blt_bitmap_body(src_addr, sx, sy, dst_addr, dx, dy, width, height, minterm, mask);
}

// body of: BltBitMap blt_bitmap
u32 Graphics::blt_bitmap_body(u32 src_addr, i32 sx, i32 sy, u32 dst_addr, i32 dx, i32 dy,
                              i32 width, i32 height, u32 minterm, u32 mask) {
    Bus b(*machine_);
    // As on AmigaOS a blit into a bitmap takes no layer's lock.
    const DrawLock lock(*this, 0, dst_addr);
    raster::Bitmap dst{};
    if (!lock || dst_addr == 0 ||
        !raster::load_bitmap(b, dst_addr, dst, raster::kMaxBlitBytesPerRow,
                             raster::kMaxBlitRows)) {
        return 0;
    }
    View v{};
    v.bitmap = dst;
    v.bitmap_addr = dst_addr;
    return blit(b, src_addr, sx, sy, v, nullptr, dx, dy, width, height, minterm, mask);
}

// BltBitMapRastPort: the same into the RastPort's bitmap, inside its
// layer and clip, at the RastPort's coordinates.
void Graphics::blt_bitmap_rastport(u32 src_addr, i32 sx, i32 sy, u32 rp, i32 dx, i32 dy,
                                   i32 width, i32 height, u32 minterm) {
    const raster::AccelGuard accel;
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::BltBitMapRastPort)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kBltBitMapRastPort, base_,
                            args_of<kBltBitMapRastPort>(src_addr, sx, sy, rp, dx, dy, width,
                                                        height, minterm))
                .state != CallState::Refused) {
        return;
    }
    blt_bitmap_rastport_body(src_addr, sx, sy, rp, dx, dy, width, height, minterm);
}

// body of: BltBitMapRastPort blt_bitmap_rastport
void Graphics::blt_bitmap_rastport_body(u32 src_addr, i32 sx, i32 sy, u32 rp, i32 dx, i32 dy,
                                        i32 width, i32 height, u32 minterm) {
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
    blit(b, src_addr, sx, sy, v, &v.clip, dx + v.origin_x, dy + v.origin_y, width, height,
         minterm, b.r8(rp + ndk::rp_Mask));
}

// BltMaskBitMapRastPort: BltBitMapRastPort through a one-plane stencil,
// indexed in the source's own coordinates. The mask has the source's row
// of a plane, or the row of a bitmap as wide as a deep source.
void Graphics::blt_mask_bitmap_rastport(u32 src_addr, i32 sx, i32 sy, u32 rp, i32 dx, i32 dy,
                                        i32 width, i32 height, u32 minterm, u32 mask) {
    const raster::AccelGuard accel;
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::BltMaskBitMapRastPort)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kBltMaskBitMapRastPort, base_,
                            args_of<kBltMaskBitMapRastPort>(src_addr, sx, sy, rp, dx, dy, width,
                                                            height, minterm, mask))
                .state != CallState::Refused) {
        return;
    }
    blt_mask_bitmap_rastport_body(src_addr, sx, sy, rp, dx, dy, width, height, minterm, mask);
}

// The mask that stands for the source's own alpha.
static constexpr u32 kSourceAlphaMask = 1;

// body of: BltMaskBitMapRastPort blt_mask_bitmap_rastport
void Graphics::blt_mask_bitmap_rastport_body(u32 src_addr, i32 sx, i32 sy, u32 rp, i32 dx,
                                             i32 dy, i32 width, i32 height, u32 minterm,
                                             u32 mask) {
    if (rp == 0 || mask == 0) {
        return;
    }
    Bus b(*machine_);
    const DrawLock lock(*this, rp);
    if (!lock) {
        return;
    }
    const View v = raster::load_rastport(b, rp);
    raster::Bitmap src{};
    if (!v.ok || src_addr == 0 ||
        !raster::load_bitmap(b, src_addr, src, raster::kMaxBlitBytesPerRow,
                             raster::kMaxBlitRows)) {
        return;
    }
    if (mask == kSourceAlphaMask) {
        const bool blended = src.deep && src.fmt == PixFmt::Argb32 && v.bitmap.deep;
        blit(b, src_addr, sx, sy, v, &v.clip, dx + v.origin_x, dy + v.origin_y, width, height,
             0xC0, b.r8(rp + ndk::rp_Mask), 0, 0,
             blended ? SourceAlpha::Premultiplied : SourceAlpha::Ignored);
        return;
    }
    blit(b, src_addr, sx, sy, v, &v.clip, dx + v.origin_x, dy + v.origin_y, width, height,
         minterm, b.r8(rp + ndk::rp_Mask), mask, mask_stride(src));
}

void Graphics::blt_alpha_rastport(u32 src_addr, i32 sx, i32 sy, u32 rp, i32 dx, i32 dy,
                                  i32 width, i32 height) {
    if (rp == 0) {
        return;
    }
    Bus b(*machine_);
    const DrawLock lock(*this, rp);
    if (!lock) {
        return;
    }
    const View v = raster::load_rastport(b, rp);
    const DeepBitmap* src = deep(src_addr);
    if (!v.ok || !v.bitmap.deep || src == nullptr || src->fmt != PixFmt::Argb32) {
        return;
    }
    blit(b, src_addr, sx, sy, v, &v.clip, dx + v.origin_x, dy + v.origin_y, width, height,
         0xC0, b.r8(rp + ndk::rp_Mask), 0, 0, SourceAlpha::Straight);
}

// The part of a super bitmap a layer shows starts at the layer's scroll
// offset and is as large as the layer, past what the clip leaves out.
void Graphics::copy_super_bitmap(u32 layer) {
    const raster::AccelGuard accel;
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::CopySBitMap)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kCopySBitMap, base_, args_of<kCopySBitMap>(layer)).state !=
            CallState::Refused) {
        return;
    }
    copy_super_bitmap_body(layer);
}

// body of: CopySBitMap copy_super_bitmap copy_sbitmap
void Graphics::copy_super_bitmap_body(u32 layer) {
    if (machine_ == nullptr || layer == 0) {
        return;
    }
    Bus b(*machine_);
    const u32 rp = b.r32(layer + ndk::ly_rp);
    const u32 super = b.r32(layer + ndk::ly_SuperBitMap);
    if (!b.ok() || rp == 0 || super == 0 || b.r32(rp + ndk::rp_BitMap) == super) {
        return;
    }
    const DrawLock lock(*this, rp);
    if (!lock) {
        return;
    }
    const View v = raster::load_rastport(b, rp);
    if (!v.ok) {
        return;
    }
    blit(b, super, static_cast<i16>(b.r16(layer + ndk::ly_Scroll_X)),
         static_cast<i16>(b.r16(layer + ndk::ly_Scroll_Y)), v, &v.clip, v.clip.x0, v.clip.y0,
         v.clip.x1 - v.clip.x0 + 1, v.clip.y1 - v.clip.y0 + 1, 0xC0, 0xFF);
}

void Graphics::sync_super_bitmap(u32 layer) {
    const raster::AccelGuard accel;
    const FunctionSlot& s = slots_[slot_of(graphics_lvo::SyncSBitMap)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kSyncSBitMap, base_, args_of<kSyncSBitMap>(layer)).state !=
            CallState::Refused) {
        return;
    }
    sync_super_bitmap_body(layer);
}

// body of: SyncSBitMap sync_super_bitmap sync_sbitmap
void Graphics::sync_super_bitmap_body(u32 layer) {
    if (machine_ == nullptr || layer == 0) {
        return;
    }
    Bus b(*machine_);
    const u32 rp = b.r32(layer + ndk::ly_rp);
    const u32 super = b.r32(layer + ndk::ly_SuperBitMap);
    if (!b.ok() || rp == 0 || super == 0 || b.r32(rp + ndk::rp_BitMap) == super) {
        return;
    }
    // The layer's lock covers its super bitmap too.
    const DrawLock lock(*this, rp, super);
    if (!lock) {
        return;
    }
    const View v = raster::load_rastport(b, rp);
    View to{};
    if (!v.ok || !raster::load_bitmap(b, super, to.bitmap)) {
        return;
    }
    to.bitmap_addr = super;
    blit(b, v.bitmap_addr, v.clip.x0, v.clip.y0, to, nullptr,
         static_cast<i16>(b.r16(layer + ndk::ly_Scroll_X)),
         static_cast<i16>(b.r16(layer + ndk::ly_Scroll_Y)), v.clip.x1 - v.clip.x0 + 1,
         v.clip.y1 - v.clip.y0 + 1, 0xC0, 0xFF);
}

u32 Graphics::blit(Bus& b, u32 src_addr, i32 sx, i32 sy, const View& v, const raster::Clip* clip,
                   i32 dx, i32 dy, i32 width, i32 height, u32 minterm, u32 mask, u32 mask_addr,
                   u32 mask_stride, SourceAlpha alpha) {
    raster::Bitmap src{};
    if (src_addr == 0 || !raster::load_bitmap(b, src_addr, src, raster::kMaxBlitBytesPerRow,
                                              raster::kMaxBlitRows)) {
        return 0;
    }
    if (alpha != SourceAlpha::Ignored &&
        (!src.deep || src.fmt != PixFmt::Argb32 || !v.bitmap.deep)) {
        return 0;
    }
    const raster::Bitmap& dst = v.bitmap;
    // Both rectangles inside their bitmaps.
    if (sx < 0) {
        width += sx;
        dx -= sx;
        sx = 0;
    }
    if (sy < 0) {
        height += sy;
        dy -= sy;
        sy = 0;
    }
    if (dx < 0) {
        width += dx;
        sx -= dx;
        dx = 0;
    }
    if (dy < 0) {
        height += dy;
        sy -= dy;
        dy = 0;
    }
    const i32 src_w = static_cast<i32>(raster::pixel_width(src));
    const i32 dst_w = static_cast<i32>(raster::pixel_width(dst));
    width = sx + width > src_w ? src_w - sx : width;
    width = dx + width > dst_w ? dst_w - dx : width;
    height = sy + height > static_cast<i32>(src.rows) ? static_cast<i32>(src.rows) - sy : height;
    height = dy + height > static_cast<i32>(dst.rows) ? static_cast<i32>(dst.rows) - dy : height;
    if (width <= 0 || height <= 0) {
        return 0;
    }
    if (mask_addr != 0 && !mask_in_bus(b, mask_addr, mask_stride, sx, sy, width, height)) {
        return 0;
    }
    if (src.deep || dst.deep) {
        blit_deep(b, src, sx, sy, dst, clip, dx, dy, width, height, minterm, mask, mask_addr,
                  mask_stride, alpha);
        if (b.ok()) {
            report(display_, *machine_, v, Rect{dx, dy, dx + width - 1, dy + height - 1});
        }
        return 1;
    }
    // With A always set, the minterm's upper four bits give the result for
    // each pair of source (B) and destination (C) bits.
    const u32 planes = src.depth < dst.depth ? src.depth : dst.depth;
    const i32 run = static_cast<i32>(kBlitRun);
    const i32 parts = (width + run - 1) / run;
    u32 written = 0;
    u8* row = blit_row_;
    for (u32 plane = 0; plane < planes; ++plane) {
        if ((mask & (1u << plane)) == 0) {
            continue;
        }
        ++written;
        // A copy down the same plane goes from the bottom, so no row is
        // read after it was written, and one to the right takes the parts
        // of a row from the right for the same reason.
        const bool same = src.planes[plane] == dst.planes[plane];
        const bool upward = same && dy > sy;
        const bool from_right = same && dx > sx;
        for (i32 n = 0; n < height * parts && b.ok(); ++n) {
            const i32 r = upward ? height - 1 - n / parts : n / parts;
            const i32 part = from_right ? parts - 1 - n % parts : n % parts;
            const i32 x0 = part * run;
            const i32 count = width - x0 < run ? width - x0 : run;
            const u32 src_row = src.planes[plane] + static_cast<u32>(sy + r) * src.bytes_per_row;
            const u32 dst_row = dst.planes[plane] + static_cast<u32>(dy + r) * dst.bytes_per_row;
            for (i32 i = 0; i < count; ++i) {
                const u32 at = static_cast<u32>(sx + x0 + i);
                row[i] = static_cast<u8>((b.r8(src_row + (at >> 3)) >> (7 - (at & 7))) & 1);
            }
            for (i32 i = 0; i < count; ++i) {
                const i32 x = x0 + i;
                if (clip != nullptr && !raster::in_clip(b, *clip, dx + x, dy + r)) {
                    continue;
                }
                if (mask_addr != 0 && !mask_bit_set(b, mask_addr, mask_stride, sx + x, sy + r)) {
                    continue;
                }
                const u32 at = static_cast<u32>(dx + x);
                const u32 byte = b.r8(dst_row + (at >> 3));
                const u32 bit = 0x80u >> (at & 7);
                const u32 c = (byte & bit) != 0 ? 1 : 0;
                // The mask blit writes the source, or the inverted source
                // for minterm 0x20, where the stencil lets it through.
                const u32 result = mask_addr != 0
                                       ? ((minterm & 0xFF) == 0x20 ? 1u - row[i] : row[i])
                                       : (minterm >> (4 + 2 * row[i] + c)) & 1;
                if (result != c) {
                    b.w8(dst_row + (at >> 3), result != 0 ? byte | bit : byte & ~bit);
                }
            }
        }
    }
    if (b.ok()) {
        report(display_, *machine_, v, Rect{dx, dy, dx + width - 1, dy + height - 1});
    }
    return written;
}

// A colour part a premultiplied pixel puts over old.
static u32 blend_scaled(u32 part, u32 old, u32 alpha) {
    const u32 sum = part + image::remap::blend(0, static_cast<u8>(old), alpha);
    return sum > 255 ? 255 : sum;
}

// The colour of a pixel before its alpha scaled it.
static u32 unscaled(u32 rgb, u32 alpha) {
    u32 out = 0;
    for (u32 shift = 0; shift < 24 && alpha != 0; shift += 8) {
        const u32 part = ((rgb >> shift & 0xFF) * 255 + alpha / 2) / alpha;
        out |= (part > 255 ? 255 : part) << shift;
    }
    return out;
}

// The minterm's result for source B and destination C, bit by bit, as the
// blitter computes it with A set.
static u32 apply_minterm(u32 minterm, u32 src, u32 dst) {
    u32 out = 0;
    out |= (minterm & 0x80) != 0 ? (src & dst) : 0;
    out |= (minterm & 0x40) != 0 ? (src & ~dst) : 0;
    out |= (minterm & 0x20) != 0 ? (~src & dst) : 0;
    out |= (minterm & 0x10) != 0 ? (~src & ~dst) : 0;
    return out;
}

// A blit where either bitmap is deep. A plain copy without a clip region
// moves rows; any other goes pixel by pixel. On LUT8 and planar targets the
// minterm works on the pens' bits under mask, on RGB on the colour bits;
// a source of another kind comes over as the target's colour or pen first.
// A mask stencil lets a pixel through only where its bit in the source's
// coordinates is set; an alpha blit blends an ARGB32 source over an ARGB32
// or RGB16 destination and copies the pixels of at least half opacity to a
// LUT8 one; it draws nothing on a planar destination.
void Graphics::blit_deep(Bus& b, const raster::Bitmap& src, i32 sx, i32 sy,
                         const raster::Bitmap& dst, const raster::Clip* clip, i32 dx, i32 dy,
                         i32 width, i32 height, u32 minterm, u32 mask, u32 mask_addr,
                         u32 mask_stride, SourceAlpha source_alpha) {
    const bool alpha = source_alpha != SourceAlpha::Ignored;
    const bool pens = !dst.deep || dst.fmt == PixFmt::Lut8;
    const bool stencil = mask_addr != 0;
    if (!stencil && !alpha && (minterm & 0xF0) == 0xC0 && clip == nullptr &&
        (!pens || (mask & 0xFF) == 0xFF)) {
        raster::copy_rect(b, src, sx, sy, dst, dx, dy, width, height);
        return;
    }
    const u32 bits = !pens ? (dst.fmt == PixFmt::Rgb16 ? 0xFFFFu : 0x00FFFFFFu) : (mask & 0xFF);
    if (alpha && !dst.deep) {
        return;
    }
    const bool upward = src.addr == dst.addr && dy > sy;
    // Each part of a source row is read whole before any of it is written,
    // and a copy across itself to the right takes the parts from the right,
    // so it takes the pixels as they were.
    const bool from_right = src.addr == dst.addr && dx > sx;
    const i32 run = static_cast<i32>(kBlitRun);
    const i32 parts = (width + run - 1) / run;
    u32* sources = blit_values_;
    for (i32 n = 0; n < height * parts && b.ok(); ++n) {
        const i32 r = upward ? height - 1 - n / parts : n / parts;
        const i32 part = from_right ? parts - 1 - n % parts : n % parts;
        const i32 x0 = part * run;
        const i32 count = width - x0 < run ? width - x0 : run;
        for (i32 i = 0; i < count; ++i) {
            const i32 x = x0 + i;
            if (alpha || (dst.deep && src.deep && src.fmt == dst.fmt)) {
                sources[i] = raster::chunky::read_value(b, src, static_cast<u32>(sx + x),
                                                        static_cast<u32>(sy + r));
            } else if (dst.deep && src.deep) {
                sources[i] = raster::chunky::rgb_value(
                    dst, raster::chunky::value_rgb(
                             src, raster::chunky::read_value(b, src, static_cast<u32>(sx + x),
                                                             static_cast<u32>(sy + r))));
            } else if (dst.deep) {
                sources[i] =
                    raster::chunky::pen_value(dst, raster::read_pixel(b, src, sx + x, sy + r));
            } else {
                sources[i] = raster::read_pixel(b, src, sx + x, sy + r);
            }
        }
        for (i32 i = 0; i < count; ++i) {
            const i32 x = x0 + i;
            const i32 tx = dx + x;
            const i32 ty = dy + r;
            if (clip != nullptr && !raster::in_clip(b, *clip, tx, ty)) {
                continue;
            }
            if (stencil && !mask_bit_set(b, mask_addr, mask_stride, sx + x, sy + r)) {
                continue;
            }
            const u32 ux = static_cast<u32>(tx);
            const u32 uy = static_cast<u32>(ty);
            const u32 source = sources[i];
            if (alpha) {
                const u32 a = source >> 24;
                const bool scaled_by_alpha = source_alpha == SourceAlpha::Premultiplied;
                if (dst.fmt == PixFmt::Lut8) {
                    if (a >= 128u) {
                        const u32 rgb = source & 0x00FFFFFFu;
                        const u32 srgb = scaled_by_alpha ? unscaled(rgb, a) : rgb;
                        raster::chunky::write_value(b, dst, ux, uy,
                                                    raster::chunky::rgb_value(dst, srgb));
                    }
                    continue;
                }
                u8 sr = 0, sg = 0, sb = 0, dr = 0, dg = 0, db = 0;
                decode_rgb(src.fmt, source, sr, sg, sb);
                const u32 old = raster::chunky::read_value(b, dst, ux, uy);
                decode_rgb(dst.fmt, old, dr, dg, db);
                const auto over = [&](u8 part, u8 under) -> u32 {
                    return scaled_by_alpha ? blend_scaled(part, under, a)
                                           : image::remap::blend(part, under, a);
                };
                const u32 red = over(sr, dr);
                const u32 green = over(sg, dg);
                const u32 blue = over(sb, db);
                const u32 result = dst.fmt == PixFmt::Argb32
                                       ? 0xFF000000u | (red << 16) | (green << 8) | blue
                                       : (red >> 3 << 11) | (green >> 2 << 5) | (blue >> 3);
                raster::chunky::write_value(b, dst, ux, uy, result);
                continue;
            }
            const u32 old = dst.deep ? raster::chunky::read_value(b, dst, ux, uy)
                                     : raster::read_pixel(b, dst, tx, ty);
            const u32 result =
                stencil
                    ? (old & ~bits) |
                          ((((minterm & 0xFF) == 0x20 ? ~source : source)) & bits)
                    : (old & ~bits) | (apply_minterm(minterm, source, old) & bits);
            if (dst.deep) {
                raster::chunky::write_value(b, dst, ux, uy, result);
            } else {
                raster::write_pixel(b, dst, tx, ty, result);
            }
        }
    }
}

}
