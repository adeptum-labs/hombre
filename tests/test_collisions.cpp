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

#include <initializer_list>
#include <memory>
#include <vector>

#include "hardware/amiga_hardware.hpp"
#include "hardware/collisions.hpp"
#include "hardware/copper.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

// CLXCON's bits.
constexpr u16 kEnsp1 = 0x1000;
constexpr u16 kEnsp3 = 0x2000;
constexpr u16 kEnsp5 = 0x4000;
constexpr u16 kEnsp7 = 0x8000;
constexpr u16 kEnbp1 = 0x0040;
constexpr u16 kEnbp2 = 0x0080;
constexpr u16 kEnbp3 = 0x0100;
constexpr u16 kMvbp1 = 0x0001;
constexpr u16 kMvbp2 = 0x0002;
// A CLXCON whose odd planes match nowhere: plane 1 must be 1, and the line's
// plane 1 is all 0 unless a test sets it. Only the sprite pairs collide.
constexpr u16 kNoPlayfield = kEnbp1 | kMvbp1 | kEnbp2 | kMvbp2;
// CLXDAT's bits.
constexpr u16 kPlanes = 0x0001;
constexpr u16 kAllPlayfield = 0x01FF;

constexpr u16 odd_planes_and(u32 group) {
    return static_cast<u16>(0x0002u << group);
}

constexpr u16 even_planes_and(u32 group) {
    return static_cast<u16>(0x0020u << group);
}

// A low resolution line of planes planes as DDFSTRT 0x38 and DDFSTOP 0xD0
// fetch it, in the normal window: 20 words each, the first pixel at low
// resolution position 0x81, all of them 0.
BitplaneLine lores_line(u32 planes = 1) {
    BitplaneLine line{};
    line.planes = static_cast<u8>(planes);
    line.words = 20;
    line.first = 0x81;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    return line;
}

// The same in high resolution, DDFSTRT 0x3C to 0xD4: 40 words.
BitplaneLine hires_line(u32 planes = 1) {
    BitplaneLine line = lores_line(planes);
    line.words = 40;
    line.hires = true;
    return line;
}

void add_sprite(SpriteLine& line, u32 sprite, u32 hstart, u16 data_a, u16 data_b = 0,
                bool attached = false) {
    line.starts[line.count++] =
        SpriteStart{static_cast<u16>(hstart), data_a, data_b, static_cast<u8>(sprite),
                    static_cast<u8>(attached ? 1 : 0)};
}

SpriteLine sprites_at(std::initializer_list<std::pair<u32, u32>> placed) {
    SpriteLine line{};
    for (const auto& [sprite, hstart] : placed) {
        add_sprite(line, sprite, hstart, 0xFFFF);
    }
    return line;
}

void sprite_groups_collide_in_pairs() {
    const BitplaneLine planes = lores_line();
    // The groups of each CLXDAT bit from 9 on.
    const u32 pairs[6][2] = {{0, 1}, {0, 2}, {0, 3}, {1, 2}, {1, 3}, {2, 3}};
    for (u32 i = 0; i < 6; ++i) {
        const u32 a = pairs[i][0] * 2;
        const u32 b = pairs[i][1] * 2;
        CHECK_EQ(line_collisions(planes, sprites_at({{a, 0x90}, {b, 0x9F}}), kNoPlayfield),
                 static_cast<u16>(0x0200u << i));
        // Side by side, sixteen pixels apart: no pixel is shared.
        CHECK_EQ(line_collisions(planes, sprites_at({{a, 0x90}, {b, 0xA0}}), kNoPlayfield), 0u);
    }
    // A pixel of value 2, its B bit alone, counts as much as any other.
    SpriteLine line{};
    add_sprite(line, 0, 0x90, 0x0000, 0x0001);
    add_sprite(line, 2, 0x9F, 0x8000, 0x0000);
    CHECK_EQ(line_collisions(planes, line, kNoPlayfield), 0x0200u);
    // Two sprites of one group never collide with each other.
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x90}, {1, 0x90}}), kNoPlayfield | kEnsp1),
             0u);
}

void odd_sprites_count_only_when_clxcon_enables_them() {
    const BitplaneLine planes = lores_line();
    const SpriteLine one_and_two = sprites_at({{1, 0x90}, {2, 0x90}});
    CHECK_EQ(line_collisions(planes, one_and_two, kNoPlayfield), 0u);
    CHECK_EQ(line_collisions(planes, one_and_two, kNoPlayfield | kEnsp1), 0x0200u);
    // Each enable bit takes its own sprite: 3 with ENSP3, 5 with ENSP5, 7
    // with ENSP7.
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x90}, {3, 0x90}}), kNoPlayfield | kEnsp1),
             0u);
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x90}, {3, 0x90}}), kNoPlayfield | kEnsp3),
             0x0200u);
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x90}, {5, 0x90}}), kNoPlayfield | kEnsp5),
             0x0400u);
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x90}, {7, 0x90}}), kNoPlayfield | kEnsp7),
             0x0800u);
    // Attached or not makes no difference.
    SpriteLine attached{};
    add_sprite(attached, 0, 0x90, 0x0000, 0x0000);
    add_sprite(attached, 1, 0x90, 0xFFFF, 0x0000, true);
    add_sprite(attached, 2, 0x90, 0xFFFF, 0x0000);
    CHECK_EQ(line_collisions(planes, attached, kNoPlayfield), 0u);
    CHECK_EQ(line_collisions(planes, attached, kNoPlayfield | kEnsp1), 0x0200u);
}

void sprites_collide_with_the_planes_that_match() {
    BitplaneLine planes = lores_line(2);
    // Plane 1 set over the first sixteen pixels, 0x81 to 0x90.
    planes.data[0][0] = 0xFFFF;
    // Plane 1 must be 1; the even planes, none enabled, match everywhere,
    // and the odd ones meet them over plane 1's pixels.
    const u16 plane1 = kEnbp1 | kMvbp1;
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x80}}), plane1),
             kPlanes | odd_planes_and(0) | even_planes_and(0));
    CHECK_EQ(line_collisions(planes, sprites_at({{6, 0x8F}}), plane1),
             kPlanes | odd_planes_and(3) | even_planes_and(3));
    // Past plane 1's pixels the odd planes match no more.
    CHECK_EQ(line_collisions(planes, sprites_at({{2, 0x90}}), plane1),
             kPlanes | even_planes_and(1));
    // Plane 1 must be 0: the sprite meets it only where it is.
    const u16 plane1_clear = kEnbp1;
    CHECK_EQ(line_collisions(planes, sprites_at({{4, 0x80}}), plane1_clear),
             kPlanes | even_planes_and(2));
    CHECK_EQ(line_collisions(planes, sprites_at({{4, 0x90}}), plane1_clear),
             kPlanes | odd_planes_and(2) | even_planes_and(2));
    // The same for plane 2 and the even planes.
    BitplaneLine even = lores_line(2);
    even.data[1][1] = 0x00F0;
    const u16 plane2 = kEnbp2 | kMvbp2;
    CHECK_EQ(line_collisions(even, sprites_at({{2, 0x95}}), plane2),
             kPlanes | odd_planes_and(1) | even_planes_and(1));
    CHECK_EQ(line_collisions(even, sprites_at({{2, 0xA0}}), plane2),
             kPlanes | odd_planes_and(1));
}

void a_plane_the_line_does_not_fetch_is_zero() {
    const BitplaneLine planes = lores_line(1);
    // Plane 3 is not fetched: it matches 0 everywhere and 1 nowhere.
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x90}}), kEnbp3),
             kPlanes | odd_planes_and(0) | even_planes_and(0));
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x90}}), kEnbp3 | 0x0004),
             even_planes_and(0));
}

void the_odd_planes_collide_with_the_even_ones() {
    BitplaneLine planes = lores_line(2);
    planes.data[0][0] = 0xFF00;
    planes.data[1][0] = 0x00FF;
    const u16 both = kEnbp1 | kMvbp1 | kEnbp2 | kMvbp2;
    CHECK_EQ(line_collisions(planes, SpriteLine{}, both), 0u);
    planes.data[1][3] = 0x0100;
    planes.data[0][3] = 0x0100;
    CHECK_EQ(line_collisions(planes, SpriteLine{}, both), kPlanes);
    // One set enabled, the other always matching.
    CHECK_EQ(line_collisions(lores_line(2), SpriteLine{}, kEnbp1), kPlanes);
}

void with_no_plane_enabled_every_playfield_bit_is_set() {
    CHECK_EQ(line_collisions(lores_line(), SpriteLine{}, 0), kAllPlayfield);
    // A match value without its enable bit counts for nothing.
    CHECK_EQ(line_collisions(lores_line(), SpriteLine{}, kMvbp1 | kMvbp2), kAllPlayfield);
    CHECK_EQ(line_collisions(lores_line(), sprites_at({{0, 0x90}, {4, 0x90}}), 0),
             kAllPlayfield | 0x0400u);
}

void dual_playfields_collide_as_single_ones() {
    BitplaneLine planes = lores_line(4);
    planes.data[0][0] = 0xFFFF;
    planes.data[3][1] = 0xFFFF;
    const u16 clxcon = kEnbp1 | kMvbp1 | kEnbp2 | 0x0200 | 0x0008;
    const SpriteLine sprites = sprites_at({{0, 0x80}, {2, 0x90}});
    const u16 single = line_collisions(planes, sprites, clxcon);
    planes.dual = true;
    planes.pf2pri = true;
    CHECK_EQ(line_collisions(planes, sprites, clxcon), single);
    CHECK_EQ(single, static_cast<u16>(odd_planes_and(0) | even_planes_and(1)));
}

void high_resolution_pixels_meet_half_a_sprite_pixel() {
    BitplaneLine planes = hires_line();
    // The sprite's first pixel, low resolution 0x81, covers high resolution
    // positions 0x102 and 0x103: the plane's first two pixels.
    planes.data[0][0] = 0x4000;
    SpriteLine sprite{};
    add_sprite(sprite, 0, 0x80, 0x8000);
    const u16 plane1 = kEnbp1 | kMvbp1;
    CHECK_EQ(line_collisions(planes, sprite, plane1),
             kPlanes | odd_planes_and(0) | even_planes_and(0));
    planes.data[0][0] = 0x2000;
    CHECK_EQ(line_collisions(planes, sprite, plane1), kPlanes | even_planes_and(0));
    // A delayed plane moves its pixels: BPLCON1's 1 is a low resolution
    // pixel, two high resolution ones.
    planes.delay[0] = 2;
    planes.data[0][0] = 0x8000;
    CHECK_EQ(line_collisions(planes, sprite, plane1), kPlanes | even_planes_and(0));
    planes.delay[0] = 0;
    CHECK_EQ(line_collisions(planes, sprite, plane1),
             kPlanes | odd_planes_and(0) | even_planes_and(0));
}

void low_resolution_delays_move_the_planes() {
    BitplaneLine planes = lores_line();
    planes.data[0][0] = 0x8000;
    SpriteLine sprite{};
    add_sprite(sprite, 0, 0x84, 0x8000);
    const u16 plane1 = kEnbp1 | kMvbp1;
    CHECK_EQ(line_collisions(planes, sprite, plane1), kPlanes | even_planes_and(0));
    planes.delay[0] = 8;
    CHECK_EQ(line_collisions(planes, sprite, plane1),
             kPlanes | odd_planes_and(0) | even_planes_and(0));
}

void a_later_start_cuts_the_one_before() {
    const BitplaneLine planes = lores_line();
    SpriteLine line{};
    add_sprite(line, 0, 0x80, 0xFFFF);
    // Rewritten four pixels on with nothing to show.
    add_sprite(line, 0, 0x84, 0x0000);
    add_sprite(line, 2, 0x88, 0x8000);
    CHECK_EQ(line_collisions(planes, line, kNoPlayfield), 0u);
    SpriteLine whole{};
    add_sprite(whole, 0, 0x80, 0xFFFF);
    add_sprite(whole, 2, 0x88, 0x8000);
    CHECK_EQ(line_collisions(planes, whole, kNoPlayfield), 0x0200u);
}

void nothing_collides_outside_the_window_or_before_the_data() {
    BitplaneLine planes = lores_line();
    const u16 plane1_clear = kEnbp1;
    const u16 both = static_cast<u16>(kPlanes | odd_planes_and(0) | even_planes_and(0) |
                                      odd_planes_and(1) | even_planes_and(1) | 0x0200u);
    // Left of the window, which starts at 0x81: the sprite shows from 0x51.
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x50}, {2, 0x50}}), plane1_clear), kPlanes);
    // Across its left edge.
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x78}, {2, 0x78}}), plane1_clear), both);
    // Right of it, from 0x1C1 on.
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x1C0}, {2, 0x1C0}}), plane1_clear),
             kPlanes);
    // Inside the window but before the first fetched pixel: no collision.
    planes.first = 0xD1;
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x90}, {2, 0x90}}), plane1_clear), kPlanes);
    // Past the fetched data the sprites still meet each other, but no
    // playfield.
    planes = lores_line();
    planes.words = 10;
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x140}, {2, 0x140}}), plane1_clear),
             kPlanes | 0x0200u);
    // A line without planes, inside the window or not, has none at all.
    planes.planes = 0;
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x90}, {2, 0x90}}), 0), 0u);
}

void known_bits_skip_the_work_and_keep_the_rest() {
    BitplaneLine planes = lores_line();
    planes.data[0][0] = 0xFFFF;
    const SpriteLine sprites = sprites_at({{0, 0x80}, {2, 0x80}});
    const u16 clxcon = kEnbp1 | kMvbp1;
    const u16 all = line_collisions(planes, sprites, clxcon);
    CHECK_EQ(all, static_cast<u16>(kPlanes | odd_planes_and(0) | odd_planes_and(1) |
                                   even_planes_and(0) | even_planes_and(1) | 0x0200u));
    // Whatever is skipped, what is not known yet is found.
    for (u16 known : {u16{0x0001}, u16{0x0200}, u16{0x01FF}, u16{0x7E00}, u16{0x7FFF}}) {
        CHECK_EQ(static_cast<u16>(line_collisions(planes, sprites, clxcon, known) & ~known),
                 static_cast<u16>(all & ~known));
    }
}

void planes_seven_and_eight_collide_under_clxcon2() {
    BitplaneLine planes = lores_line(8);
    planes.data[6][0] = 0xFFFF;
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x80}}), 0, 0, 0), 0x01FFu);
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0xA0}}), 0, 0, 0), 0x01FFu);
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x80}}), 0, 0, 0x0041), 0x0023u);
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0xA0}}), 0, 0, 0x0041), 0x0021u);
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x80}}), 0, 0, 0x0040), 0x0021u);
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0xA0}}), 0, 0, 0x0040), 0x0023u);

    planes.data[6][0] = 0;
    planes.data[7][0] = 0xFFFF;
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0x80}}), 0, 0, 0x0082), 0x0023u);
    CHECK_EQ(line_collisions(planes, sprites_at({{0, 0xA0}}), 0, 0, 0x0082), 0x0003u);

    CHECK_EQ(line_collisions(lores_line(6), sprites_at({{0, 0x80}}), 0, 0, 0x0041),
             0x0020u);
}

void wide_hires_shres_and_fine_sprites_collide_where_they_show() {
    const BitplaneLine planes = lores_line();
    {
        SpriteLine sprites{};
        sprites.wide = 2;
        add_sprite(sprites, 0, 0x90, 0);
        sprites.starts[0].more_a[2] = 1;
        add_sprite(sprites, 2, 0xCF, 0x8000);
        CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0x0200u);
        sprites.wide = 0;
        CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0u);
    }
    {
        SpriteLine sprites{};
        sprites.res = 1;
        add_sprite(sprites, 0, 0x90, 0x0001);
        add_sprite(sprites, 2, 0x97, 0x4000);
        CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0x0200u);
        sprites.starts[1].data_a = 0x2000;
        CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0u);
        sprites.res = 0;
        sprites.starts[1].data_a = 0x4000;
        CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0u);
    }
    {
        SpriteLine sprites{};
        sprites.res = 2;
        add_sprite(sprites, 0, 0x90, 0x0001);
        add_sprite(sprites, 2, 0x90, 0x0002);
        CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0x0200u);
        sprites.starts[1].data_a = 0x0004;
        CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0u);
    }
    {
        SpriteLine sprites{};
        add_sprite(sprites, 0, 0x90, 0x8000);
        add_sprite(sprites, 2, 0x8F, 0x8000);
        CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0u);
        sprites.starts[1].fine = 2;
        CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0x0200u);
        sprites.starts[1].fine = 1;
        CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0u);
    }
    {
        SpriteLine sprites{};
        sprites.wide = 1;
        add_sprite(sprites, 0, 0x90, 0xFFFF);
        sprites.starts[0].more_a[0] = 0xFFFF;
        add_sprite(sprites, 0, 0xA0, 0);
        add_sprite(sprites, 2, 0xA8, 0x8000);
        CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0u);

        SpriteLine whole{};
        whole.wide = 1;
        add_sprite(whole, 0, 0x90, 0xFFFF);
        whole.starts[0].more_a[0] = 0xFFFF;
        add_sprite(whole, 2, 0xA8, 0x8000);
        CHECK_EQ(line_collisions(planes, whole, kNoPlayfield), 0x0200u);
    }
}

// Copper frames that collide as the beam passes.
constexpr u32 kList = 0x1000;
constexpr u32 kPlane = 0x4000;

struct Rig {
    std::vector<u8> memory = std::vector<u8>(0x40000);
    CustomChips chips{};
    std::unique_ptr<CopperFrame> frame = std::make_unique<CopperFrame>();

    Rig() {
        chips.reset();
        chips.write_word(CustomChips::DMACON, CustomChips::kSetClear | CustomChips::kDmaEnable |
                                                  CustomChips::kCopperDma | 0x0100);
        chips.write_word(CustomChips::COP1LCH, static_cast<u16>(kList >> 16));
        chips.write_word(CustomChips::COP1LCL, static_cast<u16>(kList));
        // One low resolution plane of zeros over the normal PAL window, and
        // a sprite 0 and a sprite 2 shown on every line of it.
        chips.write_word(CustomChips::BPLCON0, 0x1200);
        chips.write_word(CustomChips::DIWSTRT, 0x2C81);
        chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
        chips.write_word(CustomChips::DDFSTRT, 0x0038);
        chips.write_word(CustomChips::DDFSTOP, 0x00D0);
        for (u32 sprite : {0u, 2u}) {
            const u32 regs = CustomChips::SPR0POS + sprite * 8;
            chips.write_word(regs, 0x0048);
            chips.write_word(regs + 2, 0x0000);
            chips.write_word(regs + 6, 0x0000);
            chips.write_word(regs + 4, 0x8000);
        }
    }

    void put(u32 at, std::initializer_list<u16> words) {
        for (u16 word : words) {
            memory[at] = static_cast<u8>(word >> 8);
            memory[at + 1] = static_cast<u8>(word);
            at += 2;
        }
    }

    // A list that loads the plane's pointer, then moves.
    void list(std::initializer_list<u16> moves) {
        put(kList, {0x00E0, 0x0000, 0x00E2, static_cast<u16>(kPlane)});
        put(kList + 8, moves);
    }

    CopperMemory copper_memory() {
        return CopperMemory{memory.data(), static_cast<u32>(memory.size())};
    }

    u16 read_clxdat() {
        return chips.read_word(CustomChips::CLXDAT, VideoNow{});
    }
};

void clxdat_reads_clear_it_and_bit_15_reads_one() {
    CustomChips chips{};
    chips.reset();
    CHECK(!chips.collisions_wanted());
    CHECK_EQ(chips.read_word(CustomChips::CLXDAT, VideoNow{}), 0x8000u);
    CHECK(chips.collisions_wanted());
    chips.add_collisions(0x0201);
    chips.add_collisions(0x0004);
    CHECK_EQ(chips.collisions(), 0x0205u);
    CHECK_EQ(chips.read_word(CustomChips::CLXDAT, VideoNow{}), 0x8205u);
    CHECK_EQ(chips.read_word(CustomChips::CLXDAT, VideoNow{}), 0x8000u);
    chips.write_word(CustomChips::CLXCON, 0x1234);
    CHECK_EQ(chips.clxcon(), 0x1234u);
    chips.stop_collisions();
    CHECK(!chips.collisions_wanted());
}

void clxcon2_is_aga_and_a_clxcon_write_clears_it() {
    CustomChips chips{};
    chips.set_chipset(Chipset::Aga);
    chips.reset();
    chips.write_word(CustomChips::CLXCON2, 0xFFFF);
    CHECK_EQ(chips.clxcon2(), 0x00C3u);
    chips.write_word(CustomChips::CLXCON, 0x0041);
    CHECK_EQ(chips.clxcon2(), 0u);
    CHECK_EQ(chips.clxcon(), 0x0041u);
    chips.write_word(CustomChips::CLXCON2, 0x0041);
    chips.reset();
    CHECK_EQ(chips.clxcon2(), 0u);
    CustomChips ecs{};
    ecs.set_chipset(Chipset::Ecs);
    ecs.reset();
    ecs.write_word(CustomChips::CLXCON2, 0x00C3);
    CHECK_EQ(ecs.clxcon2(), 0u);
    CHECK(CustomChips::changes_collisions(CustomChips::CLXCON, 2));
    CHECK(CustomChips::changes_collisions(CustomChips::BPLCON4, 4));
    CHECK(!CustomChips::changes_collisions(CustomChips::BPLCON4, 2));
    CHECK(CustomChips::changes_collisions(CustomChips::DMACON, 4));
    CHECK(!CustomChips::changes_collisions(CustomChips::INTENA, 2));
    CHECK(CustomChips::changes_collisions(CustomChips::CLXCON2, 2));
}

void a_frame_collides_only_once_clxdat_is_read() {
    Rig r;
    r.list({0xFFFF, 0xFFFE});
    run_copper_frame(r.copper_memory(), r.chips, kPalTiming, *r.frame);
    CHECK_EQ(r.chips.collisions(), 0u);
    // The read asks for them; the next frame finds them.
    CHECK_EQ(r.read_clxdat(), 0x8000u);
    run_copper_frame(r.copper_memory(), r.chips, kPalTiming, *r.frame);
    CHECK_EQ(r.read_clxdat(), 0x8000u | kAllPlayfield | 0x0200u);
    CHECK_EQ(r.read_clxdat(), 0x8000u);
}

void a_beam_finds_the_lines_it_has_left() {
    Rig r;
    // CLXCON stays as it is up to line 0x80; the sprites show only from
    // line 0x60.
    r.list({0x0098, kNoPlayfield, 0x0144, 0x0000, 0x0154, 0x0000, 0x6001, 0xFFFE, 0x0144,
            0x8000, 0x0154, 0x8000, 0x8001, 0xFFFE, 0x0098, 0x0000, 0xFFFF, 0xFFFE});
    r.chips.want_collisions();
    CopperBeam beam;
    beam.start(r.copper_memory(), r.chips, kPalTiming, *r.frame, 0);
    beam.run_to_line(0x50);
    CHECK_EQ(r.chips.collisions(), 0u);
    beam.run_to_line(0x62);
    CHECK_EQ(r.read_clxdat(), 0x8200u);
    // The CLXCON the copper writes at line 0x80 counts for the lines from
    // there on, not for those before.
    beam.run_to_line(0x80);
    CHECK_EQ(r.read_clxdat(), 0x8200u);
    beam.run_to_line(0x82);
    CHECK_EQ(r.read_clxdat(), 0x8000u | kAllPlayfield | 0x0200u);
    beam.finish();
    CHECK_EQ(r.read_clxdat(), 0x8000u | kAllPlayfield | 0x0200u);
}

void a_frame_collides_under_clxcon2() {
    Rig r;
    r.chips.set_chipset(Chipset::Aga);
    r.chips.write_word(CustomChips::CLXCON2, 0x0041);
    r.list({0xFFFF, 0xFFFE});
    r.chips.want_collisions();
    run_copper_frame(r.copper_memory(), r.chips, kPalTiming, *r.frame);
    CHECK_EQ(r.read_clxdat(), 0x8260u);
}

void a_copper_clxcon2_counts_from_its_line() {
    Rig r;
    r.chips.set_chipset(Chipset::Aga);
    r.list({0x8001, 0xFFFE, 0x010E, 0x0041, 0xFFFF, 0xFFFE});
    r.chips.want_collisions();
    CopperBeam beam;
    beam.start(r.copper_memory(), r.chips, kPalTiming, *r.frame, 0);
    beam.run_to_line(0x80);
    CHECK_EQ(r.read_clxdat(), 0x83FFu);
    beam.run_to_line(0x82);
    CHECK_EQ(r.read_clxdat(), 0x8260u);
    beam.finish();
}

void frame_collisions_go_on_from_the_last_line_taken() {
    Rig r;
    r.list({0xFFFF, 0xFFFE});
    run_copper_frame(r.copper_memory(), r.chips, kPalTiming, *r.frame);
    FrameCollisions lines;
    lines.restart();
    // Not asked for: the lines wait.
    lines.run_to(r.frame->bitplanes, r.frame->sprites, 0x40, r.chips);
    CHECK_EQ(lines.lines(), 0u);
    r.chips.want_collisions();
    lines.run_to(r.frame->bitplanes, r.frame->sprites, 0x2C, r.chips);
    CHECK_EQ(lines.lines(), 0x2Cu);
    CHECK_EQ(r.chips.collisions(), 0u);
    lines.run_to(r.frame->bitplanes, r.frame->sprites, 0x2D, r.chips);
    CHECK_EQ(r.read_clxdat(), 0x8000u | kAllPlayfield | 0x0200u);
    // The same line is not taken twice.
    lines.run_to(r.frame->bitplanes, r.frame->sprites, 0x2D, r.chips);
    CHECK_EQ(r.chips.collisions(), 0u);
    lines.run_to(r.frame->bitplanes, r.frame->sprites, 0x2E, r.chips);
    CHECK_EQ(r.chips.collisions(), kAllPlayfield | 0x0200u);
}

// The processor's view: a read through the hardware clears the register,
// and a loop that polls it never halts.
u64 zero_clock(void*) {
    return 0;
}

void a_loop_over_clxdat_is_never_steady() {
    VideoTiming timing{};
    timing.init(zero_clock, nullptr, VideoStandard::Pal);
    AmigaHardware hardware{};
    hardware.init(timing, zero_clock, nullptr);
    hardware.custom().add_collisions(0x0002);
    const auto no_collision = [](u32 v) { return (v & 0x0002) == 0; };
    const auto any = [](u32) { return true; };
    CHECK_EQ(hardware.steady_while(0xDFF00E, 2, no_collision), 0u);
    CHECK_EQ(hardware.steady_while(0xDFF00E, 2, any), 0u);
    CHECK_EQ(hardware.steady_while(0xDFF00F, 1, any), 0u);
    CHECK_EQ(hardware.read(0xDFF00E, 2), 0x8002u);
    CHECK_EQ(hardware.steady_while(0xDFF00E, 2, no_collision), 0u);
    CHECK_EQ(hardware.read(0xDFF00F, 1), 0x00u);
    hardware.custom().add_collisions(0x0102);
    CHECK_EQ(hardware.read(0xDFF00C, 4) & 0xFFFF, 0x8102u);
    hardware.write(0xDFF098, 2, 0x0041);
    CHECK_EQ(hardware.custom().clxcon(), 0x0041u);
}

// A fine window edge cuts the sprites' meeting where it cuts the playfield.
void a_fine_window_edge_cuts_collisions() {
    BitplaneLine planes = lores_line();
    SpriteLine line{};
    add_sprite(line, 0, 0x80, 0x8000);
    add_sprite(line, 2, 0x80, 0x8000);
    CHECK_EQ(line_collisions(planes, line, kNoPlayfield), 0x0200u);
    // From high resolution 0x103: the pixel's right half is inside.
    planes.window_start_fine = 2;
    CHECK_EQ(line_collisions(planes, line, kNoPlayfield), 0x0200u);
    // From 0x104: the pixel lies outside.
    planes.window_start_fine = 3;
    CHECK_EQ(line_collisions(planes, line, kNoPlayfield), 0u);
}

// Super high resolution lines collide with nothing yet.
void super_high_resolution_lines_collide_with_nothing() {
    BitplaneLine planes = lores_line();
    const SpriteLine sprites = sprites_at({{0, 0x90}, {2, 0x9F}});
    CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0x0200u);
    planes.shres = true;
    CHECK_EQ(line_collisions(planes, sprites, kNoPlayfield), 0u);
}

}  // namespace

int main() {
    sprite_groups_collide_in_pairs();
    odd_sprites_count_only_when_clxcon_enables_them();
    sprites_collide_with_the_planes_that_match();
    a_plane_the_line_does_not_fetch_is_zero();
    the_odd_planes_collide_with_the_even_ones();
    with_no_plane_enabled_every_playfield_bit_is_set();
    dual_playfields_collide_as_single_ones();
    high_resolution_pixels_meet_half_a_sprite_pixel();
    low_resolution_delays_move_the_planes();
    a_later_start_cuts_the_one_before();
    nothing_collides_outside_the_window_or_before_the_data();
    known_bits_skip_the_work_and_keep_the_rest();
    planes_seven_and_eight_collide_under_clxcon2();
    wide_hires_shres_and_fine_sprites_collide_where_they_show();
    clxdat_reads_clear_it_and_bit_15_reads_one();
    clxcon2_is_aga_and_a_clxcon_write_clears_it();
    a_frame_collides_only_once_clxdat_is_read();
    a_frame_collides_under_clxcon2();
    a_beam_finds_the_lines_it_has_left();
    a_copper_clxcon2_counts_from_its_line();
    frame_collisions_go_on_from_the_last_line_taken();
    a_fine_window_edge_cuts_collisions();
    super_high_resolution_lines_collide_with_nothing();
    a_loop_over_clxdat_is_never_steady();
    return check::finish("test_collisions");
}
