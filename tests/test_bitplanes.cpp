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

// The bitplanes' pixels and the window's rows of colours, compared with
// both worked out a position at a time and a bit at a time. The buffers
// are as long as what is asked for, so that the sanitizers see a step past
// either end.

#include <cstring>
#include <memory>
#include <vector>

#include "check.hpp"
#include "hardware/copper.hpp"

using namespace hombre;

namespace {

class Noise {
public:
    explicit Noise(u64 seed) : state_(seed) {}

    u32 next(u32 below) {
        state_ = state_ * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<u32>((state_ >> 32) % below);
    }

private:
    u64 state_;
};

void reference_pixels(const BitplaneLine& line, u32 left, u32 count, u8* out) {
    const u32 bits = u32{line.words} * 16;
    const u32 planes = line.planes < CustomChips::kBitplanes ? line.planes
                                                             : CustomChips::kBitplanes;
    const u32 shift = line.hires ? 0 : 1;
    const u32 first = u32{line.first} * 2;
    const u32 window_start = u32{line.window_start} * 2;
    const u32 window_stop = u32{line.window_stop} * 2;
    for (u32 i = 0; i < count; ++i) {
        const u32 pos = left + i;
        u32 value = 0;
        if (planes != 0 && pos >= window_start && pos < window_stop) {
            u32 playfield[2] = {0, 0};
            for (u32 plane = 0; plane < planes; ++plane) {
                const u32 start = first + line.delay[plane % 2];
                if (pos < start) {
                    continue;
                }
                const u32 bit = (pos - start) >> shift;
                if (bit >= bits ||
                    (line.data[plane][bit >> 4] & (0x8000u >> (bit & 15))) == 0) {
                    continue;
                }
                if (line.dual) {
                    playfield[plane % 2] |= 1u << (plane / 2);
                } else {
                    value |= 1u << plane;
                }
            }
            if (line.dual) {
                if (playfield[0] != 0) {
                    value = playfield[0];
                }
                if (playfield[1] != 0 && (line.pf2pri || playfield[0] == 0)) {
                    value = kPlayfield2Code | playfield[1];
                }
            }
        }
        out[i] = static_cast<u8>(value & (line.half ? 2 * kPlaneColours - 1 : kPlaneColours - 1));
    }
}

// A line of noise whose window and fetch lie anywhere from well left of a
// display window to well right of it, empty windows among them.
void noise_planes(Noise& noise, BitplaneLine& line) {
    line.planes = static_cast<u8>(noise.next(CustomChips::kBitplanes + 1));
    line.hires = noise.next(2) != 0;
    line.dual = noise.next(3) == 0;
    line.pf2pri = noise.next(2) != 0;
    line.half = line.planes == CustomChips::kOcsBitplanes && !line.hires && !line.dual &&
                noise.next(2) != 0;
    line.lisa = noise.next(2) != 0;
    line.bplam = static_cast<u8>(noise.next(3) == 0 ? noise.next(0x100) : 0);
    // Few words often, so that the data ends inside what is asked for.
    line.words =
        static_cast<u8>(noise.next(noise.next(4) == 0 ? 4 : kMaxFetchWords + 1));
    line.first = static_cast<u16>(noise.next(0x200));
    line.window_start =
        static_cast<u16>(noise.next(2) != 0 ? line.first + noise.next(32) : noise.next(0x300));
    line.window_stop =
        static_cast<u16>(noise.next(2) != 0 ? 0x100 + noise.next(0x100) : noise.next(0x400));
    // A low resolution line is delayed by up to 30 high resolution pixels.
    line.delay[0] = static_cast<u8>(noise.next(31));
    line.delay[1] = static_cast<u8>(noise.next(4) == 0 ? line.delay[0] : noise.next(31));
    for (u32& colour : line.palette) {
        colour = noise.next(0x1000000);
    }
    for (auto& plane : line.data) {
        for (u16& word : plane) {
            word = static_cast<u16>(noise.next(0x10000));
        }
    }
}

void compare_pixels(const BitplaneLine& line, u32 left, u32 count) {
    // Of count bytes also when count is 0, which a vector would give none.
    const std::unique_ptr<u8[]> got(new u8[count]);
    const std::unique_ptr<u8[]> want(new u8[count]);
    std::memset(got.get(), 0xAA, count);
    std::memset(want.get(), 0x55, count);
    plane_pixels(line, left, count, got.get());
    reference_pixels(line, left, count, want.get());
    CHECK(std::memcmp(got.get(), want.get(), count) == 0);
}

// From a place around the line's data, so that most of what is asked for
// shows something, or from anywhere.
u32 noise_left(Noise& noise, const BitplaneLine& line) {
    if (noise.next(4) == 0) {
        return noise.next(0x800);
    }
    const u32 at = u32{line.first} * 2 + noise.next(96);
    return at > 48 ? at - 48 : 0;
}

void random_lines_give_the_same_pixels() {
    Noise noise(1);
    auto line = std::make_unique<BitplaneLine>();
    for (u32 i = 0; i < 40000; ++i) {
        noise_planes(noise, *line);
        compare_pixels(*line, noise_left(noise, *line), noise.next(kMaxWindowColumns + 40));
    }
}

void every_delay_pair_gives_the_same_pixels() {
    Noise noise(2);
    auto line = std::make_unique<BitplaneLine>();
    for (u32 hires = 0; hires < 2; ++hires) {
        for (u32 planes = 0; planes <= CustomChips::kOcsBitplanes; ++planes) {
            for (u32 odd = 0; odd < 16; ++odd) {
                for (u32 even = 0; even < 16; ++even) {
                    noise_planes(noise, *line);
                    line->planes = static_cast<u8>(planes);
                    line->hires = hires != 0;
                    line->delay[0] = static_cast<u8>(odd);
                    line->delay[1] = static_cast<u8>(even);
                    compare_pixels(*line, noise_left(noise, *line), 1 + noise.next(200));
                }
            }
        }
    }
}

void every_first_position_and_word_count_give_the_same_pixels() {
    Noise noise(3);
    auto line = std::make_unique<BitplaneLine>();
    for (u32 hires = 0; hires < 2; ++hires) {
        for (u32 first = 0; first < 0x200; ++first) {
            noise_planes(noise, *line);
            line->planes = static_cast<u8>(1 + noise.next(CustomChips::kOcsBitplanes));
            line->hires = hires != 0;
            line->first = static_cast<u16>(first);
            line->window_start = 0x58;
            line->window_stop = 0x1D8;
            compare_pixels(*line, 0x58 * 2, kMaxWindowColumns);
        }
        for (u32 words = 0; words <= kMaxFetchWords; ++words) {
            for (u32 shift = 0; shift < 16; ++shift) {
                noise_planes(noise, *line);
                line->planes = 5;
                line->hires = hires != 0;
                line->words = static_cast<u8>(words);
                line->first = 0x81;
                line->window_start = 0;
                line->window_stop = 0x3FF;
                // Past the last word's pixels, whatever the resolution.
                compare_pixels(*line, 0x81 * 2 - 8 + shift, words * 32 + 48 + (shift & 1));
            }
        }
    }
}

// Each edge of the window and of what is asked for, a position at a time
// across the first bytes of the data.
void every_edge_gives_the_same_pixels() {
    Noise noise(4);
    auto line = std::make_unique<BitplaneLine>();
    for (u32 hires = 0; hires < 2; ++hires) {
        noise_planes(noise, *line);
        line->planes = 5;
        line->hires = hires != 0;
        line->words = 4;
        line->first = 0x40;
        line->delay[0] = 6;
        line->delay[1] = 14;
        for (u32 start = 0x3C; start < 0x58; ++start) {
            for (u32 stop = 0x3C; stop < 0x58; ++stop) {
                line->window_start = static_cast<u16>(start);
                line->window_stop = static_cast<u16>(stop);
                compare_pixels(*line, 0x70 + noise.next(32), noise.next(64));
            }
        }
        line->window_start = 0;
        line->window_stop = 0x3FF;
        for (u32 left = 0x70; left < 0xB0; ++left) {
            for (u32 count = 0; count < 40; ++count) {
                compare_pixels(*line, left, count);
            }
        }
    }
}

// Puts the two playfields' values of one low resolution pixel.
void set_dual_pixel(BitplaneLine& line, u32 pixel, u32 pf1, u32 pf2) {
    const u16 mask = static_cast<u16>(0x8000u >> pixel);
    for (u32 plane = 0; plane < CustomChips::kBitplanes; ++plane) {
        const u32 value = (plane & 1) == 0 ? pf1 >> (plane / 2) : pf2 >> (plane / 2);
        if ((value & 1) != 0) {
            line.data[plane][0] |= mask;
        } else {
            line.data[plane][0] &= static_cast<u16>(~mask);
        }
    }
}

// Odd planes give playfield 1 colours 1 to 15 and even ones playfield 2
// 16 plus their value; 0 is transparent, and PF2PRI settles both showing.
void dual_playfields_map_colours_and_priority() {
    BitplaneLine line{};
    line.dual = true;
    line.planes = 6;
    line.words = 1;
    line.first = 0x81;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.hires = false;
    set_dual_pixel(line, 0, 3, 5);
    set_dual_pixel(line, 1, 0, 5);
    set_dual_pixel(line, 2, 3, 0);
    set_dual_pixel(line, 3, 0, 0);
    set_dual_pixel(line, 4, 7, 7);
    u8 pixels[10]{};
    plane_pixels(line, 0x81 * 2, 10, pixels);
    CHECK_EQ(u32{pixels[0]}, 3u);
    CHECK_EQ(u32{pixels[1]}, 3u);
    CHECK_EQ(u32{pixels[2]}, 21u);
    CHECK_EQ(u32{pixels[3]}, 21u);
    CHECK_EQ(u32{pixels[4]}, 3u);
    CHECK_EQ(u32{pixels[5]}, 3u);
    CHECK_EQ(u32{pixels[6]}, 0u);
    CHECK_EQ(u32{pixels[7]}, 0u);
    CHECK_EQ(u32{pixels[8]}, 7u);
    CHECK_EQ(u32{pixels[9]}, 7u);
    line.pf2pri = true;
    plane_pixels(line, 0x81 * 2, 10, pixels);
    CHECK_EQ(u32{pixels[0]}, 21u);
    CHECK_EQ(u32{pixels[1]}, 21u);
    CHECK_EQ(u32{pixels[2]}, 21u);
    CHECK_EQ(u32{pixels[4]}, 3u);
    CHECK_EQ(u32{pixels[6]}, 0u);
    CHECK_EQ(u32{pixels[8]}, 23u);
    CHECK_EQ(u32{pixels[9]}, 23u);
}

// The playfields take BPLCON1's odd and even delays apart.
void dual_playfields_scroll_apart() {
    BitplaneLine line{};
    line.dual = true;
    line.planes = 2;
    line.words = 1;
    line.first = 0x81;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.hires = false;
    set_dual_pixel(line, 1, 1, 1);
    line.delay[0] = 4;
    line.delay[1] = 0;
    u8 pixels[12]{};
    plane_pixels(line, 0x81 * 2, 12, pixels);
    CHECK_EQ(u32{pixels[0]}, 0u);
    CHECK_EQ(u32{pixels[1]}, 0u);
    CHECK_EQ(u32{pixels[2]}, 17u);
    CHECK_EQ(u32{pixels[3]}, 17u);
    CHECK_EQ(u32{pixels[4]}, 0u);
    CHECK_EQ(u32{pixels[5]}, 0u);
    CHECK_EQ(u32{pixels[6]}, 1u);
    CHECK_EQ(u32{pixels[7]}, 1u);
    CHECK_EQ(u32{pixels[8]}, 0u);
}

// BPLCON0's DBLPF and BPLCON2's PF2PRI are taken when the fetch starts.
void begin_line_takes_dual_playfield_and_priority() {
    CustomChips chips{};
    chips.reset();
    chips.write_word(CustomChips::DMACON,
                     CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
    chips.write_word(CustomChips::DIWSTRT, 0x2C81);
    chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
    chips.write_word(CustomChips::DDFSTRT, 0x0038);
    chips.write_word(CustomChips::DDFSTOP, 0x00D0);
    chips.write_word(CustomChips::BPLCON0, 0x2600);
    chips.write_word(CustomChips::BPLCON2, 0x0040);
    BitplaneLine dual{};
    begin_line(chips, plane_fetch(chips), dual);
    CHECK(dual.dual);
    CHECK(dual.pf2pri);
    chips.write_word(CustomChips::BPLCON0, 0x2200);
    chips.write_word(CustomChips::BPLCON2, 0);
    BitplaneLine single{};
    begin_line(chips, plane_fetch(chips), single);
    CHECK(!single.dual);
    CHECK(!single.pf2pri);
}

// BPLCON4's BPLAM and the chip set's halving are taken when the fetch starts.
void begin_line_takes_bplam_and_lisa() {
    const auto set_up = [](CustomChips& chips) {
        chips.reset();
        chips.write_word(CustomChips::DMACON,
                         CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
        chips.write_word(CustomChips::DIWSTRT, 0x2C81);
        chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
        chips.write_word(CustomChips::DDFSTRT, 0x0038);
        chips.write_word(CustomChips::DDFSTOP, 0x00D0);
        chips.write_word(CustomChips::BPLCON3, 0x2C00);
        chips.write_word(CustomChips::COLOR00, 0x000F);
        chips.write_word(CustomChips::COLOR00 + 2, 0x00F0);
        chips.write_word(CustomChips::BPLCON3, 0x0C00);
        chips.write_word(CustomChips::COLOR00, 0);
        chips.write_word(CustomChips::COLOR00 + 2, 0x0F00);
        chips.write_word(CustomChips::BPLCON0, 0x1200);
    };
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        set_up(chips);
        BitplaneLine line{};
        begin_line(chips, plane_fetch(chips), line);
        CHECK(line.lisa);
        CHECK_EQ(line.bplam, 0);
        CHECK_EQ(line.palette[1], 0xFF0000u);
        chips.write_word(CustomChips::BPLCON4, 0x2011);
        begin_line(chips, plane_fetch(chips), line);
        CHECK_EQ(line.bplam, 0x20);
        CHECK_EQ(line.palette[0], 0x0000FFu);
        CHECK_EQ(line.palette[1], 0x00FF00u);
        chips.write_word(CustomChips::BPLCON0, 0x6200);
        chips.write_word(CustomChips::BPLCON4, 0xE011);
        begin_line(chips, plane_fetch(chips), line);
        CHECK(line.half);
        CHECK_EQ(line.palette[1], 0xFF0000u);
    }
    CustomChips chips{};
    chips.set_chipset(Chipset::Ecs);
    set_up(chips);
    chips.write_word(CustomChips::BPLCON4, 0x2011);
    BitplaneLine line{};
    begin_line(chips, plane_fetch(chips), line);
    CHECK(!line.lisa);
    CHECK_EQ(line.bplam, 0);
}

// Under AGA BPLCON1 delays each playfield by all eight bits the resolution
// and fetch width show; OCS-style values keep the old delays.
void aga_scroll_takes_eight_bits() {
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::DMACON,
                         CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
        chips.write_word(CustomChips::DIWSTRT, 0x2C81);
        chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
        u8 odd = 0;
        u8 even = 0;
        const auto delays = [&](u16 con0, u16 start, u16 stop, u16 fmode, u16 con1) {
            chips.write_word(CustomChips::BPLCON0, con0);
            chips.write_word(CustomChips::DDFSTRT, start);
            chips.write_word(CustomChips::DDFSTOP, stop);
            chips.write_word(CustomChips::FMODE, fmode);
            chips.write_word(CustomChips::BPLCON1, con1);
            BitplaneLine line{};
            begin_line(chips, plane_fetch(chips), line);
            odd = line.delay[0];
            even = line.delay[1];
        };
        delays(0x2200, 0x38, 0xD0, 0, 0xFFFF);
        CHECK_EQ(u32{odd}, 31u);
        CHECK_EQ(u32{even}, 31u);
        delays(0x2200, 0x38, 0xD0, 3, 0xFFFF);
        CHECK_EQ(u32{odd}, 127u);
        CHECK_EQ(u32{even}, 127u);
        delays(0x2200, 0x38, 0xD0, 0, 0x0200);
        CHECK_EQ(u32{odd}, 1u);
        delays(0x2200, 0x38, 0xD0, 0, 0x0100);
        CHECK_EQ(u32{odd}, 0u);
        delays(0x2200, 0x38, 0xD0, 0, 0x0400);
        CHECK_EQ(u32{odd}, 0u);
        delays(0x2200, 0x38, 0xD0, 1, 0x0400);
        CHECK_EQ(u32{odd}, 32u);
        delays(0x2200, 0x38, 0xD0, 3, 0x4000);
        CHECK_EQ(u32{even}, 32u);
        delays(0xA200, 0x3C, 0xD4, 1, 0xFFFF);
        CHECK_EQ(u32{odd}, 31u);
        CHECK_EQ(u32{even}, 31u);
        delays(0x2200, 0x38, 0xD0, 0, 0x00FF);
        CHECK_EQ(u32{odd}, 30u);
        CHECK_EQ(u32{even}, 30u);
    }
}

// BPLCON3's PF2OF moves playfield 2's palette entries under AGA; OCS and
// ECS keep the offset of 8.
void begin_line_takes_pf2of() {
    const auto set_up = [](CustomChips& chips) {
        chips.reset();
        chips.write_word(CustomChips::DMACON,
                         CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
        chips.write_word(CustomChips::DIWSTRT, 0x2C81);
        chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
        chips.write_word(CustomChips::DDFSTRT, 0x0038);
        chips.write_word(CustomChips::DDFSTOP, 0x00D0);
        chips.write_word(CustomChips::COLOR00 + 2 * 1, 0x000F);
        chips.write_word(CustomChips::COLOR00 + 2 * 9, 0x00F0);
        chips.write_word(CustomChips::COLOR00 + 2 * 17, 0x0F00);
        chips.write_word(CustomChips::COLOR00 + 2 * 8, 0x0FF0);
        chips.write_word(CustomChips::BPLCON0, 0x0610);
    };
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        set_up(chips);
        BitplaneLine line{};
        chips.write_word(CustomChips::BPLCON3, 0x1000);
        begin_line(chips, plane_fetch(chips), line);
        CHECK_EQ(line.palette[1], 0x0000FFu);
        CHECK_EQ(line.palette[17], 0xFF0000u);
        chips.write_word(CustomChips::BPLCON3, 0x0C00);
        begin_line(chips, plane_fetch(chips), line);
        CHECK_EQ(line.palette[17], 0x00FF00u);
        chips.write_word(CustomChips::BPLCON3, 0x0000);
        begin_line(chips, plane_fetch(chips), line);
        CHECK_EQ(line.palette[17], 0x0000FFu);
        chips.write_word(CustomChips::BPLCON3, 0x0C00);
        chips.write_word(CustomChips::BPLCON4, 0x0111);
        begin_line(chips, plane_fetch(chips), line);
        CHECK_EQ(line.palette[17], 0xFFFF00u);
    }
    CustomChips chips{};
    chips.set_chipset(Chipset::Ecs);
    set_up(chips);
    chips.write_word(CustomChips::BPLCON0, 0x2600);
    chips.write_word(CustomChips::BPLCON3, 0x1000);
    BitplaneLine line{};
    begin_line(chips, plane_fetch(chips), line);
    CHECK_EQ(line.palette[17], 0x00FF00u);
}

// A line from Lisa halves each 8-bit level, not each 4-bit one.
void lisa_halves_each_eight_bit_level() {
    BitplaneLine line{};
    line.planes = 6;
    line.words = 1;
    line.first = 0x81;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.half = true;
    line.lisa = true;
    line.data[0][0] = 0x8000;
    line.data[5][0] = 0xC000;
    line.palette[1] = 0xFF9933;
    CopperLine copper{};
    copper.count = 1;
    copper.segments[0] = CopperSegment{0, 0x886644};
    const DisplayWindow window{0, 1, 0x81, 3};
    u32 rgb[6]{};
    window_row(copper, line, window, rgb);
    CHECK_EQ(rgb[0], 0x7F4C19u);
    CHECK_EQ(rgb[2], 0x443322u);
    CHECK_EQ(rgb[4], 0x886644u);
}

// BPLAM's bit 5 swaps which extra half bright pixels are halved.
void bplam_bit_5_swaps_the_halves() {
    BitplaneLine line{};
    line.planes = 6;
    line.words = 1;
    line.first = 0x81;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.half = true;
    line.lisa = true;
    line.bplam = 0x20;
    line.data[0][0] = 0x8000;
    line.data[5][0] = 0xC000;
    line.palette[0] = 0x80A0C0;
    line.palette[1] = 0x204060;
    CopperLine copper{};
    copper.count = 1;
    copper.segments[0] = CopperSegment{0, 0x886644};
    const DisplayWindow window{0, 1, 0x80, 4};
    u32 rgb[8]{};
    window_row(copper, line, window, rgb);
    CHECK_EQ(rgb[0], 0x886644u);
    CHECK_EQ(rgb[2], 0x204060u);
    CHECK_EQ(rgb[4], 0x80A0C0u);
    CHECK_EQ(rgb[6], 0x405060u);
}

// With BPLAM set, zero pixels show entry 0 from the first fetched pixel on.
void bplam_starts_at_the_first_fetched_pixel() {
    BitplaneLine line{};
    line.planes = 1;
    line.words = 1;
    line.first = 0x91;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.bplam = 0x20;
    line.data[0][0] = 0x8000;
    line.palette[0] = 0x0000FF;
    line.palette[1] = 0x00FF00;
    CopperLine copper{};
    copper.count = 1;
    copper.segments[0] = CopperSegment{0, 0x112233};
    const DisplayWindow window{0, 1, 0x80, 0x20};
    u32 rgb[64]{};
    window_row(copper, line, window, rgb);
    CHECK_EQ(rgb[0], 0x112233u);
    CHECK_EQ(rgb[2], 0x112233u);
    CHECK_EQ(rgb[34], 0x00FF00u);
    CHECK_EQ(rgb[36], 0x0000FFu);

    line.bplam = 0;
    window_row(copper, line, window, rgb);
    CHECK_EQ(rgb[36], 0x112233u);

    SpriteLine sprites{};
    sprites.count = 1;
    sprites.window_start = 0x81;
    sprites.window_stop = 0x1C1;
    sprites.palette[1] = 0xFF0000;
    sprites.starts[0] = SpriteStart{0x91, 0x8000, 0x0000, 0, 0};
    window_row(copper, line, window, rgb, sprites);
    CHECK_EQ(rgb[36], 0xFF0000u);
}

// Lines that pick their colours with BPLAM differ in entry 0 too.
void line_equality_sees_bplam() {
    BitplaneLine first{};
    first.planes = 1;
    first.words = 1;
    first.window_start = 0x81;
    first.window_stop = 0x1C1;
    BitplaneLine second = first;
    CHECK(first == second);
    second.bplam = 0x20;
    CHECK(!(first == second));
    second.bplam = 0;
    second.palette[0] = 0x123456;
    CHECK(first == second);
    first.bplam = 0x20;
    second.bplam = 0x20;
    CHECK(!(first == second));
    second.palette[0] = first.palette[0];
    CHECK(first == second);
    second.lisa = true;
    CHECK(!(first == second));
}

// Plane 6 halves the colour the other five pick, the background too, and
// only where six low resolution planes make one playfield without HAM.
void extra_half_bright_halves_colours() {
    BitplaneLine line{};
    line.planes = 6;
    line.words = 1;
    line.first = 0x81;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.half = true;
    line.data[0][0] = 0x8000;
    line.data[5][0] = 0xC000;
    line.palette[1] = rgb12(0xF93);
    u8 pixels[6]{};
    plane_pixels(line, 0x81 * 2, 6, pixels);
    CHECK_EQ(u32{pixels[0]}, 33u);
    CHECK_EQ(u32{pixels[2]}, 32u);
    CHECK_EQ(u32{pixels[4]}, 0u);
    CopperLine copper{};
    copper.count = 1;
    copper.segments[0] = CopperSegment{0, rgb12(0x864)};
    const DisplayWindow window{0, 1, 0x81, 3};
    u32 rgb[6]{};
    window_row(copper, line, window, rgb);
    CHECK_EQ(rgb[0], 0x774411u);
    CHECK_EQ(rgb[2], 0x443322u);
    CHECK_EQ(rgb[4], 0x886644u);

    CustomChips chips{};
    chips.reset();
    chips.write_word(CustomChips::DMACON,
                     CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
    chips.write_word(CustomChips::DIWSTRT, 0x2C81);
    chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
    chips.write_word(CustomChips::DDFSTRT, 0x0038);
    chips.write_word(CustomChips::DDFSTOP, 0x00D0);
    const auto half = [&chips](u16 con0) {
        chips.write_word(CustomChips::BPLCON0, con0);
        BitplaneLine out{};
        begin_line(chips, plane_fetch(chips), out);
        return out.planes != 0 && out.half;
    };
    CHECK(half(0x6200));
    CHECK(!half(0x5200));
    CHECK(!half(0x6600));
    CHECK(!half(0x6A00));
}

// The window's row a column at a time, the segments walked along with it.
void reference_row(const CopperLine& line, const BitplaneLine& planes,
                   const DisplayWindow& window, u32 columns, u32* rgb) {
    u8 pixels[kMaxWindowColumns];
    reference_pixels(planes, window.left * 2, columns, pixels);
    u32 next = 1;
    u32 background = line.segments[0].rgb;
    const u32 bplam = planes.planes != 0 ? planes.bplam : 0;
    const u32 first =
        2 * (planes.first > planes.window_start ? planes.first : planes.window_start);
    const u32 stop = u32{planes.window_stop} * 2;
    const bool half = planes.planes != 0 && planes.half;
    const bool lisa = planes.planes != 0 && planes.lisa;
    for (u32 x = 0; x < columns; ++x) {
        const u32 hpos = (window.left * 2 + x) / 4;
        for (; next < line.count && line.segments[next].hpos <= hpos; ++next) {
            background = line.segments[next].rgb;
        }
        const u32 pos = window.left * 2 + x;
        const u32 code = pixels[x];
        const bool inside = planes.planes != 0 && pos >= first && pos < stop;
        if (code == 0 && !(bplam != 0 && inside)) {
            rgb[x] = background;
            continue;
        }
        const u32 number = code % kPlaneColours;
        const u32 base = (bplam == 0 && number == 0) ? background : planes.palette[number];
        const bool dim = half && (((code >> 5) ^ (bplam >> 5)) & 1) != 0;
        rgb[x] = dim ? (lisa ? halved_lisa(base) : halved_denise(base)) : base;
    }
}

// Lines of several segments, close together, past the window and at times
// out of order, over windows of any place and width.
void random_lines_give_the_same_rows() {
    Noise noise(5);
    auto planes = std::make_unique<BitplaneLine>();
    for (u32 i = 0; i < 20000; ++i) {
        noise_planes(noise, *planes);
        CopperLine line{};
        line.count = 1 + noise.next(kCopperMaxSegments);
        const u32 apart = 1 + noise.next(40);
        u32 hpos = 0;
        for (u32 s = 0; s < line.count; ++s) {
            line.segments[s] =
                CopperSegment{static_cast<u8>(i % 16 == 0 ? noise.next(0x100) : hpos),
                              noise.next(0x1000000)};
            hpos += noise.next(apart);
            hpos = hpos < 0xFF ? hpos : 0xFF;
        }
        DisplayWindow window{0, 1, noise.next(0x200), noise.next(kMaxWindowColumns / 2 + 8)};
        if (noise.next(2) != 0) {
            window = display_window(VideoStandard::Pal, noise.next(2) != 0);
        }
        const u32 columns =
            window.columns() < kMaxWindowColumns ? window.columns() : kMaxWindowColumns;
        std::vector<u32> got(columns, 0xAAAAAAAA);
        std::vector<u32> want(columns, 0x55555555);
        window_row(line, *planes, window, got.data());
        reference_row(line, *planes, window, columns, want.data());
        CHECK(got == want);
    }
}

}

int main() {
    random_lines_give_the_same_pixels();
    every_delay_pair_gives_the_same_pixels();
    every_first_position_and_word_count_give_the_same_pixels();
    every_edge_gives_the_same_pixels();
    dual_playfields_map_colours_and_priority();
    dual_playfields_scroll_apart();
    begin_line_takes_dual_playfield_and_priority();
    begin_line_takes_bplam_and_lisa();
    aga_scroll_takes_eight_bits();
    begin_line_takes_pf2of();
    lisa_halves_each_eight_bit_level();
    bplam_bit_5_swaps_the_halves();
    bplam_starts_at_the_first_fetched_pixel();
    line_equality_sees_bplam();
    extra_half_bright_halves_colours();
    random_lines_give_the_same_rows();
    return check::finish("test_bitplanes");
}
