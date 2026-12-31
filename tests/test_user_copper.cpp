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
#include "failing_memory.hpp"
#include "hardware/custom_chips.hpp"
#include "hardware/palette.hpp"
#include "libs/user_copper.hpp"

#include <initializer_list>

using namespace hombre;

namespace {

using List = NothrowArray<UserCopIns>;

List make_list(std::initializer_list<UserCopIns> instructions) {
    List list;
    for (const UserCopIns& ins : instructions) {
        CHECK(list.push_back(ins));
    }
    return list;
}

CopperView base_view() {
    CopperView view{};
    view.rows = 200;
    view.shown_width = 320;
    view.across = 320;
    view.left = 0x81;
    view.delay = 0;
    view.modes = 0;
    view.bottom = 10000;
    view.laced = false;
    view.deep = false;
    view.fmt = PixFmt::Lut8;
    view.depth = 2;
    view.bytes_per_row = 40;
    view.fetched = 40;
    return view;
}

CopperView deep_view(PixFmt fmt, u32 width) {
    CopperView view = base_view();
    view.shown_width = width;
    view.across = width;
    view.deep = true;
    view.fmt = fmt;
    view.depth = pixel_bits(fmt);
    view.bytes_per_row = width * bytes_per_pixel(fmt);
    view.fetched = (width * bytes_per_pixel(fmt) + 15) & ~15u;
    if (view.fetched > view.bytes_per_row) {
        view.fetched = view.bytes_per_row;
    }
    return view;
}

u32 source_row(const CopperTable& table, u32 y, u32 plane, u32 bytes_per_row) {
    return copper_source(&table, y, plane, 0, bytes_per_row) / bytes_per_row;
}

constexpr u16 neg16(i32 value) { return static_cast<u16>(value); }

void a_colour_after_a_wait_takes_its_row_and_column() {
    CopperView view = base_view();
    CopperTable table;
    CHECK(compile_user_copper(make_list({{true, 5, 0}, {false, 0x180, 0xF00}}), view, table));
    CHECK_EQ(table.colours.size(), 1u);
    CHECK(table.colours[0] == (CopperColour{5, 0, false, rgb12(0xF00), 0}));
    CHECK(table.rows.empty());
    CHECK(table.sources.empty());
}

void a_mid_line_colour_scales_to_the_screen_width() {
    struct Case {
        u32 across;
        u16 x;
    };
    const Case cases[] = {{320, 75}, {640, 150}, {800, 187}, {1920, 450}};
    for (const Case& c : cases) {
        CopperView view = base_view();
        view.shown_width = c.across;
        view.across = c.across;
        CopperTable table;
        CHECK(compile_user_copper(make_list({{true, 5, 100}, {false, 0x180, 0xF00}}), view,
                                  table));
        CHECK_EQ(table.colours.size(), 1u);
        CHECK_EQ(table.colours[0].row, 5u);
        CHECK_EQ(table.colours[0].x, c.x);
    }
}

void consecutive_colours_keep_their_columns() {
    CopperView view = base_view();
    CopperTable table;
    CHECK(compile_user_copper(make_list({{true, 5, 100},
                                         {false, 0x180, 0xF00},
                                         {false, 0x182, 0x0F0},
                                         {false, 0x184, 0x00F}}),
                              view, table));
    CHECK_EQ(table.colours.size(), 3u);
    CHECK_EQ(table.colours[0].x, 75u);
    CHECK_EQ(table.colours[1].x, 83u);
    CHECK_EQ(table.colours[2].x, 91u);
}

void colours_past_the_width_move_to_the_next_row_in_order() {
    CopperView view = base_view();
    CopperTable table;
    CHECK(compile_user_copper(make_list({{true, 5, 220},
                                         {false, 0x180, 0xF00},
                                         {false, 0x182, 0x0F0},
                                         {false, 0x184, 0x00F}}),
                              view, table));
    CHECK_EQ(table.colours.size(), 3u);
    CHECK(table.colours[0] == (CopperColour{5, 0, false, rgb12(0xF00), 315}));
    CHECK(table.colours[1] == (CopperColour{6, 1, false, rgb12(0x0F0), 0}));
    CHECK(table.colours[2] == (CopperColour{6, 2, false, rgb12(0x00F), 0}));
}

void a_wait_past_the_last_clock_starts_the_next_row() {
    CopperView view = base_view();
    CopperTable table;
    CHECK(compile_user_copper(make_list({{true, 5, 254}, {false, 0x180, 0xF00}}), view,
                              table));
    CHECK_EQ(table.colours.size(), 1u);
    CHECK(table.colours[0] == (CopperColour{6, 0, false, rgb12(0xF00), 0}));
}

void laced_waits_cover_lines_of_two_rows() {
    CopperView view = base_view();
    view.laced = true;
    view.rows = 40;
    CopperTable table;
    CHECK(compile_user_copper(make_list({{true, 10, 0},
                                         {false, 0x180, 0xF00},
                                         {true, 11, 0},
                                         {false, 0x182, 0x0F0},
                                         {true, 12, 0},
                                         {false, 0x184, 0x00F}}),
                              view, table));
    CHECK_EQ(table.lace, 2u);
    CHECK_EQ(table.colours.size(), 3u);
    CHECK_EQ(table.colours[0].row, 10u);
    CHECK_EQ(table.colours[1].row, 12u);
    CHECK_EQ(table.colours[2].row, 12u);
}

void a_laced_wait_for_a_passed_row_stays_on_its_line() {
    CopperView view = base_view();
    view.laced = true;
    view.rows = 40;
    CopperTable table;
    CHECK(compile_user_copper(make_list({{true, 20, 0},
                                         {false, 0x180, 0xF00},
                                         {true, 3, 0},
                                         {false, 0x182, 0x0F0}}),
                              view, table));
    CHECK_EQ(table.colours.size(), 2u);
    CHECK_EQ(table.colours[0].row, 20u);
    CHECK_EQ(table.colours[1].row, 20u);
}

void lines_above_the_top_are_dropped_and_minus_two_lands_on_row_zero() {
    CopperView view = base_view();
    view.rows = 4;
    CopperTable table;
    CHECK(compile_user_copper(make_list({{false, 0x180, 0x00F},
                                         {false, 0x106, 0x2000},
                                         {true, neg16(-3), 0},
                                         {false, 0x180, 0x0F0},
                                         {true, neg16(-2), 0},
                                         {false, 0x180, 0xF00}}),
                              view, table));
    CHECK_EQ(table.colours.size(), 1u);
    CHECK(table.colours[0] == (CopperColour{0, 0, false, rgb12(0xF00), 0}));

    CopperTable bank;
    CHECK(compile_user_copper(make_list({{true, neg16(-2), 0},
                                         {false, 0x106, 0x2000},
                                         {false, 0x180, 0xF00}}),
                              view, bank));
    CHECK_EQ(bank.colours.size(), 1u);
    CHECK_EQ(bank.colours[0].pen, 32u);
}

void a_clip_ends_the_list_at_its_row() {
    CopperView clipped = base_view();
    clipped.bottom = 50;
    CopperTable table;
    CHECK(compile_user_copper(
        make_list({{true, 49, 0}, {false, 0x180, 0xF00}, {true, 50, 0}, {false, 0x182, 0x0F0}}),
        clipped, table));
    CHECK_EQ(table.colours.size(), 1u);
    CHECK_EQ(table.colours[0].row, 49u);

    CopperView open = base_view();
    CopperTable second;
    CHECK(compile_user_copper(
        make_list({{true, 5, 0},
                   {false, 0x180, 0xF00},
                   {true, 10000, 0},
                   {false, 0x182, 0x0F0}}),
        open, second));
    CHECK_EQ(second.colours.size(), 1u);
    CHECK_EQ(second.colours[0].row, 5u);
}

void bplcon1_shifts_the_playfields() {
    const u32 acrosses[] = {320, 640, 800, 1920};
    const u16 shifts[] = {8, 16, 20, 48};
    for (u32 i = 0; i < 4; ++i) {
        CopperView view = base_view();
        view.rows = 8;
        view.shown_width = acrosses[i];
        view.across = acrosses[i];
        CopperTable table;
        CHECK(compile_user_copper(make_list({{true, 0, 0}, {false, 0x102, 0x0088}}), view,
                                  table));
        CHECK_EQ(table.rows.size(), 8u);
        const CopperRow row = copper_row(table, 0);
        CHECK_EQ(row.shift[0], shifts[i]);
        CHECK_EQ(row.shift[1], shifts[i]);
        CHECK_EQ(copper_row(table, 7).shift[0], shifts[i]);
    }
}

void bplcon1_moves_only_one_playfield() {
    CopperView view = base_view();
    view.rows = 4;
    CopperTable table;
    CHECK(compile_user_copper(make_list({{true, 0, 0}, {false, 0x102, 0x0008}}), view, table));
    const CopperRow row = copper_row(table, 0);
    CHECK_EQ(row.shift[0], 8u);
    CHECK_EQ(row.shift[1], 0u);
}

void chunky_modulo_repeats_skips_and_goes_back() {
    struct Case {
        i32 modulo;
        u32 source_at_eleven;
    };
    const Case cases[] = {{-40, 10}, {-320, 10}, {40, 12}, {320, 12}, {-80, 9}, {-640, 9}};
    for (const Case& c : cases) {
        CopperView view = deep_view(PixFmt::Lut8, 320);
        view.rows = 20;
        CopperTable table;
        CHECK(compile_user_copper(
            make_list({{true, 10, 0}, {false, 0x108, neg16(c.modulo)}}), view, table));
        CHECK_EQ(source_row(table, 10, 0, view.bytes_per_row), 10u);
        CHECK_EQ(source_row(table, 11, 0, view.bytes_per_row), c.source_at_eleven);
    }
}

void chunky_modulo_matches_rows_at_other_widths() {
    struct Case {
        PixFmt fmt;
        u16 first;
        u16 second;
    };
    const Case cases[] = {{PixFmt::Lut8, neg16(-100), neg16(-800)},
                          {PixFmt::Rgb16, neg16(-100), neg16(-1600)},
                          {PixFmt::Argb32, neg16(-100), neg16(-3200)}};
    for (const Case& c : cases) {
        for (const u16 modulo : {c.first, c.second}) {
            CopperView view = deep_view(c.fmt, 800);
            view.rows = 20;
            CopperTable table;
            CHECK(compile_user_copper(make_list({{true, 10, 0}, {false, 0x108, modulo}}), view,
                                      table));
            CHECK_EQ(source_row(table, 10, 0, view.bytes_per_row), 10u);
            CHECK_EQ(source_row(table, 11, 0, view.bytes_per_row), 10u);
        }
    }
}

void a_wide_bitmap_keeps_its_rows_plain() {
    for (const u16 modulo : {static_cast<u16>(40), static_cast<u16>(320)}) {
        CopperView view = deep_view(PixFmt::Lut8, 640);
        view.shown_width = 320;
        view.across = 320;
        view.fetched = 320;
        view.rows = 20;
        CopperTable table;
        CHECK(compile_user_copper(make_list({{true, 10, 0}, {false, 0x108, modulo}}), view,
                                  table));
        CHECK_EQ(source_row(table, 10, 0, view.bytes_per_row), 10u);
        CHECK_EQ(source_row(table, 11, 0, view.bytes_per_row), 11u);
        CHECK_EQ(source_row(table, 12, 0, view.bytes_per_row), 12u);
    }
}

void planar_modulo_moves_even_planes_only() {
    CopperView view = base_view();
    view.rows = 20;
    view.depth = 4;
    CopperTable table;
    CHECK(compile_user_copper(
        make_list({{true, 10, 0}, {false, 0x108, neg16(-40)}}), view, table));
    CHECK_EQ(table.planes, 4u);
    for (u32 plane = 0; plane < 4; ++plane) {
        const u32 expected = (plane & 1u) == 0 ? 10u : 11u;
        CHECK_EQ(source_row(table, 11, plane, view.bytes_per_row), expected);
    }
}

void a_laced_planar_screen_repeats_its_row_pairs() {
    CopperView view = base_view();
    view.laced = true;
    view.depth = 1;
    view.rows = 40;
    view.shown_width = 640;
    view.across = 640;
    view.bytes_per_row = 80;
    view.fetched = 80;
    CopperTable table;
    CHECK(compile_user_copper(
        make_list({{true, 20, 0}, {false, 0x108, neg16(-80)}}), view, table));
    CHECK_EQ(table.lace, 2u);
    CHECK_EQ(table.planes, 1u);
    CHECK_EQ(source_row(table, 20, 0, 80), 20u);
    CHECK_EQ(source_row(table, 21, 0, 80), 21u);
    CHECK_EQ(source_row(table, 22, 0, 80), 20u);
    CHECK_EQ(source_row(table, 23, 0, 80), 21u);
}

void a_pointer_before_the_left_edge_counts_for_its_row() {
    CopperView view = base_view();
    view.rows = 8;
    view.depth = 1;
    view.bytes_per_row = 16;
    view.fetched = 16;
    CopperTable table;
    CHECK(compile_user_copper(make_list({{true, 0, 0}, {false, 0x0E0, 0x0020}}), view,
                              table));
    CHECK_EQ(table.sources.size(), 8u);
    CHECK(table.sources[0] == (CopperSource{0x00200000u, true}));
}

void a_pointer_after_the_left_edge_counts_for_the_next_row() {
    CopperView view = base_view();
    view.rows = 8;
    view.depth = 1;
    view.bytes_per_row = 16;
    view.fetched = 16;
    CopperTable table;
    CHECK(compile_user_copper(make_list({{true, 0, 100}, {false, 0x0E0, 0x0020}}), view,
                              table));
    CHECK_EQ(table.sources.size(), 8u);
    CHECK(table.sources[0] == (CopperSource{0u, false}));
    CHECK(table.sources[1] == (CopperSource{0x00200010u, true}));
}

void a_low_pointer_write_keeps_the_high_half() {
    CopperView view = base_view();
    view.rows = 8;
    view.depth = 1;
    view.bytes_per_row = 0x100;
    view.fetched = 0x100;
    view.planes[0] = 0x12340000;
    CopperTable table;
    CHECK(compile_user_copper(make_list({{true, 5, 0}, {false, 0x0E2, 0x2345}}), view,
                              table));
    CHECK_EQ(table.sources.size(), 8u);
    CHECK(table.sources[5] == (CopperSource{0x12342345u, true}));
}

void bplcon0_sets_the_planes_that_show() {
    CopperView view = base_view();
    view.rows = 4;
    CopperTable zero;
    CHECK(compile_user_copper(make_list({{true, 0, 0}, {false, 0x100, 0x0000}}), view,
                              zero));
    CHECK_EQ(zero.rows.size(), 4u);
    CHECK_EQ(copper_row(zero, 0).planes, 0u);
    CHECK(!zero.beyond);

    CopperTable two;
    CHECK(compile_user_copper(make_list({{true, 0, 0}, {false, 0x100, 0x2000}}), view, two));
    CHECK_EQ(copper_row(two, 0).planes, 3u);
    CHECK(!two.beyond);
}

void bplcon0_mode_bits_other_than_the_screens_go_beyond() {
    CopperView matching = base_view();
    matching.rows = 4;
    matching.modes = 0x0800;
    CopperTable same;
    CHECK(compile_user_copper(
        make_list({{true, 0, 0}, {false, 0x100, 0x2800}}), matching, same));
    CHECK(!same.beyond);
    CHECK_EQ(copper_row(same, 0).planes, 3u);

    CopperView plain = base_view();
    plain.rows = 4;
    CopperTable other;
    CHECK(compile_user_copper(
        make_list({{true, 0, 0}, {false, 0x100, 0x2800}}), plain, other));
    CHECK(other.beyond);
    CHECK(other.rows.empty());
}

void other_registers_go_beyond_on_planar_screens_only() {
    CopperView planar = base_view();
    planar.rows = 4;
    CopperTable p;
    CHECK(compile_user_copper(make_list({{true, 0, 0}, {false, 0x120, 0x1234}}), planar, p));
    CHECK(p.beyond);
    CHECK(p.rows.empty());
    CHECK(p.sources.empty());

    CopperView deep = deep_view(PixFmt::Lut8, 320);
    deep.rows = 4;
    CopperTable d;
    CHECK(compile_user_copper(make_list({{true, 0, 0}, {false, 0x120, 0x1234}}), deep, d));
    CHECK(!d.beyond);
    CHECK(d.rows.empty());
    CHECK(d.sources.empty());
}

void bplcon3_chooses_the_bank_and_low_half_without_rows() {
    CopperView view = base_view();
    view.rows = 4;
    CopperTable table;
    CHECK(compile_user_copper(
        make_list({{true, 0, 0},
                   {false, 0x106, 0x2000 | CustomChips::kLoct},
                   {false, 0x180, 0x0123}}),
        view, table));
    CHECK_EQ(table.colours.size(), 1u);
    CHECK(table.colours[0] == (CopperColour{0, 32, true, rgb12_low(0x0123), 0}));
    CHECK(table.rows.empty());
    CHECK(table.sources.empty());
}

void helpers_treat_unknown_rows_and_planes_as_plain() {
    const CopperRow plain{{0, 0}, 0xFF, 0};
    CopperTable table;
    CHECK(copper_row(table, 7) == plain);
    CHECK_EQ(copper_source(nullptr, 3, 0, 0x1000, 40), 0x1000u + 120u);

    CHECK(table.rows.push_back(CopperRow{{1, 2}, 0x03, 0x04}));
    CHECK(copper_row(table, 0) == (CopperRow{{1, 2}, 0x03, 0x04}));
    CHECK(copper_row(table, 1) == plain);

    CopperTable laced;
    laced.lace = 2;
    CHECK(laced.rows.push_back(CopperRow{{5, 6}, 0x07, 0x08}));
    CHECK(copper_row(laced, 1) == (CopperRow{{5, 6}, 0x07, 0x08}));

    CopperTable sources;
    sources.planes = 2;
    CHECK(sources.sources.push_back(CopperSource{0x1234, false}));
    CHECK(sources.sources.push_back(CopperSource{0x5678, true}));
    CHECK_EQ(copper_source(&sources, 0, 0, 0x1000, 40), 0x2234u);
    CHECK_EQ(copper_source(&sources, 0, 1, 0x1000, 40), 0x5678u);
    CHECK_EQ(copper_source(&sources, 0, 2, 0x1000, 40), 0x1000u);
    CHECK_EQ(copper_source(&sources, 1, 0, 0x1000, 40), 0x1000u + 40u);
}

void copper_row_shows_finds_sources_over_the_rows() {
    const u32 base[2] = {0x1000, 0x2000};
    CopperTable below;
    below.planes = 1;
    CHECK(below.sources.push_back(CopperSource{0xFFFFFFF8u, false}));
    CHECK(!copper_row_shows(below, 0, base, 1, 16, 8, 0, 0));
    CHECK(copper_row_shows(below, 0, base, 1, 16, 16, 0, 0));
    CHECK(copper_row_shows(below, 0, base, 1, 16, 16, 0, 1));
    CHECK(!copper_row_shows(below, 0, base, 1, 16, 16, 1, 1));

    CopperTable absolute;
    absolute.planes = 1;
    CHECK(absolute.sources.push_back(CopperSource{0x0FF8u, true}));
    CHECK(!copper_row_shows(absolute, 0, base, 1, 16, 8, 0, 0));
    CHECK(copper_row_shows(absolute, 0, base, 1, 16, 16, 0, 0));

    CopperTable spanning;
    spanning.planes = 1;
    CHECK(spanning.sources.push_back(CopperSource{8u, false}));
    CHECK(copper_row_shows(spanning, 0, base, 1, 16, 16, 0, 0));
    CHECK(copper_row_shows(spanning, 0, base, 1, 16, 16, 1, 1));
    CHECK(!copper_row_shows(spanning, 0, base, 1, 16, 16, 2, 2));
    CHECK(copper_row_shows(spanning, 0, base, 1, 16, 16, 0, 1));

    CopperTable multi;
    multi.planes = 2;
    CHECK(multi.sources.push_back(CopperSource{0u, false}));
    CHECK(multi.sources.push_back(CopperSource{20u, false}));
    CHECK(!copper_row_shows(multi, 0, base, 1, 16, 8, 1, 1));
    CHECK(copper_row_shows(multi, 0, base, 2, 16, 8, 1, 1));
    CHECK(!copper_row_shows(multi, 0, base, 2, 16, 8, 2, 2));

    // Plane 0 shows row 1 of plane 1.
    CopperTable crossed;
    crossed.planes = 2;
    CHECK(crossed.sources.push_back(CopperSource{0x2010u, true}));
    CHECK(crossed.sources.push_back(CopperSource{0u, false}));
    CHECK(copper_row_shows(crossed, 0, base, 2, 16, 16, 1, 1));
    CHECK(!copper_row_shows(crossed, 0, base, 2, 16, 16, 2, 2));
}

void copper_rows_due_marks_changed_rows() {
    u32 palette[256]{};
    palette[1] = 0x112233;
    CopperTable empty;
    NothrowArray<u8> due;
    CHECK(copper_rows_due(empty, empty, PixFmt::Lut8, palette, 4, due));
    CHECK_EQ(due.size(), 4u);
    for (u32 y = 0; y < 4; ++y) {
        CHECK_EQ(due[y], 0u);
    }
    CopperTable laced;
    laced.lace = 2;
    CHECK(copper_rows_due(empty, laced, PixFmt::Lut8, palette, 4, due));
    for (u32 y = 0; y < 4; ++y) {
        CHECK_EQ(due[y], 1u);
    }
    CopperTable more_planes;
    more_planes.planes = 2;
    CHECK(copper_rows_due(empty, more_planes, PixFmt::Lut8, palette, 4, due));
    for (u32 y = 0; y < 4; ++y) {
        CHECK_EQ(due[y], 1u);
    }

    CopperTable before;
    CopperTable now;
    const CopperColour blue{2, 1, false, 0x0000FF};
    const CopperColour green{2, 1, false, 0x00FF00};
    CHECK(before.colours.push_back(blue));
    CHECK(now.colours.push_back(green));
    CHECK(copper_rows_due(before, now, PixFmt::Lut8, palette, 4, due));
    CHECK_EQ(due[0], 0u);
    CHECK_EQ(due[1], 0u);
    CHECK_EQ(due[2], 1u);
    CHECK_EQ(due[3], 1u);

    CopperTable before_same;
    CopperTable now_same;
    const CopperColour red_early{1, 1, false, 0xFF0000};
    const CopperColour green_early{1, 1, false, 0x00FF00};
    const CopperColour blue_late{3, 1, false, 0x0000FF};
    CHECK(before_same.colours.push_back(red_early));
    CHECK(before_same.colours.push_back(blue_late));
    CHECK(now_same.colours.push_back(green_early));
    CHECK(now_same.colours.push_back(blue_late));
    CHECK(copper_rows_due(before_same, now_same, PixFmt::Lut8, palette, 4, due));
    CHECK_EQ(due[0], 0u);
    CHECK_EQ(due[1], 1u);
    CHECK_EQ(due[2], 1u);
    CHECK_EQ(due[3], 0u);

    CopperTable before_mid;
    CopperTable now_mid;
    const CopperColour mid_red{2, 1, false, 0xFF0000, 5};
    const CopperColour mid_green{2, 1, false, 0x00FF00, 5};
    const CopperColour reset{3, 1, false, 0x0000FF};
    CHECK(before_mid.colours.push_back(mid_red));
    CHECK(before_mid.colours.push_back(reset));
    CHECK(now_mid.colours.push_back(mid_green));
    CHECK(now_mid.colours.push_back(reset));
    CHECK(copper_rows_due(before_mid, now_mid, PixFmt::Lut8, palette, 4, due));
    CHECK_EQ(due[0], 0u);
    CHECK_EQ(due[1], 0u);
    CHECK_EQ(due[2], 1u);
    CHECK_EQ(due[3], 0u);

    const CopperRow plain{CopperRow{{0, 0}, 0xFF, 0}};
    CopperTable before_shift;
    CopperTable now_shift;
    CHECK(before_shift.rows.resize(4, plain));
    CHECK(now_shift.rows.resize(4, plain));
    now_shift.rows[1].shift[0] = 8;
    CHECK(copper_rows_due(before_shift, now_shift, PixFmt::Lut8, palette, 4, due));
    CHECK_EQ(due[0], 0u);
    CHECK_EQ(due[1], 1u);
    CHECK_EQ(due[2], 0u);
    CHECK_EQ(due[3], 0u);

    CopperTable before_source;
    CopperTable now_source;
    for (u32 y = 0; y < 4; ++y) {
        CHECK(before_source.sources.push_back(CopperSource{y * 16, false}));
        CHECK(now_source.sources.push_back(CopperSource{(y == 1 ? 64u : y * 16), false}));
    }
    CHECK(copper_rows_due(before_source, now_source, PixFmt::Lut8, palette, 4, due));
    CHECK_EQ(due[0], 0u);
    CHECK_EQ(due[1], 1u);
    CHECK_EQ(due[2], 0u);
    CHECK_EQ(due[3], 0u);

    CopperTable before_absolute;
    CopperTable now_absolute;
    for (u32 y = 0; y < 4; ++y) {
        const CopperSource source{y == 1 ? 0x2000u : y * 16, y == 1};
        CHECK(before_absolute.sources.push_back(source));
        CHECK(now_absolute.sources.push_back(source));
    }
    CHECK(copper_rows_due(before_absolute, now_absolute, PixFmt::Lut8, palette, 4, due));
    CHECK_EQ(due[0], 0u);
    CHECK_EQ(due[1], 1u);
    CHECK_EQ(due[2], 0u);
    CHECK_EQ(due[3], 0u);

    palette[1] = 0x123456;
    const u32 low_rgb = rgb12_low(0x0ABC);
    const CopperColour low{2, 1, true, low_rgb};
    const CopperColour full{2, 1, false, (0x123456u & 0xF0F0F0u) | low_rgb};
    CopperTable before_low;
    CopperTable now_low;
    CHECK(before_low.colours.push_back(low));
    CHECK(now_low.colours.push_back(full));
    CHECK(copper_rows_due(before_low, now_low, PixFmt::Lut8, palette, 4, due));
    for (u32 y = 0; y < 4; ++y) {
        CHECK_EQ(due[y], 0u);
    }
    CopperTable other_low;
    const CopperColour black{2, 1, false, 0x000000};
    CHECK(other_low.colours.push_back(black));
    CHECK(copper_rows_due(before_low, other_low, PixFmt::Lut8, palette, 4, due));
    CHECK_EQ(due[0], 0u);
    CHECK_EQ(due[1], 0u);
    CHECK_EQ(due[2], 1u);
    CHECK_EQ(due[3], 1u);
}

void true_colour_rows_are_due_for_the_colour_moved_last() {
    u32 palette[256];
    for (u32 pen = 0; pen < 256; ++pen) {
        palette[pen] = pen * 0x010101;
    }
    palette[1] = 0x405060;
    palette[2] = 0x405060;
    const CopperColour red{1, 1, false, 0xFF0000};
    const CopperColour as_it_was{1, 2, false, 0x405060};
    CopperTable before;
    CopperTable now;
    CHECK(before.colours.push_back(red));
    CHECK(now.colours.push_back(red));
    CHECK(now.colours.push_back(as_it_was));
    NothrowArray<u8> due;
    CHECK(copper_rows_due(before, now, PixFmt::Argb32, palette, 2, due));
    CHECK_EQ(due[0], 0u);
    CHECK_EQ(due[1], 1u);
    CHECK(copper_rows_due(now, before, PixFmt::Rgb16, palette, 2, due));
    CHECK_EQ(due[0], 0u);
    CHECK_EQ(due[1], 1u);
    CHECK(copper_rows_due(before, now, PixFmt::Lut8, palette, 2, due));
    CHECK_EQ(due[1], 0u);

    // Pen 1 or 2, the pixels show the same.
    CopperTable other_pen;
    CHECK(other_pen.colours.push_back(CopperColour{1, 2, false, 0xFF0000}));
    CHECK(copper_rows_due(before, other_pen, PixFmt::Argb32, palette, 2, due));
    CHECK_EQ(due[1], 0u);
    CHECK(copper_rows_due(before, other_pen, PixFmt::Lut8, palette, 2, due));
    CHECK_EQ(due[1], 1u);

    // Colour 0 also shows where no pixel lies, whatever else has its colour.
    palette[3] = palette[0];
    CopperTable both;
    CopperTable only_three;
    CHECK(both.colours.push_back(CopperColour{0, 0, false, 0x00FF00}));
    CHECK(both.colours.push_back(CopperColour{0, 3, false, 0x0000FF}));
    CHECK(only_three.colours.push_back(CopperColour{0, 3, false, 0x0000FF}));
    CHECK(copper_rows_due(both, only_three, PixFmt::Argb32, palette, 2, due));
    CHECK_EQ(due[0], 1u);
}

void colours_below_the_screen_are_left_out() {
    for (const bool laced : {false, true}) {
        CopperView view = base_view();
        view.rows = laced ? 201 : 200;
        view.laced = laced;
        List list;
        const u16 last = laced ? 200 : 199;
        CHECK(list.push_back(UserCopIns{true, last, 0}));
        for (u32 i = 0; i < 200; ++i) {
            CHECK(list.push_back(UserCopIns{false, 0x180, 0xF00}));
        }
        CopperTable table;
        CHECK(compile_user_copper(list, view, table));
        CHECK(!table.colours.empty());
        CHECK(table.colours.size() < 200);
        for (u32 i = 0; i < table.colours.size(); ++i) {
            CHECK_EQ(table.colours[i].row, last);
        }
    }
}

void compiling_without_memory_fails_cleanly() {
    CopperView view = deep_view(PixFmt::Lut8, 320);
    view.rows = 20;
    const List list = make_list({{true, 10, 0},
                                 {false, 0x180, 0xF00},
                                 {false, 0x102, 0x0088},
                                 {false, 0x108, neg16(-40)}});
    for (u32 allowed = 0; allowed < 5; ++allowed) {
        CopperTable out;
        bool ok = true;
        {
            const FailingMemory none(allowed);
            ok = compile_user_copper(list, view, out);
        }
        CHECK(!ok);
        CHECK(out.colours.empty());
        CHECK(out.rows.empty());
        CHECK(out.sources.empty());
        CHECK_EQ(out.planes, 1u);
        CHECK(!out.beyond);
    }
    CopperTable out;
    CHECK(compile_user_copper(list, view, out));
    CHECK_EQ(out.colours.size(), 1u);
    CHECK_EQ(out.rows.size(), 20u);
    CHECK_EQ(out.sources.size(), 20u);
}

}

int main() {
    a_colour_after_a_wait_takes_its_row_and_column();
    a_mid_line_colour_scales_to_the_screen_width();
    consecutive_colours_keep_their_columns();
    colours_past_the_width_move_to_the_next_row_in_order();
    a_wait_past_the_last_clock_starts_the_next_row();
    laced_waits_cover_lines_of_two_rows();
    a_laced_wait_for_a_passed_row_stays_on_its_line();
    lines_above_the_top_are_dropped_and_minus_two_lands_on_row_zero();
    a_clip_ends_the_list_at_its_row();
    bplcon1_shifts_the_playfields();
    bplcon1_moves_only_one_playfield();
    chunky_modulo_repeats_skips_and_goes_back();
    chunky_modulo_matches_rows_at_other_widths();
    a_wide_bitmap_keeps_its_rows_plain();
    planar_modulo_moves_even_planes_only();
    a_laced_planar_screen_repeats_its_row_pairs();
    a_pointer_before_the_left_edge_counts_for_its_row();
    a_pointer_after_the_left_edge_counts_for_the_next_row();
    a_low_pointer_write_keeps_the_high_half();
    bplcon0_sets_the_planes_that_show();
    bplcon0_mode_bits_other_than_the_screens_go_beyond();
    other_registers_go_beyond_on_planar_screens_only();
    bplcon3_chooses_the_bank_and_low_half_without_rows();
    helpers_treat_unknown_rows_and_planes_as_plain();
    copper_row_shows_finds_sources_over_the_rows();
    copper_rows_due_marks_changed_rows();
    true_colour_rows_are_due_for_the_colour_moved_last();
    colours_below_the_screen_are_left_out();
    compiling_without_memory_fails_cleanly();
    return check::finish("test_user_copper");
}
