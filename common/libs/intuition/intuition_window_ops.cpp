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

// body of: ModifyIDCMP modify_idcmp
bool Intuition::modify_idcmp_body(u32 window, u32 flags) {
    if (!window_open(window)) {
        return false;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return false;
    }
    Bus b(*machine_);
    const u32 guest_port = b.r32(window + ndk::wd_UserPort);
    if (!b.ok()) {
        return false;
    }
    if (guest_port != 0 && !(rec->user_port_owned && guest_port == rec->user_port)) {
        if (rec->user_port != 0 && rec->user_port != guest_port) {
            if (rec->user_port_owned) {
                flush_window_messages(rec->user_port);
                exec_->delete_port(rec->user_port);
            } else {
                remove_window_messages(rec->user_port, window);
            }
        }
        rec = find_window_record(window);
        if (rec == nullptr) {
            return false;
        }
        rec->user_port = guest_port;
        rec->user_port_owned = false;
    } else if (guest_port == 0 && !rec->user_port_owned && rec->user_port != 0) {
        remove_window_messages(rec->user_port, window);
        rec = find_window_record(window);
        if (rec == nullptr) {
            return false;
        }
        rec->user_port = 0;
    }
    if (flags == 0) {
        if (rec->user_port != 0) {
            if (rec->user_port_owned) {
                flush_window_messages(rec->user_port);
                exec_->delete_port(rec->user_port);
                b.w32(window + ndk::wd_UserPort, 0);
            } else {
                remove_window_messages(rec->user_port, window);
            }
            rec = find_window_record(window);
            if (rec == nullptr) {
                return false;
            }
            rec->user_port = 0;
            rec->user_port_owned = false;
        }
        b.w32(window + ndk::wd_IDCMPFlags, 0);
        return b.ok();
    }
    if (rec->user_port == 0) {
        const u32 port = exec_->create_port();
        if (port == 0) {
            return false;
        }
        rec = find_window_record(window);
        if (rec == nullptr) {
            exec_->delete_port(port);
            return false;
        }
        rec->user_port = port;
        rec->user_port_owned = true;
        b.w32(window + ndk::wd_UserPort, port);
    }
    b.w32(window + ndk::wd_IDCMPFlags, flags);
    return b.ok();
}

// The copy a Hombre caller needs of a title the window still shows as given.
void Intuition::keep_title_copy(u32 window, u32 given) {
    WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr || rec->title_bytes != 0 || exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    const u32 shown = b.r32(window + ndk::wd_Title);
    if (!b.ok() || shown == 0 || (given != 0 && shown != given)) {
        return;
    }
    u32 bytes = 0;
    const u32 copy = hombre::copy_title(b, *exec_, shown, bytes);
    if (copy == 0) {
        return;
    }
    rec = find_window_record(window);
    if (rec == nullptr) {
        exec_->free_mem(copy, bytes);
        return;
    }
    const u32 old = rec->title;
    const u32 old_bytes = rec->title_bytes;
    rec->title = copy;
    rec->title_bytes = bytes;
    b.w32(window + ndk::wd_Title, copy);
    if (old_bytes != 0) {
        exec_->free_mem(old, old_bytes);
    }
}

// The same for the screen's title, which the window's screen shows.
void Intuition::keep_screen_title_copy(u32 window, u32 given) {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    ScreenRecord* srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (srec == nullptr || srec->title_bytes != 0 || exec_ == nullptr || machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    const u32 shown = b.r32(srec->addr + ndk::sc_Title);
    if (!b.ok() || shown == 0 || (given != 0 && shown != given)) {
        return;
    }
    u32 bytes = 0;
    const u32 copy = hombre::copy_title(b, *exec_, shown, bytes);
    if (copy == 0) {
        return;
    }
    rec = find_window_record(window);
    srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (srec == nullptr) {
        exec_->free_mem(copy, bytes);
        return;
    }
    const u32 old = srec->title;
    const u32 old_bytes = srec->title_bytes;
    srec->title = copy;
    srec->title_bytes = bytes;
    b.w32(srec->addr + ndk::sc_Title, copy);
    b.w32(srec->addr + ndk::sc_DefaultTitle, copy);
    if (old_bytes != 0) {
        exec_->free_mem(old, old_bytes);
    }
}

// body of: SetWindowTitles set_window_titles
void Intuition::set_window_titles_body(u32 window, u32 title, u32 screen_title, bool copy_title) {
    if (!window_open(window)) {
        return;
    }
    // The titles change under the window's locks, which drawing them takes.
    // Where they cannot be waited for, the titles change at once and the bar
    // is drawn later.
    LockSet locks(*exec_);
    take_window(locks, window);
    WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr) {
        return;
    }
    Bus b(*machine_);
    bool redraw = false;
    if (title != 0xFFFFFFFF) {
        u32 copy = title;
        u32 bytes = 0;
        if (title != 0 && copy_title) {
            copy = hombre::copy_title(b, *exec_, title, bytes);
            if (copy == 0) {
                return;
            }
            rec = find_window_record(window);
            if (rec == nullptr) {
                exec_->free_mem(copy, bytes);
                return;
            }
        }
        const u32 old = rec->title;
        const u32 old_bytes = rec->title_bytes;
        rec->title = copy;
        rec->title_bytes = bytes;
        b.w32(window + ndk::wd_Title, copy);
        if (old_bytes != 0) {
            exec_->free_mem(old, old_bytes);
        }
        rec = find_window_record(window);
        if (rec == nullptr) {
            return;
        }
        redraw = true;
    }
    if (screen_title != 0xFFFFFFFF) {
        ScreenRecord* srec = find_screen_record(rec->screen);
        if (srec != nullptr) {
            u32 copy = screen_title;
            u32 bytes = 0;
            if (screen_title != 0 && copy_title) {
                copy = hombre::copy_title(b, *exec_, screen_title, bytes);
                if (copy == 0) {
                    return;
                }
                rec = find_window_record(window);
                srec = rec == nullptr ? nullptr : find_screen_record(rec->screen);
                if (srec == nullptr) {
                    exec_->free_mem(copy, bytes);
                    return;
                }
            }
            const u32 old = srec->title;
            const u32 old_bytes = srec->title_bytes;
            srec->title = copy;
            srec->title_bytes = bytes;
            b.w32(rec->screen + ndk::sc_Title, copy);
            b.w32(rec->screen + ndk::sc_DefaultTitle, copy);
            begin_batch();
            if (!srec->quiet) {
                chrome::draw_screen_bar(
                    *graphics_, b, srec->backdrop_rp, srec->width, srec->title,
                    screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth)), srec->metrics,
                    screen_depth_held(srec->addr));
            }
            end_batch();
            if (old_bytes != 0) {
                exec_->free_mem(old, old_bytes);
            }
        }
    }
    if (redraw) {
        // Later, when the window cannot be drawn in now.
        begin_batch();
        redraw_window_bar(window);
        end_batch();
    }
}

// body of: RefreshWindowFrame refresh_window_frame
void Intuition::refresh_window_frame_body(u32 window) {
    refresh_window_frame_now(window);
    if (machine_ == nullptr || !window_open(window)) {
        return;
    }
    // The window's gadgets are drawn again with its frame.
    Bus b(*machine_);
    const u32 first = b.r32(window + ndk::wd_FirstGadget);
    if (first != 0 && b.ok()) {
        begin_batch();
        draw_gadget_list(b, window, first, kAllGadgets);
        end_batch();
    }
}

void Intuition::refresh_window_frame_now(u32 window) {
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
    const u32 screen = rec->screen;
    const Rect damage = window_damage_rect(srec->depth, rec->left, rec->top, rec->width,
                                           rec->height, rec->flags);
    const Rect inside{static_cast<i32>(w.border_left), static_cast<i32>(w.border_top),
                      rec->width - static_cast<i32>(w.border_right) - 1,
                      rec->height - static_cast<i32>(w.border_bottom) - 1};
    begin_batch();
    {
        const FrameClip frame(b, rec->rp, [&] { return window_open(window); });
        chrome::draw_window_chrome(
            *graphics_, b, rec->rp,
            to_chrome(b, w, active_window_ == window, held_bar_button(window), window_metrics(window),
                      screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth))),
            &inside);
    }
    // A patch run by the drawing may have closed the window and its screen.
    if (find_screen_record(screen) != nullptr) {
        compose(screen, damage);
    }
    end_batch();
}

u32 Intuition::last_normal_window(const ScreenRecord& srec, u32 skip_window) const {
    u32 last_normal = 0;
    u32 cur = srec.first_window;
    for (u32 step = 0; step <= window_records_.size() && cur != 0; ++step) {
        const WindowRecord* wrec = find_window_record(cur);
        if (wrec == nullptr) {
            break;
        }
        if (cur != skip_window && (wrec->flags & ndk::WFLG_BACKDROP) == 0) {
            last_normal = cur;
        }
        cur = wrec->next_window;
    }
    return last_normal;
}

u32 Intuition::last_window(const ScreenRecord& srec, u32 skip_window) const {
    u32 last = 0;
    u32 cur = srec.first_window;
    for (u32 step = 0; step <= window_records_.size() && cur != 0; ++step) {
        const WindowRecord* wrec = find_window_record(cur);
        if (wrec == nullptr) {
            break;
        }
        if (cur != skip_window) {
            last = cur;
        }
        cur = wrec->next_window;
    }
    return last;
}

void Intuition::insert_window_after(ScreenRecord& srec, WindowRecord& rec, u32 after) {
    if (after == 0) {
        rec.next_window = srec.first_window;
        srec.first_window = rec.addr;
        return;
    }
    WindowRecord* arec = find_window_record(after);
    if (arec == nullptr) {
        rec.next_window = srec.first_window;
        srec.first_window = rec.addr;
        return;
    }
    rec.next_window = arec->next_window;
    arec->next_window = rec.addr;
}

bool Intuition::move_window_after(ScreenRecord& srec, WindowRecord& rec, u32 after) {
    u32 cur_prev = 0;
    if (srec.first_window != rec.addr) {
        u32 p = srec.first_window;
        for (u32 step = 0; step <= window_records_.size() && p != 0; ++step) {
            const WindowRecord* prec = find_window_record(p);
            if (prec == nullptr) {
                return false;
            }
            if (prec->next_window == rec.addr) {
                cur_prev = p;
                break;
            }
            p = prec->next_window;
        }
        if (cur_prev == 0) {
            return false;
        }
    }
    if (cur_prev == after) {
        return false;
    }
    if (cur_prev == 0) {
        srec.first_window = rec.next_window;
    } else {
        WindowRecord* prec = find_window_record(cur_prev);
        if (prec == nullptr) {
            return false;
        }
        prec->next_window = rec.next_window;
    }
    insert_window_after(srec, rec, after);
    return true;
}

// The window goes behind the window after, or in front of all for 0, and what
// it covers and uncovers is shown.
void Intuition::restack_window(ScreenRecord& srec, WindowRecord& rec, u32 after) {
    const u32 screen = rec.screen;
    const Rect box = window_damage_rect(srec.depth, rec.left, rec.top, rec.width, rec.height,
                                        rec.flags);
    adopt_screen_writes(screen, box);
    if (!move_window_after(srec, rec, after)) {
        return;
    }
    write_window_links(screen);
    compose(screen, box);
}

// body of: WindowToFront window_to_front
void Intuition::window_to_front_body(u32 window) {
    ask_change(Change{Change::Kind::WindowToFront, window});
}

void Intuition::window_to_front_now(u32 window) {
    if (!window_open(window)) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    ScreenRecord* srec = find_screen_record(rec->screen);
    if (srec == nullptr) {
        return;
    }
    const bool backdrop = (rec->flags & ndk::WFLG_BACKDROP) != 0;
    const u32 after = backdrop ? last_normal_window(*srec, window) : 0;
    restack_window(*srec, *rec, after);
}

// MoveWindowInFrontOf: the window goes directly in front of another of its
// screen, backdrop or not.
void Intuition::move_window_in_front_of_now(u32 window, u32 behind) {
    if (window == behind || !window_open(window) || !window_open(behind)) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    const WindowRecord* other = find_window_record(behind);
    if (rec == nullptr || other == nullptr || rec->screen != other->screen) {
        return;
    }
    ScreenRecord* srec = find_screen_record(rec->screen);
    if (srec == nullptr) {
        return;
    }
    // The window that will be in front of it, 0 for none.
    u32 after = 0;
    u32 at = srec->first_window;
    for (u32 step = 0; step <= window_records_.size() && at != 0 && at != behind; ++step) {
        const WindowRecord* r = find_window_record(at);
        if (r == nullptr) {
            return;
        }
        if (at != window) {
            after = at;
        }
        at = r->next_window;
    }
    if (at != behind) {
        return;
    }
    restack_window(*srec, *rec, after);
}

// body of: WindowToBack window_to_back
void Intuition::window_to_back_body(u32 window) {
    ask_change(Change{Change::Kind::WindowToBack, window});
}

void Intuition::window_to_back_now(u32 window) {
    if (!window_open(window)) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    ScreenRecord* srec = find_screen_record(rec->screen);
    if (srec == nullptr || srec->first_window == 0) {
        return;
    }
    const bool backdrop = (rec->flags & ndk::WFLG_BACKDROP) != 0;
    const u32 after =
        backdrop ? last_window(*srec, window) : last_normal_window(*srec, window);
    restack_window(*srec, *rec, after);
}

// body of: WindowLimits window_limits
bool Intuition::window_limits_body(u32 window, i32 width_min, i32 height_min, u32 width_max,
                                   u32 height_max) {
    WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    const ScreenRecord* srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (srec == nullptr) {
        return false;
    }
    const i32 screen_w = static_cast<i32>(srec->width);
    const i32 screen_h = static_cast<i32>(srec->height);
    bool applied = true;
    if (width_min != 0) {
        if (width_min > rec->width) {
            applied = false;
        } else {
            rec->min_w = width_min < 0 ? 0 : width_min > screen_w ? screen_w : width_min;
        }
    }
    if (height_min != 0) {
        if (height_min > rec->height) {
            applied = false;
        } else {
            rec->min_h = height_min < 0 ? 0 : height_min > screen_h ? screen_h : height_min;
        }
    }
    if (width_max != 0) {
        if (static_cast<i32>(width_max) < rec->width) {
            applied = false;
        } else {
            rec->lim_w = width_max >= 0xFFFF ? screen_w
                         : static_cast<i32>(width_max) > screen_w ? screen_w
                                                                  : static_cast<i32>(width_max);
        }
    }
    if (height_max != 0) {
        if (static_cast<i32>(height_max) < rec->height) {
            applied = false;
        } else {
            rec->lim_h = height_max >= 0xFFFF ? screen_h
                         : static_cast<i32>(height_max) > screen_h ? screen_h
                                                                   : static_cast<i32>(height_max);
        }
    }
    Bus b(*machine_);
    b.w16(window + ndk::wd_MinWidth, static_cast<u32>(rec->min_w));
    b.w16(window + ndk::wd_MinHeight, static_cast<u32>(rec->min_h));
    b.w16(window + ndk::wd_MaxWidth, static_cast<u32>(rec->lim_w));
    b.w16(window + ndk::wd_MaxHeight, static_cast<u32>(rec->lim_h));
    return applied;
}

void Intuition::set_size_hook(u32 window, WindowHook hook, void* ctx) {
    if (!window_open(window)) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    rec->size_hook = hook;
    rec->size_ctx = ctx;
}

void Intuition::set_close_hook(u32 window, WindowHook hook, void* ctx) {
    if (!window_open(window)) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return;
    }
    rec->close_hook = hook;
    rec->close_ctx = ctx;
}

void Intuition::set_console_hook(u32 window, ConsoleHook hook, void* ctx) {
    WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec != nullptr) {
        rec->console_hook = hook;
        rec->console_ctx = ctx;
    }
}

void Intuition::place_requester_layer(Bus& b, const WindowRecord& rec, Block& block) {
    if (block.layer == 0) {
        return;
    }
    const i32 border_right = b.r8(rec.addr + ndk::wd_BorderRight);
    const i32 border_bottom = b.r8(rec.addr + ndk::wd_BorderBottom);
    block.clip = requester_clip(block.box, rec.width, rec.height, border_right, border_bottom);
    const auto put = [&](u32 at, i32 value) { b.w16(at, static_cast<u32>(value)); };
    put(block.layer + ndk::ly_MinX, rec.left + block.box.x0);
    put(block.layer + ndk::ly_MinY, rec.top + block.box.y0);
    put(block.layer + ndk::ly_MaxX,
        std::min(rec.left + rec.width - 1 - border_right, rec.left + block.box.x1));
    put(block.layer + ndk::ly_MaxY,
        std::min(rec.top + rec.height - 1 - border_bottom, rec.top + block.box.y1));
}

void Intuition::place_layers(Bus& b, const WindowRecord& rec) {
    const auto put = [&](u32 at, i32 value) { b.w16(at, static_cast<u32>(value)); };
    put(rec.layer + ndk::ly_MinX, rec.left);
    put(rec.layer + ndk::ly_MinY, rec.top);
    put(rec.layer + ndk::ly_MaxX, rec.left + rec.width - 1);
    put(rec.layer + ndk::ly_MaxY, rec.top + rec.height - 1);
    const i32 border_left = b.r8(rec.addr + ndk::wd_BorderLeft);
    const i32 border_top = b.r8(rec.addr + ndk::wd_BorderTop);
    const i32 border_right = b.r8(rec.addr + ndk::wd_BorderRight);
    const i32 border_bottom = b.r8(rec.addr + ndk::wd_BorderBottom);
    const i32 inner_w = std::max(0, rec.width - border_left - border_right);
    const i32 inner_h = std::max(0, rec.height - border_top - border_bottom);
    put(rec.addr + ndk::wd_GZZWidth, inner_w);
    put(rec.addr + ndk::wd_GZZHeight, inner_h);
    if (rec.inner_layer != 0) {
        put(rec.inner_layer + ndk::ly_MinX, rec.left + border_left);
        put(rec.inner_layer + ndk::ly_MinY, rec.top + border_top);
        put(rec.inner_layer + ndk::ly_MaxX, rec.left + border_left + inner_w - 1);
        put(rec.inner_layer + ndk::ly_MaxY, rec.top + border_top + inner_h - 1);
    }
    for (Block& block : blocks_) {
        if (block.window == rec.addr) {
            place_requester_layer(b, rec, block);
        }
    }
}

void Intuition::write_mouse_position() {
    if (machine_ == nullptr) {
        return;
    }
    Bus b(*machine_);
    if (base_ != 0) {
        b.w16(base_ + kMouseYAt, static_cast<u32>(view_y_));
        b.w16(base_ + kMouseXAt, static_cast<u32>(view_x_));
    }
    for (const ScreenRecord& srec : screen_records_) {
        const ScreenPoint at = pointer_on(srec.addr);
        b.w16(srec.addr + ndk::sc_MouseY, static_cast<u32>(at.y));
        b.w16(srec.addr + ndk::sc_MouseX, static_cast<u32>(at.x));
        // Every window follows the pointer, active or not, as programs
        // that watch it from a window in the back expect.
        u32 window = srec.first_window;
        for (u32 step = 0; step <= window_records_.size() && window != 0; ++step) {
            const WindowRecord* rec = find_window_record(window);
            if (rec == nullptr) {
                break;
            }
            const i32 x = at.x - rec->left;
            const i32 y = at.y - rec->top;
            const bool gzz = rec->inner_layer != 0;
            b.w16(window + ndk::wd_MouseY, static_cast<u32>(y));
            b.w16(window + ndk::wd_MouseX, static_cast<u32>(x));
            b.w16(window + ndk::wd_GZZMouseX,
                  static_cast<u32>(gzz ? x - b.r8(window + ndk::wd_BorderLeft) : x));
            b.w16(window + ndk::wd_GZZMouseY,
                  static_cast<u32>(gzz ? y - b.r8(window + ndk::wd_BorderTop) : y));
            window = rec->next_window;
        }
    }
}

// body of: MoveWindow move_window_to
void Intuition::move_window_to_body(u32 window, i32 left, i32 top) {
    ask_change(Change{Change::Kind::MoveTo, window, left, top});
}

void Intuition::move_window_now(u32 window, i32 left, i32 top) {
    if (window == 0) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || !window_open(window)) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    if (srec == nullptr) {
        return;
    }
    const i32 max_left = static_cast<i32>(srec->width) - rec->width;
    const i32 max_top = static_cast<i32>(srec->height) - rec->height;
    left = left > max_left ? max_left : left;
    top = top > max_top ? max_top : top;
    left = left < 0 ? 0 : left;
    top = top < 0 ? 0 : top;
    if (left == rec->left && top == rec->top) {
        return;
    }
    const Rect old = window_damage_rect(srec->depth, rec->left, rec->top, rec->width, rec->height,
                                          rec->flags);
    // What was written into the screen's bitmap belongs to the windows that
    // showed it before this one moves.
    adopt_screen_writes(rec->screen, old);
    rec->left = left;
    rec->top = top;
    Bus b(*machine_);
    b.w16(window + ndk::wd_LeftEdge, static_cast<u32>(left));
    b.w16(window + ndk::wd_TopEdge, static_cast<u32>(top));
    place_layers(b, *rec);
    write_mouse_position();
    begin_batch();
    compose(rec->screen, old);
    compose(rec->screen,
            window_damage_rect(srec->depth, left, top, rec->width, rec->height, rec->flags));
    end_batch();
}

// body of: SizeWindow size_window_to
void Intuition::size_window_to_body(u32 window, i32 width, i32 height) {
    ask_change(Change{Change::Kind::SizeTo, window, 0, 0, width, height});
}

// The window's gadgets laid out again for the size it has now and drawn,
// once a resize that drew them as they were is over.
void Intuition::relayout_window(u32 window) {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    const ScreenRecord* srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (srec == nullptr) {
        return;
    }
    Bus b(*machine_);
    const u32 first = b.r32(window + ndk::wd_FirstGadget);
    if (!b.ok() || first == 0) {
        return;
    }
    begin_batch();
    layout_gadgets(b, window, first, kAllGadgets, false);
    draw_gadget_list(b, window, first, kAllGadgets);
    rec = window_open(window) ? find_window_record(window) : nullptr;
    const ScreenRecord* now = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (rec != nullptr && now != nullptr) {
        compose(rec->screen, window_damage_rect(now->depth, rec->left, rec->top, rec->width,
                                                rec->height, rec->flags));
    }
    end_batch();
}

void Intuition::resize_window(u32 window, i32 width, i32 height, bool layout) {
    if (window == 0) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || !window_open(window)) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(rec->screen);
    if (srec == nullptr) {
        return;
    }
    const i32 room_w = static_cast<i32>(srec->width) - rec->left;
    const i32 room_h = static_cast<i32>(srec->height) - rec->top;
    const i32 max_w = rec->lim_w < room_w ? rec->lim_w : room_w;
    const i32 max_h = rec->lim_h < room_h ? rec->lim_h : room_h;
    width = width > max_w ? max_w : width;
    height = height > max_h ? max_h : height;
    width = width < rec->min_w ? rec->min_w : width;
    height = height < rec->min_h ? rec->min_h : height;
    if (width == rec->width && height == rec->height) {
        return;
    }
    Bus b(*machine_);
    WindowView w = load_window(b, window);
    if (!w.ok) {
        return;
    }
    const i32 ix0 = static_cast<i32>(w.border_left);
    const i32 iy0 = static_cast<i32>(w.border_top);
    const i32 old_ix1 = rec->width - static_cast<i32>(w.border_right) - 1;
    const i32 old_iy1 = rec->height - static_cast<i32>(w.border_bottom) - 1;
    const i32 new_ix1 = width - static_cast<i32>(w.border_right) - 1;
    const i32 new_iy1 = height - static_cast<i32>(w.border_bottom) - 1;
    const Rect keep{ix0, iy0, old_ix1 < new_ix1 ? old_ix1 : new_ix1,
                    old_iy1 < new_iy1 ? old_iy1 : new_iy1};
    const Rect old = window_damage_rect(srec->depth, rec->left, rec->top, rec->width, rec->height,
                                          rec->flags);
    adopt_screen_writes(rec->screen, old);

    begin_batch();
    // A super bitmap keeps what the layer showed and shows it again in the
    // new size, past the borders of a GimmeZeroZero window or under the
    // borders of any other.
    const u32 inner_layer = rec->inner_layer;
    const u32 program_layer = inner_layer != 0 ? inner_layer : rec->layer;
    graphics_->sync_super_bitmap(program_layer);
    // The patch on SyncSBitMap may have closed the window.
    rec = window_open(window) ? find_window_record(window) : nullptr;
    srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (rec == nullptr || srec == nullptr) {
        end_batch();
        return;
    }
    rec->width = width;
    rec->height = height;
    b.w16(window + ndk::wd_Width, static_cast<u32>(width));
    b.w16(window + ndk::wd_Height, static_cast<u32>(height));
    place_layers(b, *rec);
    if (inner_layer == 0) {
        graphics_->copy_super_bitmap(program_layer);
    }
    w.width = width;
    w.height = height;
    w.rp = rec->rp;
    {
        const FrameClip frame(b, rec->rp, [&] { return window_open(window); });
        chrome::draw_window_chrome(
            *graphics_, b, rec->rp,
            to_chrome(b, w, active_window_ == window, held_bar_button(window), window_metrics(window),
                      screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth))),
            &keep);
    }
    if (inner_layer != 0) {
        graphics_->copy_super_bitmap(program_layer);
    }
    if (w.first_gadget != 0) {
        if (layout) {
            layout_gadgets(b, window, w.first_gadget, kAllGadgets, false);
        }
        draw_gadget_list(b, window, w.first_gadget, kAllGadgets, false, !layout);
    }
    // A gadget's own drawing code may close the window, and the hook too.
    rec = find_window_record(window);
    if (rec != nullptr && rec->size_hook != nullptr) {
        rec->size_hook(rec->size_ctx, window);
        rec = find_window_record(window);
    }
    if (rec != nullptr && window_open(window)) {
        const ScreenRecord* now = find_screen_record(rec->screen);
        if (now != nullptr) {
            post_newsize(*rec);
            compose(rec->screen, old);
            compose(rec->screen,
                    window_damage_rect(now->depth, rec->left, rec->top, width, height,
                                       rec->flags));
        }
    }
    end_batch();
}

// body of: ChangeWindowBox change_window_box
void Intuition::change_window_box_body(u32 window, i32 left, i32 top, i32 width, i32 height) {
    ask_change(Change{Change::Kind::Box, window, left, top, width, height});
}

void Intuition::change_window_box_now(u32 window, i32 left, i32 top, i32 width, i32 height) {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    const ScreenRecord* srec = rec != nullptr ? find_screen_record(rec->screen) : nullptr;
    if (srec == nullptr) {
        return;
    }
    const WindowBox before{rec->left, rec->top, rec->width, rec->height};
    // The box is worked out whole first: move_window_to and size_window_to
    // each keep the window on the screen as it is, so a box that moves and
    // grows at once could be clamped by whichever of them runs first.
    const i32 screen_w = static_cast<i32>(srec->width);
    const i32 screen_h = static_cast<i32>(srec->height);
    width = std::max(rec->min_w, std::min(width, std::min(rec->lim_w, screen_w)));
    height = std::max(rec->min_h, std::min(height, std::min(rec->lim_h, screen_h)));
    left = std::max(0, std::min(left, screen_w - width));
    top = std::max(0, std::min(top, screen_h - height));
    begin_batch();
    // Shrinking before the move and growing after it keeps the window on
    // the screen at every step; the gadgets are laid out once, at the end.
    resize_window(window, std::min(width, before.width), std::min(height, before.height), false);
    move_window_now(window, left, top);
    resize_window(window, width, height, false);
    rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec != nullptr && (rec->width != before.width || rec->height != before.height)) {
        relayout_window(window);
        rec = window_open(window) ? find_window_record(window) : nullptr;
    }
    if (rec != nullptr && (rec->left != before.left || rec->top != before.top ||
                           rec->width != before.width || rec->height != before.height)) {
        post_intuimessage(window, ndk::IDCMP_CHANGEWINDOW, 0);
    }
    end_batch();
}

// body of: ZipWindow zip_window
void Intuition::zip_window_body(u32 window) {
    ask_change(Change{Change::Kind::Zip, window});
}

void Intuition::zip_window_now(u32 window) {
    WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec == nullptr) {
        return;
    }
    const WindowBox here{rec->left, rec->top, rec->width, rec->height};
    const WindowBox there = rec->zoom_box;
    rec->zoom_box = here;
    Bus b(*machine_);
    b.w32(window + ndk::wd_Flags, b.r32(window + ndk::wd_Flags) ^ ndk::WFLG_ZOOMED);
    const bool keeps_place = there.left == -1 && there.top == -1;
    change_window_box(window, keeps_place ? here.left : there.left,
                      keeps_place ? here.top : there.top, there.width, there.height);
}

// body of: MoveWindow move_window
void Intuition::move_window_body(u32 window, i32 dleft, i32 dtop) {
    ask_change(Change{Change::Kind::MoveBy, window, dleft, dtop});
}

// body of: SizeWindow size_window
void Intuition::size_window_body(u32 window, i32 dwidth, i32 dheight) {
    ask_change(Change{Change::Kind::SizeBy, window, 0, 0, dwidth, dheight});
}

// MoveWindow and SizeWindow: the window's box, each of its four values
// changed by the delta.
void Intuition::offset_window_box_now(u32 window, i32 dleft, i32 dtop, i32 dwidth,
                                      i32 dheight) {
    const WindowRecord* rec = window_open(window) ? find_window_record(window) : nullptr;
    if (rec != nullptr) {
        change_window_box_now(window, rec->left + dleft, rec->top + dtop, rec->width + dwidth,
                              rec->height + dheight);
    }
}

void Intuition::post_newsize(WindowRecord& rec) {
    if (rec.newsize_pending ||
        (rec.newsize_w == rec.width && rec.newsize_h == rec.height)) {
        return;
    }
    if (post_intuimessage(rec.addr, ndk::IDCMP_NEWSIZE, 0)) {
        // A console gives no reply to wait for.
        rec.newsize_pending = (window_idcmp(rec.addr) & ndk::IDCMP_NEWSIZE) != 0;
        rec.newsize_w = rec.width;
        rec.newsize_h = rec.height;
    }
}

bool Intuition::start_drag(u32 window, i32 x, i32 y) {
    if (window == 0) {
        return false;
    }
    const WindowRecord* rec = find_window_record(window);
    if (rec == nullptr) {
        return false;
    }
    Bus b(*machine_);
    const u32 flags = b.r32(window + ndk::wd_Flags);
    if (!b.ok() || (flags & ndk::WFLG_BORDERLESS) != 0) {
        return false;
    }
    const i32 right = rec->left + rec->width - 1;
    const i32 bottom = rec->top + rec->height - 1;
    if ((flags & ndk::WFLG_SIZEGADGET) != 0 &&
        in_rect(size_box_rect(rec->left, rec->top, rec->width, rec->height, flags), x, y)) {
        drag_ = Drag::Size;
        drag_resized_ = false;
        grab_x_ = right - x;
        grab_y_ = bottom - y;
    } else if ((flags & ndk::WFLG_DRAGBAR) != 0 && x >= rec->left && x <= right &&
               y >= rec->top && y <= rec->top + rec->metrics.bar_height()) {
        drag_ = Drag::Move;
        grab_x_ = x - rec->left;
        grab_y_ = y - rec->top;
    } else {
        return false;
    }
    drag_window_ = window;
    return true;
}

void Intuition::drag_to(i32 x, i32 y) {
    if (drag_ == Drag::Screen) {
        const ScreenRecord* srec = find_screen_record(drag_screen_);
        if (srec == nullptr || display_ == nullptr) {
            drag_ = Drag::None;
            drag_screen_ = 0;
            return;
        }
        const i32 row = static_cast<i32>(static_cast<i64>(view_y_) * view_of(*srec).height /
                                         std::max<u32>(display_->mode_height, 1));
        move_screen(drag_screen_, 0, row - grab_y_ - srec->top);
        return;
    }
    if (drag_ == Drag::Prop) {
        drag_prop(x, y);
        return;
    }
    const WindowRecord* rec = drag_window_ != 0 ? find_window_record(drag_window_) : nullptr;
    if (rec == nullptr) {
        drag_ = Drag::None;
        drag_window_ = 0;
        drag_gadget_ = 0;
        return;
    }
    if (drag_ == Drag::Move) {
        move_window_to(drag_window_, x - grab_x_, y - grab_y_);
    } else if (drag_ == Drag::Size) {
        LockSet locks(*exec_);
        if (!take_screen(locks, rec->screen, LockWait::Block)) {
            return;
        }
        rec = drag_window_ != 0 ? find_window_record(drag_window_) : nullptr;
        if (rec == nullptr || drag_ != Drag::Size) {
            return;
        }
        // Drawn as it goes; laid out once the drag ends.
        const i32 width = rec->width;
        const i32 height = rec->height;
        resize_window(drag_window_, x + grab_x_ - rec->left + 1, y + grab_y_ - rec->top + 1,
                      false);
        const WindowRecord* after = find_window_record(drag_window_);
        drag_resized_ = drag_resized_ || (after != nullptr && (after->width != width ||
                                                               after->height != height));
    }
}

void Intuition::end_drag() {
    if (drag_ == Drag::Screen) {
        drag_ = Drag::None;
        drag_screen_ = 0;
        return;
    }
    if (drag_ == Drag::Prop) {
        end_prop_drag();
        return;
    }
    const u32 window = drag_window_;
    const Drag kind = drag_;
    drag_ = Drag::None;
    drag_window_ = 0;
    drag_gadget_ = 0;
    if (window == 0) {
        return;
    }
    WindowRecord* rec = find_window_record(window);
    if (rec == nullptr || !window_open(window)) {
        return;
    }
    if (kind == Drag::Size && drag_resized_) {
        drag_resized_ = false;
        relayout_window(window);
        rec = window_open(window) ? find_window_record(window) : nullptr;
        if (rec == nullptr) {
            return;
        }
    }
    if (kind == Drag::Size) {
        post_newsize(*rec);
    }
    post_intuimessage(window, ndk::IDCMP_CHANGEWINDOW, 0);
}

}
