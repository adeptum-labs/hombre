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

// Vector offsets of console.device past its device vectors, n of LVO -n.
namespace console_lvo {

constexpr u32 CDInputHandler = 42;
constexpr u32 RawKeyConvert = 48;
// Private since 2.0: the text snipped from a console window, and the hooks
// told when it changes. ConClip uses them.
constexpr u32 GetConSnip = 54;
constexpr u32 SetConSnip = 60;
constexpr u32 AddConSnipHook = 66;
constexpr u32 RemConSnipHook = 72;

}

}
