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

#include "types.hpp"

// Where a screen of square pixels goes on the framebuffer: as large as it
// fits with its shape kept, centred, one to one when the sizes match.

namespace hombre {

struct Fit {
    u32 x;
    u32 y;
    u32 width;
    u32 height;

    bool operator==(const Fit&) const = default;
};

constexpr Fit fit_square(u32 fb_width, u32 fb_height, u32 mode_width, u32 mode_height) {
    if (mode_width == 0 || mode_height == 0 || fb_width == 0 || fb_height == 0) {
        return Fit{0, 0, fb_width, fb_height};
    }
    // Full width, if the height that gives fits; else full height.
    u64 width = fb_width;
    u64 height = u64{fb_width} * mode_height / mode_width;
    if (height > fb_height) {
        height = fb_height;
        width = u64{fb_height} * mode_width / mode_height;
    }
    return Fit{static_cast<u32>((fb_width - width) / 2), static_cast<u32>((fb_height - height) / 2),
               static_cast<u32>(width), static_cast<u32>(height)};
}

// Where an Amiga screen goes: as large as the framebuffer holds, centred,
// its shape between the mode's own (shape_width by shape_height, the shape
// its pixels are square in) and 16:10, as near the framebuffer's shape as
// that allows. A framebuffer 16:10 or wider gets the 16:10 box of every
// mode; a narrower one gives a PAL mode (5:4) more of its height. The box
// is kept within max_width by max_height, shape kept.
constexpr Fit fit_amiga(u32 fb_width, u32 fb_height, u32 shape_width, u32 shape_height,
                        u32 max_width, u32 max_height) {
    if (fb_width == 0 || fb_height == 0 || shape_width == 0 || shape_height == 0 ||
        max_width == 0 || max_height == 0) {
        return Fit{0, 0, fb_width, fb_height};
    }
    constexpr u32 kShapeWidth = 16;
    constexpr u32 kShapeHeight = 10;
    const bool narrower = u64{shape_width} * kShapeHeight < u64{shape_height} * kShapeWidth;
    const u32 lo_width = narrower ? shape_width : kShapeWidth;
    const u32 lo_height = narrower ? shape_height : kShapeHeight;
    const u32 hi_width = narrower ? kShapeWidth : shape_width;
    const u32 hi_height = narrower ? kShapeHeight : shape_height;
    u64 width = fb_width;
    u64 height = fb_height;
    if (u64{fb_width} * hi_height > u64{fb_height} * hi_width) {
        height = fb_height;
        width = u64{fb_height} * hi_width / hi_height;
    } else if (u64{fb_width} * lo_height < u64{fb_height} * lo_width) {
        width = fb_width;
        height = u64{fb_width} * lo_height / lo_width;
    }
    if (width > max_width) {
        height = height * max_width / width;
        width = max_width;
    }
    if (height > max_height) {
        width = width * max_height / height;
        height = max_height;
    }
    return Fit{static_cast<u32>((fb_width - width) / 2), static_cast<u32>((fb_height - height) / 2),
               static_cast<u32>(width), static_cast<u32>(height)};
}

// The part of a chip set window that is shown, width by height low
// resolution pixels and lines from left pixels and top lines into the
// window. A monitor shows a normal display in its middle, with as much
// border on its left as on its right, and above it as below it: the part
// shown is centred on the normal window and reaches as far from its middle
// as the window does on its nearer side. The farther side is cut there, as
// a monitor's edge hides it; padding the nearer side with black instead
// would show a blank bar beside the border, which a monitor does not show.
struct WindowFrame {
    u32 width;
    u32 height;
    u32 left;
    u32 top;

    bool operator==(const WindowFrame&) const = default;
};

struct FrameSpan {
    u32 size;
    u32 into;
};

// One side of centred_frame: of a span from from, size long, the part
// centred on middle_twice / 2. Positions are doubled so that a middle half a
// pixel in stays exact; the part is as long as the doubled distance from
// the middle to the nearer end. A span that does not hold the middle
// inside it is shown whole.
constexpr FrameSpan centred_span(u32 from, u32 size, u64 middle_twice) {
    const u64 from_twice = u64{from} * 2;
    const u64 to_twice = (u64{from} + size) * 2;
    if (from_twice >= middle_twice || to_twice <= middle_twice) {
        return FrameSpan{size, 0};
    }
    const u64 before = middle_twice - from_twice;
    const u64 after = to_twice - middle_twice;
    const u64 whole = before < after ? before : after;
    // before and after differ by an even number, so the cut is whole pixels.
    return FrameSpan{static_cast<u32>(whole), static_cast<u32>((before - whole) / 2)};
}

// The part shown of a window from left, width pixels wide, and from line
// first, height lines high, centred on a normal window from normal_left,
// normal_width pixels wide, and from line normal_first, normal_height lines
// high: as wide and as high as twice the window's nearer edge from the
// normal window's middle. A window that is the normal one is shown whole.
constexpr WindowFrame centred_frame(u32 left, u32 width, u32 first, u32 height, u32 normal_left,
                                    u32 normal_width, u32 normal_first, u32 normal_height) {
    const FrameSpan across = centred_span(left, width, u64{normal_left} * 2 + normal_width);
    const FrameSpan down = centred_span(first, height, u64{normal_first} * 2 + normal_height);
    return WindowFrame{across.size, down.size, across.into, down.into};
}


// The lines of the normal display a mode of width by height pixels fills, in
// any resolution, laced or not: 256 on PAL, 200 on NTSC, 0 for another size.
constexpr u32 normal_lines(u32 width, u32 height) {
    if (width != 320 && width != 640 && width != 1280) {
        return 0;
    }
    return height == 256 || height == 512 ? 256 : height == 200 || height == 400 ? 200 : 0;
}

// Where a screen goes that has to lie on the framebuffer as the normal
// display does in the chip set's picture, host pixel for host pixel. The
// picture shows frame, with the normal display in its middle
// (centred_frame), and takes for host column c of it the pixel at
// c * frame.width / picture.width, and lets line r start at host row
// r * frame.height / picture.height, both rounded down. lines is 0 for no
// such place.
struct NormalPlace {
    static constexpr u32 kWidth = 320;

    u32 lines = 0;
    WindowFrame frame{};
    Fit picture{};
    Fit box{};    // the normal display's part of the picture

    bool operator==(const NormalPlace&) const = default;

    constexpr u32 beside() const { return (frame.width - kWidth) / 2; }
    constexpr u32 above() const { return (frame.height - lines) / 2; }

    // The first host column of the box that shows column x of a view
    // view_width wide, the box's width for the column after the last.
    constexpr u32 first_column(u32 x, u32 view_width) const {
        return column_in_picture(x, view_width) - (box.x - picture.x);
    }
    // The first host row of the box that shows row y of a view view_height
    // high, the box's height for the row after the last.
    constexpr u32 first_row(u32 y, u32 view_height) const {
        return row_in_picture(y, view_height) - (box.y - picture.y);
    }
    // The view's column under a host column of the box, and its row under a
    // host row.
    constexpr u32 column_at(u32 host, u32 view_width) const {
        const u64 into = u64{host + (box.x - picture.x)} * frame.width -
                         u64{beside()} * picture.width;
        return static_cast<u32>(into * view_width / (u64{picture.width} * kWidth));
    }
    constexpr u32 row_at(u32 host, u32 view_height) const {
        const u64 into = (u64{host + (box.y - picture.y)} + 1) * frame.height * view_height -
                         u64{above()} * view_height * picture.height;
        const u64 line = u64{lines} * picture.height;
        return static_cast<u32>((into + line - 1) / line - 1);
    }

    constexpr u32 column_in_picture(u32 x, u32 view_width) const {
        const u64 across = (u64{beside()} * view_width + u64{kWidth} * x) * picture.width;
        const u64 whole = u64{frame.width} * view_width;
        return static_cast<u32>((across + whole - 1) / whole);
    }
    constexpr u32 row_in_picture(u32 y, u32 view_height) const {
        return static_cast<u32>((u64{above()} * view_height + u64{lines} * y) * picture.height /
                                (u64{frame.height} * view_height));
    }
};

// The place on a framebuffer of fb_width by fb_height when the chip set's
// picture shows frame. A frame that does not hold a normal display of lines
// lines, as one of the other video standard, is taken as the normal display
// alone.
constexpr NormalPlace normal_place(u32 fb_width, u32 fb_height, const WindowFrame& frame,
                                   u32 lines) {
    NormalPlace out{};
    if (lines == 0 || fb_width == 0 || fb_height == 0) {
        return out;
    }
    const bool holds = frame.width >= NormalPlace::kWidth && frame.height >= lines &&
                       (frame.height >= 256) == (lines == 256);
    out.lines = lines;
    out.frame = holds ? frame : WindowFrame{NormalPlace::kWidth, lines, 0, 0};
    out.picture = fit_square(fb_width, fb_height, out.frame.width, out.frame.height);
    if (out.picture.width == 0 || out.picture.height == 0) {
        return NormalPlace{};
    }
    const u32 left = out.column_in_picture(0, NormalPlace::kWidth);
    const u32 top = out.row_in_picture(0, lines);
    out.box = Fit{out.picture.x + left, out.picture.y + top,
                  out.column_in_picture(NormalPlace::kWidth, NormalPlace::kWidth) - left,
                  out.row_in_picture(lines, lines) - top};
    return out;
}

}
