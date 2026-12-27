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

#include "../../../types.hpp"

namespace hombre {

// The library vectors, their distance below the base.
namespace clicktab_lvo {

constexpr u32 CLICKTAB_GetClass = 30;
constexpr u32 AllocClickTabNodeA = 36;
constexpr u32 FreeClickTabNode = 42;
constexpr u32 SetClickTabNodeAttrsA = 48;
constexpr u32 GetClickTabNodeAttrsA = 54;

}

}
