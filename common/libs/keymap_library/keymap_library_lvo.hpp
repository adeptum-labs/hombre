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

// Library vector offsets of keymap.library, n of LVO -n, as the 3.1
// function description numbers them.
namespace keymap_lvo {

constexpr u32 SetKeyMapDefault = 30;
constexpr u32 AskKeyMapDefault = 36;
constexpr u32 MapRawKey = 42;
constexpr u32 MapANSI = 48;
// The last vector of the 3.1 library; the table reaches down to it.
constexpr u32 Last = 48;

}

}
