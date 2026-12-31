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

bool Intuition::gadget_held_by(u32 task) const {
    if (machine_ == nullptr || task == 0) {
        return false;
    }
    const auto owned = [&](u32 window) {
        const WindowRecord* rec = window != 0 ? find_window_record(window) : nullptr;
        return rec != nullptr && rec->owner == task;
    };
    if (drag_ == Drag::Prop && drag_gadget_ != 0 && owned(drag_window_)) {
        const u32 gadget = native::guest_address(*machine_, drag_gadget_);
        u32 flags = 0;
        return machine_->mem.read16(gadget + ndk::gg_Flags, flags) &&
               (flags & ndk::GFLG_SELECTED) != 0;
    }
    return pressed_gadget_ != GadgetKind::None && owned(pressed_gadget_window_);
}

void Intuition::redraw_window_bar(u32 window) {
    if (machine_ == nullptr || graphics_ == nullptr || !window_open(window)) {
        return;
    }
    LockSet locks(*exec_);
    if (!take_window(locks, window)) {
        ask_later(Change{Change::Kind::RefreshFrame, window});
        return;
    }
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    Bus b(*machine_);
    WindowView w = load_window(b, window);
    if (srec == nullptr || !w.ok || (w.flags & ndk::WFLG_BORDERLESS) != 0) {
        return;
    }
    w.rp = rec->rp;
    {
        const FrameClip frame(b, rec->rp, [&] { return window_open(window); });
        chrome::draw_window_bar(
            *graphics_, b, rec->rp,
            to_chrome(b, w, active_window_ == window, held_bar_button(window), window_metrics(window),
                      screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth))));
    }
    if (chrome::skin_for_depth(srec->depth) == chrome::Skin::Classic ||
        chrome::skin_for_depth(srec->depth) == chrome::Skin::OS4) {
        // These skins paint the whole frame in the pens of the window's
        // state, over the gadgets in the borders, which come back on top of
        // it.
        if (w.first_gadget != 0) {
            draw_gadget_list(b, window, w.first_gadget, kAllGadgets, true);
        }
        rec = find_window_record(window);
        if (rec != nullptr && rec->width > 0 && rec->height > 0) {
            compose(rec->screen, Rect{rec->left, rec->top, rec->left + rec->width - 1,
                                      rec->top + rec->height - 1});
        }
        return;
    }
    const i32 bar_bottom = rec->metrics.bar_height();
    const i32 y1 = rec->height - 1 < bar_bottom ? rec->height - 1 : bar_bottom;
    if (rec->width > 0 && y1 >= 0) {
        compose(rec->screen,
                Rect{rec->left, rec->top, rec->left + rec->width - 1, rec->top + y1});
    }
}

void Intuition::redraw_screen_bar(u32 screen) {
    if (machine_ == nullptr || graphics_ == nullptr) {
        return;
    }
    const ScreenRecord* rec = find_screen_record(screen);
    if (rec == nullptr || rec->quiet) {
        return;
    }
    Bus b(*machine_);
    chrome::draw_screen_bar(*graphics_, b, rec->backdrop_rp, rec->width, rec->title,
                            screen_pens(b, rec->draw_info, pen_prefs_for(rec->depth)),
                            rec->metrics, screen_depth_held(screen));
    compose(screen, Rect{0, 0, static_cast<i32>(rec->width) - 1, rec->metrics.bar_height()});
}

bool Intuition::screen_depth_held(u32 screen) const {
    return bar_button_lit_ && pressed_gadget_ == GadgetKind::ScreenDepth &&
           pressed_gadget_screen_ == screen;
}

chrome::BarButton Intuition::held_bar_button(u32 window) const {
    if (!bar_button_lit_ || window == 0 || window != pressed_gadget_window_) {
        return chrome::BarButton::None;
    }
    if (pressed_gadget_ == GadgetKind::Close) {
        return chrome::BarButton::Close;
    }
    if (pressed_gadget_ == GadgetKind::Zoom) {
        return chrome::BarButton::Zoom;
    }
    return pressed_gadget_ == GadgetKind::Depth ? chrome::BarButton::Depth
                                                : chrome::BarButton::None;
}

void Intuition::light_bar_button(bool lit) {
    if (lit == bar_button_lit_) {
        return;
    }
    bar_button_lit_ = lit;
    if (pressed_gadget_ == GadgetKind::ScreenDepth) {
        redraw_screen_bar(pressed_gadget_screen_);
    } else {
        redraw_window_bar(pressed_gadget_window_);
    }
}

// Makes the window the active one, 0 for none. WFLG_WINDOWACTIVE moves to
// its wd_Flags from those of the window active before.
void Intuition::set_active_window(u32 window) {
    const u32 prev = active_window_;
    active_window_ = window;
    if (machine_ == nullptr) {
        return;
    }
    // The keys go to the window made active: a gadget of another that had
    // them ends.
    if (prev != window && custom_.gadget != 0 && custom_.window != window) {
        abort_custom_gadget();
    }
    if (prev != window && string_.gadget != 0 && string_.window != window) {
        end_string(false, 0);
    }
    Bus b(*machine_);
    if (prev != 0 && prev != window && window_open(prev)) {
        b.w32(prev + ndk::wd_Flags, b.r32(prev + ndk::wd_Flags) & ~ndk::WFLG_WINDOWACTIVE);
    }
    if (window != 0) {
        b.w32(window + ndk::wd_Flags, b.r32(window + ndk::wd_Flags) | ndk::WFLG_WINDOWACTIVE);
    }
    sync_base();
    if (prev != window) {
        show_pointer();
    }
}

// Text on a window's title bar in the pen a 3.1 bar is filled with, FILLPEN
// while the window is active and BACKGROUNDPEN while it is not, as a
// program prints into the bar, has the bar drawn again behind it: a 3.1
// bar is that one pen, and the modern bar drawn here is not.
bool Intuition::bar_behind_text(void* ctx, u32 rp, u32 bg, const Rect& box, Rect& keep) {
    Intuition& in = *static_cast<Intuition*>(ctx);
    if (in.machine_ == nullptr || rp == 0) {
        return false;
    }
    Bus b(*in.machine_);
    const u32 layer = b.r32(rp + ndk::rp_Layer);
    if (layer == 0 || !b.ok()) {
        return false;
    }
    for (const WindowRecord& entry : in.window_records_) {
        if (entry.layer != layer) {
            continue;
        }
        const u32 window = entry.addr;
        const u32 screen = entry.screen;
        const u32 info = in.screen_draw_info(screen);
        if (info == 0) {
            return false;
        }
        // The patch run on GetScreenDrawInfo may have closed the window.
        const WindowRecord* rec = in.find_window_record(window);
        if (rec == nullptr || rec->layer != layer) {
            return false;
        }
        u16 pens[sysimage::kPenCount];
        sysimage::read_pens(b, info, pens);
        const bool active = window == in.active_window_;
        const u32 bar_pen = pens[active ? sysimage::FillPen : sysimage::BackgroundPen];
        const i32 width = static_cast<i16>(b.r16(window + ndk::wd_Width));
        const i32 bar_height = static_cast<i32>(b.r8(window + ndk::wd_BorderTop));
        if (!b.ok() || bg != bar_pen || width <= 0 || bar_height <= 0) {
            return false;
        }
        const Rect bar{0, 0, width - 1, bar_height - 1};
        const Rect part{box.x0 > bar.x0 ? box.x0 : bar.x0, box.y0 > bar.y0 ? box.y0 : bar.y0,
                        box.x1 < bar.x1 ? box.x1 : bar.x1, box.y1 < bar.y1 ? box.y1 : bar.y1};
        if (part.x0 > part.x1 || part.y0 > part.y1) {
            return false;
        }
        const ScreenRecord* srec = in.find_screen_record(screen);
        WindowView w = load_window(b, window);
        if (srec == nullptr || !w.ok || (w.flags & ndk::WFLG_BORDERLESS) != 0 ||
            chrome::skin_for_depth(srec->depth) == chrome::Skin::Classic) {
            return false;
        }
        w.rp = rec->rp;
        const i32 left = rec->left;
        const i32 top = rec->top;
        if (!chrome::draw_window_bar_part(
                *in.graphics_, b, rec->rp,
                to_chrome(b, w, active, in.held_bar_button(window), in.window_metrics(window),
                          screen_pens(b, srec->draw_info, in.pen_prefs_for(srec->depth))),
                part)) {
            return false;
        }
        in.compose(screen, Rect{left + part.x0, top + part.y0, left + part.x1, top + part.y1});
        keep = bar;
        return true;
    }
    return false;
}

// A sprite is two control words, then a row each of a word of the low
// plane and one of the high plane, leftmost pixel in the top bit. Reads as
// many rows and columns as the shape has.
static void read_sprite(Bus& b, u32 sprite, PointerShape& shape) {
    for (u32 y = 0; y < shape.height; ++y) {
        const u32 low = b.r16(sprite + 4 + y * 4);
        const u32 high = b.r16(sprite + 6 + y * 4);
        for (u32 x = 0; x < shape.width; ++x) {
            const u32 bit = 15 - x;
            shape.pixels[y][x] =
                static_cast<u8>(((low >> bit) & 1u) | (((high >> bit) & 1u) << 1));
        }
    }
}

static void write_window_sprite(Bus& b, u32 window, u32 sprite, i32 height, i32 width,
                                i32 x_offset, i32 y_offset) {
    b.w32(window + ndk::wd_Pointer, sprite);
    b.w8(window + ndk::wd_PtrHeight, static_cast<u32>(height) & 0xFF);
    b.w8(window + ndk::wd_PtrWidth, static_cast<u32>(width) & 0xFF);
    b.w8(window + ndk::wd_XOffset, static_cast<u32>(x_offset) & 0xFF);
    b.w8(window + ndk::wd_YOffset, static_cast<u32>(y_offset) & 0xFF);
}

// The offsets place the sprite's top left corner from the hot spot.
void Intuition::set_window_pointer(u32 window, u32 sprite, i32 height, i32 width,
                                   i32 x_offset, i32 y_offset) {
    if (machine_ == nullptr || !window_open(window)) {
        return;
    }
    if (sprite == 0 || height <= 0 || width <= 0) {
        clear_window_pointer(window);
        return;
    }
    Bus b(*machine_);
    const u32 rows = static_cast<u32>(height) < kMaxPointerHeight ? static_cast<u32>(height)
                                                                  : kMaxPointerHeight;
    const u32 columns = width < 16 ? static_cast<u32>(width) : 16;
    WindowPointer own{window, WindowPointer::Kind::Own};
    PointerShape& shape = own.shape;
    shape.width = static_cast<u16>(columns);
    shape.height = static_cast<u16>(rows);
    shape.hot_x = static_cast<i16>(-x_offset);
    shape.hot_y = static_cast<i16>(-y_offset);
    read_sprite(b, sprite, shape);
    if (!b.ok()) {
        return;
    }
    write_window_sprite(b, window, sprite, height, width, x_offset, y_offset);
    give_window_pointer(own);
}

void Intuition::clear_window_pointer(u32 window) {
    if (machine_ == nullptr || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    write_window_sprite(b, window, 0, 0, 0, 0, 0);
    give_window_pointer(WindowPointer{window});
}

void Intuition::set_window_pointer_tags(u32 window, u32 tags) {
    if (machine_ == nullptr || !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    WindowPointer pointer{window};
    const u32 object = tags::data(b, ndk::WA_Pointer, tags, 0);
    if (tags::data(b, ndk::WA_PointerDelay, tags, 0) != 0) {
        pointer.wait = kPointerDelay;
    }
    if (tags::data(b, ndk::WA_BusyPointer, tags, 0) != 0) {
        pointer.kind = WindowPointer::Kind::Busy;
    } else if (object != 0 && boopsi_.is_object(object)) {
        const u32 storage = exec_->alloc_mem(4, ndk::MEMF_PUBLIC);
        // GetAttr may be patched, and the class one of a program's own.
        const auto attr = [&](u32 id) {
            return storage != 0 && boopsi_.is_object(object) &&
                           boopsi_.get_attr(id, object, storage) != 0
                       ? b.r32(storage)
                       : 0;
        };
        const u32 words = attr(ndk::POINTERA_WordWidth);
        pointer.shape.hot_x = static_cast<i16>(-static_cast<i32>(attr(ndk::POINTERA_XOffset)));
        pointer.shape.hot_y = static_cast<i16>(-static_cast<i32>(attr(ndk::POINTERA_YOffset)));
        if (read_pointer_bitmap(b, attr(ndk::POINTERA_BitMap), words, pointer.shape)) {
            pointer.kind = WindowPointer::Kind::Own;
        }
        if (storage != 0) {
            exec_->free_mem(storage, 4);
        }
    }
    if (!window_open(window)) {
        return;
    }
    Bus fields(*machine_);
    write_window_sprite(fields, window, 0, 0, 0, 0, 0);
    give_window_pointer(pointer);
}

void Intuition::give_window_pointer(const WindowPointer& pointer) {
    const auto of_window = [&](const WindowPointer& own) { return own.window == pointer.window; };
    std::erase_if(pending_pointers_, of_window);
    if (pointer.wait != 0) {
        pending_pointers_.push_back(pointer);
        return;
    }
    const bool had = std::erase_if(window_pointers_, of_window) != 0;
    if (pointer.kind != WindowPointer::Kind::Shared) {
        window_pointers_.push_back(pointer);
    } else if (!had) {
        return;
    }
    if (pointer.window == active_window_) {
        show_pointer();
    }
}

void Intuition::show_waited_pointers() {
    for (usize i = 0; i < pending_pointers_.size();) {
        if (--pending_pointers_[i].wait != 0) {
            ++i;
            continue;
        }
        const WindowPointer due = pending_pointers_[i];  // giving it takes it off the list
        give_window_pointer(due);
    }
}

void Intuition::show_pointer() {
    if (display_ == nullptr) {
        return;
    }
    const PointerShape* shown = pointer_bitmaps_[0] != 0 ? &pointer_shapes_[0] : nullptr;
    for (const WindowPointer& own : window_pointers_) {
        if (active_window_ != 0 && own.window == active_window_ &&
            own.kind == WindowPointer::Kind::Busy) {
            shown = &pointer_shapes_[1];
        } else if (active_window_ != 0 && own.window == active_window_) {
            shown_window_pointer_ = own.shape;
            for (u32 colour = 1; colour < 4; ++colour) {
                shown_window_pointer_.rgb[colour] = pointer_shapes_[0].rgb[colour];
            }
            shown = &shown_window_pointer_;
        }
    }
    const bool was_own = display_->pointer == &shown_window_pointer_;
    if (shown == display_->pointer && !was_own) {
        return;
    }
    display_->pointer = shown;
    redraw_pointer();
}

void Intuition::show_sprite_as_pointer(u32 sprite, u32 height) {
    if (machine_ == nullptr || display_ == nullptr) {
        return;
    }
    if (sprite == 0) {
        show_pointer();
        return;
    }
    const PointerShape& now =
        display_->pointer != nullptr ? *display_->pointer : kDefaultPointerShape;
    PointerShape shape{};
    shape.width = 16;
    shape.height = static_cast<u16>(std::min(height, kMaxPointerHeight));
    shape.hot_x = now.hot_x;
    shape.hot_y = now.hot_y;
    std::copy(std::begin(now.rgb), std::end(now.rgb), shape.rgb);
    Bus b(*machine_);
    read_sprite(b, sprite, shape);
    // A program may give the same image again and again.
    if (!b.ok() || (display_->pointer == &sprite_pointer_ &&
                    __builtin_memcmp(&shape, &sprite_pointer_, sizeof shape) == 0)) {
        return;
    }
    sprite_pointer_ = shape;
    display_->pointer = &sprite_pointer_;
    redraw_pointer();
}

u32 Intuition::new_activation() {
    std::erase_if(changes_, [](const Change& c) { return c.kind == Change::Kind::Activate; });
    return ++activations_;
}

void Intuition::activate_window(u32 window) {
    // The newest activation replaces any still to come. A click in the
    // active window needs no lock.
    const u32 activation = new_activation();
    if (window != active_window_) {
        Change change{Change::Kind::Activate, window};
        change.activation = activation;
        ask_change(change);
    }
}

void Intuition::activate_window_now(u32 window) {
    if (window == active_window_ || (window != 0 && !window_open(window))) {
        return;
    }
    const u32 prev = active_window_;
    set_active_window(window);
    begin_batch();
    if (prev != 0) {
        post_intuimessage(prev, ndk::IDCMP_INACTIVEWINDOW, 0);
        redraw_window_bar(prev);
    }
    if (window != 0) {
        post_intuimessage(window, ndk::IDCMP_ACTIVEWINDOW, 0);
        redraw_window_bar(window);
    }
    end_batch();
}

u32 Intuition::window_at(i32 x, i32 y) const {
    const u32 screen = input_screen_ != 0 ? input_screen_ : front_;
    if (screen == 0) {
        return 0;
    }
    const ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr) {
        return 0;
    }
    u32 window = srec->first_window;
    for (u32 step = 0; step <= window_records_.size() && window != 0; ++step) {
        const WindowRecord* rec = find_window_record(window);
        if (rec == nullptr) {
            return 0;
        }
        if (!rec->closing && x >= rec->left && x < rec->left + rec->width && y >= rec->top &&
            y < rec->top + rec->height) {
            // The title bar shown in front of the backdrop windows takes
            // what lands on it there.
            if ((rec->flags & ndk::WFLG_BACKDROP) != 0 && srec->show_title && !srec->quiet &&
                y >= 0 && y < srec->metrics.bar_height()) {
                return 0;
            }
            return window;
        }
        window = rec->next_window;
    }
    return 0;
}

// The left border a window needs for the gadgets of its list that sit in
// that border: past their right edge and two pixels of frame. A gadget
// whose left edge counts from the window's right edge takes no room there.
u32 left_border_for_gadgets(Bus& b, u32 first) {
    u32 border = 0;
    for (ListLoop loop; first != 0 && !loop.met(first);) {
        const u32 next = b.r32(first + ndk::gg_NextGadget);
        const u32 activation = b.r16(first + ndk::gg_Activation);
        const u32 flags = b.r16(first + ndk::gg_Flags);
        const i32 left = static_cast<i16>(b.r16(first + ndk::gg_LeftEdge));
        const i32 width = static_cast<i16>(b.r16(first + ndk::gg_Width));
        const i32 edge = left + width + 2;
        if ((activation & ndk::GACT_LEFTBORDER) != 0 && (flags & ndk::GFLG_RELRIGHT) == 0 &&
            width > 0 && edge > 0 && static_cast<u32>(edge) > border) {
            border = static_cast<u32>(edge);
        }
        first = next;
    }
    return border;
}

// The top border a window needs for the gadgets of its list that sit in
// that border, below the title bar: past their last row and two pixels of
// frame. A gadget inside the bar, or placed from the bottom edge or by the
// window's height, takes no room below it.
u32 top_border_for_gadgets(Bus& b, u32 first, i32 bar_line) {
    u32 border = 0;
    for (ListLoop loop; first != 0 && !loop.met(first);) {
        const u32 next = b.r32(first + ndk::gg_NextGadget);
        const u32 activation = b.r16(first + ndk::gg_Activation);
        const u32 flags = b.r16(first + ndk::gg_Flags);
        const i32 top = static_cast<i16>(b.r16(first + ndk::gg_TopEdge));
        const i32 height = static_cast<i16>(b.r16(first + ndk::gg_Height));
        const i32 edge = top + height + 2;
        if ((activation & ndk::GACT_TOPBORDER) != 0 &&
            (flags & (ndk::GFLG_RELBOTTOM | ndk::GFLG_RELHEIGHT)) == 0 && height > 0 &&
            top + height - 1 > bar_line && edge > 0 && static_cast<u32>(edge) > border) {
            border = static_cast<u32>(edge);
        }
        first = next;
    }
    return border;
}

// body of: OpenWindowTagList open_window open_window_tag_list
u32 Intuition::open_window_body(u32 new_window, u32 tags, bool copy_title) {
    Bus b(*machine_);
    if (new_window == 0 && tags == 0) {
        b.r32((machine_->mem.size + 1) & ~1u);
        return 0;
    }
    WindowArgs a;
    read_new_window(b, new_window, a);
    read_window_tags(b, tags, a);
    if (!b.ok()) {
        return 0;
    }
    // WA_Zoom gives a window its zoom gadget, and so do a sizing and a depth
    // gadget together, whatever WFLG_HASZOOM says.
    constexpr u32 kSizeAndDepth = ndk::WFLG_SIZEGADGET | ndk::WFLG_DEPTHGADGET;
    const bool sized = (a.flags & kSizeAndDepth) == kSizeAndDepth &&
                       (a.flags & ndk::WFLG_BORDERLESS) == 0;
    a.flags = a.has_zoom || sized ? a.flags | ndk::WFLG_HASZOOM
                                  : a.flags & ~ndk::WFLG_HASZOOM;
    // WA_SuperBitMap makes a super bitmap window; without a BitMap there is
    // none, and the window keeps what is hidden as a smart one does.
    if (a.super_tag) {
        a.flags = (a.flags & ~ndk::WFLG_REFRESHBITS) | ndk::WFLG_SUPER_BITMAP;
    }
    if ((a.flags & ndk::WFLG_REFRESHBITS) != ndk::WFLG_SUPER_BITMAP || a.super_bitmap == 0) {
        a.super_bitmap = 0;
        if ((a.flags & ndk::WFLG_REFRESHBITS) == ndk::WFLG_SUPER_BITMAP) {
            a.flags &= ~ndk::WFLG_REFRESHBITS;
        }
    }

    const u32 screen = IntuitionNatives::asked_screen(*this, a);
    set_window_flag(a.flags, ndk::WFLG_VISITOR, a.on_custom_screen() ? 0 : 1);
    if (!has_screen(screen)) {
        LogLine().text("intuition: window without a screen").send();
        return 0;
    }
    const i32 screen_w = static_cast<i32>(b.r16(screen + ndk::sc_Width));
    const i32 screen_h = static_cast<i32>(b.r16(screen + ndk::sc_Height));
    // A deep screen's windows are deep as well, with its 256 pens.
    const ScreenRecord* deep_screen = find_screen_record(screen);
    const Surface surface = deep_screen != nullptr ? deep_screen->surface : Surface{};
    const u32 depth = surface.deep ? 8 : b.r8(screen + ndk::sc_BitMap + ndk::bm_Depth);
    if (!b.ok() || screen_w <= 0 || screen_h <= 0 || depth == 0 || depth > 8) {
        return 0;
    }

    ScreenRecord* srec = find_screen_record(screen);
    if (srec == nullptr || !window_records_.reserve()) {
        LogLine().text("intuition: no memory for another window").send();
        return 0;
    }

    i32 left = a.left < 0 ? 0 : a.left;
    i32 top = a.top < 0 ? 0 : a.top;
    if (left >= screen_w) {
        left = screen_w - 1;
    }
    if (top >= screen_h) {
        top = screen_h - 1;
    }
    const bool borderless = (a.flags & ndk::WFLG_BORDERLESS) != 0;
    const bool has_size = !borderless && (a.flags & ndk::WFLG_SIZEGADGET) != 0;
    const bool size_bottom = has_size && (a.flags & ndk::WFLG_SIZEBBOTTOM) != 0;
    const bool size_right = has_size && (!size_bottom || (a.flags & ndk::WFLG_SIZEBRIGHT) != 0);
    u32 border_left = borderless ? 1 : chrome::kBorderLeft;
    if (!borderless) {
        // A gadget in the left border needs the room for its box and the
        // two pixels of frame past it.
        const u32 needed = left_border_for_gadgets(b, a.gadgets);
        if (needed > border_left) {
            border_left = needed > 0xFF ? 0xFF : needed;
        }
    }
    u32 border_top = borderless ? 1 : static_cast<u32>(srec->metrics.border_top());
    if (!borderless) {
        // A gadget in the top border needs the room for its box and the two
        // pixels of frame past it.
        const u32 needed = top_border_for_gadgets(b, a.gadgets, srec->metrics.bar_height());
        if (needed > border_top) {
            border_top = needed > 0xFF ? 0xFF : needed;
        }
    }
    const u32 border_right =
        borderless ? 1 : (size_right ? chrome::kSizeBorderRight : chrome::kBorderRight);
    const u32 border_bottom =
        borderless ? 1 : (size_bottom ? chrome::kSizeBorderBottom : chrome::kBorderBottom);
    // WA_InnerWidth and WA_InnerHeight size the window by what lies inside
    // its borders.
    if (a.inner_width != 0) {
        a.width = a.inner_width + border_left + border_right;
        // A program that sizes its contents to fill the screen counts on the
        // wider side borders of AmigaOS 3.1, four pixels and eighteen where
        // the sizing gadget is. Its window reaches the edge here too.
        const u32 classic_width =
            a.inner_width + (borderless ? 0 : 4) + (borderless ? 0 : size_right ? 18 : 4);
        const u32 room = left < screen_w ? static_cast<u32>(screen_w - left) : 0;
        if (a.width < room && classic_width >= room) {
            a.width = room;
        }
    }
    if (a.inner_height != 0) {
        a.height = a.inner_height + border_top + border_bottom;
    }
    // A window asked for over the screen's title bar opens below it, as
    // far down as its height still fits; a backdrop stays where it asked,
    // and so does any window of a quiet screen, which shows no bar.
    const i32 bar = static_cast<i32>(b.r8(screen + ndk::sc_BarHeight));
    const ScreenRecord* host = find_screen_record(screen);
    const bool quiet = host != nullptr && host->quiet;
    if ((a.flags & ndk::WFLG_BACKDROP) == 0 && !quiet && top < bar) {
        const i32 fits = a.height == 0 ? bar : screen_h - static_cast<i32>(a.height);
        const i32 lowest = fits < bar ? fits : bar;
        top = lowest > top ? lowest : top;
    }
    const u32 room_x = static_cast<u32>(screen_w - left);
    const u32 room_y = static_cast<u32>(screen_h - top);
    const i32 width =
        a.width == 0 || a.width > room_x ? static_cast<i32>(room_x) : static_cast<i32>(a.width);
    const i32 height =
        a.height == 0 || a.height > room_y ? static_cast<i32>(room_y) : static_cast<i32>(a.height);

    const i32 floor_w = 40;
    const i32 floor_h = static_cast<i32>(border_top) + 10;
    i32 min_w = a.min_width == 0 ? width
                : a.min_width > static_cast<u32>(screen_w) ? screen_w
                : static_cast<i32>(a.min_width);
    i32 min_h = a.min_height == 0 ? height
                : a.min_height > static_cast<u32>(screen_h) ? screen_h
                : static_cast<i32>(a.min_height);
    i32 lim_w = a.max_width == 0 ? width
                : a.max_width >= 0xFFFF || a.max_width > static_cast<u32>(screen_w)
                    ? screen_w
                    : static_cast<i32>(a.max_width);
    i32 lim_h = a.max_height == 0 ? height
                : a.max_height >= 0xFFFF || a.max_height > static_cast<u32>(screen_h)
                    ? screen_h
                    : static_cast<i32>(a.max_height);
    if (min_w < floor_w) {
        min_w = floor_w;
    }
    if (min_w > screen_w) {
        min_w = screen_w;
    }
    if (lim_w < floor_w) {
        lim_w = floor_w;
    }
    if (lim_w > screen_w) {
        lim_w = screen_w;
    }
    if (min_h < floor_h) {
        min_h = floor_h;
    }
    if (min_h > screen_h) {
        min_h = screen_h;
    }
    if (lim_h < floor_h) {
        lim_h = floor_h;
    }
    if (lim_h > screen_h) {
        lim_h = screen_h;
    }
    if (min_w > width) {
        min_w = width;
    }
    if (lim_w < width) {
        lim_w = width;
    }
    if (min_h > height) {
        min_h = height;
    }
    if (lim_h < height) {
        lim_h = height;
    }
    const i32 max_w = lim_w;
    const i32 max_h = lim_h;
    if (!a.has_zoom) {
        // Without WA_Zoom the other box is the smallest one, and the largest
        // for a window that opens at its smallest.
        const bool smallest = width == min_w && height == min_h;
        const i32 other_w = smallest ? max_w : min_w;
        const i32 other_h = smallest ? max_h : min_h;
        const auto fitted = [](i32 at, i32 size, i32 room) {
            return at + size > room ? room - size : at;
        };
        a.zoom_box = WindowBox{fitted(left, other_w, screen_w), fitted(top, other_h, screen_h),
                               other_w, other_h};
    }

    u64 bytes_per_row = (static_cast<u64>(max_w) + 15) / 16 * 2;
    u64 total_planes_bytes = static_cast<u64>(depth) * bytes_per_row * static_cast<u64>(max_h);
    if (surface.deep) {
        u32 row = 0;
        u32 bytes = 0;
        total_planes_bytes = deep_size(static_cast<u32>(max_w), static_cast<u32>(max_h),
                                       surface.fmt, row, bytes)
                                 ? bytes
                                 : 0;
        bytes_per_row = row;
    }
    if (total_planes_bytes == 0 || total_planes_bytes > 0xFFFFFFFF) {
        LogLine().text("intuition: no memory for a window").send();
        return 0;
    }
    const u32 bpr = static_cast<u32>(bytes_per_row);
    const u32 planes_bytes = static_cast<u32>(total_planes_bytes);

    u32 window = 0;
    u32 rp = 0;
    u32 layer = 0;
    u32 inner_rp = 0;
    u32 inner_layer = 0;
    u32 bitmap = 0;
    u32 planes = 0;
    u32 title = 0;
    u32 title_bytes = 0;
    u32 user_port = 0;
    bool user_port_owned = false;
    const bool gzz = (a.flags & ndk::WFLG_GIMMEZEROZERO) != 0;
    auto fail = [&](const char* problem = "intuition: no memory for a window") -> u32 {
        if (user_port_owned && user_port != 0) {
            exec_->delete_port(user_port);
        }
        if (title_bytes != 0) {
            exec_->free_mem(title, title_bytes);
        }
        if (planes != 0) {
            exec_->free_mem(planes, planes_bytes);
        }
        if (bitmap != 0) {
            graphics_->detach_deep(bitmap);
            exec_->free_mem(bitmap, ndk::BitMap_SIZEOF);
        }
        if (inner_layer != 0) {
            exec_->free_mem(inner_layer, kWindowLayerBytes);
        }
        if (inner_rp != 0) {
            exec_->free_mem(inner_rp, ndk::RastPort_SIZEOF);
        }
        if (layer != 0) {
            exec_->free_mem(layer, kWindowLayerBytes);
        }
        if (rp != 0) {
            exec_->free_mem(rp, ndk::RastPort_SIZEOF);
        }
        if (window != 0) {
            exec_->free_mem(window, ndk::Window_SIZEOF);
        }
        LogLine().text(problem).send();
        return 0;
    };

    window = exec_->alloc_mem(ndk::Window_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (window == 0) {
        return fail();
    }
    rp = exec_->alloc_mem(ndk::RastPort_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (rp == 0) {
        return fail();
    }
    layer = exec_->alloc_mem(kWindowLayerBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (layer == 0) {
        return fail();
    }
    b.w32(layer + ndk::ly_DamageList, layer + ndk::Layer_SIZEOF);
    exec_->watch_semaphore(layer + ndk::ly_Lock);
    // A GimmeZeroZero window draws through a layer of its own inside the
    // borders, which keep the outer one.
    if (gzz) {
        inner_rp = exec_->alloc_mem(ndk::RastPort_SIZEOF, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (inner_rp == 0) {
            return fail();
        }
        inner_layer = exec_->alloc_mem(kWindowLayerBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (inner_layer == 0) {
            return fail();
        }
        b.w32(inner_layer + ndk::ly_DamageList, inner_layer + ndk::Layer_SIZEOF);
        exec_->watch_semaphore(inner_layer + ndk::ly_Lock);
    }
    bitmap = exec_->alloc_mem(ndk::BitMap_SIZEOF, ndk::MEMF_CHIP | ndk::MEMF_CLEAR);
    if (bitmap == 0) {
        return fail();
    }
    planes = exec_->alloc_mem(planes_bytes, (surface.deep ? ndk::MEMF_FAST : ndk::MEMF_CHIP) |
                                            kDisplayMemory);
    if (planes == 0) {
        return fail();
    }
    if (a.title != 0 && copy_title) {
        title = hombre::copy_title(b, *exec_, a.title, title_bytes);
        if (title == 0) {
            return fail();
        }
    } else {
        title = a.title;
    }
    if (a.idcmp != 0) {
        user_port = b.r32(window + ndk::wd_UserPort);
        if (user_port == 0) {
            user_port = exec_->create_port();
            if (user_port == 0) {
                return fail("intuition: no free signal for a window's port");
            }
            user_port_owned = true;
        }
    }

    // A patch on AllocMem may have closed the screen.
    srec = find_screen_record(screen);
    if (srec == nullptr) {
        return fail();
    }

    if (surface.deep) {
        if (!graphics_->attach_deep(bitmap, planes, planes_bytes, bpr, static_cast<u32>(max_w),
                                    static_cast<u32>(max_h), surface.fmt, srec->palette,
                                    srec->colormap)) {
            return fail();
        }
        graphics_->deep(bitmap)->layer = layer;
    } else {
        init_planar_bitmap(b, bitmap, bpr, static_cast<u32>(max_h), depth, planes);
    }

    b.w16(window + ndk::wd_LeftEdge, static_cast<u32>(left));
    b.w16(window + ndk::wd_TopEdge, static_cast<u32>(top));
    b.w16(window + ndk::wd_Width, static_cast<u32>(width));
    b.w16(window + ndk::wd_Height, static_cast<u32>(height));
    b.w16(window + ndk::wd_MinWidth, static_cast<u32>(min_w));
    b.w16(window + ndk::wd_MinHeight, static_cast<u32>(min_h));
    b.w16(window + ndk::wd_MaxWidth, static_cast<u32>(lim_w));
    b.w16(window + ndk::wd_MaxHeight, static_cast<u32>(lim_h));
    b.w32(window + ndk::wd_Flags, a.flags);
    b.w32(window + ndk::wd_Title, title);
    b.w32(window + ndk::wd_WScreen, screen);
    b.w32(window + ndk::wd_RPort, gzz ? inner_rp : rp);
    b.w8(window + ndk::wd_BorderLeft, border_left);
    b.w8(window + ndk::wd_BorderTop, border_top);
    b.w8(window + ndk::wd_BorderRight, border_right);
    b.w8(window + ndk::wd_BorderBottom, border_bottom);
    b.w32(window + ndk::wd_BorderRPort, gzz ? rp : 0);
    b.w32(window + ndk::wd_IDCMPFlags, a.idcmp);
    b.w32(window + ndk::wd_UserPort, user_port);
    b.w8(window + ndk::wd_DetailPen, a.detail);
    b.w8(window + ndk::wd_BlockPen, a.block);
    b.w32(window + ndk::wd_WLayer, gzz ? inner_layer : layer);
    b.w32(window + ndk::wd_IFont, srec->font);
    b.w32(window + ndk::wd_FirstGadget, a.gadgets);
    b.w32(window + ndk::wd_NextWindow, 0);

    graphics_->init_rastport(rp);
    b.w32(rp + ndk::rp_BitMap, bitmap);
    b.w32(rp + ndk::rp_Layer, layer);
    b.w8(rp + ndk::rp_FgPen, 1);
    b.w8(rp + ndk::rp_BgPen, 0);
    b.w8(rp + ndk::rp_DrawMode, ndk::JAM2);
    b.w16(rp + ndk::rp_cp_x, 0);
    b.w16(rp + ndk::rp_cp_y, 6);
    if (srec->windows_inherit_font) {
        graphics_->set_font(rp, srec->font);
    }
    if (gzz) {
        graphics_->init_rastport(inner_rp);
        b.w32(inner_rp + ndk::rp_BitMap, bitmap);
        b.w32(inner_rp + ndk::rp_Layer, inner_layer);
        b.w8(inner_rp + ndk::rp_FgPen, 1);
        b.w8(inner_rp + ndk::rp_BgPen, 0);
        b.w8(inner_rp + ndk::rp_DrawMode, ndk::JAM2);
        b.w16(inner_rp + ndk::rp_cp_x, 0);
        b.w16(inner_rp + ndk::rp_cp_y, 6);
        if (srec->windows_inherit_font) {
            graphics_->set_font(inner_rp, srec->font);
        }
    }
    // The window joins the screen under its locks and those of its own layers.
    LockSet locks(*exec_);
    const bool locked = take_locks(*exec_, locks, LockWait::Block, [&](LockSet& set) {
        opening_locks(set, screen, a.flags);
        set.add(layer + ndk::ly_Lock);
        set.add(inner_layer != 0 ? inner_layer + ndk::ly_Lock : 0);
    });
    // A patch on InitRastPort or SetFont, or a task that ran while this one
    // waited, may have closed the screen.
    srec = find_screen_record(screen);
    if (!locked || srec == nullptr || !window_records_.reserve()) {
        return fail("intuition: the window cannot open now");
    }

    // The layer a program draws through keeps the super bitmap; any other
    // is over the window's own bitmap, which holds all of it.
    const u32 super = a.super_bitmap;
    const u32 refresh = super != 0 ? ndk::LAYERSUPER | ndk::LAYERSMART
                        : (a.flags & ndk::WFLG_REFRESHBITS) == ndk::WFLG_SIMPLE_REFRESH
                            ? ndk::LAYERSIMPLE
                            : ndk::LAYERSMART;
    const u32 backdrop = (a.flags & ndk::WFLG_BACKDROP) != 0 ? ndk::LAYERBACKDROP : 0;
    b.w32(layer + ndk::ly_rp, rp);
    b.w32(layer + ndk::ly_SuperBitMap, super != 0 && !gzz ? super : bitmap);
    b.w32(layer + ndk::ly_Window, window);
    b.w16(layer + ndk::ly_Flags, (gzz ? ndk::LAYERSMART : refresh) | backdrop);
    if (gzz) {
        b.w32(inner_layer + ndk::ly_rp, inner_rp);
        b.w32(inner_layer + ndk::ly_SuperBitMap, super != 0 ? super : bitmap);
        b.w32(inner_layer + ndk::ly_Window, window);
        b.w16(inner_layer + ndk::ly_Flags, refresh | backdrop);
    }

    // What a program drew on the screen before stays with what lay there.
    adopt_screen_writes(screen);
    WindowRecord* rec = window_records_.add();
    rec->addr = window;
    // The Workbench's windows stay the Workbench's even when IPrefs' task
    // runs the hook that opens them.
    const u32 opener = exec_->this_task();
    rec->owner = workbench_hook_caller_ != 0 && opener == workbench_hook_caller_ &&
                         workbench_task_ != 0
                     ? workbench_task_
                     : opener;
    rec->window_bytes = ndk::Window_SIZEOF;
    rec->screen = screen;
    rec->next_window = 0;
    rec->left = left;
    rec->top = top;
    rec->width = width;
    rec->height = height;
    rec->flags = a.flags;
    rec->max_w = max_w;
    rec->max_h = max_h;
    rec->min_w = min_w;
    rec->min_h = min_h;
    rec->lim_w = lim_w;
    rec->lim_h = lim_h;
    rec->rp = rp;
    rec->rp_bytes = ndk::RastPort_SIZEOF;
    rec->layer = layer;
    rec->layer_bytes = kWindowLayerBytes;
    rec->inner_rp = inner_rp;
    rec->inner_layer = inner_layer;
    rec->bitmap = bitmap;
    rec->bitmap_bytes = ndk::BitMap_SIZEOF;
    rec->planes = planes;
    rec->planes_bytes = planes_bytes;
    rec->title = title;
    rec->title_bytes = title_bytes;
    rec->metrics = srec->metrics;
    graphics_->hold_font(rec->metrics.font);
    rec->user_port = user_port;
    rec->user_port_owned = user_port_owned;
    rec->size_hook = nullptr;
    rec->size_ctx = nullptr;
    rec->close_hook = nullptr;
    rec->close_ctx = nullptr;
    rec->console_hook = nullptr;
    rec->console_ctx = nullptr;
    rec->newsize_pending = false;
    rec->newsize_w = width;
    rec->newsize_h = height;
    rec->zoom_box = a.zoom_box;
    rec->repeat_queue = a.repeat_queue;
    rec->mouse_queue = a.mouse_queue;
    rec->help_group = a.help_group;
    place_layers(b, *rec);
    // What was written into the screen's bitmap belongs to what showed it
    // before the window came in front.
    adopt_screen_writes(screen,
                        window_damage_rect(srec->depth, left, top, width, height, a.flags));
    const u32 insert_after =
        (a.flags & ndk::WFLG_BACKDROP) != 0 ? last_normal_window(*srec) : 0;
    insert_window_after(*srec, *rec, insert_after);
    write_window_links(screen);
    write_mouse_position();
    windows_.push_back(window);
    visits_changed(screen);

    begin_batch();
    if ((a.flags & ndk::WFLG_ACTIVATE) != 0) {
        (void)new_activation();
        const u32 prev = active_window_;
        link_parent(window, prev);
        set_active_window(window);
        if (prev != 0) {
            post_intuimessage(prev, ndk::IDCMP_INACTIVEWINDOW, 0);
            redraw_window_bar(prev);
        }
        post_intuimessage(window, ndk::IDCMP_ACTIVEWINDOW, 0);
    }
    // A super bitmap layer opens showing its BitMap; a GimmeZeroZero one
    // inside the borders drawn first, any other under them.
    if (super != 0 && !gzz) {
        graphics_->copy_super_bitmap(layer);
    }
    WindowView w = load_window(b, window);
    w.rp = rp;
    chrome::draw_window_chrome(
        *graphics_, b, rp,
        to_chrome(b, w, active_window_ == window, held_bar_button(window), window_metrics(window),
                  screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth))));
    if (super != 0 && gzz) {
        graphics_->copy_super_bitmap(inner_layer);
    }
    if (a.gadgets != 0) {
        layout_gadgets(b, window, a.gadgets, kAllGadgets, true);
        draw_gadget_list(b, window, a.gadgets, kAllGadgets);
    }
    if (a.pointer_tags) {
        set_window_pointer_tags(window, tags);
    }
    // A gadget's method may have closed the window and its screen.
    const ScreenRecord* now = find_screen_record(screen);
    if (now != nullptr && window_open(window)) {
        compose(screen, window_damage_rect(now->depth, left, top, width, height, a.flags));
    }
    end_batch();
    if (window_open(window) && !batching()) {
        WindowRecord* opened = find_window_record(window);
        if (opened != nullptr) {
            share_screen_bitmap(*opened);
        }
    }
    char name[41];
    name[0] = '\0';
    const u32 title_at = b.r32(window + ndk::wd_Title);
    for (u32 i = 0; title_at != 0 && i + 1 < sizeof name; ++i) {
        const u32 c = b.r8(title_at + i);
        name[i] = c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '\0';
        name[i + 1] = '\0';
        if (c == 0 || !b.ok()) {
            name[i] = '\0';
            break;
        }
    }
    LogLine().text("intuition: window ").text(name).text(" opened").send();
    if ((pub_modes_ & ndk::POPPUBSCREEN) != 0 && (a.flags & ndk::WFLG_VISITOR) != 0) {
        screen_to_front(screen);
    }
    return window;
}

// body of: CloseWindow close_window
void Intuition::close_window_body(u32 window) {
    // Its active gadget ends first, and closes what it has open.
    if (custom_.gadget != 0 && custom_.window == window) {
        abort_custom_gadget();
    }
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr) {
        std::erase(windows_, window);
        return;
    }
    u32 next = 0;
    {
        LockSet locks(*exec_);
        const bool locked = take_screen(locks, rec->screen,
                                        removing_ != 0 ? LockWait::WhenFree : LockWait::Block);
        // It may have closed while this task waited.
        if (!window_open(window)) {
            return;
        }
        next = active_window_ == window ? open_parent(window) : 0;
        detach_window(window);
        if (locked) {
            destroy_window(window);
        } else {
            ask_later(Change{Change::Kind::CloseWindow, window});
        }
    }
    if (next != 0 && active_window_ == 0) {
        activate_window(next);
    }
}

// A window that opens active stands in front of the one active before, its
// parent, which is active again once it closes.
void Intuition::link_parent(u32 window, u32 parent) {
    if (parent == 0) {
        return;
    }
    Bus b(*machine_);
    const u32 below = b.r32(parent + ndk::wd_Descendant);
    b.w32(window + ndk::wd_Parent, parent);
    b.w32(window + ndk::wd_Descendant, below);
    b.w32(parent + ndk::wd_Descendant, window);
    if (below != 0 && window_open(below)) {
        b.w32(below + ndk::wd_Parent, window);
    }
}

// The window's parent, 0 for none that is open.
u32 Intuition::open_parent(u32 window) const {
    Bus b(*machine_);
    const u32 parent = b.r32(window + ndk::wd_Parent);
    return b.ok() && parent != window && window_open(parent) ? parent : 0;
}

// Takes the window out of its chain of parents.
void Intuition::unlink_parent(u32 window) {
    Bus b(*machine_);
    const u32 parent = open_parent(window);
    const u32 below = b.r32(window + ndk::wd_Descendant);
    if (parent != 0) {
        b.w32(parent + ndk::wd_Descendant, below);
    }
    if (below != window && window_open(below)) {
        b.w32(below + ndk::wd_Parent, parent);
    }
}

// The window is closed to its program: nothing of the program's stays in
// use, and input passes it by. Its place on the screen stays until
// destroy_window.
void Intuition::detach_window(u32 window) {
    drop_requester(window);
    if (custom_.window == window) {
        drop_custom_gadget();
    }
    if (string_.window == window) {
        if (machine_ != nullptr && string_.gadget != 0) {
            Bus b(*machine_);
            b.w16(string_.gadget + ndk::gg_Flags,
                  b.r16(string_.gadget + ndk::gg_Flags) & ~ndk::GFLG_SELECTED);
        }
        string_ = ActiveString{};
    }
    drop_requests(window);
    if (menu_.active && menu_.window == window) {
        leave_menu_mode();
    }
    std::erase_if(window_pointers_, [&](const WindowPointer& own) { return own.window == window; });
    std::erase_if(pending_pointers_, [&](const WindowPointer& own) { return own.window == window; });
    unlink_parent(window);
    if (active_window_ == window) {
        active_window_ = 0;
        show_pointer();
    }
    if (pressed_gadget_window_ == window) {
        pressed_gadget_window_ = 0;
        pressed_gadget_ = GadgetKind::None;
        pressed_bool_gadget_ = 0;
        bar_button_lit_ = false;
    }
    if (releasing_window_ == window) {
        releasing_window_ = 0;
        pressed_bool_gadget_ = 0;
    }
    if (drag_window_ == window) {
        drag_window_ = 0;
        drag_gadget_ = 0;
        drag_ = Drag::None;
    }
    wake_held_waiters();
    clear_window_gadget_hooks(window);
    Bus(*machine_).w32(window + ndk::wd_FirstGadget, 0);
    for (WindowRecord& other : window_records_) {
        if (other.menus_from == window) {
            other.menus_from = 0;
        }
    }
    drop_changes(window);
    std::erase(windows_, window);
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    rec->closing = true;
    rec->size_hook = nullptr;
    rec->close_hook = nullptr;
    if (const ConsoleHook console = std::exchange(rec->console_hook, nullptr)) {
        console(rec->console_ctx, window, ConsoleInput{});
    }
    if (rec->user_port != 0) {
        if (rec->user_port_owned) {
            flush_window_messages(rec->user_port);
            exec_->delete_port(rec->user_port);
            Bus(*machine_).w32(window + ndk::wd_UserPort, 0);
        } else {
            remove_window_messages(rec->user_port, window);
        }
    }
}

// Takes a detached window off its screen and frees what it owns.
void Intuition::destroy_window(u32 window) {
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    std::erase_if(refreshes_, [window](const Refresh& r) { return r.window == window; });
    const u32 screen = rec->screen;
    const i32 left = rec->left;
    const i32 top = rec->top;
    const i32 width = rec->width;
    const i32 height = rec->height;
    const u32 flags = rec->flags;

    ScreenRecord* srec = find_screen_record(screen);
    if (srec != nullptr) {
        // What was written over the window goes with it.
        adopt_screen_writes(screen,
                            window_damage_rect(srec->depth, left, top, width, height, flags));
        if (srec->first_window == window) {
            srec->first_window = rec->next_window;
        } else {
            u32 prev = srec->first_window;
            for (u32 step = 0; step <= window_records_.size() && prev != 0; ++step) {
                WindowRecord* prec = find_window_record(prev);
                if (prec == nullptr) {
                    break;
                }
                if (prec->next_window == window) {
                    prec->next_window = rec->next_window;
                    break;
                }
                prev = prec->next_window;
            }
        }
        write_window_links(screen);
    }
    forget_layer(rec->layer);
    if (rec->inner_layer != 0) {
        forget_layer(rec->inner_layer);
    }
    // Those waiting for the window's layers go on without them.
    exec_->unwatch_semaphore(rec->layer + ndk::ly_Lock);
    if (rec->inner_layer != 0) {
        exec_->unwatch_semaphore(rec->inner_layer + ndk::ly_Lock);
    }
    if (rec->title_bytes != 0) {
        exec_->free_mem(rec->title, rec->title_bytes);
    }
    graphics_->close_font(rec->metrics.font);
    if (rec->planes != 0) {
        exec_->free_mem(rec->planes, rec->planes_bytes);
    }
    if (rec->bitmap != 0) {
        graphics_->detach_deep(rec->bitmap);
        exec_->free_mem(rec->bitmap, rec->bitmap_bytes);
    }
    if (rec->inner_layer != 0) {
        exec_->free_mem(rec->inner_layer, kWindowLayerBytes);
    }
    if (rec->inner_rp != 0) {
        exec_->free_mem(rec->inner_rp, ndk::RastPort_SIZEOF);
    }
    if (rec->layer != 0) {
        exec_->free_mem(rec->layer, rec->layer_bytes);
    }
    if (rec->rp != 0) {
        exec_->free_mem(rec->rp, rec->rp_bytes);
    }
    exec_->free_mem(window, rec->window_bytes);
    window_records_.remove(rec);

    // A patch run while the window was freed may have closed the screen.
    const ScreenRecord* now = find_screen_record(screen);
    if (now != nullptr) {
        compose(screen, window_damage_rect(now->depth, left, top, width, height, flags));
    }
    if ((flags & ndk::WFLG_VISITOR) != 0) {
        visitor_left(screen);
    } else {
        visits_changed(screen);
    }
}

}
