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

#include "reaction_ndk.hpp"

// The attributes, methods and values of listbrowser.gadget and its nodes, by
// the names and numbers their public header gives them.

namespace hombre::reaction {

inline constexpr u32 LISTBROWSER_Dummy = REACTION_Dummy + 0x3000;
inline constexpr u32 LISTBROWSER_Top = LISTBROWSER_Dummy + 1;
inline constexpr u32 LISTBROWSER_Labels = LISTBROWSER_Dummy + 3;
inline constexpr u32 LISTBROWSER_Selected = LISTBROWSER_Dummy + 4;
inline constexpr u32 LISTBROWSER_SelectedNode = LISTBROWSER_Dummy + 5;
inline constexpr u32 LISTBROWSER_MultiSelect = LISTBROWSER_Dummy + 6;
inline constexpr u32 LISTBROWSER_VertSeparators = LISTBROWSER_Dummy + 7;
inline constexpr u32 LISTBROWSER_ColumnInfo = LISTBROWSER_Dummy + 8;
inline constexpr u32 LISTBROWSER_MakeVisible = LISTBROWSER_Dummy + 9;
inline constexpr u32 LISTBROWSER_VirtualWidth = LISTBROWSER_Dummy + 10;
inline constexpr u32 LISTBROWSER_Borderless = LISTBROWSER_Dummy + 11;
inline constexpr u32 LISTBROWSER_VerticalProp = LISTBROWSER_Dummy + 12;
inline constexpr u32 LISTBROWSER_HorizontalProp = LISTBROWSER_Dummy + 13;
inline constexpr u32 LISTBROWSER_Left = LISTBROWSER_Dummy + 14;
inline constexpr u32 LISTBROWSER_AutoFit = LISTBROWSER_Dummy + 16;
inline constexpr u32 LISTBROWSER_ColumnTitles = LISTBROWSER_Dummy + 17;
inline constexpr u32 LISTBROWSER_ShowSelected = LISTBROWSER_Dummy + 18;
inline constexpr u32 LISTBROWSER_VPropTotal = LISTBROWSER_Dummy + 19;
inline constexpr u32 LISTBROWSER_VPropTop = LISTBROWSER_Dummy + 20;
inline constexpr u32 LISTBROWSER_VPropVisible = LISTBROWSER_Dummy + 21;
inline constexpr u32 LISTBROWSER_HPropTotal = LISTBROWSER_Dummy + 22;
inline constexpr u32 LISTBROWSER_HPropTop = LISTBROWSER_Dummy + 23;
inline constexpr u32 LISTBROWSER_HPropVisible = LISTBROWSER_Dummy + 24;
inline constexpr u32 LISTBROWSER_MouseX = LISTBROWSER_Dummy + 25;
inline constexpr u32 LISTBROWSER_MouseY = LISTBROWSER_Dummy + 26;
inline constexpr u32 LISTBROWSER_Hierarchical = LISTBROWSER_Dummy + 27;
inline constexpr u32 LISTBROWSER_ShowImage = LISTBROWSER_Dummy + 28;
inline constexpr u32 LISTBROWSER_HideImage = LISTBROWSER_Dummy + 29;
inline constexpr u32 LISTBROWSER_LeafImage = LISTBROWSER_Dummy + 30;
inline constexpr u32 LISTBROWSER_ScrollRaster = LISTBROWSER_Dummy + 31;
inline constexpr u32 LISTBROWSER_Spacing = LISTBROWSER_Dummy + 32;
inline constexpr u32 LISTBROWSER_Editable = LISTBROWSER_Dummy + 33;
inline constexpr u32 LISTBROWSER_Position = LISTBROWSER_Dummy + 34;
inline constexpr u32 LISTBROWSER_EditNode = LISTBROWSER_Dummy + 35;
inline constexpr u32 LISTBROWSER_EditColumn = LISTBROWSER_Dummy + 36;
inline constexpr u32 LISTBROWSER_RelEvent = LISTBROWSER_Dummy + 37;
inline constexpr u32 LISTBROWSER_NumSelected = LISTBROWSER_Dummy + 38;
inline constexpr u32 LISTBROWSER_EditTags = LISTBROWSER_Dummy + 39;
inline constexpr u32 LISTBROWSER_RelColumn = LISTBROWSER_Dummy + 40;
inline constexpr u32 LISTBROWSER_HorizSeparators = LISTBROWSER_Dummy + 41;
inline constexpr u32 LISTBROWSER_CheckImage = LISTBROWSER_Dummy + 42;
inline constexpr u32 LISTBROWSER_UncheckedImage = LISTBROWSER_Dummy + 43;
inline constexpr u32 LISTBROWSER_TotalNodes = LISTBROWSER_Dummy + 44;
inline constexpr u32 LISTBROWSER_MinNodeSize = LISTBROWSER_Dummy + 45;
inline constexpr u32 LISTBROWSER_TitleClickable = LISTBROWSER_Dummy + 46;
inline constexpr u32 LISTBROWSER_MinVisible = LISTBROWSER_Dummy + 47;
inline constexpr u32 LISTBROWSER_PersistSelect = LISTBROWSER_Dummy + 50;
inline constexpr u32 LISTBROWSER_CursorSelect = LISTBROWSER_Dummy + 51;
inline constexpr u32 LISTBROWSER_CursorNode = LISTBROWSER_Dummy + 52;
inline constexpr u32 LISTBROWSER_FastRender = LISTBROWSER_Dummy + 53;
inline constexpr u32 LISTBROWSER_TotalVisibleNodes = LISTBROWSER_Dummy + 54;
inline constexpr u32 LISTBROWSER_WrapText = LISTBROWSER_Dummy + 55;
inline constexpr u32 LISTBROWSER_MemPool = LISTBROWSER_Dummy + 56;
inline constexpr u32 LISTBROWSER_Bottom = LISTBROWSER_Dummy + 57;
inline constexpr u32 LISTBROWSER_MakeNodeVisible = LISTBROWSER_Dummy + 58;
inline constexpr u32 LISTBROWSER_AutoVirtualWidth = LISTBROWSER_Dummy + 59;
inline constexpr u32 LISTBROWSER_HintInfoHook = LISTBROWSER_Dummy + 60;
inline constexpr u32 LISTBROWSER_SortColumn = LISTBROWSER_Dummy + 61;
inline constexpr u32 LISTBROWSER_Striping = LISTBROWSER_Dummy + 62;
inline constexpr u32 LISTBROWSER_AllowNoSelection = LISTBROWSER_Dummy + 63;
inline constexpr u32 LISTBROWSER_AutoWheel = LISTBROWSER_Dummy + 64;
inline constexpr u32 LISTBROWSER_StayActive = LISTBROWSER_Dummy + 65;
inline constexpr u32 LISTBROWSER_EditTrigger = LISTBROWSER_Dummy + 66;

inline constexpr u32 LBNA_Dummy = 0x85003500;
inline constexpr u32 LBNA_Selected = LBNA_Dummy + 1;
inline constexpr u32 LBNA_Flags = LBNA_Dummy + 2;
inline constexpr u32 LBNA_UserData = LBNA_Dummy + 3;
inline constexpr u32 LBNA_Column = LBNA_Dummy + 4;
inline constexpr u32 LBNCA_Text = LBNA_Dummy + 5;
inline constexpr u32 LBNCA_Integer = LBNA_Dummy + 6;
inline constexpr u32 LBNCA_FGPen = LBNA_Dummy + 7;
inline constexpr u32 LBNCA_BGPen = LBNA_Dummy + 8;
inline constexpr u32 LBNCA_Image = LBNA_Dummy + 9;
inline constexpr u32 LBNCA_SelImage = LBNA_Dummy + 10;
inline constexpr u32 LBNCA_HorizJustify = LBNA_Dummy + 11;
inline constexpr u32 LBNA_Generation = LBNA_Dummy + 12;
inline constexpr u32 LBNCA_Editable = LBNA_Dummy + 13;
inline constexpr u32 LBNCA_MaxChars = LBNA_Dummy + 14;
inline constexpr u32 LBNCA_CopyText = LBNA_Dummy + 15;
inline constexpr u32 LBNA_CheckBox = LBNA_Dummy + 16;
inline constexpr u32 LBNA_Checked = LBNA_Dummy + 17;
inline constexpr u32 LBNA_NodeSize = LBNA_Dummy + 18;
inline constexpr u32 LBNCA_EditTags = LBNA_Dummy + 19;
inline constexpr u32 LBNCA_RenderHook = LBNA_Dummy + 20;
inline constexpr u32 LBNCA_HookHeight = LBNA_Dummy + 22;
inline constexpr u32 LBNA_MemPool = LBNA_Dummy + 23;
inline constexpr u32 LBNA_NumColumns = LBNA_Dummy + 24;
inline constexpr u32 LBNA_Priority = LBNA_Dummy + 25;
inline constexpr u32 LBNCA_CopyInteger = LBNA_Dummy + 26;
inline constexpr u32 LBNCA_WordWrap = LBNA_Dummy + 27;
inline constexpr u32 LBNCA_VertJustify = LBNA_Dummy + 28;
inline constexpr u32 LBNCA_FillPen = LBNA_Dummy + 29;
inline constexpr u32 LBCIA_MemPool = LBNA_Dummy + 50;
inline constexpr u32 LBCIA_Column = LBNA_Dummy + 51;
inline constexpr u32 LBCIA_Title = LBNA_Dummy + 52;
inline constexpr u32 LBCIA_Weight = LBNA_Dummy + 53;
inline constexpr u32 LBCIA_Width = LBNA_Dummy + 54;
inline constexpr u32 LBCIA_Flags = LBNA_Dummy + 55;
inline constexpr u32 LBNCA_SoftStyle = LBNA_Dummy + 56;
inline constexpr u32 LBCIA_UserData = LBNA_Dummy + 57;
inline constexpr u32 LBCIA_AutoSort = LBNA_Dummy + 58;
inline constexpr u32 LBCIA_SortDirection = LBNA_Dummy + 59;
inline constexpr u32 LBCIA_CompareHook = LBNA_Dummy + 60;
inline constexpr u32 LBCIA_Sortable = LBNA_Dummy + 61;
inline constexpr u32 LBCIA_DraggableSeparator = LBNA_Dummy + 62;
inline constexpr u32 LBCIA_Separator = LBNA_Dummy + 63;
inline constexpr u32 LBCIA_SortArrow = LBNA_Dummy + 64;
inline constexpr u32 LBCIA_CopyTitle = LBNA_Dummy + 65;
inline constexpr u32 LBCIA_SoftStyle = LBNA_Dummy + 66;
inline constexpr u32 LBCIA_HorizJustify = LBNA_Dummy + 67;

inline constexpr u32 LBFLG_READONLY = 1;
inline constexpr u32 LBFLG_CUSTOMPENS = 2;
inline constexpr u32 LBFLG_HASCHILDREN = 4;
inline constexpr u32 LBFLG_SHOWCHILDREN = 8;
inline constexpr u32 LBFLG_HIDDEN = 16;
inline constexpr u32 LCJ_LEFT = 0;
inline constexpr u32 LCJ_CENTER = 1;
inline constexpr u32 LCJ_RIGHT = 2;
inline constexpr u32 LRJ_BOTTOM = 0;
inline constexpr u32 LRJ_CENTER = 1;
inline constexpr u32 LRJ_TOP = 2;

inline constexpr u32 CIF_FIXED = 1;
inline constexpr u32 CIF_DRAGGABLE = 2;
inline constexpr u32 CIF_NOSEPARATORS = 4;
inline constexpr u32 CIF_SORTABLE = 8;
inline constexpr u32 CIF_CENTER = 16;
inline constexpr u32 CIF_RIGHT = 32;

// struct ColumnInfo
inline constexpr u32 ci_Width = 0;
inline constexpr u32 ci_Title = 2;
inline constexpr u32 ci_Flags = 6;
inline constexpr u32 ColumnInfo_SIZEOF = 10;

inline constexpr u32 LBP_LINEUP = 1;
inline constexpr u32 LBP_LINEDOWN = 2;
inline constexpr u32 LBP_PAGEUP = 3;
inline constexpr u32 LBP_PAGEDOWN = 4;
inline constexpr u32 LBP_TOP = 5;
inline constexpr u32 LBP_BOTTOM = 6;
inline constexpr u32 LBP_SHIFTLEFT = 10;
inline constexpr u32 LBP_SHIFTRIGHT = 11;
inline constexpr u32 LBP_LEFTEDGE = 12;
inline constexpr u32 LBP_RIGHTEDGE = 13;
inline constexpr u32 LBP_PAGELEFT = 14;
inline constexpr u32 LBP_PAGERIGHT = 15;

inline constexpr u32 LBRE_NORMAL = 1;
inline constexpr u32 LBRE_HIDECHILDREN = 2;
inline constexpr u32 LBRE_SHOWCHILDREN = 4;
inline constexpr u32 LBRE_EDIT = 8;
inline constexpr u32 LBRE_DOUBLECLICK = 16;
inline constexpr u32 LBRE_CHECKED = 32;
inline constexpr u32 LBRE_UNCHECKED = 64;
inline constexpr u32 LBRE_TITLECLICK = 128;
inline constexpr u32 LBRE_COLUMNADJUST = 256;

// LISTBROWSER_EditTrigger
inline constexpr u32 LBET_DOUBLECLICK = 0;
inline constexpr u32 LBET_DELAYEDSECOND = 1;

inline constexpr u32 LBS_NONE = 0;
inline constexpr u32 LBS_ROWS = 1;
inline constexpr u32 LBMSORT_FORWARD = 0;
inline constexpr u32 LBMSORT_REVERSE = 1;

// What a cell's hook is sent, and struct LBDrawMsg.
inline constexpr u32 LB_DRAW = 0x202;
inline constexpr u32 LBR_NORMAL = 0;
inline constexpr u32 LBR_SELECTED = 1;
inline constexpr u32 lbdm_RastPort = 4;
inline constexpr u32 lbdm_DrawInfo = 8;
inline constexpr u32 lbdm_Bounds = 12;
inline constexpr u32 lbdm_State = 20;
inline constexpr u32 LBDrawMsg_SIZEOF = 24;

// struct LBSortMsg, what a sorting hook is sent.
inline constexpr u32 lbsm_TypeA = 0;
inline constexpr u32 lbsm_DataA = 4;
inline constexpr u32 lbsm_UserDataA = 8;
inline constexpr u32 lbsm_TypeB = 12;
inline constexpr u32 lbsm_DataB = 16;
inline constexpr u32 lbsm_UserDataB = 20;
inline constexpr u32 lbsm_Column = 24;
inline constexpr u32 lbsm_Direction = 26;
inline constexpr u32 LBSortMsg_SIZEOF = 30;

// The methods and the fields of their messages.
inline constexpr u32 LBM_ADDNODE = 0x580001;
inline constexpr u32 LBM_REMNODE = 0x580002;
inline constexpr u32 LBM_EDITNODE = 0x580003;
inline constexpr u32 LBM_SORT = 0x580004;
inline constexpr u32 LBM_SHOWCHILDREN = 0x580005;
inline constexpr u32 LBM_HIDECHILDREN = 0x580006;
inline constexpr u32 lbm_GInfo = 4;
inline constexpr u32 lbm_Node = 8;
inline constexpr u32 lbm_NodeAttrs = 12;
inline constexpr u32 lbm_Depth = 12;
inline constexpr u32 lbs_Column = 8;
inline constexpr u32 lbs_Direction = 12;
inline constexpr u32 lbs_CompareHook = 16;

}
