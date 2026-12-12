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

// The stipple a selection is marked with: four rows, a pixel in four.
constexpr u32 kStippleRowsLog2 = 2;
constexpr u32 kSelectPen = 2;

// struct DTSpecialInfo, which datatypesclass keeps for every object.
constexpr u32 si_TopVert = 50;
constexpr u32 si_TopHoriz = 70;

// struct FrameInfo.
constexpr u32 FrameInfo_SIZEOF = 36;

}

// Draws the destination into the domain from the scroll offsets on, and
// the selection over it, then lets datatypesclass have the method. The
// destination is read under the DTSpecialInfo's lock, which a layout
// holds while it makes a new one. The answer is datatypesclass's: no
// caller reads it (Intuition, RefreshGList, the class's own redraws),
// and the method goes on to datatypesclass without a run of its own.
u32 PictureDataType::Ops::gm_render(u32 msg) {
    const u32 si = special_info();
    if (si == 0 || (b.r32(si + si_Flags) & DTSIF_LAYOUT) != 0 || stopped()) {
        return stopped() ? 0 : boopsi().pass_on(cl, object, msg);
    }
    if (exec(exec_lvo::AttemptSemaphoreShared, si + si_Lock) == 0) {
        return stopped() ? 0 : boopsi().pass_on(cl, object, msg);
    }
    const u32 dest = get(kDest);
    const u32 rp = b.r32(msg + 8);
    if (dest != 0 && rp != 0) {
        const u32 domain = attr(DTA_Domain);
        const u32 select = attr(DTA_SelectDomain);
        if (domain != 0 && !stopped()) {
            draw(rp, domain, select, si, dest);
        }
        b.w32(si + si_OTopVert, b.r32(si + si_TopVert));
        b.w32(si + si_OTopHoriz, b.r32(si + si_TopHoriz));
    }
    exec(exec_lvo::ReleaseSemaphore, si + si_Lock);
    return stopped() ? 0 : boopsi().pass_on(cl, object, msg);
}

void PictureDataType::Ops::draw(u32 rp, u32 domain, u32 select, u32 si, u32 dest) {
    const i32 left = static_cast<i16>(b.r16(domain));
    const i32 top = static_cast<i16>(b.r16(domain + 2));
    const i32 dw = static_cast<i16>(b.r16(domain + 4));
    const i32 dh = static_cast<i16>(b.r16(domain + 6));
    const i32 pw = static_cast<i32>(header16(bmh_Width));
    const i32 ph = static_cast<i32>(header16(bmh_Height));
    const i32 w = pw < dw ? pw : dw;
    const i32 h = ph < dh ? ph : dh;
    if (w <= 0 || h <= 0) {
        return;
    }
    // The offsets stay inside the picture.
    i32 sx = static_cast<i32>(b.r32(si + si_TopHoriz));
    i32 sy = static_cast<i32>(b.r32(si + si_TopVert));
    sx = sx < 0 ? 0 : (sx > pw - w ? pw - w : sx);
    sy = sy < 0 ? 0 : (sy > ph - h ? ph - h : sy);
    // A translucent picture with its alpha in an ARGB32 destination is
    // blended onto a true colour RastPort; onto others, and without an
    // alpha, it goes through its mask plane. Either is drawn over a
    // cleared area, so that what its transparency leaves out does not
    // show the last picture there. An opaque picture is copied.
    const u32 mask = get(kMaskPlane);
    const DeepBitmap* deep = p.graphics_->deep(dest);
    const DeepBitmap* target = p.graphics_->deep(b.r32(rp + rp_BitMap));
    const bool alpha = (flags() & (kTranslucent | kAlphaSource)) ==
                           (kTranslucent | kAlphaSource) &&
                       deep != nullptr && deep->fmt == PixFmt::Argb32 && target != nullptr &&
                       target->fmt != PixFmt::Lut8;
    if (mask != 0 || alpha) {
        LibraryCall erase;
        erase.a[1] = rp;
        erase.d[0] = static_cast<u32>(left);
        erase.d[1] = static_cast<u32>(top);
        erase.d[2] = static_cast<u32>(left + w - 1);
        erase.d[3] = static_cast<u32>(top + h - 1);
        gfx(graphics_lvo::EraseRect, erase);
    }
    if (alpha) {
        p.graphics_->blt_alpha_rastport(dest, sx, sy, rp, left, top, w, h);
    } else if (mask != 0) {
        LibraryCall blit;
        blit.a[0] = dest;
        blit.d[0] = static_cast<u32>(sx);
        blit.d[1] = static_cast<u32>(sy);
        blit.a[1] = rp;
        blit.d[2] = static_cast<u32>(left);
        blit.d[3] = static_cast<u32>(top);
        blit.d[4] = static_cast<u32>(w);
        blit.d[5] = static_cast<u32>(h);
        blit.d[6] = 0xE0;
        blit.a[2] = mask;
        gfx(graphics_lvo::BltMaskBitMapRastPort, blit);
    } else {
        LibraryCall blit;
        blit.a[0] = dest;
        blit.d[0] = static_cast<u32>(sx);
        blit.d[1] = static_cast<u32>(sy);
        blit.a[1] = rp;
        blit.d[2] = static_cast<u32>(left);
        blit.d[3] = static_cast<u32>(top);
        blit.d[4] = static_cast<u32>(w);
        blit.d[5] = static_cast<u32>(h);
        blit.d[6] = kCopy;
        gfx(graphics_lvo::BltBitMapRastPort, blit);
    }
    if (select == 0 || stopped()) {
        return;
    }
    i32 x0 = static_cast<i16>(b.r16(select)) - sx;
    i32 y0 = static_cast<i16>(b.r16(select + 2)) - sy;
    i32 x1 = x0 + static_cast<i16>(b.r16(select + 4)) - 1;
    i32 y1 = y0 + static_cast<i16>(b.r16(select + 6)) - 1;
    if (x0 >= w || y0 >= h || x1 < 0 || y1 < 0 || x1 < x0 || y1 < y0) {
        return;
    }
    x0 = x0 < 0 ? 0 : x0;
    y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > w - 1 ? w - 1 : x1;
    y1 = y1 > h - 1 ? h - 1 : y1;
    // The RastPort's pen, draw mode and area pattern are put back after.
    const u32 pattern = b.r32(rp + rp_AreaPtrn);
    const u32 pattern_size = b.r8(rp + rp_AreaPtSz);
    const u32 pen = b.r8(rp + rp_FgPen);
    const u32 mode = b.r8(rp + rp_DrawMode);
    b.w32(rp + rp_AreaPtrn, p.stipple_);
    b.w8(rp + rp_AreaPtSz, kStippleRowsLog2);
    LibraryCall args;
    args.a[1] = rp;
    args.d[0] = ndk::JAM1;
    gfx(graphics_lvo::SetDrMd, args);
    args.d[0] = kSelectPen;
    gfx(graphics_lvo::SetAPen, args);
    LibraryCall fill;
    fill.a[1] = rp;
    fill.d[0] = static_cast<u32>(left + x0);
    fill.d[1] = static_cast<u32>(top + y0);
    fill.d[2] = static_cast<u32>(left + x1);
    fill.d[3] = static_cast<u32>(top + y1);
    gfx(graphics_lvo::RectFill, fill);
    args.d[0] = pen;
    gfx(graphics_lvo::SetAPen, args);
    args.d[0] = mode;
    gfx(graphics_lvo::SetDrMd, args);
    b.w32(rp + rp_AreaPtrn, pattern);
    b.w8(rp + rp_AreaPtSz, pattern_size);
}

// The FrameInfo datatypesclass keeps, as DTM_FRAMEBOX's answer; the
// result is datatypesclass's plus one.
u32 PictureDataType::Ops::frame_box(u32 msg) {
    const u32 result = boopsi().call_super(cl, object, msg);
    if (stopped()) {
        return 0;
    }
    const u32 out = b.r32(msg + 12);
    const u32 size = b.r32(msg + 16);
    if ((b.r32(msg + 20) & FRAMEF_SPECIFY) == 0 && out != 0) {
        const u32 info = frame_info();
        const u32 bytes = size < FrameInfo_SIZEOF ? size : FrameInfo_SIZEOF;
        for (u32 i = 0; info != 0 && i < bytes; ++i) {
            b.w8(out + i, b.r8(info + i));
        }
    }
    return result + 1;
}

}
