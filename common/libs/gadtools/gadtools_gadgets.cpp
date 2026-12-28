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

#include "gadtools_internal.hpp"

#include "../utility/utility.hpp"

namespace hombre {

using namespace gadtools_detail;

namespace {

// struct Gadget
constexpr u16 GFLG_GADGHNONE = 3;

// Every gadget gadtools makes is a struct Gadget followed by what gadtools
// keeps of it: its kind, the label and its placement, the text or number
// it shows, whether it has a frame, and a copy of its text it owns.
constexpr u32 gt_CopyBytes = 64;
// How a slider shows its level: the format string and the display function
// the program gave, the one argument the format takes, the characters its
// field holds and where the field is placed.
constexpr u32 kGadgetBytes = gt_CallBack + 4;
constexpr u32 kMaxCycleLabels = 256;
constexpr u32 kMaxPaletteColors = 256;
constexpr u16 kOptScaled = 0x4;

// The tags of the gadgets gadtools makes.
constexpr u32 GA_Disabled = 0x8003000E;
constexpr u32 GA_TabCycle = 0x80030024;
constexpr u32 GTTX_CopyText = 0x8008000C;
constexpr u32 GTNM_Number = 0x8008000D;
constexpr u32 GTCB_Scaled = 0x80080044;
constexpr u32 GTCY_Labels = 0x8008000E;
constexpr u32 GTCY_Active = 0x8008000F;
constexpr u32 GTPA_Depth = 0x80080010;
constexpr u32 GTPA_Color = 0x80080011;
constexpr u32 GTPA_ColorOffset = 0x80080012;
constexpr u32 GTPA_IndicatorWidth = 0x80080013;
constexpr u32 GTPA_IndicatorHeight = 0x80080014;
constexpr u32 GTPA_NumColors = 0x80080046;
constexpr u32 GTPA_ColorTable = 0x80080052;
constexpr u32 GTSC_Top = 0x80080015;
constexpr u32 GTSC_Total = 0x80080016;
constexpr u32 GTSC_Visible = 0x80080017;
constexpr u32 GTSC_Arrows = 0x8008003B;
constexpr u32 GA_Immediate = 0x80030015;
constexpr u32 GA_RelVerify = 0x80030016;
constexpr u32 PGA_Freedom = 0x80031001;
// A scroller keeps its total where a palette keeps its colour table, how
// much shows where a palette keeps its count, and its orientation where a
// palette keeps its colour offset.
constexpr u32 kDefaultMaxChars = 64;
constexpr u32 kDefaultIntMaxChars = 10;
// A slider is a scroller over its levels: its level where a scroller keeps
// its top, its maximum where a scroller keeps its total, and its minimum,
// a WORD, where a palette keeps its indicator width.
constexpr u32 GTSL_Min = 0x80080026;
constexpr u32 GTSL_Max = 0x80080027;
constexpr u32 GTSL_Level = 0x80080028;
constexpr u32 GTSL_MaxLevelLen = 0x80080029;
constexpr u32 GTSL_LevelFormat = 0x8008002A;
constexpr u32 GTSL_LevelPlace = 0x8008002B;
constexpr u32 GTSL_DispFunc = 0x8008002C;
constexpr u32 kDefaultSliderMax = 15;
// A list view keeps its struct List where a text display keeps its text,
// its selected ordinal, ~0 for none, where a number keeps its number, its
// top ordinal where a scroller keeps its total, and the number of rows it
// shows where a scroller keeps how much shows.
constexpr u32 GTLV_Top = 0x80080005;
constexpr u32 GTLV_ReadOnly = 0x80080007;
constexpr u32 GTLV_ScrollWidth = 0x80080008;
constexpr u32 GTLV_CallBack = 0x80080053;
constexpr u32 GTLV_MaxPen = 0x80080054;
constexpr u32 LAYOUTA_Spacing = 0x80038002;
// The size of a button not scaled, MX_WIDTH by MX_HEIGHT.
constexpr u32 kMxWidth = 17;
constexpr u32 kMxHeight = 9;
constexpr u32 kDefaultScrollWidth = 16;
// The largest arrow, in pixels, painted in the look of the sliders' knobs.
constexpr u32 GTTX_Border = 0x80080039;
constexpr u32 GTNM_Border = 0x8008003A;
constexpr u32 GT_Underscore = 0x80080040;

// gadtools' gated functions.
constexpr FunctionDef kCreateGadgetA{gadtools_lvo::CreateGadgetA, "CreateGadgetA",
                                     GadToolsNatives::create_gadget, 4,
                                     {Reg::D0, Reg::A0, Reg::A1, Reg::A2}, false, 0, false};
constexpr FunctionDef kFreeGadgets{gadtools_lvo::FreeGadgets, "FreeGadgets",
                                   GadToolsNatives::free_gadgets, 1, {Reg::A0}, false, 0, true};
constexpr FunctionDef kGT_SetGadgetAttrsA{gadtools_lvo::GT_SetGadgetAttrsA,
                                          "GT_SetGadgetAttrsA",
                                          GadToolsNatives::set_gadget_attrs, 4,
                                          {Reg::A0, Reg::A1, Reg::A2, Reg::A3}, false, 0,
                                          false};
constexpr FunctionDef kGT_RefreshWindow{gadtools_lvo::GT_RefreshWindow, "GT_RefreshWindow",
                                        GadToolsNatives::refresh_window, 2, {Reg::A0, Reg::A1},
                                        false, 0, true};
constexpr FunctionDef kCreateContext{gadtools_lvo::CreateContext, "CreateContext",
                                     GadToolsNatives::create_context, 1, {Reg::A0}, false, 0,
                                     false};

// A set of radio buttons keeps its labels where a cycle gadget does, how
// many there are in its count and the chosen one in its number. Its rows
// are spaced by GTMX_Spacing added to the font's height, or by
// LAYOUTA_Spacing added to a button's; the space given is kept where a
// list view keeps its spacing, the distance from row to row where a list
// view keeps its row height, and the place of its title, 0 for none,
// where a slider keeps the place of its level.
constexpr u32 GTMX_Labels = 0x80080009;
constexpr u32 GTMX_Active = 0x8008000A;
constexpr u32 GTMX_Spacing = 0x8008003D;
constexpr u32 GTMX_Scaled = 0x80080045;
constexpr u32 GTMX_TitlePlace = 0x80080047;
constexpr u16 kOptFontSpacing = 0x10;
constexpr u16 kOptImageSpacing = 0x20;
// The height of each of a list view's two arrows.
constexpr i32 kListArrowHeight = 10;

// The node of the given ordinal of the struct List at list, 0 past its end.
u32 list_node(Bus& b, u32 list, u32 ordinal) {
    if (list == 0 || ordinal >= kMaxListNodes) {
        return 0;
    }
    u32 node = b.r32(list);
    for (u32 i = 0; node != 0 && b.r32(node) != 0 && b.ok(); node = b.r32(node), ++i) {
        if (i == ordinal) {
            return node;
        }
    }
    return 0;
}

}

// The context gadget: an inert, empty gadget at the head of the list.
void GadToolsNatives::create_context(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).create_context_body(m.cpu.a[0]));
}

u32 GadToolsNatives::make_context(GadTools& g, Bus& b, u32 list) {
    const u32 gadget = g.exec_->alloc_mem(kGadgetBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (gadget == 0) {
        return 0;
    }
    b.w16(gadget + gg_Flags, GFLG_GADGHNONE);
    b.w16(gadget + ndk::gg_GadgetType, ndk::GTYP_GADTOOLS | ndk::GTYP_BOOLGADGET);
    b.w16(gadget + gt_Kind, GENERIC_KIND);
    if (list != 0) {
        b.w32(list, gadget);
    }
    return b.ok() ? gadget : 0;
}

// Frees a list made by CreateContext and CreateGadgetA.
void GadToolsNatives::free_gadgets(void* ctx, Machine& m) {
    of(ctx).free_gadgets_body(m.cpu.a[0]);
}

void GadToolsNatives::drop_gadgets(GadTools& g, Bus& b, u32 gadget) {
    for (u32 i = 0; gadget != 0 && i < kMaxChain && b.ok(); ++i) {
        const u32 next = b.r32(gadget + gg_NextGadget);
        // A gadget of the program's own in the chain is its to free.
        if ((b.r16(gadget + ndk::gg_GadgetType) & ndk::GTYP_GADTOOLS) != 0) {
            g.forget_hooked_list(gadget);
            drop_text_copy(g, b, gadget);
            g.graphics_->close_font(b.r32(gadget + gt_Font));
            g.exec_->free_mem(gadget, kGadgetBytes);
        }
        gadget = next;
    }
}

void GadToolsNatives::drop_text_copy(GadTools& g, Bus& b, u32 gadget) {
    const u32 bytes = b.r32(gadget + gt_CopyBytes);
    const u32 text = b.r32(gadget + gt_Text);
    if (b.ok() && bytes != 0 && text != 0) {
        g.exec_->free_mem(text, bytes);
    }
    b.w32(gadget + gt_CopyBytes, 0);
}

// GTTX_Text: the text the gadget shows; with GTTX_CopyText gadtools
// keeps a copy of its own.
// A string gadget's copy is its buffer, at least kDefaultMaxChars long
// and there even for no text.
void GadToolsNatives::set_text(GadTools& g, Bus& b, u32 gadget, u32 text, bool copy) {
    drop_text_copy(g, b, gadget);
    const u32 kind = b.r16(gadget + gt_Kind);
    const bool buffer = kind == STRING_KIND || kind == INTEGER_KIND;
    if (!copy || (text == 0 && !buffer)) {
        b.w32(gadget + gt_Text, text);
        return;
    }
    const u32 length = text != 0 ? label_length(b, text) : 0;
    const u32 max_chars = kind == INTEGER_KIND ? b.r16(gadget + gt_Count) + 1 : 0;
    const u32 undo = kind == INTEGER_KIND ? max_chars : 0;
    // A string gadget holds GTST_MaxChars characters and the NUL after
    // them, 64 with it unless the tag says otherwise.
    const u32 string_chars =
        kind == STRING_KIND && b.r16(gadget + gt_Count) != 0 ? b.r16(gadget + gt_Count) + 1
                                                             : kDefaultMaxChars;
    u32 bytes = buffer && length + 1 < string_chars ? string_chars : length + 1;
    bytes = bytes < max_chars ? max_chars : bytes;
    const u32 at = g.exec_->alloc_mem(bytes + undo, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (at == 0) {
        b.w32(gadget + gt_Text, 0);
        return;
    }
    for (u32 i = 0; i < length; ++i) {
        b.w8(at + i, b.r8(text + i));
    }
    b.w32(gadget + gt_Text, at);
    b.w32(gadget + gt_CopyBytes, bytes + undo);
    if (buffer) {
        const u32 si = gadget + gt_StringInfo;
        b.w32(si + ndk::si_Buffer, at);
        b.w32(si + ndk::si_UndoBuffer, undo != 0 ? at + bytes : 0);
        b.w16(si + ndk::si_MaxChars, kind == INTEGER_KIND ? max_chars : bytes);
        b.w16(si + ndk::si_NumChars, length);
        b.w16(si + ndk::si_BufferPos, length);
        b.w16(si + ndk::si_DispPos, 0);
        b.w32(gadget + ndk::gg_SpecialInfo, si);
    }
}

// The tags a gadget takes at CreateGadgetA and GT_SetGadgetAttrsA.
void GadToolsNatives::apply_tags(GadTools& g, Bus& b, u32 gadget, u32 tags, bool creating,
                                 u32 window) {
    bool copy = false;
    u32 text = 0;
    bool has_text = false;
    bool selection = false;
    u32 budget = tags::kMaxTagItems;
    while (const u32 item = tags::next(b, tags, budget)) {
        const u32 tag = b.r32(item);
        const u32 data = b.r32(item + 4);
        const u16 options = static_cast<u16>(b.r16(gadget + gt_Options));
        switch (tag) {
        case GA_Disabled: {
            const u32 flags = b.r16(gadget + gg_Flags);
            b.w16(gadget + gg_Flags,
                  data != 0 ? flags | ndk::GFLG_DISABLED : flags & ~ndk::GFLG_DISABLED);
            break;
        }
        case GA_TabCycle:
            if (creating && (b.r16(gadget + gt_Kind) == STRING_KIND ||
                             b.r16(gadget + gt_Kind) == INTEGER_KIND)) {
                const u32 flags = b.r16(gadget + gg_Flags);
                b.w16(gadget + gg_Flags,
                      data != 0 ? flags | ndk::GFLG_TABCYCLE : flags & ~ndk::GFLG_TABCYCLE);
            }
            break;
        case GTTX_Text:
            text = data;
            has_text = true;
            break;
        case GTTX_CopyText:
            copy = creating && data != 0;
            break;
        case GTCB_Checked: {
            const u32 flags = b.r16(gadget + gg_Flags);
            b.w16(gadget + gg_Flags,
                  data != 0 ? flags | ndk::GFLG_SELECTED : flags & ~ndk::GFLG_SELECTED);
            break;
        }
        case GTCB_Scaled:
        case GTMX_Scaled:
            if (creating) {
                b.w16(gadget + gt_Options,
                      data != 0 ? options | kOptScaled : options & ~kOptScaled);
            }
            break;
        case GTNM_Number:
        case GTCY_Active:
        case GTMX_Active:
        case GTPA_Color:
            b.w32(gadget + gt_Number, data);
            break;
        case GTMX_Labels:
            if (creating) {
                u32 count = 0;
                while (data != 0 && count < kMaxCycleLabels &&
                       b.r32(data + count * 4) != 0 && b.ok()) {
                    ++count;
                }
                b.w32(gadget + gt_Text, data);
                b.w16(gadget + gt_Count, count);
            }
            break;
        case GTMX_Spacing:
            if (creating) {
                b.w16(gadget + gt_Spacing, data > 0x7FFF ? 0x7FFF : data);
                b.w16(gadget + gt_Options, options | kOptFontSpacing);
            }
            break;
        case GTMX_TitlePlace:
            if (creating && (data & 0x1F) != 0) {
                b.w16(gadget + gt_LevelPlace, data & 0x1F);
            }
            break;
        case GTCY_Labels: {
            u32 count = 0;
            while (data != 0 && count < kMaxCycleLabels && b.r32(data + count * 4) != 0 &&
                   b.ok()) {
                ++count;
            }
            b.w32(gadget + gt_Text, data);
            b.w16(gadget + gt_Count, count);
            break;
        }
        case GTPA_Depth:
            b.w16(gadget + gt_Count, data < 8 ? 1u << data : kMaxPaletteColors);
            break;
        case GTPA_NumColors:
            b.w16(gadget + gt_Count, data < kMaxPaletteColors ? data : kMaxPaletteColors);
            break;
        case GTPA_ColorOffset:
            b.w16(gadget + gt_ColorOffset, data);
            break;
        case GTPA_ColorTable:
            b.w32(gadget + gt_ColorTable, data);
            break;
        case GTPA_IndicatorWidth:
            b.w16(gadget + gt_IndicatorWidth, data);
            break;
        case GTPA_IndicatorHeight:
            b.w16(gadget + gt_IndicatorHeight, data);
            break;
        case GTSC_Top:
            b.w32(gadget + gt_Number, data);
            break;
        case GTSC_Total:
            b.w32(gadget + gt_Total, data);
            break;
        case GTSL_Min:
            b.w16(gadget + gt_Min, data);
            break;
        case GTSL_Max:
            b.w32(gadget + gt_Total, data);
            break;
        case GTSL_Level:
            b.w32(gadget + gt_Number, data);
            break;
        case GTSL_MaxLevelLen:
            if (creating) {
                b.w16(gadget + gt_LevelLen, data < 0xFFFF ? data : 0xFFFF);
            }
            break;
        case GTSL_LevelFormat:
            if (creating) {
                b.w32(gadget + gt_LevelFormat, data);
            }
            break;
        case GTSL_LevelPlace:
            if (creating && (data & 0x1F) != 0) {
                b.w16(gadget + gt_LevelPlace, data & 0x1F);
            }
            break;
        case GTSL_DispFunc:
            if (creating) {
                b.w32(gadget + gt_LevelFunc, data);
            }
            break;
        case GTLV_Labels:
            // ~0 takes the list away while the caller changes it.
            b.w32(gadget + gt_Text, data == 0xFFFFFFFF ? 0 : data);
            break;
        case GTLV_Top:
            b.w32(gadget + gt_Total, data & 0xFFFF);
            break;
        case GTLV_MakeVisible:
            // Scrolled into view once the rows and the labels are known.
            b.w32(gadget + gt_MakeVisible, data & 0xFFFF);
            break;
        case GTLV_Selected:
            // An ordinal is a UWORD, and ~0 of one is no selection.
            b.w32(gadget + gt_Number, (data & 0xFFFF) == 0xFFFF ? kNoOrdinal : data & 0xFFFF);
            selection = true;
            break;
        case GTLV_ReadOnly:
            if (creating) {
                b.w16(gadget + gt_Options,
                      data != 0 ? options | kOptReadOnly : options & ~kOptReadOnly);
            }
            break;
        case GTLV_ShowSelected:
            if (creating) {
                b.w32(gadget + gt_Show, data);
                b.w16(gadget + gt_Options, options | kOptShowSelected);
            }
            break;
        case GTLV_ScrollWidth:
            if (creating && data != 0) {
                b.w16(gadget + gt_ScrollWidth, data > 0x7FFF ? 0x7FFF : data);
            }
            break;
        case GTLV_ItemHeight:
            if (creating && data != 0) {
                b.w16(gadget + gt_RowHeight, data > 0x7FFF ? 0x7FFF : data);
            }
            break;
        case GTLV_CallBack:
            if (creating) {
                b.w32(gadget + gt_CallBack, data);
            }
            break;
        case GTLV_MaxPen:
            // Rows are always drawn in all planes.
            break;
        case LAYOUTA_Spacing:
            // GTMX_Spacing wins over it.
            if (creating && (options & kOptFontSpacing) == 0) {
                b.w16(gadget + gt_Spacing, data > 0x7FFF ? 0x7FFF : data);
                b.w16(gadget + gt_Options, options | kOptImageSpacing);
            }
            break;
        case GTSC_Visible:
            b.w16(gadget + gt_Visible, data > 0xFFFF ? 0xFFFF : data);
            break;
        case GTSC_Arrows:
            if (creating && b.r16(gadget + gt_Kind) == SCROLLER_KIND) {
                b.w16(gadget + gt_ScrollWidth, data > 0x7FFF ? 0x7FFF : data);
            }
            break;
        case GA_Immediate:
            b.w16(gadget + gt_Options,
                  data != 0 ? options | kOptImmediate : options & ~kOptImmediate);
            break;
        case GA_RelVerify:
            b.w16(gadget + gt_Options,
                  data != 0 ? options | kOptRelVerify : options & ~kOptRelVerify);
            break;
        case PGA_Freedom:
            if (creating) {
                b.w16(gadget + gt_Freedom, data);
            }
            break;
        case GTST_String:
            // The string goes into the gadget's own buffer.
            text = data;
            has_text = true;
            copy = true;
            break;
        case GTIN_Number:
            b.w32(gadget + gt_Number, data);
            if (!creating && b.r16(gadget + gt_Kind) == INTEGER_KIND) {
                set_integer_number(g, b, gadget, static_cast<i32>(data));
            }
            break;
        case GTIN_MaxChars:
        case GTST_MaxChars:
            // A string and an integer gadget take either tag.
            if (creating) {
                b.w16(gadget + gt_Count, data < 0xFFFF ? data : 0xFFFE);
            }
            break;
        case GTTX_Border:
        case GTNM_Border:
            if (creating) {
                b.w16(gadget + gt_Options,
                      data != 0 ? options | kOptBorder : options & ~kOptBorder);
            }
            break;
        case GT_Underscore:
            if (creating) {
                b.w8(gadget + gt_Underscore, data & 0xFF);
            }
            break;
        default:
            break;
        }
    }
    if (has_text) {
        const bool keep_copy = copy || b.r32(gadget + gt_CopyBytes) != 0;
        set_text(g, b, gadget, text, keep_copy);
    }
    const u32 kind = b.r16(gadget + gt_Kind);
    if (kind == SCROLLER_KIND || kind == SLIDER_KIND) {
        sync_scroller(b, gadget);
    }
    // A list view being made has no rows to scroll or show yet.
    if (kind == LISTVIEW_KIND && !creating) {
        sync_list(b, gadget);
        if (selection) {
            show_selected(g, b, window, gadget);
        }
    }
}

// The top of a list view kept where its labels and rows allow, after
// an ordinal asked for was scrolled into view with as little movement
// as that takes, and its scroller made to match.
void GadToolsNatives::sync_list(Bus& b, u32 gadget) {
    const u32 count = list_count(b, b.r32(gadget + gt_Text));
    const u32 rows = b.r16(gadget + gt_Visible);
    u32 top = b.r32(gadget + gt_Total);
    const u32 wanted = b.r32(gadget + gt_MakeVisible);
    if (wanted != kNoOrdinal) {
        if (wanted < top) {
            top = wanted;
        } else if (rows != 0 && wanted >= top + rows) {
            top = wanted - rows + 1;
        }
        b.w32(gadget + gt_MakeVisible, kNoOrdinal);
    }
    const u32 last_top = count > rows ? count - rows : 0;
    top = top > last_top ? last_top : top;
    b.w32(gadget + gt_Total, top);
    const u32 scroller = b.r32(gadget + gt_Scroller);
    if (scroller != 0) {
        b.w32(scroller + gt_Number, top);
        b.w32(scroller + gt_Total, count);
        b.w16(scroller + gt_Visible, rows);
        sync_scroller(b, scroller);
    }
    // A disabled list view's parts are disabled with it.
    const u32 disabled = b.r16(gadget + gg_Flags) & ndk::GFLG_DISABLED;
    u32 part = scroller;
    for (u32 i = 0; i < 3 && part != 0 && b.ok(); ++i) {
        if (b.r32(part + gt_Owner) != gadget) {
            break;
        }
        const u32 flags = b.r16(part + gg_Flags);
        b.w16(part + gg_Flags, (flags & ~ndk::GFLG_DISABLED) | disabled);
        part = b.r32(part + gg_NextGadget);
    }
}

// The label of a list view's selected row put into the string gadget
// GTLV_ShowSelected named, as much of it as the gadget holds; an
// integer gadget takes the number the label spells as well.
void GadToolsNatives::show_selected(GadTools& g, Bus& b, u32 window, u32 gadget) {
    const u32 show = b.r32(gadget + gt_Show);
    const u32 node =
        list_node(b, b.r32(gadget + gt_Text), b.r32(gadget + gt_Number));
    if (show == 0 || node == 0 || !b.ok()) {
        return;
    }
    const u32 si = b.r32(show + ndk::gg_SpecialInfo);
    const u32 buffer = si != 0 ? b.r32(si + ndk::si_Buffer) : 0;
    const u32 max_chars = si != 0 ? b.r16(si + ndk::si_MaxChars) : 0;
    if (buffer == 0 || max_chars == 0 || !b.ok()) {
        return;
    }
    const u32 name = b.r32(node + ndk::LN_NAME);
    u32 length = label_length(b, name);
    length = length < max_chars ? length : max_chars - 1;
    for (u32 i = 0; i < length; ++i) {
        b.w8(buffer + i, b.r8(name + i));
    }
    b.w8(buffer + length, 0);
    b.w16(si + ndk::si_NumChars, length);
    b.w16(si + ndk::si_BufferPos, length);
    b.w16(si + ndk::si_DispPos, 0);
    if ((b.r16(show + ndk::gg_Activation) & ndk::GACT_LONGINT) != 0) {
        const bool negative = length != 0 && b.r8(buffer) == '-';
        u32 magnitude = 0;
        for (u32 at = negative ? 1 : 0; at < length; ++at) {
            const u32 c = b.r8(buffer + at);
            if (c < '0' || c > '9') {
                break;
            }
            magnitude = magnitude * 10 + (c - '0');
        }
        const u32 value = negative ? 0 - magnitude : magnitude;
        b.w32(si + ndk::si_LongInt, value);
        if ((b.r16(show + ndk::gg_GadgetType) & ndk::GTYP_GADTOOLS) != 0 &&
            b.r16(show + gt_Kind) == INTEGER_KIND) {
            b.w32(show + gt_Number, value);
        }
    }
    if (window != 0 && g.intuition_ != nullptr && b.ok()) {
        g.intuition_->refresh_glist(show, window, 1);
    }
}

// Lays a list view out inside the box its NewGadget gave and makes its
// parts. The rows take the box's width less the scroller's and as much
// of its height as holds whole rows inside the frame; the string gadget
// that shows the selected label goes directly beneath them, as wide as
// the box, and its height comes out of the box's. The scroller stands
// to the right of the rows with the two arrows below it. The first of
// the parts, which the gadget before the list view links to; 0 when
// memory ran out.
u32 GadToolsNatives::make_list_parts(GadTools& g, Bus& b, u32 gadget) {
    const i32 left = static_cast<i16>(b.r16(gadget + ndk::gg_LeftEdge));
    const i32 top = static_cast<i16>(b.r16(gadget + ndk::gg_TopEdge));
    const i32 width = static_cast<i16>(b.r16(gadget + ndk::gg_Width));
    const i32 height = static_cast<i16>(b.r16(gadget + ndk::gg_Height));
    const u32 show = b.r32(gadget + gt_Show);
    const i32 show_h = show != 0 ? static_cast<i16>(b.r16(show + ndk::gg_Height)) : 0;
    if (b.r16(gadget + gt_RowHeight) == 0) {
        const i32 font_height = g.graphics_->font_metrics(b.r32(gadget + gt_Font)).y_size;
        b.w16(gadget + gt_RowHeight,
              static_cast<u32>(font_height) + b.r16(gadget + gt_Spacing));
    }
    const i32 row_h = static_cast<i32>(b.r16(gadget + gt_RowHeight));
    i32 scroll_w = static_cast<i32>(b.r16(gadget + gt_ScrollWidth));
    scroll_w = scroll_w > width / 2 ? width / 2 : scroll_w;
    scroll_w = scroll_w < 0 ? 0 : scroll_w;
    i32 rows = (height - show_h - 2 * kListViewFrame) / row_h;
    rows = rows < 1 ? 1 : rows;
    const i32 list_h = rows * row_h + 2 * kListViewFrame;
    b.w16(gadget + ndk::gg_Width, static_cast<u16>(width - scroll_w));
    b.w16(gadget + ndk::gg_Height, static_cast<u16>(list_h));
    b.w16(gadget + gt_Visible, static_cast<u16>(rows));
    b.w16(gadget + gt_ScrollWidth, static_cast<u16>(scroll_w));
    if (show != 0) {
        b.w16(show + ndk::gg_LeftEdge, static_cast<u16>(left));
        b.w16(show + ndk::gg_TopEdge, static_cast<u16>(top + list_h));
        b.w16(show + ndk::gg_Width, static_cast<u16>(width));
    }
    const i32 arrow_h = list_h < 3 * kListArrowHeight ? list_h / 3 : kListArrowHeight;
    const i32 x = left + width - scroll_w;
    const i32 part_top[3] = {top, top + list_h - 2 * arrow_h, top + list_h - arrow_h};
    const i32 part_h[3] = {list_h - 2 * arrow_h, arrow_h, arrow_h};
    const u32 kinds[3] = {kListScrollerKind, kListUpKind, kListDownKind};
    u32 parts[3] = {0, 0, 0};
    for (u32 i = 0; i < 3; ++i) {
        parts[i] = g.exec_->alloc_mem(kGadgetBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
        if (parts[i] == 0) {
            for (u32 made = 0; made < i; ++made) {
                g.exec_->free_mem(parts[made], kGadgetBytes);
            }
            return 0;
        }
    }
    for (u32 i = 0; i < 3; ++i) {
        const u32 part = parts[i];
        const bool prop = i == 0;
        b.w32(part + gg_NextGadget, i + 1 < 3 ? parts[i + 1] : gadget);
        b.w16(part + ndk::gg_LeftEdge, static_cast<u16>(x));
        b.w16(part + ndk::gg_TopEdge, static_cast<u16>(part_top[i]));
        b.w16(part + ndk::gg_Width, static_cast<u16>(scroll_w));
        b.w16(part + ndk::gg_Height, static_cast<u16>(part_h[i]));
        b.w16(part + gg_Flags, GFLG_GADGHNONE);
        b.w16(part + ndk::gg_GadgetType,
              ndk::GTYP_GADTOOLS | (prop ? ndk::GTYP_PROPGADGET : ndk::GTYP_BOOLGADGET));
        b.w16(part + ndk::gg_Activation,
              prop ? ndk::GACT_RELVERIFY | ndk::GACT_IMMEDIATE | ndk::GACT_FOLLOWMOUSE
                   : ndk::GACT_RELVERIFY);
        if (prop) {
            b.w32(part + ndk::gg_SpecialInfo, part + gt_PropInfo);
        }
        b.w16(part + gt_Kind, kinds[i]);
        b.w32(part + gt_Owner, gadget);
    }
    b.w32(gadget + gt_Scroller, parts[0]);
    return parts[0];
}

// Gives a scroller the two arrows GTSC_Arrows asks for, at the end of its box
// and as wide or high as the box is across. The first of them, which the
// gadget before the scroller links to; 0 when memory ran out.
u32 GadToolsNatives::make_scroller_arrows(GadTools& g, Bus& b, u32 gadget) {
    const bool across = b.r16(gadget + gt_Freedom) == LORIENT_HORIZ;
    const u32 start_at = across ? ndk::gg_LeftEdge : ndk::gg_TopEdge;
    const u32 length_at = across ? ndk::gg_Width : ndk::gg_Height;
    const i32 start = static_cast<i16>(b.r16(gadget + start_at));
    const i32 length = static_cast<i16>(b.r16(gadget + length_at));
    const i32 asked = b.r16(gadget + gt_ScrollWidth);
    const i32 size = asked > length / 3 ? length / 3 : asked;
    if (size <= 0) {
        return gadget;
    }
    u32 arrows[2] = {0, 0};
    for (u32& arrow : arrows) {
        arrow = g.exec_->alloc_mem(kGadgetBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    }
    if (arrows[0] == 0 || arrows[1] == 0) {
        for (const u32 arrow : arrows) {
            if (arrow != 0) {
                g.exec_->free_mem(arrow, kGadgetBytes);
            }
        }
        return 0;
    }
    for (u32 i = 0; i < 2; ++i) {
        const u32 arrow = arrows[i];
        b.w32(arrow + gg_NextGadget, i == 0 ? arrows[1] : gadget);
        for (const u32 field :
             {ndk::gg_LeftEdge, ndk::gg_TopEdge, ndk::gg_Width, ndk::gg_Height}) {
            b.w16(arrow + field, b.r16(gadget + field));
        }
        b.w16(arrow + start_at,
              static_cast<u16>(start + length - (i == 0 ? 2 * size : size)));
        b.w16(arrow + length_at, static_cast<u16>(size));
        b.w16(arrow + gg_Flags, GFLG_GADGHNONE);
        b.w16(arrow + ndk::gg_GadgetType, ndk::GTYP_GADTOOLS | ndk::GTYP_BOOLGADGET);
        b.w16(arrow + ndk::gg_Activation, ndk::GACT_RELVERIFY);
        b.w16(arrow + gt_Kind, i == 0 ? kScrollLessKind : kScrollMoreKind);
        b.w16(arrow + gt_Freedom, b.r16(gadget + gt_Freedom));
        b.w32(arrow + gt_Owner, gadget);
    }
    b.w16(gadget + length_at, static_cast<u16>(length - 2 * size));
    b.w32(gadget + gt_Scroller, arrows[0]);
    sync_arrows(b, gadget);
    return arrows[0];
}

// A disabled scroller's arrows are disabled with it. Whether they changed.
bool GadToolsNatives::sync_arrows(Bus& b, u32 gadget) {
    const u32 disabled = b.r16(gadget + gg_Flags) & ndk::GFLG_DISABLED;
    bool changed = false;
    u32 arrow = b.r32(gadget + gt_Scroller);
    for (u32 i = 0; i < 2 && arrow != 0 && b.ok(); ++i) {
        if (b.r32(arrow + gt_Owner) != gadget) {
            break;
        }
        const u32 flags = b.r16(arrow + gg_Flags);
        changed = changed || (flags & ndk::GFLG_DISABLED) != disabled;
        b.w16(arrow + gg_Flags, (flags & ~ndk::GFLG_DISABLED) | disabled);
        arrow = b.r32(arrow + gg_NextGadget);
    }
    return changed;
}

// A scroller's top, total and visible part; a slider's level less its
// minimum, its number of levels and one.
void GadToolsNatives::scroller_span(Bus& b, u32 gadget, u64& top, u64& total, u64& visible) {
    if (b.r16(gadget + gt_Kind) == SLIDER_KIND) {
        const i64 min = static_cast<i16>(b.r16(gadget + gt_Min));
        const i64 max = static_cast<i32>(b.r32(gadget + gt_Total));
        const i64 level = static_cast<i32>(b.r32(gadget + gt_Number));
        const i64 clamped = level < min ? min : level > max ? max : level;
        top = static_cast<u64>(clamped - min);
        total = max >= min ? static_cast<u64>(max - min + 1) : 1;
        visible = 1;
        return;
    }
    top = b.r32(gadget + gt_Number);
    total = b.r32(gadget + gt_Total);
    visible = b.r16(gadget + gt_Visible);
}

// A scroller's PropInfo from its top, total and visible part: the
// knob as long as the part that shows, as far along as the top.
void GadToolsNatives::sync_scroller(Bus& b, u32 gadget) {
    const u32 pi = gadget + gt_PropInfo;
    const bool across = b.r16(gadget + gt_Freedom) == LORIENT_HORIZ;
    u64 top = 0;
    u64 total = 0;
    u64 visible = 0;
    scroller_span(b, gadget, top, total, visible);
    u32 body = ndk::MAXBODY;
    u32 pot = 0;
    if (total > visible) {
        body = static_cast<u32>(visible * ndk::MAXBODY / total);
        const u64 range = total - visible;
        pot = static_cast<u32>((top > range ? range : top) * ndk::MAXPOT / range);
    }
    b.w16(pi + ndk::pi_Flags, ndk::AUTOKNOB | ndk::PROPNEWLOOK |
                                  (across ? ndk::FREEHORIZ : ndk::FREEVERT));
    b.w16(pi + ndk::pi_HorizPot, across ? pot : 0);
    b.w16(pi + ndk::pi_VertPot, across ? 0 : pot);
    b.w16(pi + ndk::pi_HorizBody, across ? body : ndk::MAXBODY);
    b.w16(pi + ndk::pi_VertBody, across ? ndk::MAXBODY : body);
}

// CreateGadgetA: kind in D0, the gadget before it at A0, the NewGadget
// at A1 and tags at A2. Buttons, text and number displays work; any
// other kind makes a gadget that shows its frame and does nothing.
void GadToolsNatives::create_gadget(void* ctx, Machine& m) {
    native::set_result(m, of(ctx).create_gadget_body(m.cpu.d[0], m.cpu.a[0], m.cpu.a[1],
                                                     m.cpu.a[2]));
}

// A set of radio buttons is one gadget over all its buttons, one below
// the other, MX_WIDTH by MX_HEIGHT each unless GTMX_Scaled makes them
// the NewGadget's size. Rows are GTMX_Spacing plus the font's height
// apart, or LAYOUTA_Spacing plus a button's height; with neither, a
// row more than the font's height. The NewGadget's label is a title
// only where GTMX_TitlePlace puts it.
void GadToolsNatives::lay_out_mx(GadTools& g, Bus& b, u32 gadget, u32 font) {
    const u16 options = static_cast<u16>(b.r16(gadget + gt_Options));
    const bool scaled = (options & kOptScaled) != 0;
    const i32 width = scaled ? static_cast<i16>(b.r16(gadget + ndk::gg_Width)) : kMxWidth;
    const i32 height =
        scaled ? static_cast<i16>(b.r16(gadget + ndk::gg_Height)) : kMxHeight;
    const i32 font_height = g.graphics_->font_metrics(font).y_size;
    const i32 spacing = static_cast<i16>(b.r16(gadget + gt_Spacing));
    const i32 pitch = (options & kOptFontSpacing) != 0    ? font_height + spacing
                      : (options & kOptImageSpacing) != 0 ? height + spacing
                                                          : font_height + 1;
    const u32 count = b.r16(gadget + gt_Count);
    b.w16(gadget + ndk::gg_Width, static_cast<u32>(width));
    b.w16(gadget + ndk::gg_Height,
          count != 0 ? static_cast<u32>(static_cast<i32>(count - 1) * pitch + height) : 0);
    b.w16(gadget + gt_RowHeight, static_cast<u32>(pitch));
    if (b.r16(gadget + gt_LevelPlace) == 0) {
        b.w32(gadget + gt_Label, 0);
    }
}

u32 GadToolsNatives::make_gadget(GadTools& g, Bus& b, u32 kind, u32 previous, u32 ng, u32 tags) {
    if (previous == 0 || ng == 0) {
        return 0;
    }
    const u32 gadget = g.exec_->alloc_mem(kGadgetBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (gadget == 0) {
        return 0;
    }
    b.w16(gadget + ndk::gg_LeftEdge, b.r16(ng + ng_LeftEdge));
    b.w16(gadget + ndk::gg_TopEdge, b.r16(ng + ng_TopEdge));
    b.w16(gadget + ndk::gg_Width, b.r16(ng + ng_Width));
    b.w16(gadget + ndk::gg_Height, b.r16(ng + ng_Height));
    // Tab goes on to the next string or integer gadget, unless GA_TabCycle
    // says otherwise.
    b.w16(gadget + gg_Flags, kind == STRING_KIND || kind == INTEGER_KIND
                                 ? GFLG_GADGHNONE | ndk::GFLG_TABCYCLE
                                 : GFLG_GADGHNONE);
    const bool clicks = kind == BUTTON_KIND || kind == CHECKBOX_KIND ||
                        kind == INTEGER_KIND || kind == CYCLE_KIND ||
                        kind == PALETTE_KIND || kind == STRING_KIND ||
                        kind == LISTVIEW_KIND;
    // A checkbox turns its own state over when it is let go, an integer
    // gadget takes only numbers and a minus sign.
    // A radio button chooses as it is pressed.
    const u32 activation =
        kind == CHECKBOX_KIND ? ndk::GACT_RELVERIFY | ndk::GACT_TOGGLESELECT
        : kind == MX_KIND     ? ndk::GACT_IMMEDIATE
        : clicks              ? ndk::GACT_RELVERIFY
                              : 0;
    b.w16(gadget + ndk::gg_Activation,
          kind == INTEGER_KIND ? activation | ndk::GACT_LONGINT : activation);
    if (kind == PALETTE_KIND) {
        // One plane and colour 1, unless the tags say otherwise.
        b.w16(gadget + gt_Count, 2);
        b.w32(gadget + gt_Number, 1);
    }
    if (kind == INTEGER_KIND) {
        b.w16(gadget + gt_Count, kDefaultIntMaxChars);
    }
    const bool prop = kind == SCROLLER_KIND || kind == SLIDER_KIND;
    if (prop) {
        b.w16(gadget + gt_Freedom, LORIENT_HORIZ);
    }
    if (kind == SLIDER_KIND) {
        b.w32(gadget + gt_Total, kDefaultSliderMax);
        b.w16(gadget + gt_LevelPlace, PLACETEXT_LEFT);
    }
    if (kind == LISTVIEW_KIND) {
        b.w32(gadget + gt_Number, kNoOrdinal);
        b.w32(gadget + gt_MakeVisible, kNoOrdinal);
        b.w16(gadget + gt_ScrollWidth, kDefaultScrollWidth);
    }
    b.w16(gadget + ndk::gg_GadgetType,
          ndk::GTYP_GADTOOLS | (kind == STRING_KIND || kind == INTEGER_KIND
                                    ? ndk::GTYP_STRGADGET
                                : prop ? ndk::GTYP_PROPGADGET
                                       : ndk::GTYP_BOOLGADGET));
    if (prop) {
        b.w16(gadget + ndk::gg_Activation,
              ndk::GACT_RELVERIFY | ndk::GACT_IMMEDIATE | ndk::GACT_FOLLOWMOUSE);
        b.w32(gadget + ndk::gg_SpecialInfo, gadget + gt_PropInfo);
    }
    b.w16(gadget + ndk::gg_GadgetID, b.r16(ng + ng_GadgetID));
    b.w32(gadget + ndk::gg_UserData, b.r32(ng + ng_UserData));
    b.w16(gadget + gt_Kind, kind);
    const u32 place = b.r32(ng + ng_Flags);
    // A button's label goes inside it, a list view's above it, any
    // other's to its left.
    const u32 default_place = kind == BUTTON_KIND     ? PLACETEXT_IN
                              : kind == LISTVIEW_KIND ? PLACETEXT_ABOVE
                                                      : PLACETEXT_LEFT;
    b.w16(gadget + gt_Place, (place & 0x1F) != 0 ? place & 0x1F : default_place);
    b.w32(gadget + gt_Label, b.r32(ng + ng_GadgetText));
    // The font its NewGadget names when that is in memory, else its
    // VisualInfo's.
    const u32 attr = b.r32(ng + ng_TextAttr);
    u32 font = attr != 0 && b.ok() ? g.graphics_->open_font(attr) : 0;
    if (font == 0) {
        font = g.visual_font(b, b.r32(ng + ng_VisualInfo));
        g.graphics_->hold_font(font);
    }
    b.w32(gadget + gt_Font, font);
    if (font != 0 && (kind == STRING_KIND || kind == INTEGER_KIND)) {
        const u32 extend = gadget + gt_StringExtend;
        b.w32(extend + ndk::sex_Font, font);
        b.w8(extend + ndk::sex_Pens, kTextPen);
        b.w8(extend + ndk::sex_ActivePens, kTextPen);
        b.w32(gadget + gt_StringInfo + ndk::si_Extension, extend);
        b.w16(gadget + gg_Flags, GFLG_GADGHNONE | ndk::GFLG_STRINGEXTEND);
    }
    apply_tags(g, b, gadget, tags, true);
    // A checkbox is its own size unless GTCB_Scaled takes the
    // NewGadget's.
    if (kind == CHECKBOX_KIND && (b.r16(gadget + gt_Options) & kOptScaled) == 0) {
        b.w16(gadget + ndk::gg_Width, kCheckBoxWidth);
        b.w16(gadget + ndk::gg_Height, kCheckBoxHeight);
    }
    if (kind == LISTVIEW_KIND && (b.r16(gadget + gt_Options) & kOptReadOnly) != 0) {
        b.w16(gadget + ndk::gg_Activation, 0);
    }
    if (kind == MX_KIND) {
        lay_out_mx(g, b, gadget, font);
    }
    u32 first = gadget;
    if (kind == LISTVIEW_KIND) {
        // The parts come before the list itself, which is the gadget
        // the next one made links to.
        first = make_list_parts(g, b, gadget);
        if (first == 0) {
            g.graphics_->close_font(font);
            g.exec_->free_mem(gadget, kGadgetBytes);
            return 0;
        }
        g.keep_hooked_list(b, gadget);
        sync_list(b, gadget);
        show_selected(g, b, 0, gadget);
    }
    if (kind == SCROLLER_KIND) {
        first = make_scroller_arrows(g, b, gadget);
        if (first == 0) {
            g.graphics_->close_font(font);
            g.exec_->free_mem(gadget, kGadgetBytes);
            return 0;
        }
    }
    b.w32(previous + gg_NextGadget, first);
    if (!b.ok()) {
        return 0;
    }
    if (kind == INTEGER_KIND) {
        set_integer_number(g, b, gadget, static_cast<i32>(b.r32(gadget + gt_Number)));
    } else if (kind == STRING_KIND && b.r32(gadget + gt_Text) == 0) {
        set_text(g, b, gadget, 0, true);
    }
    if (kind != GENERIC_KIND && kind != BUTTON_KIND && kind != CHECKBOX_KIND &&
        kind != INTEGER_KIND && kind != TEXT_KIND && kind != NUMBER_KIND &&
        kind != CYCLE_KIND && kind != PALETTE_KIND && kind != MX_KIND &&
        kind != SCROLLER_KIND && kind != STRING_KIND && kind != SLIDER_KIND &&
        kind != LISTVIEW_KIND && kind < kKinds &&
        !g.unhandled_kinds_[kind]) {
        g.unhandled_kinds_[kind] = true;
        LogLine().text("gadtools: gadget kind ").dec(kind).text(" not handled").send();
    }
    return gadget;
}

// GT_SetGadgetAttrsA: the gadget at A0 of the window at A1 takes the
// tags at A3 and is drawn again.
void GadToolsNatives::set_gadget_attrs(void* ctx, Machine& m) {
    of(ctx).set_gadget_attrs_body(m.cpu.a[0], m.cpu.a[1], m.cpu.a[3]);
}

void GadToolsNatives::set_attrs(GadTools& g, Bus& b, u32 gadget, u32 window, u32 tags) {
    apply_tags(g, b, gadget, tags, false, window);
    if (window != 0 && b.ok()) {
        const u32 kind = b.r16(gadget + gt_Kind);
        // Intuition draws a scroller's prop and a string's cursor.
        if ((kind == SCROLLER_KIND || kind == SLIDER_KIND || kind == STRING_KIND ||
             kind == INTEGER_KIND) &&
            g.intuition_ != nullptr) {
            g.intuition_->refresh_glist(gadget, window, 1);
            if (kind == SLIDER_KIND) {
                g.draw_slider_level(b, b.r32(window + ndk::wd_RPort), gadget);
            }
            if (kind == SCROLLER_KIND && sync_arrows(b, gadget)) {
                g.intuition_->refresh_glist(b.r32(gadget + gt_Scroller), window, 2);
            }
        } else if (kind == LISTVIEW_KIND) {
            g.draw_list_view(b, window, gadget, true);
        } else {
            g.draw_gadget(window, b.r32(window + ndk::wd_RPort), gadget, true);
        }
    }
}

// GT_GetGadgetAttrsA: each tag at A3 gets the value at its ti_Data.
// Returns the number of tags answered.
void GadToolsNatives::get_gadget_attrs(void*, Machine& m) {
    const u32 gadget = m.cpu.a[0];
    Bus b(m);
    u32 answered = 0;
    u32 at = gadget != 0 ? m.cpu.a[3] : 0;
    u32 budget = tags::kMaxTagItems;
    while (const u32 item = tags::next(b, at, budget)) {
        const u32 tag = b.r32(item);
        const u32 data = b.r32(item + 4);
        if (tag == GA_Disabled) {
            b.w32(data, (b.r16(gadget + gg_Flags) & ndk::GFLG_DISABLED) != 0 ? 1 : 0);
            ++answered;
        } else if (tag == GTTX_Text) {
            b.w32(data, b.r32(gadget + gt_Text));
            ++answered;
        } else if (tag == GTNM_Number || tag == GTCY_Active || tag == GTMX_Active ||
                   tag == GTPA_Color) {
            b.w32(data, b.r32(gadget + gt_Number));
            ++answered;
        } else if (tag == GTIN_Number) {
            b.w32(data, b.r32(gadget + gt_StringInfo + ndk::si_LongInt));
            ++answered;
        } else if (tag == GTCY_Labels || tag == GTST_String) {
            b.w32(data, b.r32(gadget + gt_Text));
            ++answered;
        } else if (tag == GTCB_Checked) {
            b.w32(data, (b.r16(gadget + gg_Flags) & ndk::GFLG_SELECTED) != 0 ? 1 : 0);
            ++answered;
        } else if (tag == GTSC_Top || tag == GTSL_Level || tag == GTLV_Selected) {
            b.w32(data, b.r32(gadget + gt_Number));
            ++answered;
        } else if (tag == GTLV_Top || tag == GTSL_Max) {
            b.w32(data, b.r32(gadget + gt_Total));
            ++answered;
        } else if (tag == GTLV_Labels) {
            b.w32(data, b.r32(gadget + gt_Text));
            ++answered;
        } else if (tag == GTSL_Min) {
            b.w32(data, static_cast<u32>(static_cast<i32>(static_cast<i16>(
                            b.r16(gadget + gt_Min)))));
            ++answered;
        } else if (tag == GTSC_Total) {
            b.w32(data, b.r32(gadget + gt_Total));
            ++answered;
        } else if (tag == GTSC_Visible) {
            b.w32(data, b.r16(gadget + gt_Visible));
            ++answered;
        }
    }
    native::set_result(m, answered);
}

// Builds a Menu, MenuItem and IntuiText strip from the NewMenu array at
// array, ending at NM_END. Items follow the last title and subitems the
// last item; bar labels become separator images. Positions come from
// layout_menus.
u32 GadTools::create_context(u32 list) {
    const FunctionSlot& s = slots_[slot_of(gadtools_lvo::CreateContext)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kCreateContext, base_, args_of<kCreateContext>(list));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return create_context_body(list);
}

// body of: CreateContext create_context
u32 GadTools::create_context_body(u32 list) {
    if (machine_ == nullptr || exec_ == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    return GadToolsNatives::make_context(*this, b, list);
}

u32 GadTools::create_gadget(u32 kind, u32 previous, u32 new_gadget, u32 tags) {
    const FunctionSlot& s = slots_[slot_of(gadtools_lvo::CreateGadgetA)];
    if (exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kCreateGadgetA, base_, args_of<kCreateGadgetA>(kind, previous, new_gadget, tags));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return create_gadget_body(kind, previous, new_gadget, tags);
}

// body of: CreateGadgetA create_gadget
u32 GadTools::create_gadget_body(u32 kind, u32 previous, u32 new_gadget, u32 tags) {
    if (machine_ == nullptr || exec_ == nullptr) {
        return 0;
    }
    Bus b(*machine_);
    return GadToolsNatives::make_gadget(*this, b, kind, previous, new_gadget, tags);
}

bool GadTools::set_gadget_attrs(u32 gadget, u32 window, u32 tags) {
    const FunctionSlot& s = slots_[slot_of(gadtools_lvo::GT_SetGadgetAttrsA)];
    if (exec_ != nullptr && gadget != 0 && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kGT_SetGadgetAttrsA, base_, args_of<kGT_SetGadgetAttrsA>(gadget, window, 0, tags));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran;
        }
    }
    return set_gadget_attrs_body(gadget, window, tags);
}

// body of: GT_SetGadgetAttrsA set_gadget_attrs
bool GadTools::set_gadget_attrs_body(u32 gadget, u32 window, u32 tags) {
    if (machine_ == nullptr || gadget == 0) {
        return false;
    }
    Bus b(*machine_);
    GadToolsNatives::set_attrs(*this, b, gadget, window, tags);
    return b.ok();
}

void GadTools::free_gadgets(u32 first) {
    const FunctionSlot& s = slots_[slot_of(gadtools_lvo::FreeGadgets)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kFreeGadgets, base_, args_of<kFreeGadgets>(first)).state !=
            CallState::Refused) {
        return;
    }
    free_gadgets_body(first);
}

// body of: FreeGadgets free_gadgets
void GadTools::free_gadgets_body(u32 first) {
    if (machine_ != nullptr && exec_ != nullptr) {
        Bus b(*machine_);
        GadToolsNatives::drop_gadgets(*this, b, first);
    }
}

void GadTools::refresh_window(u32 window) {
    const FunctionSlot& s = slots_[slot_of(gadtools_lvo::GT_RefreshWindow)];
    if (exec_ != nullptr && exec_->patched(s) &&
        exec_->call_patched(s, kGT_RefreshWindow, base_, args_of<kGT_RefreshWindow>(window, 0))
                .state != CallState::Refused) {
        return;
    }
    refresh_window_body(window);
}

// body of: GT_RefreshWindow refresh_window
void GadTools::refresh_window_body(u32 window) {
    if (machine_ != nullptr && window != 0) {
        Bus b(*machine_);
        GadToolsNatives::draw_gadgets(*this, b, window);
    }
}

// An integer gadget's text is the decimal of its number, in a buffer of
// MaxChars + 1 characters with as much again to undo with.
void GadToolsNatives::set_integer_number(GadTools& g, Bus& b, u32 gadget, i32 value) {
    drop_text_copy(g, b, gadget);
    const u32 si = gadget + gt_StringInfo;
    const u32 max_chars = static_cast<u32>(b.r16(gadget + gt_Count)) + 1;
    char text[12];
    const u32 length = format_number(value, text);
    const u32 bytes = length + 1 > max_chars ? length + 1 : max_chars;
    const u32 at = g.exec_->alloc_mem(bytes + max_chars, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    if (at == 0) {
        b.w32(gadget + gt_Text, 0);
        return;
    }
    for (u32 i = 0; i < length; ++i) {
        b.w8(at + i, static_cast<u8>(text[i]));
    }
    b.w32(gadget + gt_Text, at);
    b.w32(gadget + gt_CopyBytes, bytes + max_chars);
    b.w32(si + ndk::si_Buffer, at);
    b.w32(si + ndk::si_UndoBuffer, at + bytes);
    b.w16(si + ndk::si_MaxChars, max_chars);
    b.w32(si + ndk::si_LongInt, static_cast<u32>(value));
    b.w16(si + ndk::si_NumChars, length);
    b.w16(si + ndk::si_BufferPos, length);
    b.w16(si + ndk::si_DispPos, 0);
    b.w32(gadget + ndk::gg_SpecialInfo, si);
}

}
