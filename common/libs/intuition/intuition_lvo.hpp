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

// Library vector offsets of intuition.library, n of LVO -n, as the 3.1
// function description numbers them.
namespace intuition_lvo {

constexpr u32 AddGadget = 42;
constexpr u32 CurrentTime = 84;
constexpr u32 OffMenu = 180;
constexpr u32 OnMenu = 192;
constexpr u32 ReportMouse = 234;
constexpr u32 GetDefPrefs = 126;
constexpr u32 GetPrefs = 132;
constexpr u32 SetPrefs = 324;
constexpr u32 SetIPrefs = 576;
constexpr u32 PubScreenStatus = 552;
constexpr u32 SetDefaultPubScreen = 540;
constexpr u32 DrawImage = 114;
constexpr u32 CloseScreen = 66;
constexpr u32 CloseWorkBench = 78;
constexpr u32 ClearDMRequest = 48;
constexpr u32 ClearMenuStrip = 54;
constexpr u32 CloseWindow = 72;
constexpr u32 ItemAddress = 144;
constexpr u32 DisplayBeep = 96;
constexpr u32 ActivateWindow = 450;
constexpr u32 MakeScreen = 378;
constexpr u32 RemakeDisplay = 384;
constexpr u32 RethinkDisplay = 390;
constexpr u32 ModifyIDCMP = 150;
constexpr u32 ModifyProp = 156;
constexpr u32 OffGadget = 174;
constexpr u32 OnGadget = 186;
constexpr u32 OpenScreen = 198;
constexpr u32 OpenWindow = 204;
constexpr u32 OpenWorkBench = 210;
constexpr u32 RefreshGadgets = 222;
constexpr u32 RemoveGadget = 228;
constexpr u32 ScreenToBack = 246;
constexpr u32 ScreenToFront = 252;
constexpr u32 MoveScreen = 162;
constexpr u32 WBenchToBack = 336;
constexpr u32 WBenchToFront = 342;
constexpr u32 AllocScreenBuffer = 768;
constexpr u32 FreeScreenBuffer = 774;
constexpr u32 ChangeScreenBuffer = 780;
constexpr u32 ScreenDepth = 786;
constexpr u32 ScreenPosition = 792;
constexpr u32 SetDMRequest = 258;
constexpr u32 SetMenuStrip = 264;
constexpr u32 SetWindowTitles = 276;
constexpr u32 WindowToBack = 306;
constexpr u32 WindowToFront = 312;
constexpr u32 WindowLimits = 318;
constexpr u32 MoveWindow = 168;
constexpr u32 SizeWindow = 288;
constexpr u32 MoveWindowInFrontOf = 480;
constexpr u32 ChangeWindowBox = 486;
constexpr u32 SetEditHook = 492;
constexpr u32 SetMouseQueue = 498;
constexpr u32 ZipWindow = 504;
constexpr u32 AutoRequest = 348;
constexpr u32 BeginRefresh = 354;
constexpr u32 BuildSysRequest = 360;
constexpr u32 EndRefresh = 366;
constexpr u32 FreeSysRequest = 372;
constexpr u32 AllocRemember = 396;
constexpr u32 FreeRemember = 408;
constexpr u32 LockIBase = 414;
constexpr u32 UnlockIBase = 420;
constexpr u32 GetScreenData = 426;
constexpr u32 RefreshGList = 432;
constexpr u32 AddGList = 438;
constexpr u32 RemoveGList = 444;
constexpr u32 NewModifyProp = 468;
constexpr u32 QueryOverscan = 474;
constexpr u32 LockPubScreen = 510;
constexpr u32 UnlockPubScreen = 516;
constexpr u32 LockPubScreenList = 522;
constexpr u32 UnlockPubScreenList = 528;
constexpr u32 NextPubScreen = 534;
constexpr u32 SetPubScreenModes = 546;
constexpr u32 GetDefaultPubScreen = 582;
constexpr u32 EasyRequestArgs = 588;
constexpr u32 BuildEasyRequestArgs = 594;
constexpr u32 SysReqHandler = 600;
constexpr u32 GetScreenDrawInfo = 690;
constexpr u32 FreeScreenDrawInfo = 696;
constexpr u32 ResetMenuStrip = 702;
constexpr u32 OpenWindowTagList = 606;
constexpr u32 OpenScreenTagList = 612;
constexpr u32 PointInImage = 624;
constexpr u32 EraseImage = 630;
constexpr u32 DrawImageState = 618;
constexpr u32 ObtainGIRPort = 558;
constexpr u32 IntuiTextLength = 330;
constexpr u32 InitRequester = 138;
constexpr u32 ActivateGadget = 462;
constexpr u32 RefreshWindowFrame = 456;
constexpr u32 ClearPointer = 60;
constexpr u32 SetPointer = 270;
constexpr u32 SetWindowPointerA = 816;
constexpr u32 DoubleClick = 102;
constexpr u32 ScrollWindowRaster = 798;
constexpr u32 LendMenus = 804;
constexpr u32 Request = 240;
constexpr u32 EndRequest = 120;
constexpr u32 DrawBorder = 108;
constexpr u32 PrintIText = 216;
constexpr u32 ReleaseGIRPort = 564;
constexpr u32 GadgetMouse = 570;
constexpr u32 NewObjectA = 636;
constexpr u32 DisposeObject = 642;
constexpr u32 SetAttrsA = 648;
constexpr u32 GetAttr = 654;
constexpr u32 SetGadgetAttrsA = 660;
constexpr u32 NextObject = 666;
constexpr u32 MakeClass = 678;
constexpr u32 AddClass = 684;
constexpr u32 RemoveClass = 708;
constexpr u32 FreeClass = 714;
constexpr u32 DoGadgetMethodA = 810;
constexpr u32 DisplayAlert = 90;
constexpr u32 ShowTitle = 282;
constexpr u32 ViewAddress = 294;
constexpr u32 ViewPortAddress = 300;
constexpr u32 TimedDisplayAlert = 822;
constexpr u32 HelpControl = 828;
// The last vector of the 3.9 library; the table reaches down to it.
constexpr u32 Last = 828;

}

}
