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

// Library vector offsets of layers.library, n of LVO -n, as the 3.1 function
// description numbers them.
namespace layers_lvo {

constexpr u32 CreateUpfrontLayer = 36;
constexpr u32 DeleteLayer = 90;
constexpr u32 LockLayer = 96;
constexpr u32 UnlockLayer = 102;
constexpr u32 LockLayers = 108;
constexpr u32 UnlockLayers = 114;
constexpr u32 LockLayerInfo = 120;
constexpr u32 WhichLayer = 132;
constexpr u32 UnlockLayerInfo = 138;
constexpr u32 NewLayerInfo = 144;
constexpr u32 DisposeLayerInfo = 150;
constexpr u32 InstallClipRegion = 174;
constexpr u32 InstallLayerHook = 198;
constexpr u32 InstallLayerInfoHook = 204;
// The last vector of the 3.1 library, DoHookClipRects; the table reaches
// down to it.
constexpr u32 Last = 216;

}

}
