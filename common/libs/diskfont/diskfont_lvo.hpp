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

// Library vector offsets of diskfont.library, n of LVO -n, as the 3.2 function
// description numbers them.
namespace diskfont_lvo {
constexpr u32 OpenDiskFont = 30;
constexpr u32 AvailFonts = 36;
constexpr u32 NewFontContents = 42;
constexpr u32 DisposeFontContents = 48;
constexpr u32 NewScaledDiskFont = 54;
constexpr u32 GetDiskFontCtrl = 60;
constexpr u32 SetDiskFontCtrlA = 66;
constexpr u32 EOpenEngine = 72;
constexpr u32 ECloseEngine = 78;
constexpr u32 ESetInfoA = 84;
constexpr u32 EObtainInfoA = 90;
constexpr u32 EReleaseInfoA = 96;
constexpr u32 OpenOutlineFont = 102;
constexpr u32 CloseOutlineFont = 108;
constexpr u32 WriteFontContents = 114;
constexpr u32 WriteDiskFontHeaderA = 120;
constexpr u32 ObtainCharsetInfo = 126;
constexpr u32 Last = 126;
}

}
