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
#include "../input_device/input_device.hpp"

namespace hombre {

using namespace intuition_detail;

namespace {

// struct Screen's sc_NextScreen, the pointer before sc_FirstWindow.
constexpr u32 kWBENCHSCREEN = 1;

// Window.MenuStrip and the fields of Menu, MenuItem and IntuiText menu
// strips carry.
constexpr u16 kMenuEnabled = 0x0001;
constexpr u16 kItemEnabled = 0x0010;

// LockPubScreenList's List and its one PubScreenNode.
constexpr u32 kPubNodeBytes = 30;

// Two clicks this close together make a double click: 1.02 seconds, as
// the 3.1 Devs:system-configuration has it.
constexpr u64 kDoubleClickUs = 1020000;

// A colour as a ColorMap's high nibbles and struct Preferences hold it: four
// bits a gun.
constexpr u32 rgb4_of(u32 rgb) {
    return ((rgb >> 12) & 0xF00) | ((rgb >> 8) & 0x0F0) | ((rgb >> 4) & 0x00F);
}

}

void IntuitionNatives::close_screen(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).close_screen_body(m.cpu.a[0]) ? 1 : 0);
}

// AllocScreenBuffer(screen A0, bitmap A1, flags D0)
void IntuitionNatives::alloc_screen_buffer(void* ctx, Machine& m) {
    native::set_result(m,
                       of(ctx).alloc_screen_buffer(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0]));
}

// FreeScreenBuffer(screen A0, buffer A1)
void IntuitionNatives::free_screen_buffer(void* ctx, Machine& m) {
    of(ctx).free_screen_buffer(m.cpu.a[0], m.cpu.a[1]);
}

// ChangeScreenBuffer(screen A0, buffer A1)
void IntuitionNatives::change_screen_buffer(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).change_screen_buffer(m.cpu.a[0], m.cpu.a[1]) ? 1 : 0);
}

void IntuitionNatives::open_screen(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).open_screen_body(m.cpu.a[0], 0));
}

void IntuitionNatives::screen_to_back(void* ctx, Machine& m) {
    of(ctx).ask_change(
        Intuition::Change{Intuition::Change::Kind::ScreenToBack, m.cpu.a[0]});
}

void IntuitionNatives::screen_to_front(void* ctx, Machine& m) {
    of(ctx).screen_to_front_body(m.cpu.a[0]);
}

// LockIBase(lock D0) and UnlockIBase(lock A0): IntuitionBase's lock,
// which input handling and every change to the screen and window lists
// wait for.
void IntuitionNatives::lock_i_base(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    if (g.exec_->obtain_semaphore(g.ibase_lock_, false)) {
        g.sync_base();
        native::set_result(m, 0);
    }
}

void IntuitionNatives::unlock_i_base(void* ctx, Machine&) {
    of(ctx).exec_->release_semaphore(of(ctx).ibase_lock_);
}

// The one public screen is the default screen, under the name
// "Workbench"; a null name asks for the default public screen.
bool intuition_detail::is_default_pub_name(Bus& b, u32 name) {
    if (name == 0) {
        return true;
    }
    const char* want = "Workbench";
    for (u32 i = 0;; ++i) {
        const u32 c = b.r8(name + i);
        if (!b.ok()) {
            return false;
        }
        const char w = want[i];
        const u32 lc = (c >= 'A' && c <= 'Z') ? c + 32 : c;
        const u32 lw = (w >= 'A' && w <= 'Z') ? static_cast<u32>(w) + 32 : static_cast<u32>(w);
        if (lc != lw) {
            return false;
        }
        if (c == 0) {
            return true;
        }
    }
}

// LockPubScreen(name A0): the public screen, held open by a visit until
// UnlockPubScreen; 0 for another name, a private screen or none. It
// waits while a task holds the public screen list.
void IntuitionNatives::lock_pub_screen(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    Bus b(m);
    const u32 name = m.cpu.a[0];
    LockSet list(*g.exec_);
    list.add(g.pub_list_lock_);
    if (!list.obtain()) {
        return;
    }
    const u32 screen = g.public_screen();
    const Intuition::ScreenRecord* rec = g.find_screen_record(screen);
    if (!is_default_pub_name(b, name) || rec == nullptr || rec->pub_private) {
        native::set_result(m, 0);
        return;
    }
    g.add_visit(screen);
    native::set_result(m, screen);
}

// UnlockPubScreen(name A0, screen A1): one visit fewer of the screen
// named, or without a name the screen given.
void IntuitionNatives::unlock_pub_screen(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    Bus b(m);
    const u32 name = m.cpu.a[0];
    u32 screen = m.cpu.a[1];
    LockSet list(*g.exec_);
    list.add(g.pub_list_lock_);
    if (!list.obtain()) {
        return;
    }
    if (name != 0) {
        screen = is_default_pub_name(b, name) ? g.public_screen() : 0;
    }
    g.drop_visit(screen);
}

// LockPubScreenList: a List of the public screens, which is the one
// PubScreenNode named "Workbench" for the default screen, locked against
// changes until UnlockPubScreenList. The list lives as long as
// intuition; 0, with nothing locked, when there is no screen.
void IntuitionNatives::lock_pub_screen_list(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    Bus b(m);
    constexpr char kName[] = "Workbench";
    LockSet list(*g.exec_);
    list.add(g.pub_list_lock_);
    if (!list.obtain()) {
        return;
    }
    const u32 screen = g.public_screen();
    if (screen == 0) {
        native::set_result(m, 0);
        return;
    }
    if (g.pub_screen_list_ == 0) {
        const u32 made = g.exec_->alloc_mem(kPubListBytes + kPubNodeBytes + sizeof kName,
                                            ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (made == 0) {
            native::set_result(m, 0);
            return;
        }
        const u32 node = made + kPubListBytes;
        const u32 text = node + kPubNodeBytes;
        for (u32 i = 0; i < sizeof kName; ++i) {
            b.w8(text + i, static_cast<u8>(kName[i]));
        }
        // lh_Head, lh_Tail, lh_TailPred around the one node.
        b.w32(made + 0, node);
        b.w32(made + 4, 0);
        b.w32(made + 8, node);
        b.w32(node + 0, made + 4);
        b.w32(node + 4, made);
        b.w32(node + 10, text);
        g.pub_screen_list_ = made;
    }
    g.visits_changed(screen);
    if (b.ok()) {
        list.keep();
        native::set_result(m, g.pub_screen_list_);
    } else {
        native::set_result(m, 0);
    }
}

void IntuitionNatives::unlock_pub_screen_list(void* ctx, Machine&) {
    of(ctx).exec_->release_semaphore(of(ctx).pub_list_lock_);
}

void IntuitionNatives::get_screen_draw_info(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).screen_draw_info_body(m.cpu.a[0]));
}

void IntuitionNatives::set_menu_strip(void* ctx, Machine& m) {
    const u32 window = m.cpu.a[0];
    of(ctx).set_menu_strip_body(window, m.cpu.a[1]);
    native::set_result(m, window != 0 ? 1 : 0);
}

void IntuitionNatives::clear_menu_strip(void* ctx, Machine& m) {
    of(ctx).clear_menu_strip_body(m.cpu.a[0]);
}

// The MenuItem a menu number names: menu in bits 0-4, item in bits
// 5-10 and subitem in bits 11-15, 31 for none; 0 for MENUNULL or a
// number past the strip.
void IntuitionNatives::item_address(void*, Machine& m) {
    Bus b(m);
    const u32 number = m.cpu.d[0] & 0xFFFF;
    if (number == 0xFFFF || m.cpu.a[0] == 0) {
        native::set_result(m, 0);
        return;
    }
    auto nth = [&](u32 first, u32 next_at, u32 index) {
        u32 at = first;
        for (u32 i = 0; at != 0 && i < index && b.ok(); ++i) {
            at = b.r32(at + next_at);
        }
        return at;
    };
    const u32 menu = nth(m.cpu.a[0], 0, number & 0x1F);
    const u32 item_number = (number >> 5) & 0x3F;
    if (menu == 0 || item_number == 0x3F) {
        native::set_result(m, 0);
        return;
    }
    u32 item = nth(b.r32(menu + kMuFirstItem), 0, item_number);
    const u32 sub_number = (number >> 11) & 0x1F;
    if (item != 0 && sub_number != 0x1F) {
        item = nth(b.r32(item + kMiSubItem), 0, sub_number);
    }
    native::set_result(m, b.ok() ? item : 0);
}

// Copies "Workbench" into the buffer at a0, which must hold
// MAXPUBSCREENNAME + 1 bytes.
void IntuitionNatives::get_default_pub_screen(void*, Machine& m) {
    Bus b(m);
    const u32 buffer = m.cpu.a[0];
    if (buffer == 0) {
        return;
    }
    const char* name = "Workbench";
    for (u32 i = 0;; ++i) {
        b.w8(buffer + i, static_cast<u8>(name[i]));
        if (name[i] == '\0' || !b.ok()) {
            break;
        }
    }
}

void IntuitionNatives::get_screen_data(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    Bus b(m);
    const u32 buffer = m.cpu.a[0];
    const u32 size = m.cpu.d[0];
    const u32 type = m.cpu.d[1];
    u32 screen = m.cpu.a[1];
    if (screen == 0) {
        if (type != ndk::CUSTOMSCREEN && type != kWBENCHSCREEN) {
            native::set_result(m, 0);
            return;
        }
        screen = g.front_;
    }
    if (!g.has_screen(screen)) {
        native::set_result(m, 0);
        return;
    }
    const u32 bytes = size < ndk::Screen_SIZEOF ? size : ndk::Screen_SIZEOF;
    for (u32 i = 0; i < bytes; ++i) {
        b.w8(buffer + i, b.r8(screen + i));
    }
    if (b.ok()) {
        native::set_result(m, 1);
    }
}

void IntuitionNatives::open_screen_tag_list(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).open_screen_body(m.cpu.a[0], m.cpu.a[1]));
}

// CloseWorkBench: the Workbench leaves the default screen so IPrefs can
// reset it. Every window still open on it must be the Workbench's own or
// one that stays through the reset.
void IntuitionNatives::close_workbench(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    if (in.default_screen_ == 0) {
        native::set_result(m, 1);
        return;
    }
    for (const Intuition::WindowRecord& window : in.window_records_) {
        if (window.screen == in.default_screen_ &&
            (window.flags & ndk::WFLG_WBENCHWINDOW) == 0 && !window.survives_reset) {
            native::set_result(m, 0);
            return;
        }
    }
    if (in.visitors(in.default_screen_) != 0) {
        native::set_result(m, 0);
        return;
    }
    if (in.workbench_hooks_.close != nullptr &&
        !in.workbench_hooks_.close(in.workbench_hooks_.ctx)) {
        native::set_result(m, 0);
        return;
    }
    in.workbench_closed_ = true;
    in.workbench_closer_ = in.exec_->this_task();
    LogLine().text("intuition: Workbench closed").send();
    native::set_result(m, 1);
}

// OpenWorkBench: the default screen takes the mode, the palette and the
// pens IPrefs sent, starts over, and the Workbench opens its windows
// again.
void IntuitionNatives::open_workbench(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    const u32 screen = in.default_screen_;
    if (screen == 0) {
        native::set_result(m, 0);
        return;
    }
    {
        LockSet locks(*in.exec_);
        if (!in.take_screen(locks, screen, LockWait::Block)) {
            native::set_result(m, 0);
            return;
        }
        Intuition::ScreenRecord* rec = in.find_screen_record(screen);
        if (rec != nullptr) {
            in.apply_screen_mode_prefs(*rec);
            in.apply_font_prefs(screen);
            in.apply_palette_prefs(*rec);
            in.apply_pen_prefs(screen);
            in.update_chrome_palette(screen);
            in.reset_screen(screen);
            in.publish_pens();
        }
    }
    // The Workbench opens its windows with none of the screen's locks
    // held: it reads the disk for them.
    in.open_workbench_windows();
    LogLine().text("intuition: Workbench opened").send();
    native::set_result(m, screen);
}

void IntuitionNatives::free_sys_request(void* ctx, Machine& m) {
    of(ctx).free_sys_request_body(m.cpu.a[0]);
}

// AllocRemember(rememberKey A0, size D0, flags D1): AllocMem's block,
// noted at the head of the key's list so FreeRemember can give it
// back. 0 when either allocation fails.
void IntuitionNatives::alloc_remember(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    Bus b(m);
    const u32 key = m.cpu.a[0];
    const u32 size = m.cpu.d[0];
    if (key == 0 || size == 0) {
        native::set_result(m, 0);
        return;
    }
    const u32 node = in.exec_->alloc_mem(kRememberBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (node == 0) {
        native::set_result(m, 0);
        return;
    }
    const u32 memory = in.exec_->alloc_mem(size, m.cpu.d[1]);
    if (memory == 0) {
        in.exec_->free_mem(node, kRememberBytes);
        native::set_result(m, 0);
        return;
    }
    b.w32(node + rm_NextRemember, b.r32(key));
    b.w32(node + rm_RememberSize, size);
    b.w32(node + rm_Memory, memory);
    b.w32(key, node);
    native::set_result(m, memory);
}

// FreeRemember(rememberKey A0, reallyForget D0): frees the key's
// nodes, and the blocks they note as well when reallyForget is set,
// and empties the key.
void IntuitionNatives::free_remember(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    Bus b(m);
    const u32 key = m.cpu.a[0];
    if (key == 0) {
        return;
    }
    u32 node = b.r32(key);
    for (u32 i = 0; node != 0 && i < kMaxRemembered && b.ok(); ++i) {
        const u32 next = b.r32(node + rm_NextRemember);
        if (m.cpu.d[0] != 0) {
            const u32 memory = b.r32(node + rm_Memory);
            if (memory != 0) {
                in.exec_->free_mem(memory, b.r32(node + rm_RememberSize));
            }
        }
        in.exec_->free_mem(node, kRememberBytes);
        node = next;
    }
    b.w32(key, 0);
}

void IntuitionNatives::easy_request_args(void* ctx, Machine& m) {
    native::set_result(m, static_cast<u32>(of(ctx).easy_request_body(
                              m.cpu.a[0], m.cpu.a[1], m.cpu.a[2], m.cpu.a[3])));
}

void IntuitionNatives::build_easy_request_args(void* ctx, Machine& m) {
    native::set_result(
        m, of(ctx).build_easy_request_body(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0], m.cpu.a[3]));
}

void IntuitionNatives::auto_request(void* ctx, Machine& m) {
    native::set_result(
        m, of(ctx).auto_request_body(m.cpu.a[0], m.cpu.a[1], m.cpu.a[2], m.cpu.a[3],
                                     m.cpu.d[0], m.cpu.d[1],
                                     static_cast<i32>(m.cpu.d[2] & 0xFFFF),
                                     static_cast<i32>(m.cpu.d[3] & 0xFFFF))
               ? 1
               : 0);
}

void IntuitionNatives::sys_req_handler(void* ctx, Machine& m) {
    native::set_result(
        m, static_cast<u32>(of(ctx).sys_req_handler_body(m.cpu.a[0], m.cpu.a[1],
                                                         (m.cpu.d[0] & 0xFFFF) != 0)));
}

void IntuitionNatives::modify_idcmp(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).modify_idcmp_body(m.cpu.a[0], m.cpu.d[0]) ? 1 : 0);
}

void IntuitionNatives::open_window(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).open_window_body(m.cpu.a[0], 0, false));
}

void IntuitionNatives::open_window_tag_list(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).open_window_body(m.cpu.a[0], m.cpu.a[1], false));
}

void IntuitionNatives::set_window_titles(void* ctx, Machine& m) {
    of(ctx).set_window_titles_body(m.cpu.a[0], m.cpu.a[1], m.cpu.a[2], false);
}

void IntuitionNatives::refresh_window_frame(void* ctx, Machine& m) {
    of(ctx).refresh_window_frame_body(m.cpu.a[0]);
}

// MakeScreen(screen A0), RemakeDisplay() and RethinkDisplay(): the
// screens are shown from what they hold, so these have the display
// drawn again from it and give 0, the call's answer for success. The first
// two take the bitmap a screen's RasInfo names, which a program changes to
// show another one, RemakeDisplay for every screen. The last two load the
// screens' View, in place of one a program shows.
void IntuitionNatives::make_screen(void* ctx, Machine& m) {
    if (m.cpu.a[0] != 0) {
        of(ctx).remake_screen(m.cpu.a[0]);
    }
    native::set_result(m, 0);
}

void IntuitionNatives::remake_display(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    for (u32 i = 0; i < in.screens_.size(); ++i) {
        in.remake_screen(in.screens_[i]);
    }
    rethink_display(ctx, m);
}

void IntuitionNatives::rethink_display(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    if (in.graphics_->program_view_shown()) {
        in.graphics_->show_system_view();
    }
    in.show_pointer();
    if (in.front_screen() != 0) {
        in.refresh_screen(in.front_screen());
    }
    native::set_result(m, 0);
}

// ShowTitle(screen A0, show D0): sets or clears SHOWTITLE and shows the
// title bar in front of the backdrop windows or behind every window. Show
// is a BOOL, a word. A screen that is not open is left alone.
void IntuitionNatives::show_title(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    const u32 screen = m.cpu.a[0];
    const bool show = (m.cpu.d[0] & 0xFFFF) != 0;
    Intuition::ScreenRecord* rec =
        in.has_screen(screen) ? in.find_screen_record(screen) : nullptr;
    if (rec == nullptr) {
        return;
    }
    Bus b(m);
    const u32 flags = b.r16(screen + ndk::sc_Flags);
    b.w16(screen + ndk::sc_Flags,
          show ? (flags | ndk::SHOWTITLE) : (flags & ~u32{ndk::SHOWTITLE}));
    if (!b.ok() || rec->show_title == show) {
        return;
    }
    rec->show_title = show;
    if (!rec->quiet) {
        in.ask_change(Intuition::Change{Intuition::Change::Kind::TitleBar, screen});
    }
}

// DisplayAlert(number D0, string A0, height D1): shows the alert and, for
// one the system recovers from, waits for the answer. Height is a word.
void IntuitionNatives::display_alert(void* ctx, Machine& m) {
    const i32 answer = of(ctx).display_alert_body(m.cpu.d[0], m.cpu.a[0], m.cpu.d[1] & 0xFFFF);
    if (answer >= 0) {
        native::set_result(m, static_cast<u32>(answer));
    }
}

// ViewAddress(): the View of the screens, at the start of IntuitionBase's
// own fields. In A0 too, where Kickstart's leaves it and some programs, Bar
// Games' installer among them, take it from.
void IntuitionNatives::view_address(void* ctx, Machine& m) {
    m.cpu.a[0] = of(ctx).base_ + kViewLordAt;
    native::set_result(m, m.cpu.a[0]);
}

// ViewPortAddress(window A0): the ViewPort of the window's screen, the
// screen's own. No window, or none on a screen, gives 0.
void IntuitionNatives::view_port_address(void*, Machine& m) {
    const u32 window = m.cpu.a[0];
    if (window == 0) {
        native::set_result(m, 0);
        return;
    }
    Bus b(m);
    const u32 screen = b.r32(window + ndk::wd_WScreen);
    if (!b.ok()) {
        return;
    }
    native::set_result(m, screen != 0 ? screen + ndk::sc_ViewPort : 0);
}

// ActivateWindow(window A0): the window becomes the active one.
void IntuitionNatives::activate_window(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    if (in.window_open(m.cpu.a[0])) {
        in.activate_window(m.cpu.a[0]);
    }
}

void IntuitionNatives::window_to_back(void* ctx, Machine& m) {
    of(ctx).window_to_back_body(m.cpu.a[0]);
}

void IntuitionNatives::window_to_front(void* ctx, Machine& m) {
    of(ctx).window_to_front_body(m.cpu.a[0]);
}

void IntuitionNatives::window_limits(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).window_limits_body(
                              m.cpu.a[0], static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                              static_cast<i16>(m.cpu.d[1] & 0xFFFF), m.cpu.d[2] & 0xFFFF,
                              m.cpu.d[3] & 0xFFFF)
                              ? 1
                              : 0);
}

// MoveWindow, SizeWindow and ChangeWindowBox take WORD values, signed.
i32 IntuitionNatives::signed_word(const Machine& m, u32 reg) {
    return static_cast<i16>(m.cpu.d[reg] & 0xFFFF);
}

// MoveScreen(screen A0, dx D0, dy D1)
void IntuitionNatives::move_screen(void* ctx, Machine& m) {
    of(ctx).move_screen_body(m.cpu.a[0], signed_word(m, 0), signed_word(m, 1));
}

// ScreenPosition(screen A0, flags D0, x1 D1, y1 D2, x2 D3, y2 D4): by
// y1 rows, to row y1, or as little as keeps rows y1 to y2 of the screen
// on the view. A screen opened with SA_Draggable FALSE moves only with
// SPOS_FORCEDRAG.
void IntuitionNatives::screen_position(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    const Intuition::ScreenRecord* rec = in.find_screen_record(m.cpu.a[0]);
    const u32 flags = m.cpu.d[0];
    if (rec == nullptr || (!rec->draggable && (flags & ndk::SPOS_FORCEDRAG) == 0)) {
        return;
    }
    // The guest's LONGs may be anything: the sums are made wide and
    // the top clamped before it is used.
    const i64 y1 = static_cast<i32>(m.cpu.d[2]);
    const i64 y2 = static_cast<i32>(m.cpu.d[4]);
    using Kind = Intuition::Change::Kind;
    Kind kind = Kind::ScreenMove;
    i64 top = y1;
    if ((flags & ndk::SPOS_ABSOLUTE) != 0) {
        top = y1;
    } else if ((flags & ndk::SPOS_MAKEVISIBLE) != 0) {
        const i64 view_height = in.view_of(*rec).height;
        top = std::max(std::min<i64>(rec->top, view_height - 1 - y2), -y1);
    } else {
        kind = Kind::ScreenMoveBy;
    }
    top = std::clamp<i64>(top, -0x8000'0000LL, 0x7FFF'FFFF);
    in.ask_change(Intuition::Change{kind, m.cpu.a[0], 0, static_cast<i32>(top)});
}

// ScreenDepth(screen A0, flags D0, reserved A1): to the back with
// SDEPTH_TOBACK, else to the front. Screens have no families here, so
// SDEPTH_INFAMILY changes nothing more.
void IntuitionNatives::screen_depth(void* ctx, Machine& m) {
    const bool back = (m.cpu.d[0] & ndk::SDEPTH_TOBACK) != 0;
    of(ctx).ask_change(Intuition::Change{back ? Intuition::Change::Kind::ScreenToBack
                                              : Intuition::Change::Kind::ScreenToFront,
                                         m.cpu.a[0]});
}

// WBenchToFront() and WBenchToBack(): the Workbench screen to the front
// or the back; 0 when it is not open.
void IntuitionNatives::wbench_to(Intuition& in, Machine& m, Intuition::Change::Kind kind) {
    const u32 screen = in.default_screen_;
    const bool open = screen != 0 && in.has_screen(screen);
    if (open) {
        in.ask_change(Intuition::Change{kind, screen});
    }
    native::set_result(m, open ? 1 : 0);
}

void IntuitionNatives::wbench_to_front(void* ctx, Machine& m) {
    wbench_to(of(ctx), m, Intuition::Change::Kind::ScreenToFront);
}

void IntuitionNatives::wbench_to_back(void* ctx, Machine& m) {
    wbench_to(of(ctx), m, Intuition::Change::Kind::ScreenToBack);
}

void IntuitionNatives::move_window(void* ctx, Machine& m) {
    of(ctx).move_window_body(m.cpu.a[0], signed_word(m, 0), signed_word(m, 1));
}

void IntuitionNatives::size_window(void* ctx, Machine& m) {
    of(ctx).size_window_body(m.cpu.a[0], signed_word(m, 0), signed_word(m, 1));
}

void IntuitionNatives::change_window_box(void* ctx, Machine& m) {
    of(ctx).change_window_box_body(m.cpu.a[0], signed_word(m, 0), signed_word(m, 1),
                                   signed_word(m, 2), signed_word(m, 3));
}

void IntuitionNatives::add_gadget(void* ctx, Machine& m) {
    native::set_result(
        m, of(ctx).add_glist(m.cpu.a[0], m.cpu.a[1],
                             static_cast<i16>(m.cpu.d[0] & 0xFFFF), 1));
}

// As on an Amiga, the gadgets after the prop gadget are drawn too.
void IntuitionNatives::modify_prop(void* ctx, Machine& m) {
    of(ctx).new_modify_prop(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0] & 0xFFFF,
                            m.cpu.d[1] & 0xFFFF, m.cpu.d[2] & 0xFFFF, m.cpu.d[3] & 0xFFFF,
                            m.cpu.d[4] & 0xFFFF, -1);
}

void IntuitionNatives::off_gadget(void* ctx, Machine& m) {
    of(ctx).off_gadget_body(m.cpu.a[0], m.cpu.a[1]);
}

void IntuitionNatives::on_gadget(void* ctx, Machine& m) {
    of(ctx).on_gadget_body(m.cpu.a[0], m.cpu.a[1]);
}

namespace {

// A RastPort's pens and draw mode, put back at the end of drawing that uses
// others, so that a program's own drawing goes on in them.
class PenKeeper {
public:
    PenKeeper(Graphics& graphics, Bus& b, u32 rp)
        : graphics_(graphics),
          rp_(b.ok() ? rp : 0),
          front_(b.r8(rp + ndk::rp_FgPen)),
          back_(b.r8(rp + ndk::rp_BgPen)),
          mode_(b.r8(rp + ndk::rp_DrawMode)) {}
    ~PenKeeper() {
        if (rp_ != 0) {
            graphics_.set_pens(rp_, front_, back_, mode_);
        }
    }
    PenKeeper(const PenKeeper&) = delete;
    PenKeeper& operator=(const PenKeeper&) = delete;

private:
    Graphics& graphics_;
    u32 rp_;
    u32 front_;
    u32 back_;
    u32 mode_;
};

}

// The characters of an IntuiText's string, at most kItMaxChars.
u32 IntuitionNatives::read_itext(Bus& b, u32 it, u8* out) {
    const u32 text = it != 0 ? b.r32(it + kItText) : 0;
    const u32 chars = itext_chars(b, text);
    for (u32 i = 0; i < chars; ++i) {
        out[i] = static_cast<u8>(b.r8(text + i));
    }
    return b.ok() ? chars : 0;
}

// The font the IntuiText's ITextFont names when it is in memory, for
// the caller to close; 0 when it names none.
u32 IntuitionNatives::open_itext_font(Intuition& in, Bus& b, u32 it) {
    const u32 attr = it != 0 ? b.r32(it + kItTextFont) : 0;
    return attr != 0 && b.ok() ? in.graphics_->open_font(attr) : 0;
}

// IntuiTextLength: the width in pixels of the IntuiText at A0, in its
// own font or else, having no RastPort to ask, in the default font.
void IntuitionNatives::intui_text_length(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    Bus b(m);
    const u32 it = m.cpu.a[0];
    u8 buffer[kItMaxChars];
    const u32 chars = read_itext(b, it, buffer);
    const u32 own = open_itext_font(in, b, it);
    const u32 width = in.graphics_->text_width(
        own != 0 ? own : in.graphics_->default_font(), buffer, chars);
    in.graphics_->close_font(own);
    if (b.ok()) {
        native::set_result(m, width);
    }
}

// PrintIText(rp A0, itext A1, left D0, top D1): each IntuiText of the
// chain at its place from left, top, the top of its text at that line,
// in its own font and the styles its ITextFont asks for, or else in the
// RastPort's.
void IntuitionNatives::print_itext(void* ctx, Machine& m) {
    Bus b(m);
    const u32 rp = m.cpu.a[0];
    if (rp == 0) {
        return;
    }
    raster::TextStyle style;
    style.spacing = static_cast<i16>(b.r16(rp + ndk::rp_TxSpacing));
    style.algo = b.r8(rp + ndk::rp_AlgoStyle);
    itext_chain(of(ctx), b, rp, m.cpu.a[1], static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                static_cast<i16>(m.cpu.d[1] & 0xFFFF), style);
}

// style is that of the texts which name no font. One that names a font has
// the styles asked for there which the font does not have of its own drawn.
void IntuitionNatives::itext_chain(Intuition& in, Bus& b, u32 rp, u32 it, i32 left, i32 top,
                                   const raster::TextStyle& style) {
    if (rp == 0 || it == 0) {
        return;
    }
    const PenKeeper keeper(*in.graphics_, b, rp);
    for (ListLoop loop; it != 0 && !loop.met(it);) {
        u8 buffer[kItMaxChars];
        const u32 chars = read_itext(b, it, buffer);
        const i32 x = left + static_cast<i16>(b.r16(it + kItLeftEdge));
        const i32 y = top + static_cast<i16>(b.r16(it + kItTopEdge));
        const u32 front = b.r8(it + kItFrontPen);
        const u32 back = b.r8(it + kItBackPen);
        const u32 mode = b.r8(it + kItDrawMode);
        const u32 next = b.r32(it + kItNextText);
        if (!b.ok()) {
            return;
        }
        if (chars != 0) {
            const u32 own = open_itext_font(in, b, it);
            const u32 font = own != 0 ? own : b.r32(rp + ndk::rp_Font);
            const raster::TextStyle drawn =
                own != 0 ? in.graphics_->asked_style(b.r32(it + kItTextFont), own) : style;
            in.graphics_->set_pens(rp, front, back, mode);
            in.graphics_->move(rp, x, y + in.graphics_->font_metrics(font).baseline);
            in.graphics_->styled_text_in(rp, font, drawn, buffer, chars);
            in.graphics_->close_font(own);
        }
        it = next;
    }
}

// Request(requester A0, window A1): the requester shows in the window,
// whose own gadgets take no clicks until EndRequest or an end gadget.
void IntuitionNatives::request(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).begin_request(m.cpu.a[0], m.cpu.a[1]) ? 1 : 0);
}

void IntuitionNatives::end_request(void* ctx, Machine& m) {
    of(ctx).end_request(m.cpu.a[0], m.cpu.a[1]);
}

// SetPointer(window A0, sprite A1, height D0, width D1, x offset D2,
// y offset D3).
void IntuitionNatives::set_pointer(void* ctx, Machine& m) {
    of(ctx).set_window_pointer(m.cpu.a[0], m.cpu.a[1], static_cast<i16>(m.cpu.d[0]),
                               static_cast<i16>(m.cpu.d[1]), static_cast<i16>(m.cpu.d[2]),
                               static_cast<i16>(m.cpu.d[3]));
}

// ClearPointer(window A0).
void IntuitionNatives::clear_pointer(void* ctx, Machine& m) {
    of(ctx).clear_window_pointer(m.cpu.a[0]);
}

// SetWindowPointerA(window A0, tags A1).
void IntuitionNatives::set_window_pointer(void* ctx, Machine& m) {
    of(ctx).set_window_pointer_tags(m.cpu.a[0], m.cpu.a[1]);
}

// ActivateGadget: a string gadget becomes the one being edited.
void IntuitionNatives::activate_gadget(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).activate_string_body(m.cpu.a[0], m.cpu.a[1]) ? 1 : 0);
}

// ScrollWindowRaster(window A1, dx D0, dy D1, xmin D2, ymin D3, xmax D4,
// ymax D5): the box of the window's raster scrolls; what it uncovers
// takes pen 0 for the program to draw again.
void IntuitionNatives::scroll_window_raster(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    const Intuition::WindowRecord* rec = in.find_window_record(m.cpu.a[1]);
    if (rec == nullptr) {
        return;
    }
    const auto word = [&](u32 r) { return static_cast<i32>(static_cast<i16>(r & 0xFFFF)); };
    in.graphics_->scroll(rec->rp, word(m.cpu.d[0]), word(m.cpu.d[1]), word(m.cpu.d[2]),
                         word(m.cpu.d[3]), word(m.cpu.d[4]), word(m.cpu.d[5]));
}

// DoubleClick(seconds D0, micros D1, seconds D2, micros D3): whether
// the second click came within a second of the first, the Workbench's
// double-click time.
// DoubleClick: whether the two times lie no further apart than the
// double-click time of the current Preferences.
void IntuitionNatives::double_click(void* ctx, Machine& m) {
    const Intuition& in = of(ctx);
    constexpr u32 kDoubleClick = 20;  // struct timeval: seconds, micros
    u32 seconds = 0;
    u32 micros = 0;
    for (u32 i = 0; i < 4; ++i) {
        seconds = (seconds << 8) | in.prefs_[kDoubleClick + i];
        micros = (micros << 8) | in.prefs_[kDoubleClick + 4 + i];
    }
    const u64 limit =
        in.prefs_set_ ? static_cast<u64>(seconds) * 1000000 + micros : kDoubleClickUs;
    const u64 first = static_cast<u64>(m.cpu.d[0]) * 1000000 + m.cpu.d[1];
    const u64 second = static_cast<u64>(m.cpu.d[2]) * 1000000 + m.cpu.d[3];
    native::set_result(m, second >= first && second - first <= limit ? 1 : 0);
}

// CurrentTime(seconds A0, micros A1): the clock that stamps IntuiMessages.
void IntuitionNatives::current_time(void* ctx, Machine& m) {
    const Intuition& in = of(ctx);
    const u64 us = in.clock_ != nullptr ? in.clock_() : 0;
    Bus b(m);
    b.w32(m.cpu.a[0], static_cast<u32>(us / 1000000));
    b.w32(m.cpu.a[1], static_cast<u32>(us % 1000000));
}

// OnMenu and OffMenu(window A0, menuNumber D0): the whole menu when the
// number names no item, the item when it names no subitem.
void IntuitionNatives::set_menu_enabled(Machine& m, bool on) {
    Bus b(m);
    const u32 window = m.cpu.a[0];
    const u32 number = m.cpu.d[0] & 0xFFFF;
    if (window == 0 || (number & 0x1F) == 0x1F) {
        return;
    }
    auto nth = [&](u32 first, u32 next_at, u32 index) {
        u32 at = first;
        for (u32 i = 0; at != 0 && i < index && b.ok(); ++i) {
            at = b.r32(at + next_at);
        }
        return at;
    };
    auto set = [&](u32 at, u16 bit) {
        const u32 flags = b.r16(at);
        b.w16(at, on ? flags | bit : flags & ~u32{bit});
    };
    const u32 menu = nth(b.r32(window + kWdMenuStrip), 0, number & 0x1F);
    const u32 item_number = (number >> 5) & 0x3F;
    if (menu == 0 || !b.ok()) {
        return;
    }
    if (item_number == 0x3F) {
        set(menu + kMuFlags, kMenuEnabled);
        return;
    }
    u32 item = nth(b.r32(menu + kMuFirstItem), 0, item_number);
    const u32 sub_number = (number >> 11) & 0x1F;
    if (item != 0 && sub_number != 0x1F) {
        item = nth(b.r32(item + kMiSubItem), 0, sub_number);
    }
    if (item != 0 && b.ok()) {
        set(item + kMiFlags, kItemEnabled);
    }
}

// ReportMouse(flag D0, window A0).
void IntuitionNatives::report_mouse(void* ctx, Machine& m) {
    of(ctx).report_mouse_body(m.cpu.a[0], (m.cpu.d[0] & 0xFFFF) != 0);
}

// HelpControl(window A0, flags D0).
void IntuitionNatives::help_control(void* ctx, Machine& m) {
    of(ctx).help_control_body(m.cpu.a[0], m.cpu.d[0]);
}

// A colour field of struct Preferences.
void IntuitionNatives::put_pref_colour(u8* prefs, u32 at, u32 rgb) {
    const u32 value = rgb4_of(rgb);
    prefs[at] = static_cast<u8>(value >> 8);
    prefs[at + 1] = static_cast<u8>(value);
}

// The key repeat period and delay of struct Preferences, struct timevals.
constexpr u32 kPrefsKeyRptSpeed = 4;
constexpr u32 kPrefsKeyRptDelay = 12;

void put_pref_time(u8* prefs, u32 at, u64 us) {
    const u32 seconds = static_cast<u32>(us / 1000000);
    const u32 micros = static_cast<u32>(us % 1000000);
    for (u32 i = 0; i < 4; ++i) {
        prefs[at + i] = static_cast<u8>(seconds >> (24 - 8 * i));
        prefs[at + 4 + i] = static_cast<u8>(micros >> (24 - 8 * i));
    }
}

u64 pref_time(const u8* prefs, u32 at) {
    u32 seconds = 0;
    u32 micros = 0;
    for (u32 i = 0; i < 4; ++i) {
        seconds = seconds << 8 | prefs[at + i];
        micros = micros << 8 | prefs[at + 4 + i];
    }
    return static_cast<u64>(seconds) * 1000000 + micros;
}

// The default struct Preferences: topaz 8, the double-click and key repeat
// times, the default colours and where the screens' View stands; the rest stays 0 until SetPrefs gives more.
void IntuitionNatives::default_prefs(u8* prefs) {
    for (u32 i = 0; i < Intuition::kPrefsBytes; ++i) {
        prefs[i] = 0;
    }
    constexpr u32 kFontHeight = 0;
    constexpr u32 kDoubleClick = 20;  // struct timeval: seconds, micros
    constexpr u32 kViewInitX = 120;
    constexpr u32 kViewInitY = 122;
    prefs[kFontHeight] = 8;
    prefs[kViewInitX + 1] = kViewLordDx;
    prefs[kViewInitY + 1] = kViewLordDy;
    put_pref_time(prefs, kDoubleClick, kDoubleClickUs);
    put_pref_time(prefs, kPrefsKeyRptSpeed, InputDevice::kDefaultPeriodUs);
    put_pref_time(prefs, kPrefsKeyRptDelay, InputDevice::kDefaultThresholdUs);
    for (u32 i = 0; i < kPrefsPointerColours; ++i) {
        put_pref_colour(prefs, kPrefsColor17 + i * 2, kDefaultPointerShape.rgb[1 + i]);
    }
    for (u32 pen = 0; pen < kPrefsScreenColours; ++pen) {
        put_pref_colour(prefs, kPrefsColor0 + pen * 2, kBasePalette[pen]);
    }
}

// The current Preferences, the default ones until something changes them.
u8* IntuitionNatives::current_prefs(Intuition& in) {
    if (!in.prefs_set_) {
        default_prefs(in.prefs_);
        in.prefs_set_ = true;
    }
    return in.prefs_;
}

// The colours of the current Preferences follow those IPrefs sends.
void IntuitionNatives::follow_palette_prefs(Intuition& in) {
    u8* prefs = current_prefs(in);
    for (u32 i = 0; i < kPrefsPointerColours; ++i) {
        put_pref_colour(prefs, kPrefsColor17 + i * 2, in.pointer_shapes_[0].rgb[1 + i]);
    }
    for (u32 pen = 0; pen < kPrefsScreenColours; ++pen) {
        if (in.palette_prefs_set_[pen]) {
            put_pref_colour(prefs, kPrefsColor0 + pen * 2, in.palette_prefs_[pen]);
        }
    }
}

void IntuitionNatives::copy_prefs_out(Machine& m, const u8* prefs) {
    Bus b(m);
    const u32 to = m.cpu.a[0];
    const u32 size = m.cpu.d[0] < Intuition::kPrefsBytes ? m.cpu.d[0] : Intuition::kPrefsBytes;
    for (u32 i = 0; to != 0 && i < size && b.ok(); ++i) {
        b.w8(to + i, prefs[i]);
    }
    native::set_result(m, to);
}

// GetDefPrefs(prefs A0, size D0): the defaults into prefs.
void IntuitionNatives::get_def_prefs(void*, Machine& m) {
    u8 prefs[Intuition::kPrefsBytes];
    default_prefs(prefs);
    copy_prefs_out(m, prefs);
}

// GetPrefs(prefs A0, size D0): the preferences in use into prefs.
void IntuitionNatives::get_prefs(void* ctx, Machine& m) {
    copy_prefs_out(m, current_prefs(of(ctx)));
}

// SetPrefs(prefs A0, size D0, inform D1): keeps prefs for GetPrefs.
// The key repeat follows the times in it, unless they are 0. Nothing on the
// screen follows the rest yet. TODO: apply it.
void IntuitionNatives::set_prefs(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    Bus b(m);
    u8* prefs = current_prefs(in);
    const u32 from = m.cpu.a[0];
    const u32 size = m.cpu.d[0] < Intuition::kPrefsBytes ? m.cpu.d[0] : Intuition::kPrefsBytes;
    for (u32 i = 0; from != 0 && i < size && b.ok(); ++i) {
        prefs[i] = static_cast<u8>(b.r8(from + i));
    }
    const u64 delay = pref_time(prefs, kPrefsKeyRptDelay);
    const u64 period = pref_time(prefs, kPrefsKeyRptSpeed);
    if (in.key_repeat_hook_ != nullptr && delay != 0 && period != 0) {
        in.key_repeat_hook_(delay, period);
    }
    native::set_result(m, from);
}

// SetIPrefs(prefs A0, size D0, type D1), private to IPrefs: type 1 is
// the Workbench screen mode, type 2 the system and screen fonts, type 7 a
// pointer image, type 8 the palette and the pointer colours and type 9
// the two DrawInfo pen sets. Other types are preferences this does not use
// yet. 0 back, except for type 7, which answers who owns the image's
// BitMap.
void IntuitionNatives::set_iprefs(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    const u32 prefs = m.cpu.a[0];
    const u32 size = m.cpu.d[0];
    u32 result = 0;
    if (m.cpu.d[1] == 1) {
        in.store_screen_mode_prefs(prefs, size);
    } else if (m.cpu.d[1] == 2) {
        in.store_font_prefs(prefs, size);
    } else if (m.cpu.d[1] == 7) {
        result = in.store_pointer_prefs(prefs, size);
    } else if (m.cpu.d[1] == 8) {
        in.store_palette_prefs(prefs, size);
        follow_palette_prefs(in);
        if (in.default_screen_ != 0) {
            auto* rec = in.find_screen_record(in.default_screen_);
            if (rec != nullptr) {
                in.apply_palette_prefs(*rec);
            }
            in.update_chrome_palette(in.default_screen_);
            in.flush_palette();
            in.publish_pens();
        }
    } else if (m.cpu.d[1] == 9) {
        in.store_pen_prefs(prefs, size);
    }
    native::set_result(m, result);
}

// PubScreenStatus(screen A0, flags D0): makes the public screen private
// or public again; bit 0 of D0 on success, clear for another screen and
// for one that visitors or windows keep public.
void IntuitionNatives::pub_screen_status(void* ctx, Machine& m) {
    Intuition& g = of(ctx);
    LockSet list(*g.exec_);
    list.add(g.pub_list_lock_);
    if (!list.obtain()) {
        return;
    }
    const u32 screen = m.cpu.a[0];
    const bool make_private = (m.cpu.d[0] & PSNF_PRIVATE) != 0;
    Intuition::ScreenRecord* rec =
        screen == g.public_screen() ? g.find_screen_record(screen) : nullptr;
    if (rec == nullptr || (make_private && !rec->pub_private &&
                           (g.visitors(screen) != 0 || g.has_windows(screen)))) {
        native::set_result(m, 0);
        return;
    }
    rec->pub_private = make_private;
    g.visits_changed(screen);
    native::set_result(m, 1);
}

// InitRequester: clears the struct Requester at A0.
void IntuitionNatives::init_requester(void*, Machine& m) {
    Bus b(m);
    constexpr u32 kRequesterBytes = 112;
    for (u32 i = 0; m.cpu.a[0] != 0 && i < kRequesterBytes && b.ok(); ++i) {
        b.w8(m.cpu.a[0] + i, 0);
    }
}

// DrawBorder(rp A0, border A1, left D0, top D1): each Border of the
// chain as lines through its points from left, top. The RastPort's pen stays
// where it was.
void IntuitionNatives::draw_border(void* ctx, Machine& m) {
    Bus b(m);
    border_chain(of(ctx), b, m.cpu.a[0], m.cpu.a[1], static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                 static_cast<i16>(m.cpu.d[1] & 0xFFFF));
}

void IntuitionNatives::border_chain(Intuition& in, Bus& b, u32 rp, u32 border, i32 left, i32 top) {
    if (rp == 0 || border == 0) {
        return;
    }
    const PenKeeper keeper(*in.graphics_, b, rp);
    const u32 old_x = b.r16(rp + ndk::rp_cp_x);
    const u32 old_y = b.r16(rp + ndk::rp_cp_y);
    for (ListLoop loop; border != 0 && !loop.met(border);) {
        const i32 x = left + static_cast<i16>(b.r16(border));
        const i32 y = top + static_cast<i16>(b.r16(border + 2));
        const u32 front = b.r8(border + 4);
        const u32 back = b.r8(border + 5);
        const u32 mode = b.r8(border + 6);
        const u32 count = b.r8(border + 7);
        const u32 points = b.r32(border + 8);
        const u32 next = b.r32(border + 12);
        if (!b.ok()) {
            return;
        }
        in.graphics_->set_pens(rp, front, back, mode);
        for (u32 i = 0; i < count && points != 0; ++i) {
            const i32 px = x + static_cast<i16>(b.r16(points + i * 4));
            const i32 py = y + static_cast<i16>(b.r16(points + i * 4 + 2));
            if (!b.ok()) {
                return;
            }
            if (i == 0) {
                in.graphics_->move(rp, px, py);
                // A single point is drawn as one.
                if (count == 1) {
                    in.graphics_->draw_line(rp, px, py);
                }
            } else {
                in.graphics_->draw_line(rp, px, py);
            }
        }
        border = next;
    }
    b.w16(rp + ndk::rp_cp_x, old_x);
    b.w16(rp + ndk::rp_cp_y, old_y);
}

// BOOPSI. A GadgetInfo goes with a method sent to a gadget of a window.
void IntuitionNatives::new_object(void* ctx, Machine& m) {
    native::set_result(m,
                       of(ctx).boopsi_.new_object_body(m.cpu.a[0], m.cpu.a[1], m.cpu.a[2]));
}

void IntuitionNatives::dispose_object(void* ctx, Machine& m) {
    of(ctx).boopsi_.dispose_object_body(m.cpu.a[0]);
}

void IntuitionNatives::set_attrs(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).boopsi_.set_attrs_body(m.cpu.a[0], m.cpu.a[1], 0));
}

void IntuitionNatives::get_attr(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).boopsi_.get_attr_body(m.cpu.d[0], m.cpu.a[0], m.cpu.a[1]));
}

void IntuitionNatives::set_gadget_attrs(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    const u32 info = m.cpu.a[1] != 0 ? in.make_gadget_info(m.cpu.a[1]) : 0;
    const u32 result = in.boopsi_.set_attrs_body(m.cpu.a[0], m.cpu.a[3], info);
    in.free_gadget_info(info);
    native::set_result(m, result);
}

void IntuitionNatives::next_object(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).boopsi_.next_object_body(m.cpu.a[0]));
}

void IntuitionNatives::make_class(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).boopsi_.make_class_body(
                              m.cpu.a[0], m.cpu.a[1], m.cpu.a[2], m.cpu.d[0], m.cpu.d[1]));
}

void IntuitionNatives::add_class(void* ctx, Machine& m) {
    of(ctx).boopsi_.add_class_body(m.cpu.a[0]);
}

void IntuitionNatives::remove_class(void* ctx, Machine& m) {
    of(ctx).boopsi_.remove_class_body(m.cpu.a[0]);
}

void IntuitionNatives::free_class(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).boopsi_.free_class_body(m.cpu.a[0]) ? 1 : 0);
}

// The GadgetInfo goes where the method has it: after the MethodID for
// every method but ndk::OM_NEW, ndk::OM_SET, ndk::OM_NOTIFY and
// ndk::OM_UPDATE, which take it after their tag list.
void IntuitionNatives::do_gadget_method(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    Bus b(m);
    const u32 msg = m.cpu.a[3];
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return;
    }
    const u32 info = m.cpu.a[1] != 0 ? in.make_gadget_info(m.cpu.a[1]) : 0;
    if (method == ndk::OM_NEW || method == ndk::OM_SET || method == ndk::OM_NOTIFY ||
        method == ndk::OM_UPDATE) {
        b.w32(msg + 8, info);
    } else {
        b.w32(msg + 4, info);
    }
    const u32 result = b.ok() ? in.boopsi_.do_method(m.cpu.a[0], msg) : 0;
    in.free_gadget_info(info);
    native::set_result(m, result);
}

// ObtainGIRPort(ginfo A0): the RastPort a custom gadget draws through,
// the GadgetInfo's, with the window's layer locked until ReleaseGIRPort;
// 0 for none, or when the window went while the caller waited.
void IntuitionNatives::obtain_gi_rport(void* ctx, Machine& m) {
    Exec& exec = *of(ctx).exec_;
    Bus b(m);
    const u32 info = m.cpu.a[0];
    const u32 rp = info != 0 ? b.r32(info + ndk::gi_RastPort) : 0;
    const u32 layer = rp != 0 ? b.r32(rp + ndk::rp_Layer) : 0;
    if (!b.ok()) {
        return;
    }
    if (layer != 0 && exec.lockable(layer + ndk::ly_Lock) &&
        !exec.obtain_semaphore(layer + ndk::ly_Lock, false)) {
        native::set_result(m, 0);
        return;
    }
    native::set_result(m, rp);
}

// ReleaseGIRPort(rp A0).
void IntuitionNatives::release_gi_rport(void* ctx, Machine& m) {
    Bus b(m);
    const u32 rp = m.cpu.a[0];
    const u32 layer = rp != 0 ? b.r32(rp + ndk::rp_Layer) : 0;
    if (b.ok() && layer != 0) {
        of(ctx).exec_->release_semaphore(layer + ndk::ly_Lock);
    }
}

// The pointer relative to the gadget's box, as two WORDs at A2.
void IntuitionNatives::gadget_mouse(void* ctx, Machine& m) {
    Intuition& in = of(ctx);
    Bus b(m);
    const u32 gadget = m.cpu.a[0];
    const u32 window = m.cpu.a[1] != 0 ? b.r32(m.cpu.a[1] + ndk::gi_Window) : 0;
    const WindowView w = load_window(b, window);
    if (!w.ok) {
        return;
    }
    const Rect box = resolve_gadget_box(b, w, gadget);
    const Intuition::WindowRecord* wrec = in.find_window_record(window);
    const Intuition::ScreenPoint at =
        in.pointer_on(wrec != nullptr ? wrec->screen : in.input_screen_);
    b.w16(m.cpu.a[2], static_cast<u32>(at.x - w.left - box.x0));
    b.w16(m.cpu.a[2] + 2, static_cast<u32>(at.y - w.top - box.y0));
}

void IntuitionNatives::refresh_gadgets(void* ctx, Machine& m) {
    of(ctx).refresh_glist(m.cpu.a[0], m.cpu.a[1], -1);
}

void IntuitionNatives::remove_gadget(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).remove_glist(m.cpu.a[0], m.cpu.a[1], 1));
}

// The offsets are WORDs: only the low half of D0 and D1 counts.
void IntuitionNatives::draw_image(void* ctx, Machine& m) {
    of(ctx).draw_image_body(m.cpu.a[0], m.cpu.a[1], static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                            static_cast<i16>(m.cpu.d[1] & 0xFFFF));
}

void IntuitionNatives::erase_image(void* ctx, Machine& m) {
    of(ctx).erase_image_body(m.cpu.a[0], m.cpu.a[1], static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                             static_cast<i16>(m.cpu.d[1] & 0xFFFF));
}

void IntuitionNatives::draw_image_state(void* ctx, Machine& m) {
    of(ctx).draw_image_state_body(m.cpu.a[0], m.cpu.a[1],
                                  static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                                  static_cast<i16>(m.cpu.d[1] & 0xFFFF), m.cpu.d[2],
                                  m.cpu.a[2]);
}

void IntuitionNatives::refresh_glist(void* ctx, Machine& m) {
    of(ctx).refresh_glist_body(m.cpu.a[0], m.cpu.a[1],
                               static_cast<i16>(m.cpu.d[0] & 0xFFFF));
}

void IntuitionNatives::add_glist(void* ctx, Machine& m) {
    native::set_result(
        m, of(ctx).add_glist_body(m.cpu.a[0], m.cpu.a[1],
                                  static_cast<i16>(m.cpu.d[0] & 0xFFFF),
                                  static_cast<i16>(m.cpu.d[1] & 0xFFFF)));
}

void IntuitionNatives::remove_glist(void* ctx, Machine& m) {
    native::set_result(
        m, of(ctx).remove_glist_body(m.cpu.a[0], m.cpu.a[1],
                                     static_cast<i16>(m.cpu.d[0] & 0xFFFF)));
}

// QueryOverscan(displayID A0, rect A1, oScanType D0): the overscan
// rectangle of the mode, a default-monitor mode's of the machine's
// standard, 0,0,w-1,h-1 for every overscan type, as GetDisplayInfoData
// gives it. FALSE for an unknown mode.
void IntuitionNatives::query_overscan(void*, Machine& m) {
    const u32 rect = m.cpu.a[1];
    const display_modes::Mode* mode = display_modes::find(on_this_machine(m.cpu.a[0]));
    if (mode == nullptr || rect == 0) {
        native::set_result(m, 0);
        return;
    }
    Bus b(m);
    b.w16(rect + 0, 0);
    b.w16(rect + 2, 0);
    b.w16(rect + 4, static_cast<u32>(mode->width) - 1);
    b.w16(rect + 6, static_cast<u32>(mode->height) - 1);
    native::set_result(m, b.ok() ? 1 : 0);
}

void IntuitionNatives::new_modify_prop(void* ctx, Machine& m) {
    of(ctx).new_modify_prop_body(m.cpu.a[0], m.cpu.a[1], m.cpu.d[0] & 0xFFFF,
                                 m.cpu.d[1] & 0xFFFF, m.cpu.d[2] & 0xFFFF,
                                 m.cpu.d[3] & 0xFFFF, m.cpu.d[4] & 0xFFFF,
                                 static_cast<i16>(m.cpu.d[5] & 0xFFFF));
}

}
