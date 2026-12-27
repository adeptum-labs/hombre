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

#include "listview.hpp"
#include "paint.hpp"

// Marks with a text beside them, one alone or several below each other of
// which one is chosen, the button a list pops up from, and going through
// choices with the keys.

namespace hombre::sombrero {

struct Size {
    i32 width = 0;
    i32 height = 0;
};

// The size of a mark beside a text in the font.
Size check_size(const Font&);
Size radio_size(const Font&);

// Where in its box a mark and the text beside it lie: the mark at the left,
// or with text_left at the right of the text.
struct Marked {
    Rect mark;
    Rect text;
};
inline constexpr i32 kMarkGap = 6;
Marked place_marked(const Rect& box, Size mark, bool text_left);

// Rows of one height with room between them, from the top of a box.
struct Rows {
    u32 count = 0;
    i32 row_height = 1;
    i32 spacing = 0;

    i32 height() const;
    Rect row(const Rect& box, u32 at) const;
    // The row at a height of the box, or the nearest one, the room between
    // two belonging to the upper; kNoRow without rows.
    u32 row_at(const Rect& box, i32 y) const;
};

// The button of a popup list: what it says, and at its right a mark, an
// arrow down for a list of things to do or one each way for a choice.
struct Picker {
    Rect text;
    Rect mark;
};
// What it takes round its text, and the parts of its box.
Edges picker_edges();
Picker place_picker(const Rect& box);
void paint_picker(const Canvas&, const Rect& box, bool drop, State, bool focus);

// The next choice after from, or before it, for which can says yes, going
// round at the end; from itself where there is no other, kNoRow where it is
// none either. can(row) must run no code that changes the choices.
template <typename Can>
u32 next_choice(u32 from, u32 count, bool back, Can can) {
    if (count == 0) {
        return kNoRow;
    }
    u32 at = from < count ? from : back ? 0 : count - 1;
    for (u32 step = 0; step < count; ++step) {
        at = back ? (at == 0 ? count - 1 : at - 1) : at + 1 == count ? 0 : at + 1;
        if (can(at)) {
            return at;
        }
    }
    return kNoRow;
}

}
