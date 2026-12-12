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

// Library vector offsets of cybergraphics.library, n of LVO -n, as the 41
// function descriptions number them.
namespace cybergraphics_lvo {

constexpr u32 IsCyberModeID = 54;
constexpr u32 BestCModeIDTagList = 60;
constexpr u32 CModeRequestTagList = 66;
constexpr u32 AllocCModeListTagList = 72;
constexpr u32 FreeCModeList = 78;
constexpr u32 ScalePixelArray = 90;
constexpr u32 GetCyberMapAttr = 96;
constexpr u32 GetCyberIDAttr = 102;
constexpr u32 ReadRGBPixel = 108;
constexpr u32 WriteRGBPixel = 114;
constexpr u32 ReadPixelArray = 120;
constexpr u32 WritePixelArray = 126;
constexpr u32 MovePixelArray = 132;
constexpr u32 InvertPixelArray = 144;
constexpr u32 FillPixelArray = 150;
constexpr u32 DoCDrawMethodTagList = 156;
constexpr u32 CVideoCtrlTagList = 162;
constexpr u32 LockBitMapTagList = 168;
constexpr u32 UnLockBitMap = 174;
constexpr u32 UnLockBitMapTagList = 180;
constexpr u32 ExtractColor = 186;
constexpr u32 WriteLUTPixelArray = 198;

}

}
