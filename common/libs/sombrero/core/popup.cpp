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

void Popup::open(const Canvas& canvas, const Font& font, const ListSource& source,
                 const Rect& anchor, const Options& options) {
    source_ = source;
    font_ = font;
    row_height_ = options.row_height > 0 ? options.row_height : font.height + kRowAir;
    top_ = 0;
    lit_ = kNoRow;
    const u32 count = rows();
    const Rect& screen = options.screen;
    i32 width = std::max(width_of(anchor), options.least_width);
    for (u32 row = 0; row < count && source_.cell != nullptr; ++row) {
        Cell cell;
        if (!source_.cell(source_.ctx, row, 0, cell)) {
            close();
            return;
        }
        width = std::max(width, text_width(canvas, font, Text{cell.chars, cell.length, -1}) +
                                    cell.indent + 2 * kPad + kFrame.left + kFrame.right);
    }
    width = std::min(width, width_of(screen));
    const i32 edges = kFrame.top + kFrame.bottom;
    const i32 over_row = options.over != kNoRow && options.over < count
                             ? static_cast<i32>(std::min<u32>(options.over, kNoLimit))
                             : -1;
    const i32 below = screen.y1 - anchor.y1;
    const i32 above = anchor.y0 - screen.y0;
    const i32 room = (over_row >= 0 ? height_of(screen) : std::max(below, above)) - edges;
    shown_ = static_cast<u32>(std::max(1, room / row_height_));
    if (options.most_rows != 0) {
        shown_ = std::min(shown_, options.most_rows);
    }
    shown_ = std::max<u32>(1, std::min(shown_, count));
    const i32 height = static_cast<i32>(shown_) * row_height_ + edges;
    i32 y = anchor.y1 + 1;
    if (over_row >= 0) {
        // The row lies on the anchor where the popup can stay on the screen.
        const u32 most_top = count - shown_;
        const u32 row = static_cast<u32>(over_row);
        top_ = std::min(most_top, row < shown_ ? 0 : row - shown_ / 2);
        const i32 middle = (anchor.y0 + anchor.y1 + 1 - row_height_) / 2;
        y = middle - kFrame.top - static_cast<i32>(row - top_) * row_height_;
        lit_ = can_light(row) ? row : kNoRow;
    } else if (below < height && above > below) {
        y = anchor.y0 - height;
    }
    const i32 x = std::max(screen.x0, std::min(anchor.x0, screen.x1 - width + 1));
    y = std::max(screen.y0, std::min(y, screen.y1 - height + 1));
    box_ = Rect{x, y, x + width - 1, y + height - 1};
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

bool Popup::can_light(u32 row) const {
    u32 flags = 0;
    return row < rows() &&
           (source_.flags == nullptr || (source_.flags(source_.ctx, row, flags) &&
                                         (flags & (kRowDisabled | kRowFixed)) == 0));
}

bool Popup::light(u32 row) {
    const u32 next = row != kNoRow && can_light(row) ? row : kNoRow;
    const bool changed = next != lit_;
    lit_ = next;
    return changed;
}

bool Popup::track(i32 x, i32 y) { return light(row_at(x, y)); }

bool Popup::scroll_by(i32 by) {
    const u32 count = rows();
    const i64 most = count > shown_ ? count - shown_ : 0;
    const u32 next = static_cast<u32>(std::clamp<i64>(i64{top_} + by, 0, most));
    const bool changed = next != top_;
    top_ = next;
    return changed;
}

bool Popup::scroll_on(i32 x, i32 y) {
    const Rect all = rows_box();
    if (!is_open() || (y >= all.y0 && y <= all.y1)) {
        return false;
    }
    const bool up = y < all.y0;
    const bool moved = scroll_by(up ? -1 : 1);
    // The row at the end the pointer is beyond stays lit under it.
    const bool lit = x >= all.x0 && x <= all.x1 && moved && light(up ? top_ : top_ + shown_ - 1);
    return moved || lit;
}

bool Popup::key(ListView::Key key) {
    using Key = ListView::Key;
    const u32 count = rows();
    if (count == 0) {
        return false;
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
        return false;
    } else {
        row = up ? lit_ - std::min(lit_, by) : std::min(lit_ + by, count - 1);
    }
    while (!can_light(row)) {
        row = up ? row - 1 : row + 1;
        if (row >= count) {
            return false;
        }
    }
    bool changed = light(row);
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
        if ((source_.flags != nullptr && !source_.flags(source_.ctx, row, flags)) ||
            source_.cell == nullptr || !source_.cell(source_.ctx, row, 0, cell)) {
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
            if (source_.paint_cell != nullptr &&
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
