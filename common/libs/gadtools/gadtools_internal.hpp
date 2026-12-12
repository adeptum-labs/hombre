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

#include "gadtools.hpp"

#include "../chrome.hpp"
#include "../chrome_amiga.hpp"
#include "../chrome_skins.hpp"
#include "../intuition/intuition.hpp"
#include "../sysimage.hpp"

#include "../gfx.hpp"
#include "../graphics/graphics.hpp"
#include "../utility/utility.hpp"

namespace hombre {

using m68k::Machine;
using native::Bus;
using native::LogLine;
using namespace gadtools_defs;

// What the parts of gadtools.library share.
namespace gadtools_detail {

// The private VisualInfo: the screen, the TextAttr of its font, that font
// held open, and a mark that tells one from any other pointer.
inline constexpr u32 vi_Screen = 0;
inline constexpr u32 vi_TextAttr = 4;
inline constexpr u32 vi_Font = 8;
inline constexpr u32 vi_Magic = 12;
inline constexpr u32 kVisualInfoBytes = 16;
inline constexpr u32 kVisualInfoMagic = 0x47545649;  // "GTVI"

// struct Gadget
inline constexpr u32 gg_NextGadget = 0;
inline constexpr u32 gg_Flags = 12;
inline constexpr u16 GFLG_GADGHNONE = 3;

// Every gadget gadtools makes is a struct Gadget followed by what gadtools
// keeps of it: its kind, the label and its placement, the text or number
// it shows, whether it has a frame, and a copy of its text it owns.
inline constexpr u32 gt_Kind = 44;
inline constexpr u32 gt_Place = 46;
inline constexpr u32 gt_Label = 48;
inline constexpr u32 gt_Text = 52;
inline constexpr u32 gt_Number = 56;
inline constexpr u32 gt_Options = 60;
inline constexpr u32 gt_Underscore = 62;
inline constexpr u32 gt_CopyBytes = 64;
// A cycle gadget's number of labels, a palette's number of colours, the
// most characters a string or integer gadget takes.
inline constexpr u32 gt_Count = 68;
inline constexpr u32 gt_ColorOffset = 70;
inline constexpr u32 gt_ColorTable = 72;
inline constexpr u32 gt_IndicatorWidth = 76;
inline constexpr u32 gt_IndicatorHeight = 78;
// A string gadget's StringInfo, whose buffer is the text copy.
inline constexpr u32 gt_StringInfo = 80;
// A scroller's PropInfo, which Intuition moves.
inline constexpr u32 gt_PropInfo = gt_StringInfo + ndk::StringInfo_SIZEOF;
// A list view is four gadgets in a row: its scroller, the arrow that moves
// it up, the one that moves it down, and last the list itself, which is
// the gadget CreateGadgetA returns. Each of the three parts knows the list
// it belongs to; the list knows its scroller, the string gadget that shows
// its selected label, an ordinal still to be scrolled into view, the height
// of a row and the width of the scroller.
inline constexpr u32 gt_Owner = gt_PropInfo + ndk::PropInfo_SIZEOF + 2;
inline constexpr u32 gt_Scroller = gt_Owner + 4;
inline constexpr u32 gt_Show = gt_Scroller + 4;
inline constexpr u32 gt_MakeVisible = gt_Show + 4;
inline constexpr u32 gt_RowHeight = gt_MakeVisible + 4;
inline constexpr u32 gt_Spacing = gt_RowHeight + 2;
inline constexpr u32 gt_ScrollWidth = gt_Spacing + 2;
// The font of the gadget's label and text, held open until FreeGadgets;
// 0 for the built-in one. A string gadget's StringExtend names it to
// Intuition, which draws the cursor.
inline constexpr u32 gt_Font = gt_ScrollWidth + 2;
inline constexpr u32 gt_StringExtend = gt_Font + 4;
// How a slider shows its level: the format string and the display function
// the program gave, the one argument the format takes, the characters its
// field holds and where the field is placed.
inline constexpr u32 gt_LevelFormat = gt_StringExtend + ndk::StringExtend_SIZEOF;
inline constexpr u32 gt_LevelFunc = gt_LevelFormat + 4;
inline constexpr u32 gt_LevelArg = gt_LevelFunc + 4;
inline constexpr u32 gt_LevelLen = gt_LevelArg + 4;
inline constexpr u32 gt_LevelPlace = gt_LevelLen + 2;
inline constexpr u32 kGadgetBytes = gt_LevelPlace + 2;
inline constexpr u32 kMaxCycleLabels = 256;
inline constexpr u32 kMaxPaletteColors = 256;
inline constexpr u16 kOptBorder = 0x1;
inline constexpr u16 kOptScaled = 0x4;

// The parts of a list view, which no program asks for.
inline constexpr u32 kListScrollerKind = 0x80;
inline constexpr u32 kListUpKind = 0x81;
inline constexpr u32 kListDownKind = 0x82;

// The tags of the gadgets gadtools makes.
inline constexpr u32 GA_Disabled = 0x8003000E;
inline constexpr u32 GTTX_CopyText = 0x8008000C;
inline constexpr u32 GTNM_Number = 0x8008000D;
inline constexpr u32 GTCB_Scaled = 0x80080044;
inline constexpr u32 GTCY_Labels = 0x8008000E;
inline constexpr u32 GTCY_Active = 0x8008000F;
inline constexpr u32 GTPA_Depth = 0x80080010;
inline constexpr u32 GTPA_Color = 0x80080011;
inline constexpr u32 GTPA_ColorOffset = 0x80080012;
inline constexpr u32 GTPA_IndicatorWidth = 0x80080013;
inline constexpr u32 GTPA_IndicatorHeight = 0x80080014;
inline constexpr u32 GTPA_NumColors = 0x80080046;
inline constexpr u32 GTPA_ColorTable = 0x80080052;
inline constexpr u32 GTSC_Top = 0x80080015;
inline constexpr u32 GTSC_Total = 0x80080016;
inline constexpr u32 GTSC_Visible = 0x80080017;
inline constexpr u32 PGA_Freedom = 0x80031001;
inline constexpr u32 LORIENT_HORIZ = 1;
// A scroller keeps its total where a palette keeps its colour table, how
// much shows where a palette keeps its count, and its orientation where a
// palette keeps its colour offset.
inline constexpr u32 gt_Total = 72;
inline constexpr u32 gt_Visible = 68;
inline constexpr u32 gt_Freedom = 70;
inline constexpr u32 kDefaultMaxChars = 64;
inline constexpr u32 kDefaultIntMaxChars = 10;
// A slider is a scroller over its levels: its level where a scroller keeps
// its top, its maximum where a scroller keeps its total, and its minimum,
// a WORD, where a palette keeps its indicator width.
inline constexpr u32 gt_Min = 76;
inline constexpr u32 GTSL_Min = 0x80080026;
inline constexpr u32 GTSL_Max = 0x80080027;
inline constexpr u32 GTSL_Level = 0x80080028;
inline constexpr u32 GTSL_MaxLevelLen = 0x80080029;
inline constexpr u32 GTSL_LevelFormat = 0x8008002A;
inline constexpr u32 GTSL_LevelPlace = 0x8008002B;
inline constexpr u32 GTSL_DispFunc = 0x8008002C;
inline constexpr u32 kDefaultSliderMax = 15;
// A list view keeps its struct List where a text display keeps its text,
// its selected ordinal, ~0 for none, where a number keeps its number, its
// top ordinal where a scroller keeps its total, and the number of rows it
// shows where a scroller keeps how much shows.
inline constexpr u32 GTLV_Top = 0x80080005;
inline constexpr u32 GTLV_ReadOnly = 0x80080007;
inline constexpr u32 GTLV_ScrollWidth = 0x80080008;
inline constexpr u32 LAYOUTA_Spacing = 0x80038002;
inline constexpr u16 kOptReadOnly = 0x2;
// GTLV_ShowSelected was given: the selected row shows in the fill pens.
inline constexpr u16 kOptShowSelected = 0x8;
// The size of a button not scaled, MX_WIDTH by MX_HEIGHT.
inline constexpr u32 kMxWidth = 17;
inline constexpr u32 kMxHeight = 9;
inline constexpr u32 kMaxListNodes = 4096;
inline constexpr u32 kNoOrdinal = 0xFFFFFFFF;
inline constexpr u32 kDefaultScrollWidth = 16;
// The largest arrow, in pixels, painted in the look of the sliders' knobs.
inline constexpr u32 kMaxArrowPixels = 64 * 16;
inline constexpr u32 GTTX_Border = 0x80080039;
inline constexpr u32 GTNM_Border = 0x8008003A;
inline constexpr u32 GT_Underscore = 0x80080040;

// The 3.1 default pens of a pressed button: FILLPEN and FILLTEXTPEN.
inline constexpr u32 kFillPen = 3;
inline constexpr u32 kFillTextPen = 2;
inline constexpr u32 kTextPen = 1;
inline constexpr u32 kBackgroundPen = 0;

// The 3.1 default pens of a bevel box: SHINEPEN and SHADOWPEN.
inline constexpr u32 kShinePen = 2;
inline constexpr u32 kShadowPen = 1;

// Gadget chains a walk visits at most.
inline constexpr u32 kMaxChain = 1024;
inline constexpr u32 kMaxTags = 256;

// struct NewMenu and its types and flags.
inline constexpr u32 nm_Type = 0;
inline constexpr u32 nm_Label = 2;
inline constexpr u32 nm_CommKey = 6;
inline constexpr u32 nm_Flags = 10;
inline constexpr u32 nm_MutualExclude = 12;
inline constexpr u32 nm_UserData = 16;
inline constexpr u32 NewMenu_SIZEOF = 20;
inline constexpr u8 NM_END = 0;
inline constexpr u8 NM_TITLE = 1;
inline constexpr u8 NM_ITEM = 2;
inline constexpr u8 NM_SUB = 3;
inline constexpr u8 MENU_IMAGE = 0x80;
inline constexpr u32 NM_BARLABEL = 0xFFFFFFFF;
inline constexpr u16 NM_MENUDISABLED = 0x0001;
inline constexpr u16 NM_ITEMDISABLED = 0x0010;


// The pens, draw mode, pen position and area pattern of a RastPort, put
// back when it goes: gadgets draw through the window's RastPort, whose
// state belongs to the program, and are drawn solid.
class RastPortState {
public:
    RastPortState(Bus& b, u32 rp)
        : b_(b),
          rp_(rp),
          fg_(b.r8(rp + ndk::rp_FgPen)),
          bg_(b.r8(rp + ndk::rp_BgPen)),
          mode_(b.r8(rp + ndk::rp_DrawMode)),
          x_(b.r16(rp + ndk::rp_cp_x)),
          y_(b.r16(rp + ndk::rp_cp_y)),
          pattern_(b.r32(rp + ndk::rp_AreaPtrn)) {
        b.w32(rp + ndk::rp_AreaPtrn, 0);
    }
    ~RastPortState() {
        b_.w8(rp_ + ndk::rp_FgPen, fg_);
        b_.w8(rp_ + ndk::rp_BgPen, bg_);
        b_.w8(rp_ + ndk::rp_DrawMode, mode_);
        b_.w16(rp_ + ndk::rp_cp_x, x_);
        b_.w16(rp_ + ndk::rp_cp_y, y_);
        b_.w32(rp_ + ndk::rp_AreaPtrn, pattern_);
    }
    RastPortState(const RastPortState&) = delete;
    RastPortState& operator=(const RastPortState&) = delete;

private:
    Bus& b_;
    u32 rp_;
    u32 fg_;
    u32 bg_;
    u32 mode_;
    u32 x_;
    u32 y_;
    u32 pattern_;
};

// The nodes of the struct List at list, at most kMaxListNodes.
inline u32 list_count(Bus& b, u32 list) {
    u32 count = 0;
    if (list == 0) {
        return 0;
    }
    for (u32 node = b.r32(list); node != 0 && b.r32(node) != 0 && count < kMaxListNodes &&
                                 b.ok();
         node = b.r32(node)) {
        ++count;
    }
    return count;
}


// The slot of the vector at lvo, as make_native_library fills them.
inline constexpr u32 slot_of(u32 lvo) { return lvo / ndk::LIB_VECTSIZE - 1; }

inline u32 format_number(i32 value, char* out) {
    char digits[12];
    u32 n = 0;
    u32 magnitude = value < 0 ? static_cast<u32>(-(value + 1)) + 1 : static_cast<u32>(value);
    do {
        digits[n++] = static_cast<char>('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude != 0);
    u32 at = 0;
    if (value < 0) {
        out[at++] = '-';
    }
    while (n > 0) {
        out[at++] = digits[--n];
    }
    return at;
}

}

using namespace gadtools_detail;

struct GadToolsNatives {
    using MenuFont = GadTools::MenuFont;

    static GadTools& of(void* ctx) { return *static_cast<GadTools*>(ctx); }

    static void set_integer_number(GadTools& g, Bus& b, u32 gadget, i32 value);

    static void get_visual_info(void* ctx, Machine& m);

    static void release_visual_info(GadTools& g, Bus& b, u32 vi);

    static void free_visual_info(void* ctx, Machine& m);

    static void release_program_visual_info(void* ctx, u32 vi);

    static void create_context(void* ctx, Machine& m);

    static u32 make_context(GadTools& g, Bus& b, u32 list);

    static void free_gadgets(void* ctx, Machine& m);

    static void drop_gadgets(GadTools& g, Bus& b, u32 gadget);

    static void drop_text_copy(GadTools& g, Bus& b, u32 gadget);

    static void set_text(GadTools& g, Bus& b, u32 gadget, u32 text, bool copy);

    static void apply_tags(GadTools& g, Bus& b, u32 gadget, u32 tags, bool creating,
                           u32 window = 0);

    static void sync_list(Bus& b, u32 gadget);

    static void show_selected(GadTools& g, Bus& b, u32 window, u32 gadget);

    static u32 make_list_parts(GadTools& g, Bus& b, u32 gadget);

    static void scroller_span(Bus& b, u32 gadget, u64& top, u64& total, u64& visible);

    static void sync_scroller(Bus& b, u32 gadget);

    static void create_gadget(void* ctx, Machine& m);

    static void lay_out_mx(GadTools& g, Bus& b, u32 gadget, u32 font);

    static u32 make_gadget(GadTools& g, Bus& b, u32 kind, u32 previous, u32 ng, u32 tags);

    static void set_gadget_attrs(void* ctx, Machine& m);

    static void set_attrs(GadTools& g, Bus& b, u32 gadget, u32 window, u32 tags);

    static void get_gadget_attrs(void*, Machine& m);

    static u32 label_length(Bus& b, u32 label);

    static void create_menus(void* ctx, Machine& m);

    static void free_menus(void* ctx, Machine& m);

    static u32 label_width(GadTools& g, Bus& b, u32 label, u32 font);

    static u32 layout_items(GadTools& g, Bus& b, u32 first, i32 left, i32 top,
                            const MenuFont& font);

    static MenuFont menu_font(GadTools& g, Bus& b, u32 vi, u32 tags, u32& opened);

    static void layout_menus(void* ctx, Machine& m);

    static void layout_menu_items(void* ctx, Machine& m);

    static void get_imsg(void* ctx, Machine& m);

    static void reply_imsg(void* ctx, Machine& m);

    static void filter_imsg(void*, Machine& m) { native::set_result(m, m.cpu.a[1]); }

    static void post_filter_imsg(void*, Machine& m) { native::set_result(m, m.cpu.a[1]); }

    static void refresh_window(void* ctx, Machine& m);

    static void draw_gadgets(GadTools& g, Bus& b, u32 window);

    static void begin_refresh(void* ctx, Machine& m);

    static void end_refresh(void* ctx, Machine& m);

    static void refresh_call(void* ctx, Machine& m, u32 lvo);

    static void draw_bevel_box(void* ctx, Machine& m);
};

// gadtools' gated functions.
inline constexpr FunctionDef kCreateGadgetA{gadtools_lvo::CreateGadgetA, "CreateGadgetA",
                                            GadToolsNatives::create_gadget, 4,
                                            {Reg::D0, Reg::A0, Reg::A1, Reg::A2}, false, 0, false};
inline constexpr FunctionDef kFreeGadgets{gadtools_lvo::FreeGadgets, "FreeGadgets",
                                          GadToolsNatives::free_gadgets, 1, {Reg::A0}, false, 0,
                                          true};
inline constexpr FunctionDef kGT_SetGadgetAttrsA{gadtools_lvo::GT_SetGadgetAttrsA,
                                                 "GT_SetGadgetAttrsA",
                                                 GadToolsNatives::set_gadget_attrs, 4,
                                                 {Reg::A0, Reg::A1, Reg::A2, Reg::A3}, false, 0,
                                                 false};
inline constexpr FunctionDef kCreateMenusA{gadtools_lvo::CreateMenusA, "CreateMenusA",
                                           GadToolsNatives::create_menus, 2, {Reg::A0, Reg::A1},
                                           false, 0, false};
inline constexpr FunctionDef kLayoutMenusA{gadtools_lvo::LayoutMenusA, "LayoutMenusA",
                                           GadToolsNatives::layout_menus, 3,
                                           {Reg::A0, Reg::A1, Reg::A2}, false, 0, true};
inline constexpr FunctionDef kGT_RefreshWindow{gadtools_lvo::GT_RefreshWindow, "GT_RefreshWindow",
                                               GadToolsNatives::refresh_window, 2,
                                               {Reg::A0, Reg::A1}, false, 0, true};
inline constexpr FunctionDef kCreateContext{gadtools_lvo::CreateContext, "CreateContext",
                                            GadToolsNatives::create_context, 1, {Reg::A0}, false, 0,
                                            false};

}
