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

#include "../../chrome/chrome_paint.hpp"
#include "../../chrome/sysimage.hpp"
#include "layout.hpp"

// What Sombrero's gadgets look like: frames, text, marks, arrows, gauges and
// rows, in each skin of the themes. It draws on a chrome::Surface, inside
// the rectangle it is given, and knows no gadget. The Classic skin, which a
// screen of fewer than five planes always has, uses the DrawInfo pens alone.

namespace hombre::sombrero {

// Where and how to draw. make_canvas gives one for a surface.
struct Canvas {
    chrome::Surface surface;
    chrome::Look look;
    chrome::Skin skin;
    // The pens of the screen's DrawInfo, indexed as sysimage has them and
    // kept to the screen's depth.
    u8 pens[sysimage::kPenCount];
};

Canvas make_canvas(const chrome::Surface&, chrome::Skin, const u16 (&drawinfo)[sysimage::kPenCount],
                   u8 theme = chrome::kCurrentTheme);

// What a pen is for; pen_of names the pen of the canvas for it.
enum class Role : u8 {
    Ground,        // the plain background, of fields and lists too
    Text,
    LabelText,     // a label beside or round gadgets
    GhostText,
    SelectedText,  // on Selected
    Selected,      // the ground of what is chosen
    Stripe,        // the ground of every other row
    Line,          // a thin line between things
    Light,
    Dark,
};

u8 pen_of(const Canvas&, Role);
// True for the skins that draw buttons and fields as pictures and ghost
// their text by its ink; the others lay dots over what is disabled.
bool themed(const Canvas&);

enum class Frame : u8 {
    None,
    Thin,       // one line, raised
    Button,
    Group,      // round a group of gadgets, with room for a title
    Field,      // round what can be edited or chosen from
    Display,    // round what is only shown
    Box,        // a plain outline
    Drop,       // round where things can be dropped
    Standard,   // two lines, raised
    Container,  // round a page
    Knob,
    Focus,      // a dotted outline
    LineAcross, // a line that parts what is above it from what is below
    LineDown,
};

struct Edges {
    i32 left = 0;
    i32 top = 0;
    i32 right = 0;
    i32 bottom = 0;
};

// What a frame takes of its box. It is the same in every skin, so a change
// of theme moves nothing.
Edges frame_edges(Frame);
Rect inside(const Rect&, const Edges&);
inline Rect inside(const Rect& box, Frame frame) { return inside(box, frame_edges(frame)); }

struct State {
    bool pressed = false;   // held down, chosen or recessed
    bool disabled = false;
    bool inactive = false;  // in a window that is not the active one
};

// Draws the frame. With filled its inside is painted too, in fill or, for
// kSkinFill, as the skin has it.
inline constexpr i32 kSkinFill = -1;
void paint_frame(const Canvas&, Frame, const Rect&, State = {}, bool filled = true,
                 i32 fill = kSkinFill);
void paint_fill(const Canvas&, const Rect&, u8 pen);

// A font as the surface knows it, with the sizes the painters need.
struct Font {
    u32 id = 0;
    i32 height = 8;
    i32 baseline = 6;
};

struct Text {
    const u8* chars = nullptr;
    u32 length = 0;
    // The character that is underlined, -1 for none.
    i32 key = -1;
};

i32 text_width(const Canvas&, const Font&, const Text&);
// One line of the text, as much of it as fits, in the height's middle.
void paint_text(const Canvas&, const Font&, const Rect&, const Text&, Align, u8 pen);
// The pen a gadget's own text takes in its state.
u8 text_pen(const Canvas&, State);
// Dots over what a skin that has no ghosted ink shows disabled.
void paint_ghost(const Canvas&, const Rect&);

void paint_check(const Canvas&, const Rect&, State);
void paint_radio(const Canvas&, const Rect&, State);
// The mark alone, without a box.
void paint_tick(const Canvas&, const Rect&, u8 pen);
void paint_cross(const Canvas&, const Rect&, u8 pen);
void paint_arrow(const Canvas&, const Rect&, chrome::Arrow, u8 pen);
// The arrow button of a list or a scroller.
void paint_arrow_button(const Canvas&, const Rect&, chrome::Arrow, State);
// A level of so many of total, from the left, or from the bottom.
void paint_gauge(const Canvas&, const Rect&, u32 level, u32 total, bool upright);

// The ground of a row of a list: chosen, or every other one striped.
void paint_row(const Canvas&, const Rect&, bool chosen, bool striped);
u8 row_text_pen(const Canvas&, bool chosen, bool disabled);

// The characters of a string whose key is marked with underscore, without
// the mark; underscore 0 for none. Returns the length; key is the marked
// character's place, or -1.
u32 strip_key(const u8* from, u32 length, u8 underscore, u8* to, i32& key);

}
