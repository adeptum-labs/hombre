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

#include "intuition_internal.hpp"

namespace hombre {

using namespace intuition_detail;

namespace {

// fillrectclass's instance data, after imageclass's Image.
constexpr u32 fill_Pattern = 0;
constexpr u32 fill_PatSize = 4;
constexpr u32 fill_Mode = 6;
static_assert(fill_Mode + 2 == kFillRectClassBytes);

// The default box fillrectclass and itexticlass have: 0,0 80x40.
constexpr u32 kDefaultImageWidth = 80;
constexpr u32 kDefaultImageHeight = 40;

// Sets the default width and height on a new image unless its tags name
// them.
void set_default_image_box(Bus& b, u32 image, u32 tags) {
    bool width = false;
    bool height = false;
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0) {
            break;
        }
        switch (b.r32(item)) {
        case ndk::IA_Width:
            width = true;
            break;
        case ndk::IA_Height:
            height = true;
            break;
        default:
            break;
        }
    }
    if (!width) {
        b.w16(image + image::Width, kDefaultImageWidth);
    }
    if (!height) {
        b.w16(image + image::Height, kDefaultImageHeight);
    }
}

// fillrectclass's own attributes of a tag list into its instance data, and
// how many of them it took.
u32 set_fillrect_attrs(Bus& b, u32 data, u32 tags) {
    u32 count = 0;
    u32 budget = tags::kMaxTagItems;
    u32 at = tags;
    for (;;) {
        const u32 item = tags::next(b, at, budget);
        if (item == 0) {
            break;
        }
        const u32 tag = b.r32(item);
        const u32 value = b.r32(item + 4);
        switch (tag) {
        case ndk::IA_APattern:
            b.w32(data + fill_Pattern, value);
            ++count;
            break;
        case ndk::IA_APatSize:
            b.w16(data + fill_PatSize, value);
            ++count;
            break;
        case ndk::IA_Mode:
            b.w16(data + fill_Mode, value);
            ++count;
            break;
        default:
            break;
        }
    }
    return count;
}

}

u32 Intuition::fillrect_class(void* ctx, u32 cl, u32 object, u32 msg) {
    return static_cast<Intuition*>(ctx)->fillrect_dispatch(cl, object, msg);
}

// fillrectclass: a box of IA_Width by IA_Height at IA_Left and IA_Top,
// filled in IA_APattern, 2^IA_APatSize rows of 16 bits, through IA_Mode
// with IA_FGPen and IA_BGPen; without a pattern, in the foreground pen.
// IM_DRAWFRAME takes its size from imp_Width and imp_Height instead.
u32 Intuition::fillrect_dispatch(u32 cl, u32 object, u32 msg) {
    Bus b(*machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    const u32 offset = b.r16(cl + ndk::cl_InstOffset);
    switch (method) {
    case ndk::OM_NEW: {
        const u32 made = boopsi_.call_super(cl, object, msg);
        if (made == 0) {
            return 0;
        }
        const u32 tags = b.r32(msg + 4);
        set_default_image_box(b, made, tags);
        set_fillrect_attrs(b, made + offset, tags);
        return b.ok() ? made : 0;
    }
    case ndk::OM_SET:
    case ndk::OM_UPDATE:
        return boopsi_.call_super(cl, object, msg) +
               set_fillrect_attrs(b, object + offset, b.r32(msg + 4));
    case ndk::IM_FRAMEBOX:
        return 0;
    case ndk::IM_DRAW:
    case ndk::IM_DRAWFRAME: {
        const u32 rp = b.r32(msg + 4);
        const i32 left = static_cast<i16>(b.r16(msg + 8)) +
                         static_cast<i16>(b.r16(object + image::LeftEdge));
        const i32 top = static_cast<i16>(b.r16(msg + 10)) +
                        static_cast<i16>(b.r16(object + image::TopEdge));
        i32 width = static_cast<i16>(b.r16(object + image::Width));
        i32 height = static_cast<i16>(b.r16(object + image::Height));
        if (method == ndk::IM_DRAWFRAME) {
            width = static_cast<i16>(b.r16(msg + 20));
            height = static_cast<i16>(b.r16(msg + 22));
        }
        if (graphics_ == nullptr || !b.ok() || rp == 0 || width <= 0 || height <= 0) {
            return 0;
        }
        const u32 fg = b.r8(object + image::PlanePick);
        const u32 bg = b.r8(object + image::PlaneOnOff);
        const u32 mode = b.r16(object + offset + fill_Mode);
        const u32 pattern = b.r32(object + offset + fill_Pattern);
        const u32 pat_size = b.r16(object + offset + fill_PatSize);
        const u32 fg_keep = b.r8(rp + ndk::rp_FgPen);
        const u32 bg_keep = b.r8(rp + ndk::rp_BgPen);
        const u32 mode_keep = b.r8(rp + ndk::rp_DrawMode);
        const u32 pattern_keep = b.r32(rp + ndk::rp_AreaPtrn);
        const u32 size_keep = b.r8(rp + ndk::rp_AreaPtSz);
        if (!b.ok()) {
            return 0;
        }
        begin_batch();
        b.w32(rp + ndk::rp_AreaPtrn, pattern);
        b.w8(rp + ndk::rp_AreaPtSz, pat_size);
        graphics_->set_pens(rp, fg, bg, mode);
        graphics_->rect_fill(rp, left, top, left + width - 1, top + height - 1);
        graphics_->set_pens(rp, fg_keep, bg_keep, mode_keep);
        b.w32(rp + ndk::rp_AreaPtrn, pattern_keep);
        b.w8(rp + ndk::rp_AreaPtSz, size_keep);
        end_batch();
        return 0;
    }
    default:
        return boopsi_.call_super(cl, object, msg);
    }
}

u32 Intuition::itext_class(void* ctx, u32 cl, u32 object, u32 msg) {
    return static_cast<Intuition*>(ctx)->itext_dispatch(cl, object, msg);
}

// itexticlass: the IntuiText chain IA_Data names, printed at IA_Left and
// IA_Top from the place IM_DRAW and IM_DRAWFRAME give, in JAM1 through
// IA_FGPen whatever the texts' own pens and modes say.
u32 Intuition::itext_dispatch(u32 cl, u32 object, u32 msg) {
    Bus b(*machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    switch (method) {
    case ndk::OM_NEW: {
        const u32 made = boopsi_.call_super(cl, object, msg);
        if (made != 0) {
            set_default_image_box(b, made, b.r32(msg + 4));
        }
        return b.ok() ? made : 0;
    }
    case ndk::IM_DRAW:
    case ndk::IM_DRAWFRAME: {
        const u32 rp = b.r32(msg + 4);
        const u32 it = b.r32(object + image::ImageData);
        const i32 left = static_cast<i16>(b.r16(msg + 8)) +
                         static_cast<i16>(b.r16(object + image::LeftEdge));
        const i32 top = static_cast<i16>(b.r16(msg + 10)) +
                        static_cast<i16>(b.r16(object + image::TopEdge));
        if (graphics_ == nullptr || !b.ok() || rp == 0 || it == 0) {
            return 0;
        }
        const u32 fg = b.r8(object + image::PlanePick);
        raster::TextStyle style;
        style.spacing = static_cast<i16>(b.r16(rp + ndk::rp_TxSpacing));
        style.algo = b.r8(rp + ndk::rp_AlgoStyle);
        begin_batch();
        IntuitionNatives::itext_chain(*this, b, rp, it, left, top, style, fg);
        end_batch();
        return 0;
    }
    default:
        return boopsi_.call_super(cl, object, msg);
    }
}

}
