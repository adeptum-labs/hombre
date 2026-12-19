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

}
