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

#include "icon.hpp"

#include "../../image/remap.hpp"
#include "../exec/exec.hpp"
#include "../gfx.hpp"
#include "../graphics/graphics.hpp"
#include "../intuition/intuition.hpp"
#include "../tags.hpp"
#include "icon_internal.hpp"
#include "icon_png.hpp"

// DrawIconStateA: a colour icon's A,R,G,B images go onto a deep RastPort
// through the alpha blit and onto a planar one remapped to the screen's pens
// under a mask. Classic images are drawn as Intuition draws them, with the
// icon's frame, and GetIconRectangleA tells the area the drawing covers.

namespace hombre {

using native::Bus;
using namespace icon_detail;

namespace {

namespace remap = hombre::image::remap;

constexpr u32 kIdsSelectedDisabled = 8;

// The entries of DrawInfo.dri_Pens the frame takes: SHINEPEN and SHADOWPEN.
constexpr u32 kDriPens = 4;
constexpr u32 kShinePen = 3;
constexpr u32 kShadowPen = 4;

constexpr u32 kNoDistance = 0xFFFFFFFFu;

// The colour pen draws in: the ColorMap's, or the Workbench palette's for
// the first four pens when there is none.
bool pen_colour(Graphics& graphics, u32 colormap, u32 pen, u8& red, u8& green, u8& blue) {
    if (colormap != 0) {
        return graphics.color_of(colormap, pen, red, green, blue);
    }
    if (pen >= 4) {
        return false;
    }
    const u32 colour = icon_png::kWorkbenchColours[pen];
    red = static_cast<u8>(colour >> 16);
    green = static_cast<u8>(colour >> 8);
    blue = static_cast<u8>(colour);
    return true;
}

// The pen of the first pen_count whose colour is nearest red, green, blue.
u32 nearest_pen(Graphics& graphics, u32 colormap, u32 pen_count, u8 red, u8 green, u8 blue) {
    u32 best = 0;
    u32 best_distance = kNoDistance;
    for (u32 pen = 0; pen < pen_count; ++pen) {
        u8 pen_red = 0;
        u8 pen_green = 0;
        u8 pen_blue = 0;
        if (!pen_colour(graphics, colormap, pen, pen_red, pen_green, pen_blue)) {
            continue;
        }
        const i32 dr = static_cast<i32>(red) - pen_red;
        const i32 dg = static_cast<i32>(green) - pen_green;
        const i32 db = static_cast<i32>(blue) - pen_blue;
        const u32 distance = static_cast<u32>(dr * dr + dg * dg + db * db);
        if (distance < best_distance) {
            best_distance = distance;
            best = pen;
        }
    }
    return best;
}

}  // namespace

// helper: wiring of the libraries made before this one's use
void Icon::set_drawing(Graphics* graphics, Intuition* intuition) {
    graphics_ = graphics;
    intuition_ = intuition;
}

void Icon::draw_icon_state_native(Bus& b, u32 rp, u32 object, u32 label, i32 left, i32 top,
                                  u32 state, u32 list) {
    DrawOptions options;
    u32 budget = tags::kMaxTagItems;
    for (u32 item = tags::next(b, list, budget); item != 0; item = tags::next(b, list, budget)) {
        const u32 which = b.r32(item);
        const u32 value = b.r32(item + 4);
        if (!b.ok()) {
            break;
        }
        switch (which) {
        case tag::draw::Frameless:
            options.frameless = value != 0;
            break;
        case tag::draw::Borderless:
            options.borderless = value != 0;
            break;
        case tag::draw::EraseBackground:
            options.erase = value != 0;
            break;
        case tag::draw::IsLink:
            options.is_link = value != 0;
            break;
        case tag::draw::DrawInfo:
            options.draw_info = value;
            break;
        default:
            break;
        }
    }
    char text[kMaxNameChars + 1]{};
    if (label != 0 && !b.string(label, text, sizeof text)) {
        return;
    }
    draw_icon_state_body(rp, object, label != 0 ? text : nullptr, left, top, state, options);
}

// body of: DrawIconStateA draw_icon_state draw_icon_state_native
void Icon::draw_icon_state_body(u32 rp, u32 object, const char* label, i32 left, i32 top,
                                u32 state, const DrawOptions& options) {
    if (graphics_ == nullptr || intuition_ == nullptr || rp == 0 || object == 0) {
        return;
    }
    const bool selected = state == ndk::IDS_SELECTED || state == ndk::IDS_INACTIVESELECTED ||
                          state == kIdsSelectedDisabled;
    // A patch run by the drawing may give the object back: the record is
    // copied and only its serial says it still stands after a gate call.
    Block block;
    const Block* found = find_block(object);
    if (found != nullptr) {
        block = *found;
    }
    const bool colour = found != nullptr &&
                        (found->format == kFormatPng || found->real_images != 0) &&
                        colour_icons_;
    Bus b(*machine_);
    const u32 gadget = object + disk_object::Gadget;
    const u32 render = b.r32(gadget + ndk::gg_GadgetRender);
    const u32 select = b.r32(gadget + ndk::gg_SelectRender);
    i32 width = 0;
    i32 height = 0;
    if (colour) {
        width = block.width;
        height = block.height;
    } else if (render != 0) {
        width = static_cast<i16>(b.r16(render + icon_detail::image::Width));
        height = static_cast<i16>(b.r16(render + icon_detail::image::Height));
    } else {
        width = static_cast<i16>(b.r16(gadget + ndk::gg_Width));
        height = static_cast<i16>(b.r16(gadget + ndk::gg_Height));
    }
    if (!b.ok() || width <= 0 || height <= 0) {
        return;
    }
    const bool without_frame = options.frameless || options.borderless || frameless(object);
    const i32 bx = without_frame ? 0 : -emboss_[0];
    const i32 by = without_frame ? 0 : -emboss_[1];
    const i32 ix = left + bx;
    const i32 iy = top + by;
    const i32 box_x1 = ix + width - 1 + emboss_[2];
    const i32 box_y1 = iy + height - 1 + emboss_[3];
    if (without_frame && options.erase) {
        LibraryCall erase;
        erase.a[1] = rp;
        erase.d[0] = static_cast<u32>(ix);
        erase.d[1] = static_cast<u32>(iy);
        erase.d[2] = static_cast<u32>(ix + width - 1);
        erase.d[3] = static_cast<u32>(iy + height - 1);
        u32 d0 = 0;
        exec_->call_library(graphics_->graphics_base(), graphics_lvo::EraseRect, erase, d0);
    }
    if (!without_frame) {
        u32 shine = 2;
        u32 shadow = 1;
        if (options.draw_info != 0) {
            const u32 pens = b.r32(options.draw_info + kDriPens);
            if (pens != 0) {
                shine = b.r16(pens + kShinePen * 2);
                shadow = b.r16(pens + kShadowPen * 2);
            }
        }
        const u32 fg = b.r8(rp + ndk::rp_FgPen);
        const u32 bg = b.r8(rp + ndk::rp_BgPen);
        const u32 mode = b.r8(rp + ndk::rp_DrawMode);
        graphics_->set_pens(rp, selected ? shadow : shine, 0, ndk::JAM1);
        graphics_->rect_fill(rp, left, top, box_x1 - 1, top);
        graphics_->rect_fill(rp, left, top, left, box_y1 - 1);
        graphics_->set_pens(rp, selected ? shine : shadow, 0, ndk::JAM1);
        graphics_->rect_fill(rp, left + 1, box_y1, box_x1, box_y1);
        graphics_->rect_fill(rp, box_x1, top + 1, box_x1, box_y1);
        graphics_->set_pens(rp, fg, bg, mode);
    }
    if (colour && draw_colour(rp, object, block, selected ? 1u : 0u, ix, iy)) {
        // The colour image is drawn; the planar Image is its stand-in.
    } else if (render != 0) {
        if (selected && select != 0) {
            intuition_->draw_image(rp, select, ix, iy);
        } else if (selected) {
            intuition_->draw_image_complemented(rp, render, ix, iy);
        } else {
            intuition_->draw_image(rp, render, ix, iy);
        }
    }
    if (label == nullptr) {
        return;
    }
    u32 chars = 0;
    while (label[chars] != '\0') {
        ++chars;
    }
    const u32 font = b.r32(rp + ndk::rp_Font);
    const i32 text_width =
        static_cast<i32>(graphics_->text_width(font, reinterpret_cast<const u8*>(label), chars));
    const Graphics::FontMetrics metrics = graphics_->font_metrics(font);
    const i32 text_x = left + (box_x1 - left + 1 - text_width) / 2;
    const i32 baseline = box_y1 + 2 + metrics.baseline;
    graphics_->move(rp, text_x, baseline);
    graphics_->text_in(rp, font, reinterpret_cast<const u8*>(label), chars);
    if (options.is_link) {
        graphics_->rect_fill(rp, text_x, baseline + 1, text_x + text_width - 1, baseline + 1);
    }
}

// Draws the colour image which of the block: onto a deep RastPort through the
// alpha blit, onto a planar one through the screen's pens under the mask.
// False when it cannot, so that the classic Image is drawn instead.
bool Icon::draw_colour(u32 rp, u32 object, const Block& block, u32 which, i32 x, i32 y) {
    const u32 width = block.width;
    const u32 height = block.height;
    if (width == 0 || height == 0 || width > icon_png::kMaxSide ||
        height > icon_png::kMaxSide) {
        return false;
    }
    const u32 image_bytes = width * height * 4;
    const u32 mask_offset = block.mask[which] != 0 ? block.mask[which] : block.mask[0];
    if (block.argb == 0 || mask_offset == 0) {
        return false;
    }
    Bus b(*machine_);
    const u32 bitmap = b.r32(rp + ndk::rp_BitMap);
    const DeepBitmap* target = graphics_->deep(bitmap);
    if (target != nullptr) {
        const u32 bm = graphics_->alloc_deep_bitmap(width, height, PixFmt::Argb32);
        if (bm == 0) {
            return false;
        }
        const Block* now = find_block(object);
        const DeepBitmap* deep = graphics_->deep(bm);
        if (now == nullptr || now->serial != block.serial || deep == nullptr) {
            graphics_->free_deep_bitmap(bm);
            return false;
        }
        const u8* src = b.bytes_at(now->addr + now->argb + which * image_bytes, image_bytes);
        if (src == nullptr) {
            graphics_->free_deep_bitmap(bm);
            return false;
        }
        const u32 row_bytes = width * 4;
        for (u32 row = 0; row < height; ++row) {
            u8* to = b.bytes_at(deep->pixels + row * deep->bytes_per_row, row_bytes);
            if (to == nullptr) {
                break;
            }
            __builtin_memcpy(to, src + row * row_bytes, row_bytes);
        }
        if (b.ok()) {
            graphics_->blt_alpha_rastport(bm, 0, 0, rp, x, y, width, height);
        }
        graphics_->free_deep_bitmap(bm);
        return true;
    }
    const u32 depth = b.r8(bitmap + ndk::bm_Depth);
    if (!b.ok() || depth < 1 || depth > 8) {
        return false;
    }
    u32 colormap = 0;
    const u32 layer = b.r32(rp + ndk::rp_Layer);
    if (layer != 0) {
        const u32 window = b.r32(layer + ndk::ly_Window);
        if (window != 0) {
            const u32 screen = b.r32(window + ndk::wd_WScreen);
            if (screen != 0) {
                const u32 vp = b.r32(screen + ndk::sc_ViewPort);
                if (vp != 0) {
                    colormap = b.r32(vp + ndk::vp_ColorMap);
                }
            }
        }
    }
    if (colormap == 0 && global_screen_ != 0) {
        const u32 vp = b.r32(global_screen_ + ndk::sc_ViewPort);
        if (vp != 0) {
            colormap = b.r32(vp + ndk::vp_ColorMap);
        }
    }
    u8 background_red = 0xAA;
    u8 background_green = 0xAA;
    u8 background_blue = 0xAA;
    pen_colour(*graphics_, colormap, 0, background_red, background_green, background_blue);
    const u32 levels = remap::levels(depth);
    const u32 pen_count = 1u << depth;
    u8 cube_pens[125]{};
    for (u32 index = 0; index < levels * levels * levels; ++index) {
        u8 red = 0;
        u8 green = 0;
        u8 blue = 0;
        remap::cube_colour(index, levels, red, green, blue);
        cube_pens[index] = static_cast<u8>(nearest_pen(*graphics_, colormap, pen_count, red,
                                                       green, blue));
    }
    const u32 row = icon_png::row_bytes(width);
    const u32 plane_bytes = row * height;
    const u32 bytes = ndk::BitMap_SIZEOF + (depth + 1) * plane_bytes;
    const u32 bm = exec_->alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (bm == 0) {
        return false;
    }
    b.w16(bm + ndk::bm_BytesPerRow, row);
    b.w16(bm + ndk::bm_Rows, height);
    b.w8(bm + ndk::bm_Depth, depth);
    u8* planes[8]{};
    for (u32 plane = 0; plane < depth; ++plane) {
        const u32 at = bm + ndk::BitMap_SIZEOF + plane * plane_bytes;
        b.w32(bm + ndk::bm_Planes + plane * 4, at);
        planes[plane] = b.bytes_at(at, plane_bytes);
    }
    const u32 mask = bm + ndk::BitMap_SIZEOF + depth * plane_bytes;
    u8* mask_bits = b.bytes_at(mask, plane_bytes);
    const Block* now = find_block(object);
    if (now == nullptr || now->serial != block.serial || !b.ok()) {
        exec_->free_mem(bm, bytes);
        return false;
    }
    const u8* image = b.bytes_at(now->addr + now->argb + which * image_bytes, image_bytes);
    if (image == nullptr || mask_bits == nullptr) {
        exec_->free_mem(bm, bytes);
        return false;
    }
    for (u32 py = 0; py < height; ++py) {
        for (u32 px = 0; px < width; ++px) {
            const u8* pixel = image + (py * width + px) * 4;
            const u32 alpha = pixel[0];
            if (alpha < 128) {
                continue;
            }
            const u32 bit = 0x80u >> (px & 7);
            mask_bits[py * row + (px >> 3)] =
                static_cast<u8>(mask_bits[py * row + (px >> 3)] | bit);
            const u8 red = remap::blend(pixel[1], background_red, alpha);
            const u8 green = remap::blend(pixel[2], background_green, alpha);
            const u8 blue = remap::blend(pixel[3], background_blue, alpha);
            const u32 pen =
                cube_pens[remap::cube_index(red, green, blue, px, py, levels)];
            for (u32 plane = 0; plane < depth; ++plane) {
                if ((pen & (1u << plane)) != 0) {
                    planes[plane][py * row + (px >> 3)] =
                        static_cast<u8>(planes[plane][py * row + (px >> 3)] | bit);
                }
            }
        }
    }
    graphics_->blt_mask_bitmap_rastport(bm, 0, 0, rp, x, y, width, height, 0xE0, mask);
    exec_->free_mem(bm, bytes);
    return true;
}

// body of: GetIconRectangleA get_icon_rectangle
u32 Icon::get_icon_rectangle(u32 rp, u32 object, u32 label, u32 rect, u32 list) {
    if (object == 0 || rect == 0) {
        return 0;
    }
    Bus b(*machine_);
    const Block* block = find_block(object);
    i32 width = 0;
    i32 height = 0;
    if (block != nullptr && block->real_images != 0) {
        width = block->width;
        height = block->height;
    } else {
        const u32 gadget = object + disk_object::Gadget;
        const u32 render = b.r32(gadget + ndk::gg_GadgetRender);
        if (render != 0) {
            width = static_cast<i16>(b.r16(render + icon_detail::image::Width));
            height = static_cast<i16>(b.r16(render + icon_detail::image::Height));
        } else {
            width = static_cast<i16>(b.r16(gadget + ndk::gg_Width));
            height = static_cast<i16>(b.r16(gadget + ndk::gg_Height));
        }
    }
    if (!b.ok()) {
        return 0;
    }
    const bool borderless = tags::data(b, tag::draw::Borderless, list, 0) != 0;
    const i32 across = borderless ? 0 : emboss_[2] - emboss_[0];
    const i32 down = borderless ? 0 : emboss_[3] - emboss_[1];
    i32 x0 = 0;
    i32 y0 = 0;
    i32 x1 = width - 1 + across;
    i32 y1 = height - 1 + down;
    if (rp != 0 && label != 0 && graphics_ != nullptr) {
        char text[kMaxNameChars + 1]{};
        if (b.string(label, text, sizeof text)) {
            u32 chars = 0;
            while (text[chars] != '\0') {
                ++chars;
            }
            const u32 font = b.r32(rp + ndk::rp_Font);
            const i32 text_width = static_cast<i32>(graphics_->text_width(
                font, reinterpret_cast<const u8*>(text), chars));
            const Graphics::FontMetrics metrics = graphics_->font_metrics(font);
            const i32 text_x = (x1 - x0 + 1 - text_width) / 2;
            if (text_x < x0) {
                x0 = text_x;
            }
            if (text_x + text_width - 1 > x1) {
                x1 = text_x + text_width - 1;
            }
            y1 = y1 + 2 + metrics.y_size;
        }
    }
    if (x0 < -32768 || x0 > 32767 || y0 < -32768 || y0 > 32767 || x1 < -32768 || x1 > 32767 ||
        y1 < -32768 || y1 > 32767) {
        return 0;
    }
    b.w16(rect, static_cast<u32>(x0));
    b.w16(rect + 2, static_cast<u32>(y0));
    b.w16(rect + 4, static_cast<u32>(x1));
    b.w16(rect + 6, static_cast<u32>(y1));
    return b.ok() ? 1 : 0;
}

}
