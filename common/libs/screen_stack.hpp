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

// How screens stacked front to back share the rows of a display. A screen
// shows from the row its top is on down to the first row of the nearest
// screen in front of it; the screens behind show only above it. The
// display counts host rows of its box, Intuition rows of the front
// screen's view: both ask the same arithmetic, so the screen a click
// reaches is the one drawn there.
namespace hombre::screen_stack {

// A screen: the row of its view its top is on, and the rows of that view.
struct Stacked {
    u32 top;
    u32 view_height;
};

// Rows from top, end excluded.
struct Band {
    u32 top;
    u32 bottom;
    constexpr bool empty() const { return top >= bottom; }
};

// The first of rows rows that shows row top of a view view_height rows
// high, rounded up.
constexpr u32 first_row(u32 top, u32 view_height, u32 rows) {
    return static_cast<u32>((u64{top} * rows + view_height - 1) / view_height);
}

// The rows screen i of screens, front first, shows on, where first(top,
// view_height) is the first of rows rows that shows a row of a view.
template <typename First>
constexpr Band band_of(const Stacked* screens, u32 i, u32 rows, First first) {
    u32 bottom = rows;
    for (u32 j = 0; j < i; ++j) {
        const u32 row = first(screens[j].top, screens[j].view_height);
        bottom = row < bottom ? row : bottom;
    }
    const u32 top = first(screens[i].top, screens[i].view_height);
    return Band{top < bottom ? top : bottom, bottom};
}

constexpr Band band_of(const Stacked* screens, u32 i, u32 rows) {
    return band_of(screens, i, rows, [rows](u32 top, u32 view_height) {
        return first_row(top, view_height, rows);
    });
}

// The screen of count showing on row, count when none does.
constexpr u32 screen_at(const Stacked* screens, u32 count, u32 row, u32 rows) {
    for (u32 i = 0; i < count; ++i) {
        if (row >= first_row(screens[i].top, screens[i].view_height, rows)) {
            return i;
        }
    }
    return count;
}

}
