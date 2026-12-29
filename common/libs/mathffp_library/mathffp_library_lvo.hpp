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

// Library vector offsets of mathffp.library, n of LVO -n.
namespace mathffp_lvo {
constexpr u32 SPFix = 30;
constexpr u32 SPFlt = 36;
constexpr u32 SPCmp = 42;
constexpr u32 SPTst = 48;
constexpr u32 SPAbs = 54;
constexpr u32 SPNeg = 60;
constexpr u32 SPAdd = 66;
constexpr u32 SPSub = 72;
constexpr u32 SPMul = 78;
constexpr u32 SPDiv = 84;
constexpr u32 SPFloor = 90;
constexpr u32 SPCeil = 96;
constexpr u32 Last = 96;
}

}
