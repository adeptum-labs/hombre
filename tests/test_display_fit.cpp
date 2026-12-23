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


#include "display_fit.hpp"
#include "check.hpp"

#include <initializer_list>

using namespace hombre;

namespace {

void same_size_is_one_to_one() {
    const Fit f = fit_square(1920, 1080, 1920, 1080);
    CHECK_EQ(f.x, 0u);
    CHECK_EQ(f.y, 0u);
    CHECK_EQ(f.width, 1920u);
    CHECK_EQ(f.height, 1080u);
}

void shrink_1440p_on_1080p_keeps_the_shape() {
    const Fit f = fit_square(1920, 1080, 2560, 1440);
    CHECK_EQ(f.width, 1920u);
    CHECK_EQ(f.height, 1080u);
    // 16:10 on 16:9 gets bars at the sides.
    const Fit g = fit_square(1920, 1080, 2560, 1600);
    CHECK_EQ(g.height, 1080u);
    CHECK_EQ(g.width, 1728u);
    CHECK_EQ(g.x, 96u);
    CHECK_EQ(g.y, 0u);
}

void four_by_three_on_wide_screen_is_pillarboxed() {
    const Fit f = fit_square(1920, 1080, 1024, 768);
    CHECK_EQ(f.height, 1080u);
    CHECK_EQ(f.width, 1440u);
    CHECK_EQ(f.x, 240u);
}

void small_mode_scaled_up_centred() {
    const Fit f = fit_square(2560, 1600, 800, 600);
    CHECK_EQ(f.width, 2133u);
    CHECK_EQ(f.height, 1600u);
    CHECK_EQ(f.x, 213u);
    CHECK_EQ(f.y, 0u);
    const Fit wide = fit_square(1280, 1024, 1280, 720);
    CHECK_EQ(wide.width, 1280u);
    CHECK_EQ(wide.height, 720u);
    CHECK_EQ(wide.y, 152u);
}

void same_fit(const Fit& f, u32 x, u32 y, u32 width, u32 height) {
    CHECK_EQ(f.x, x);
    CHECK_EQ(f.y, y);
    CHECK_EQ(f.width, width);
    CHECK_EQ(f.height, height);
}

void fit_amiga_boxes_for_pal_and_ntsc_shapes() {
    same_fit(fit_amiga(1280, 800, 640, 512, 4096, 4096), 0, 0, 1280, 800);
    same_fit(fit_amiga(1280, 800, 640, 400, 4096, 4096), 0, 0, 1280, 800);
    same_fit(fit_amiga(1280, 1024, 640, 512, 4096, 4096), 0, 0, 1280, 1024);
    same_fit(fit_amiga(1280, 1024, 640, 400, 4096, 4096), 0, 112, 1280, 800);
    same_fit(fit_amiga(1920, 1080, 640, 512, 4096, 4096), 96, 0, 1728, 1080);
    same_fit(fit_amiga(1920, 1080, 640, 400, 4096, 4096), 96, 0, 1728, 1080);
    same_fit(fit_amiga(1024, 768, 640, 512, 4096, 4096), 0, 0, 1024, 768);
    same_fit(fit_amiga(1024, 768, 640, 400, 4096, 4096), 0, 64, 1024, 640);
    same_fit(fit_amiga(1600, 1200, 640, 512, 4096, 4096), 0, 0, 1600, 1200);
    same_fit(fit_amiga(1600, 1200, 640, 400, 4096, 4096), 0, 100, 1600, 1000);
    same_fit(fit_amiga(1000, 1000, 640, 512, 4096, 4096), 0, 100, 1000, 800);
    same_fit(fit_amiga(1000, 1000, 640, 400, 4096, 4096), 0, 187, 1000, 625);
}

void fit_amiga_caps_the_box_and_centres_it() {
    same_fit(fit_amiga(8192, 8192, 640, 512, 4096, 4096), 2048, 2458, 4096, 3276);
    same_fit(fit_amiga(8192, 8192, 640, 400, 4096, 4096), 2048, 2816, 4096, 2560);
}

void fit_amiga_zero_side_returns_the_whole_framebuffer() {
    same_fit(fit_amiga(0, 1024, 640, 512, 4096, 4096), 0, 0, 0, 1024);
    same_fit(fit_amiga(1280, 0, 640, 512, 4096, 4096), 0, 0, 1280, 0);
    same_fit(fit_amiga(1280, 1024, 0, 512, 4096, 4096), 0, 0, 1280, 1024);
    same_fit(fit_amiga(1280, 1024, 640, 0, 4096, 4096), 0, 0, 1280, 1024);
    same_fit(fit_amiga(1280, 1024, 640, 512, 0, 4096), 0, 0, 1280, 1024);
    same_fit(fit_amiga(1280, 1024, 640, 512, 4096, 0), 0, 0, 1280, 1024);
}

// The chip set's windows, in low resolution pixels and lines: the normal
// PAL one from 0x81 and line 0x2C, 320 by 256, and the overscan one from
// 0x58 and line 0x1A, 384 by 286; NTSC's from line 0x2C, 200 lines, and
// from line 0x15, 241 lines.
void a_normal_window_is_its_own_frame() {
    CHECK(centred_frame(0x81, 320, 0x2C, 256, 0x81, 320, 0x2C, 256) ==
          (WindowFrame{320, 256, 0, 0}));
    CHECK(centred_frame(0x81, 320, 0x2C, 200, 0x81, 320, 0x2C, 200) ==
          (WindowFrame{320, 200, 0, 0}));
}

// The overscan window reaches 41 pixels left of a normal display and 23
// right of it, 18 lines above it and 12 below: the part shown is 23 + 320 +
// 23 wide and 12 + 256 + 12 high, 18 pixels and 6 lines into the window.
void the_overscan_window_is_cut_to_a_frame_centred_on_the_normal_one() {
    CHECK(centred_frame(0x58, 384, 0x1A, 286, 0x81, 320, 0x2C, 256) ==
          (WindowFrame{366, 280, 18, 6}));
    // NTSC: 23 lines above, 18 below.
    CHECK(centred_frame(0x58, 384, 0x15, 241, 0x81, 320, 0x2C, 200) ==
          (WindowFrame{366, 236, 18, 5}));
}

// A window that reaches farther right of the middle than left of it is cut
// on the right; one that reaches farther left is cut on the left.
void a_window_is_cut_on_its_farther_side() {
    CHECK(centred_frame(100, 200, 10, 20, 100, 100, 10, 20) == (WindowFrame{100, 20, 0, 0}));
    CHECK(centred_frame(0, 250, 10, 20, 100, 100, 10, 20) == (WindowFrame{200, 20, 50, 0}));
}

// A window that does not hold the normal window's middle, or has it on its
// edge, is shown whole.
void a_window_beside_the_middle_is_shown_whole() {
    CHECK(centred_frame(200, 100, 10, 20, 100, 100, 10, 20) == (WindowFrame{100, 20, 0, 0}));
    CHECK(centred_frame(150, 100, 30, 20, 100, 100, 10, 40) == (WindowFrame{100, 20, 0, 0}));
}

// The normal display's part of the picture, and the way back from its host
// pixels to a view's, for views of every resolution.
void a_normal_place_lies_where_the_picture_has_it() {
    const NormalPlace pal = normal_place(1280, 800, WindowFrame{366, 280, 18, 6}, 256);
    CHECK(pal.picture == (Fit{117, 0, 1045, 800}));
    CHECK(pal.box == (Fit{183, 34, 914, 731}));
    const NormalPlace ntsc = normal_place(1920, 1080, WindowFrame{366, 236, 18, 5}, 200);
    CHECK(ntsc.box == (Fit{229, 82, 1463, 915}));
    CHECK(normal_place(1280, 1024, WindowFrame{320, 256, 0, 0}, 256).box ==
          (Fit{0, 0, 1280, 1024}));
    // A frame of the other standard, or none, is the normal display alone.
    for (const WindowFrame frame : {WindowFrame{}, WindowFrame{366, 236, 18, 5}}) {
        CHECK(normal_place(1280, 800, frame, 256).box == (Fit{140, 0, 1000, 800}));
    }
    CHECK(normal_place(1280, 800, WindowFrame{366, 280, 18, 6}, 200).box == (Fit{0, 0, 1280, 800}));
    CHECK(normal_place(1280, 800, WindowFrame{}, 0) == NormalPlace{});
    CHECK(normal_place(0, 800, WindowFrame{}, 256) == NormalPlace{});
    for (const NormalPlace& place : {pal, ntsc}) {
        for (const u32 width : {320u, 640u, 1280u}) {
            CHECK_EQ(place.first_column(0, width), 0u);
            CHECK_EQ(place.first_column(width, width), place.box.width);
            u32 wrong = 0;
            for (u32 x = 0; x < width; ++x) {
                for (u32 c = place.first_column(x, width); c < place.first_column(x + 1, width);
                     ++c) {
                    wrong += place.column_at(c, width) != x ? 1 : 0;
                }
            }
            CHECK_EQ(wrong, 0u);
        }
        for (const u32 height : {place.lines, place.lines * 2}) {
            CHECK_EQ(place.first_row(0, height), 0u);
            CHECK_EQ(place.first_row(height, height), place.box.height);
            u32 wrong = 0;
            for (u32 y = 0; y < height; ++y) {
                for (u32 r = place.first_row(y, height); r < place.first_row(y + 1, height); ++r) {
                    wrong += place.row_at(r, height) != y ? 1 : 0;
                }
            }
            CHECK_EQ(wrong, 0u);
        }
    }
}

void only_the_chip_sets_sizes_have_normal_lines() {
    CHECK_EQ(normal_lines(320, 256), 256u);
    CHECK_EQ(normal_lines(1280, 512), 256u);
    CHECK_EQ(normal_lines(640, 400), 200u);
    CHECK_EQ(normal_lines(640, 200), 200u);
    CHECK_EQ(normal_lines(640, 480), 0u);
    CHECK_EQ(normal_lines(352, 256), 0u);
    CHECK_EQ(normal_lines(0, 0), 0u);
}

}

int main() {
    a_normal_place_lies_where_the_picture_has_it();
    only_the_chip_sets_sizes_have_normal_lines();
    same_size_is_one_to_one();
    shrink_1440p_on_1080p_keeps_the_shape();
    four_by_three_on_wide_screen_is_pillarboxed();
    small_mode_scaled_up_centred();
    fit_amiga_boxes_for_pal_and_ntsc_shapes();
    fit_amiga_caps_the_box_and_centres_it();
    fit_amiga_zero_side_returns_the_whole_framebuffer();
    a_normal_window_is_its_own_frame();
    the_overscan_window_is_cut_to_a_frame_centred_on_the_normal_one();
    a_window_is_cut_on_its_farther_side();
    a_window_beside_the_middle_is_shown_whole();
    return check::finish("test_display_fit");
}
