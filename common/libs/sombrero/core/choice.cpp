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

#include "choice.hpp"

#include <algorithm>

namespace hombre::sombrero {

namespace {

constexpr i32 kPickerMark = 16;
constexpr i32 kPickerPad = 4;

}

Size check_size(const Font& font) {
    const i32 height = std::max(11, font.height + 1);
    return {height * 2 + 4, height};
}

Size radio_size(const Font& font) {
    const i32 height = std::max(9, font.height);
    return {height * 2 - 1, height};
}

Marked place_marked(const Rect& box, Size mark, bool text_left) {
    const i32 width = std::min(mark.width, width_of(box));
    const i32 height = std::min(mark.height, height_of(box));
    const i32 x = text_left ? box.x1 - width + 1 : box.x0;
    const i32 y = box.y0 + (height_of(box) - height) / 2;
    return {Rect{x, y, x + width - 1, y + height - 1},
            text_left ? Rect{box.x0, box.y0, x - 1 - kMarkGap, box.y1}
                      : Rect{x + width + kMarkGap, box.y0, box.x1, box.y1}};
}

i32 Rows::height() const {
    const i64 all = i64{count} * (row_height + spacing) - (count != 0 ? spacing : 0);
    return static_cast<i32>(std::clamp<i64>(all, 0, kNoLimit));
}

Rect Rows::row(const Rect& box, u32 at) const {
    const i64 top = box.y0 + i64{at} * (row_height + spacing);
    // One that lies further down than any box reaches is empty.
    if (top > box.y1) {
        return Rect{box.x0, box.y1 + 1, box.x1, box.y1};
    }
    const i32 y = static_cast<i32>(top);
    return Rect{box.x0, y, box.x1, y + row_height - 1};
}

u32 Rows::row_at(const Rect& box, i32 y) const {
    if (count == 0) {
        return kNoRow;
    }
    const i32 step = std::max(1, row_height + spacing);
    return y <= box.y0 ? 0 : std::min(count - 1, static_cast<u32>((y - box.y0) / step));
}

Edges picker_edges() {
    const Edges frame = frame_edges(Frame::Button);
    return {frame.left + kPickerPad, frame.top + 1, frame.right + kPickerMark + kPickerPad,
            frame.bottom + 1};
}

Picker place_picker(const Rect& box) {
    const Rect room = inside(box, Frame::Button);
    // A narrow one shows its mark alone.
    const Rect mark{std::max(room.x0, room.x1 - kPickerMark + 1), room.y0, room.x1, room.y1};
    return {Rect{room.x0 + kPickerPad, room.y0, mark.x0 - kPickerPad, room.y1}, mark};
}

void paint_picker(const Canvas& c, const Rect& box, bool drop, State state, bool focus) {
    using chrome::Arrow;
    paint_frame(c, Frame::Button, box, state);
    const Picker at = place_picker(box);
    if (at.mark.x0 > at.mark.x1 || at.mark.y0 > at.mark.y1) {
        return;
    }
    const u8 pen = text_pen(c, state);
    if (at.text.x0 <= at.text.x1 && height_of(at.mark) > 4) {
        paint_frame(c, Frame::LineDown,
                    Rect{at.mark.x0 - 1, at.mark.y0 + 2, at.mark.x0, at.mark.y1 - 2}, {}, false);
    }
    Rect mark = at.mark;
    mark.x0 = std::min(mark.x0 + 1, mark.x1);
    if (drop) {
        paint_arrow(c, mark, Arrow::Down, pen);
    } else {
        const i32 middle = (mark.y0 + mark.y1 + 1) / 2;
        paint_arrow(c, Rect{mark.x0, mark.y0, mark.x1, middle - 1}, Arrow::Up, pen);
        paint_arrow(c, Rect{mark.x0, middle, mark.x1, mark.y1}, Arrow::Down, pen);
    }
    if (focus) {
        const Rect round = at.text.x0 <= at.text.x1 ? at.text : at.mark;
        paint_frame(c, Frame::Focus, Rect{round.x0 - 2, round.y0 + 1, round.x1, round.y1 - 1}, {},
                    false);
    }
}

}
