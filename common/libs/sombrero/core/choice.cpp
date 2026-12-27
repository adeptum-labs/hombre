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

}
