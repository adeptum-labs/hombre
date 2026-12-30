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

#include "../graphics/lock_set.hpp"

namespace hombre {

using namespace intuition_detail;

namespace {

// struct DrawInfo (intuition/screens.h) and the 3.1 default pens:
// DETAILPEN, BLOCKPEN, TEXTPEN, SHINEPEN, SHADOWPEN, FILLPEN, FILLTEXTPEN,
// BACKGROUNDPEN, HIGHLIGHTTEXTPEN, BARDETAILPEN, BARBLOCKPEN, BARTRIMPEN.
constexpr u32 kDriVersion = 0;
constexpr u32 kDriNumPens = 2;
constexpr u32 kDriResolutionX = 14;
constexpr u32 kDriResolutionY = 16;
constexpr u32 kDriFlags = 18;
// Window.MenuStrip and the fields of Menu, MenuItem and IntuiText menu
// strips carry.
constexpr u32 kDriNewLook = 1;

// The outline of a selection box is two rings of dashes, the outer one
// through the box's corners and the inner one against it, each dash this
// long. Where the outer ring is dark the inner one is light and the other
// way round, so every stretch of an edge shows both colours side by side.
constexpr i32 kDragBoxDash = 4;
constexpr u32 kDragBoxRings = 2;
constexpr u32 kDragBoxStrips = 4 * kDragBoxRings;

// The outline of a box as strips one pixel thick, four to a ring: its top
// and bottom rows, then its left and right columns between them, and the
// same of the box one pixel in. A box one pixel high has no bottom row of
// its own, one a pixel wide no right column, and one of two pixels either
// way no inner ring, so no pixel is in two strips; a strip a box lacks is
// empty, as all are for an empty box.
struct BoxOutline {
    Rect strip[kDragBoxStrips];
};

BoxOutline box_outline(Rect box) {
    BoxOutline outline{};
    for (u32 ring = 0; ring < kDragBoxRings; ++ring) {
        Rect* strip = outline.strip + ring * 4;
        strip[0] = strip[1] = strip[2] = strip[3] = Rect{0, 0, -1, -1};
        if (empty_rect(box)) {
            continue;
        }
        strip[0] = Rect{box.x0, box.y0, box.x1, box.y0};
        if (box.y1 > box.y0) {
            strip[1] = Rect{box.x0, box.y1, box.x1, box.y1};
        }
        if (box.y1 - box.y0 >= 2) {
            strip[2] = Rect{box.x0, box.y0 + 1, box.x0, box.y1 - 1};
            if (box.x1 > box.x0) {
                strip[3] = Rect{box.x1, box.y0 + 1, box.x1, box.y1 - 1};
            }
        }
        box = Rect{box.x0 + 1, box.y0 + 1, box.x1 - 1, box.y1 - 1};
    }
    return outline;
}

// For two strips that lie along one row or one column and share pixels:
// the pixels before and after the shared ones, which only one of the two
// has. False for any other two strips.
bool strip_ends(const Rect& a, const Rect& b, Rect& head, Rect& tail) {
    if (empty_rect(a) || empty_rect(b)) {
        return false;
    }
    if (a.y0 == a.y1 && b.y0 == b.y1 && a.y0 == b.y0 && a.x0 <= b.x1 && b.x0 <= a.x1) {
        head = Rect{smaller(a.x0, b.x0), a.y0, larger(a.x0, b.x0) - 1, a.y0};
        tail = Rect{smaller(a.x1, b.x1) + 1, a.y0, larger(a.x1, b.x1), a.y0};
        return true;
    }
    if (a.x0 == a.x1 && b.x0 == b.x1 && a.x0 == b.x0 && a.y0 <= b.y1 && b.y0 <= a.y1) {
        head = Rect{a.x0, smaller(a.y0, b.y0), a.x0, larger(a.y0, b.y0) - 1};
        tail = Rect{a.x0, smaller(a.y1, b.y1) + 1, a.x0, larger(a.y1, b.y1)};
        return true;
    }
    return false;
}

// The part of the rectangle with its top-left corner at x0, y0 that lies
// inside the view's clip and bitmap, as bitmap coordinates.
bool clip_image_rect(const raster::RastPortView& view, i64 x0, i64 y0, i32 width, i32 height,
                     Rect& out) {
    i64 left = x0 > view.clip.x0 ? x0 : view.clip.x0;
    i64 top = y0 > view.clip.y0 ? y0 : view.clip.y0;
    i64 right = x0 + width - 1;
    i64 bottom = y0 + height - 1;
    if (right > view.clip.x1) {
        right = view.clip.x1;
    }
    if (bottom > view.clip.y1) {
        bottom = view.clip.y1;
    }
    const i64 bitmap_width = static_cast<i64>(view.bitmap.bytes_per_row) << 3;
    const i64 bitmap_height = static_cast<i64>(view.bitmap.rows);
    if (left < 0) {
        left = 0;
    }
    if (top < 0) {
        top = 0;
    }
    if (right >= bitmap_width) {
        right = bitmap_width - 1;
    }
    if (bottom >= bitmap_height) {
        bottom = bitmap_height - 1;
    }
    if (left > right || top > bottom) {
        return false;
    }
    out = Rect{static_cast<i32>(left), static_cast<i32>(top), static_cast<i32>(right),
               static_cast<i32>(bottom)};
    return true;
}

}

// body of: GetScreenDrawInfo screen_draw_info get_screen_draw_info
u32 Intuition::screen_draw_info_body(u32 screen) {
    ScreenRecord* found = screen != 0 ? find_screen_record(screen) : nullptr;
    if (found == nullptr) {
        return 0;
    }
    ScreenRecord& rec = *found;
    if (rec.draw_info == 0) {
        const u32 di = exec_->alloc_mem(kDrawInfoBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (di == 0) {
            return 0;
        }
        Bus b(*machine_);
        const u16* source = kDefaultDriPens;
        if (default_candidate(screen)) {
            const u16* prefs = pen_prefs_for(rec.depth);
            if (prefs != nullptr) {
                source = prefs;
            }
        }
        const u32 pens = di + kDrawInfoPensAt;
        for (u32 i = 0; i < kDriPenCount; ++i) {
            b.w16(pens + i * 2, source[i]);
        }
        b.w16(pens + kDriPenCount * 2, 0xFFFF);
        b.w16(di + kDriVersion, 2);
        b.w16(di + kDriNumPens, kDriPenCount);
        b.w32(di + kDriPens, pens);
        b.w32(di + kDriFont, rec.font);
        b.w16(di + kDriDepth, static_cast<u16>(rec.depth));
        b.w16(di + kDriResolutionX, 44);
        b.w16(di + kDriResolutionY, 44);
        b.w32(di + kDriFlags, kDriNewLook);
        if (!b.ok()) {
            exec_->free_mem(di, kDrawInfoBytes);
            return 0;
        }
        rec.draw_info = di;
    }
    return rec.draw_info;
}

namespace {

// A GadgetInfo and the RastPort its gi_RastPort names.
constexpr u32 kGadgetRastPort = ndk::GadgetInfo_SIZEOF + 2;
constexpr u32 kGadgetInfoBytes = kGadgetRastPort + ndk::RastPort_SIZEOF;

}

u32 Intuition::make_gadget_info(u32 window, u32 requester) {
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || exec_ == nullptr) {
        return 0;
    }
    u16 domain_width = 0;
    u16 domain_height = 0;
    u32 requester_layer = 0;
    {
        Bus check(*machine_);
        if (requester != 0 &&
            !requester_size(check, window, requester, domain_width, domain_height,
                            &requester_layer)) {
            return 0;
        }
        if (!check.ok()) {
            return 0;
        }
    }
    const u32 info = exec_->alloc_mem(kGadgetInfoBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (info == 0) {
        return 0;
    }
    const u32 rp = info + kGadgetRastPort;
    graphics_->init_rastport(rp);
    rec = find_window_record(window);
    if (rec == nullptr) {
        exec_->free_mem(info, kGadgetInfoBytes);
        return 0;
    }
    if (requester != 0) {
        Bus check(*machine_);
        if (!requester_size(check, window, requester, domain_width, domain_height,
                            &requester_layer)) {
            exec_->free_mem(info, kGadgetInfoBytes);
            return 0;
        }
    }
    Bus b(*machine_);
    const u32 screen = b.r32(window + ndk::wd_WScreen);
    const u32 layer =
        requester != 0 && requester_layer != 0 ? requester_layer : rec->layer;
    b.w32(info + ndk::gi_Screen, screen);
    b.w32(info + ndk::gi_Window, window);
    b.w32(info + ndk::gi_Requester, requester);
    b.w32(info + ndk::gi_RastPort, rp);
    b.w32(rp + ndk::rp_Layer,
          requester != 0 && requester_layer != 0 ? requester_layer
                                                 : b.r32(rec->rp + ndk::rp_Layer));
    b.w32(rp + ndk::rp_BitMap, b.r32(rec->rp + ndk::rp_BitMap));
    b.w32(rp + ndk::rp_Font, b.r32(rec->rp + ndk::rp_Font));
    b.w8(rp + ndk::rp_AlgoStyle, b.r8(rec->rp + ndk::rp_AlgoStyle));
    for (const u32 field :
         {ndk::rp_TxHeight, ndk::rp_TxWidth, ndk::rp_TxBaseline, ndk::rp_TxSpacing}) {
        b.w16(rp + field, b.r16(rec->rp + field));
    }
    b.w32(info + ndk::gi_Layer, layer);
    const u16 width =
        requester != 0 ? domain_width : static_cast<u16>(b.r16(window + ndk::wd_Width));
    const u16 height =
        requester != 0 ? domain_height : static_cast<u16>(b.r16(window + ndk::wd_Height));
    b.w16(info + ndk::gi_Domain, 0);
    b.w16(info + ndk::gi_Domain + 2, 0);
    b.w16(info + ndk::gi_Domain + 4, width);
    b.w16(info + ndk::gi_Domain + 6, height);
    b.w8(info + ndk::gi_Pens, b.r8(window + ndk::wd_DetailPen));
    b.w8(info + ndk::gi_Pens + 1, b.r8(window + ndk::wd_BlockPen));
    b.w32(info + ndk::gi_DrInfo, screen_draw_info(screen));
    if (!b.ok()) {
        exec_->free_mem(info, kGadgetInfoBytes);
        return 0;
    }
    gadget_infos_.push_back(info);
    return info;
}

void Intuition::free_gadget_info(u32 info) {
    if (info != 0 && exec_ != nullptr) {
        std::erase(gadget_infos_, info);
        exec_->free_mem(info, kGadgetInfoBytes);
    }
}

void Intuition::forget_layer(u32 layer) {
    if (layer == 0 || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    for (const u32 info : gadget_infos_) {
        const u32 rp = b.r32(info + ndk::gi_RastPort);
        if (b.r32(info + ndk::gi_Layer) != layer &&
            (rp == 0 || b.r32(rp + ndk::rp_Layer) != layer)) {
            continue;
        }
        b.w32(info + ndk::gi_Layer, 0);
        if (rp != 0) {
            b.w32(rp + ndk::rp_Layer, 0);
            b.w32(rp + ndk::rp_BitMap, 0);
        }
    }
}

// body of: DrawImage draw_image
void Intuition::draw_image_body(u32 rp, u32 image, i32 left, i32 top) {
    draw_image_mode(rp, image, left, top, ndk::IDS_NORMAL, 0);
}

// A selected icon without an image of its own: its image with the pens
// complemented in the image's planes, as the Workbench shows it.
void Intuition::draw_image_complemented(u32 rp, u32 image, i32 left, i32 top) {
    if (machine_ == nullptr || rp == 0 || image == 0) {
        return;
    }
    Bus b(*machine_);
    if (static_cast<u16>(b.r16(image + image::Depth)) == ndk::CUSTOMIMAGEDEPTH &&
        boopsi_.is_object(image)) {
        draw_image_mode(rp, image, left, top, ndk::IDS_SELECTED, 0);
        return;
    }
    const DrawLock lock(*graphics_, rp);
    if (!lock) {
        return;
    }
    const raster::RastPortView view = raster::load_rastport(b, rp);
    if (view.ok) {
        draw_image_view(b, view, image, left, top, Complement::ImagePlanes, true);
    }
}

// body of: DrawImageState draw_image_state
void Intuition::draw_image_state_body(u32 rp, u32 image, i32 left, i32 top, u32 state,
                                      u32 draw_info) {
    draw_image_mode(rp, image, left, top, state, draw_info);
}

// body of: ReportMouse report_mouse
void Intuition::report_mouse_body(u32 window, bool on) {
    if (machine_ == nullptr || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    const u32 flags = b.r32(window + ndk::wd_Flags);
    b.w32(window + ndk::wd_Flags,
          on ? flags | ndk::WFLG_REPORTMOUSE : flags & ~ndk::WFLG_REPORTMOUSE);
}

// The place on its screen of a dragged image and the images chained to it;
// empty for one that shows nothing.
Rect Intuition::drag_icon_rect(Bus& b, const DragIcon& icon) const {
    Rect all{0, 0, -1, -1};
    u32 current = icon.image;
    for (ListLoop loop; current != 0 && !loop.met(current);) {
        const i32 left = icon.x + static_cast<i16>(b.r16(current + image::LeftEdge));
        const i32 top = icon.y + static_cast<i16>(b.r16(current + image::TopEdge));
        const i32 width = static_cast<i16>(b.r16(current + image::Width));
        const i32 height = static_cast<i16>(b.r16(current + image::Height));
        const u32 next = b.r32(current + image::NextImage);
        if (!b.ok()) {
            break;
        }
        if (width > 0 && height > 0) {
            all = unite_rect(all, Rect{left, top, left + width - 1, top + height - 1});
        }
        current = next;
    }
    return all;
}

void Intuition::set_drag_images(u32 screen, const std::vector<DragIcon>& icons) {
    if (machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    IconDrag old = std::move(icon_drag_);
    icon_drag_ = IconDrag{};
    if (screen != 0 && !icons.empty()) {
        icon_drag_.screen = screen;
        icon_drag_.icons = icons;
        icon_drag_.rects.reserve(icons.size());
        for (const DragIcon& icon : icons) {
            icon_drag_.rects.push_back(drag_icon_rect(b, icon));
        }
    }
    // An image that overlaps the place it had is composed with that place
    // in one go; every other place, left or taken, on its own.
    std::vector<Rect> taken = icon_drag_.rects;
    if (old.screen == icon_drag_.screen) {
        for (usize i = 0; i < old.rects.size() && i < taken.size(); ++i) {
            if (!empty_rect(intersect_rect(old.rects[i], taken[i]))) {
                taken[i] = unite_rect(taken[i], old.rects[i]);
                old.rects[i] = Rect{0, 0, -1, -1};
            }
        }
    }
    for (const Rect& vacated : old.rects) {
        compose(old.screen, vacated);
    }
    for (const Rect& place : taken) {
        compose(icon_drag_.screen, place);
    }
}

void Intuition::clear_drag_images() {
    set_drag_images(0, {});
}

void Intuition::set_drag_box(u32 screen, const Rect& box) {
    if (machine_ == nullptr) {
        return;
    }
    const DragBox old = drag_box_;
    drag_box_ = screen != 0 && !empty_rect(box) ? DragBox{screen, box} : DragBox{};
    // A strip's dashes depend on its place in the outline and on the
    // screen column or row alone, so where an edge only grew or shrank
    // along its line the pixels both boxes have keep their look, and the
    // ends that came or went are all there is to compose. Any other edge is
    // composed where it was and where it is, both of its rings in one go.
    const BoxOutline was = box_outline(old.box);
    const BoxOutline is = box_outline(drag_box_.box);
    for (u32 side = 0; side < 4; ++side) {
        bool ends_only = old.screen == drag_box_.screen;
        Rect heads{0, 0, -1, -1};
        Rect tails{0, 0, -1, -1};
        Rect gone{0, 0, -1, -1};
        Rect come{0, 0, -1, -1};
        for (u32 ring = 0; ring < kDragBoxRings; ++ring) {
            const Rect& before = was.strip[ring * 4 + side];
            const Rect& after = is.strip[ring * 4 + side];
            Rect head{};
            Rect tail{};
            if (empty_rect(before) && empty_rect(after)) {
                continue;
            }
            if (ends_only && strip_ends(before, after, head, tail)) {
                heads = unite_rect(heads, head);
                tails = unite_rect(tails, tail);
            } else {
                ends_only = false;
            }
            gone = unite_rect(gone, before);
            come = unite_rect(come, after);
        }
        if (ends_only) {
            compose(drag_box_.screen, heads);
            compose(drag_box_.screen, tails);
        } else {
            compose(old.screen, gone);
            compose(drag_box_.screen, come);
        }
    }
}

void Intuition::clear_drag_box() {
    set_drag_box(0, Rect{0, 0, -1, -1});
}

void Intuition::draw_drag_box(Bus& b, const raster::Bitmap& bitmap, const ScreenRecord& srec,
                              const Rect& clip) {
    if (empty_rect(intersect_rect(drag_box_.box, clip))) {
        return;
    }
    // The dark and the light edge of a window's frame: the frame pens of
    // the modern look, which follow the DrawInfo's SHADOWPEN and SHINEPEN,
    // and those two pens themselves on a screen of the classic look.
    u32 dark = chrome::physical_pen(chrome::kFrameDark, srec.depth);
    u32 light = chrome::physical_pen(chrome::kFrameLight, srec.depth);
    if (chrome::skin_for_depth(srec.depth) == chrome::Skin::Classic) {
        const chrome::DrawInfoPens pens =
            screen_pens(b, srec.draw_info, pen_prefs_for(srec.depth));
        dark = pens.pen[sysimage::ShadowPen];
        light = pens.pen[sysimage::ShinePen];
    }
    // Two pens that are one on a screen of few planes still have to differ.
    const u32 pen_mask = srec.depth >= 8 ? 0xFFu : (1u << srec.depth) - 1;
    dark &= pen_mask;
    light &= pen_mask;
    if (light == dark) {
        light = dark ^ 1u;
    }
    const raster::Clip all{clip.x0, clip.y0, clip.x1, clip.y1};
    const BoxOutline outline = box_outline(drag_box_.box);
    for (u32 i = 0; i < kDragBoxStrips; ++i) {
        const Rect part = intersect_rect(outline.strip[i], clip);
        if (empty_rect(part)) {
            continue;
        }
        // Along the strip, a run of one pen at a time: a row's dashes
        // change with the screen column and a column's with the screen
        // row, the inner ring's the other way round from the outer one's.
        const bool across = i % 4 < 2;
        const bool inner = i / 4 != 0;
        const i32 end = across ? part.x1 : part.y1;
        const i32 other = across ? part.y0 : part.x0;
        i32 at = across ? part.x0 : part.y0;
        while (at <= end && b.ok()) {
            const i32 phase = at % (2 * kDragBoxDash);
            const i32 last = smaller(end, at + kDragBoxDash - phase % kDragBoxDash - 1);
            const Rect run = across ? Rect{at, other, last, other} : Rect{other, at, other, last};
            raster::fill_rect(b, bitmap, all, run,
                              (phase >= kDragBoxDash) != inner ? light : dark);
            at = last + 1;
        }
    }
}

// A program that shows how other pens would look, as Palette does, draws
// with a DrawInfo it made itself. A copy of a screen's has the screen's pens.
bool Intuition::has_own_pens(void* ctx, u32 draw_info) {
    const Intuition& in = *static_cast<const Intuition*>(ctx);
    if (in.machine_ == nullptr || draw_info == 0) {
        return false;
    }
    Bus b(*in.machine_);
    const u32 pens = b.r32(draw_info + kDriPens);
    for (const ScreenRecord& rec : in.screen_records_) {
        if (rec.draw_info != 0 &&
            (rec.draw_info == draw_info || b.r32(rec.draw_info + kDriPens) == pens)) {
            return false;
        }
    }
    return b.ok();
}

void Intuition::draw_sys_image(void* ctx, u32 rp, u32 which, i32 left, i32 top, i32 width,
                               i32 height, u32 state, u32 draw_info) {
    Intuition& in = *static_cast<Intuition*>(ctx);
    if (in.machine_ == nullptr || in.graphics_ == nullptr) {
        return;
    }
    Bus b(*in.machine_);
    u16 pens[sysimage::kPenCount];
    sysimage::read_pens(b, draw_info, pens);
    // The caller's pens and draw mode stay as they were: programs draw their
    // text after an image without setting them again.
    const u32 fg = b.r8(rp + ndk::rp_FgPen);
    const u32 bg = b.r8(rp + ndk::rp_BgPen);
    const u32 mode = b.r8(rp + ndk::rp_DrawMode);
    sysimage::draw(*in.graphics_, b, rp, which,
                   Rect{left, top, left + width - 1, top + height - 1}, state, pens,
                   has_own_pens(ctx, draw_info) ? chrome::Skin::Classic : in.gadget_skin(rp));
    if (b.ok()) {
        in.graphics_->set_pens(rp, fg, bg, mode);
    }
}

void Intuition::draw_image_mode(u32 rp, u32 image, i32 left, i32 top, u32 state,
                                u32 draw_info) {
    if (machine_ == nullptr || rp == 0 || image == 0) {
        return;
    }
    Bus b(*machine_);
    const bool complement = state == ndk::IDS_SELECTED || state == ndk::IDS_INACTIVESELECTED;
    // A BOOPSI image draws itself.
    if (static_cast<u16>(b.r16(image + image::Depth)) == ndk::CUSTOMIMAGEDEPTH &&
        boopsi_.is_object(image)) {
        const u32 screen = display_ != nullptr ? display_->front_screen : 0;
        const u32 info = draw_info != 0
                             ? draw_info
                             : (screen != 0 ? screen_draw_info(screen) : 0);
        const u32 msg[] = {ndk::IM_DRAW, rp, pack_point(left, top), state, info};
        boopsi_.send(boopsi_.class_of(image), image, msg, 5);
        return;
    }
    const DrawLock lock(*graphics_, rp);
    if (!lock) {
        return;
    }
    const raster::RastPortView view = raster::load_rastport(b, rp);
    if (!view.ok) {
        return;
    }
    draw_image_view(b, view, image, left, top,
                    complement ? Complement::Bitmap : Complement::None, true);
}

// PointInImage(point D0, image A0): whether the point lies in the box of
// the image, or in what a BOOPSI image takes for itself. No image has them
// all.
void IntuitionNatives::point_in_image(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    const u32 at = m.cpu.a[0];
    if (at == 0) {
        native::set_result(m, 1);
        return;
    }
    Bus b(m);
    const i32 x =
        static_cast<i16>(m.cpu.d[0] >> 16) - static_cast<i16>(b.r16(at + image::LeftEdge));
    const i32 y = static_cast<i16>(m.cpu.d[0]) - static_cast<i16>(b.r16(at + image::TopEdge));
    const i32 width = static_cast<i16>(b.r16(at + image::Width));
    const i32 height = static_cast<i16>(b.r16(at + image::Height));
    const bool custom = static_cast<u16>(b.r16(at + image::Depth)) == ndk::CUSTOMIMAGEDEPTH;
    if (!b.ok()) {
        return;
    }
    bool inside = x >= 0 && y >= 0 && x < width && y < height;
    if (custom && in.boopsi_.is_object(at)) {
        const u32 msg[] = {ndk::IM_HITTEST, pack_point(x, y)};
        inside = in.boopsi_.send(in.boopsi_.class_of(at), at, msg, 2) != 0;
    }
    native::set_result(m, inside ? 1 : 0);
}

void Intuition::draw_image_view(Bus& b, const raster::RastPortView& view, u32 image, i32 left,
                                i32 top, Complement complement, bool damage) {
    const raster::AccelGuard accel;
    const i64 origin_x = static_cast<i64>(left) + view.origin_x;
    const i64 origin_y = static_cast<i64>(top) + view.origin_y;
    u32 current = image;
    for (ListLoop loop; current != 0 && !loop.met(current);) {
        const i32 img_left = static_cast<i16>(b.r16(current + image::LeftEdge));
        const i32 img_top = static_cast<i16>(b.r16(current + image::TopEdge));
        const i32 width = static_cast<i16>(b.r16(current + image::Width));
        const i32 height = static_cast<i16>(b.r16(current + image::Height));
        const i32 depth = static_cast<i16>(b.r16(current + image::Depth));
        const u32 data = b.r32(current + image::ImageData);
        const u32 plane_pick = b.r8(current + image::PlanePick);
        const u32 plane_on_off = b.r8(current + image::PlaneOnOff);
        const u32 next = b.r32(current + image::NextImage);
        if (!b.ok()) {
            return;
        }
        Rect area{0, 0, -1, -1};
        if (width > 0 && height > 0 && depth >= 0 && depth <= 8 &&
            clip_image_rect(view, origin_x + img_left, origin_y + img_top, width, height, area)) {
            // A complemented image has every pen of its box turned over in
            // the two low planes, as Intuition's highlights are.
            const u32 pen_mask =
                view.bitmap.depth >= 8 ? 0xFFu : (1u << view.bitmap.depth) - 1;
            if (data == 0 || depth == 0) {
                const Rect filled = raster::fill_rect(
                    b, view.bitmap, view.clip, area,
                    complement != Complement::None ? (plane_on_off ^ kHighlightPlanes) & pen_mask
                                                   : plane_on_off);
                if (b.ok() && damage) {
                    report_image_damage(view, filled);
                }
            } else {
                const u32 row_bytes = ((static_cast<u32>(width) + 15) / 16) * 2;
                const u32 plane_bytes = row_bytes * static_cast<u32>(height);
                const u64 all_bytes = static_cast<u64>(plane_bytes) * static_cast<u32>(depth);
                if (all_bytes <= 0xFFFFFFFFu &&
                    b.bytes_at(data, static_cast<u32>(all_bytes)) != nullptr) {
                    i32 plane_of_bit[8]{};
                    u32 fixed = 0;
                    u32 used = 0;
                    for (u32 bit = 0; bit < 8; ++bit) {
                        if ((plane_pick & (1u << bit)) != 0) {
                            plane_of_bit[bit] = static_cast<i32>(used++);
                        } else {
                            plane_of_bit[bit] = -1;
                            if ((plane_on_off & (1u << bit)) != 0) {
                                fixed |= 1u << bit;
                            }
                        }
                    }
                    // The image's own planes, and at least the two of the
                    // four colours icons are drawn in; a complement in only
                    // those keeps an image's pens among its own, so a
                    // selected icon of four colours looks the same on every
                    // depth.
                    u32 flip = kHighlightPlanes & pen_mask;
                    if (complement == Complement::ImagePlanes) {
                        flip = 3;
                        for (u32 bit = 0; bit < 8; ++bit) {
                            if (plane_of_bit[bit] >= 0 && plane_of_bit[bit] < depth) {
                                flip |= 1u << bit;
                            }
                        }
                        flip &= pen_mask;
                    }
                    const i64 image_x = origin_x + img_left;
                    const i64 image_y = origin_y + img_top;
                    for (i64 y = area.y0; y <= area.y1; ++y) {
                        const u32 row = static_cast<u32>(y - image_y);
                        const u8* planes[8]{};
                        for (u32 plane = 0; plane < static_cast<u32>(depth); ++plane) {
                            planes[plane] = b.bytes_at(
                                data + plane * plane_bytes + row * row_bytes, row_bytes);
                        }
                        if (!b.ok()) {
                            return;
                        }
                        for (i64 x = area.x0; x <= area.x1; ++x) {
                            const u32 column = static_cast<u32>(x - image_x);
                            const u8 mask = static_cast<u8>(0x80u >> (column & 7));
                            u32 pen = fixed;
                            for (u32 bit = 0; bit < 8; ++bit) {
                                const i32 plane = plane_of_bit[bit];
                                if (plane >= 0 && static_cast<u32>(plane) < static_cast<u32>(depth) &&
                                    (planes[plane][column >> 3] & mask) != 0) {
                                    pen |= 1u << bit;
                                }
                            }
                            if (view.clip.region != 0 &&
                                !raster::in_clip(b, view.clip, static_cast<i32>(x),
                                                 static_cast<i32>(y))) {
                                continue;
                            }
                            if (complement != Complement::None) {
                                pen = (pen ^ flip) & pen_mask;
                            }
                            raster::write_pixel(b, view.bitmap, static_cast<i32>(x),
                                                static_cast<i32>(y), pen);
                        }
                    }
                    if (b.ok() && damage) {
                        report_image_damage(view, area);
                    }
                }
            }
        }
        current = next;
    }
}

// body of: EraseImage erase_image
void Intuition::erase_image_body(u32 rp, u32 image, i32 left, i32 top) {
    const raster::AccelGuard accel;
    if (machine_ == nullptr || rp == 0 || image == 0) {
        return;
    }
    Bus b(*machine_);
    const DrawLock lock(*graphics_, rp);
    if (!lock) {
        return;
    }
    const raster::RastPortView view = raster::load_rastport(b, rp);
    if (!view.ok) {
        return;
    }
    // Erasing clears, as EraseRect does where no backfill hook draws.
    const u32 pen = 0;
    const i64 origin_x = static_cast<i64>(left) + view.origin_x;
    const i64 origin_y = static_cast<i64>(top) + view.origin_y;
    u32 current = image;
    for (ListLoop loop; current != 0 && !loop.met(current);) {
        const i32 img_left = static_cast<i16>(b.r16(current + image::LeftEdge));
        const i32 img_top = static_cast<i16>(b.r16(current + image::TopEdge));
        const i32 width = static_cast<i16>(b.r16(current + image::Width));
        const i32 height = static_cast<i16>(b.r16(current + image::Height));
        const u32 next = b.r32(current + image::NextImage);
        if (!b.ok()) {
            return;
        }
        Rect area{0, 0, -1, -1};
        if (width > 0 && height > 0 &&
            clip_image_rect(view, origin_x + img_left, origin_y + img_top, width, height, area)) {
            const Rect filled = raster::fill_rect(b, view.bitmap, view.clip, area, pen);
            if (b.ok()) {
                report_image_damage(view, filled);
            }
        }
        current = next;
    }
}

}
