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

#include "../../hardware/video_timing.hpp"
#include "../../latin1.hpp"
#include "../chrome/chrome.hpp"
#include "../chrome/sysimage.hpp"
#include "../chrome_palette.hpp"
#include "../display_modes.hpp"
#include "../exec/exec.hpp"
#include "../graphics/graphics.hpp"
#include "../raster.hpp"
#include "../raster_text.hpp"
#include "../tags.hpp"
#include "../utility/utility.hpp"

#include <algorithm>
#include <utility>

// What the parts of intuition.library share: the helpers more than one of
// them uses, and the natives behind its vectors.

namespace hombre {

using m68k::Machine;
using native::Bus;
using i16 = __INT16_TYPE__;

namespace intuition_detail {

// The pixels of screens and windows, and what a window hides, come cleared
// from the top of their memory. Hombre's displays take far more chip
// memory than an Amiga's did, and from the top they leave its low part
// free, as a program written for a 512K machine expects when it writes
// to fixed addresses there.
inline constexpr u32 kDisplayMemory = ndk::MEMF_CLEAR | ndk::MEMF_REVERSE;

// The pixels of a screen go back where they came from: the video memory
// window, or exec.
inline void free_display_pixels(Exec& exec, Graphics& graphics, u32 address, u32 bytes) {
    if (!graphics.free_video_memory(address)) {
        exec.free_mem(address, bytes);
    }
}

// struct InputEvent (devices/inputevent.h) and the mouse codes a custom
// gadget gets.
inline constexpr u32 ie_Class = 4;
inline constexpr u32 ie_Code = 6;
inline constexpr u32 ie_Qualifier = 8;
inline constexpr u32 ie_TimeStamp = 14;
inline constexpr u32 IECLASS_RAWKEY = 1;
inline constexpr u32 IECLASS_RAWMOUSE = 2;
inline constexpr u32 IECODE_NOBUTTON = 0xFF;
inline constexpr u32 IECLASS_TIMER = 6;
inline constexpr u32 IECLASS_GADGETDOWN = 7;
inline constexpr u32 IECLASS_GADGETUP = 8;
inline constexpr u32 IECLASS_REQUESTER = 9;
inline constexpr u32 IECLASS_MENULIST = 10;
inline constexpr u32 IECLASS_CLOSEWINDOW = 11;
inline constexpr u32 IECLASS_SIZEWINDOW = 12;
inline constexpr u32 IECLASS_REFRESHWINDOW = 13;
inline constexpr u32 IECLASS_ACTIVEWINDOW = 17;
inline constexpr u32 IECLASS_INACTIVEWINDOW = 18;
inline constexpr u32 IECLASS_CHANGEWINDOW = 21;
inline constexpr u32 IECODE_REQSET = 1;
inline constexpr u32 IECODE_REQCLEAR = 0;
inline constexpr u32 IECODE_LBUTTON = 0x68;
inline constexpr u32 IECODE_RBUTTON = 0x69;
inline constexpr u32 IECODE_UP_PREFIX = 0x80;
inline constexpr u32 IEQUALIFIER_LEFTBUTTON = 0x4000;
inline constexpr u16 IEQUALIFIER_RCOMMAND = 0x0080;
inline constexpr u16 IEQUALIFIER_REPEAT = 0x0200;
inline constexpr u32 kIdcmpReqSet = 0x00000080;
inline constexpr u32 kIdcmpMenuPick = 0x00000100;
inline constexpr u32 kIdcmpReqClear = 0x00001000;
// The IDCMP classes that bring a window its keys.
inline constexpr u32 kKeyClasses = ndk::IDCMP_RAWKEY | ndk::IDCMP_VANILLAKEY;

// The instance data of fillrectclass: its area pattern, pattern size and
// draw mode.
inline constexpr u32 kFillRectClassBytes = 8;

// The instance data of frbuttonclass: its label's place inside it and the
// DrawInfo its tags gave.
inline constexpr u32 kFrButtonClassBytes = 8;

// The instance data of propgclass, laid out with the class.
inline constexpr u32 kPropClassBytes = 44;

// The instance data of strgclass, laid out with the class.
inline constexpr u32 kStrgClassBytes = 92;

inline u32 pack_point(i32 x, i32 y) {
    return (static_cast<u32>(x) << 16) | (static_cast<u32>(y) & 0xFFFF);
}

// The IntuitionBase past the Library node: ViewLord (a View, 18 bytes),
// ActiveWindow, ActiveScreen, FirstScreen, Flags, MouseY, MouseX, Seconds
// and Micros.
inline constexpr u32 kViewLordAt = 34;
// Where the screens' View stands, as InitView places one.
inline constexpr u32 kViewLordDx = 0x81;
inline constexpr u32 kViewLordDy = 0x2C;
inline constexpr u32 kMouseYAt = 68;
inline constexpr u32 kMouseXAt = 70;

// A screen's own TextAttr, with the name of its font after it.
inline constexpr u32 kScreenFontNameBytes = 64;

// struct Screen's sc_NextScreen, the pointer before sc_FirstWindow.
inline constexpr u32 kMaxTitleChars = 255;

// struct Image (intuition/intuition.h), as .info files and DrawImage lay it
// out.
namespace image {
inline constexpr u32 LeftEdge = 0;
inline constexpr u32 TopEdge = 2;
inline constexpr u32 Width = 4;
inline constexpr u32 Height = 6;
inline constexpr u32 Depth = 8;
inline constexpr u32 ImageData = 10;
inline constexpr u32 PlanePick = 14;
inline constexpr u32 PlaneOnOff = 15;
inline constexpr u32 NextImage = 16;
}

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

// The colour pen has on a screen of depth planes unless a program changes it:
// the base palette, then the colour cube, and from where the screen's chrome
// pens start the colour of the chrome pen each holds.
inline u32 default_palette_rgb24(u32 pen, u32 depth) {
    const u32 chrome_pen = chrome::logical_pen(pen, depth);
    if (chrome_pen == 0) {
        if (pen < 8) {
            return kBasePalette[pen];
        }
        const u32 idx = pen - 8;
        const u32 r = idx / 36;
        const u32 g = (idx / 6) % 6;
        const u32 b = idx % 6;
        return (kCubeLevels[r] << 16) | (kCubeLevels[g] << 8) | kCubeLevels[b];
    }
    if (chrome_pen >= chrome::kTopPenBase) {
        return kBasePalette[kTopPenSource + chrome_pen - chrome::kTopPenBase];
    }
    u32 palette[chrome::kDerivedCount]{};
    chrome::theme_palette(chrome::theme(), nullptr, palette);
    return palette[chrome_pen - chrome::kDerivedBase];
}

// Gives the top four pens of a screen of 16 colours or more the colours of
// pens 4..7, the colours 4..7 of an eight-colour icon, except a pen own
// names, which keeps its own. Eight colours are pens 0..7 themselves.
inline void write_top_pens(Bus& b, u32 depth, u32 colors, u32 low_colors, const bool* own) {
    if (depth < 4 || depth > 8 || colors == 0) {
        return;
    }
    const u32 first = (1u << depth) - chrome::kTopPens;
    for (u32 i = 0; i < chrome::kTopPens; ++i) {
        const u32 top = first + i;
        const u32 pen = kTopPenSource + i;
        if (own != nullptr && own[top]) {
            continue;
        }
        b.w16(colors + top * 2, b.r16(colors + pen * 2));
        if (low_colors != 0) {
            b.w16(low_colors + top * 2, b.r16(low_colors + pen * 2));
        }
    }
}

// The fewest colours a screen's ColorMap holds: a screen of few planes has
// more than its pixels reach, for a second playfield and for sprites.
inline constexpr u32 kLeastColours = 32;

// Writes the colours of a screen of depth planes and color_count colours:
// the default palette, with the pens prefs_set names, when there is one,
// taking their colours from prefs, and past the pens the colours of a
// ViewPort without a ColorMap.
inline void write_default_palette(Bus& b, u32 depth, u32 color_count, u32 colors,
                                  u32 low_colors, const bool* prefs_set, const u32* prefs) {
    const u32 pens = 1u << depth;
    const auto write_rgb24 = [&](u32 i, u32 rgb) {
        const u32 red = (rgb >> 16) & 0xFF;
        const u32 green = (rgb >> 8) & 0xFF;
        const u32 blue = rgb & 0xFF;
        b.w16(colors + i * 2, ((red >> 4) << 8) | ((green >> 4) << 4) | (blue >> 4));
        b.w16(low_colors + i * 2, ((red & 0xF) << 8) | ((green & 0xF) << 4) | (blue & 0xF));
    };
    for (u32 i = 0; i < color_count; ++i) {
        if (prefs_set != nullptr && prefs_set[i]) {
            write_rgb24(i, prefs[i]);
        } else if (i < pens) {
            write_rgb24(i, default_palette_rgb24(i, depth));
        } else {
            b.w16(colors + i * 2, kDefaultViewColours[i % 16]);
            b.w16(low_colors + i * 2, kDefaultViewColours[i % 16]);
        }
    }
    write_top_pens(b, depth, colors, low_colors, prefs_set);
}

// The default monitor is the machine's own: a PAL monitor on a PAL machine,
// with its lines, and an NTSC one otherwise.
inline u32 on_this_machine(u32 mode_id) {
    return (mode_id & display_modes::kMonitorIdMask) == display_modes::kDefaultMonitorId &&
                   g_video_timing.standard() == VideoStandard::Pal
               ? mode_id | display_modes::kPalMonitorId
               : mode_id;
}

// The ViewModes bits of the mode: its ID without the monitor part.
inline u16 view_modes_of(const display_modes::Mode& mode) {
    return static_cast<u16>(mode.id & ~display_modes::kMonitorIdMask);
}

// Writes the size of a screen and what its ViewPort shows of it: as much as
// the mode's nominal size, in the mode's ViewModes.
inline void write_screen_size(Bus& b, u32 screen, u32 width, u32 height, const display_modes::Mode& mode) {
    const u32 vp = screen + ndk::sc_ViewPort;
    b.w16(screen + ndk::sc_Width, width);
    b.w16(screen + ndk::sc_Height, height);
    b.w16(vp + ndk::vp_DWidth, width < mode.width ? width : mode.width);
    b.w16(vp + ndk::vp_DHeight, height < mode.height ? height : mode.height);
    b.w16(vp + ndk::vp_Modes, view_modes_of(mode));
}

// A screen's ColorMap and the ViewPortExtra that follows it, in one block.
constexpr u32 kColorMapBytes = ndk::ColorMap_SIZEOF + ndk::ViewPortExtra_SIZEOF;

// The ViewPortExtra of the screen's ColorMap. A screen larger than its mode
// is shown whole, so its clip is the larger of the two.
inline void write_view_extra(Bus& b, u32 screen, u32 map, u32 width, u32 height,
                             const display_modes::Mode& mode) {
    const u32 extra = map + ndk::ColorMap_SIZEOF;
    const u32 clip = extra + ndk::vpe_DisplayClip;
    b.w8(extra + ndk::xln_Type, ndk::NT_GRAPHICS);
    b.w8(extra + ndk::xln_Subsystem, ndk::SS_GRAPHICS);
    b.w8(extra + ndk::xln_Subtype, ndk::VIEWPORT_EXTRA_TYPE);
    b.w32(extra + ndk::vpe_ViewPort, screen + ndk::sc_ViewPort);
    b.w16(clip + ndk::ra_MinX, 0);
    b.w16(clip + ndk::ra_MinY, 0);
    b.w16(clip + ndk::ra_MaxX, std::max<u32>(width, mode.width) - 1);
    b.w16(clip + ndk::ra_MaxY, std::max<u32>(height, mode.height) - 1);
    b.w32(map + ndk::cm_vpe, extra);
}

// Tells the display the nominal size and flags of the front screen's mode. A
// mode the table does not know, or no screen, is 640x400 without flags.
inline void set_front_mode(DisplayState& display, u32 mode_id) {
    const display_modes::Mode* mode = display_modes::find(mode_id);
    display.mode_width = mode != nullptr ? mode->width : 640;
    display.mode_height = mode != nullptr ? mode->height : 400;
    display.mode_flags = mode != nullptr ? mode->flags : 0;
    display.mode_ticks_x = mode != nullptr && mode->res_x != 0 ? mode->res_x : 22;
    display.mode_ticks_y = mode != nullptr && mode->res_y != 0 ? mode->res_y : 22;
    display.mode_deep = mode != nullptr && mode->deep;
    display.mode_fmt = mode != nullptr ? mode->pixfmt : PixFmt::Lut8;
}

// Copies the guest string at src into a fresh block, NUL included; 0 if
// there is no memory or the string cannot be read. bytes is the size of
// the block that was allocated.
inline u32 copy_title(Bus& b, Exec& exec, u32 src, u32& bytes) {
    bytes = 0;
    u32 length = 0;
    while (b.r8(src + length) != 0) {
        if (!b.ok() || ++length == kMaxTitleChars) {
            return 0;
        }
    }
    const u32 at = exec.alloc_mem(length + 1, ndk::MEMF_PUBLIC);
    if (at == 0) {
        return 0;
    }
    for (u32 i = 0; i <= length; ++i) {
        b.w8(at + i, b.r8(src + i));
    }
    if (!b.ok()) {
        exec.free_mem(at, length + 1);
        return 0;
    }
    bytes = length + 1;
    return at;
}

constexpr i32 smaller(i32 a, i32 b) { return a < b ? a : b; }

constexpr i32 larger(i32 a, i32 b) { return a > b ? a : b; }

// DisplayBeep keeps a screen flashed for a fifth of a second.
constexpr u64 kFlashUs = 200000;
// The sc_Flags bit DisplayBeep sets while a screen flashes.
constexpr u32 kBeepingFlag = 0x20;

// The flash word for a ColorMap colour's high word: each component becomes
// 5 from 9 up and 12 below.
inline u16 beep_colour(u16 high) {
    const auto comp = [](u32 c) { return c >= 9 ? 5u : 0xCu; };
    return static_cast<u16>((comp((high >> 8) & 0xF) << 8) |
                            (comp((high >> 4) & 0xF) << 4) | comp(high & 0xF));
}

inline void refresh_full(DisplayState& display, Machine& m, u32 screen, u32 width, u32 height) {
    if (display.sink.refresh == nullptr) {
        return;
    }
    raster::wait_accel();
    const Rect full{0, 0, static_cast<i32>(width) - 1, static_cast<i32>(height) - 1};
    display.sink.refresh(display.sink.ctx, m, screen, full);
}

// The fields of a NewWindow as the WA_ tags can override them.
struct WindowArgs {
    i32 left = 0;
    i32 top = 0;
    u32 width = 0;
    u32 height = 0;
    u32 detail = 0;
    u32 block = 1;
    u32 idcmp = 0;
    u32 flags = 0;
    u32 title = 0;
    u32 screen = 0;
    u32 type = 0;
    u32 min_width = 0;
    u32 min_height = 0;
    u32 max_width = 0;
    u32 max_height = 0;
    u32 inner_width = 0;   // the size inside the borders, when given instead
    u32 inner_height = 0;
    u32 gadgets = 0;
    u32 super_bitmap = 0;  // the BitMap of a WFLG_SUPER_BITMAP window
    bool super_tag = false;  // WA_SuperBitMap gave one, whatever the flags say
    bool custom_screen = false;
    bool has_pub_name = false;  // WA_PubScreenName, and what it gave
    u32 pub_name = 0;
    bool has_pub_screen = false;  // WA_PubScreen, and what it gave
    u32 pub_screen = 0;
    bool pub_fall_back = false;
    bool has_zoom = false;  // WA_Zoom gave the window its other box
    Intuition::WindowBox zoom_box{};
    u32 repeat_queue = Intuition::kRepeatQueue;
    i32 mouse_queue = Intuition::kMouseQueue;
    u32 help_group = 0;
    bool pointer_tags = false;  // one of the tags SetWindowPointerA takes

    // Whether the window has a custom screen: it is no visitor there.
    bool on_custom_screen() const {
        return (custom_screen || type == ndk::CUSTOMSCREEN) && screen != 0;
    }
};

inline void read_new_window(Bus& b, u32 nw, WindowArgs& a) {
    if (nw == 0) {
        return;
    }
    a.left = static_cast<i16>(b.r16(nw + ndk::nw_LeftEdge));
    a.top = static_cast<i16>(b.r16(nw + ndk::nw_TopEdge));
    a.width = b.r16(nw + ndk::nw_Width);
    a.height = b.r16(nw + ndk::nw_Height);
    a.detail = b.r8(nw + ndk::nw_DetailPen);
    a.block = b.r8(nw + ndk::nw_BlockPen);
    a.idcmp = b.r32(nw + ndk::nw_IDCMPFlags);
    a.flags = b.r32(nw + ndk::nw_Flags);
    a.gadgets = b.r32(nw + ndk::nw_FirstGadget);
    a.title = b.r32(nw + ndk::nw_Title);
    a.screen = b.r32(nw + ndk::nw_Screen);
    a.super_bitmap = b.r32(nw + ndk::nw_BitMap);
    a.min_width = b.r16(nw + ndk::nw_MinWidth);
    a.min_height = b.r16(nw + ndk::nw_MinHeight);
    a.max_width = b.r16(nw + ndk::nw_MaxWidth);
    a.max_height = b.r16(nw + ndk::nw_MaxHeight);
    a.type = b.r16(nw + ndk::nw_Type);
}

inline void set_window_flag(u32& flags, u32 bit, u32 data) {
    if (data != 0) {
        flags |= bit;
    } else {
        flags &= ~bit;
    }
}

inline void apply_window_tag(Bus& b, WindowArgs& a, u32 tag, u32 data) {
    switch (tag) {
    case ndk::WA_Left:
        a.left = static_cast<i16>(data);
        break;
    case ndk::WA_Top:
        a.top = static_cast<i16>(data);
        break;
    case ndk::WA_Width:
        a.width = data;
        break;
    case ndk::WA_Height:
        a.height = data;
        break;
    case ndk::WA_InnerWidth:
        a.inner_width = data;
        break;
    case ndk::WA_InnerHeight:
        a.inner_height = data;
        break;
    case ndk::WA_DetailPen:
        a.detail = data & 0xFF;
        break;
    case ndk::WA_BlockPen:
        a.block = data & 0xFF;
        break;
    case ndk::WA_IDCMP:
        a.idcmp = data;
        break;
    case ndk::WA_Flags:
        a.flags = data;
        break;
    case ndk::WA_Gadgets:
        a.gadgets = data;
        break;
    case ndk::WA_Title:
        a.title = data;
        break;
    case ndk::WA_CustomScreen:
        a.screen = data;
        a.custom_screen = true;
        break;
    case ndk::WA_SuperBitMap:
        a.super_bitmap = data;
        a.super_tag = data != 0;
        break;
    case ndk::WA_GimmeZeroZero:
        set_window_flag(a.flags, ndk::WFLG_GIMMEZEROZERO, data);
        break;
    case ndk::WA_MinWidth:
        a.min_width = data;
        break;
    case ndk::WA_MinHeight:
        a.min_height = data;
        break;
    case ndk::WA_MaxWidth:
        a.max_width = data;
        break;
    case ndk::WA_MaxHeight:
        a.max_height = data;
        break;
    case ndk::WA_SizeGadget:
        set_window_flag(a.flags, ndk::WFLG_SIZEGADGET, data);
        break;
    case ndk::WA_DragBar:
        set_window_flag(a.flags, ndk::WFLG_DRAGBAR, data);
        break;
    case ndk::WA_DepthGadget:
        set_window_flag(a.flags, ndk::WFLG_DEPTHGADGET, data);
        break;
    case ndk::WA_CloseGadget:
        set_window_flag(a.flags, ndk::WFLG_CLOSEGADGET, data);
        break;
    case ndk::WA_Backdrop:
        set_window_flag(a.flags, ndk::WFLG_BACKDROP, data);
        break;
    case ndk::WA_ReportMouse:
        set_window_flag(a.flags, ndk::WFLG_REPORTMOUSE, data);
        break;
    case ndk::WA_Borderless:
        set_window_flag(a.flags, ndk::WFLG_BORDERLESS, data);
        break;
    case ndk::WA_Activate:
        set_window_flag(a.flags, ndk::WFLG_ACTIVATE, data);
        break;
    case ndk::WA_SizeBRight:
        set_window_flag(a.flags, ndk::WFLG_SIZEBRIGHT, data);
        break;
    case ndk::WA_SizeBBottom:
        set_window_flag(a.flags, ndk::WFLG_SIZEBBOTTOM, data);
        break;
    case ndk::WA_NoCareRefresh:
        set_window_flag(a.flags, ndk::WFLG_NOCAREREFRESH, data);
        break;
    case ndk::WA_RMBTrap:
        set_window_flag(a.flags, ndk::WFLG_RMBTRAP, data);
        break;
    case ndk::WA_NewLookMenus:
        set_window_flag(a.flags, ndk::WFLG_NEWLOOKMENUS, data);
        break;
    // These two say something only when they are true.
    case ndk::WA_SimpleRefresh:
    case ndk::WA_SmartRefresh:
        if (data != 0) {
            a.flags &= ~ndk::WFLG_REFRESHBITS;
            set_window_flag(a.flags, ndk::WFLG_SIMPLE_REFRESH, tag == ndk::WA_SimpleRefresh);
        }
        break;
    case ndk::WA_PubScreen:
        a.has_pub_screen = true;
        a.pub_screen = data;
        break;
    case ndk::WA_PubScreenName:
        a.has_pub_name = true;
        a.pub_name = data;
        break;
    case ndk::WA_PubScreenFallBack:
        a.pub_fall_back = data != 0;
        break;
    case ndk::WA_RptQueue:
        a.repeat_queue = data;
        break;
    case ndk::WA_MouseQueue:
        a.mouse_queue = static_cast<i16>(data);
        break;
    case ndk::WA_Pointer:
    case ndk::WA_BusyPointer:
    case ndk::WA_PointerDelay:
        a.pointer_tags = true;
        break;
    case ndk::WA_HelpGroup:
        a.help_group = data;
        break;
    case ndk::WA_Zoom:
        a.has_zoom = data != 0;
        if (a.has_zoom) {
            a.zoom_box = Intuition::WindowBox{static_cast<i16>(b.r16(data)),
                                              static_cast<i16>(b.r16(data + 2)),
                                              static_cast<i32>(b.r16(data + 4)),
                                              static_cast<i32>(b.r16(data + 6))};
        }
        break;
    default:
        break;
    }
}

inline void read_window_tags(Bus& b, u32 tags, WindowArgs& a) {
    u32 budget = Intuition::kMaxTagItems;
    while (const u32 item = tags::next(b, tags, budget)) {
        const u32 tag = b.r32(item);
        const u32 data = b.r32(item + 4);
        if (!b.ok()) {
            return;
        }
        apply_window_tag(b, a, tag, data);
    }
}

inline void init_planar_bitmap(Bus& b, u32 bitmap, u32 bpr, u32 rows, u32 depth, u32 planes) {
    b.w16(bitmap + ndk::bm_BytesPerRow, bpr);
    b.w16(bitmap + ndk::bm_Rows, rows);
    b.w8(bitmap + ndk::bm_Flags, 0);
    b.w8(bitmap + ndk::bm_Depth, depth);
    const u32 plane_bytes = bpr * rows;
    for (u32 plane = 0; plane < 8; ++plane) {
        const u32 addr = plane < depth ? planes + plane * plane_bytes : 0;
        b.w32(bitmap + ndk::bm_Planes + plane * 4, addr);
    }
}

inline Rect unite_rect(Rect a, const Rect& b) {
    if (b.x1 < b.x0 || b.y1 < b.y0) {
        return a;
    }
    if (a.x1 < a.x0 || a.y1 < a.y0) {
        return b;
    }
    if (b.x0 < a.x0) {
        a.x0 = b.x0;
    }
    if (b.y0 < a.y0) {
        a.y0 = b.y0;
    }
    if (b.x1 > a.x1) {
        a.x1 = b.x1;
    }
    if (b.y1 > a.y1) {
        a.y1 = b.y1;
    }
    return a;
}

inline constexpr i32 kShadowSize = 4;

inline bool has_shadow(u32 screen_depth, u32 window_flags) {
    return chrome::has_shadow(chrome::skin_for_depth(screen_depth)) &&
           (window_flags & (ndk::WFLG_BORDERLESS | ndk::WFLG_BACKDROP)) == 0;
}

inline Rect window_damage_rect(u32 screen_depth, i32 left, i32 top, i32 width, i32 height,
                        u32 window_flags) {
    Rect r{left, top, left + width - 1, top + height - 1};
    if (has_shadow(screen_depth, window_flags)) {
        r.x1 += kShadowSize;
        r.y1 += kShadowSize;
    }
    return r;
}

inline Rect intersect_rect(const Rect& a, const Rect& b) {
    return Rect{
        a.x0 > b.x0 ? a.x0 : b.x0,
        a.y0 > b.y0 ? a.y0 : b.y0,
        a.x1 < b.x1 ? a.x1 : b.x1,
        a.y1 < b.y1 ? a.y1 : b.y1,
    };
}

constexpr bool empty_rect(const Rect& r) {
    return r.x1 < r.x0 || r.y1 < r.y0;
}

constexpr bool same_rect(const Rect& a, const Rect& b) {
    return a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1;
}

// The part of a requester's box that shows in its window: the window's own
// interior, inside its borders, in the window's coordinates. A box outside
// it gives an empty clip.
inline Rect requester_clip(const Rect& box, i32 width, i32 height, i32 border_right,
                           i32 border_bottom) {
    return Rect{std::max(0, box.x0), std::max(0, box.y0),
                std::min(box.x1, width - border_right - 1),
                std::min(box.y1, height - border_bottom - 1)};
}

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
    // Where the gadgets' places count from: the window's own corner, or in
    // the view of a requester the requester's corner in the window.
    i32 gadget_x = 0;
    i32 gadget_y = 0;
    u32 requester = 0;
    // What shows of a requester in its window, in the view's coordinates.
    Rect clip{0, 0, -1, -1};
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

constexpr bool in_rect(const Rect& r, i32 x, i32 y) {
    return x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1;
}

inline i32 clamp_i32(i32 v, i32 lo, i32 hi) {
    if (v < lo) {
        return lo;
    }
    return v > hi ? hi : v;
}

// KNOBHMIN and KNOBVMIN: a knob is no narrower or lower.
inline constexpr i32 kKnobMinWidth = 6;
inline constexpr i32 kKnobMinHeight = 4;

inline i32 prop_knob_span(i32 inner_span, u32 body, i32 least) {
    i32 span = static_cast<i32>((static_cast<u64>(inner_span) * body) / ndk::MAXBODY);
    if (span < least) {
        span = least;
    }
    return span > inner_span ? inner_span : span;
}

inline u16 pot_from_offset(i32 offset, i32 travel) {
    if (travel <= 0) {
        return 0;
    }
    offset = clamp_i32(offset, 0, travel);
    const u64 num = static_cast<u64>(offset) * ndk::MAXPOT + static_cast<u64>(travel) / 2;
    const u64 val = num / static_cast<u64>(travel);
    return static_cast<u16>(val > ndk::MAXPOT ? ndk::MAXPOT : val);
}

struct PropGeometry {
    Rect box{};
    Rect inner{};
    Rect knob{};
    u32 pi = 0;
    u16 pflags = 0;
    u16 hpot = 0;
    u16 vpot = 0;
    u16 hbody = 0;
    u16 vbody = 0;
    i32 travel_x = 0;
    i32 travel_y = 0;
    bool ok = false;
};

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
    x += w.gadget_x;
    y += w.gadget_y;
    return Rect{x, y, x + gw - 1, y + gh - 1};
}

// Whether a box of the window lies wholly in its borders.
inline bool in_window_border(const WindowView& w, const Rect& box) {
    const bool empty = box.x1 < box.x0 || box.y1 < box.y0;
    return !empty && (box.x1 < static_cast<i32>(w.border_left) ||
                      box.y1 < static_cast<i32>(w.border_top) ||
                      box.x0 >= w.width - static_cast<i32>(w.border_right) ||
                      box.y0 >= w.height - static_cast<i32>(w.border_bottom));
}

// The box of an upright bar in the window's right border, as wide as the
// border has room for. Programs make theirs for the 18 pixels of a 3.1
// border, which leaves it thin in the narrower one here.
inline Rect widened_border_bar(const WindowView& w, const Rect& box) {
    constexpr i32 kMargin = 2;
    const Rect wide{w.width - static_cast<i32>(w.border_right) + kMargin, box.y0,
                    w.width - 1 - kMargin, box.y1};
    const bool upright = box.y1 - box.y0 > box.x1 - box.x0;
    const bool inside = box.x0 >= wide.x0 && box.x1 <= wide.x1;
    return upright && inside && in_window_border(w, box) ? wide : box;
}

inline PropGeometry load_prop_geometry(Bus& b, const WindowView& w, u32 gadget) {
    PropGeometry g;
    g.box = resolve_gadget_box(b, w, gadget);
    if (g.box.x1 < g.box.x0 || g.box.y1 < g.box.y0) {
        return g;
    }
    g.pi = b.r32(gadget + ndk::gg_SpecialInfo);
    if (g.pi == 0 || !b.ok()) {
        return g;
    }
    g.pflags = static_cast<u16>(b.r16(g.pi + ndk::pi_Flags));
    if ((g.pflags & (ndk::FREEHORIZ | ndk::FREEVERT)) == ndk::FREEVERT) {
        g.box = widened_border_bar(w, g.box);
    }
    g.hpot = static_cast<u16>(b.r16(g.pi + ndk::pi_HorizPot));
    g.vpot = static_cast<u16>(b.r16(g.pi + ndk::pi_VertPot));
    g.hbody = static_cast<u16>(b.r16(g.pi + ndk::pi_HorizBody));
    g.vbody = static_cast<u16>(b.r16(g.pi + ndk::pi_VertBody));
    if (!b.ok()) {
        return g;
    }
    g.inner = Rect{g.box.x0 + 1, g.box.y0 + 1, g.box.x1 - 1, g.box.y1 - 1};
    const i32 inner_w = g.inner.x1 - g.inner.x0 + 1;
    const i32 inner_h = g.inner.y1 - g.inner.y0 + 1;
    if (inner_w <= 0 || inner_h <= 0) {
        g.knob = Rect{0, 0, -1, -1};
        g.ok = true;
        return g;
    }
    i32 knob_w = inner_w;
    i32 knob_x0 = g.inner.x0;
    if ((g.pflags & ndk::FREEHORIZ) != 0) {
        knob_w = prop_knob_span(inner_w, g.hbody, kKnobMinWidth);
        g.travel_x = inner_w - knob_w;
        knob_x0 = g.inner.x0 +
                  static_cast<i32>((static_cast<u64>(g.travel_x) * g.hpot) / ndk::MAXPOT);
    }
    i32 knob_h = inner_h;
    i32 knob_y0 = g.inner.y0;
    if ((g.pflags & ndk::FREEVERT) != 0) {
        knob_h = prop_knob_span(inner_h, g.vbody, kKnobMinHeight);
        g.travel_y = inner_h - knob_h;
        knob_y0 = g.inner.y0 +
                  static_cast<i32>((static_cast<u64>(g.travel_y) * g.vpot) / ndk::MAXPOT);
    }
    g.knob = Rect{knob_x0, knob_y0, knob_x0 + knob_w - 1, knob_y0 + knob_h - 1};
    g.ok = true;
    return g;
}

static_assert(chrome::kDrawInfoPens == sysimage::kPenCount);

// The pens the chrome of a screen is drawn in: those of its DrawInfo once
// one is made, else the ones IPrefs sent for its depth (prefs, null while
// they have not arrived), else the 3.1 defaults.
inline chrome::DrawInfoPens screen_pens(Bus& b, u32 draw_info, const u16* prefs) {
    chrome::DrawInfoPens pens;
    if (draw_info == 0 && prefs != nullptr) {
        std::copy(prefs, prefs + sysimage::kPenCount, pens.pen);
    } else {
        sysimage::read_pens(b, draw_info, pens.pen);
    }
    return pens;
}

// The last column before the buttons a program has at the right end of the
// title bar: the title does not run on under them.
inline i32 title_end(Bus& b, const WindowView& w, const chrome::Metrics& metrics) {
    i32 end = w.width;
    u32 gadget = w.first_gadget;
    for (ListLoop loop; gadget != 0 && b.ok() && !loop.met(gadget);
         gadget = b.r32(gadget + ndk::gg_NextGadget)) {
        if ((b.r16(gadget + ndk::gg_Activation) & ndk::GACT_TOPBORDER) != 0 &&
            (b.r16(gadget + ndk::gg_Flags) & ndk::GFLG_RELRIGHT) != 0) {
            const Rect box = resolve_gadget_box(b, w, gadget);
            end = box.x0 <= box.x1 && box.y0 < metrics.bar_height() ? std::min(end, box.x0)
                                                                    : end;
        }
    }
    return end - 1 - chrome::kTitleGapRight;
}

inline chrome::WindowChrome to_chrome(Bus& b, const WindowView& w, bool active,
                                      chrome::BarButton pressed, const chrome::Metrics& metrics,
                                      const chrome::DrawInfoPens& pens) {
    return chrome::WindowChrome{
        w.width,
        w.height,
        w.flags,
        w.title,
        w.border_left,
        w.border_top,
        w.border_right,
        w.border_bottom,
        active,
        pressed,
        metrics,
        pens,
        chrome::kCurrentTheme,
        title_end(b, w, metrics),
    };
}

// A clip region a program installed in its window's layer bounds what the
// program draws there, not the frame Intuition draws round it: a program
// may keep its drawing inside the borders with one, or install one only
// while it draws and call Intuition meanwhile. While the frame is drawn
// through the window's RastPort, under the layer's lock, the region is put
// aside; it comes back after, unless the window went or another region
// took its place meanwhile. open says whether the window is still open.
template <typename Open>
class FrameClip {
public:
    FrameClip(Bus& b, u32 rp, Open open) : b_(b), open_(open) {
        layer_ = rp != 0 ? b_.r32(rp + ndk::rp_Layer) : 0;
        region_ = layer_ != 0 ? b_.r32(layer_ + ndk::ly_ClipRegion) : 0;
        if (b_.ok() && region_ != 0) {
            b_.w32(layer_ + ndk::ly_ClipRegion, 0);
        } else {
            region_ = 0;
        }
    }

    ~FrameClip() {
        if (region_ != 0 && open_() && b_.r32(layer_ + ndk::ly_ClipRegion) == 0) {
            b_.w32(layer_ + ndk::ly_ClipRegion, region_);
        }
    }

    FrameClip(const FrameClip&) = delete;
    FrameClip& operator=(const FrameClip&) = delete;

private:
    Bus& b_;
    Open open_;
    u32 layer_ = 0;
    u32 region_ = 0;
};

// A requester's clip Region in the window's layer while Intuition draws the
// requester through the window's RastPort, which the layer does not cut to
// the requester: what lies outside the part of the requester that shows in
// the window is cut. The layer's own region comes back after, unless the
// window went or another region took its place meanwhile. A requester that
// fits in the window needs none and leaves the layer alone.
template <typename Open>
class RequestClip {
public:
    RequestClip(Bus& b, u32 rp, const Rect& box, const Rect& clip, u32 region, Open open)
        : b_(b), open_(open) {
        if (rp == 0 || region == 0 || (same_rect(box, clip) && !empty_rect(clip))) {
            return;
        }
        const u32 layer = b_.r32(rp + ndk::rp_Layer);
        if (!b_.ok() || layer == 0) {
            return;
        }
        const u32 rect = region + ndk::Region_SIZEOF;
        b_.w16(region + ndk::rg_bounds, static_cast<u32>(clip.x0));
        b_.w16(region + ndk::rg_bounds + 2, static_cast<u32>(clip.y0));
        b_.w16(region + ndk::rg_bounds + 4, static_cast<u32>(clip.x1));
        b_.w16(region + ndk::rg_bounds + 6, static_cast<u32>(clip.y1));
        b_.w32(region + ndk::rg_RegionRectangle, rect);
        b_.w32(rect + ndk::rr_Next, 0);
        b_.w32(rect + ndk::rr_Prev, region + ndk::rg_RegionRectangle);
        b_.w16(rect + ndk::rr_bounds, 0);
        b_.w16(rect + ndk::rr_bounds + 2, 0);
        b_.w16(rect + ndk::rr_bounds + 4, static_cast<u32>(clip.x1 - clip.x0));
        b_.w16(rect + ndk::rr_bounds + 6, static_cast<u32>(clip.y1 - clip.y0));
        if (!b_.ok()) {
            return;
        }
        old_ = b_.r32(layer + ndk::ly_ClipRegion);
        b_.w32(layer + ndk::ly_ClipRegion, region);
        layer_ = layer;
        region_ = region;
    }

    ~RequestClip() {
        if (layer_ != 0 && open_() && b_.r32(layer_ + ndk::ly_ClipRegion) == region_) {
            b_.w32(layer_ + ndk::ly_ClipRegion, old_);
        }
    }

    RequestClip(const RequestClip&) = delete;
    RequestClip& operator=(const RequestClip&) = delete;

private:
    Bus& b_;
    Open open_;
    u32 layer_ = 0;
    u32 region_ = 0;
    u32 old_ = 0;
};

inline void draw_prop_gadget(Graphics& graphics, Bus& b, const WindowView& w, u32 gadget,
                      const chrome::DrawInfoPens& pens) {
    const u32 rp = w.rp;
    if (rp == 0) {
        return;
    }
    const PropGeometry g = load_prop_geometry(b, w, gadget);
    if (!g.ok) {
        return;
    }
    const u16 gflags = static_cast<u16>(b.r16(gadget + ndk::gg_Flags));
    if (!b.ok()) {
        return;
    }
    chrome::draw_prop_gadget(graphics, b, rp,
                             chrome::PropChrome{g.box, g.knob, g.pflags, gflags, pens});
}

// struct DrawInfo (intuition/screens.h) and the 3.1 default pens:
// DETAILPEN, BLOCKPEN, TEXTPEN, SHINEPEN, SHADOWPEN, FILLPEN, FILLTEXTPEN,
// BACKGROUNDPEN, HIGHLIGHTTEXTPEN, BARDETAILPEN, BARBLOCKPEN, BARTRIMPEN.
inline constexpr u32 kDriPens = 4;
inline constexpr u32 kDriFont = 8;
inline constexpr u32 kDriDepth = 12;
// Window.MenuStrip and the fields of Menu, MenuItem and IntuiText menu
// strips carry.
inline constexpr u32 kWdMenuStrip = 28;
inline constexpr u32 kMuFlags = 12;
inline constexpr u32 kMuFirstItem = 18;
inline constexpr u32 kMiFlags = 12;
inline constexpr u32 kMiSubItem = 28;
inline constexpr u32 kItLeftEdge = 4;
inline constexpr u32 kItTopEdge = 6;
inline constexpr u32 kItTextFont = 8;
inline constexpr u32 kItText = 12;
inline constexpr u32 kItNextText = 16;
inline constexpr u32 kItMaxChars = 255;
inline constexpr u32 kDriPenCount = chrome::kDrawInfoPens;
inline constexpr u16 kDefaultDriPens[kDriPenCount] = {0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1};
inline constexpr u32 kDrawInfoPensAt = 52;
inline constexpr u32 kDrawInfoBytes = kDrawInfoPensAt + (kDriPenCount + 1) * 2;

// The characters of the IntuiText string at text, up to its NUL.
inline u32 itext_chars(Bus& b, u32 text) {
    u32 n = 0;
    while (text != 0 && n < kItMaxChars && b.r8(text + n) != 0 && b.ok()) {
        ++n;
    }
    return n;
}

// The flags of a boolean gadget once pressed: selected, or with
// GACT_TOGGLESELECT the other way round than it was.
inline u32 pressed_flags(u32 flags, u32 activation) {
    return (activation & ndk::GACT_TOGGLESELECT) != 0 ? flags ^ ndk::GFLG_SELECTED
                                                      : flags | ndk::GFLG_SELECTED;
}

// Its flags once let go: unselected, or with GACT_TOGGLESELECT as the press
// left it. With GACT_RELVERIFY too it is as before the press when let go
// elsewhere.
inline u32 released_flags(u32 flags, u32 activation, bool inside) {
    if ((activation & ndk::GACT_TOGGLESELECT) == 0) {
        return flags & ~ndk::GFLG_SELECTED;
    }
    const bool stays = inside || (activation & ndk::GACT_RELVERIFY) == 0;
    return stays ? flags : flags ^ ndk::GFLG_SELECTED;
}

// A window's Layer, and after it the Region of its damage list with the one
// RegionRectangle that has.
inline constexpr u32 kWindowLayerBytes =
    ndk::Layer_SIZEOF + ndk::Region_SIZEOF + ndk::RegionRectangle_SIZEOF;

// A requester's Layer and after it its own Region of one RegionRectangle.
inline constexpr u32 kRequesterLayerBytes =
    kWindowLayerBytes + ndk::Region_SIZEOF + ndk::RegionRectangle_SIZEOF;

// The bytes of the List LockPubScreenList gives out, and a flag of its nodes.
inline constexpr u32 kPubListBytes = 14;
inline constexpr u32 PSNF_PRIVATE = 1;

}

struct IntuitionNatives {
    static Intuition& of(void* ctx) { return *static_cast<Intuition*>(ctx); }

    static u32 asked_screen(const Intuition& g, const intuition_detail::WindowArgs& a);

    static void close_screen(void* ctx, Machine& m);
    static void alloc_screen_buffer(void* ctx, Machine& m);
    static void free_screen_buffer(void* ctx, Machine& m);
    static void change_screen_buffer(void* ctx, Machine& m);
    static void open_screen(void* ctx, Machine& m);
    static void screen_to_back(void* ctx, Machine& m);
    static void screen_to_front(void* ctx, Machine& m);
    static void lock_i_base(void* ctx, Machine& m);
    static void unlock_i_base(void* ctx, Machine&);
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

    static void build_sys_request(void* ctx, Machine& m);

    static void end_refresh(void* ctx, Machine& m) { of(ctx).end_refresh(m.cpu.a[0]); }

    static void next_pub_screen(void* ctx, Machine& m);
    static void get_default_pub_screen(void* ctx, Machine& m);
    static void set_pub_screen_modes(void* ctx, Machine& m);
    static void set_default_pub_screen(void* ctx, Machine& m);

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
    static void remake_display(void* ctx, Machine& m);
    static void activate_window(void* ctx, Machine& m);

    // DisplayBeep(screen A0): see display_beep_body. There is no sound.
    static void display_beep(void* ctx, Machine& m);

    // ViewAddress(): the View of the screens.
    static void view_address(void* ctx, Machine& m);

    // ViewPortAddress(window A0): the ViewPort of the window's screen.
    static void view_port_address(void* ctx, Machine& m);

    // ShowTitle(screen A0, show D0): the title bar in front of the screen's
    // backdrop windows, or behind all its windows.
    static void show_title(void* ctx, Machine& m);

    // DisplayAlert(number D0, string A0, height D1): see display_alert_body.
    static void display_alert(void* ctx, Machine& m);
    static void timed_display_alert(void* ctx, Machine& m);

    static void window_to_back(void* ctx, Machine& m);
    static void window_to_front(void* ctx, Machine& m);
    static void move_window_in_front_of(void* ctx, Machine& m);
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
    static void set_edit_hook(void* ctx, Machine& m);
    static void set_mouse_queue(void* ctx, Machine& m);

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

    static u32 read_itext(Bus& b, u32 it, u8* out);
    static u32 open_itext_font(Intuition& in, Bus& b, u32 it);
    static void intui_text_length(void* ctx, Machine& m);
    static void print_itext(void* ctx, Machine& m);
    // pen is the one pen every text draws in, JAM1, or kItOwnPens for each
    // IntuiText's own pens and mode. fallback_font is the font of a text
    // without one of its own, or 0 for the RastPort's.
    static constexpr u32 kItOwnPens = 0xFFFFFFFF;
    static void itext_chain(Intuition& in, Bus& b, u32 rp, u32 it, i32 left, i32 top,
                            const raster::TextStyle& style, u32 pen = kItOwnPens,
                            u32 fallback_font = 0);
    static void request(void* ctx, Machine& m);
    static void end_request(void* ctx, Machine& m);

    static void set_window_pointer(void* ctx, Machine& m);
    static void set_pointer(void* ctx, Machine& m);
    static void clear_pointer(void* ctx, Machine& m);
    static void activate_gadget(void* ctx, Machine& m);
    static void scroll_window_raster(void* ctx, Machine& m);
    static void double_click(void* ctx, Machine& m);
    static void current_time(void* ctx, Machine& m);
    static void lend_menus(void* ctx, Machine& m);
    static void set_menu_enabled(Machine& m, bool on);

    static void on_menu(void*, Machine& m) { set_menu_enabled(m, true); }

    static void off_menu(void*, Machine& m) { set_menu_enabled(m, false); }

    static void report_mouse(void* ctx, Machine& m);
    static void help_control(void* ctx, Machine& m);
    static void set_dm_request(void* ctx, Machine& m);
    static void clear_dm_request(void* ctx, Machine& m);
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
    static void point_in_image(void* ctx, Machine& m);
    static void refresh_glist(void* ctx, Machine& m);
    static void add_glist(void* ctx, Machine& m);
    static void remove_glist(void* ctx, Machine& m);
    static void query_overscan(void*, Machine& m);
    static void new_modify_prop(void* ctx, Machine& m);
};

namespace intuition_detail {

// struct gpInput's fields past the GadgetInfo, and the InputEvent's.
inline constexpr u32 gpi_IEvent = 8;
inline constexpr u32 gpi_Termination = 12;
inline constexpr u32 gpi_Mouse = 16;

// gpi_Mouse, relative to the gadget's box.
inline void input_point(Bus& b, u32 msg, i32& x, i32& y) {
    x = static_cast<i16>(b.r16(msg + gpi_Mouse));
    y = static_cast<i16>(b.r16(msg + gpi_Mouse + 2));
}

// strgclass's instance data: the StringInfo its SpecialInfo points at,
// then its StringExtend, the buffers the class allocated and their sizes,
// and what the gadget is doing.
inline constexpr u32 strg_Info = 0;
inline constexpr u32 strg_Extend = ndk::StringInfo_SIZEOF;
inline constexpr u32 strg_Owned = strg_Extend + ndk::StringExtend_SIZEOF;
inline constexpr u32 strg_BufferBytes = strg_Owned + 4;
inline constexpr u32 strg_UndoBytes = strg_BufferBytes + 4;
inline constexpr u32 strg_WorkBytes = strg_UndoBytes + 4;
inline constexpr u32 strg_State = strg_WorkBytes + 4;
static_assert(kStrgClassBytes == strg_State + 4);
// strg_State: the gadget is being edited; the user ended the editing with
// a key that keeps the text; STRINGA_Pens and STRINGA_ActivePens were
// given, else the text is drawn in pen 1 on pen 0.
inline constexpr u32 kStrgEditing = 1;
inline constexpr u32 kStrgKept = 2;
inline constexpr u32 kStrgPens = 4;
inline constexpr u32 kStrgActivePens = 8;

// NumChars from the text the buffer holds, up to its zero and at most
// MaxChars - 1 bytes, as a program may write the text there itself; the
// cursor and the display position stay within it.
inline void strg_count_text(Bus& b, u32 info) {
    const u32 buffer = b.r32(info + ndk::si_Buffer);
    const u32 max = b.r16(info + ndk::si_MaxChars);
    const u32 room = max > 0 ? max - 1 : 0;
    u32 length = 0;
    while (buffer != 0 && length < room && b.r8(buffer + length) != 0 && b.ok()) {
        ++length;
    }
    if (!b.ok()) {
        return;
    }
    b.w16(info + ndk::si_NumChars, length);
    if (b.r16(info + ndk::si_BufferPos) > length) {
        b.w16(info + ndk::si_BufferPos, length);
    }
    if (b.r16(info + ndk::si_DispPos) > length) {
        b.w16(info + ndk::si_DispPos, length);
    }
}

}

}
