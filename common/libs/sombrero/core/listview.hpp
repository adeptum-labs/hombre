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

#include "../../../nothrow_array.hpp"
#include "paint.hpp"

// A list of rows in columns, with a selection and a place it is scrolled to.
// The rows belong to a source, asked through callbacks each time they are
// needed: the view keeps no row, only numbers, so its owner may change the
// list at any time and then calls rows_changed. The owner draws the frame and
// the scrollers; the view draws what is inside its box.
//
// Where a callback ends in code that may do away with the view, as a guest's
// hook may, it returns false. The view then touches neither itself nor the
// canvas again and its call returns false as well. A callback may take rows
// away and still return true: the count is asked for again before each row.
// rows and height themselves must run no such code.

namespace hombre::sombrero {

inline constexpr u32 kNoRow = 0xFFFFFFFF;

enum RowFlags : u32 {
    kRowChosen = 1,
    kRowDisabled = 2,  // ghosted, and not to be chosen
    kRowFixed = 4,     // not to be chosen, but not ghosted
};

// What a cell shows. The characters stay the source's and need hold only
// until its next callback.
struct Cell {
    const u8* chars = nullptr;
    u32 length = 0;
    Align align = Align::Start;
    i32 indent = 0;       // before the text or the picture
    i32 pen = -1;         // of the text, -1 for the skin's
    i32 ground = -1;      // under an unchosen cell, -1 for the row's
    i32 chosen_pen = -1;  // the same of a chosen cell
    i32 chosen_ground = -1;
    bool picture = false; // paint_cell draws it, after the ground is laid
};

struct ListSource {
    void* ctx = nullptr;
    u32 (*rows)(void* ctx) = nullptr;
    // All of these may be null but cell.
    bool (*flags)(void* ctx, u32 row, u32& flags) = nullptr;
    bool (*cell)(void* ctx, u32 row, u32 column, Cell&) = nullptr;
    bool (*paint_cell)(void* ctx, const Canvas&, const Rect& box, u32 row, u32 column,
                       bool chosen) = nullptr;
    // The height of one row, where they differ. At least 1.
    i32 (*height)(void* ctx, u32 row) = nullptr;
    // A row is chosen, or no longer. The source keeps it, and tells of it
    // in flags.
    bool (*choose)(void* ctx, u32 row, bool on) = nullptr;
};

// Which way the rows are sorted by a column, for the arrow in its title.
enum class Sorted : u8 { No, Down, Up };

struct Column {
    // Of the width the fixed columns leave; with 0 the column is `width`
    // wide.
    u32 weight = 100;
    i32 width = 0;
    i32 least = 8;
    const u8* title = nullptr;  // the owner's
    u32 title_length = 0;
    Align title_align = Align::Start;
    bool line = false;       // a line on its right
    bool draggable = false;  // which the user may move
    Sorted sorted = Sorted::No;
    // Where it is, set by the view: from the left of the rows, before they
    // are scrolled sideways.
    i32 x0 = 0;
    i32 x1 = -1;
};

enum class Choosing : u8 { None, One, Many };

class ListView {
public:
    void set_source(const ListSource& source) { source_ = source; }
    void set_font(const Font&);
    // The height of rows whose source gives none, 0 for the font's.
    void set_row_height(i32 height);
    // Copies the columns; none is one column. False when there is no memory
    // for them, with the columns as they were.
    bool set_columns(const Column* columns, u32 count);
    void set_titles(bool shown);
    void set_striped(bool striped) { striped_ = striped; }
    void set_lines(bool lines) { lines_ = lines; }  // under each row
    void set_choosing(Choosing choosing) { choosing_ = choosing; }
    // Rows wider than the box, which can then be scrolled sideways; 0 for
    // the box's own width.
    void set_width(i32 pixels) { width_ = pixels; }
    // The title that is held down, kNoRow for none.
    void set_held_title(u32 column) { held_title_ = column; }
    // The room for titles and rows.
    void set_box(const Rect&);
    // Rows were added, taken or changed: keeps the place inside the list.
    void rows_changed();

    u32 column_count() const { return columns_.empty() ? 1 : columns_.size(); }
    const Column& column(u32 i) const { return columns_.empty() ? only_ : columns_[i]; }
    const Rect& box() const { return box_; }
    Rect title_box() const;
    Rect rows_box() const;
    i32 row_height(u32 row) const;
    i32 title_height() const;
    u32 rows() const;

    // Scrolling. Each setter keeps to the list's ends and returns whether
    // the place changed.
    u32 top() const { return top_; }
    bool set_top(u32 row);
    bool scroll_by(i32 rows);
    // The rows wholly shown, and the largest top.
    u32 shown() const;
    u32 last_top() const;
    bool show_row(u32 row);
    i32 left() const { return left_; }
    bool set_left(i32 pixels);
    // The width of all columns, for the scroller across.
    i32 content_width() const;

    // Where a row is in the box; empty when it is not shown.
    Rect row_box(u32 row) const;
    Rect cell_box(u32 row, u32 column) const;
    // Where a column begins, be it left of the box.
    i32 column_left(u32 i) const { return box_.x0 + column(i).x0 - left_; }

    enum class Part : u8 { None, Title, Line, Row, Below };
    struct Hit {
        Part part = Part::None;
        u32 row = kNoRow;
        u32 column = 0;
        i32 x = 0;  // in the cell
        i32 y = 0;
    };
    Hit hit(i32 x, i32 y) const;

    bool paint(const Canvas&) const;
    // The rows from first to last alone, as after a change of the choice.
    bool paint_rows(const Canvas&, u32 first, u32 last) const;

    // The row the keys start from, kNoRow for none.
    u32 current() const { return current_; }
    void set_current(u32 row) { current_ = row; }

    // The rows a call changed the look of; none when first is kNoRow.
    // scrolled tells that all have moved.
    struct Change {
        u32 first = kNoRow;
        u32 last = kNoRow;
        bool scrolled = false;
        bool alive = true;
    };
    // A press on a row. Among many, extend turns the row's choice about and
    // leaves the others, and range chooses all from the last pressed one.
    Change press(u32 row, bool extend = false, bool range = false);
    // The pointer moved with the button held: chooses up to the row it is
    // on, and scrolls by one row when it is above or below them.
    Change drag(i32 x, i32 y);

    enum class Key : u8 { Up, Down, PageUp, PageDown, Home, End };
    Change key(Key, bool range = false);
    Change choose_all(bool on);

    // A column's right side dragged to x, in the box's coordinates.
    // Returns whether its width changed.
    bool drag_column(u32 column, i32 x);

private:
    bool flags_of(u32 row, u32& flags) const;
    bool paint_row_at(const Canvas&, u32 row, const Rect& box) const;
    bool paint_titles(const Canvas&) const;
    void place_columns();
    Change choose_only(u32 first, u32 last);
    bool choose(u32 row, bool on, Change&);
    static void note(Change&, u32 row);

    ListSource source_{};
    Font font_{};
    Column& column_at(u32 i) { return columns_.empty() ? only_ : columns_[i]; }

    // One column needs no memory.
    Column only_{};
    NothrowArray<Column> columns_;
    NothrowArray<Item> items_;  // for placing them
    Rect box_{0, 0, -1, -1};
    i32 row_height_ = 0;
    i32 width_ = 0;
    u32 held_title_ = kNoRow;
    u32 top_ = 0;
    i32 left_ = 0;
    u32 current_ = kNoRow;
    u32 anchor_ = kNoRow;
    Choosing choosing_ = Choosing::One;
    bool titles_ = false;
    bool striped_ = false;
    bool lines_ = false;
};

}
