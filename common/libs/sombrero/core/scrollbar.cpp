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

#include "scrollbar.hpp"

#include <algorithm>

namespace hombre::sombrero {

namespace {

constexpr i32 kLeastKnob = 8;
constexpr Rect kNothing{0, 0, -1, -1};

bool holds(const Rect& r, i32 x, i32 y) {
    return x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1;
}

i32 length_of(const ScrollBar& bar) {
    return std::max(0, bar.upright ? height_of(bar.box) : width_of(bar.box));
}

// What an arrow button takes of the bar's length, 0 for none.
i32 arrow_length(const ScrollBar& bar) {
    if (!bar.arrows) {
        return 0;
    }
    const i32 across = bar.upright ? width_of(bar.box) : height_of(bar.box);
    const i32 wanted = std::max(across * 3 / 4, kScrollLeast);
    return length_of(bar) >= 2 * wanted + kScrollLeast ? wanted : 0;
}

Rect stretch(const ScrollBar& bar, i32 from, i32 length) {
    if (length <= 0) {
        return kNothing;
    }
    Rect r = bar.box;
    if (bar.upright) {
        r.y0 = bar.box.y0 + from;
        r.y1 = r.y0 + length - 1;
    } else {
        r.x0 = bar.box.x0 + from;
        r.x1 = r.x0 + length - 1;
    }
    return r;
}

i32 track_length(const ScrollBar& bar) { return length_of(bar) - 2 * arrow_length(bar); }

i32 knob_length(const ScrollBar& bar) {
    const i32 room = track_length(bar);
    const ScrollRange& range = bar.range;
    if (range.total <= range.visible) {
        return room;
    }
    const i32 length =
        static_cast<i32>(u64{range.visible} * static_cast<u64>(std::max(0, room)) / range.total);
    return std::min(room, std::max(length, kLeastKnob));
}

}

Rect ScrollBar::track() const { return stretch(*this, 0, track_length(*this)); }

Rect ScrollBar::less() const {
    return stretch(*this, track_length(*this), arrow_length(*this));
}

Rect ScrollBar::more() const {
    const i32 arrow = arrow_length(*this);
    return stretch(*this, track_length(*this) + arrow, arrow);
}

i32 ScrollBar::knob_start() const {
    const i32 origin = upright ? box.y0 : box.x0;
    const i32 slack = track_length(*this) - knob_length(*this);
    const u32 most = range.most();
    if (most == 0 || slack <= 0) {
        return origin;
    }
    return origin +
           static_cast<i32>(u64{std::min(range.top, most)} * static_cast<u64>(slack) / most);
}

Rect ScrollBar::knob() const {
    return stretch(*this, knob_start() - (upright ? box.y0 : box.x0), knob_length(*this));
}

u32 ScrollBar::top_at(i32 start) const {
    const i32 slack = track_length(*this) - knob_length(*this);
    const u32 most = range.most();
    if (most == 0 || slack <= 0) {
        return 0;
    }
    const i32 at = std::clamp(start - (upright ? box.y0 : box.x0), 0, slack);
    return static_cast<u32>((u64{most} * static_cast<u64>(at) + static_cast<u64>(slack) / 2) /
                            static_cast<u64>(slack));
}

ScrollBar::Part ScrollBar::hit(i32 x, i32 y) const {
    if (holds(less(), x, y)) {
        return Part::Less;
    }
    if (holds(more(), x, y)) {
        return Part::More;
    }
    if (!holds(track(), x, y)) {
        return Part::None;
    }
    const Rect mark = knob();
    const i32 at = along(x, y);
    return at < (upright ? mark.y0 : mark.x0)   ? Part::Before
           : at > (upright ? mark.y1 : mark.x1) ? Part::After
                                                : Part::Knob;
}

void paint_scrollbar(const Canvas& c, const ScrollBar& bar, ScrollBar::Part held, State state,
                     bool only_track) {
    using Part = ScrollBar::Part;
    const Rect track = bar.track();
    const Rect knob = bar.knob();
    if (track.x1 < track.x0 || track.y1 < track.y0) {
        return;
    }
    // The track round the knob, which is not wiped under it: a bar that is
    // dragged does not flicker.
    const u8 ground = pen_of(c, themed(c) ? Role::Stripe : Role::Ground);
    const Rect room = inside(track, Frame::Display);
    paint_frame(c, Frame::Display, track, {}, false);
    const Rect mark{std::max(knob.x0, room.x0), std::max(knob.y0, room.y0),
                    std::min(knob.x1, room.x1), std::min(knob.y1, room.y1)};
    if (bar.upright) {
        paint_fill(c, Rect{room.x0, room.y0, room.x1, mark.y0 - 1}, ground);
        paint_fill(c, Rect{room.x0, mark.y1 + 1, room.x1, room.y1}, ground);
    } else {
        paint_fill(c, Rect{room.x0, room.y0, mark.x0 - 1, room.y1}, ground);
        paint_fill(c, Rect{mark.x1 + 1, room.y0, room.x1, room.y1}, ground);
    }
    // The round corners of a knob show the track.
    const bool pictures = themed(c);
    if (pictures) {
        paint_fill(c, mark, ground);
    }
    paint_frame(c, Frame::Knob, mark,
                State{held == Part::Knob && pictures, state.disabled, state.inactive}, !pictures);
    if (state.disabled) {
        paint_ghost(c, room);
    }
    if (only_track) {
        return;
    }
    const Rect less = bar.less();
    if (less.x1 >= less.x0) {
        paint_arrow_button(c, less, bar.upright ? chrome::Arrow::Up : chrome::Arrow::Left,
                           State{held == Part::Less, state.disabled, state.inactive});
        paint_arrow_button(c, bar.more(), bar.upright ? chrome::Arrow::Down : chrome::Arrow::Right,
                           State{held == Part::More, state.disabled, state.inactive});
    }
}

}
