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

#include "workbench.hpp"
#include "workbench_list.hpp"

#include "../chrome/chrome.hpp"
#include "../../format.hpp"

#include <algorithm>

// What the parts of workbench.library share: the layouts of the structs it
// reads and writes, the desktop's spacing and the helpers more than one
// part uses.

namespace hombre {

using m68k::Machine;
using native::Bus;
using native::LogLine;
using i16 = __INT16_TYPE__;

namespace workbench_detail {

static_assert(workbench_list::kTypeDisk == Workbench::kDisk);
static_assert(workbench_list::kTypeDrawer == Workbench::kDrawer);
static_assert(workbench_list::kTypeTool == Workbench::kTool);
static_assert(workbench_list::kTypeProject == Workbench::kProject);
static_assert(workbench_list::kTypeGarbage == Workbench::kGarbage);
static_assert(workbench_list::kSizeBorderRight == static_cast<i32>(chrome::kSizeBorderRight));

// struct DiskObject (workbench/workbench.h): the Gadget comes first.
inline constexpr u32 do_Gadget = 4;
inline constexpr u32 do_Type = 48;
inline constexpr u32 do_DefaultTool = 50;
inline constexpr u32 do_ToolTypes = 54;
inline constexpr u32 do_CurrentX = 58;
inline constexpr u32 do_CurrentY = 62;
inline constexpr u32 do_DrawerData = 66;
inline constexpr u32 do_StackSize = 74;
inline constexpr u32 kNoIconPosition = 0x80000000;
// The most tool types a file has room for, as icon.library reads them.
inline constexpr u32 kMaxIconToolTypes = Icon::kMaxInfoBytes / 5;

// struct DrawerData after its NewWindow: where the window was scrolled to
// and which icons its window shows.
inline constexpr u32 dd_CurrentX = 48;
inline constexpr u32 dd_CurrentY = 52;
inline constexpr u32 dd_Flags = 56;
inline constexpr u32 dd_ViewModes = 60;  // a UWORD
inline constexpr u32 DDFLAGS_SHOWDEFAULT = 0;  // as the window it was opened from
inline constexpr u32 DDFLAGS_SHOWICONS = 1;
inline constexpr u32 DDFLAGS_SHOWALL = 2;
static_assert(DDFLAGS_SHOWDEFAULT == 0 && DDFLAGS_SHOWICONS == 1 && DDFLAGS_SHOWALL == 2);

// struct Image (intuition/intuition.h).
inline constexpr u32 im_LeftEdge = 0;
inline constexpr u32 im_TopEdge = 2;
inline constexpr u32 im_Width = 4;
inline constexpr u32 im_Height = 6;
inline constexpr u32 im_Depth = 8;
inline constexpr u32 im_ImageData = 10;
inline constexpr u32 im_PlanePick = 14;
inline constexpr u32 Image_SIZEOF = 20;

// struct DrawInfo (intuition/screens.h): the screen's depth.
inline constexpr u32 dri_Depth = 12;

// struct IntuiMessage classes and input codes intuition sends.
inline constexpr u32 kIdcmpRefreshWindow = 0x00000004;
inline constexpr u32 kIdcmpMenuPick = 0x00000100;

// struct NewMenu (intuition/intuition.h) and its types and flags.
inline constexpr u16 ITEMENABLED = 0x0010;
inline constexpr u16 CHECKED = 0x0100;

// struct Menu and struct MenuItem (intuition/intuition.h).
inline constexpr u32 mi_Flags = 12;

// The raised frame round an icon's image, as on 3.1: how far its lines sit
// out from the image on either side and above and below it. The place an icon
// keeps is the frame's top left corner; IconEntry's is the image's.
inline constexpr i32 kFrameOutX = 4;
inline constexpr i32 kFrameOutY = 3;
inline constexpr i32 kLabelBaseline = 10;  // from the bottom of the image to a topaz
                                           // label's baseline
inline constexpr i32 kTopazBaseline = 6;   // the built-in font's rows above its baseline
inline constexpr i32 kLabelGap = kLabelBaseline - kTopazBaseline;  // blank rows above a label
inline constexpr u32 kFrameShinePen = 2;
inline constexpr u32 kFrameShadowPen = 1;
inline constexpr i32 kGridMarginX = 8;
inline constexpr i32 kGridMarginY = 8;
// The rows between two icons of a column, and below the last.
inline constexpr i32 kColumnGapY = 3;
inline constexpr u32 kMinDrawerWidth = 90;
// Tall enough for the title bar, both vertical arrows and a slider.
inline constexpr u32 kMinDrawerHeight = 56;
inline constexpr i32 kCascadeX = 40;
inline constexpr u32 kMaxWindowTitle = 64;
inline constexpr u32 kScreenTitleBytes = 96;
inline constexpr u32 kClipBytes = ndk::Region_SIZEOF + ndk::RegionRectangle_SIZEOF;

// The room for a slider across its border: twelve pixels in each, a
// pixel clear of each edge.
inline constexpr u32 kSliders = 2;
inline constexpr u32 kPropInfoAt = Workbench::kScrollGadgets * ndk::Gadget_SIZEOF;
inline constexpr u32 kKnobAt = kPropInfoAt + kSliders * ndk::PropInfo_SIZEOF;
inline constexpr u32 kScrollBlockBytes = kKnobAt + kSliders * Image_SIZEOF;

// The toolbar of a drawer window: an image for each button's plain and
// pressed face, a word a row of a plane and room for the deepest screen.
inline constexpr u32 kToolbarImages = 2 * workbench_list::kButtons;
inline constexpr u32 kToolbarRowBytes = 4;
inline constexpr u32 kToolbarPlaneBytes =
    static_cast<u32>(workbench_list::kButtonSide) * kToolbarRowBytes;
inline constexpr u32 kMaxToolbarDepth = 8;
inline constexpr u32 kToolbarBlockBytes = workbench_list::kButtons * ndk::Gadget_SIZEOF;
static_assert(kToolbarPlaneBytes == 80);

// The fuel gauge of a volume window: a column in its left border, from two
// pixels below the window's inner top to its inner bottom, as wide as the
// look of the screen has it and never more than a word of image data. A
// window with fewer than kGaugeMinHeight rows for it shows none.
inline constexpr i32 kGaugeInset = 2;
static_assert(chrome::fuel_gauge_width(chrome::Style::Classic) <= 16 &&
              chrome::fuel_gauge_width(chrome::Style::Modern) <= 16);

constexpr u32 text_length(const char* text) {
    u32 n = 0;
    while (text[n] != '\0') {
        ++n;
    }
    return n;
}

inline char upper_ascii(char c) {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

inline bool same_text(const char* a, const char* b) {
    u32 i = 0;
    while (a[i] != '\0' && a[i] == b[i]) {
        ++i;
    }
    return a[i] == b[i];
}

inline bool listed(const std::vector<u32>& ids, u32 id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

inline bool same_ci(const char* a, const char* b) {
    for (u32 i = 0;; ++i) {
        if (upper_ascii(a[i]) != upper_ascii(b[i])) {
            return false;
        }
        if (a[i] == '\0') {
            return true;
        }
    }
}

inline bool less_ci(const char* a, const char* b) {
    return workbench_list::name_less(a, b);
}

inline bool ends_with_ci(const char* text, const char* suffix) {
    const u32 text_len = text_length(text);
    const u32 suffix_len = text_length(suffix);
    if (suffix_len > text_len) {
        return false;
    }
    return same_ci(text + (text_len - suffix_len), suffix);
}

// Whether the tool type at entry is named name: the text before its '=' or
// its end.
inline bool tool_type_named(Bus& b, u32 entry, const char* name) {
    for (u32 i = 0;; ++i) {
        const char c = static_cast<char>(b.r8(entry + i));
        if (!b.ok()) {
            return false;
        }
        if (c == '=' || c == '\0') {
            return name[i] == '\0';
        }
        if (name[i] == '\0' || upper_ascii(c) != name[i]) {
            return false;
        }
    }
}

// Whether the icon's tool types list a tool type named name.
inline bool icon_has_tool_type(Bus& b, u32 object, const char* name) {
    const u32 types = object != 0 ? b.r32(object + do_ToolTypes) : 0;
    for (u32 i = 0; types != 0 && i < kMaxIconToolTypes; ++i) {
        const u32 entry = b.r32(types + i * 4);
        if (!b.ok() || entry == 0) {
            break;
        }
        if (tool_type_named(b, entry, name)) {
            return true;
        }
    }
    return false;
}

inline void copy_text(char* dst, u32 capacity, const char* src) {
    u32 i = 0;
    for (; i + 1 < capacity && src[i] != '\0'; ++i) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

// The drawer and file name as one AmigaDOS path: a device stays glued to
// the name after it.
// The text of a requester, cut off where it does not fit.
struct Message {
    char text[Dos::kMaxPath + 128]{};
    u32 at = 0;

    Message& add(const char* part) {
        for (u32 i = 0; part[i] != '\0' && at + 1 < sizeof text; ++i) {
            text[at++] = part[i];
        }
        return *this;
    }
    Message& number(u64 value) {
        char digits[24];
        format_u64(digits, sizeof digits, value, 10);
        return add(digits);
    }
    // The number with a space between its thousands.
    Message& grouped(u64 value) {
        char digits[24];
        format_u64(digits, sizeof digits, value, 10);
        const u32 count = text_length(digits);
        for (u32 i = 0; i < count && at + 2 < sizeof text; ++i) {
            if (i != 0 && (count - i) % 3 == 0) {
                text[at++] = ' ';
            }
            text[at++] = digits[i];
        }
        return *this;
    }
};

inline bool join_path(const char* drawer, const char* name, char (&out)[Dos::kMaxPath]) {
    u32 at = 0;
    const u32 drawer_len = text_length(drawer);
    const bool separator = drawer_len != 0 && drawer[drawer_len - 1] != ':' &&
                           drawer[drawer_len - 1] != '/';
    const u32 needed = drawer_len + (separator ? 1 : 0) + text_length(name);
    if (needed + 1 > Dos::kMaxPath) {
        return false;
    }
    for (u32 i = 0; i < drawer_len; ++i) {
        out[at++] = drawer[i];
    }
    if (separator) {
        out[at++] = '/';
    }
    for (u32 i = 0; name[i] != '\0'; ++i) {
        out[at++] = name[i];
    }
    out[at] = '\0';
    return true;
}

// The path of the .info beside the object at path.
inline bool info_path(const char* path, char (&out)[Dos::kMaxPath]) {
    const u32 length = text_length(path);
    if (length + sizeof ".info" > Dos::kMaxPath) {
        return false;
    }
    copy_text(out, sizeof out, path);
    copy_text(out + length, sizeof ".info", ".info");
    return true;
}

// Whether path names root or something in it.
inline bool at_or_below(const char* path, const char* root) {
    u32 i = 0;
    while (root[i] != '\0' && upper_ascii(path[i]) == upper_ascii(root[i])) {
        ++i;
    }
    return root[i] == '\0' && (path[i] == '\0' || path[i] == '/');
}

inline bool is_volume_root(const char* path) {
    const u32 length = text_length(path);
    return length != 0 && path[length - 1] == ':';
}

// The first 31 characters of entry without its ".info" suffix.
inline void file_stem(const char* entry, char (&out)[32]) {
    u32 length = text_length(entry);
    length = length >= 5 ? length - 5 : 0;
    if (length > 31) {
        length = 31;
    }
    for (u32 i = 0; i < length; ++i) {
        out[i] = entry[i];
    }
    out[length] = '\0';
}

struct IconArt {
    u32 render = 0;
    u32 select = 0;
    i32 left = 0;
    i32 top = 0;
    i32 width = 0;
    i32 height = 0;
};

// A colour icon's images take the place of the planar Image, whose size may
// be another.
inline IconArt art_of(Bus& b, u32 object, const Icon* icons) {
    IconArt art;
    if (object == 0) {
        return art;
    }
    const u32 gadget = object + do_Gadget;
    art.render = b.r32(gadget + ndk::gg_GadgetRender);
    art.select = b.r32(gadget + ndk::gg_SelectRender);
    if (art.render != 0) {
        art.left = static_cast<i16>(b.r16(art.render + im_LeftEdge));
        art.top = static_cast<i16>(b.r16(art.render + im_TopEdge));
        art.width = static_cast<i16>(b.r16(art.render + im_Width));
        art.height = static_cast<i16>(b.r16(art.render + im_Height));
    }
    if (icons != nullptr && icons->colour_size(object, art.width, art.height)) {
        art.left = 0;
        art.top = 0;
    }
    return art;
}

// The window's clip Region in its layer while the Workbench draws, and
// the layer's own region back after: Intuition draws the frame through the
// same layer.
class InnerClip {
public:
    InnerClip(Machine& m, u32 rp, u32 region) : machine_(m) {
        if (rp == 0 || region == 0) {
            return;
        }
        Bus b(machine_);
        layer_ = b.r32(rp + ndk::rp_Layer);
        if (!b.ok() || layer_ == 0) {
            layer_ = 0;
            return;
        }
        old_ = b.r32(layer_ + ndk::ly_ClipRegion);
        b.w32(layer_ + ndk::ly_ClipRegion, region);
    }
    ~InnerClip() {
        if (layer_ != 0) {
            Bus b(machine_);
            b.w32(layer_ + ndk::ly_ClipRegion, old_);
        }
    }
    InnerClip(const InnerClip&) = delete;
    InnerClip& operator=(const InnerClip&) = delete;

private:
    Machine& machine_;
    u32 layer_ = 0;
    u32 old_ = 0;
};

// The slot of the vector at lvo, as make_native_library fills them.
constexpr u32 slot_of(u32 lvo) { return lvo / ndk::LIB_VECTSIZE - 1; }

inline Rect inner_area(const Workbench::DrawerWindow& w) {
    return Rect{w.inner_left, w.inner_top, w.inner_left + w.inner_width - 1,
                w.inner_top + w.inner_height - 1};
}

}

struct WorkbenchNatives {
    static Workbench& of(void* ctx) { return *static_cast<Workbench*>(ctx); }

    static void update_workbench(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).update_workbench_body(m.cpu.a[0]) ? ndk::DOSTRUE
                                                                       : ndk::DOSFALSE);
    }

    static void quote_workbench(void*, Machine& m) { native::set_result(m, ndk::DOSTRUE); }

    static void start_workbench(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).start_body(m.cpu.d[0], m.cpu.d[1]));
    }

    static void start_task_12(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).start_task_12());
    }

    static void start_task_13(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).start_task_13());
    }

    // AddAppWindowA: d0 id, d1 userdata, a0 window, a1 msgport, a2 tags.
    static void add_app_window(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).add_app_window_body(m.cpu.d[0], m.cpu.d[1], m.cpu.a[0],
                                                          m.cpu.a[1], m.cpu.a[2]));
    }

    // Each Remove call gives TRUE for a handle its Add call handed out.
    static void remove_app_window(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).remove_app_window_body(m.cpu.a[0]) ? 1 : 0);
    }

    // AddAppIconA: d0 id, d1 userdata, a0 text, a1 msgport, a2 lock, a3
    // diskobj, a4 tags.
    static void add_app_icon(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).add_app_icon_body(m.cpu.d[0], m.cpu.d[1], m.cpu.a[0],
                                                        m.cpu.a[1], m.cpu.a[2], m.cpu.a[3],
                                                        m.cpu.a[4]));
    }

    static void remove_app_icon(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).remove_app_icon_body(m.cpu.a[0]) ? 1 : 0);
    }

    static void add_app_menu_item(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).add_app_menu_item_body(m.cpu.d[0], m.cpu.d[1], m.cpu.a[0],
                                                             m.cpu.a[1], m.cpu.a[2]));
    }

    static void remove_app_menu_item(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).remove_app_menu_item_body(m.cpu.a[0]) ? 1 : 0);
    }

    static void wb_config(void* ctx, Machine& m) {
        native::set_result(m, of(ctx).wb_config_body(m.cpu.d[0], m.cpu.d[1]));
    }

    static void wb_info(void*, Machine& m) { native::set_result(m, 0); }
};

}
