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

#include "check.hpp"
#include "libs/chrome/chrome_paint.hpp"
#include "libs/chrome/nine_slice.hpp"

using namespace hombre;
using namespace hombre::chrome;

namespace {

constexpr i32 kMargin = 1;
constexpr i32 kMaximum = 48;
constexpr i32 kSize = kMaximum + 2 * kMargin;

struct Canvas {
    u8 pixels[kSize * kSize];

    explicit Canvas(u8 ground) {
        for (u8& pixel : pixels) {
            pixel = ground;
        }
    }

    static void fill(void* ctx, const Rect& box, u8 pen) {
        Canvas& canvas = *static_cast<Canvas*>(ctx);
        for (i32 y = box.y0; y <= box.y1; ++y) {
            for (i32 x = box.x0; x <= box.x1; ++x) {
                canvas.pixels[y * kSize + x] = pen;
            }
        }
    }

    Surface surface() { return Surface{this, 8, fill, nullptr, nullptr, nullptr}; }

    u8 at(i32 x, i32 y) const { return pixels[y * kSize + x]; }
};

u8 pen_of(u8 role) { return Look{8}(static_cast<u8>(kChromeBase + role - 1)); }

// The borders are copied as they are and the middle samples the source at
// i * source size / destination size.
void the_borders_are_copied_and_the_middle_is_sampled() {
    static constexpr u8 kPicture[5 * 5] = {
        4, 4, 4, 4, 4,
        4, 1, 2, 3, 4,
        4, 4, 4, 4, 4,
        4, 5, 6, 7, 4,
        4, 4, 4, 4, 4,
    };
    constexpr NineSlice kSlice{kPicture, 5, 5, 1, 1, 1, 1, 1, 1, nullptr, 0};
    Canvas canvas(0xEE);
    paint_nine_slice(canvas.surface(), kSlice, Rect{0, 0, 8, 8}, Look{8}, 0);
    for (i32 i = 0; i < 9; ++i) {
        CHECK_EQ(canvas.at(i, 0), pen_of(4));
        CHECK_EQ(canvas.at(i, 8), pen_of(4));
        CHECK_EQ(canvas.at(0, i), pen_of(4));
        CHECK_EQ(canvas.at(8, i), pen_of(4));
    }
    for (i32 y = 0; y < 7; ++y) {
        for (i32 x = 0; x < 7; ++x) {
            const u8 role = kPicture[(1 + (y * 3) / 7) * 5 + 1 + (x * 3) / 7];
            CHECK_EQ(canvas.at(1 + x, 1 + y), pen_of(role));
        }
    }
}

// The trailing border is drawn over the leading one where they meet, as
// the painters drew the right and bottom edges last.
void the_trailing_border_wins_where_borders_meet() {
    static constexpr u8 kPicture[3 * 3] = {
        1, 1, 2,
        1, 3, 2,
        1, 2, 2,
    };
    constexpr NineSlice kSlice{kPicture, 3, 3, 1, 1, 1, 1, 1, 1, nullptr, 0};
    Canvas canvas(0xEE);
    paint_nine_slice(canvas.surface(), kSlice, Rect{0, 0, 0, 0}, Look{8}, 0);
    CHECK_EQ(canvas.at(0, 0), pen_of(2));
}

void a_box_below_the_minimum_draws_the_outline() {
    static constexpr u8 kPicture[5 * 5] = {
        4, 4, 4, 4, 4,
        4, 1, 2, 3, 4,
        4, 4, 4, 4, 4,
        4, 5, 6, 7, 4,
        4, 4, 4, 4, 4,
    };
    constexpr NineSlice kSlice{kPicture, 5, 5, 1, 1, 1, 1, 5, 5, nullptr, kFrameDark};
    Canvas canvas(0xEE);
    paint_nine_slice(canvas.surface(), kSlice, Rect{0, 0, 3, 3}, Look{8}, 0);
    for (i32 i = 0; i < 4; ++i) {
        CHECK_EQ(canvas.at(i, 0), Look{8}(kFrameDark));
        CHECK_EQ(canvas.at(i, 3), Look{8}(kFrameDark));
        CHECK_EQ(canvas.at(0, i), Look{8}(kFrameDark));
        CHECK_EQ(canvas.at(3, i), Look{8}(kFrameDark));
    }
    CHECK_EQ(canvas.at(1, 1), 0xEE);
    CHECK_EQ(canvas.at(2, 2), 0xEE);
}

void the_caller_pen_fills_the_role_that_names_it() {
    static constexpr u8 kPicture[3 * 3] = {
        0, 0, 0,
        0, 25, 0,
        0, 0, 0,
    };
    constexpr NineSlice kSlice{kPicture, 3, 3, 1, 1, 1, 1, 1, 1, nullptr, 0};
    Canvas canvas(0xEE);
    paint_nine_slice(canvas.surface(), kSlice, Rect{0, 0, 2, 2}, Look{8}, kKnob0);
    CHECK_EQ(canvas.at(1, 1), Look{8}(kKnob0));
    CHECK_EQ(canvas.at(0, 0), 0xEE);
    CHECK_EQ(canvas.at(2, 2), 0xEE);
}

}

int main() {
    the_borders_are_copied_and_the_middle_is_sampled();
    the_trailing_border_wins_where_borders_meet();
    a_box_below_the_minimum_draws_the_outline();
    the_caller_pen_fills_the_role_that_names_it();
    return check::finish("test_nine_slice");
}
