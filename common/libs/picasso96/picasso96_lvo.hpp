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

// Library vector offsets of Picasso96API.library, n of LVO -n, as the
// developer kit of version 3.7 numbers them.
namespace picasso96_lvo {

constexpr u32 p96AllocBitMap = 30;
constexpr u32 p96FreeBitMap = 36;
constexpr u32 p96GetBitMapAttr = 42;
constexpr u32 p96LockBitMap = 48;
constexpr u32 p96UnlockBitMap = 54;
constexpr u32 p96BestModeIDTagList = 60;
constexpr u32 p96RequestModeIDTagList = 66;
constexpr u32 p96AllocModeListTagList = 72;
constexpr u32 p96FreeModeList = 78;
constexpr u32 p96GetModeIDAttr = 84;
constexpr u32 p96OpenScreenTagList = 90;
constexpr u32 p96CloseScreen = 96;
constexpr u32 p96WritePixelArray = 102;
constexpr u32 p96ReadPixelArray = 108;
constexpr u32 p96WritePixel = 114;
constexpr u32 p96ReadPixel = 120;
constexpr u32 p96RectFill = 126;
constexpr u32 p96WriteTrueColorData = 132;
constexpr u32 p96ReadTrueColorData = 138;
constexpr u32 p96PIP_OpenTagList = 144;
constexpr u32 p96PIP_Close = 150;
constexpr u32 p96PIP_SetTagList = 156;
constexpr u32 p96PIP_GetTagList = 162;
constexpr u32 p96PIP_GetIMsg = 168;
constexpr u32 p96PIP_ReplyIMsg = 174;
constexpr u32 p96GetRTGDataTagList = 180;
constexpr u32 p96GetBoardDataTagList = 186;
constexpr u32 p96EncodeColor = 192;
constexpr u32 p96BltBitMapTransparentRastPort = 198;

constexpr u32 Last = p96BltBitMapTransparentRastPort;

}

}
