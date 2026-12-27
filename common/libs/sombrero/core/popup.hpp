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

// The list that pops up from a chooser or a button: where on the screen it
// opens, which row the pointer is on, and its picture. The rows come from a
// ListSource of one column. The owner opens the window or saves what is under
// it, and passes the pointer on in the same coordinates as the anchor's.

namespace hombre::sombrero {

class Popup {
public:
    struct Options {
        i32 row_height = 0;  // 0 for the font's and a little
        i32 least_width = 0; // the anchor's width is taken too
        i32 most_width = 0;  // the widest row may ask for, 0 for no limit
        u32 most_rows = 0;   // shown at once, 0 for as many as fit
        // The row the popup opens over: it comes to lie on the anchor.
        // kNoRow opens the popup below the anchor.
        u32 over = kNoRow;
        Rect screen{0, 0, kNoLimit, kNoLimit};
    };

    // Places the popup at the anchor, kept to the screen: below it, or above
    // where there is more room. The widest row gives the width.
    // It is closed until all rows were asked. False when the source went away on the way.
    bool open(const Canvas&, const Font&, const ListSource&, const Rect& anchor, const Options&);
    void close() {
        box_ = Rect{0, 0, -1, -1};
        lit_ = kNoRow;
    }
    bool is_open() const { return box_.x1 >= box_.x0; }
    // Counts from another place from now on, as from the corner of the
    // window the owner opened for it.
    void move_by(i32 x, i32 y) {
        box_ = Rect{box_.x0 + x, box_.y0 + y, box_.x1 + x, box_.y1 + y};
    }

    // The whole popup with its frame, and the room for its rows.
    const Rect& box() const { return box_; }
    Rect rows_box() const;
    u32 top() const { return top_; }
    u32 shown() const { return shown_; }

    // The row at a place, kNoRow for none.
    u32 row_at(i32 x, i32 y) const;
    // The row that is lit, which a release would take. One that is disabled
    // is never lit.
    u32 lit() const { return lit_; }
    // Whether the picture changed. Without alive the source went away in its
    // callback, and maybe the popup with it: nothing of either is touched
    // after that.
    struct Change {
        bool changed = false;
        bool alive = true;
    };
    Change light(u32 row);

    // The pointer moved: lights the row under it.
    Change track(i32 x, i32 y);
    // To be called for as long as the pointer stays above or below the rows,
    // at the pace of the timer: scrolls them by one.
    Change scroll_on(i32 x, i32 y);
    bool scroll_by(i32 rows);
    Change key(ListView::Key);
    // Lights the row and scrolls to it. Whether the picture changed.
    bool show(u32 row);

    // False when the source went away on the way.
    bool paint(const Canvas&) const;

private:
    Rect row_box(u32 row) const;
    u32 rows() const { return source_.rows != nullptr ? source_.rows(source_.ctx) : 0; }
    enum class Asked : u8 { Yes, No, Gone };
    Asked can_light(u32 row) const;

    ListSource source_{};
    Font font_{};
    Rect box_{0, 0, -1, -1};
    i32 row_height_ = 1;
    u32 shown_ = 0;
    u32 top_ = 0;
    u32 lit_ = kNoRow;
};

}
