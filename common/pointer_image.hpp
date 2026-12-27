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

namespace hombre {

inline constexpr u32 kPointerWidth = 16;
inline constexpr u32 kPointerHeight = 16;

// The 3.1 default pointer, row by row from its tip at (0, 0): '.' is
// transparent, 'r' the red colour 1, 'k' the black colour 2 and 'c' the
// cream colour 3.
inline constexpr const char* kPointerRows[] = {
    "rc",
    "krcc",
    ".krrcc",
    ".krrrrcc",
    "..krrrrrcc",
    "..krrrrrrr",
    "...krrrc",
    "...krrkrc",
    "....kr.krc",
    "....kr..krc",
    ".........kr",
};

inline constexpr u32 kPointerRowCount = sizeof kPointerRows / sizeof kPointerRows[0];

// The busy pointer in the same colours: a sombrero someone sleeps under.
inline constexpr const char* kBusyPointerRows[] = {
    "......kkkk......",
    ".....krrrrk.....",
    ".....krrrrk.....",
    "....krrrrrrk....",
    "....kcccccck....",
    "kk..krrrrrrk..kk",
    "krkkrrrrrrrrkkrk",
    "kcrrccrrrrccrrck",
    ".kkcrrccccrrckk.",
    "...kkkkkkkkkk...",
    "...kcccccccck...",
    "...kckkcckkck...",
    "...kcccccccck...",
    "....kcckkcck....",
    ".....kcccck.....",
    "......kkkk......",
};

inline constexpr u32 kBusyPointerRowCount = sizeof kBusyPointerRows / sizeof kBusyPointerRows[0];

// The colour at x of a row of the images above, which may end before it: 0
// transparent, 1 red, 2 black, 3 cream.
constexpr u32 pointer_row_pixel(const char* row, u32 x) {
    for (u32 i = 0; i < x; ++i) {
        if (row[i] == '\0') {
            return 0;
        }
    }
    switch (row[x]) {
    case 'r':
        return 1;
    case 'k':
        return 2;
    case 'c':
        return 3;
    default:
        return 0;
    }
}

// The colour of the default pointer at x, y.
constexpr u32 pointer_pixel(u32 x, u32 y) {
    return x < kPointerWidth && y < kPointerRowCount ? pointer_row_pixel(kPointerRows[y], x) : 0;
}

inline constexpr u32 kMaxPointerWidth = 64;
inline constexpr u32 kMaxPointerHeight = 64;

// A pointer image the display draws: pixels hold 0 for transparent and 1 to 3
// for the colours of rgb, 0xRRGGBB. The hot spot is the pixel of the image
// that lies on the pointer's position.
struct PointerShape {
    u16 width;
    u16 height;
    i16 hot_x;
    i16 hot_y;
    u8 pixels[kMaxPointerHeight][kMaxPointerWidth];
    u32 rgb[4];
};

// The default pointer in the colours 3.1 gives it, tip at the hot spot.
constexpr PointerShape default_pointer_shape() {
    PointerShape shape{};
    shape.width = kPointerWidth;
    shape.height = kPointerHeight;
    for (u32 y = 0; y < kPointerHeight; ++y) {
        for (u32 x = 0; x < kPointerWidth; ++x) {
            shape.pixels[y][x] = static_cast<u8>(pointer_pixel(x, y));
        }
    }
    shape.rgb[1] = 0xE04040;
    shape.rgb[2] = 0x000000;
    shape.rgb[3] = 0xE0E0C0;
    return shape;
}

inline constexpr PointerShape kDefaultPointerShape = default_pointer_shape();

// The busy pointer, its hot spot in the middle.
constexpr PointerShape busy_pointer_shape() {
    PointerShape shape = default_pointer_shape();
    shape.height = kBusyPointerRowCount;
    shape.hot_x = kPointerWidth / 2;
    shape.hot_y = kBusyPointerRowCount / 2;
    for (u32 y = 0; y < kBusyPointerRowCount; ++y) {
        for (u32 x = 0; x < kPointerWidth; ++x) {
            shape.pixels[y][x] = static_cast<u8>(pointer_row_pixel(kBusyPointerRows[y], x));
        }
    }
    return shape;
}

inline constexpr PointerShape kBusyPointerShape = busy_pointer_shape();

// A copy safe to draw: the default shape when from is null or a side is
// 0, sides cut to 64.
inline void copy_pointer_shape(const PointerShape* from, PointerShape& to) {
    const u16 source_width = from != nullptr ? from->width : u16{0};
    const u16 source_height = from != nullptr ? from->height : u16{0};
    if (source_width == 0 || source_height == 0) {
        to = kDefaultPointerShape;
        return;
    }
    const u32 width =
        static_cast<u32>(source_width) < kMaxPointerWidth ? source_width : kMaxPointerWidth;
    const u32 height =
        static_cast<u32>(source_height) < kMaxPointerHeight ? source_height : kMaxPointerHeight;
    to.width = static_cast<u16>(width);
    to.height = static_cast<u16>(height);
    to.hot_x = from->hot_x;
    to.hot_y = from->hot_y;
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            to.pixels[y][x] = from->pixels[y][x];
        }
    }
    for (u32 i = 0; i < 4u; ++i) {
        to.rgb[i] = from->rgb[i];
    }
}

}
