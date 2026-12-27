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

#include "popup.hpp"

#include <algorithm>

namespace hombre::sombrero {

namespace {

constexpr Edges kFrame{2, 2, 2, 2};
constexpr i32 kPad = 6;
constexpr i32 kRowAir = 2;

}

Rect Popup::rows_box() const { return is_open() ? inside(box_, kFrame) : box_; }

bool Popup::open(const Canvas& canvas, const Font& font, const ListSource& source,
                 const Rect& anchor, const Options& options) {
    close();
    source_ = source;
    font_ = font;
    row_height_ = options.row_height > 0 ? options.row_height : font.height + kRowAir;
    top_ = 0;
    shown_ = 0;
    lit_ = kNoRow;
    // What a callback of the source may do away with is not touched while
    // the rows are asked.
    const ListSource asked = source;
    const i32 row_height = row_height_;
    const Rect screen = options.screen;
    const Rect at = anchor;
    const u32 most_rows = options.most_rows;
    const u32 over = options.over;
    const i32 most_width = options.most_width;
    const i32 least_width = std::max(width_of(at), options.least_width);
    i32 width = least_width;
    for (u32 row = 0; asked.cell != nullptr && row < asked.rows(asked.ctx); ++row) {
        Cell cell;
        if (!asked.cell(asked.ctx, row, 0, cell)) {
            return false;
        }
        width = std::max(width, text_width(canvas, font, Text{cell.chars, cell.length, -1}) +
                                    cell.indent + 2 * kPad + kFrame.left + kFrame.right);
    }
    Asked light = Asked::No;
    if (over != kNoRow) {
        light = can_light(over);
        if (light == Asked::Gone) {
            return false;
        }
    }
    const u32 count = rows();
    if (most_width != 0) {
        width = std::max(least_width, std::min(width, most_width));
    }
    width = std::min(width, width_of(screen));
    const i32 edges = kFrame.top + kFrame.bottom;
    const bool on_row = over < count;
    const i32 below = screen.y1 - at.y1;
    const i32 above = at.y0 - screen.y0;
    const i32 room = (on_row ? height_of(screen) : std::max(below, above)) - edges;
    u32 shown = static_cast<u32>(std::max(1, room / row_height));
    if (most_rows != 0) {
        shown = std::min(shown, most_rows);
    }
    shown = std::max<u32>(1, std::min(shown, count));
    const i32 height = static_cast<i32>(shown) * row_height + edges;
    i32 y = at.y1 + 1;
    if (on_row) {
        // The row lies on the anchor where the popup can stay on the screen.
        top_ = std::min(count - shown, over < shown ? 0 : over - shown / 2);
        const i32 middle = (at.y0 + at.y1 + 1 - row_height) / 2;
        y = middle - kFrame.top - static_cast<i32>(over - top_) * row_height;
        lit_ = light == Asked::Yes ? over : kNoRow;
    } else if (below < height && above > below) {
        y = at.y0 - height;
    }
    const i32 x = std::max(screen.x0, std::min(at.x0, screen.x1 - width + 1));
    y = std::max(screen.y0, std::min(y, screen.y1 - height + 1));
    shown_ = shown;
    box_ = Rect{x, y, x + width - 1, y + height - 1};
    return true;
}

Rect Popup::row_box(u32 row) const {
    const Rect all = rows_box();
    const i32 y = all.y0 + static_cast<i32>(row - top_) * row_height_;
    return Rect{all.x0, y, all.x1, y + row_height_ - 1};
}

u32 Popup::row_at(i32 x, i32 y) const {
    const Rect all = rows_box();
    if (!is_open() || x < all.x0 || x > all.x1 || y < all.y0 || y > all.y1) {
        return kNoRow;
    }
    const u32 row = top_ + static_cast<u32>((y - all.y0) / row_height_);
    return row < top_ + shown_ && row < rows() ? row : kNoRow;
}

Popup::Asked Popup::can_light(u32 row) const {
    if (row >= rows()) {
        return Asked::No;
    }
    if (source_.flags == nullptr) {
        return Asked::Yes;
    }
    u32 flags = 0;
    if (!source_.flags(source_.ctx, row, flags)) {
        return Asked::Gone;
    }
    return row < rows() && (flags & (kRowDisabled | kRowFixed)) == 0 ? Asked::Yes : Asked::No;
}

Popup::Change Popup::light(u32 row) {
    const Asked asked = row == kNoRow ? Asked::No : can_light(row);
    if (asked == Asked::Gone) {
        return {false, false};
    }
    const u32 next = asked == Asked::Yes ? row : kNoRow;
    const bool changed = next != lit_;
    lit_ = next;
    return {changed};
}

Popup::Change Popup::track(i32 x, i32 y) { return light(row_at(x, y)); }

bool Popup::scroll_by(i32 by) {
    const u32 count = rows();
    const i64 most = count > shown_ ? count - shown_ : 0;
    const u32 next = static_cast<u32>(std::clamp<i64>(i64{top_} + by, 0, most));
    const bool changed = next != top_;
    top_ = next;
    return changed;
}

Popup::Change Popup::scroll_on(i32 x, i32 y) {
    const Rect all = rows_box();
    if (!is_open() || (y >= all.y0 && y <= all.y1)) {
        return {};
    }
    const bool up = y < all.y0;
    const bool moved = scroll_by(up ? -1 : 1);
    // The row at the end the pointer is beyond stays lit under it.
    if (!moved || x < all.x0 || x > all.x1) {
        return {moved};
    }
    return {true, light(up ? top_ : top_ + shown_ - 1).alive};
}

Popup::Change Popup::key(ListView::Key key) {
    using Key = ListView::Key;
    const u32 count = rows();
    if (count == 0) {
        return {};
    }
    const bool up = key == Key::Up || key == Key::PageUp || key == Key::End;
    const u32 by = key == Key::PageUp || key == Key::PageDown ? shown_ : 1;
    u32 row;
    if (key == Key::Home) {
        row = 0;
    } else if (key == Key::End) {
        row = count - 1;
    } else if (lit_ == kNoRow) {
        row = up ? count - 1 : 0;
    } else if (up ? lit_ == 0 : lit_ + 1 >= count) {
        return {};
    } else {
        row = up ? lit_ - std::min(lit_, by) : std::min(lit_ + by, count - 1);
    }
    // Past either end of the rows, as they are by then, there is none.
    for (;; row = up ? row - 1 : row + 1) {
        if (row >= rows()) {
            return {};
        }
        const Asked asked = can_light(row);
        if (asked == Asked::Gone) {
            return {false, false};
        }
        if (asked == Asked::Yes) {
            break;
        }
    }
    return {show(row)};
}

bool Popup::show(u32 row) {
    bool changed = row != lit_;
    lit_ = row;
    if (row < top_) {
        changed |= scroll_by(-static_cast<i32>(top_ - row));
    } else if (row >= top_ + shown_) {
        changed |= scroll_by(static_cast<i32>(row - top_ - shown_ + 1));
    }
    return changed;
}

bool Popup::paint(const Canvas& canvas) const {
    if (!is_open()) {
        return true;
    }
    paint_fill(canvas, box_, pen_of(canvas, Role::Ground));
    paint_frame(canvas, Frame::Box, box_, State{}, false);
    for (u32 row = top_; row < top_ + shown_ && row < rows(); ++row) {
        u32 flags = 0;
        Cell cell;
        if (source_.flags != nullptr && !source_.flags(source_.ctx, row, flags)) {
            return false;
        }
        if (source_.cell == nullptr || row >= rows()) {
            break;
        }
        if (!source_.cell(source_.ctx, row, 0, cell)) {
            return false;
        }
        const bool lit = row == lit_;
        const bool disabled = (flags & kRowDisabled) != 0;
        const Rect box = row_box(row);
        if (lit) {
            paint_row(canvas, box, true, false);
        } else if (cell.ground >= 0) {
            paint_fill(canvas, box, static_cast<u8>(cell.ground));
        }
        const Rect room{box.x0 + kPad + cell.indent, box.y0, box.x1 - kPad, box.y1};
        if (cell.picture) {
            if (source_.paint_cell != nullptr && row < rows() &&
                !source_.paint_cell(source_.ctx, canvas, room, row, 0, lit)) {
                return false;
            }
        } else {
            paint_text(canvas, font_, room, Text{cell.chars, cell.length, -1}, cell.align,
                       cell.pen >= 0 && !lit && !disabled ? static_cast<u8>(cell.pen)
                                                          : row_text_pen(canvas, lit, disabled));
        }
        if (disabled && !themed(canvas)) {
            paint_ghost(canvas, box);
        }
    }
    return true;
}

}
