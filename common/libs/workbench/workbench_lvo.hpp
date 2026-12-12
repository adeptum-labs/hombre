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

// Library vector offsets of workbench.library, n of LVO -n, as the 3.1
// function description numbers them.
namespace workbench_lvo {

constexpr u32 UpdateWorkbench = 30;
constexpr u32 QuoteWorkbench = 36;
constexpr u32 StartWorkbench = 42;
constexpr u32 AddAppWindowA = 48;
constexpr u32 RemoveAppWindow = 54;
constexpr u32 AddAppIconA = 60;
constexpr u32 RemoveAppIcon = 66;
constexpr u32 AddAppMenuItemA = 72;
constexpr u32 RemoveAppMenuItem = 78;
// Private: IPrefs hands the Workbench its settings, a kind in D0 and its
// data in D1.
constexpr u32 WBConfig = 84;
constexpr u32 WBInfo = 90;
// The last vector of the library; the table reaches down to it.
constexpr u32 Last = 90;

}

}
