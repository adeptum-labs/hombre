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

#include "sombrero_picture.hpp"

using namespace sombrero_test;

namespace {

constexpr Frame kFrames[] = {Frame::None,  Frame::Thin,      Frame::Button,     Frame::Group,
                             Frame::Field, Frame::Display,   Frame::Box,        Frame::Drop,
                             Frame::Knob,  Frame::Container, Frame::Standard,   Frame::Focus,
                             Frame::LineAcross, Frame::LineDown};

// Whatever is painted keeps to its box, at every size, skin and depth.
void test_all_keep_to_the_box() {
    const u32 depths[] = {2, 4, 5, 8};
    for (const chrome::Skin skin : kSkins) {
        for (const u32 depth : depths) {
            for (i32 size = 0; size < 24; ++size) {
                const Rect box{5, 6, 5 + size * 2 - 1, 6 + size - 1};
                for (u32 bits = 0; bits < 4; ++bits) {
                    const State state{(bits & 1) != 0, (bits & 2) != 0, false};
                    for (const Frame frame : kFrames) {
                        Picture p(64, 40, depth, skin);
                        paint_frame(p.canvas(), frame, box, state);
                        CHECK(p.only_in(box));
                    }
                    Picture p(64, 40, depth, skin);
                    const Canvas c = p.canvas();
                    paint_check(c, box, state);
                    paint_radio(c, box, state);
                    paint_arrow_button(c, box, chrome::Arrow::Left, state);
                    paint_gauge(c, box, 3, 4, (bits & 1) != 0);
                    paint_cross(c, box, 1);
                    paint_text(c, Font{}, box, text_of("Wide text"), Align::Centre, 1);
                    // An arrow keeps three rows in a box too small for them.
                    CHECK(size < 6 || p.only_in(box));
                }
            }
        }
    }
}

void test_filled_frames_leave_no_hole() {
    for (const chrome::Skin skin : kSkins) {
        for (const Frame frame : kFrames) {
            Picture p(40, 20, 8, skin);
            const Rect box{0, 0, 39, 19};
            paint_frame(p.canvas(), frame, box);
            CHECK_EQ(p.count(box, kUntouched), 0u);
            Picture open(40, 20, 8, skin);
            paint_frame(open.canvas(), Frame::Group, box, State{}, false);
            CHECK_EQ(open.at(20, 10), kUntouched);
        }
    }
}

void test_classic_in_four_colours() {
    Picture p(40, 20, 2, chrome::Skin::Elementary);
    const Canvas c = p.canvas();
    CHECK(c.skin == chrome::Skin::Classic);
    CHECK(!themed(c));
    const Rect box{0, 0, 39, 19};
    paint_frame(c, Frame::Button, box);
    CHECK_EQ(p.at(0, 0), 2);
    CHECK_EQ(p.at(39, 19), 1);
    CHECK_EQ(p.at(20, 10), 0);
    paint_frame(c, Frame::Button, box, State{true, false, false});
    CHECK_EQ(p.at(0, 0), 1);
    CHECK_EQ(p.at(20, 10), 3);
    paint_radio(c, box, State{true, false, false});
    paint_check(c, box, State{true, false, false});
    for (i32 y = 0; y < 20; ++y) {
        for (i32 x = 0; x < 40; ++x) {
            CHECK(p.at(x, y) < 4);
        }
    }
    const u16 deep[sysimage::kPenCount] = {255, 254, 253, 252, 251, 250, 249, 248, 7, 6, 5, 4};
    const chrome::Surface surface = c.surface;
    for (const u8 pen : make_canvas(surface, chrome::Skin::Hombre, deep).pens) {
        CHECK(pen < 4);
    }
}

void test_text() {
    Picture p(100, 20);
    const Canvas c = p.canvas();
    const Rect box{10, 0, 89, 19};
    paint_text(c, Font{}, box, text_of("Open"), Align::Centre, 1);
    CHECK_EQ(p.drawn[0].x, 34);
    CHECK_EQ(p.drawn[0].baseline, 12);
    paint_text(c, Font{}, box, text_of("Open"), Align::End, 1);
    CHECK_EQ(p.drawn[1].x, 58);
    paint_text(c, Font{}, box, text_of("Far too long a text"), Align::End, 1);
    CHECK(p.drawn[2].text == "Far too lo");
    CHECK_EQ(p.drawn[2].x, 10);
    // No room for a line of it.
    paint_text(c, Font{}, Rect{0, 0, 90, 6}, text_of("Open"), Align::Start, 1);
    CHECK_EQ(p.drawn.size(), 3u);
}

void test_keys() {
    u8 out[16];
    i32 key = 0;
    CHECK_EQ(strip_key(chars("Sa_ve"), 5, '_', out, key), 4u);
    CHECK_EQ(key, 2);
    CHECK_EQ(out[2], 'v');
    CHECK_EQ(strip_key(chars("Save_"), 5, '_', out, key), 5u);
    CHECK_EQ(key, -1);
    CHECK_EQ(strip_key(chars("_Save"), 5, 0, out, key), 5u);
    CHECK_EQ(key, -1);
    Picture p(64, 12);
    const std::string save = "Save";
    Text text = text_of(save);
    text.key = 2;
    paint_text(p.canvas(), Font{}, Rect{0, 0, 63, 11}, text, Align::Start, 1);
    CHECK_EQ(p.at(16, 10), 1);
    CHECK_EQ(p.at(15, 10), kUntouched);
}

}

int main() {
    test_all_keep_to_the_box();
    test_filled_frames_leave_no_hole();
    test_classic_in_four_colours();
    test_text();
    test_keys();
    return check::finish("test_sombrero_paint");
}
