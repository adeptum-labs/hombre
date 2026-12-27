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

#include "gauge.hpp"

#include <algorithm>

namespace hombre::sombrero {

namespace {

constexpr i32 kTextPad = 3;

}

i32 Gauge::filled(i32 pixels) const {
    const i64 range = i64{most} - least;
    const i64 come = std::clamp<i64>(i64{level} - least, 0, std::max<i64>(range, 0));
    return range <= 0 || pixels <= 0 ? 0 : static_cast<i32>(come * pixels / range);
}

u32 Gauge::percent() const { return static_cast<u32>(filled(100)); }

void Gauge::paint(const Canvas& c, const Font& font, const Rect& box, const Text& text,
                  Align align) const {
    paint_frame(c, Frame::Display, box);
    const Rect room = inside(box, Frame::Display);
    const i32 along = upright ? height_of(room) : width_of(room);
    const i32 across = upright ? width_of(room) : height_of(room);
    if (along <= 0 || across <= 0) {
        return;
    }
    if (empty_pen >= 0) {
        paint_fill(c, room, static_cast<u8>(empty_pen));
    }
    const i32 come = filled(along);
    const Rect full = upright ? Rect{room.x0, room.y1 - come + 1, room.x1, room.y1}
                              : Rect{room.x0, room.y0, room.x0 + come - 1, room.y1};
    paint_fill(c, full, fill_pen >= 0 ? static_cast<u8>(fill_pen) : pen_of(c, Role::Selected));

    // Marks closer than two pixels are no marks.
    const u32 parts = (half_ticks ? 2 : 1) * (std::min<u32>(ticks, 0x7FFF) + 1);
    const bool roomy = parts > 1 && static_cast<i32>(parts) <= along / 2;
    const i32 longest = std::min(tick_size, across);
    for (u32 part = 1; roomy && part < parts; ++part) {
        const i32 size = half_ticks && part % 2 != 0 ? longest / 2 : longest;
        const i32 at = static_cast<i32>(i64{along} * part / parts);
        const u8 pen = tick_pen >= 0 ? static_cast<u8>(tick_pen)
                       : at < come   ? pen_of(c, Role::SelectedText)
                                     : pen_of(c, Role::Line);
        if (size > 0) {
            paint_fill(c,
                       upright ? Rect{room.x1 - size + 1, room.y1 - at, room.x1, room.y1 - at}
                               : Rect{room.x0 + at, room.y1 - size + 1, room.x0 + at, room.y1},
                       pen);
        }
    }

    const Rect line = inside(room, Edges{kTextPad, 0, kTextPad, 0});
    if (text.length == 0 || width_of(line) <= 0 || height_of(line) < font.height) {
        return;
    }
    const auto& s = c.surface;
    const u32 shown = s.text_fit(s.ctx, font.id, text.chars, text.length, width_of(line));
    const auto width = [&](u32 count) { return text_width(c, font, Text{text.chars, count, -1}); };
    const i32 rest = std::max(0, width_of(line) - width(shown));
    const i32 left = line.x0 + (align == Align::Start ? 0 : align == Align::End ? rest : rest / 2);
    const i32 top = line.y0 + (height_of(line) - font.height) / 2;
    const u8 on_empty = text_pen >= 0 ? static_cast<u8>(text_pen) : pen_of(c, Role::Text);
    const u8 on_full = text_pen >= 0 ? on_empty : pen_of(c, Role::SelectedText);
    // Each character is in the pen that shows on most of what is under it.
    u32 parted = 0;
    if (upright) {
        parted = full.y0 <= top + font.height / 2 ? shown : 0;
    } else {
        i32 x = left;
        while (parted < shown) {
            const i32 wide = text_width(c, font, Text{text.chars + parted, 1, -1});
            if (x + wide / 2 > full.x1) {
                break;
            }
            x += wide;
            ++parted;
        }
    }
    if (parted != 0) {
        s.text(s.ctx, font.id, left, top + font.baseline, on_full, text.chars, parted);
    }
    if (parted < shown) {
        s.text(s.ctx, font.id, left + width(parted), top + font.baseline, on_empty,
               text.chars + parted, shown - parted);
    }
}

}
