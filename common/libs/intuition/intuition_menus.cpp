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
#include "../keymap_library/keymap_library.hpp"

namespace hombre {

using namespace intuition_detail;

namespace {

// struct InputEvent (devices/inputevent.h) and the mouse codes a custom
// gadget gets.
constexpr u16 IEQUALIFIER_LALT = 0x0010;
constexpr u16 IEQUALIFIER_RALT = 0x0020;
constexpr u16 IEQUALIFIER_LCOMMAND = 0x0040;

// Window.MenuStrip and the fields of Menu, MenuItem and IntuiText menu
// strips carry.
constexpr u32 kMuNextMenu = 0;
constexpr u32 kMuLeftEdge = 4;
constexpr u32 kMuWidth = 8;
constexpr u32 kMuMenuName = 14;
constexpr u32 kMiNextItem = 0;
constexpr u32 kMiLeftEdge = 4;
constexpr u32 kMiTopEdge = 6;
constexpr u32 kMiWidth = 8;
constexpr u32 kMiHeight = 10;
constexpr u32 kMiMutualExclude = 14;
constexpr u32 kMiItemFill = 18;
constexpr u32 kMiCommand = 26;
constexpr u32 kMiNextSelect = 32;
constexpr u16 kMenuNull = 0xFFFF;

u32 read_menu_titles(Bus& b, u32 strip, menu_layout::Title* titles, u32 max) {
    u32 count = 0;
    for (u32 at = strip; at != 0 && count < max && b.ok();) {
        menu_layout::Title& title = titles[count];
        title.left = static_cast<i16>(b.r16(at + kMuLeftEdge));
        title.width = static_cast<i16>(b.r16(at + kMuWidth));
        title.first = b.r32(at + kMuFirstItem);
        title.name = b.r32(at + kMuMenuName);
        title.flags = static_cast<u16>(b.r16(at + kMuFlags));
        at = b.r32(at + kMuNextMenu);
        ++count;
    }
    return b.ok() ? count : 0;
}

u32 read_menu_items(Bus& b, u32 first, menu_layout::Item* items, u32 max) {
    u32 count = 0;
    for (u32 at = first; at != 0 && count < max && b.ok();) {
        menu_layout::Item& item = items[count];
        item.left = static_cast<i16>(b.r16(at + kMiLeftEdge));
        item.top = static_cast<i16>(b.r16(at + kMiTopEdge));
        item.width = static_cast<i16>(b.r16(at + kMiWidth));
        item.height = static_cast<i16>(b.r16(at + kMiHeight));
        item.flags = static_cast<u16>(b.r16(at + kMiFlags));
        item.command = static_cast<u8>(b.r8(at + kMiCommand));
        item.sub = b.r32(at + kMiSubItem);
        item.addr = at;
        const u32 fill = b.r32(at + kMiItemFill);
        const bool text = fill != 0 && item.text();
        item.label = fill != 0 ? b.r32(fill + kItText) : 0;
        item.font = text ? b.r32(fill + kItTextFont) : 0;
        at = b.r32(at + kMiNextItem);
        ++count;
    }
    return b.ok() ? count : 0;
}

}

// body of: SetMenuStrip set_menu_strip
void Intuition::set_menu_strip_body(u32 window, u32 menu) {
    change_menu_strip(window, menu);
}

// body of: ClearMenuStrip clear_menu_strip
void Intuition::clear_menu_strip_body(u32 window) {
    change_menu_strip(window, 0);
}

// As on AmigaOS, SetMenuStrip, ResetMenuStrip and ClearMenuStrip wait while
// the user has any window's menus open, so that nothing reads the old strip
// once one has returned. A caller that cannot wait for the user, such as the
// holder of IntuitionBase's lock, which input needs, or the input task
// itself, closes the menus of the window it changes instead.
void Intuition::change_menu_strip(u32 window, u32 menu) {
    if (window == 0 || machine_ == nullptr || exec_ == nullptr) {
        return;
    }
    const bool was_open = window_open(window);
    LockSet lock(*exec_);
    lock.add(menu_lock_);
    if (!exec_->holds_semaphore(ibase_lock_)) {
        (void)lock.acquire();
    }
    // The window may have closed while this task waited.
    if (was_open && !window_open(window)) {
        return;
    }
    Bus b(*machine_);
    b.w32(window + kWdMenuStrip, menu);
    if (b.ok() && menu_.active && menu_.window == window) {
        leave_menu_mode();
    }
}

bool Intuition::lock_menus() {
    if (menu_locked_ || !on_input_task()) {
        return true;
    }
    LockSet lock(*exec_);
    lock.add(menu_lock_);
    if (!lock.acquire()) {
        return false;
    }
    lock.keep();
    menu_locked_ = true;
    return true;
}

// Only the task that holds a semaphore gives it back: menus that another one
// closed leave it to the input task, which is woken for it.
void Intuition::unlock_menus() {
    if (!menu_locked_ || menu_.active) {
        return;
    }
    if (!on_input_task()) {
        wake_input();
        return;
    }
    menu_locked_ = false;
    exec_->release_semaphore(menu_lock_);
}

LockWait Intuition::input_wait(LockWait wait) const {
    return wait == LockWait::Block && menu_locked_ && on_input_task() ? LockWait::Attempt : wait;
}

bool Intuition::menu_strip_ready(Bus& b) const {
    if (active_window_ == 0) {
        return false;
    }
    const WindowRecord* rec = find_window_record(active_window_);
    if (rec == nullptr || rec->screen != input_screen_) {
        return false;
    }
    if ((b.r32(active_window_ + ndk::wd_Flags) & ndk::WFLG_RMBTRAP) != 0) {
        return false;
    }
    return b.r32(menu_window() + kWdMenuStrip) != 0 && b.ok();
}

u32 Intuition::menu_window() const {
    const WindowRecord* rec = active_window_ != 0 ? find_window_record(active_window_) : nullptr;
    return rec != nullptr && rec->menus_from != 0 && window_open(rec->menus_from)
               ? rec->menus_from
               : active_window_;
}

// LendMenus(fromWindow A0, toWindow A1): the menu actions of the first
// window open the menus of the second, on its screen; without a second they
// are its own again.
void IntuitionNatives::lend_menus(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    const u32 from = m.cpu.a[0];
    const u32 to = m.cpu.a[1];
    Intuition::WindowRecord* rec = in.window_open(from) ? in.find_window_record(from) : nullptr;
    if (rec == nullptr || (to != 0 && !in.window_open(to))) {
        return;
    }
    rec->menus_from = to != from ? to : 0;
}

void Intuition::reload_menu(Bus& b) {
    MenuMode& m = menu_;
    m.title_count = read_menu_titles(b, m.strip, m.titles, menu_layout::kMaxTitles);
    m.item_count = 0;
    m.sub_count = 0;
    if (m.title < m.title_count) {
        m.item_count =
            read_menu_items(b, m.titles[m.title].first, m.items, menu_layout::kMaxItems);
        if (m.item >= 0 && static_cast<u32>(m.item) < m.item_count &&
            m.items[m.item].sub != 0) {
            m.sub_count =
                read_menu_items(b, m.items[m.item].sub, m.subs, menu_layout::kMaxSubItems);
        }
    }
    if (m.item >= static_cast<i32>(m.item_count)) {
        m.item = -1;
    }
    if (m.sub >= static_cast<i32>(m.sub_count)) {
        m.sub = -1;
    }
    const ScreenRecord* srec = find_screen_record(m.screen);
    const i32 screen_width = srec != nullptr ? static_cast<i32>(srec->width) : 0;
    const i32 bar_height =
        srec != nullptr ? srec->metrics.bar_height() : chrome::Metrics{}.bar_height();
    m.geometry = menu_layout::compute(
        m.titles, m.title_count, m.items, m.item_count, m.subs, m.sub_count, bar_height + 1,
        m.title, m.item, screen_width);
}

Rect Intuition::menu_overlay(const ScreenRecord& srec) const {
    Rect r{0, 0, static_cast<i32>(srec.width) - 1, srec.metrics.bar_height()};
    Rect box = menu_.item_count != 0 ? menu_.geometry.box : menu_layout::empty_rect();
    Rect sub = menu_.sub_count != 0 ? menu_.geometry.sub_box : menu_layout::empty_rect();
    if (chrome::skin_for_depth(srec.depth) != chrome::Skin::Classic) {
        if (menu_layout::valid(box)) {
            box.x1 += kShadowSize;
            box.y1 += kShadowSize;
        }
        if (menu_layout::valid(sub)) {
            sub.x1 += kShadowSize;
            sub.y1 += kShadowSize;
        }
    }
    if (menu_layout::valid(box)) {
        r = unite_rect(r, box);
    }
    if (menu_layout::valid(sub)) {
        r = unite_rect(r, sub);
    }
    return r;
}

bool Intuition::enter_menu_mode(Bus& b, i32 x, i32 y) {
    if (!menu_strip_ready(b)) {
        return false;
    }
    const u32 window = active_window_;
    const u32 owner = menu_window();
    const WindowRecord* rec = find_window_record(owner);
    if (rec == nullptr) {
        return false;
    }
    // Menus wait until no task holds a layer of the screen, as on AmigaOS;
    // they hold none of them while they are open.
    {
        LockSet locks(*exec_);
        if (!take_screen(locks, rec->screen, LockWait::Block)) {
            return false;
        }
    }
    // A program that is changing a strip finishes first.
    if (!lock_menus()) {
        return false;
    }
    rec = find_window_record(owner);
    if (active_window_ != window || menu_window() != owner || rec == nullptr ||
        !menu_strip_ready(b)) {
        unlock_menus();
        return false;
    }
    MenuMode& m = menu_;
    m.active = true;
    m.screen = rec->screen;
    m.window = owner;
    m.strip = b.r32(owner + kWdMenuStrip);
    m.title = menu_layout::kNoTitle;
    m.item = -1;
    m.sub = -1;
    m.sub_hover = false;
    m.overlay = Rect{0, 0, -1, -1};
    b.w32(owner + ndk::wd_Flags, b.r32(owner + ndk::wd_Flags) | ndk::WFLG_MENUSTATE);
    reload_menu(b);
    hover_menu(b, x, y);
    return true;
}

void Intuition::leave_menu_mode() {
    if (!menu_.active) {
        return;
    }
    const Rect old = menu_.overlay;
    menu_.active = false;
    menu_.overlay = Rect{0, 0, -1, -1};
    if (window_open(menu_.window)) {
        Bus b(*machine_);
        const u32 flags = menu_.window + ndk::wd_Flags;
        b.w32(flags, b.r32(flags) & ~ndk::WFLG_MENUSTATE);
    }
    if (old.x1 >= old.x0 && old.y1 >= old.y0) {
        compose(menu_.screen, old);
    }
    unlock_menus();
}

void Intuition::hover_menu(Bus& b, i32 x, i32 y) {
    MenuMode& m = menu_;
    if (!m.active) {
        return;
    }
    const ScreenRecord* srec = find_screen_record(m.screen);
    if (srec == nullptr) {
        leave_menu_mode();
        return;
    }
    // The menus of another screen are followed in its own pixels.
    if (m.screen != input_screen_) {
        const ScreenPoint at = pointer_on(m.screen);
        x = at.x;
        y = at.y;
    }
    const Rect old_overlay = m.overlay;
    const u32 old_title = m.title;
    const i32 old_item = m.item;
    const i32 old_sub = m.sub;

    const i32 title_hit = menu_layout::hit(m.geometry.title, m.title_count, x, y);
    const bool title_on = title_hit >= 0 && m.titles[title_hit].enabled();
    if (title_on && static_cast<u32>(title_hit) != m.title) {
        m.title = static_cast<u32>(title_hit);
        m.item = -1;
        m.sub = -1;
        reload_menu(b);
    }

    m.sub_hover = false;
    if (m.title < m.title_count) {
        if (m.sub_count != 0 && in_rect(m.geometry.sub_box, x, y)) {
            m.sub_hover = true;
            const i32 hit = menu_layout::hit(m.geometry.sub_item, m.sub_count, x, y);
            m.sub = hit >= 0 && m.subs[hit].enabled() ? hit : -1;
        } else if (in_rect(m.geometry.box, x, y)) {
            const i32 hit = menu_layout::hit(m.geometry.item, m.item_count, x, y);
            const i32 item = hit >= 0 && m.items[hit].enabled() ? hit : -1;
            if (item != m.item) {
                m.item = item;
                m.sub = -1;
                reload_menu(b);
            }
            m.sub = -1;
        } else {
            if (m.item != -1 || m.sub != -1) {
                m.item = -1;
                m.sub = -1;
                reload_menu(b);
            }
        }
    } else {
        m.item = -1;
        m.sub = -1;
    }

    const Rect new_overlay = menu_overlay(*srec);
    if (m.title != old_title || m.item != old_item ||
        m.sub != old_sub || new_overlay.x0 != old_overlay.x0 ||
        new_overlay.y0 != old_overlay.y0 || new_overlay.x1 != old_overlay.x1 ||
        new_overlay.y1 != old_overlay.y1) {
        compose(m.screen, unite_rect(old_overlay, new_overlay));
        m.overlay = new_overlay;
    }
}

void Intuition::clear_menu_checked(Bus& b, const menu_layout::Item* items, u32 count, u32 mask) {
    for (u32 i = 0; i < count && i < 32; ++i) {
        if ((mask & (1u << i)) == 0 || items[i].addr == 0 ||
            (items[i].flags & menu_layout::kItemCheckIt) == 0) {
            continue;
        }
        const u16 flags = static_cast<u16>(b.r16(items[i].addr + kMiFlags));
        if ((flags & menu_layout::kItemChecked) != 0) {
            b.w16(items[i].addr + kMiFlags,
                  static_cast<u16>(flags & ~menu_layout::kItemChecked));
        }
    }
}

void Intuition::release_menu(Bus& b, i32 x, i32 y) {
    MenuMode& m = menu_;
    if (!m.active) {
        return;
    }
    hover_menu(b, x, y);
    u32 item_addr = 0;
    u16 code = kMenuNull;
    const menu_layout::Item* level = m.items;
    u32 level_count = m.item_count;
    if (m.sub_hover && m.sub >= 0 && static_cast<u32>(m.sub) < m.sub_count) {
        item_addr = m.subs[m.sub].addr;
        code = static_cast<u16>(m.title | (static_cast<u32>(m.item) << 5) |
                                (static_cast<u32>(m.sub) << 11));
        level = m.subs;
        level_count = m.sub_count;
    } else if (!m.sub_hover && m.item >= 0 && static_cast<u32>(m.item) < m.item_count) {
        item_addr = m.items[m.item].addr;
        code = static_cast<u16>(m.title | (static_cast<u32>(m.item) << 5) | (31u << 11));
    }
    const bool picked =
        item_addr != 0 && m.title < m.title_count && m.titles[m.title].enabled();
    if (picked) {
        pick_item(b, m.window, MenuPick{item_addr, level, level_count, code}, 0);
    } else {
        post_intuimessage(m.window, kIdcmpMenuPick, kMenuNull);
    }
    leave_menu_mode();
}

// The item's checkmark changes as its flags ask, it unchecks the items of its
// level that it excludes, and the window hears its menu number.
void Intuition::pick_item(Bus& b, u32 window, const MenuPick& pick, u16 qualifier) {
    u16 flags = static_cast<u16>(b.r16(pick.item + kMiFlags));
    if ((flags & menu_layout::kItemCheckIt) != 0) {
        if ((flags & menu_layout::kItemMenuToggle) != 0) {
            flags ^= menu_layout::kItemChecked;
        } else {
            flags |= menu_layout::kItemChecked;
        }
        b.w16(pick.item + kMiFlags, flags);
    }
    clear_menu_checked(b, pick.level, pick.level_count, b.r32(pick.item + kMiMutualExclude));
    b.w16(pick.item + kMiNextSelect, kMenuNull);
    post_intuimessage(window, kIdcmpMenuPick, pick.code, 0, 0, qualifier);
}

// The strip is read into the room of the open menus, which none are.
bool Intuition::find_command(u16 code, u16 qualifier, MenuPick& pick) {
    if ((qualifier & IEQUALIFIER_RCOMMAND) == 0 || menu_.active || string_.gadget != 0 ||
        custom_.gadget != 0 || keymaps_ == nullptr || !window_open(active_window_)) {
        return false;
    }
    Bus b(*machine_);
    if ((b.r32(active_window_ + ndk::wd_Flags) & ndk::WFLG_RMBTRAP) != 0) {
        return false;
    }
    const u32 strip = b.r32(menu_window() + kWdMenuStrip);
    if (!b.ok() || strip == 0) {
        return false;
    }
    constexpr u16 kNotTyped = IEQUALIFIER_LCOMMAND | IEQUALIFIER_RCOMMAND | IEQUALIFIER_LALT |
                              IEQUALIFIER_RALT | IEQUALIFIER_REPEAT;
    const u8 key = latin1_lower(keymaps_->key_character(
        static_cast<u16>(code & ~IECODE_UP_PREFIX), static_cast<u16>(qualifier & ~kNotTyped)));
    if (key == 0) {
        return false;
    }
    const auto has_key = [key](const menu_layout::Item& item) {
        return item.enabled() && item.commseq() && latin1_lower(item.command) == key;
    };
    MenuMode& m = menu_;
    const u32 titles = read_menu_titles(b, strip, m.titles, menu_layout::kMaxTitles);
    for (u32 t = 0; t < titles; ++t) {
        if (!m.titles[t].enabled()) {
            continue;
        }
        const u32 items =
            read_menu_items(b, m.titles[t].first, m.items, menu_layout::kMaxItems);
        for (u32 i = 0; i < items; ++i) {
            const u32 number = t | (i << 5);
            if (!m.items[i].enabled()) {
                continue;
            }
            if (m.items[i].sub == 0) {
                if (has_key(m.items[i])) {
                    pick = MenuPick{m.items[i].addr, m.items, items,
                                    static_cast<u16>(number | (31u << 11))};
                    return true;
                }
                continue;
            }
            const u32 subs =
                read_menu_items(b, m.items[i].sub, m.subs, menu_layout::kMaxSubItems);
            for (u32 s = 0; s < subs; ++s) {
                if (has_key(m.subs[s])) {
                    pick = MenuPick{m.subs[s].addr, m.subs, subs,
                                    static_cast<u16>(number | (s << 11))};
                    return true;
                }
            }
        }
    }
    return false;
}

// Left Amiga with M or N: the keys that change the screen in front, which
// are Intuition's, whatever window is active.
bool Intuition::is_screen_key(u16 code, u16 qualifier) {
    constexpr u16 kKeyN = 0x36;
    constexpr u16 kKeyM = 0x37;
    const u16 key = static_cast<u16>(code & ~IECODE_UP_PREFIX);
    return (qualifier & IEQUALIFIER_LCOMMAND) != 0 && (key == kKeyM || key == kKeyN);
}

bool Intuition::is_command_key(u16 code, u16 qualifier) {
    MenuPick pick;
    return is_screen_key(code, qualifier) || find_command(code, qualifier, pick);
}

// Whether the key event is the menus': a command key's press, which picks its
// item, the repeats of that press, which pick nothing, and its release.
bool Intuition::take_command_key(u16 code, u16 qualifier) {
    const u16 key = static_cast<u16>(code & ~IECODE_UP_PREFIX);
    const bool repeat = (qualifier & IEQUALIFIER_REPEAT) != 0;
    if (is_screen_key(code, qualifier)) {
        if ((code & IECODE_UP_PREFIX) == 0 && !repeat) {
            constexpr u16 kKeyM = 0x37;
            // M sends the screen in front to the back, N brings the
            // Workbench screen forward.
            if (key == kKeyM) {
                screen_to_back_now(front_);
            } else if (default_screen_ != 0) {
                screen_to_front_now(default_screen_);
            }
        }
        return true;
    }
    if ((code & IECODE_UP_PREFIX) != 0 || (repeat && key == command_down_)) {
        const bool ours = key == command_down_;
        if (!repeat && ours) {
            command_down_ = kNoCommandKey;
        }
        return ours;
    }
    MenuPick pick;
    if (!find_command(code, qualifier, pick)) {
        if (key == command_down_) {
            command_down_ = kNoCommandKey;
        }
        return false;
    }
    command_down_ = key;
    if (!repeat) {
        Bus b(*machine_);
        pick_item(b, menu_window(), pick, qualifier);
    }
    return true;
}

void Intuition::draw_menu_overlay(Bus& b, raster::Bitmap& bitmap, const Rect& clip) {
    const ScreenRecord* srec = find_screen_record(menu_.screen);
    if (srec == nullptr) {
        return;
    }
    chrome::MenuChrome m{};
    m.width = static_cast<i32>(srec->width);
    m.titles = menu_.titles;
    m.title_rects = menu_.geometry.title;
    m.title_count = menu_.title_count;
    m.selected_title = menu_.title < menu_.title_count ? static_cast<i32>(menu_.title) : -1;
    m.box = menu_.item_count != 0 ? menu_.geometry.box : menu_layout::empty_rect();
    m.items = menu_.items;
    m.item_rects = menu_.geometry.item;
    m.item_count = menu_.item_count;
    m.selected_item = menu_.item;
    m.sub_box = menu_.sub_count != 0 ? menu_.geometry.sub_box : menu_layout::empty_rect();
    m.sub_items = menu_.subs;
    m.sub_item_rects = menu_.geometry.sub_item;
    m.sub_item_count = menu_.sub_count;
    m.selected_sub = menu_.sub;
    m.depth = srec->depth;
    if (chrome::skin_for_depth(srec->depth) != chrome::Skin::Classic) {
        m.strong_shade = srec->strong_shade;
        m.light_shade = srec->light_shade;
    }
    m.bar_height = srec->metrics.bar_height();
    m.metrics = window_metrics(menu_.window);
    m.bitmap_addr = srec->shown;
    m.pens = screen_pens(b, srec->draw_info, pen_prefs_for(srec->depth));
    chrome::draw_menu(*graphics_, b, bitmap, clip, m);
}

}
