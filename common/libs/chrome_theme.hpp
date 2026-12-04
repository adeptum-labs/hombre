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

#include "../types.hpp"

namespace hombre::chrome {

enum class Theme : u8 { Hombre = 0, Workbench31 = 1, AmigaOS4 = 2, Elementary = 3 };
constexpr u32 kThemeCount = 4;

// What a painter draws. Classic is the 3.1 look in DrawInfo pens.
enum class Skin : u8 { Classic, Hombre, AmigaOS4, Elementary };

Theme theme();
void set_theme(Theme);

constexpr Skin skin_of(Theme t, u32 depth) {
    if (depth < 5 || t == Theme::Workbench31) {
        return Skin::Classic;
    }
    return t == Theme::AmigaOS4 ? Skin::AmigaOS4
         : t == Theme::Elementary ? Skin::Elementary : Skin::Hombre;
}

inline Skin skin_for_depth(u32 depth) { return skin_of(theme(), depth); }

// The rows of a window's rounded top corners, from its first row down, and
// how many columns each row drops.
constexpr bool has_rounded_corners(Skin skin) {
    return skin == Skin::Hombre || skin == Skin::Elementary;
}

constexpr bool has_shadow(Skin skin) { return skin != Skin::Classic; }

constexpr u8 kHombreCornerInsets[3] = {3, 2, 1};
constexpr u8 kElementaryCornerInsets[5] = {5, 3, 2, 1, 1};

constexpr const u8* corner_insets(Skin skin) {
    return skin == Skin::Elementary ? kElementaryCornerInsets : kHombreCornerInsets;
}

constexpr u32 corner_inset_rows(Skin skin) {
    return skin == Skin::Elementary ? 5u : 3u;
}

}
