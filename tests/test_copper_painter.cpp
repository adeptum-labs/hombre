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
#include "hardware/palette.hpp"
#include "libs/copper_painter.hpp"

using namespace hombre;

namespace {

void add_colour(CopperTable& table, u16 row, u8 pen, bool low, u32 rgb, u16 x = 0) {
    CHECK(table.colours.push_back(CopperColour{row, pen, low, rgb, x}));
}

u32 decoded(PixFmt fmt, u32 value) {
    u8 r = 0, g = 0, b = 0;
    decode_rgb(fmt, value, r, g, b);
    return (u32{r} << 16) | (u32{g} << 8) | b;
}

void lut8_changes_paint_whole_and_from_a_column() {
    u32 palette[256]{};
    palette[0] = 0x101010;
    palette[1] = 0x000080;
    CopperTable table;
    add_colour(table, 0, 1, false, 0xFF0000, 0);
    add_colour(table, 0, 1, false, 0x00FF00, 5);
    add_colour(table, 0, 1, false, 0x0000FF, 9);
    u8 src[10];
    for (u8& pen : src) {
        pen = 1;
    }
    u32 whole[10]{};
    CopperPainter painter;
    painter.start(table, PixFmt::Lut8, palette);
    painter.to_row(0);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 10, whole);
    for (u32 x = 0; x < 5; ++x) {
        CHECK_EQ(whole[x], 0xFF0000u);
    }
    for (u32 x = 5; x < 9; ++x) {
        CHECK_EQ(whole[x], 0x00FF00u);
    }
    CHECK_EQ(whole[9], 0x0000FFu);

    u32 part[10];
    for (u32& value : part) {
        value = 0xDEADBEEFu;
    }
    CopperPainter from_seven;
    from_seven.start(table, PixFmt::Lut8, palette);
    from_seven.to_row(0);
    from_seven.paint(src + 7, 7, 0, 0xFF, 0, 7, 3, part);
    for (u32 x = 0; x < 7; ++x) {
        CHECK_EQ(part[x], 0xDEADBEEFu);
    }
    CHECK_EQ(part[7], 0x00FF00u);
    CHECK_EQ(part[8], 0x00FF00u);
    CHECK_EQ(part[9], 0x0000FFu);

    u32 pieces[10];
    for (u32& value : pieces) {
        value = 0xDEADBEEFu;
    }
    CopperPainter in_parts;
    in_parts.start(table, PixFmt::Lut8, palette);
    in_parts.to_row(0);
    in_parts.paint(src, 0, 0, 0xFF, 0, 0, 7, pieces);
    in_parts.paint(src, 0, 0, 0xFF, 0, 7, 3, pieces);
    for (u32 x = 0; x < 10; ++x) {
        CHECK_EQ(pieces[x], whole[x]);
    }
}

void shift_shows_colour_zero_then_the_shifted_pixels() {
    u32 palette[256]{};
    palette[0] = 0x123456;
    palette[1] = 0x111111;
    palette[2] = 0x222222;
    CopperTable table;
    const u8 src[5] = {1, 2, 1, 2, 1};
    u32 out[8]{};
    CopperPainter painter;
    painter.start(table, PixFmt::Lut8, palette);
    painter.to_row(0);
    painter.paint(src, 0, 3, 0xFF, 0, 0, 8, out);
    CHECK_EQ(out[0], 0x123456u);
    CHECK_EQ(out[1], 0x123456u);
    CHECK_EQ(out[2], 0x123456u);
    CHECK_EQ(out[3], 0x111111u);
    CHECK_EQ(out[4], 0x222222u);
    CHECK_EQ(out[5], 0x111111u);
    CHECK_EQ(out[6], 0x222222u);
    CHECK_EQ(out[7], 0x111111u);
}

void a_null_row_and_no_planes_show_colour_zero() {
    u32 palette[256]{};
    palette[0] = 0x445566;
    palette[1] = 0x112233;
    CopperTable table;
    add_colour(table, 0, 0, false, 0x00AA00, 0);
    u32 out[4]{};
    CopperPainter painter;
    painter.start(table, PixFmt::Lut8, palette);
    painter.to_row(0);
    painter.paint(nullptr, 0, 0, 0xFF, 0, 0, 4, out);
    for (u32 i = 0; i < 4; ++i) {
        CHECK_EQ(out[i], 0x00AA00u);
    }
    const u8 src[4] = {1, 1, 1, 1};
    u32 none[4]{};
    painter.to_row(0);
    painter.paint(src, 0, 0, 0, 0, 0, 4, none);
    for (u32 i = 0; i < 4; ++i) {
        CHECK_EQ(none[i], 0x00AA00u);
    }
}

void plane_mask_and_exclusive_change_the_pen() {
    u32 palette[256]{};
    palette[0] = 0x000000;
    palette[1] = 0x010101;
    palette[2] = 0x020202;
    palette[3] = 0x030303;
    CopperTable table;
    const u8 src[1] = {3};
    u32 out[1]{};

    CopperPainter masked;
    masked.start(table, PixFmt::Lut8, palette);
    masked.to_row(0);
    masked.paint(src, 0, 0, 1, 0, 0, 1, out);
    CHECK_EQ(out[0], 0x010101u);

    CopperPainter exclusive;
    exclusive.start(table, PixFmt::Lut8, palette);
    exclusive.to_row(0);
    exclusive.paint(src, 0, 0, 0xFF, 1, 0, 1, out);
    CHECK_EQ(out[0], 0x020202u);

    CopperPainter both;
    both.start(table, PixFmt::Lut8, palette);
    both.to_row(0);
    both.paint(src, 0, 0, 1, 2, 0, 1, out);
    CHECK_EQ(out[0], 0x030303u);
}

void pixels_beside_a_shifted_row_go_through_exclusive() {
    u32 palette[256]{};
    palette[0] = 0x000000;
    palette[2] = 0x020202;
    palette[3] = 0x030303;
    CopperTable table;
    const u8 src[2] = {1, 1};
    u32 out[2]{};
    CopperPainter painter;
    painter.start(table, PixFmt::Lut8, palette);
    painter.to_row(0);
    painter.paint(src, 0, 1, 0xFF, 2, 0, 2, out);
    CHECK_EQ(out[0], 0x020202u);
    CHECK_EQ(out[1], 0x030303u);
    painter.paint(nullptr, 0, 0, 0xFF, 2, 0, 2, out);
    CHECK_EQ(out[0], 0x020202u);
    CHECK_EQ(out[1], 0x020202u);
    painter.paint(src, 0, 0, 0, 2, 0, 2, out);
    CHECK_EQ(out[0], 0x000000u);
    CHECK_EQ(out[1], 0x000000u);
}

void argb32_moves_matching_colours_and_leaves_others() {
    u32 palette[256]{};
    palette[1] = 0xFFFFFF;
    palette[2] = 0x112233;
    CopperTable table;
    add_colour(table, 0, 1, false, 0x00FF00, 0);
    u8 src[16];
    store_pixel(PixFmt::Argb32, src + 0, 0x00FFFFFFu);
    store_pixel(PixFmt::Argb32, src + 4, 0xFFFFFFFFu);
    store_pixel(PixFmt::Argb32, src + 8, 0xFF112233u);
    store_pixel(PixFmt::Argb32, src + 12, 0x00112233u);
    u32 out[4]{};
    CopperPainter painter;
    painter.start(table, PixFmt::Argb32, palette);
    painter.to_row(0);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 4, out);
    CHECK_EQ(out[0], 0x00FF00u);
    CHECK_EQ(out[1], 0x00FF00u);
    CHECK_EQ(out[2], 0x00112233u);
    CHECK_EQ(out[3], 0x00112233u);
}

void the_last_moved_of_two_equal_colours_wins() {
    u32 palette[256]{};
    palette[1] = 0xFFFFFF;
    palette[2] = 0xFFFFFF;
    CopperTable table;
    add_colour(table, 0, 1, false, 0x00FF00, 0);
    add_colour(table, 0, 2, false, 0x0000FF, 5);
    u8 src[8 * 4];
    for (u32 i = 0; i < 8; ++i) {
        store_pixel(PixFmt::Argb32, src + i * 4, 0xFFFFFFFFu);
    }
    u32 out[8]{};
    CopperPainter painter;
    painter.start(table, PixFmt::Argb32, palette);
    painter.to_row(0);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 8, out);
    for (u32 x = 0; x < 5; ++x) {
        CHECK_EQ(out[x], 0x00FF00u);
    }
    for (u32 x = 5; x < 8; ++x) {
        CHECK_EQ(out[x], 0x0000FFu);
    }
}

void a_change_back_shows_the_old_colour() {
    u32 palette[256]{};
    palette[1] = 0xFFFFFF;
    CopperTable table;
    add_colour(table, 0, 1, false, 0x00FF00, 0);
    add_colour(table, 0, 1, false, 0xFFFFFF, 5);
    u8 src[8 * 4];
    for (u32 i = 0; i < 8; ++i) {
        store_pixel(PixFmt::Argb32, src + i * 4, 0xFFFFFFFFu);
    }
    u32 out[8]{};
    CopperPainter painter;
    painter.start(table, PixFmt::Argb32, palette);
    painter.to_row(0);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 8, out);
    for (u32 x = 0; x < 5; ++x) {
        CHECK_EQ(out[x], 0x00FF00u);
    }
    for (u32 x = 5; x < 8; ++x) {
        CHECK_EQ(out[x], 0xFFFFFFu);
    }
}

void rgb16_matches_colours_that_round_to_the_same_value() {
    u32 palette[256]{};
    palette[1] = 0x123456;
    CopperTable table;
    add_colour(table, 0, 1, false, 0x0000FF, 0);
    const u32 rounded = encode_rgb(PixFmt::Rgb16, 0x13, 0x35, 0x57);
    CHECK_EQ(rounded, encode_rgb(PixFmt::Rgb16, 0x12, 0x34, 0x56));
    const u32 other = encode_rgb(PixFmt::Rgb16, 0x20, 0x34, 0x56);
    u8 src[6];
    store_pixel(PixFmt::Rgb16, src + 0, encode_rgb(PixFmt::Rgb16, 0x12, 0x34, 0x56));
    store_pixel(PixFmt::Rgb16, src + 2, rounded);
    store_pixel(PixFmt::Rgb16, src + 4, other);
    u32 out[3]{};
    CopperPainter painter;
    painter.start(table, PixFmt::Rgb16, palette);
    painter.to_row(0);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 3, out);
    CHECK_EQ(out[0], 0x0000FFu);
    CHECK_EQ(out[1], 0x0000FFu);
    CHECK_EQ(out[2], decoded(PixFmt::Rgb16, other));
}

void a_low_change_keeps_the_high_halves() {
    u32 palette[256]{};
    palette[1] = 0x123456;
    CopperTable table;
    add_colour(table, 0, 1, true, rgb12_low(0x0ABC), 0);
    const u32 expected = (0x123456u & 0xF0F0F0u) | rgb12_low(0x0ABC);
    const u8 src[1] = {1};
    u32 out[1]{};
    CopperPainter lut;
    lut.start(table, PixFmt::Lut8, palette);
    lut.to_row(0);
    lut.paint(src, 0, 0, 0xFF, 0, 0, 1, out);
    CHECK_EQ(out[0], expected);

    u8 source[4];
    store_pixel(PixFmt::Argb32, source, 0xFF123456u);
    u32 colour[1]{};
    CopperPainter deep;
    deep.start(table, PixFmt::Argb32, palette);
    deep.to_row(0);
    deep.paint(source, 0, 0, 0xFF, 0, 0, 1, colour);
    CHECK_EQ(colour[0], expected);
}

void a_laced_row_looks_like_the_line_above_it() {
    u32 palette[256]{};
    palette[1] = 0x000080;
    CopperTable table;
    table.lace = 2;
    add_colour(table, 4, 1, false, 0xFF0000, 0);
    add_colour(table, 4, 1, false, 0x00FF00, 5);
    u8 src[10];
    for (u8& pen : src) {
        pen = 1;
    }
    u32 row4[10]{};
    u32 row5[10]{};
    CopperPainter painter;
    painter.start(table, PixFmt::Lut8, palette);
    painter.to_row(4);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 10, row4);
    painter.to_row(5);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 10, row5);
    for (u32 x = 0; x < 10; ++x) {
        CHECK_EQ(row5[x], row4[x]);
    }
    for (u32 x = 0; x < 5; ++x) {
        CHECK_EQ(row4[x], 0xFF0000u);
    }
    for (u32 x = 5; x < 10; ++x) {
        CHECK_EQ(row4[x], 0x00FF00u);
    }
    u32 row6[10]{};
    painter.to_row(6);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 10, row6);
    for (u32 x = 0; x < 10; ++x) {
        CHECK_EQ(row6[x], 0x00FF00u);
    }
}

void a_row_above_the_last_starts_the_list_again() {
    u32 palette[256]{};
    palette[1] = 0x111111;
    CopperTable table;
    add_colour(table, 5, 1, false, 0xFF0000, 0);
    const u8 src[2] = {1, 1};
    u32 out[2]{};
    CopperPainter painter;
    painter.start(table, PixFmt::Lut8, palette);
    painter.to_row(10);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 2, out);
    CHECK_EQ(out[0], 0xFF0000u);
    CHECK_EQ(out[1], 0xFF0000u);
    painter.to_row(0);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 2, out);
    CHECK_EQ(out[0], 0x111111u);
    CHECK_EQ(out[1], 0x111111u);
    painter.to_row(10);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 2, out);
    CHECK_EQ(out[0], 0xFF0000u);
    CHECK_EQ(out[1], 0xFF0000u);
}

void true_colour_without_changes_decodes_its_pixels() {
    u32 palette[256]{};
    CopperTable table;
    u8 src[8];
    store_pixel(PixFmt::Argb32, src + 0, 0xFF112233u);
    store_pixel(PixFmt::Argb32, src + 4, 0x00445566u);
    u32 out[2]{};
    CopperPainter painter;
    painter.start(table, PixFmt::Argb32, palette);
    painter.to_row(0);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 2, out);
    CHECK_EQ(out[0], 0x00112233u);
    CHECK_EQ(out[1], 0x00445566u);
}

void all_256_pens_move_through_the_hash() {
    u32 palette[256]{};
    u32 changed[256]{};
    for (u32 pen = 0; pen < 256; ++pen) {
        palette[pen] = (pen << 16) | (((pen * 3) & 0xFF) << 8) | (pen * 7 & 0xFF);
        changed[pen] =
            ((255 - pen) << 16) | (((pen * 5 + 1) & 0xFF) << 8) | ((pen * 11 + 3) & 0xFF);
    }
    CopperTable table;
    for (u32 pen = 0; pen < 256; ++pen) {
        add_colour(table, 0, static_cast<u8>(pen), false, changed[pen], 0);
    }
    u8 src[256 * 4];
    for (u32 pen = 0; pen < 256; ++pen) {
        store_pixel(PixFmt::Argb32, src + pen * 4, 0xFF000000u | palette[pen]);
    }
    u32 out[256]{};
    CopperPainter painter;
    painter.start(table, PixFmt::Argb32, palette);
    painter.to_row(0);
    painter.paint(src, 0, 0, 0xFF, 0, 0, 256, out);
    for (u32 pen = 0; pen < 256; ++pen) {
        CHECK_EQ(out[pen], changed[pen]);
    }
}

}

int main() {
    lut8_changes_paint_whole_and_from_a_column();
    shift_shows_colour_zero_then_the_shifted_pixels();
    a_null_row_and_no_planes_show_colour_zero();
    plane_mask_and_exclusive_change_the_pen();
    pixels_beside_a_shifted_row_go_through_exclusive();
    argb32_moves_matching_colours_and_leaves_others();
    the_last_moved_of_two_equal_colours_wins();
    a_change_back_shows_the_old_colour();
    rgb16_matches_colours_that_round_to_the_same_value();
    a_low_change_keeps_the_high_halves();
    a_laced_row_looks_like_the_line_above_it();
    a_row_above_the_last_starts_the_list_again();
    true_colour_without_changes_decodes_its_pixels();
    all_256_pens_move_through_the_hash();
    return check::finish("test_copper_painter");
}
