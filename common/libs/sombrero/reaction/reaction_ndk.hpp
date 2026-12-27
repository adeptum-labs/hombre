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

#include "../../boopsi/boopsi.hpp"

// The attributes, methods and values of ReAction's classes, by the names and
// numbers their public headers give them.

namespace hombre::reaction {

inline constexpr u32 REACTION_Dummy = 0x85000000;

// What gadgetclass and imageclass got after V39.
inline constexpr u32 GA_SelectImage = ndk::GA_SelectRender;
inline constexpr u32 GA_ReadOnly = ndk::GA_Dummy + 41;
inline constexpr u32 GA_Underscore = ndk::GA_Dummy + 42;
inline constexpr u32 GA_ActivateKey = ndk::GA_Dummy + 43;
inline constexpr u32 GA_BackFill = ndk::GA_Dummy + 44;
inline constexpr u32 GA_GadgetHelpText = ndk::GA_Dummy + 45;
inline constexpr u32 GA_Hidden = ndk::GA_Dummy + 54;

inline constexpr u32 IA_APattern = ndk::IA_Dummy + 0x10;
inline constexpr u32 IA_APatSize = ndk::IA_Dummy + 0x11;
inline constexpr u32 IA_Mode = ndk::IA_Dummy + 0x12;
inline constexpr u32 IA_Font = ndk::IA_Dummy + 0x13;
inline constexpr u32 IA_ShadowPen = ndk::IA_Dummy + 0x09;
inline constexpr u32 IA_HighlightPen = ndk::IA_Dummy + 0x0A;
inline constexpr u32 IA_SupportsDisable = ndk::IA_Dummy + 0x1A;

inline constexpr u32 GM_DOMAIN = 7;
inline constexpr u32 GM_KEYTEST = 8;
inline constexpr u32 GM_KEYGOACTIVE = 9;
inline constexpr u32 GM_KEYGOINACTIVE = 10;
inline constexpr u32 GM_HANDLESCROLL = 14;
inline constexpr u32 GM_CLIPRECT = 0x550001;

inline constexpr u32 GDOMAIN_MINIMUM = 0;
inline constexpr u32 GDOMAIN_NOMINAL = 1;
inline constexpr u32 GDOMAIN_MAXIMUM = 2;
inline constexpr u32 GMR_KEYACTIVE = 1u << 4;
inline constexpr u32 GMR_KEYVERIFY = 1u << 5;
inline constexpr u32 GMR_HELPCODE = 0x10000;

// The messages: struct gpInput and gpHitTest, gpDomain, gpKeyTest,
// gpKeyInput, impDraw and impErase, by the offsets of their fields.
inline constexpr u32 gpi_GInfo = 4;
inline constexpr u32 gpi_IEvent = 8;
inline constexpr u32 gpi_Termination = 12;
inline constexpr u32 gpi_MouseX = 16;
inline constexpr u32 gpi_MouseY = 18;
inline constexpr u32 gpi_TabletData = 20;
inline constexpr u32 gpht_MouseX = 8;
inline constexpr u32 gpht_MouseY = 10;
inline constexpr u32 gpr_RPort = 8;
inline constexpr u32 gpr_Redraw = 12;
inline constexpr u32 gpd_RPort = 8;
inline constexpr u32 gpd_Which = 12;
inline constexpr u32 gpd_Domain = 16;
inline constexpr u32 gpd_Attrs = 24;
inline constexpr u32 gpd_Bytes = 28;
inline constexpr u32 gpkt_IMsg = 8;
inline constexpr u32 gpkt_VanillaKey = 12;
inline constexpr u32 gpki_Abort = 8;
inline constexpr u32 imp_RPort = 4;
inline constexpr u32 imp_OffsetX = 8;
inline constexpr u32 imp_OffsetY = 10;
inline constexpr u32 imp_State = 12;
inline constexpr u32 imp_DrInfo = 16;
inline constexpr u32 imp_Width = 20;
inline constexpr u32 imp_Height = 22;

// The state of a selected image that is disabled too.
inline constexpr u32 kSelectedDisabled = 8;

// struct Image
inline constexpr u32 ig_LeftEdge = 0;
inline constexpr u32 ig_TopEdge = 2;
inline constexpr u32 ig_Width = 4;
inline constexpr u32 ig_Height = 6;

inline constexpr u32 BEVEL_Dummy = REACTION_Dummy + 0x16000;
inline constexpr u32 BEVEL_Style = BEVEL_Dummy + 1;
inline constexpr u32 BEVEL_Label = BEVEL_Dummy + 3;
inline constexpr u32 BEVEL_LabelImage = BEVEL_Dummy + 4;
inline constexpr u32 BEVEL_LabelPlace = BEVEL_Dummy + 5;
inline constexpr u32 BEVEL_InnerTop = BEVEL_Dummy + 6;
inline constexpr u32 BEVEL_InnerLeft = BEVEL_Dummy + 7;
inline constexpr u32 BEVEL_InnerWidth = BEVEL_Dummy + 8;
inline constexpr u32 BEVEL_InnerHeight = BEVEL_Dummy + 9;
inline constexpr u32 BEVEL_HorizSize = BEVEL_Dummy + 10;
inline constexpr u32 BEVEL_VertSize = BEVEL_Dummy + 11;
inline constexpr u32 BEVEL_FillPen = BEVEL_Dummy + 12;
inline constexpr u32 BEVEL_FillPattern = BEVEL_Dummy + 13;
inline constexpr u32 BEVEL_TextPen = BEVEL_Dummy + 14;
inline constexpr u32 BEVEL_Transparent = BEVEL_Dummy + 15;
inline constexpr u32 BEVEL_SoftStyle = BEVEL_Dummy + 16;
inline constexpr u32 BEVEL_ColorMap = BEVEL_Dummy + 17;
inline constexpr u32 BEVEL_Flags = BEVEL_Dummy + 18;

inline constexpr u32 BVS_THIN = 0;
inline constexpr u32 BVS_BUTTON = 1;
inline constexpr u32 BVS_GROUP = 2;
inline constexpr u32 BVS_FIELD = 3;
inline constexpr u32 BVS_NONE = 4;
inline constexpr u32 BVS_DROPBOX = 5;
inline constexpr u32 BVS_SBAR_HORIZ = 6;  // parts the objects of a row
inline constexpr u32 BVS_SBAR_VERT = 7;   // parts those of a column
inline constexpr u32 BVS_BOX = 8;
inline constexpr u32 BVS_FOCUS = 9;
inline constexpr u32 BVS_RADIOBUTTON = 10;
inline constexpr u32 BVS_STANDARD = 11;
inline constexpr u32 BVS_CONTAINER = 12;
inline constexpr u32 BVS_KNOB = 13;
inline constexpr u32 BVS_DISPLAY = 14;

inline constexpr u32 BVJ_TOP_CENTER = 0;
inline constexpr u32 BVJ_TOP_LEFT = 1;
inline constexpr u32 BVJ_TOP_RIGHT = 2;
inline constexpr u32 BVJ_IN_CENTER = 3;
inline constexpr u32 BVJ_IN_LEFT = 4;
inline constexpr u32 BVJ_IN_RIGHT = 5;
inline constexpr u32 BVJ_BOT_CENTER = 6;
inline constexpr u32 BVJ_BOT_LEFT = 7;
inline constexpr u32 BVJ_BOT_RIGHT = 8;

inline constexpr u32 LABEL_Dummy = REACTION_Dummy + 0x6000;
inline constexpr u32 LABEL_DrawInfo = ndk::SYSIA_DrawInfo;
inline constexpr u32 LABEL_Text = LABEL_Dummy + 1;
inline constexpr u32 LABEL_Image = LABEL_Dummy + 2;
inline constexpr u32 LABEL_Mapping = LABEL_Dummy + 3;
inline constexpr u32 LABEL_Justification = LABEL_Dummy + 4;
inline constexpr u32 LABEL_Key = LABEL_Dummy + 5;
inline constexpr u32 LABEL_Underscore = LABEL_Dummy + 6;
inline constexpr u32 LABEL_DisposeImage = LABEL_Dummy + 7;
inline constexpr u32 LABEL_SoftStyle = LABEL_Dummy + 8;
inline constexpr u32 LABEL_VerticalSpacing = LABEL_Dummy + 9;
inline constexpr u32 LABEL_VerticalAlignment = LABEL_Dummy + 10;
inline constexpr u32 LJ_LEFT = 0;
inline constexpr u32 LJ_CENTRE = 1;
inline constexpr u32 LJ_RIGHT = 2;

inline constexpr u32 SPACE_Dummy = REACTION_Dummy + 0x9000;
inline constexpr u32 SPACE_MinHeight = SPACE_Dummy + 1;
inline constexpr u32 SPACE_MinWidth = SPACE_Dummy + 2;
inline constexpr u32 SPACE_MouseX = SPACE_Dummy + 3;
inline constexpr u32 SPACE_MouseY = SPACE_Dummy + 4;
inline constexpr u32 SPACE_Transparent = SPACE_Dummy + 5;
inline constexpr u32 SPACE_AreaBox = SPACE_Dummy + 6;
inline constexpr u32 SPACE_RenderHook = SPACE_Dummy + 7;
inline constexpr u32 SPACE_BevelStyle = SPACE_Dummy + 8;
inline constexpr u32 SPACE_DomainBevel = SPACE_Dummy + 9;
inline constexpr u32 SPACE_RenderBox = SPACE_Dummy + 10;

inline constexpr u32 BUTTON_Dummy = 0x84000000;
inline constexpr u32 BUTTON_PushButton = BUTTON_Dummy + 1;
inline constexpr u32 BUTTON_TextPen = BUTTON_Dummy + 5;
inline constexpr u32 BUTTON_FillPen = BUTTON_Dummy + 6;
inline constexpr u32 BUTTON_FillTextPen = BUTTON_Dummy + 7;
inline constexpr u32 BUTTON_BackgroundPen = BUTTON_Dummy + 8;
inline constexpr u32 BUTTON_BevelStyle = BUTTON_Dummy + 13;
inline constexpr u32 BUTTON_Transparent = BUTTON_Dummy + 15;
inline constexpr u32 BUTTON_Justification = BUTTON_Dummy + 16;
inline constexpr u32 BUTTON_SoftStyle = BUTTON_Dummy + 17;
inline constexpr u32 BUTTON_AutoButton = BUTTON_Dummy + 18;
inline constexpr u32 BUTTON_VarArgs = BUTTON_Dummy + 19;
inline constexpr u32 BUTTON_DomainString = BUTTON_Dummy + 20;
inline constexpr u32 BUTTON_Integer = BUTTON_Dummy + 21;
inline constexpr u32 BUTTON_BitMap = BUTTON_Dummy + 22;
inline constexpr u32 BUTTON_TextPadding = BUTTON_Dummy + 40;
inline constexpr u32 BUTTON_AnimButton = BUTTON_Dummy + 50;
inline constexpr u32 BUTTON_AnimImages = BUTTON_Dummy + 51;
inline constexpr u32 BUTTON_SelAnimImages = BUTTON_Dummy + 52;
inline constexpr u32 BUTTON_MaxAnimImages = BUTTON_Dummy + 53;
inline constexpr u32 BUTTON_AnimImageNumber = BUTTON_Dummy + 54;
inline constexpr u32 BUTTON_AddAnimImageNumber = BUTTON_Dummy + 55;
inline constexpr u32 BUTTON_SubAnimImageNumber = BUTTON_Dummy + 56;
inline constexpr u32 BCJ_LEFT = 0;
inline constexpr u32 BCJ_CENTER = 1;
inline constexpr u32 BCJ_RIGHT = 2;
inline constexpr u32 BAG_POPFILE = 1;
inline constexpr u32 BAG_POPDRAWER = 2;
inline constexpr u32 BAG_POPFONT = 3;
inline constexpr u32 BAG_CHECKBOX = 4;
inline constexpr u32 BAG_CANCELBOX = 5;
inline constexpr u32 BAG_UPARROW = 6;
inline constexpr u32 BAG_DNARROW = 7;
inline constexpr u32 BAG_RTARROW = 8;
inline constexpr u32 BAG_LFARROW = 9;
inline constexpr u32 BAG_POPTIME = 10;
inline constexpr u32 BAG_POPSCREEN = 11;
inline constexpr u32 BAG_POPUP = 12;
inline constexpr u32 BAG_POPDATE = 13;
inline constexpr u32 BAG_POPCOLOR = 14;

inline constexpr u32 WINDOW_Dummy = REACTION_Dummy + 0x25000;
inline constexpr u32 WINDOW_Window = WINDOW_Dummy + 1;
inline constexpr u32 WINDOW_SigMask = WINDOW_Dummy + 2;
inline constexpr u32 WINDOW_MenuStrip = WINDOW_Dummy + 4;
inline constexpr u32 WINDOW_Layout = WINDOW_Dummy + 5;
inline constexpr u32 WINDOW_UserData = WINDOW_Dummy + 6;
inline constexpr u32 WINDOW_SharedPort = WINDOW_Dummy + 7;
inline constexpr u32 WINDOW_Zoom = WINDOW_Dummy + 8;
inline constexpr u32 WINDOW_FrontBack = WINDOW_Dummy + 9;
inline constexpr u32 WINDOW_Activate = WINDOW_Dummy + 10;
inline constexpr u32 WINDOW_LockWidth = WINDOW_Dummy + 11;
inline constexpr u32 WINDOW_LockHeight = WINDOW_Dummy + 12;
inline constexpr u32 WINDOW_AppPort = WINDOW_Dummy + 13;
inline constexpr u32 WINDOW_Position = WINDOW_Dummy + 14;
inline constexpr u32 WINDOW_IDCMPHook = WINDOW_Dummy + 15;
inline constexpr u32 WINDOW_IDCMPHookBits = WINDOW_Dummy + 16;
inline constexpr u32 WINDOW_GadgetUserData = WINDOW_Dummy + 17;
inline constexpr u32 WINDOW_IconTitle = WINDOW_Dummy + 18;
inline constexpr u32 WINDOW_AppMsgHook = WINDOW_Dummy + 19;
inline constexpr u32 WINDOW_Icon = WINDOW_Dummy + 20;
inline constexpr u32 WINDOW_AppWindow = WINDOW_Dummy + 21;
inline constexpr u32 WINDOW_GadgetHelp = WINDOW_Dummy + 22;
inline constexpr u32 WINDOW_IconifyGadget = WINDOW_Dummy + 23;
inline constexpr u32 WINDOW_MenuUserData = WINDOW_Dummy + 25;
inline constexpr u32 WINDOW_VertProp = WINDOW_Dummy + 27;
inline constexpr u32 WINDOW_VertObject = WINDOW_Dummy + 28;
inline constexpr u32 WINDOW_HorizProp = WINDOW_Dummy + 29;
inline constexpr u32 WINDOW_HorizObject = WINDOW_Dummy + 30;
inline constexpr u32 WINDOW_RefWindow = WINDOW_Dummy + 41;
inline constexpr u32 WINDOW_InputEvent = WINDOW_Dummy + 42;
inline constexpr u32 WINDOW_HintInfo = WINDOW_Dummy + 43;
inline constexpr u32 WINDOW_PreRefreshHook = WINDOW_Dummy + 48;
inline constexpr u32 WINDOW_PostRefreshHook = WINDOW_Dummy + 49;
inline constexpr u32 WINDOW_AppWindowPtr = WINDOW_Dummy + 50;
inline constexpr u32 WINDOW_IconNoDispose = WINDOW_Dummy + 51;
inline constexpr u32 WINDOW_NewMenu = WINDOW_Dummy + 52;
inline constexpr u32 WINDOW_Qualifier = WINDOW_Dummy + 53;
inline constexpr u32 WGUD_HOOK = 0;
inline constexpr u32 WGUD_FUNC = 1;
inline constexpr u32 WGUD_IGNORE = 2;

inline constexpr u32 WPOS_CENTERSCREEN = 1;
inline constexpr u32 WPOS_CENTERMOUSE = 2;
inline constexpr u32 WPOS_TOPLEFT = 3;
inline constexpr u32 WPOS_CENTERWINDOW = 4;
inline constexpr u32 WPOS_FULLSCREEN = 5;
inline constexpr u32 WPOS_ENTIRESCREEN = 6;

inline constexpr u32 WM_HANDLEINPUT = 0x570001;
inline constexpr u32 WM_OPEN = 0x570002;
inline constexpr u32 WM_CLOSE = 0x570003;
inline constexpr u32 WM_NEWPREFS = 0x570004;
inline constexpr u32 WM_ICONIFY = 0x570005;
inline constexpr u32 WM_RETHINK = 0x570006;
inline constexpr u32 WM_ACTIVATEGADGET = 0x570007;

// What WM_HANDLEINPUT returns, the class of the event in the upper word.
inline constexpr u32 WMHI_LASTMSG = 0;
inline constexpr u32 WMHI_IGNORE = 0xFFFFFFFF;
inline constexpr u32 WMHI_CLASSMASK = 0xFFFF0000;
inline constexpr u32 WMHI_GADGETMASK = 0xFFFF;
inline constexpr u32 WMHI_CLOSEWINDOW = 1 << 16;
inline constexpr u32 WMHI_GADGETUP = 2 << 16;
inline constexpr u32 WMHI_INACTIVE = 3 << 16;
inline constexpr u32 WMHI_ACTIVE = 4 << 16;
inline constexpr u32 WMHI_NEWSIZE = 5 << 16;
inline constexpr u32 WMHI_MENUPICK = 6 << 16;
inline constexpr u32 WMHI_MENUHELP = 7 << 16;
inline constexpr u32 WMHI_GADGETHELP = 8 << 16;
inline constexpr u32 WMHI_ICONIFY = 9 << 16;
inline constexpr u32 WMHI_UNICONIFY = 10 << 16;
inline constexpr u32 WMHI_RAWKEY = 11 << 16;
inline constexpr u32 WMHI_VANILLAKEY = 12 << 16;
inline constexpr u32 WMHI_CHANGEWINDOW = 13 << 16;
inline constexpr u32 WMHI_INTUITICK = 14 << 16;
inline constexpr u32 WMHI_MOUSEMOVE = 15 << 16;
inline constexpr u32 WMHI_MOUSEBUTTONS = 16 << 16;
inline constexpr u32 WMHI_GADGETDOWN = 20 << 16;
inline constexpr u32 WMF_ZOOMED = 1;
inline constexpr u32 WMF_ZIPWINDOW = 2;

// struct HintInfo
inline constexpr u32 hi_GadgetID = 0;
inline constexpr u32 hi_Code = 2;
inline constexpr u32 hi_Text = 4;
inline constexpr u32 HintInfo_SIZEOF = 12;

// The window tags and messages intuition.library's own headers here do not
// name.
inline constexpr u32 WA_PubScreenName = 0x80000078;
inline constexpr u32 WA_PubScreen = 0x80000079;
inline constexpr u32 WA_PubScreenFallBack = 0x8000007A;
inline constexpr u32 WA_NoCareRefresh = 0x80000087;
inline constexpr u32 WA_RMBTrap = 0x8000008A;
inline constexpr u32 WA_SimpleRefresh = 0x8000008C;
inline constexpr u32 WA_SmartRefresh = 0x8000008D;
inline constexpr u32 WA_Pointer = 0x80000097;
inline constexpr u32 WA_BusyPointer = 0x80000098;
inline constexpr u32 WA_WindowBox = 0x8000009E;
inline constexpr u32 WFLG_NOCAREREFRESH = 0x20000;
inline constexpr u32 IDCMP_MENUPICK = 0x100;
inline constexpr u32 IDCMP_MENUHELP = 0x01000000;

inline constexpr u32 LAYOUT_Dummy = REACTION_Dummy + 0x7000;
inline constexpr u32 LAYOUT_DisposeLabels = LAYOUT_Dummy;
inline constexpr u32 LAYOUT_Orientation = LAYOUT_Dummy + 1;
inline constexpr u32 LAYOUT_FixedHoriz = LAYOUT_Dummy + 2;
inline constexpr u32 LAYOUT_FixedVert = LAYOUT_Dummy + 3;
inline constexpr u32 LAYOUT_HorizAlignment = LAYOUT_Dummy + 4;
inline constexpr u32 LAYOUT_VertAlignment = LAYOUT_Dummy + 5;
inline constexpr u32 LAYOUT_ShrinkWrap = LAYOUT_Dummy + 6;
inline constexpr u32 LAYOUT_EvenSize = LAYOUT_Dummy + 7;
inline constexpr u32 LAYOUT_InnerSpacing = LAYOUT_Dummy + 9;
inline constexpr u32 LAYOUT_TopSpacing = LAYOUT_Dummy + 10;
inline constexpr u32 LAYOUT_BottomSpacing = LAYOUT_Dummy + 11;
inline constexpr u32 LAYOUT_LeftSpacing = LAYOUT_Dummy + 12;
inline constexpr u32 LAYOUT_RightSpacing = LAYOUT_Dummy + 13;
inline constexpr u32 LAYOUT_BevelState = LAYOUT_Dummy + 14;
inline constexpr u32 LAYOUT_BevelStyle = LAYOUT_Dummy + 15;
inline constexpr u32 LAYOUT_Label = LAYOUT_Dummy + 16;
inline constexpr u32 LAYOUT_LabelImage = LAYOUT_Dummy + 17;
inline constexpr u32 LAYOUT_LabelPlace = LAYOUT_Dummy + 18;
inline constexpr u32 LAYOUT_RemoveChild = LAYOUT_Dummy + 19;
inline constexpr u32 LAYOUT_AddChild = LAYOUT_Dummy + 20;
inline constexpr u32 LAYOUT_AddImage = LAYOUT_Dummy + 21;
inline constexpr u32 LAYOUT_ModifyChild = LAYOUT_Dummy + 22;
inline constexpr u32 LAYOUT_RelVerify = LAYOUT_Dummy + 23;
inline constexpr u32 LAYOUT_RelCode = LAYOUT_Dummy + 24;
inline constexpr u32 LAYOUT_Parent = LAYOUT_Dummy + 25;
inline constexpr u32 LAYOUT_DeferLayout = LAYOUT_Dummy + 26;
inline constexpr u32 LAYOUT_RequestLayout = LAYOUT_Dummy + 27;
inline constexpr u32 LAYOUT_RequestRefresh = LAYOUT_Dummy + 28;
inline constexpr u32 LAYOUT_TextPen = LAYOUT_Dummy + 29;
inline constexpr u32 LAYOUT_FillPen = LAYOUT_Dummy + 30;
inline constexpr u32 LAYOUT_FillPattern = LAYOUT_Dummy + 31;
inline constexpr u32 LAYOUT_TabVerify = LAYOUT_Dummy + 33;
inline constexpr u32 LAYOUT_LabelColumn = LAYOUT_Dummy + 34;
inline constexpr u32 LAYOUT_LabelWidth = LAYOUT_Dummy + 35;
inline constexpr u32 LAYOUT_AlignLabels = LAYOUT_Dummy + 36;
inline constexpr u32 LAYOUT_SpaceInner = LAYOUT_Dummy + 37;
inline constexpr u32 LAYOUT_SpaceOuter = LAYOUT_Dummy + 38;
inline constexpr u32 LAYOUT_RelAddress = LAYOUT_Dummy + 39;
inline constexpr u32 LAYOUT_Inverted = LAYOUT_Dummy + 42;
inline constexpr u32 LAYOUT_WeightBar = LAYOUT_Dummy + 43;
inline constexpr u32 LAYOUT_NoLayout = LAYOUT_Dummy + 44;
inline constexpr u32 LORIENT_HORIZ = 0;
inline constexpr u32 LORIENT_VERT = 1;
inline constexpr u32 PLACETEXT_RIGHT = 2;

inline constexpr u32 CHILD_Dummy = LAYOUT_Dummy + 0x100;
inline constexpr u32 CHILD_MinWidth = CHILD_Dummy + 1;
inline constexpr u32 CHILD_MinHeight = CHILD_Dummy + 2;
inline constexpr u32 CHILD_MaxWidth = CHILD_Dummy + 3;
inline constexpr u32 CHILD_MaxHeight = CHILD_Dummy + 4;
inline constexpr u32 CHILD_WeightedWidth = CHILD_Dummy + 5;
inline constexpr u32 CHILD_WeightedHeight = CHILD_Dummy + 6;
inline constexpr u32 CHILD_ReplaceObject = CHILD_Dummy + 7;
inline constexpr u32 CHILD_ReplaceImage = LAYOUT_Dummy + 8;
inline constexpr u32 CHILD_CacheDomain = CHILD_Dummy + 9;
inline constexpr u32 CHILD_WeightMinimum = CHILD_Dummy + 10;
inline constexpr u32 CHILD_NominalSize = CHILD_Dummy + 11;
inline constexpr u32 CHILD_Label = CHILD_Dummy + 12;
inline constexpr u32 CHILD_NoDispose = CHILD_Dummy + 13;
inline constexpr u32 CHILD_ScaleHeight = CHILD_Dummy + 14;
inline constexpr u32 CHILD_ScaleWidth = CHILD_Dummy + 15;
inline constexpr u32 CHILD_DataType = CHILD_Dummy + 16;
inline constexpr u32 LCLABEL_NOLABEL = 1;

inline constexpr u32 LM_ADDCHILD = 0x540001;
inline constexpr u32 LM_ADDIMAGE = 0x540002;
inline constexpr u32 LM_REMOVECHILD = 0x540003;
inline constexpr u32 LM_MODIFYCHILD = 0x540004;

inline constexpr u32 PAGE_Dummy = LAYOUT_Dummy + 0x200;
inline constexpr u32 PAGE_Add = PAGE_Dummy + 1;
inline constexpr u32 PAGE_Remove = PAGE_Dummy + 2;
inline constexpr u32 PAGE_Current = PAGE_Dummy + 3;
inline constexpr u32 PAGE_FixedVert = PAGE_Dummy + 4;
inline constexpr u32 PAGE_FixedHoriz = PAGE_Dummy + 5;
inline constexpr u32 PAGE_Transparent = PAGE_Dummy + 6;
inline constexpr u32 PAGE_NoDispose = PAGE_Dummy + 7;

}
