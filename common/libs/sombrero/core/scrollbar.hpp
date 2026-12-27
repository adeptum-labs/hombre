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

#include "paint.hpp"

// The bar that scrolls a view: a knob in a track, with a button at either end
// or both beside one another at the far end, as the owner likes. Places are
// counted in units of the owner's, rows or pixels, as many as a long holds.

namespace hombre::sombrero {

struct ScrollRange {
    u32 top = 0;
    u32 visible = 1;
    u32 total = 1;

    // The largest top.
    u32 most() const { return total > visible ? total - visible : 0; }
};

struct ScrollBar {
    Rect box{0, 0, -1, -1};
    bool upright = true;
    bool arrows = true;
    ScrollRange range{};

    enum class Part : u8 { None, Knob, Before, After, Less, More };

    Rect track() const;
    Rect knob() const;
    // The arrow buttons, empty without them or in a box too short for them.
    Rect less() const;
    Rect more() const;
    Part hit(i32 x, i32 y) const;
    // Where along the bar a point of the box is.
    i32 along(i32 x, i32 y) const { return upright ? y : x; }
    // From where along the bar to where the knob's beginning is.
    i32 knob_start() const;
    // The top the knob stands for when it begins there.
    u32 top_at(i32 start) const;
};

// The least a bar takes across and along.
inline constexpr i32 kScrollThick = 16;
inline constexpr i32 kScrollLeast = 12;

// Draws the bar; held is the part that is pressed. The knob alone moves in
// a track that was drawn before with only_track.
void paint_scrollbar(const Canvas&, const ScrollBar&, ScrollBar::Part held, State = {},
                     bool only_track = false);

}
