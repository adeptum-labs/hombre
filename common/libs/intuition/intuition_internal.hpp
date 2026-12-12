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

#pragma once

#include "intuition.hpp"

#include "../chrome_palette.hpp"

#include <algorithm>
#include <utility>

// What the parts of intuition.library share: the helpers more than one of
// them uses, and the natives behind its vectors.

namespace hombre {

using m68k::Machine;
using native::Bus;
using i16 = __INT16_TYPE__;

namespace intuition_detail {

// struct Screen's sc_NextScreen, the pointer before sc_FirstWindow.
inline constexpr u32 kScNextScreen = 0;
inline constexpr u32 kWBENCHSCREEN = 1;
inline constexpr u32 kMaxTitleChars = 255;

// Pens 0..3 have the colours the 3.1 Palette editor has without a prefs file;
// pens 4..7 have the colours eight-colour icons are drawn for.
inline constexpr u32 kBasePalette[8] = {
    0xAAAAAA, 0x000000, 0xFFFFFF, 0x6688BB, 0x7A7E86, 0xC9CDD4, 0xAA907C, 0xFFA997,
};
inline constexpr u32 kCubeLevels[6] = {0x00, 0x33, 0x66, 0x99, 0xCC, 0xFF};
// The pen whose colour the first of the top four pens takes.
inline constexpr u32 kTopPenSource = 4;
// The planes Intuition's own complement highlights turn over: the two of a
// four-colour image.
inline constexpr u32 kHighlightPlanes = 3;
// The colours the 3.1 Palette editor has for pens 4..7, which no icon is
// drawn for.
inline constexpr u32 kEditorUpperColours[chrome::kTopPens] = {0xEE4444, 0x55DD55, 0x0044DD, 0xEE9900};

// The Window fields a draw or a free needs.
struct WindowView {
    u32 window = 0;
    u32 screen = 0;
    u32 rp = 0;
    i32 left = 0;
    i32 top = 0;
    i32 width = 0;
    i32 height = 0;
    u32 flags = 0;
    u32 title = 0;
    u32 border_left = 0;
    u32 border_top = 0;
    u32 border_right = 0;
    u32 border_bottom = 0;
    u32 first_gadget = 0;
    bool ok = false;
};

inline WindowView load_window(Bus& b, u32 window) {
    WindowView w;
    if (window == 0) {
        return w;
    }
    w.window = window;
    w.left = static_cast<i16>(b.r16(window + ndk::wd_LeftEdge));
    w.top = static_cast<i16>(b.r16(window + ndk::wd_TopEdge));
    w.width = b.r16(window + ndk::wd_Width);
    w.height = b.r16(window + ndk::wd_Height);
    w.flags = b.r32(window + ndk::wd_Flags);
    w.title = b.r32(window + ndk::wd_Title);
    w.screen = b.r32(window + ndk::wd_WScreen);
    // A GimmeZeroZero window's frame and gadgets are drawn through the
    // RastPort of its borders; any other's through its own.
    const u32 border_rp = b.r32(window + ndk::wd_BorderRPort);
    w.rp = border_rp != 0 ? border_rp : b.r32(window + ndk::wd_RPort);
    w.border_left = b.r8(window + ndk::wd_BorderLeft);
    w.border_top = b.r8(window + ndk::wd_BorderTop);
    w.border_right = b.r8(window + ndk::wd_BorderRight);
    w.border_bottom = b.r8(window + ndk::wd_BorderBottom);
    w.first_gadget = b.r32(window + ndk::wd_FirstGadget);
    w.ok = b.ok();
    return w;
}

inline Rect resolve_gadget_box(Bus& b, const WindowView& w, u32 gadget) {
    i32 x = static_cast<i16>(b.r16(gadget + ndk::gg_LeftEdge));
    i32 y = static_cast<i16>(b.r16(gadget + ndk::gg_TopEdge));
    i32 gw = static_cast<i16>(b.r16(gadget + ndk::gg_Width));
    i32 gh = static_cast<i16>(b.r16(gadget + ndk::gg_Height));
    const u32 flags = b.r16(gadget + ndk::gg_Flags);
    if (!b.ok()) {
        return Rect{0, 0, -1, -1};
    }
    if ((flags & ndk::GFLG_RELRIGHT) != 0) {
        x += w.width - 1;
    }
    if ((flags & ndk::GFLG_RELBOTTOM) != 0) {
        y += w.height - 1;
    }
    if ((flags & ndk::GFLG_RELWIDTH) != 0) {
        gw += w.width;
    }
    if ((flags & ndk::GFLG_RELHEIGHT) != 0) {
        gh += w.height;
    }
    if (gw <= 0 || gh <= 0) {
        return Rect{0, 0, -1, -1};
    }
    return Rect{x, y, x + gw - 1, y + gh - 1};
}

}

// struct DrawInfo (intuition/screens.h) and the 3.1 default pens:
// DETAILPEN, BLOCKPEN, TEXTPEN, SHINEPEN, SHADOWPEN, FILLPEN, FILLTEXTPEN,
// BACKGROUNDPEN, HIGHLIGHTTEXTPEN, BARDETAILPEN, BARBLOCKPEN, BARTRIMPEN.
inline constexpr u32 kDriVersion = 0;
inline constexpr u32 kDriNumPens = 2;
inline constexpr u32 kDriPens = 4;
inline constexpr u32 kDriFont = 8;
inline constexpr u32 kDriDepth = 12;
inline constexpr u32 kDriResolutionX = 14;
inline constexpr u32 kDriResolutionY = 16;
inline constexpr u32 kDriFlags = 18;
// Window.MenuStrip and the fields of Menu, MenuItem and IntuiText menu
// strips carry.
inline constexpr u32 kWdMenuStrip = 28;
inline constexpr u32 kMuNextMenu = 0;
inline constexpr u32 kMuLeftEdge = 4;
inline constexpr u32 kMuWidth = 8;
inline constexpr u32 kMuFlags = 12;
inline constexpr u16 kMenuEnabled = 0x0001;
inline constexpr u16 kItemEnabled = 0x0010;
inline constexpr u32 kMuMenuName = 14;
inline constexpr u32 kMuFirstItem = 18;
inline constexpr u32 kMiNextItem = 0;
inline constexpr u32 kMiLeftEdge = 4;
inline constexpr u32 kMiTopEdge = 6;
inline constexpr u32 kMiWidth = 8;
inline constexpr u32 kMiHeight = 10;
inline constexpr u32 kMiFlags = 12;
inline constexpr u32 kMiMutualExclude = 14;
inline constexpr u32 kMiItemFill = 18;
inline constexpr u32 kMiCommand = 26;
inline constexpr u32 kMiSubItem = 28;
inline constexpr u32 kMiNextSelect = 32;
inline constexpr u32 kItLeftEdge = 4;
inline constexpr u32 kItTopEdge = 6;
inline constexpr u32 kItTextFont = 8;
inline constexpr u32 kItText = 12;
inline constexpr u32 kItNextText = 16;
inline constexpr u32 kItMaxChars = 255;
inline constexpr u16 kMenuNull = 0xFFFF;
inline constexpr u32 kIdcmpMenuPick = 0x00000100;
inline constexpr u32 kDriNewLook = 1;
inline constexpr u32 kDriPenCount = chrome::kDrawInfoPens;
inline constexpr u16 kDefaultDriPens[kDriPenCount] = {0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1};
inline constexpr u32 kDriBackgroundPen = 7;  // BACKGROUNDPEN in that order
inline constexpr u32 kDrawInfoPensAt = 52;
inline constexpr u32 kDrawInfoBytes = kDrawInfoPensAt + (kDriPenCount + 1) * 2;

namespace intuition_detail {

// The characters of the IntuiText string at text, up to its NUL.
inline u32 itext_chars(Bus& b, u32 text) {
    u32 n = 0;
    while (text != 0 && n < kItMaxChars && b.r8(text + n) != 0 && b.ok()) {
        ++n;
    }
    return n;
}

// LockPubScreenList's List and its one PubScreenNode.
inline constexpr u32 kPubListBytes = 14;
inline constexpr u32 kPubNodeBytes = 30;
inline constexpr u32 psn_Screen = 14;
inline constexpr u32 psn_Flags = 18;
inline constexpr u32 psn_VisitorCount = 22;
inline constexpr u32 PSNF_PRIVATE = 1;

}

struct IntuitionNatives {
    static Intuition& of(void* ctx) { return *static_cast<Intuition*>(ctx); }

    static void close_screen(void* ctx, Machine& m);
    static void alloc_screen_buffer(void* ctx, Machine& m);
    static void free_screen_buffer(void* ctx, Machine& m);
    static void change_screen_buffer(void* ctx, Machine& m);
    static void open_screen(void* ctx, Machine& m);
    static void screen_to_back(void* ctx, Machine& m);
    static void screen_to_front(void* ctx, Machine& m);
    static void lock_i_base(void* ctx, Machine& m);
    static void unlock_i_base(void* ctx, Machine&);
    static bool is_default_pub_name(Bus& b, u32 name);
    static void lock_pub_screen(void* ctx, Machine& m);
    static void unlock_pub_screen(void* ctx, Machine& m);
    static void lock_pub_screen_list(void* ctx, Machine& m);
    static void unlock_pub_screen_list(void* ctx, Machine&);
    static void get_screen_draw_info(void* ctx, Machine& m);

    static void free_screen_draw_info(void*, Machine&) {}

    static void set_menu_strip(void* ctx, Machine& m);
    static void clear_menu_strip(void* ctx, Machine& m);
    static void item_address(void*, Machine& m);

    // BeginRefresh(window A0) and EndRefresh(window A0, complete D0).
    // Windows keep their own bitmaps, so there is no damage to repair; the
    // two hold the window's layers between them, as AmigaOS does.
    static void begin_refresh(void* ctx, Machine& m) { of(ctx).begin_refresh(m.cpu.a[0]); }

    static void end_refresh(void* ctx, Machine& m) { of(ctx).end_refresh(m.cpu.a[0]); }

    static void get_default_pub_screen(void*, Machine& m);

    // SetDefaultPubScreen(name A0): "Workbench" is the one public screen,
    // so it stays the default; a name no public screen has changes
    // nothing either, as on an Amiga.
    static void set_default_pub_screen(void*, Machine&) {}

    static void get_screen_data(void* ctx, Machine& m);
    static void open_screen_tag_list(void* ctx, Machine& m);

    static void close_window(void* ctx, Machine& m) { of(ctx).close_window_body(m.cpu.a[0]); }

    static void close_workbench(void* ctx, Machine& m);
    static void open_workbench(void* ctx, Machine& m);
    static void free_sys_request(void* ctx, Machine& m);

    // struct Remember (intuition/intuition.h): the next node, the size of
    // the block and the block AllocRemember got for it.
    static constexpr u32 rm_NextRemember = 0;

    static constexpr u32 rm_RememberSize = 4;

    static constexpr u32 rm_Memory = 8;

    static constexpr u32 kRememberBytes = 12;

    static constexpr u32 kMaxRemembered = 1u << 20;

    static void alloc_remember(void* ctx, Machine& m);
    static void free_remember(void* ctx, Machine& m);
    static void easy_request_args(void* ctx, Machine& m);
    static void build_easy_request_args(void* ctx, Machine& m);
    static void auto_request(void* ctx, Machine& m);
    static void sys_req_handler(void* ctx, Machine& m);
    static void modify_idcmp(void* ctx, Machine& m);
    static void open_window(void* ctx, Machine& m);
    static void open_window_tag_list(void* ctx, Machine& m);
    static void set_window_titles(void* ctx, Machine& m);
    static void refresh_window_frame(void* ctx, Machine& m);
    static void make_screen(void* ctx, Machine& m);
    static void rethink_display(void* ctx, Machine& m);
    static void activate_window(void* ctx, Machine& m);

    // DisplayBeep(screen A0): there is no flash or sound to give, and the
    // call only asks for attention, so it does nothing.
    static void display_beep(void*, Machine&) {}

    static void window_to_back(void* ctx, Machine& m);
    static void window_to_front(void* ctx, Machine& m);
    static void window_limits(void* ctx, Machine& m);
    static i32 signed_word(const Machine& m, u32 reg);
    static void move_screen(void* ctx, Machine& m);
    static void screen_position(void* ctx, Machine& m);
    static void screen_depth(void* ctx, Machine& m);
    static void wbench_to(Intuition& in, Machine& m, Intuition::Change::Kind kind);
    static void wbench_to_front(void* ctx, Machine& m);
    static void wbench_to_back(void* ctx, Machine& m);
    static void move_window(void* ctx, Machine& m);
    static void size_window(void* ctx, Machine& m);
    static void change_window_box(void* ctx, Machine& m);

    static void zip_window(void* ctx, Machine& m) { of(ctx).zip_window_body(m.cpu.a[0]); }

    static void add_gadget(void* ctx, Machine& m);
    static void modify_prop(void* ctx, Machine& m);
    static void off_gadget(void* ctx, Machine& m);
    static void on_gadget(void* ctx, Machine& m);

    // struct IntuiText: its pens, draw mode, place, font, text and the next
    // one of the chain. Text is in the topaz font, 8 pixels to a character.
    static constexpr u32 kItFrontPen = 0;

    static constexpr u32 kItBackPen = 1;

    static constexpr u32 kItDrawMode = 2;

    static constexpr u32 kItLeftEdge = 4;

    static constexpr u32 kItTopEdge = 6;

    static constexpr u32 kItChain = 64;

    static u32 read_itext(Bus& b, u32 it, u8* out);
    static u32 open_itext_font(Intuition& in, Bus& b, u32 it);
    static void intui_text_length(void* ctx, Machine& m);
    static void print_itext(void* ctx, Machine& m);
    static void itext_chain(Intuition& in, Bus& b, u32 rp, u32 it, i32 left, i32 top);
    static void request(void* ctx, Machine& m);
    static void end_request(void* ctx, Machine& m);

    // SetWindowPointerA: a pointer of a BitMap, a busy one included, is
    // not shown; the screen's stays.
    static void keep_pointer(void*, Machine&) {}

    static void set_pointer(void* ctx, Machine& m);
    static void clear_pointer(void* ctx, Machine& m);
    static void activate_gadget(void* ctx, Machine& m);
    static void scroll_window_raster(void* ctx, Machine& m);
    static void double_click(void* ctx, Machine& m);
    static void current_time(void* ctx, Machine& m);
    static void set_menu_enabled(Machine& m, bool on);

    static void on_menu(void*, Machine& m) { set_menu_enabled(m, true); }

    static void off_menu(void*, Machine& m) { set_menu_enabled(m, false); }

    static void report_mouse(void* ctx, Machine& m);
    static void put_pref_colour(u8* prefs, u32 at, u32 rgb);

    // The colours of struct Preferences: color17..color19 of the pointer and
    // color0..color3 of the screen.
    static constexpr u32 kPrefsColor17 = 102;

    static constexpr u32 kPrefsColor0 = 110;

    static constexpr u32 kPrefsPointerColours = 3;

    static constexpr u32 kPrefsScreenColours = 4;

    static void default_prefs(u8* prefs);
    static u8* current_prefs(Intuition& in);
    static void follow_palette_prefs(Intuition& in);
    static void copy_prefs_out(Machine& m, const u8* prefs);
    static void get_def_prefs(void*, Machine& m);
    static void get_prefs(void* ctx, Machine& m);
    static void set_prefs(void* ctx, Machine& m);
    static void set_iprefs(void* ctx, Machine& m);
    static void pub_screen_status(void* ctx, Machine& m);
    static void init_requester(void*, Machine& m);
    static void draw_border(void* ctx, Machine& m);
    static void border_chain(Intuition& in, Bus& b, u32 rp, u32 border, i32 left, i32 top);
    static void new_object(void* ctx, Machine& m);
    static void dispose_object(void* ctx, Machine& m);
    static void set_attrs(void* ctx, Machine& m);
    static void get_attr(void* ctx, Machine& m);
    static void set_gadget_attrs(void* ctx, Machine& m);
    static void next_object(void* ctx, Machine& m);
    static void make_class(void* ctx, Machine& m);
    static void add_class(void* ctx, Machine& m);
    static void remove_class(void* ctx, Machine& m);
    static void free_class(void* ctx, Machine& m);
    static void do_gadget_method(void* ctx, Machine& m);
    static void obtain_gi_rport(void* ctx, Machine& m);
    static void release_gi_rport(void* ctx, Machine& m);
    static void gadget_mouse(void* ctx, Machine& m);
    static void refresh_gadgets(void* ctx, Machine& m);
    static void remove_gadget(void* ctx, Machine& m);
    static void draw_image(void* ctx, Machine& m);
    static void erase_image(void* ctx, Machine& m);
    static void draw_image_state(void* ctx, Machine& m);
    static void refresh_glist(void* ctx, Machine& m);
    static void add_glist(void* ctx, Machine& m);
    static void remove_glist(void* ctx, Machine& m);
    static void query_overscan(void*, Machine& m);
    static void new_modify_prop(void* ctx, Machine& m);
};

}
