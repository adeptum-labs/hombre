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

#include "../../types.hpp"
#include "chrome_paint.hpp"

// The shapes of the OS4 and Elementary skins, shared by the system
// and the monitor. Every function fills only the pixels its rule names.

namespace hombre::chrome {

enum class Os4State : u8 { Normal, Pressed, Selected };

void os4_face(const Surface&, const Look&, const Rect&, Os4State, bool face_rows = true);
void os4_field(const Surface&, const Look&, const Rect&, bool has_paper, u8 paper);
void os4_sunken(const Surface&, const Look&, const Rect&, bool has_paper, u8 paper);
void os4_knob(const Surface&, const Look&, const Rect&, bool along_x, bool held);
void os4_radio(const Surface&, const Look&, const Rect&, bool chosen);
u8 os4_bar_pen(u32 row, u32 rows, bool active, u8 theme = kCurrentTheme);
void os4_bar(const Surface&, const Look&, const Rect&, bool active);
// line is a logical chrome pen.
void os4_sheet(const Surface&, const Look&, const Rect&, u8 line, bool pressed);
void os4_size(const Surface&, const Look&, const Rect& box);
void el_prop_knob(const Surface&, const Look&, const Rect&, bool along_x, bool held);

enum class ElState : u8 { Normal, Pressed, Selected, Disabled, Suggested, SuggestedPressed };

enum ElCorner : u8 {
    kElTopLeft = 1,
    kElTopRight = 2,
    kElBottomLeft = 4,
    kElBottomRight = 8,
    kElAllCorners = kElTopLeft | kElTopRight | kElBottomLeft | kElBottomRight,
};

// A face row's pen: the top pen of the first split rows, the bottom pen of
// the rest.
struct ElFace {
    u8 top;
    u8 bottom;
    i32 split;
};

struct ElAa {
    bool has;
    u8 pen;
};

void el_box(const Surface&, const Look&, const Rect&, u8 border, bool has_face, ElFace,
            ElAa, u8 corners);
void el_face(const Surface&, const Look&, const Rect&, ElState, ElAa,
             u8 corners = kElAllCorners);
void el_field(const Surface&, const Look&, const Rect&);
i32 pill_inset(i32 d);

// The close button's circle, 11 by 11, and the glyphs that sit in buttons.
void paint_circle11(const Surface&, const Look&, i32 x, i32 y, u8 ring, u8 face, ElAa);
void paint_xmark(const Surface&, const Look&, i32 x, i32 y, u8 pen);
void paint_arrow_triangle(const Surface&, const Rect&, Arrow, u8 pen);

// The depth button's and the zoom button's pictures, in the middle of a
// button's box.
void paint_sheets(const Surface&, const Rect& button, u8 line, bool back_filled, u8 back_fill,
                  bool front_filled, u8 front_fill);
void paint_zoom_sheet(const Surface&, const Rect& button, u8 line, bool filled, u8 paper,
                      u8 quarter);

void paint_os4_arrow_button(const Surface&, const Look&, const Rect&, Arrow, bool pressed);
// An arrow in a window's border takes the border's face and keeps the
// window's outline: its right column for up and down, its bottom row for
// left and right.
void paint_el_arrow_button(const Surface&, const Look&, const Rect&, Arrow, bool pressed,
                           bool in_border);

// The tabs the monitor and clicktab.gadget share: the shape only. The
// caller draws the label in its own font.
enum class TabState : u8 { Other, Current, Pressed };

// A tab's box lies x0, ty0 .. x1, ty1 without the strip below it. join is
// the last column of an Elementary face, the next tab's first or its own.
struct Tab {
    Rect box;
    i32 join;
    TabState state;
    bool first;
    bool last;
};

// The DrawInfo pens of a Classic tab, masked to the screen's depth; flat
// when two of them are one.
struct TabPens {
    u8 shine;
    u8 shadow;
    u8 ground;
    u8 fill;
    u8 text;
    bool flat;
};

void paint_tab_strip(const Surface&, const Look&, Skin, const TabPens&, i32 x0, i32 x1, i32 s0);
void paint_tab(const Surface&, const Look&, Skin, const TabPens&, const Tab&, ElAa);
i32 tab_label_top(Skin, const Tab&, i32 font_height);

}
