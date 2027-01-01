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

#include "../nothrow_array.hpp"
#include "../pointer_image.hpp"
#include "../pixel_format.hpp"
#include "../types.hpp"

namespace hombre {

namespace m68k {
struct Machine;
}

// The signed 32-bit type the AmigaOS structures and the raster coordinates
// use.
using i32 = __INT32_TYPE__;

// An inclusive rectangle, as RectFill takes its corners.
struct Rect {
    i32 x0, y0, x1, y1;
};

// Where a draw reports the part of the displayed screen it changed.
struct DisplaySink {
    void (*refresh)(void* ctx, m68k::Machine& m, u32 screen, const Rect& dirty);
    void* ctx;
};

// Keeps the display from reading the front screen's planes while they are
// built up in steps: hold(ctx, true) before the first write, hold(ctx,
// false) once what was built has been reported. The holds nest.
struct PlaneHold {
    void (*hold)(void* ctx, bool on);
    void* ctx;
};

// Where a draw reports changes to any bitmap, the front screen's too. The
// layer is the one drawn through, 0 for a draw into a bitmap.
struct DamageSink {
    void (*damaged)(void* ctx, m68k::Machine& m, u32 bitmap, u32 layer, const Rect& rect);
    void* ctx;
};

// A colour a screen's user copper list sets from a row of the screen on.
struct CopperColour {
    u16 row;
    u8 pen;
    bool low;  // rgb is the low 4 bits of each level; the high ones stay
    u32 rgb;   // 0xRRGGBB
    u16 x = 0;  // the column it shows from, 0 for the whole row
    bool operator==(const CopperColour&) const = default;
};

// A move or a wait of a user copper list.
struct UserCopIns {
    bool wait;
    u16 first;
    u16 second;
};

// What a line of the list shows of the planes: how many pixels further right
// the odd and the even planes are, the bits of a pen that show, none for a
// blank line, and what is exclusive-ored into the pen.
struct CopperRow {
    u16 shift[2];
    u8 planes;
    u8 exclusive;
    bool operator==(const CopperRow&) const = default;
};

// Where a row of a plane starts: an address, or an offset from the plane.
struct CopperSource {
    u32 at;
    bool absolute;
    bool operator==(const CopperSource&) const = default;
};

// What a screen's user copper list does to its rows and columns.
struct CopperTable {
    NothrowArray<CopperColour> colours;  // by row, then column
    NothrowArray<CopperRow> rows;        // one a line; empty when all are plain
    // One for each plane of each screen row; empty when rows show their own.
    NothrowArray<CopperSource> sources;
    u32 planes = 1;    // the planes sources has for a row, 1 for chunky pixels
    u32 lace = 1;      // the screen rows a line covers
    bool beyond = false;  // the list writes registers this table leaves out
    // For the display that shows it: the screen, and the next one's table.
    u32 screen = 0;
    CopperTable* next = nullptr;
};

// Gives the display a screen's table in place of the one it had, which it
// returns: that one it reads no more. A null table leaves the screen none.
// chipset says that the display can show the chip set's picture with the
// pointer over it, and so the screens by a copper list of theirs.
struct CopperSink {
    CopperTable* (*swap)(void* ctx, u32 screen, CopperTable* table);
    void* ctx;
    bool chipset = true;
    void (*redraw)(void* ctx, m68k::Machine& m, u32 screen, const CopperTable& before) = nullptr;
};

// A screen as the display shows it: the bitmap shown, which a buffer swap
// may have changed, the row of its view its top row is on, and the size of
// that view, which the display fits to its box.
struct ShownScreen {
    u32 screen = 0;
    u32 bitmap = 0;
    u16 top = 0;
    u16 view_width = 0;
    u16 view_height = 0;
    bool deep = false;
    PixFmt fmt = PixFmt::Lut8;
    // DisplayBeep's flash is on for a deep screen, whose pixels of more than
    // 8 bits a pixel show inverted.
    bool flash = false;

    bool operator==(const ShownScreen&) const = default;
};

struct DisplayState {
    // The ColorMap a bitmap draws in, for the bitmaps whose palette only
    // Intuition knows: a screen's, a window's or a backdrop's. 0 when it
    // does not know the bitmap.
    struct PaletteSource {
        u32 (*colormap_of)(void* ctx, u32 bitmap);
        void* ctx;
    };
    DisplaySink sink{nullptr, nullptr};
    PlaneHold plane_hold{nullptr, nullptr};
    CopperSink copper{nullptr, nullptr};
    u32 front_screen = 0;
    // The nominal size and the display_modes flags of the front screen's mode;
    // the display fits that area to the monitor. 640x400 without a screen.
    u16 mode_width = 640;
    u16 mode_height = 400;
    // The DisplayInfo Resolution ticks of the front screen's mode: its pixel
    // shape, square when the two are equal.
    u16 mode_ticks_x = 22;
    u16 mode_ticks_y = 22;
    u32 mode_flags = 0;
    // A HOMBRE mode: the screen's bitmap is deep in mode_fmt, and its
    // pixels are square.
    bool mode_deep = false;
    PixFmt mode_fmt = PixFmt::Lut8;
    // The front screen's program shows Views of its own as well: the screen
    // lies where the chip set's picture shows a View, in the same size, so
    // that a program which goes from one to the other sees no difference.
    bool mode_as_view = false;
    // Changes drawn into any bitmap go here, the front screen's too.
    DamageSink damage{nullptr, nullptr};
    PaletteSource palette{nullptr, nullptr};
    // The image of the mouse pointer, null for the built-in arrow.
    const PointerShape* pointer = nullptr;
    // Incremented whenever a ColorMap is modified through graphics.library.
    u32 palette_gen = 0;
    bool palette_dirty = false;
    // The screens the display shows, front first, as Intuition laid them
    // out last: each covers the rows of the view from its top down to the
    // top of the nearest screen in front of it. shown_serial is odd while
    // Intuition writes them. With shown_count 0 the display shows the
    // screen it is asked to refresh, at the top.
    static constexpr u32 kMaxShownScreens = 8;
    ShownScreen shown[kMaxShownScreens]{};
    u32 shown_count = 0;
    u32 shown_serial = 0;
};

// Offsets and values of the graphics and Intuition structures, named as the
// NDK assembler includes name them.
namespace ndk {

// struct BitMap
constexpr u32 bm_BytesPerRow = 0;
constexpr u32 bm_Rows = 2;
constexpr u32 bm_Flags = 4;
constexpr u32 bm_Depth = 5;
constexpr u32 bm_Planes = 8;
constexpr u32 BitMap_SIZEOF = 40;
static_assert(BitMap_SIZEOF == 40);

// AllocBitMap's flags.
constexpr u32 BMF_CLEAR = 1;
constexpr u32 BMF_DISPLAYABLE = 2;

// struct RastPort
constexpr u32 rp_Layer = 0;
constexpr u32 rp_BitMap = 4;
constexpr u32 rp_AreaPtrn = 8;
constexpr u32 rp_TmpRas = 12;
constexpr u32 rp_AreaInfo = 16;
constexpr u32 rp_Mask = 24;
constexpr u32 rp_FgPen = 25;
constexpr u32 rp_BgPen = 26;
constexpr u32 rp_AOlPen = 27;
constexpr u32 rp_DrawMode = 28;
constexpr u32 rp_AreaPtSz = 29;
constexpr u32 rp_Flags = 32;
constexpr u32 AREAOUTLINE = 0x0008;
constexpr u32 rp_cp_x = 36;
constexpr u32 rp_cp_y = 38;
constexpr u32 rp_Font = 52;
constexpr u32 rp_AlgoStyle = 56;
constexpr u32 rp_TxHeight = 58;
constexpr u32 rp_TxWidth = 60;
constexpr u32 rp_TxBaseline = 62;
constexpr u32 rp_TxSpacing = 64;
constexpr u32 RastPort_SIZEOF = 100;
static_assert(RastPort_SIZEOF == 100);

// struct Layer
constexpr u32 ly_front = 0;
constexpr u32 ly_back = 4;
constexpr u32 ly_rp = 12;
constexpr u32 ly_MinX = 16;
constexpr u32 ly_MinY = 18;
constexpr u32 ly_MaxX = 20;
constexpr u32 ly_MaxY = 22;
constexpr u32 ly_Flags = 30;
constexpr u32 ly_SuperBitMap = 32;
constexpr u32 ly_Window = 40;
constexpr u32 ly_Scroll_X = 44;
constexpr u32 ly_Scroll_Y = 46;
constexpr u32 ly_BackFill = 118;
// A ly_BackFill that is no hook: nothing fills the layer.
constexpr u32 LAYERS_NOBACKFILL = 1;
constexpr u32 ly_LayerInfo = 68;
constexpr u32 ly_Lock = 72;
constexpr u32 ly_ClipRegion = 126;
constexpr u32 ly_DamageList = 156;
constexpr u32 Layer_SIZEOF = 160;
static_assert(Layer_SIZEOF == 160);

// Layer Flags: how the layer keeps what other layers cover.
constexpr u32 LAYERSIMPLE = 1;
constexpr u32 LAYERSMART = 2;
constexpr u32 LAYERSUPER = 4;
constexpr u32 LAYERBACKDROP = 0x40;

// struct Layer_Info: its frontmost layer, from which ly_back leads to the
// ones behind, its lock and how often LockLayers holds its layers.
constexpr u32 li_top_layer = 0;
constexpr u32 li_Lock = 24;
constexpr u32 li_LockLayersCount = 91;
constexpr u32 LayerInfo_SIZEOF = 102;

// struct Region: its bounds and its list of RegionRectangles, whose bounds
// are relative to the region's MinX and MinY.
constexpr u32 rg_bounds = 0;
constexpr u32 rg_RegionRectangle = 8;
constexpr u32 Region_SIZEOF = 12;
constexpr u32 rr_Next = 0;
constexpr u32 rr_Prev = 4;
constexpr u32 rr_bounds = 8;
constexpr u32 RegionRectangle_SIZEOF = 16;

// struct View: ViewPorts one below the other, and the copper lists that
// show them.
constexpr u32 v_ViewPort = 0;
constexpr u32 v_LOFCprList = 4;
constexpr u32 v_SHFCprList = 8;
constexpr u32 v_DyOffset = 12;
constexpr u32 v_DxOffset = 14;
constexpr u32 v_Modes = 16;
constexpr u32 View_SIZEOF = 18;

// struct ViewPort
constexpr u32 vp_Next = 0;
constexpr u32 vp_ColorMap = 4;
constexpr u32 vp_DspIns = 8;
constexpr u32 vp_SprIns = 12;
constexpr u32 vp_ClrIns = 16;
constexpr u32 vp_UCopIns = 20;
constexpr u32 vp_DWidth = 24;
constexpr u32 vp_DHeight = 26;
constexpr u32 vp_Modes = 32;
constexpr u32 vp_DxOffset = 28;
constexpr u32 vp_DyOffset = 30;
constexpr u32 vp_SpritePriorities = 34;
constexpr u32 vp_RasInfo = 36;
constexpr u32 ViewPort_SIZEOF = 40;
static_assert(ViewPort_SIZEOF == 40);

// struct CopIns: a move, or a wait for a line counted from the CopList's.
constexpr u32 ci_OpCode = 0;
constexpr u32 ci_DestAddr = 2;
constexpr u32 ci_VWaitPos = 2;
constexpr u32 ci_DestData = 4;
constexpr u32 ci_HWaitPos = 4;
constexpr u32 CopIns_SIZEOF = 6;
constexpr u32 COPPER_MOVE = 0;
constexpr u32 COPPER_WAIT = 1;
constexpr u32 CPRNXTBUF = 2;  // the list goes on in the block ci_NxtList names
constexpr u32 ci_NxtList = 2;
constexpr u32 CPR_NT_LOF = 0x8000;  // an opcode's flag: not in long frames

// struct CopList: a ViewPort's instructions before MrgCop puts them
// together with the others', or one block of a user copper list.
constexpr u32 cl_Next = 0;
constexpr u32 cl__CopList = 4;
constexpr u32 cl_ViewPort = 8;
constexpr u32 cl_CopIns = 12;
constexpr u32 cl_CopPtr = 16;
constexpr u32 cl_CopLStart = 20;
constexpr u32 cl_CopSStart = 24;
constexpr u32 cl_Count = 28;
constexpr u32 cl_MaxCount = 30;
constexpr u32 cl_DyOffset = 32;
constexpr u32 cl_SLRepeat = 34;
constexpr u32 cl_CopListFlags = 36;  // cl_Flags; the class has one too
constexpr u32 CopList_SIZEOF = 38;

// struct UCopList: a program's own copper list, a chain of CopList blocks.
constexpr u32 ucl_Next = 0;
constexpr u32 ucl_FirstCopList = 4;
constexpr u32 ucl_CopList = 8;
constexpr u32 UCopList_SIZEOF = 12;
static_assert(UCopList_SIZEOF == 12);

// struct cprlist: a list the copper runs.
constexpr u32 crl_Next = 0;
constexpr u32 crl_start = 4;
constexpr u32 crl_MaxCount = 8;
constexpr u32 cprlist_SIZEOF = 10;

// struct RasInfo: a bitmap and where it shows within its view.
constexpr u32 ri_Next = 0;
constexpr u32 ri_BitMap = 4;
constexpr u32 ri_RxOffset = 8;
constexpr u32 ri_RyOffset = 10;
constexpr u32 RasInfo_SIZEOF = 12;
static_assert(RasInfo_SIZEOF == 12);

// struct ColorMap
constexpr u32 cm_Flags = 0;
constexpr u32 cm_Type = 1;
constexpr u32 cm_Count = 2;
constexpr u32 cm_ColorTable = 4;
constexpr u32 cm_vpe = 8;
constexpr u32 cm_LowColorBits = 12;
constexpr u32 cm_vp = 20;
constexpr u32 cm_SpriteBase_Even = 44;
constexpr u32 cm_SpriteBase_Odd = 46;
constexpr u32 cm_Bp_0_base = 48;
constexpr u32 cm_Bp_1_base = 50;
constexpr u32 ColorMap_SIZEOF = 52;
static_assert(ColorMap_SIZEOF == 52);
// ColorMap.Flags: user copper lists are clipped to the ViewPort.
constexpr u32 USER_COPPER_CLIP = 0x20;

// struct ViewPortExtra: an ExtendedNode, its view port and the part of it
// that shows.
constexpr u32 xln_Type = 8;
constexpr u32 xln_Subsystem = 14;
constexpr u32 xln_Subtype = 15;
constexpr u32 vpe_ViewPort = 24;
constexpr u32 vpe_DisplayClip = 28;
constexpr u32 ViewPortExtra_SIZEOF = 66;
constexpr u32 NT_GRAPHICS = 18;
constexpr u32 SS_GRAPHICS = 2;
constexpr u32 VIEWPORT_EXTRA_TYPE = 2;

constexpr u32 VTAG_VIEWPORTEXTRA_GET = 0x80000013;
constexpr u32 VTAG_VIEWPORTEXTRA_SET = 0x80000014;
constexpr u32 VTAG_USERCLIP_GET = 0x80000023;
constexpr u32 VTAG_USERCLIP_SET = 0x80000024;
constexpr u32 VTAG_USERCLIP_CLR = 0x80000025;
constexpr u32 VTAG_PF1_BASE_GET = 0x80000026;
constexpr u32 VTAG_PF2_BASE_GET = 0x80000027;
constexpr u32 VTAG_SPEVEN_BASE_GET = 0x80000028;
constexpr u32 VTAG_SPODD_BASE_GET = 0x80000029;
constexpr u32 VTAG_PF1_BASE_SET = 0x8000002A;
constexpr u32 VTAG_PF2_BASE_SET = 0x8000002B;
constexpr u32 VTAG_SPEVEN_BASE_SET = 0x8000002C;
constexpr u32 VTAG_SPODD_BASE_SET = 0x8000002D;

constexpr u8 COLORMAP_TYPE_V1_2 = 0x00;
constexpr u8 COLORMAP_TYPE_V1_4 = 0x01;
constexpr u8 COLORMAP_TYPE_V36 = COLORMAP_TYPE_V1_4;
constexpr u8 COLORMAP_TYPE_V39 = 0x02;

// struct Screen
constexpr u32 sc_FirstWindow = 4;
constexpr u32 sc_LeftEdge = 8;
constexpr u32 sc_TopEdge = 10;
constexpr u32 sc_Width = 12;
constexpr u32 sc_Height = 14;
constexpr u32 sc_MouseY = 16;
constexpr u32 sc_MouseX = 18;
constexpr u32 sc_Flags = 20;
constexpr u32 sc_Title = 22;
constexpr u32 sc_DefaultTitle = 26;
constexpr u32 sc_BarHeight = 30;
constexpr u32 sc_WBorTop = 35;
constexpr u32 sc_WBorLeft = 36;
constexpr u32 sc_WBorRight = 37;
constexpr u32 sc_WBorBottom = 38;
constexpr u32 sc_Font = 40;
constexpr u32 sc_ViewPort = 44;
constexpr u32 sc_RastPort = 84;
constexpr u32 sc_BitMap = 184;
constexpr u32 sc_LayerInfo = 224;
constexpr u32 sc_DetailPen = 330;
constexpr u32 sc_BlockPen = 331;
constexpr u32 Screen_SIZEOF = 346;
static_assert(Screen_SIZEOF == 346);

// struct ScreenBuffer and AllocScreenBuffer's flags.
constexpr u32 sb_BitMap = 0;
constexpr u32 sb_DBufInfo = 4;
constexpr u32 ScreenBuffer_SIZEOF = 8;
static_assert(ScreenBuffer_SIZEOF == 8);
constexpr u32 SB_SCREEN_BITMAP = 1;
constexpr u32 SB_COPY_BITMAP = 2;

// struct DBufInfo: the two Messages graphics replies through.
constexpr u32 dbi_SafeMessage = 8;
constexpr u32 dbi_DispMessage = 40;
constexpr u32 DBufInfo_SIZEOF = 84;
static_assert(DBufInfo_SIZEOF == 84);

// struct NewScreen
constexpr u32 ns_LeftEdge = 0;
constexpr u32 ns_TopEdge = 2;
constexpr u32 ns_Width = 4;
constexpr u32 ns_Height = 6;
constexpr u32 ns_Depth = 8;
constexpr u32 ns_DetailPen = 10;
constexpr u32 ns_BlockPen = 11;
constexpr u32 ns_ViewModes = 12;
constexpr u32 ns_Type = 14;
constexpr u32 ns_Font = 16;
constexpr u32 ns_DefaultTitle = 20;
constexpr u32 ns_CustomBitMap = 28;
constexpr u32 NewScreen_SIZEOF = 32;
static_assert(NewScreen_SIZEOF == 32);

// struct Window
constexpr u32 wd_NextWindow = 0;
constexpr u32 wd_LeftEdge = 4;
constexpr u32 wd_TopEdge = 6;
constexpr u32 wd_Width = 8;
constexpr u32 wd_Height = 10;
constexpr u32 wd_MouseY = 12;
constexpr u32 wd_MouseX = 14;
constexpr u32 wd_MinWidth = 16;
constexpr u32 wd_MinHeight = 18;
constexpr u32 wd_MaxWidth = 20;
constexpr u32 wd_MaxHeight = 22;
constexpr u32 wd_Flags = 24;
constexpr u32 wd_Title = 32;
constexpr u32 wd_WScreen = 46;
constexpr u32 wd_RPort = 50;
constexpr u32 wd_BorderLeft = 54;
constexpr u32 wd_BorderTop = 55;
constexpr u32 wd_BorderRight = 56;
constexpr u32 wd_BorderBottom = 57;
constexpr u32 wd_BorderRPort = 58;
constexpr u32 wd_FirstGadget = 62;
constexpr u32 wd_Parent = 66;
constexpr u32 wd_Descendant = 70;
constexpr u32 wd_Pointer = 74;
constexpr u32 wd_PtrHeight = 78;
constexpr u32 wd_PtrWidth = 79;
constexpr u32 wd_XOffset = 80;
constexpr u32 wd_YOffset = 81;
constexpr u32 wd_IDCMPFlags = 82;
constexpr u32 wd_UserPort = 86;
constexpr u32 wd_WindowPort = 90;
constexpr u32 wd_MessageKey = 94;
constexpr u32 wd_DetailPen = 98;
constexpr u32 wd_BlockPen = 99;
constexpr u32 wd_GZZMouseX = 108;
constexpr u32 wd_GZZMouseY = 110;
constexpr u32 wd_GZZWidth = 112;
constexpr u32 wd_GZZHeight = 114;
constexpr u32 wd_WLayer = 124;
constexpr u32 wd_IFont = 128;
constexpr u32 wd_MoreFlags = 132;
constexpr u32 Window_SIZEOF = 136;
static_assert(Window_SIZEOF == 136);

// struct EasyStruct
constexpr u32 es_StructSize = 0;
constexpr u32 es_Flags = 4;
constexpr u32 es_Title = 8;
constexpr u32 es_TextFormat = 12;
constexpr u32 es_GadgetFormat = 16;
constexpr u32 EasyStruct_SIZEOF = 20;
static_assert(EasyStruct_SIZEOF == 20);

// struct NewWindow
constexpr u32 nw_LeftEdge = 0;
constexpr u32 nw_TopEdge = 2;
constexpr u32 nw_Width = 4;
constexpr u32 nw_Height = 6;
constexpr u32 nw_DetailPen = 8;
constexpr u32 nw_BlockPen = 9;
constexpr u32 nw_IDCMPFlags = 10;
constexpr u32 nw_Flags = 14;
constexpr u32 nw_FirstGadget = 18;
constexpr u32 nw_Title = 26;
constexpr u32 nw_Screen = 30;
constexpr u32 nw_BitMap = 34;
constexpr u32 nw_MinWidth = 38;
constexpr u32 nw_MinHeight = 40;
constexpr u32 nw_MaxWidth = 42;
constexpr u32 nw_MaxHeight = 44;
constexpr u32 nw_Type = 46;
constexpr u32 NewWindow_SIZEOF = 48;
static_assert(NewWindow_SIZEOF == 48);

// struct IntuiMessage
constexpr u32 im_Class = 20;
constexpr u32 im_Code = 24;
constexpr u32 im_Qualifier = 26;
constexpr u32 im_IAddress = 28;
constexpr u32 im_MouseX = 32;
constexpr u32 im_MouseY = 34;
constexpr u32 im_Seconds = 36;
constexpr u32 im_Micros = 40;
constexpr u32 im_IDCMPWindow = 44;
constexpr u32 im_SpecialLink = 48;
constexpr u32 IntuiMessage_SIZEOF = 52;
static_assert(IntuiMessage_SIZEOF == 52);

// struct Gadget
constexpr u32 gg_NextGadget = 0;
constexpr u32 gg_LeftEdge = 4;
constexpr u32 gg_TopEdge = 6;
constexpr u32 gg_Width = 8;
constexpr u32 gg_Height = 10;
constexpr u32 gg_Flags = 12;
constexpr u32 gg_Activation = 14;
constexpr u32 gg_GadgetType = 16;
constexpr u32 gg_GadgetRender = 18;
constexpr u32 gg_SelectRender = 22;
constexpr u32 gg_GadgetText = 26;
constexpr u32 gg_MutualExclude = 30;
constexpr u32 gg_SpecialInfo = 34;
constexpr u32 gg_GadgetID = 38;
constexpr u32 gg_UserData = 40;
constexpr u32 Gadget_SIZEOF = 44;
static_assert(Gadget_SIZEOF == 44);

// struct PropInfo
constexpr u32 pi_Flags = 0;
constexpr u32 pi_HorizPot = 2;
constexpr u32 pi_VertPot = 4;
constexpr u32 pi_HorizBody = 6;
constexpr u32 pi_VertBody = 8;
constexpr u32 pi_CWidth = 10;
constexpr u32 pi_CHeight = 12;
constexpr u32 pi_HPotRes = 14;
constexpr u32 pi_VPotRes = 16;
constexpr u32 pi_LeftBorder = 18;
constexpr u32 pi_TopBorder = 20;
constexpr u32 PropInfo_SIZEOF = 22;
static_assert(PropInfo_SIZEOF == 22);

// struct TextAttr and struct TextFont
constexpr u32 ta_Name = 0;
constexpr u32 ta_YSize = 4;
constexpr u32 ta_Style = 6;
constexpr u32 ta_Flags = 7;
constexpr u32 TextAttr_SIZEOF = 8;
static_assert(TextAttr_SIZEOF == 8);

constexpr u32 tf_YSize = 20;
constexpr u32 tf_Style = 22;
constexpr u32 tf_Flags = 23;
constexpr u32 tf_XSize = 24;
constexpr u32 tf_Baseline = 26;
constexpr u32 tf_BoldSmear = 28;
constexpr u32 tf_Accessors = 30;
constexpr u32 tf_LoChar = 32;
constexpr u32 tf_HiChar = 33;
constexpr u32 tf_CharData = 34;
constexpr u32 tf_Modulo = 38;
constexpr u32 tf_CharLoc = 40;
constexpr u32 tf_CharSpace = 44;
constexpr u32 tf_CharKern = 48;
constexpr u32 TextFont_SIZEOF = 52;
static_assert(TextFont_SIZEOF == 52);

// The styles of a font or of drawn text, and the flags of a font
constexpr u32 FSF_UNDERLINED = 0x01;
constexpr u32 FSF_BOLD = 0x02;
constexpr u32 FSF_ITALIC = 0x04;
constexpr u32 FSF_EXTENDED = 0x08;
constexpr u32 FSF_COLORFONT = 0x40;
constexpr u32 FSF_TAGGED = 0x80;
constexpr u32 FPF_ROMFONT = 0x01;
constexpr u32 FPF_DISKFONT = 0x02;
constexpr u32 FPF_REVPATH = 0x04;
constexpr u32 FPF_TALLDOT = 0x08;
constexpr u32 FPF_PROPORTIONAL = 0x20;
constexpr u32 FPF_DESIGNED = 0x40;
constexpr u32 FPF_REMOVED = 0x80;

// Draw modes
constexpr u32 JAM1 = 0;
constexpr u32 JAM2 = 1;
constexpr u32 COMPLEMENT = 2;
constexpr u32 INVERSVID = 4;

constexpr u32 WBENCHSCREEN = 0x0001;
constexpr u32 PUBLICSCREEN = 0x0002;
constexpr u32 CUSTOMSCREEN = 0x000F;
constexpr u32 SCREENTYPE = 0x000F;  // the bits of the type in sc_Flags
constexpr u32 SHOWTITLE = 0x0010;
// The modes SetPubScreenModes takes.
constexpr u32 SHANGHAI = 0x0001;  // who asks for the Workbench gets the default public screen
constexpr u32 POPPUBSCREEN = 0x0002;  // a visitor window brings its screen to the front
// The ALERT_TYPE bit of an alert number: set for an alert the system
// cannot recover from.
constexpr u32 DEADEND_ALERT = 0x80000000;

constexpr u32 WFLG_SIZEGADGET = 1;
constexpr u32 WFLG_DRAGBAR = 2;
constexpr u32 WFLG_DEPTHGADGET = 4;
constexpr u32 WFLG_CLOSEGADGET = 8;
constexpr u32 WFLG_SIZEBRIGHT = 0x10;
constexpr u32 WFLG_SIZEBBOTTOM = 0x20;
constexpr u32 WFLG_REFRESHBITS = 0xC0;
constexpr u32 WFLG_SIMPLE_REFRESH = 0x40;
constexpr u32 WFLG_SUPER_BITMAP = 0x80;
constexpr u32 WFLG_BACKDROP = 0x100;
constexpr u32 WFLG_REPORTMOUSE = 0x200;
constexpr u32 WFLG_GIMMEZEROZERO = 0x400;
constexpr u32 WFLG_BORDERLESS = 0x800;
constexpr u32 WFLG_ACTIVATE = 0x1000;
constexpr u32 WFLG_WINDOWACTIVE = 0x2000;
constexpr u32 WFLG_MENUSTATE = 0x8000;
constexpr u32 WFLG_RMBTRAP = 0x10000;
constexpr u32 WFLG_NOCAREREFRESH = 0x20000;
constexpr u32 WFLG_NEWLOOKMENUS = 0x200000;
constexpr u32 WFLG_WBENCHWINDOW = 0x02000000;
constexpr u32 WFLG_VISITOR = 0x08000000;  // not on a custom screen of its own
constexpr u32 WFLG_ZOOMED = 0x10000000;  // in the other box of its zoom gadget

// Gadget flags, activation, types and PropInfo constants
constexpr u32 GFLG_RELBOTTOM = 0x8;
constexpr u32 GFLG_RELRIGHT = 0x10;
constexpr u32 GFLG_RELWIDTH = 0x20;
constexpr u32 GFLG_RELHEIGHT = 0x40;
constexpr u32 GFLG_SELECTED = 0x80;
constexpr u32 GFLG_DISABLED = 0x100;

constexpr u32 GACT_RELVERIFY = 0x1;
constexpr u32 GACT_IMMEDIATE = 0x2;
constexpr u32 GACT_FOLLOWMOUSE = 0x8;
constexpr u32 GACT_RIGHTBORDER = 0x10;
constexpr u32 GACT_LEFTBORDER = 0x20;
constexpr u32 GACT_TOPBORDER = 0x40;
constexpr u32 GACT_BOTTOMBORDER = 0x80;
constexpr u32 GACT_STRINGLEFT = 0x0;
constexpr u32 GACT_STRINGCENTER = 0x200;
constexpr u32 GACT_STRINGRIGHT = 0x400;
constexpr u32 GACT_LONGINT = 0x800;
constexpr u32 GACT_ALTKEYMAP = 0x1000;
constexpr u32 GACT_STRINGEXTEND = 0x2000;

constexpr u32 GTYP_PROPGADGET = 3;
constexpr u32 GTYP_GTYPEMASK = 7;
constexpr u32 GTYP_BOOLGADGET = 1;
constexpr u32 GTYP_STRGADGET = 4;

// struct StringInfo, the SpecialInfo of a string gadget.
constexpr u32 si_Buffer = 0;
constexpr u32 si_UndoBuffer = 4;
constexpr u32 si_BufferPos = 8;
constexpr u32 si_MaxChars = 10;
constexpr u32 si_DispPos = 12;
constexpr u32 si_UndoPos = 14;
constexpr u32 si_NumChars = 16;
constexpr u32 si_DispCount = 18;
constexpr u32 si_CLeft = 20;
constexpr u32 si_CTop = 22;
constexpr u32 si_Extension = 24;
// struct StringExtend, which a gadget with GFLG_STRINGEXTEND has at
// si_Extension: the open font of its text comes first, then two bytes of
// pens, text then background, and two more for while it is edited.
constexpr u32 sex_Font = 0;
constexpr u32 sex_Pens = 4;
constexpr u32 sex_ActivePens = 6;
constexpr u32 sex_InitialModes = 8;
constexpr u32 sex_EditHook = 12;
constexpr u32 sex_WorkBuffer = 16;
constexpr u32 StringExtend_SIZEOF = 36;
constexpr u32 GFLG_STRINGEXTEND = 0x0400;
constexpr u32 GFLG_TABCYCLE = 0x0200;
constexpr u32 si_LongInt = 28;
constexpr u32 si_AltKeyMap = 32;
constexpr u32 StringInfo_SIZEOF = 36;
constexpr u32 GTYP_GADTOOLS = 0x100;  // a gadget gadtools.library made and draws

// The editing modes of struct StringExtend.
constexpr u32 SGM_REPLACE = 0x0001;
constexpr u32 SGM_FIXEDFIELD = 0x0002;
constexpr u32 SGM_NOFILTER = 0x0004;
constexpr u32 SGM_EXITHELP = 0x0080;

// strgclass attributes (intuition/gadgetclass.h).
constexpr u32 STRINGA_Dummy = 0x80032000;
constexpr u32 STRINGA_MaxChars = STRINGA_Dummy + 1;
constexpr u32 STRINGA_Buffer = STRINGA_Dummy + 2;
constexpr u32 STRINGA_UndoBuffer = STRINGA_Dummy + 3;
constexpr u32 STRINGA_WorkBuffer = STRINGA_Dummy + 4;
constexpr u32 STRINGA_BufferPos = STRINGA_Dummy + 5;
constexpr u32 STRINGA_DispPos = STRINGA_Dummy + 6;
constexpr u32 STRINGA_AltKeyMap = STRINGA_Dummy + 7;
constexpr u32 STRINGA_Font = STRINGA_Dummy + 8;
constexpr u32 STRINGA_Pens = STRINGA_Dummy + 9;
constexpr u32 STRINGA_ActivePens = STRINGA_Dummy + 10;
constexpr u32 STRINGA_EditHook = STRINGA_Dummy + 11;
constexpr u32 STRINGA_EditModes = STRINGA_Dummy + 12;
constexpr u32 STRINGA_ReplaceMode = STRINGA_Dummy + 13;
constexpr u32 STRINGA_FixedFieldMode = STRINGA_Dummy + 14;
constexpr u32 STRINGA_NoFilterMode = STRINGA_Dummy + 15;
constexpr u32 STRINGA_Justification = STRINGA_Dummy + 16;
constexpr u32 STRINGA_LongVal = STRINGA_Dummy + 17;
constexpr u32 STRINGA_TextVal = STRINGA_Dummy + 18;
constexpr u32 STRINGA_ExitHelp = STRINGA_Dummy + 19;
constexpr u32 STRINGA_WriteHook = STRINGA_Dummy + 20;
constexpr u32 STRINGA_Content = STRINGA_Dummy + 21;

constexpr u32 GFLG_GADGHIGHBITS = 0x3;
constexpr u32 GFLG_GADGHCOMP = 0x0;
constexpr u32 GFLG_GADGHIMAGE = 0x2;
constexpr u32 GFLG_GADGHNONE = 0x3;
constexpr u32 GFLG_GADGIMAGE = 0x4;

constexpr u32 AUTOKNOB = 0x1;
constexpr u32 FREEHORIZ = 0x2;
constexpr u32 FREEVERT = 0x4;
constexpr u32 PROPBORDERLESS = 0x8;
constexpr u32 PROPNEWLOOK = 0x10;
constexpr u32 KNOBHIT = 0x100;

constexpr u32 MAXBODY = 0xFFFF;
constexpr u32 MAXPOT = 0xFFFF;

// IDCMP flags
constexpr u32 IDCMP_NEWSIZE = 0x2;
constexpr u32 IDCMP_REFRESHWINDOW = 0x4;
constexpr u32 IDCMP_MOUSEBUTTONS = 0x8;
constexpr u32 IDCMP_MOUSEMOVE = 0x10;
constexpr u32 IDCMP_GADGETDOWN = 0x20;
constexpr u32 IDCMP_GADGETUP = 0x40;
constexpr u32 IDCMP_CLOSEWINDOW = 0x200;
constexpr u32 IDCMP_RAWKEY = 0x400;
constexpr u32 IDCMP_ACTIVEWINDOW = 0x40000;
constexpr u32 IDCMP_INACTIVEWINDOW = 0x80000;
constexpr u32 IDCMP_CHANGEWINDOW = 0x02000000;

// Input codes
constexpr u32 SELECTDOWN = 0x68;
constexpr u32 SELECTUP = 0xE8;
constexpr u32 MENUDOWN = 0x69;
constexpr u32 MENUUP = 0xE9;
constexpr u32 MIDDLEDOWN = 0x6A;
constexpr u32 MIDDLEUP = 0xEA;
constexpr u32 NM_WHEEL_UP = 0x7A;
constexpr u32 NM_WHEEL_DOWN = 0x7B;

// Window and screen tags
constexpr u32 WA_Left = 0x80000064;
constexpr u32 WA_Top = 0x80000065;
constexpr u32 WA_Width = 0x80000066;
constexpr u32 WA_Height = 0x80000067;
constexpr u32 WA_DetailPen = 0x80000068;
constexpr u32 WA_BlockPen = 0x80000069;
constexpr u32 WA_IDCMP = 0x8000006A;
constexpr u32 WA_Flags = 0x8000006B;
constexpr u32 WA_Gadgets = 0x8000006C;
constexpr u32 WA_Title = 0x8000006E;
constexpr u32 WA_ScreenTitle = 0x8000006F;
constexpr u32 WA_CustomScreen = 0x80000070;
constexpr u32 WA_SuperBitMap = 0x80000071;
constexpr u32 WA_MinWidth = 0x80000072;
constexpr u32 WA_MinHeight = 0x80000073;
constexpr u32 WA_MaxWidth = 0x80000074;
constexpr u32 WA_MaxHeight = 0x80000075;
constexpr u32 WA_InnerWidth = 0x80000076;
constexpr u32 WA_InnerHeight = 0x80000077;
constexpr u32 WA_PubScreenName = 0x80000078;
constexpr u32 WA_PubScreen = 0x80000079;
constexpr u32 WA_PubScreenFallBack = 0x8000007A;
constexpr u32 WA_SizeGadget = 0x80000081;
constexpr u32 WA_DragBar = 0x80000082;
constexpr u32 WA_DepthGadget = 0x80000083;
constexpr u32 WA_CloseGadget = 0x80000084;
constexpr u32 WA_Backdrop = 0x80000085;
constexpr u32 WA_ReportMouse = 0x80000086;
constexpr u32 WA_NoCareRefresh = 0x80000087;
constexpr u32 WA_Borderless = 0x80000088;
constexpr u32 WA_Activate = 0x80000089;
constexpr u32 WA_RMBTrap = 0x8000008A;
constexpr u32 WA_SimpleRefresh = 0x8000008C;
constexpr u32 WA_SmartRefresh = 0x8000008D;
constexpr u32 WA_SizeBRight = 0x8000008E;
constexpr u32 WA_SizeBBottom = 0x8000008F;
constexpr u32 WA_GimmeZeroZero = 0x80000091;
constexpr u32 WA_NewLookMenus = 0x80000093;
// The pointer of a window: an object of pointerclass, or the busy pointer,
// shown at once or, when WA_PointerDelay is TRUE, after a moment.
constexpr u32 WA_Pointer = 0x80000097;
constexpr u32 WA_BusyPointer = 0x80000098;
constexpr u32 WA_PointerDelay = 0x80000099;

constexpr u32 SA_Left = 0x80000021;
constexpr u32 SA_Top = 0x80000022;
constexpr u32 SA_Width = 0x80000023;
constexpr u32 SA_Height = 0x80000024;
constexpr u32 SA_Depth = 0x80000025;
constexpr u32 SA_DetailPen = 0x80000026;
constexpr u32 SA_BlockPen = 0x80000027;
constexpr u32 SA_Title = 0x80000028;
constexpr u32 SA_Colors = 0x80000029;
constexpr u32 SA_ErrorCode = 0x8000002A;
constexpr u32 SA_Font = 0x8000002B;
constexpr u32 SA_SysFont = 0x8000002C;
constexpr u32 SA_Type = 0x8000002D;
constexpr u32 SA_BitMap = 0x8000002E;
constexpr u32 SA_PubName = 0x8000002F;
constexpr u32 SA_PubSig = 0x80000030;
constexpr u32 SA_PubTask = 0x80000031;
constexpr u32 SA_DisplayID = 0x80000032;
constexpr u32 SA_DClip = 0x80000033;
constexpr u32 SA_Overscan = 0x80000034;
constexpr u32 SA_ShowTitle = 0x80000036;
constexpr u32 SA_Behind = 0x80000037;
constexpr u32 SA_Quiet = 0x80000038;
constexpr u32 SA_AutoScroll = 0x80000039;
constexpr u32 SA_Pens = 0x8000003A;
constexpr u32 SA_ColorMapEntries = 0x8000003C;
constexpr u32 SA_Draggable = 0x8000003E;
constexpr u32 SA_SharePens = 0x80000040;
constexpr u32 SA_BackFill = 0x80000041;
constexpr u32 SA_LikeWorkbench = 0x80000047;
constexpr u32 SA_Colors32 = 0x80000043;
constexpr u32 SA_VideoControl = 0x80000044;

// ScreenPosition's and ScreenDepth's flags.
constexpr u32 SPOS_RELATIVE = 0;
constexpr u32 SPOS_ABSOLUTE = 1;
constexpr u32 SPOS_MAKEVISIBLE = 2;
constexpr u32 SPOS_FORCEDRAG = 4;
constexpr u32 SDEPTH_TOFRONT = 0;
constexpr u32 SDEPTH_TOBACK = 1;

// NewScreen.Type: Intuition is to draw nothing of its own on the screen.
constexpr u32 CUSTOMBITMAP = 0x0040;
constexpr u32 SCREENQUIET = 0x0100;

// OpenScreen error codes, as SA_ErrorCode reports them.
constexpr u32 OSERR_NOCHIPS = 2;
constexpr u32 OSERR_PUBNOTUNIQUE = 5;
constexpr u32 OSERR_UNKNOWNMODE = 6;
constexpr u32 OSERR_TOODEEP = 7;

// struct Rectangle
constexpr u32 ra_MinX = 0;
constexpr u32 ra_MinY = 2;
constexpr u32 ra_MaxX = 4;
constexpr u32 ra_MaxY = 6;

}

// The screen the display shows bitmap for, 0 for none.
inline u32 screen_showing(const DisplayState& d, u32 bitmap) {
    if (d.shown_count == 0) {
        return d.front_screen != 0 && bitmap == d.front_screen + ndk::sc_BitMap
                   ? d.front_screen
                   : 0;
    }
    for (u32 i = 0; i < d.shown_count && i < DisplayState::kMaxShownScreens; ++i) {
        if (d.shown[i].bitmap == bitmap) {
            return d.shown[i].screen;
        }
    }
    return 0;
}

// Whether the display shows any row of screen.
inline bool display_shows(const DisplayState& d, u32 screen) {
    if (screen == 0) {
        return false;
    }
    if (d.shown_count == 0) {
        return screen == d.front_screen;
    }
    for (u32 i = 0; i < d.shown_count && i < DisplayState::kMaxShownScreens; ++i) {
        if (d.shown[i].screen == screen) {
            return true;
        }
    }
    return false;
}

}
