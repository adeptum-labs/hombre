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

// struct SGWork (intuition/sghooks.h) and the commands and actions of the
// editing hook of SetEditHook, by the names and numbers intuition/sghooks.h
// gives them. Intuition's own editing and the string gadget of ReAction
// share them.

namespace hombre::reaction {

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

}
