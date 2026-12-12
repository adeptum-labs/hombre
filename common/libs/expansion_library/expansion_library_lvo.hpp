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

// Library vector offsets of expansion.library, n of LVO -n.
namespace expansion_lvo {
constexpr u32 AddConfigDev = 30;
constexpr u32 AddBootNode = 36;
constexpr u32 AllocConfigDev = 48;
constexpr u32 FindConfigDev = 72;
constexpr u32 FreeConfigDev = 84;
constexpr u32 RemConfigDev = 108;
constexpr u32 ObtainConfigBinding = 120;
constexpr u32 ReleaseConfigBinding = 126;
constexpr u32 SetCurrentBinding = 132;
constexpr u32 GetCurrentBinding = 138;
constexpr u32 MakeDosNode = 144;
constexpr u32 AddDosNode = 150;
constexpr u32 Last = 162;
}

}
