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

#include "listview.hpp"

#include <algorithm>
#include <utility>

namespace hombre::sombrero {

namespace {

constexpr i32 kCellPad = 2;
constexpr i32 kSortMark = 11;  // the width of a title's arrow
constexpr i32 kLineReach = 2;  // how near a column's line a press takes it

Rect cut(const Rect& a, const Rect& b) {
    return Rect{std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1),
                std::min(a.y1, b.y1)};
}

bool empty(const Rect& r) { return r.x1 < r.x0 || r.y1 < r.y0; }

bool holds(const Rect& r, i32 x, i32 y) {
    return x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1;
}

}

void ListView::set_font(const Font& font) { font_ = font; }

void ListView::set_row_height(i32 height) { row_height_ = height; }

bool ListView::set_columns(const Column* columns, u32 count) {
    NothrowArray<Column> fresh;
    if (count > 1 && (!items_.resize(count, Item{}) || !fresh.reserve(count))) {
        return false;
    }
    only_ = count == 1 ? columns[0] : Column{};
    for (u32 i = 0; count > 1 && i < count; ++i) {
        (void)fresh.push_back(columns[i]);
    }
    columns_ = std::move(fresh);
    place_columns();
    return true;
}

void ListView::set_titles(bool shown) {
    titles_ = shown;
    rows_changed();
}

void ListView::set_box(const Rect& box) {
    box_ = box;
    place_columns();
    rows_changed();
}

void ListView::place_columns() {
    Item single;
    const u32 count = column_count();
    Item* const items = columns_.empty() ? &single : items_.begin();
    for (u32 i = 0; i < count; ++i) {
        const Column& c = column(i);
        const i32 least = std::max(c.weight == 0 ? c.width : c.least, 1);
        items[i].width = Span{least, least, kNoLimit, c.weight};
    }
    // Columns that need more than the box go on past its right side.
    const i32 least = measure(Group{}, items, count).width.least;
    arrange(Group{}, items, count,
            Rect{0, 0, std::max({width_of(box_), least, width_}) - 1, 0});
    for (u32 i = 0; i < count; ++i) {
        column_at(i).x0 = items[i].place.x0;
        column_at(i).x1 = items[i].place.x1;
    }
    set_left(left_);
}

u32 ListView::rows() const { return source_.rows != nullptr ? source_.rows(source_.ctx) : 0; }

i32 ListView::row_height(u32 row) const {
    if (source_.height != nullptr) {
        return std::max(1, source_.height(source_.ctx, row));
    }
    return std::max(1, row_height_ > 0 ? row_height_ : font_.height);
}

i32 ListView::title_height() const { return titles_ ? font_.height + 4 : 0; }

Rect ListView::title_box() const {
    return cut(box_, Rect{box_.x0, box_.y0, box_.x1, box_.y0 + title_height() - 1});
}

Rect ListView::rows_box() const {
    return Rect{box_.x0, box_.y0 + title_height(), box_.x1, box_.y1};
}

i32 ListView::content_width() const { return column(column_count() - 1).x1 + 1; }

// The rows that fit wholly from the top on, one at least where there is one.
u32 ListView::shown() const {
    const u32 count = rows();
    i32 room = height_of(rows_box());
    u32 n = 0;
    while (top_ + n < count) {
        room -= row_height(top_ + n);
        if (room < 0) {
            break;
        }
        ++n;
    }
    return n == 0 && top_ < count ? 1 : n;
}

u32 ListView::last_top() const {
    u32 row = rows();
    if (row == 0) {
        return 0;
    }
    i32 room = height_of(rows_box()) - row_height(--row);
    while (row > 0) {
        room -= row_height(row - 1);
        if (room < 0) {
            break;
        }
        --row;
    }
    return row;
}

bool ListView::set_top(u32 row) {
    const u32 old = top_;
    top_ = std::min(row, last_top());
    return top_ != old;
}

bool ListView::scroll_by(i32 rows) {
    const i64 to = std::max<i64>(0, i64{top_} + rows);
    return set_top(static_cast<u32>(std::min<i64>(to, 0xFFFFFFFE)));
}

bool ListView::show_row(u32 row) {
    if (row >= rows()) {
        return false;
    }
    if (row < top_) {
        return set_top(row);
    }
    // Scrolled down until the row's end is in the box.
    i32 room = height_of(rows_box()) - row_height(row);
    u32 top = row;
    while (top > top_) {
        room -= row_height(top - 1);
        if (room < 0) {
            break;
        }
        --top;
    }
    return top != top_ && set_top(top);
}

bool ListView::set_left(i32 pixels) {
    const i32 old = left_;
    left_ = std::clamp(pixels, 0, std::max(0, content_width() - width_of(box_)));
    return left_ != old;
}

void ListView::rows_changed() {
    set_top(top_);
    const u32 count = rows();
    if (current_ != kNoRow && current_ >= count) {
        current_ = count == 0 ? kNoRow : count - 1;
    }
    if (anchor_ != kNoRow && anchor_ >= count) {
        anchor_ = kNoRow;
    }
}

Rect ListView::row_box(u32 row) const {
    const Rect all = rows_box();
    if (row < top_ || row >= rows()) {
        return Rect{0, 0, -1, -1};
    }
    i32 y = all.y0;
    for (u32 at = top_; at < row; ++at) {
        y += row_height(at);
        if (y > all.y1) {
            return Rect{0, 0, -1, -1};
        }
    }
    return cut(all, Rect{all.x0, y, all.x1, y + row_height(row) - 1});
}

Rect ListView::cell_box(u32 row, u32 column) const {
    const Rect all = row_box(row);
    if (empty(all) || column >= column_count()) {
        return Rect{0, 0, -1, -1};
    }
    const Column& c = this->column(column);
    return cut(all, Rect{all.x0 + c.x0 - left_, all.y0, all.x0 + c.x1 - left_, all.y1});
}

ListView::Hit ListView::hit(i32 x, i32 y) const {
    Hit out;
    if (!holds(box_, x, y)) {
        return out;
    }
    const i32 across = x - box_.x0 + left_;
    while (out.column + 1 < column_count() && across > column(out.column).x1) {
        ++out.column;
    }
    out.x = across - column(out.column).x0;
    if (y < rows_box().y0) {
        out.part = Part::Title;
        out.y = y - box_.y0;
        for (u32 i = 0; i < column_count(); ++i) {
            const i32 off = across - column(i).x1;
            if (column(i).draggable && off >= -kLineReach && off <= kLineReach) {
                out.part = Part::Line;
                out.column = i;
                break;
            }
        }
        return out;
    }
    const u32 count = rows();
    i32 row_y = rows_box().y0;
    out.part = Part::Below;
    for (u32 row = top_; row < count && row_y <= y; ++row) {
        const i32 height = row_height(row);
        if (y < row_y + height) {
            out.part = Part::Row;
            out.row = row;
            out.y = y - row_y;
            break;
        }
        row_y += height;
    }
    return out;
}

bool ListView::flags_of(u32 row, u32& flags) const {
    flags = 0;
    return source_.flags == nullptr || source_.flags(source_.ctx, row, flags);
}

bool ListView::paint_titles(const Canvas& canvas) const {
    const Rect all = title_box();
    if (!titles_ || empty(all)) {
        return true;
    }
    paint_fill(canvas, all, pen_of(canvas, Role::Ground));
    for (u32 i = 0; i < column_count(); ++i) {
        const Column& c = column(i);
        const Rect whole{all.x0 + c.x0 - left_, all.y0, all.x0 + c.x1 - left_, all.y1};
        const Rect part = cut(all, whole);
        if (empty(part)) {
            continue;
        }
        paint_frame(canvas, Frame::Thin, part, State{i == held_title_, false, false}, false);
        const Text text{c.title, c.title == nullptr ? 0 : c.title_length, -1};
        Rect room = inside(part, Edges{4, 1, 4, 1});
        if (c.sorted != Sorted::No && part.x1 == whole.x1 && width_of(room) > kSortMark) {
            Rect mark = room;
            mark.x0 = mark.x1 - kSortMark + 1;
            room.x1 = mark.x0 - 1;
            paint_arrow(canvas, mark,
                        c.sorted == Sorted::Down ? chrome::Arrow::Down : chrome::Arrow::Up,
                        pen_of(canvas, Role::Text));
        }
        paint_text(canvas, font_, room, text, c.title_align, pen_of(canvas, Role::Text));
    }
    return true;
}

bool ListView::paint_row_at(const Canvas& canvas, u32 row, const Rect& box) const {
    // Callbacks may change the view, so the columns are asked for by number.
    u32 flags = 0;
    if (!flags_of(row, flags)) {
        return false;
    }
    const bool chosen = (flags & kRowChosen) != 0;
    const bool disabled = (flags & kRowDisabled) != 0;
    paint_row(canvas, box, chosen, striped_ && (row & 1) != 0);
    Rect inner = box;
    if (lines_ && height_of(box) > 1) {
        paint_fill(canvas, Rect{box.x0, box.y1, box.x1, box.y1}, pen_of(canvas, Role::Line));
        --inner.y1;
    }
    for (u32 i = 0; i < column_count(); ++i) {
        const Column column = this->column(i);
        const Rect whole{box.x0 + column.x0 - left_, inner.y0, box.x0 + column.x1 - left_,
                         inner.y1};
        Rect part = cut(inner, whole);
        if (empty(part)) {
            continue;
        }
        if (column.line && part.x1 == whole.x1) {
            paint_fill(canvas, Rect{part.x1, part.y0, part.x1, part.y1},
                       pen_of(canvas, Role::Line));
            --part.x1;
        }
        Cell cell;
        // A callback may take rows away; a row that went is not asked for.
        if (row >= rows()) {
            return true;
        }
        if (source_.cell != nullptr && !source_.cell(source_.ctx, row, i, cell)) {
            return false;
        }
        if (const i32 ground = chosen ? cell.chosen_ground : cell.ground; ground >= 0) {
            paint_fill(canvas, part, static_cast<u8>(ground));
        }
        Rect room = part;
        room.x0 = std::max(room.x0, whole.x0 + kCellPad + cell.indent);
        room.x1 -= kCellPad;
        if (cell.picture) {
            if (source_.paint_cell != nullptr && !empty(room) && row < rows() &&
                !source_.paint_cell(source_.ctx, canvas, room, row, i, chosen)) {
                return false;
            }
        } else if (cell.length != 0) {
            // Scrolled sideways, the text starts at its first character
            // that is wholly inside.
            Text text{cell.chars, cell.length, -1};
            i32 hidden = room.x0 - (whole.x0 + kCellPad + cell.indent);
            while (hidden > 0 && text.length > 0) {
                const i32 wide = text_width(canvas, font_, Text{text.chars, 1, -1});
                hidden -= std::max(1, wide);
                ++text.chars;
                --text.length;
            }
            room.x0 -= hidden;
            const i32 pen = chosen ? cell.chosen_pen : cell.pen;
            paint_text(canvas, font_, room, text, cell.align,
                       pen >= 0 && !disabled ? static_cast<u8>(pen)
                                             : row_text_pen(canvas, chosen, disabled));
        }
        if (disabled && !themed(canvas)) {
            paint_ghost(canvas, part);
        }
    }
    return true;
}

bool ListView::paint_rows(const Canvas& canvas, u32 first, u32 last) const {
    const Rect all = rows_box();
    i32 y = all.y0;
    for (u32 row = top_; row <= last && y <= all.y1; ++row) {
        if (row >= rows()) {
            break;
        }
        const i32 height = row_height(row);
        if (row >= first) {
            Rect box{all.x0, y, all.x1, y + height - 1};
            if (box.y1 > all.y1) {
                // A row that is not wholly inside is left out, but for the
                // first, which may be higher than all the room there is.
                if (row != top_) {
                    break;
                }
                box.y1 = all.y1;
            }
            if (!paint_row_at(canvas, row, box)) {
                return false;
            }
        }
        y += height;
    }
    return true;
}

bool ListView::paint(const Canvas& canvas) const {
    if (empty(box_) || !paint_titles(canvas)) {
        return true;
    }
    const Rect all = rows_box();
    if (!paint_rows(canvas, top_, kNoRow - 1)) {
        return false;
    }
    i32 y = all.y0;
    const u32 count = rows();
    for (u32 row = top_; row < count; ++row) {
        const i32 height = row_height(row);
        if (y + height - 1 > all.y1) {
            y = row == top_ ? all.y1 + 1 : y;
            break;
        }
        y += height;
    }
    paint_fill(canvas, Rect{all.x0, y, all.x1, all.y1}, pen_of(canvas, Role::Ground));
    return true;
}

void ListView::note(Change& change, u32 row) {
    change.first = change.first == kNoRow ? row : std::min(change.first, row);
    change.last = change.last == kNoRow ? row : std::max(change.last, row);
}

bool ListView::choose(u32 row, bool on, Change& change) {
    u32 flags = 0;
    if (!flags_of(row, flags)) {
        change.alive = false;
        return false;
    }
    const bool is = (flags & kRowChosen) != 0;
    if (row >= rows() || is == on || (on && (flags & (kRowDisabled | kRowFixed)) != 0)) {
        return true;
    }
    if (source_.choose != nullptr && !source_.choose(source_.ctx, row, on)) {
        change.alive = false;
        return false;
    }
    note(change, row);
    return true;
}

ListView::Change ListView::choose_only(u32 first, u32 last) {
    Change change;
    for (u32 row = 0; row < rows(); ++row) {
        if (!choose(row, row >= first && row <= last, change)) {
            break;
        }
    }
    return change;
}

ListView::Change ListView::choose_all(bool on) {
    return on ? (choosing_ == Choosing::Many ? choose_only(0, kNoRow - 1) : Change{})
              : choose_only(kNoRow, kNoRow);
}

ListView::Change ListView::press(u32 row, bool extend, bool range) {
    if (row >= rows() || choosing_ == Choosing::None) {
        return {};
    }
    u32 flags = 0;
    if (!flags_of(row, flags)) {
        Change gone;
        gone.alive = false;
        return gone;
    }
    if (row >= rows() || (flags & (kRowDisabled | kRowFixed)) != 0) {
        return {};
    }
    current_ = row;
    const bool many = choosing_ == Choosing::Many;
    if (many && range && anchor_ != kNoRow) {
        return choose_only(std::min(anchor_, row), std::max(anchor_, row));
    }
    anchor_ = row;
    if (many && extend) {
        Change change;
        choose(row, (flags & kRowChosen) == 0, change);
        return change;
    }
    return choose_only(row, row);
}

ListView::Change ListView::drag(i32 x, i32 y) {
    const Rect all = rows_box();
    if (rows() == 0 || choosing_ == Choosing::None) {
        return {};
    }
    bool scrolled = false;
    u32 row = kNoRow;
    if (y < all.y0) {
        scrolled = scroll_by(-1);
        row = top_;
    } else if (y > all.y1) {
        scrolled = scroll_by(1);
        row = top_ + shown() - 1;
    } else {
        row = hit(std::clamp(x, all.x0, all.x1), y).row;
    }
    Change change;
    if (row != kNoRow && row != current_) {
        change = press(row, false, choosing_ == Choosing::Many);
    }
    change.scrolled = scrolled;
    return change;
}

ListView::Change ListView::key(Key key, bool range) {
    const u32 count = rows();
    if (count == 0) {
        return {};
    }
    const u32 page = std::max<u32>(1, shown());
    if (choosing_ == Choosing::None) {
        Change change;
        const i32 step = static_cast<i32>(page);
        change.scrolled = key == Key::Up         ? scroll_by(-1)
                          : key == Key::Down     ? scroll_by(1)
                          : key == Key::PageUp   ? scroll_by(-step)
                          : key == Key::PageDown ? scroll_by(step)
                          : key == Key::Home     ? set_top(0)
                                                 : set_top(count - 1);
        return change;
    }
    const bool up = key == Key::Up || key == Key::PageUp;
    const u32 by = key == Key::PageUp || key == Key::PageDown ? page : 1;
    u32 row;
    if (key == Key::Home) {
        row = 0;
    } else if (key == Key::End) {
        row = count - 1;
    } else if (current_ == kNoRow) {
        row = up ? count - 1 : top_;
    } else {
        row = up ? current_ - std::min(current_, by) : std::min(current_ + by, count - 1);
    }
    // Rows that cannot be chosen are passed over, on the way there or, at
    // the list's end, back from it.
    const bool down_first = !up && key != Key::End;
    for (u32 pass = 0; pass < 2; ++pass) {
        const bool down = down_first == (pass == 0);
        for (u32 at = row; at < rows(); at = down ? at + 1 : at - 1) {
            u32 flags = 0;
            if (!flags_of(at, flags)) {
                Change gone;
                gone.alive = false;
                return gone;
            }
            if ((flags & (kRowDisabled | kRowFixed)) == 0) {
                Change change = press(at, false, range);
                if (change.alive) {
                    change.scrolled = show_row(at);
                }
                return change;
            }
        }
    }
    return {};
}

bool ListView::drag_column(u32 column, i32 x) {
    if (column >= column_count()) {
        return false;
    }
    Column& c = column_at(column);
    const i32 width = std::max(std::max(c.least, 1), x - box_.x0 + left_ - c.x0 + 1);
    if (width == c.x1 - c.x0 + 1) {
        return false;
    }
    // The columns before it stay as they are.
    for (u32 i = 0; i <= column; ++i) {
        Column& before = column_at(i);
        before.width = before.x1 - before.x0 + 1;
        before.weight = 0;
    }
    c.width = width;
    place_columns();
    return true;
}

}
