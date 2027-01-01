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

namespace hombre {

// Library vector offsets of graphics.library, n of LVO -n, as the 3.1
// function description numbers them.
namespace graphics_lvo {

constexpr u32 BltBitMap = 30;
constexpr u32 BltBitMapRastPort = 606;
constexpr u32 BltMaskBitMapRastPort = 636;
constexpr u32 ClearScreen = 48;
constexpr u32 ClearEOL = 42;
constexpr u32 TextLength = 54;
constexpr u32 GetColorMap = 570;
constexpr u32 FreeColorMap = 576;
constexpr u32 Text = 60;
constexpr u32 SetFont = 66;
constexpr u32 OpenFont = 72;
constexpr u32 CloseFont = 78;
constexpr u32 AskSoftStyle = 84;
constexpr u32 SetSoftStyle = 90;
constexpr u32 LoadRGB4 = 192;
constexpr u32 InitRastPort = 198;
constexpr u32 DrawEllipse = 180;
constexpr u32 AreaEllipse = 186;
constexpr u32 WaitBlit = 228;
constexpr u32 OwnBlitter = 456;
constexpr u32 DisownBlitter = 462;
constexpr u32 WaitTOF = 270;
constexpr u32 WaitBOVP = 402;
constexpr u32 InitVPort = 204;
constexpr u32 MrgCop = 210;
constexpr u32 MakeVPort = 216;
constexpr u32 LoadView = 222;
constexpr u32 GetSprite = 408;
constexpr u32 FreeSprite = 414;
constexpr u32 ChangeSprite = 420;
constexpr u32 MoveSprite = 426;
constexpr u32 InitView = 360;
constexpr u32 CBump = 366;
constexpr u32 CMove = 372;
constexpr u32 CWait = 378;
constexpr u32 FreeCopList = 546;
constexpr u32 UCopperListInit = 594;
constexpr u32 FreeVPortCopLists = 540;
constexpr u32 FreeCprList = 564;
constexpr u32 ScrollVPort = 588;
constexpr u32 VBeamPos = 384;
constexpr u32 SetRast = 234;
constexpr u32 Move = 240;
constexpr u32 Draw = 246;
constexpr u32 AreaMove = 252;
constexpr u32 AreaDraw = 258;
constexpr u32 AreaEnd = 264;
constexpr u32 InitArea = 282;
constexpr u32 SetRGB4 = 288;
constexpr u32 BltClear = 300;
constexpr u32 RectFill = 306;
constexpr u32 BltPattern = 312;
constexpr u32 ReadPixel = 318;
constexpr u32 WritePixel = 324;
constexpr u32 Flood = 330;
constexpr u32 SetAPen = 342;
constexpr u32 SetBPen = 348;
constexpr u32 SetDrMd = 354;
constexpr u32 InitBitMap = 390;
constexpr u32 LockLayerRom = 432;
constexpr u32 UnlockLayerRom = 438;
constexpr u32 SyncSBitMap = 444;
constexpr u32 CopySBitMap = 450;
constexpr u32 AttemptLockLayerRom = 654;
constexpr u32 ScrollRaster = 396;
constexpr u32 InitTmpRas = 468;
constexpr u32 AskFont = 474;
constexpr u32 AddFont = 480;
constexpr u32 RemFont = 486;
constexpr u32 AndRectRegion = 504;
constexpr u32 OrRectRegion = 510;
constexpr u32 NewRegion = 516;
constexpr u32 ClearRectRegion = 522;
constexpr u32 ClearRegion = 528;
constexpr u32 DisposeRegion = 534;
constexpr u32 XorRectRegion = 558;
constexpr u32 OrRegionRegion = 612;
constexpr u32 AndRegionRegion = 624;
constexpr u32 AllocRaster = 492;
constexpr u32 TextExtent = 690;
constexpr u32 TextFit = 696;
constexpr u32 FreeRaster = 498;
constexpr u32 GetRGB4 = 582;
constexpr u32 BltTemplate = 36;
constexpr u32 PolyDraw = 336;
constexpr u32 ClipBlit = 552;
constexpr u32 SetChipRev = 888;
constexpr u32 VideoControl = 708;
constexpr u32 OpenMonitor = 714;
constexpr u32 CloseMonitor = 720;
constexpr u32 FindDisplayInfo = 726;
constexpr u32 NextDisplayInfo = 732;
constexpr u32 AddDisplayInfoData = 744;
constexpr u32 SetDisplayInfoData = 750;
constexpr u32 GetDisplayInfoData = 756;
constexpr u32 FontExtent = 762;
constexpr u32 GetVPModeID = 792;
constexpr u32 ModeNotAvailable = 798;
constexpr u32 WeighTAMatch = 804;
constexpr u32 ExtendFont = 816;
constexpr u32 StripFont = 822;
constexpr u32 ObtainBestPenA = 840;
constexpr u32 SetRGB32 = 852;
constexpr u32 ChangeVPBitMap = 942;
constexpr u32 ReleasePen = 948;
constexpr u32 ObtainPen = 954;
constexpr u32 FindColor = 1008;
constexpr u32 GetAPen = 858;
constexpr u32 GetBPen = 864;
constexpr u32 GetDrMd = 870;
constexpr u32 GetOutlinePen = 876;
constexpr u32 SetABPenDrMd = 894;
constexpr u32 BitMapScale = 678;
constexpr u32 ScalerDiv = 684;
constexpr u32 AllocBitMap = 918;
constexpr u32 FreeBitMap = 924;
constexpr u32 GetBitMapAttr = 960;
constexpr u32 AllocDBufInfo = 966;
constexpr u32 FreeDBufInfo = 972;
constexpr u32 SetOutlinePen = 978;
constexpr u32 SetWriteMask = 984;
constexpr u32 SetMaxPen = 990;
constexpr u32 ScrollRasterBF = 1002;
constexpr u32 SetRPAttrsA = 1038;
constexpr u32 GetRPAttrsA = 1044;
constexpr u32 BestModeIDA = 1050;
constexpr u32 EraseRect = 810;
constexpr u32 LoadRGB32 = 882;
constexpr u32 GetRGB32 = 900;
constexpr u32 SetRGB32CM = 996;
constexpr u32 SetRGB4CM = 630;
constexpr u32 ReadPixelLine8 = 768;
constexpr u32 WritePixelLine8 = 774;
constexpr u32 ReadPixelArray8 = 780;
constexpr u32 WritePixelArray8 = 786;
constexpr u32 WriteChunkyPixels = 1056;
// The last vector of the 3.9 library; the table reaches down to it.
constexpr u32 Last = 1056;

}

}
