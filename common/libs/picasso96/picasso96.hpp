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

#include "../../types.hpp"
#include "../exec/exec.hpp"
#include "../version.hpp"
#include "picasso96_lvo.hpp"
#include "rgb_format.hpp"

// Picasso96API.library for programs written for Picasso96 graphics cards. Its
// one board is Hombre's display: the HOMBRE modes, and the deep bitmaps
// graphics.library makes, in the formats CLUT, R5G6B5 and A8R8G8B8.
//
// Pixels:
// - p96WritePixelArray and p96ReadPixelArray take arrays in every format
//   without YUV and turn them into the bitmap's, or from it. The published
//   description has both in one format, for which nothing changes, alpha
//   included.
// - p96WritePixel, p96RectFill and p96BltBitMapTransparentRastPort work on
//   planar and CLUT bitmaps too, in the pen nearest the colour.
//
// Limits:
// - p96AllocBitMap gives no bitmap in a format Hombre has no bitmaps in. One
//   for RGBFB_NONE or beside a planar friend is planar, of Depth planes.
// - No bitmap ever moves, so BMF_USERPRIVATE and BMF_NOMEMORY change nothing
//   and P96SA_RenderFunc and P96SA_SaveFunc are never called. P96SA_NoSprite,
//   P96SA_Alignment and the tags after it change nothing either.
// - No mode suits the PicassoIV's Pablo or Paloma module.
//
// Stubs, which fail as described for each:
// - p96RequestModeIDTagList: INVALID_ID, as when the user cancels.
// - p96PIP_OpenTagList: no window, with PIPERR_NOTAVAILABLE where
//   P96PIP_ErrorCode points. No PIP window ever exists, so p96PIP_Close gives
//   FALSE and p96PIP_SetTagList and p96PIP_GetTagList process no tag.
//   p96PIP_GetIMsg and p96PIP_ReplyIMsg do what GetMsg and ReplyMsg do.

namespace hombre {

class Graphics;
class Intuition;

// The attributes, tags, structures and errors of libraries/Picasso96.h.
namespace p96 {

constexpr u32 INVALID_ID = 0xFFFFFFFF;

// Flags of p96AllocBitMap past those of AllocBitMap.
constexpr u32 BMF_USERPRIVATE = 0x8000;
constexpr u32 BMF_NOMEMORY = 0x10000;
constexpr u32 BMF_LOADBITMAP = 0x20000;

constexpr u32 P96BMA_WIDTH = 0;
constexpr u32 P96BMA_HEIGHT = 1;
constexpr u32 P96BMA_DEPTH = 2;
constexpr u32 P96BMA_MEMORY = 3;
constexpr u32 P96BMA_BYTESPERROW = 4;
constexpr u32 P96BMA_BYTESPERPIXEL = 5;
constexpr u32 P96BMA_BITSPERPIXEL = 6;
constexpr u32 P96BMA_RGBFORMAT = 7;
constexpr u32 P96BMA_ISP96 = 8;
constexpr u32 P96BMA_ISONBOARD = 9;
constexpr u32 P96BMA_BOARDMEMBASE = 10;

constexpr u32 P96IDA_WIDTH = 0;
constexpr u32 P96IDA_HEIGHT = 1;
constexpr u32 P96IDA_DEPTH = 2;
constexpr u32 P96IDA_BYTESPERPIXEL = 3;
constexpr u32 P96IDA_BITSPERPIXEL = 4;
constexpr u32 P96IDA_RGBFORMAT = 5;
constexpr u32 P96IDA_ISP96 = 6;
constexpr u32 P96IDA_BOARDNUMBER = 7;
constexpr u32 P96IDA_STDBYTESPERROW = 8;
constexpr u32 P96IDA_BOARDNAME = 9;
constexpr u32 P96IDA_COMPATIBLEFORMATS = 10;
constexpr u32 P96IDA_VIDEOCOMPATIBLE = 11;
constexpr u32 P96IDA_PABLOIVCOMPATIBLE = 12;
constexpr u32 P96IDA_PALOMAIVCOMPATIBLE = 13;

// The tags of each function count from their own base.
constexpr u32 TAG_USER = 0x80000000;
constexpr u32 P96BIDTAG_Dummy = TAG_USER + 96;
constexpr u32 P96BIDTAG_FormatsAllowed = P96BIDTAG_Dummy + 1;
constexpr u32 P96BIDTAG_FormatsForbidden = P96BIDTAG_Dummy + 2;
constexpr u32 P96BIDTAG_NominalWidth = P96BIDTAG_Dummy + 3;
constexpr u32 P96BIDTAG_NominalHeight = P96BIDTAG_Dummy + 4;
constexpr u32 P96BIDTAG_Depth = P96BIDTAG_Dummy + 5;
constexpr u32 P96BIDTAG_PabloIVCompatible = P96BIDTAG_Dummy + 7;
constexpr u32 P96BIDTAG_PalomaIVCompatible = P96BIDTAG_Dummy + 8;

constexpr u32 P96MA_Dummy = TAG_USER + 0x10000 + 96;
constexpr u32 P96MA_MinWidth = P96MA_Dummy + 1;
constexpr u32 P96MA_MinHeight = P96MA_Dummy + 2;
constexpr u32 P96MA_MinDepth = P96MA_Dummy + 3;
constexpr u32 P96MA_MaxWidth = P96MA_Dummy + 4;
constexpr u32 P96MA_MaxHeight = P96MA_Dummy + 5;
constexpr u32 P96MA_MaxDepth = P96MA_Dummy + 6;
constexpr u32 P96MA_FormatsAllowed = P96MA_Dummy + 8;
constexpr u32 P96MA_FormatsForbidden = P96MA_Dummy + 9;
constexpr u32 P96MA_PabloIVCompatible = P96MA_Dummy + 0x11;
constexpr u32 P96MA_PalomaIVCompatible = P96MA_Dummy + 0x12;

constexpr u32 P96SA_Dummy = TAG_USER + 0x20000 + 96;
constexpr u32 P96SA_Width = P96SA_Dummy + 3;
constexpr u32 P96SA_Height = P96SA_Dummy + 4;
constexpr u32 P96SA_Depth = P96SA_Dummy + 5;
constexpr u32 P96SA_Title = P96SA_Dummy + 8;
constexpr u32 P96SA_ErrorCode = P96SA_Dummy + 0xA;
constexpr u32 P96SA_DisplayID = P96SA_Dummy + 0x12;
constexpr u32 P96SA_VideoControl = P96SA_Dummy + 0x1C;
constexpr u32 P96SA_RGBFormat = P96SA_Dummy + 0x1D;
constexpr u32 P96SA_ConstantByteSwapping = P96SA_Dummy + 0x27;

constexpr u32 P96PIP_Dummy = TAG_USER + 0x30000 + 96;
constexpr u32 P96PIP_ErrorCode = P96PIP_Dummy + 7;
constexpr u32 PIPERR_NOTAVAILABLE = 3;

constexpr u32 P96RD_NumberOfBoards = TAG_USER + 0x40000 + 96 + 1;

constexpr u32 P96BD_Dummy = TAG_USER + 0x50000 + 96;
constexpr u32 P96BD_BoardName = P96BD_Dummy + 1;
constexpr u32 P96BD_ChipName = P96BD_Dummy + 2;
constexpr u32 P96BD_TotalMemory = P96BD_Dummy + 4;
constexpr u32 P96BD_FreeMemory = P96BD_Dummy + 5;
constexpr u32 P96BD_LargestFreeMemory = P96BD_Dummy + 6;
constexpr u32 P96BD_MonitorSwitch = P96BD_Dummy + 7;
constexpr u32 P96BD_RGBFormats = P96BD_Dummy + 8;
constexpr u32 P96BD_MemoryClock = P96BD_Dummy + 9;

// struct P96Mode: a node, its name and the mode.
constexpr u32 MODENAMELENGTH = 48;
constexpr u32 p96m_Description = 14;
constexpr u32 p96m_Width = p96m_Description + MODENAMELENGTH;
constexpr u32 p96m_Height = p96m_Width + 2;
constexpr u32 p96m_Depth = p96m_Width + 4;
constexpr u32 p96m_DisplayID = p96m_Width + 6;
constexpr u32 P96Mode_SIZEOF = 72;
static_assert(p96m_DisplayID + 4 == P96Mode_SIZEOF);

// struct RenderInfo: pixels in memory.
constexpr u32 gri_Memory = 0;
constexpr u32 gri_BytesPerRow = 4;
constexpr u32 gri_pad = 6;
constexpr u32 gri_RGBFormat = 8;
constexpr u32 RenderInfo_SIZEOF = 12;

// struct TrueColorInfo: the components of pixels, apart or side by side.
constexpr u32 tci_PixelDistance = 0;
constexpr u32 tci_BytesPerRow = 4;
constexpr u32 tci_RedData = 8;
constexpr u32 tci_GreenData = 12;
constexpr u32 tci_BlueData = 16;
constexpr u32 TrueColorInfo_SIZEOF = 20;

}

class Picasso96 {
public:
    // Offers "Picasso96API.library", made when it is first opened, unless
    // LIBS: has a newer one. graphics and intuition must be initialised.
    // helper: makes the library itself, no library function
    bool init(m68k::Machine& m, Exec& exec, Graphics& graphics, Intuition& intuition);

    // The base, 0 until a program has opened the library.
    // helper: gives the base
    u32 base() const { return base_; }

private:
    friend struct Picasso96Natives;

    static u32 make_library(void* ctx);

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
    Graphics* graphics_ = nullptr;
    Intuition* intuition_ = nullptr;
    u32 base_ = 0;
    // The board's name, as the library gives it to programs.
    u32 board_name_ = 0;
};

}
