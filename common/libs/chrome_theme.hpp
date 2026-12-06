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

// What a painter draws. Classic is the 3.1 look in DrawInfo pens.
enum class Skin : u8 { Classic, Hombre, OS4, Elementary };

// How a theme's colours follow the Palette preferences: Pens computes them
// from the DrawInfo pens, Shift shifts and tints the theme's own colours by
// how far the pens are from the 3.1 defaults, Fixed ignores the pens.
enum class Follow : u8 { Pens, Shift, Fixed };

struct ThemeInfo {
    Skin skin;
    Follow follow;
    // Themes of one skin with the same number draw the same pictures.
    u8 pictures;
};

}  // namespace hombre::chrome

// The Theme enum, kThemeCount, kDefaultTheme and kThemeInfo, written by
// tools/mktheme.py from the theme folders. The default theme has id 0.
#include "theme_list.hpp"

namespace hombre::chrome {

// Stands for the theme in force when a picture is drawn.
constexpr u8 kCurrentTheme = 0xFF;

Theme theme();
void set_theme(Theme);

constexpr Skin theme_skin(Theme t) {
    const u32 index = static_cast<u32>(t);
    return kThemeInfo[index < kThemeCount ? index : 0].skin;
}

constexpr Follow theme_follow(Theme t) {
    const u32 index = static_cast<u32>(t);
    return kThemeInfo[index < kThemeCount ? index : 0].follow;
}

constexpr u8 theme_pictures(Theme t) {
    const u32 index = static_cast<u32>(t);
    return kThemeInfo[index < kThemeCount ? index : 0].pictures;
}

constexpr Skin skin_of(Theme t, u32 depth) {
    return depth < 5 ? Skin::Classic : theme_skin(t);
}

// True when a screen of this depth draws its chrome differently under the
// two themes: another skin, or the same skin with pictures of the theme's
// own. The colours of a theme are no reason: they are pens, and the pens are
// written to the palette. A screen of fewer than five planes draws the
// classic chrome, which has no pictures.
constexpr bool chrome_differs(Theme from, Theme to, u32 depth) {
    return skin_of(from, depth) != skin_of(to, depth) ||
           (depth >= 5 && theme_pictures(from) != theme_pictures(to));
}

inline Skin skin_for_depth(u32 depth) { return skin_of(theme(), depth); }

// The rows of a window's rounded top corners, from its first row down, and
// how many columns each row drops.
constexpr bool has_rounded_corners(Skin skin) {
    return skin == Skin::Hombre || skin == Skin::Elementary;
}

constexpr bool has_shadow(Skin skin) { return skin != Skin::Classic; }

// The monitor of such a skin paints a backdrop of its own around its window
// (otherwise pen 0), and its text is anti-aliased in ramps of its inks.
constexpr bool has_backdrop(Skin skin) { return skin == Skin::OS4 || skin == Skin::Elementary; }

constexpr bool smooths_text(Skin skin) { return has_backdrop(skin); }

constexpr u8 kHombreCornerInsets[3] = {3, 2, 1};
constexpr u8 kElementaryCornerInsets[5] = {5, 3, 2, 1, 1};

constexpr const u8* corner_insets(Skin skin) {
    return skin == Skin::Elementary ? kElementaryCornerInsets : kHombreCornerInsets;
}

constexpr u32 corner_inset_rows(Skin skin) {
    return skin == Skin::Elementary ? 5u : 3u;
}

}
