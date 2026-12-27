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

// The attributes, node functions and values of the string, integer,
// checkbox, radiobutton, chooser and fuelgauge gadgets, and struct SGWork
// of string editing hooks, by the names and numbers their public headers
// give them.

namespace hombre::reaction {

inline constexpr u32 kFieldTags = 0x85000000;

// string.gadget, on top of strgclass's attributes
inline constexpr u32 STRINGA_MinVisible = kFieldTags + 0x55000;
inline constexpr u32 STRINGA_HookType = kFieldTags + 0x55001;
inline constexpr u32 STRINGA_GetBlockPos = kFieldTags + 0x55010;
inline constexpr u32 STRINGA_Mark = kFieldTags + 0x55011;
inline constexpr u32 STRINGA_AllowMarking = kFieldTags + 0x55012;
inline constexpr u32 STRINGA_InterimUpdates = kFieldTags + 0x55013;
inline constexpr u32 SHK_CUSTOM = 0;
inline constexpr u32 SHK_PASSWORD = 1;
inline constexpr u32 SHK_IPADDRESS = 2;
inline constexpr u32 SHK_FLOAT = 3;
inline constexpr u32 SHK_HEXIDECIMAL = 4;
inline constexpr u32 SHK_TELEPHONE = 5;
inline constexpr u32 SHK_UPPERCASE = 8;
inline constexpr u32 SHK_HOTKEY = 9;

// struct SGWork (intuition/sghooks.h), what a hook is asked and answers
inline constexpr u32 sgw_Gadget = 0;
inline constexpr u32 sgw_StringInfo = 4;
inline constexpr u32 sgw_WorkBuffer = 8;
inline constexpr u32 sgw_PrevBuffer = 12;
inline constexpr u32 sgw_Modes = 16;
inline constexpr u32 sgw_IEvent = 20;
inline constexpr u32 sgw_Code = 24;
inline constexpr u32 sgw_BufferPos = 26;
inline constexpr u32 sgw_NumChars = 28;
inline constexpr u32 sgw_Actions = 30;
inline constexpr u32 sgw_LongInt = 34;
inline constexpr u32 sgw_GadgetInfo = 38;
inline constexpr u32 sgw_EditOp = 42;
inline constexpr u32 SGWork_SIZEOF = 44;
inline constexpr u32 SGH_KEY = 1;
inline constexpr u32 SGH_CLICK = 2;
inline constexpr u32 SGA_USE = 1;
inline constexpr u32 SGA_END = 2;
inline constexpr u32 SGA_BEEP = 4;
inline constexpr u32 SGA_REUSE = 8;
inline constexpr u32 SGA_REDISPLAY = 0x10;
inline constexpr u32 SGA_NEXTACTIVE = 0x20;
inline constexpr u32 SGA_PREVACTIVE = 0x40;
inline constexpr u32 SGM_LONGINT = 0x40;
inline constexpr u32 SGM_EXITHELP = 0x80;
inline constexpr u32 EO_NOOP = 1;
inline constexpr u32 EO_DELBACKWARD = 2;
inline constexpr u32 EO_DELFORWARD = 3;
inline constexpr u32 EO_MOVECURSOR = 4;
inline constexpr u32 EO_ENTER = 5;
inline constexpr u32 EO_RESET = 6;
inline constexpr u32 EO_REPLACECHAR = 7;
inline constexpr u32 EO_INSERTCHAR = 8;
inline constexpr u32 EO_BADFORMAT = 9;
inline constexpr u32 EO_BIGCHANGE = 10;
inline constexpr u32 EO_UNDO = 11;
inline constexpr u32 EO_CLEAR = 12;
inline constexpr u32 EO_SPECIAL = 13;

inline constexpr u32 INTEGER_Dummy = kFieldTags + 0x2000;
inline constexpr u32 INTEGER_Number = INTEGER_Dummy + 1;
inline constexpr u32 INTEGER_MaxChars = INTEGER_Dummy + 2;
inline constexpr u32 INTEGER_Minimum = INTEGER_Dummy + 3;
inline constexpr u32 INTEGER_Maximum = INTEGER_Dummy + 4;
inline constexpr u32 INTEGER_Arrows = INTEGER_Dummy + 5;
inline constexpr u32 INTEGER_MinVisible = INTEGER_Dummy + 6;
inline constexpr u32 INTEGER_SkipVal = INTEGER_Dummy + 7;

inline constexpr u32 CHECKBOX_Dummy = kFieldTags + 0x11000;
inline constexpr u32 CHECKBOX_TextPen = CHECKBOX_Dummy + 1;
inline constexpr u32 CHECKBOX_FillTextPen = CHECKBOX_Dummy + 2;
inline constexpr u32 CHECKBOX_BackgroundPen = CHECKBOX_Dummy + 3;
inline constexpr u32 CHECKBOX_BevelStyle = CHECKBOX_Dummy + 4;
inline constexpr u32 CHECKBOX_TextPlace = CHECKBOX_Dummy + 5;
inline constexpr u32 CHECKBOX_Invert = CHECKBOX_Dummy + 6;
inline constexpr u32 PLACETEXT_LEFT = 1;

inline constexpr u32 RBNA_Dummy = 0x80000000 + 0x020000;
inline constexpr u32 RBNA_UserData = RBNA_Dummy + 1;
inline constexpr u32 RBNA_Label = RBNA_Dummy + 2;
inline constexpr u32 RBNA_HintInfo = RBNA_Dummy + 3;
inline constexpr u32 RBNA_Disabled = RBNA_Dummy + 4;
inline constexpr u32 RADIOBUTTON_Dummy = kFieldTags + 0x14000;
inline constexpr u32 RADIOBUTTON_Labels = RADIOBUTTON_Dummy + 1;
inline constexpr u32 RADIOBUTTON_Strings = RADIOBUTTON_Dummy + 2;
inline constexpr u32 RADIOBUTTON_Spacing = RADIOBUTTON_Dummy + 3;
inline constexpr u32 RADIOBUTTON_Selected = RADIOBUTTON_Dummy + 4;
inline constexpr u32 RADIOBUTTON_LabelPlace = RADIOBUTTON_Dummy + 5;
inline constexpr u32 RADIOBUTTON_LabelArray = RADIOBUTTON_Dummy + 6;

inline constexpr u32 CNA_Dummy = 0x80000000 + 0x5001500;
inline constexpr u32 CNA_Text = CNA_Dummy + 1;
inline constexpr u32 CNA_Image = CNA_Dummy + 2;
inline constexpr u32 CNA_SelImage = CNA_Dummy + 3;
inline constexpr u32 CNA_UserData = CNA_Dummy + 4;
inline constexpr u32 CNA_Separator = CNA_Dummy + 5;
inline constexpr u32 CNA_Disabled = CNA_Dummy + 6;
inline constexpr u32 CNA_BGPen = CNA_Dummy + 7;
inline constexpr u32 CNA_FGPen = CNA_Dummy + 8;
inline constexpr u32 CNA_ReadOnly = CNA_Dummy + 9;
inline constexpr u32 CNA_CopyText = CNA_Dummy + 10;
inline constexpr u32 CHOOSER_Dummy = kFieldTags + 0x1000;
inline constexpr u32 CHOOSER_PopUp = CHOOSER_Dummy + 1;
inline constexpr u32 CHOOSER_DropDown = CHOOSER_Dummy + 2;
inline constexpr u32 CHOOSER_Title = CHOOSER_Dummy + 3;
inline constexpr u32 CHOOSER_Labels = CHOOSER_Dummy + 4;
inline constexpr u32 CHOOSER_Selected = CHOOSER_Dummy + 5;
inline constexpr u32 CHOOSER_Width = CHOOSER_Dummy + 6;
inline constexpr u32 CHOOSER_AutoFit = CHOOSER_Dummy + 7;
inline constexpr u32 CHOOSER_MaxLabels = CHOOSER_Dummy + 9;
inline constexpr u32 CHOOSER_Offset = CHOOSER_Dummy + 10;
inline constexpr u32 CHOOSER_Hidden = CHOOSER_Dummy + 11;
inline constexpr u32 CHOOSER_LabelArray = CHOOSER_Dummy + 12;
inline constexpr u32 CHOOSER_Justification = CHOOSER_Dummy + 13;
inline constexpr u32 CHOOSER_SelectedNode = CHOOSER_Dummy + 15;
inline constexpr u32 CHOOSER_DeactivateOnMostRawKeys = CHOOSER_Dummy + 16;
inline constexpr u32 CHJ_LEFT = 0;
inline constexpr u32 CHJ_CENTER = 1;
inline constexpr u32 CHJ_RIGHT = 2;

inline constexpr u32 FUELGAUGE_Dummy = kFieldTags + 0x12000;
inline constexpr u32 FUELGAUGE_Min = FUELGAUGE_Dummy + 1;
inline constexpr u32 FUELGAUGE_Max = FUELGAUGE_Dummy + 2;
inline constexpr u32 FUELGAUGE_Level = FUELGAUGE_Dummy + 3;
inline constexpr u32 FUELGAUGE_Orientation = FUELGAUGE_Dummy + 4;
inline constexpr u32 FUELGAUGE_Percent = FUELGAUGE_Dummy + 5;
inline constexpr u32 FUELGAUGE_Ticks = FUELGAUGE_Dummy + 6;
inline constexpr u32 FUELGAUGE_ShortTicks = FUELGAUGE_Dummy + 7;
inline constexpr u32 FUELGAUGE_TickSize = FUELGAUGE_Dummy + 8;
inline constexpr u32 FUELGAUGE_TickPen = FUELGAUGE_Dummy + 9;
inline constexpr u32 FUELGAUGE_PercentPen = FUELGAUGE_Dummy + 10;
inline constexpr u32 FUELGAUGE_FillPen = FUELGAUGE_Dummy + 11;
inline constexpr u32 FUELGAUGE_EmptyPen = FUELGAUGE_Dummy + 12;
inline constexpr u32 FUELGAUGE_VarArgs = FUELGAUGE_Dummy + 13;
inline constexpr u32 FUELGAUGE_Justification = FUELGAUGE_Dummy + 14;
inline constexpr u32 FGORIENT_VERT = 1;
inline constexpr u32 FGJ_CENTER = 1;

// The keys the gadgets act on, as raw key codes.
inline constexpr u32 kKeySpace = 0x40;
inline constexpr u32 kKeyBackspace = 0x41;
inline constexpr u32 kKeyTab = 0x42;
inline constexpr u32 kKeyEnter = 0x43;
inline constexpr u32 kKeyReturn = 0x44;
inline constexpr u32 kKeyEscape = 0x45;
inline constexpr u32 kKeyDelete = 0x46;
inline constexpr u32 kKeyPageUp = 0x48;
inline constexpr u32 kKeyPageDown = 0x49;
inline constexpr u32 kKeyUp = 0x4C;
inline constexpr u32 kKeyDown = 0x4D;
inline constexpr u32 kKeyRight = 0x4E;
inline constexpr u32 kKeyLeft = 0x4F;
inline constexpr u32 kKeyF1 = 0x50;
inline constexpr u32 kKeyF10 = 0x59;
inline constexpr u32 kKeyHelp = 0x5F;
inline constexpr u32 kFirstQualifierKey = 0x60;
inline constexpr u32 kLastQualifierKey = 0x67;
inline constexpr u32 kKeyHome = 0x70;
inline constexpr u32 kKeyEnd = 0x71;
inline constexpr u32 kShiftKeys = 0x03;
inline constexpr u32 kControlKey = 0x08;
inline constexpr u32 kAltKeys = 0x30;
inline constexpr u32 kAmigaKeys = 0xC0;

}
