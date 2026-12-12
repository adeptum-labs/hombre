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

// Library vector offsets of gadtools.library, n of LVO -n, as the 3.1
// function description numbers them.
namespace gadtools_lvo {

constexpr u32 CreateGadgetA = 30;
constexpr u32 FreeGadgets = 36;
constexpr u32 GT_SetGadgetAttrsA = 42;
constexpr u32 CreateMenusA = 48;
constexpr u32 FreeMenus = 54;
constexpr u32 LayoutMenuItemsA = 60;
constexpr u32 LayoutMenusA = 66;
constexpr u32 GT_GetIMsg = 72;
constexpr u32 GT_ReplyIMsg = 78;
constexpr u32 GT_RefreshWindow = 84;
constexpr u32 GT_BeginRefresh = 90;
constexpr u32 GT_EndRefresh = 96;
constexpr u32 GT_FilterIMsg = 102;
constexpr u32 GT_PostFilterIMsg = 108;
constexpr u32 CreateContext = 114;
constexpr u32 DrawBevelBoxA = 120;
constexpr u32 GetVisualInfoA = 126;
constexpr u32 FreeVisualInfo = 132;
// The last vector of the 3.1 library; the table reaches down to it.
constexpr u32 GT_GetGadgetAttrsA = 174;

}

}
