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

// Library vector offsets of utility.library, n of LVO -n, as the 3.1
// function description numbers them.
namespace utility_lvo {

constexpr u32 FindTagItem = 30;
constexpr u32 GetTagData = 36;
constexpr u32 PackBoolTags = 42;
constexpr u32 NextTagItem = 48;
constexpr u32 FilterTagChanges = 54;
constexpr u32 MapTags = 60;
constexpr u32 AllocateTagItems = 66;
constexpr u32 CloneTagItems = 72;
constexpr u32 FreeTagItems = 78;
constexpr u32 RefreshTagItemClones = 84;
constexpr u32 TagInArray = 90;
constexpr u32 FilterTagItems = 96;
constexpr u32 CallHookPkt = 102;
constexpr u32 Amiga2Date = 120;
constexpr u32 Date2Amiga = 126;
constexpr u32 CheckDate = 132;
constexpr u32 SMult32 = 138;
constexpr u32 UMult32 = 144;
constexpr u32 SDivMod32 = 150;
constexpr u32 UDivMod32 = 156;
constexpr u32 Stricmp = 162;
constexpr u32 Strnicmp = 168;
constexpr u32 ToUpper = 174;
constexpr u32 ToLower = 180;
constexpr u32 ApplyTagChanges = 186;
constexpr u32 SMult64 = 198;
constexpr u32 UMult64 = 204;
constexpr u32 PackStructureTags = 210;
constexpr u32 UnpackStructureTags = 216;
constexpr u32 AddNamedObject = 222;
constexpr u32 AllocNamedObjectA = 228;
constexpr u32 AttemptRemNamedObject = 234;
constexpr u32 FindNamedObject = 240;
constexpr u32 FreeNamedObject = 246;
constexpr u32 NamedObjectName = 252;
constexpr u32 ReleaseNamedObject = 258;
constexpr u32 RemNamedObject = 264;
// The last vector of the 3.1 library; the table reaches down to it.
constexpr u32 GetUniqueID = 270;

}

}
