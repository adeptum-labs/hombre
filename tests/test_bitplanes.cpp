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
    const u32 scale = line.shres ? 4 : 2;
    const u32 shift = line.hires || line.shres ? 0 : 1;
    const u32 first = u32{line.first} * scale;
    const u32 window_start = u32{line.window_start};
    const u32 window_stop = u32{line.window_stop};
    for (u32 i = 0; i < count; ++i) {
        const u32 pos = left + i;
        u32 value = 0;
        if (planes != 0 &&
            pos * 4 >= (4 * window_start + line.window_start_fine) * scale &&
            pos * 4 < (4 * window_stop + line.window_stop_fine) * scale) {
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
        out[i] = static_cast<u8>(value);
    }
}

// A line of noise whose window and fetch lie anywhere from well left of a
// display window to well right of it, empty windows among them.
void noise_planes(Noise& noise, BitplaneLine& line) {
    line.planes = static_cast<u8>(noise.next(CustomChips::kBitplanes + 1));
    const u32 res = noise.next(4);
    line.hires = res == 1;
    line.shres = res == 2;
    line.dual = noise.next(3) == 0;
    line.pf2pri = noise.next(2) != 0;
    line.ham = !line.dual && noise.next(4) == 0;
    line.half = line.planes == CustomChips::kOcsBitplanes && !line.dual && !line.ham &&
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
    line.window_start_fine = static_cast<u8>(noise.next(4));
    line.window_stop_fine = static_cast<u8>(noise.next(4));
    // A line is delayed by up to 63 super high resolution or 127 high
    // resolution pixels.
    const u32 delays = line.shres ? 64 : 128;
    line.delay[0] = static_cast<u8>(noise.next(delays));
    line.delay[1] = static_cast<u8>(noise.next(4) == 0 ? line.delay[0] : noise.next(delays));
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

// A line of one word whose window starts with its first fetched pixel.
BitplaneLine synthetic_line() {
    BitplaneLine line{};
    line.words = 1;
    line.first = 0x81;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    return line;
}

// Sets lores pixel `pixel` (0-15) of word 0 of every plane to value's bits.
void set_value(BitplaneLine& line, u32 pixel, u32 value) {
    const u16 mask = static_cast<u16>(0x8000u >> pixel);
    for (u32 plane = 0; plane < CustomChips::kBitplanes; ++plane) {
        if (((value >> plane) & 1) != 0) {
            line.data[plane][0] |= mask;
        } else {
            line.data[plane][0] &= static_cast<u16>(~mask);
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
        delays(0xA200, 0x38, 0xD0, 1, 0xFFFF);
        CHECK_EQ(u32{odd}, 31u);
        CHECK_EQ(u32{even}, 31u);
        delays(0x2240, 0x3C, 0xD4, 0, 0xFFFF);
        CHECK_EQ(u32{odd}, 15u);
        CHECK_EQ(u32{even}, 15u);
        delays(0x2240, 0x3C, 0xD4, 0, 0x1000);
        CHECK_EQ(u32{even}, 1u);
        delays(0x2200, 0x38, 0xD0, 0, 0x00FF);
        CHECK_EQ(u32{odd}, 30u);
        CHECK_EQ(u32{even}, 30u);
    }
}

// Under AGA the delay counts from fetch blocks laid out from low resolution
// position 1, not from the first pixel fetched, so a DDFSTRT off that grid
// shows the first pixel at the next grid position plus the delay, wrapped
// within one block. The cases are where an A1200 under FS-UAE showed the
// first pixel of a line, in low resolution positions.
void aga_scroll_counts_from_the_fetch_blocks() {
    struct Case {
        u16 con0;
        u16 fmode;
        u16 start;
        u32 scroll;
        u32 shown;
    };
    constexpr Case kCases[] = {
        {0x1200, 3, 0x38, 0, 129},  {0x1200, 3, 0x38, 40, 169}, {0x1200, 3, 0x20, 0, 129},
        {0x1200, 3, 0x20, 24, 89},  {0x1200, 3, 0x28, 0, 129},  {0x1200, 3, 0x28, 24, 153},
        {0x1200, 3, 0x28, 40, 105}, {0x1200, 3, 0x30, 40, 169}, {0x1200, 3, 0x40, 0, 193},
        {0x1200, 1, 0x20, 0, 97},   {0x1200, 1, 0x30, 24, 121}, {0x1200, 0, 0x34, 0, 129},
        {0x1200, 0, 0x34, 8, 121},  {0x1200, 0, 0x3C, 0, 145},  {0x9200, 0, 0x3C, 4, 133},
        {0x9200, 1, 0x3C, 0, 145},  {0x9200, 1, 0x3C, 8, 137},  {0x9200, 3, 0x20, 0, 97},
        {0x9200, 3, 0x30, 16, 113}, {0x9200, 3, 0x50, 0, 193},  {0x1240, 0, 0x3C, 2, 127},
        {0x1240, 1, 0x3C, 0, 129},  {0x1240, 1, 0x44, 2, 147},  {0x1240, 3, 0x3C, 0, 145},
        {0x1240, 3, 0x44, 2, 163},
    };
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::DMACON,
                         CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
        chips.write_word(CustomChips::DIWSTRT, 0x2C41);
        chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
        for (const Case& c : kCases) {
            chips.write_word(CustomChips::BPLCON0, c.con0);
            chips.write_word(CustomChips::FMODE, c.fmode);
            chips.write_word(CustomChips::DDFSTRT, c.start);
            chips.write_word(CustomChips::DDFSTOP, static_cast<u16>(c.start + 0x18));
            // The same delay in low resolution pixels for both playfields:
            // bits 3 to 0 and 11 and 10 for playfield 1, 7 to 4 and 15 and
            // 14 for playfield 2.
            const u32 low = c.scroll & 0xF;
            const u32 high = (c.scroll >> 4) & 3;
            chips.write_word(CustomChips::BPLCON1,
                             static_cast<u16>(low | low << 4 | high << 10 | high << 14));
            BitplaneLine line{};
            begin_line(chips, plane_fetch(chips), line);
            const u32 per_low = line.shres ? 4 : 2;
            CHECK_EQ(line.first + line.delay[0] / per_low, c.shown);
            CHECK_EQ(line.first + line.delay[1] / per_low, c.shown);
        }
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

// Eight planes pick 256 colours, each value its own palette entry.
void eight_planes_pick_256_colours() {
    BitplaneLine line = synthetic_line();
    line.planes = 8;
    set_value(line, 0, 0xA5);
    set_value(line, 1, 0xFF);
    u8 pixels[6]{};
    plane_pixels(line, 0x81 * 2, 6, pixels);
    CHECK_EQ(u32{pixels[0]}, 0xA5u);
    CHECK_EQ(u32{pixels[1]}, 0xA5u);
    CHECK_EQ(u32{pixels[2]}, 0xFFu);
    CHECK_EQ(u32{pixels[3]}, 0xFFu);
    CHECK_EQ(u32{pixels[4]}, 0u);
    CHECK_EQ(u32{pixels[5]}, 0u);
    line.palette[0xA5] = 0x123456;
    line.palette[0xFF] = 0xABCDEF;
    CopperLine copper{};
    copper.count = 1;
    copper.segments[0] = CopperSegment{0, 0};
    const DisplayWindow window{0, 1, 0x81, 8};
    u32 rgb[16]{};
    window_row(copper, line, window, rgb);
    CHECK_EQ(rgb[0], 0x123456u);
    CHECK_EQ(rgb[2], 0xABCDEFu);
    CHECK_EQ(rgb[4], 0u);
}

// Sprites show over wide lines in their own codes, with playfield values
// above 63 still colours.
void sprites_show_over_eight_planes() {
    BitplaneLine line = synthetic_line();
    line.planes = 8;
    set_value(line, 0, 0xC8);
    set_value(line, 1, 0x41);
    line.palette[0xC8] = 0x00FF00;
    line.palette[0x41] = 0x0000FF;
    SpriteLine sprites{};
    sprites.count = 1;
    sprites.window_start = 0x81;
    sprites.window_stop = 0x1C1;
    sprites.palette[1] = 0xFF0000;
    sprites.front_pairs2 = 4;
    sprites.starts[0] = SpriteStart{0x80, 0x8000, 0, 0, 0};
    CopperLine copper{};
    copper.count = 1;
    copper.segments[0] = CopperSegment{0, 0};
    const DisplayWindow window{0, 1, 0x81, 8};
    u32 rgb[16]{};
    window_row(copper, line, window, rgb, sprites);
    CHECK_EQ(rgb[0], 0xFF0000u);
    CHECK_EQ(rgb[2], 0x0000FFu);
    CHECK_EQ(rgb[4], 0u);
    sprites.front_pairs2 = 0;
    window_row(copper, line, window, rgb, sprites);
    CHECK_EQ(rgb[0], 0x00FF00u);
}

// HAM6 selects palette entries or replaces a colour channel level; Lisa's
// and Denise's halving make no difference.
void ham6_holds_and_modifies() {
    const u32 values[6] = {0x03, 0x1A, 0x25, 0x3C, 0x00, 0x17};
    const u32 expected[7] = {0x112233, 0x1122AA, 0x5522AA, 0x55CCAA,
                             0x445566, 0x445577, 0x445566};
    for (const bool lisa : {false, true}) {
        BitplaneLine line = synthetic_line();
        line.planes = 6;
        line.ham = true;
        line.lisa = lisa;
        line.palette[3] = 0x112233;
        for (u32 x = 0; x < 6; ++x) {
            set_value(line, x, values[x]);
        }
        CopperLine copper{};
        copper.count = 1;
        copper.segments[0] = CopperSegment{0, 0x445566};
        const DisplayWindow window{0, 1, 0x81, 8};
        u32 rgb[16]{};
        window_row(copper, line, window, rgb);
        for (u32 i = 0; i < 7; ++i) {
            CHECK_EQ(rgb[2 * i], expected[i]);
        }
    }
}

// HAM8 keeps the low two bits of the channel it changes.
void ham8_keeps_the_low_two_bits() {
    BitplaneLine line = synthetic_line();
    line.planes = 8;
    line.ham = true;
    line.lisa = true;
    line.palette[5] = 0x030201;
    const u32 values[4] = {0x14, 0xFD, 0x82, 0x43};
    for (u32 x = 0; x < 4; ++x) {
        set_value(line, x, values[x]);
    }
    CopperLine copper{};
    copper.count = 1;
    copper.segments[0] = CopperSegment{0, 0x445566};
    const DisplayWindow window{0, 1, 0x81, 8};
    u32 rgb[16]{};
    window_row(copper, line, window, rgb);
    CHECK_EQ(rgb[0], 0x030201u);
    CHECK_EQ(rgb[2], 0x0302FDu);
    CHECK_EQ(rgb[4], 0x8302FDu);
    CHECK_EQ(rgb[6], 0x8342FDu);
}

// The hold register starts at the first fetched pixel of the window, even
// when the window begins later.
void ham_holds_from_the_first_pixel_of_the_window() {
    BitplaneLine line = synthetic_line();
    line.planes = 6;
    line.ham = true;
    line.first = 0x79;
    line.window_start = 0x79;
    line.palette[3] = 0x112233;
    set_value(line, 0, 0x03);
    for (u32 x = 1; x <= 8; ++x) {
        set_value(line, x, 0x1F);
    }
    CopperLine copper{};
    copper.count = 1;
    copper.segments[0] = CopperSegment{0, 0x445566};
    const DisplayWindow window{0, 1, 0x81, 4};
    u32 rgb[8]{};
    window_row(copper, line, window, rgb);
    CHECK_EQ(rgb[0], 0x1122FFu);
    CHECK_EQ(rgb[1], 0x1122FFu);
    CHECK_EQ(rgb[2], 0x445566u);
}

// Four planes to each playfield give codes up to 31.
void dual_playfields_of_four_planes() {
    BitplaneLine line = synthetic_line();
    line.planes = 8;
    line.dual = true;
    set_dual_pixel(line, 0, 9, 12);
    set_dual_pixel(line, 1, 0, 15);
    u8 pixels[4]{};
    plane_pixels(line, 0x81 * 2, 4, pixels);
    CHECK_EQ(u32{pixels[0]}, 9u);
    CHECK_EQ(u32{pixels[1]}, 9u);
    CHECK_EQ(u32{pixels[2]}, 31u);
    CHECK_EQ(u32{pixels[3]}, 31u);
    line.pf2pri = true;
    plane_pixels(line, 0x81 * 2, 4, pixels);
    CHECK_EQ(u32{pixels[0]}, 28u);
    CHECK_EQ(u32{pixels[1]}, 28u);
    CHECK_EQ(u32{pixels[2]}, 31u);
    CHECK_EQ(u32{pixels[3]}, 31u);
}

// A super high resolution column blends its two super high resolution
// pixels, each level rounded down.
void super_high_resolution_blends_two_pixels() {
    BitplaneLine line = synthetic_line();
    line.planes = 2;
    line.shres = true;
    line.lisa = true;
    line.data[0][0] = 0x8000;
    line.data[1][0] = 0x2000;
    line.palette[1] = 0xFF0000;
    line.palette[2] = 0x0000FE;
    u8 pixels[8]{};
    plane_pixels(line, 0x81 * 4, 8, pixels);
    CHECK_EQ(u32{pixels[0]}, 1u);
    CHECK_EQ(u32{pixels[1]}, 0u);
    CHECK_EQ(u32{pixels[2]}, 2u);
    for (u32 i = 3; i < 8; ++i) {
        CHECK_EQ(u32{pixels[i]}, 0u);
    }
    CopperLine copper{};
    copper.count = 1;
    copper.segments[0] = CopperSegment{0, 0};
    const DisplayWindow window{0, 1, 0x81, 2};
    u32 rgb[4]{};
    window_row(copper, line, window, rgb);
    CHECK_EQ(rgb[0], 0x7F0000u);
    CHECK_EQ(rgb[1], 0x00007Fu);
    CHECK_EQ(rgb[2], 0u);
}

// A super high resolution line's delay counts its own pixels.
void super_high_resolution_delay_counts_its_pixels() {
    BitplaneLine line = synthetic_line();
    line.planes = 2;
    line.shres = true;
    line.lisa = true;
    line.data[0][0] = 0x8000;
    line.data[1][0] = 0x2000;
    line.delay[0] = 3;
    line.delay[1] = 3;
    u8 pixels[8]{};
    plane_pixels(line, 0x81 * 4, 8, pixels);
    CHECK_EQ(u32{pixels[3]}, 1u);
    for (u32 i = 0; i < 3; ++i) {
        CHECK_EQ(u32{pixels[i]}, 0u);
    }
    const PlaneSpan span = plane_span(line);
    CHECK_EQ(span.first, 0x81u);
    CHECK_EQ(span.stop, 0x81u + 4u + 1u);
}

// Extra half bright shows in every resolution under AGA unless KILLEHB is
// set, and only in low resolution on OCS and ECS; six planes without it
// pick their own colours.
void killehb_and_ehb_by_chip_set() {
    const auto set_up = [](CustomChips& chips, Chipset chipset) {
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::DMACON,
                         CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
        chips.write_word(CustomChips::DIWSTRT, 0x2C81);
        chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
        chips.write_word(CustomChips::DDFSTRT, 0x0038);
        chips.write_word(CustomChips::DDFSTOP, 0x00D0);
    };
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        set_up(chips, chipset);
        chips.write_word(CustomChips::BPLCON0, 0x6200);
        BitplaneLine line{};
        begin_line(chips, plane_fetch(chips), line);
        CHECK(line.half);
        chips.write_word(CustomChips::BPLCON2, 0x0200);
        begin_line(chips, plane_fetch(chips), line);
        CHECK(!line.half);
        CHECK_EQ(u32{line.planes}, 6u);
        chips.write_word(CustomChips::BPLCON3, 0x2C00);
        chips.write_word(CustomChips::COLOR00, 0x00F0);
        chips.write_word(CustomChips::COLOR00 + 2, 0x0F00);
        chips.write_word(CustomChips::BPLCON3, 0x0C00);
        begin_line(chips, plane_fetch(chips), line);
        CHECK_EQ(line.palette[33], 0xFF0000u);
        set_value(line, 0, 32);
        set_value(line, 1, 33);
        CopperLine copper{};
        copper.count = 1;
        copper.segments[0] = CopperSegment{0, 0x445566};
        const DisplayWindow window{0, 1, 0x81, 2};
        u32 rgb[4]{};
        window_row(copper, line, window, rgb);
        CHECK_EQ(rgb[0], 0x00FF00u);
        CHECK_EQ(rgb[2], 0xFF0000u);
        chips.write_word(CustomChips::BPLCON2, 0);
        chips.write_word(CustomChips::BPLCON0, 0xE200);
        chips.write_word(CustomChips::FMODE, 1);
        begin_line(chips, plane_fetch(chips), line);
        CHECK(line.half);
        CHECK(line.hires);
        chips.write_word(CustomChips::FMODE, 0);
        begin_line(chips, plane_fetch(chips), line);
        CHECK_EQ(u32{line.planes}, 0u);
    }
    CustomChips chips{};
    set_up(chips, Chipset::Ecs);
    chips.write_word(CustomChips::BPLCON0, 0x6200);
    chips.write_word(CustomChips::BPLCON2, 0x0200);
    BitplaneLine line{};
    begin_line(chips, plane_fetch(chips), line);
    CHECK(line.half);
    chips.write_word(CustomChips::BPLCON0, 0xE200);
    begin_line(chips, plane_fetch(chips), line);
    CHECK_EQ(u32{line.planes}, 0u);
}

// Equality sees hold-and-modify and the palette entries a line uses;
// copy_shown copies just what the line shows.
void line_equality_sees_the_new_fields() {
    const auto make_line = [](u32 planes) {
        BitplaneLine line{};
        line.planes = static_cast<u8>(planes);
        line.words = 1;
        line.first = 0x81;
        line.window_start = 0x81;
        line.window_stop = 0x1C1;
        for (u32 i = 0; i < kLineColours; ++i) {
            line.palette[i] = 0x100000 + i;
        }
        return line;
    };
    BitplaneLine first = make_line(8);
    BitplaneLine second = make_line(8);
    CHECK(first == second);
    second.ham = true;
    CHECK(!(first == second));
    second.ham = false;
    second.shres = true;
    CHECK(!(first == second));
    second.shres = false;
    second.palette[200] = 0x123456;
    CHECK(!(first == second));
    BitplaneLine five = make_line(5);
    BitplaneLine other_five = make_line(5);
    other_five.palette[200] = 0x654321;
    CHECK(five == other_five);
    first.words = 3;
    for (u32 plane = 0; plane < 8; ++plane) {
        for (u32 word = 0; word < 3; ++word) {
            first.data[plane][word] = static_cast<u16>(0x0100 + plane * 16 + word);
        }
    }
    BitplaneLine copied;
    __builtin_memset(&copied, 0xFF, sizeof copied);
    copy_shown(copied, first);
    CHECK(copied == first);
}

// The colour hold-and-modify makes of value v after held, from the mode's
// own tables.
u32 ham_ref(const BitplaneLine& planes, u32 held, u32 v, u32 background) {
    const u32 r = (v ^ planes.bplam) & 0xFF;
    const bool ham8 = planes.planes > CustomChips::kOcsBitplanes;
    const u32 control = ham8 ? (r & 3) : ((r >> 4) & 3);
    const u32 level = ham8 ? (r >> 2) : (r & 15);
    if (control == 0) {
        return level == 0 && planes.bplam == 0 ? background : planes.palette[level];
    }
    const u32 mask = ham8 ? 0xFC : 0xFF;
    const u32 next = ham8 ? level << 2 : level * 0x11;
    const u32 red = (held >> 16) & 0xFF;
    const u32 green = (held >> 8) & 0xFF;
    const u32 blue = held & 0xFF;
    if (control == 1) {
        return red << 16 | green << 8 | ((blue & ~mask) | next);
    }
    if (control == 2) {
        return ((red & ~mask) | next) << 16 | green << 8 | blue;
    }
    return red << 16 | ((green & ~mask) | next) << 8 | blue;
}

// The mean of two colours, each level rounded down.
u32 blend_ref(u32 a, u32 b) {
    const u32 red = (((a >> 16) & 0xFF) + ((b >> 16) & 0xFF)) / 2;
    const u32 green = (((a >> 8) & 0xFF) + ((b >> 8) & 0xFF)) / 2;
    const u32 blue = ((a & 0xFF) + (b & 0xFF)) / 2;
    return red << 16 | green << 8 | blue;
}

// The window's row a column at a time, the segments walked along with it.
void reference_row(const CopperLine& line, const BitplaneLine& planes,
                   const DisplayWindow& window, u32 columns, u32* rgb) {
    const u32 fine = planes.planes && planes.shres ? 2 : 1;
    const u32 start = window.left * 2 * fine;
    u8 pixels[2 * kMaxWindowColumns];
    const u32 data_first = 2 * fine * u32{planes.first};
    const u32 window_first =
        ((4 * u32{planes.window_start} + planes.window_start_fine) * 2 * fine + 3) / 4;
    const u32 first = data_first > window_first ? data_first : window_first;
    const u32 stop =
        ((4 * u32{planes.window_stop} + planes.window_stop_fine) * 2 * fine + 3) / 4;
    const u32 bplam = planes.planes != 0 ? planes.bplam : 0;
    const bool half = planes.planes != 0 && planes.half;
    const bool ham = planes.planes != 0 && planes.ham;
    const bool lisa = planes.planes != 0 && planes.lisa;
    u32 held = 0;
    if (ham) {
        held = line.colour_at(first / fine / 4);
        const u32 lead_end = start < stop ? start : stop;
        for (u32 at = first; at < lead_end;) {
            const u32 left_over = lead_end - at;
            const u32 count = left_over < 2 * kMaxWindowColumns ? left_over
                                                                 : 2 * kMaxWindowColumns;
            reference_pixels(planes, at, count, pixels);
            for (u32 i = 0; i < count; ++i) {
                held = ham_ref(planes, held, pixels[i], line.colour_at((at + i) / fine / 4));
            }
            at += count;
        }
    }
    reference_pixels(planes, start, columns * fine, pixels);
    u32 next = 1;
    u32 background = line.segments[0].rgb;
    for (u32 x = 0; x < columns; ++x) {
        const u32 hpos = (window.left * 2 + x) / 4;
        for (; next < line.count && line.segments[next].hpos <= hpos; ++next) {
            background = line.segments[next].rgb;
        }
        u32 shown[2] = {0, 0};
        for (u32 k = 0; k < fine; ++k) {
            const u32 pos = start + x * fine + k;
            const u32 v = pixels[x * fine + k];
            const bool inside = planes.planes != 0 && pos >= first && pos < stop;
            if (ham) {
                held = inside ? ham_ref(planes, held, v, background) : background;
                shown[k] = held;
            } else if (v == 0 && !(bplam != 0 && inside)) {
                shown[k] = background;
            } else if (half) {
                const u32 n = v % kPlaneColours;
                const u32 base = (bplam == 0 && n == 0) ? background : planes.palette[n];
                const bool dim = (((v >> 5) ^ (bplam >> 5)) & 1) != 0;
                shown[k] = dim ? (lisa ? halved_lisa(base) : halved_denise(base)) : base;
            } else {
                shown[k] = planes.palette[v];
            }
        }
        rgb[x] = fine == 2 ? blend_ref(shown[0], shown[1]) : shown[0];
        const u32 pos = window.left * 2 + x;
        if (line.blank && (pos < u32{line.shown_from} || pos >= u32{line.shown_to})) {
            rgb[x] = 0;
        }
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
        line.blank = noise.next(4) == 0;
        line.shown_from = static_cast<u16>(noise.next(0x400));
        line.shown_to = static_cast<u16>(noise.next(0x400));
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

// The window's fine edges fall between pixels: a column shows the planes
// when its left edge lies inside; a super high resolution line shows the
// half that does.
void the_window_edges_fall_between_pixels() {
    constexpr u32 R = 0xFF0000;
    constexpr u32 B = 0x0000FF;
    BitplaneLine line{};
    line.planes = 1;
    line.words = 1;
    line.first = 0x81;
    line.window_start = 0x81;
    line.window_stop = 0x83;
    line.data[0][0] = 0xFFFF;
    line.palette[1] = R;
    CopperLine copper{};
    copper.count = 1;
    copper.segments[0] = CopperSegment{0, B};
    const DisplayWindow window{0, 1, 0x81, 3};
    struct Case {
        u8 start_fine;
        u8 stop_fine;
        u32 want[6];
    };
    const Case cases[] = {{0, 0, {R, R, R, R, B, B}},
                          {1, 1, {B, R, R, R, R, B}},
                          {2, 2, {B, R, R, R, R, B}},
                          {3, 3, {B, B, R, R, R, R}}};
    for (const Case& c : cases) {
        line.window_start_fine = c.start_fine;
        line.window_stop_fine = c.stop_fine;
        u32 rgb[6]{};
        window_row(copper, line, window, rgb);
        for (u32 x = 0; x < 6; ++x) {
            CHECK_EQ(rgb[x], c.want[x]);
        }
    }
    // Super high resolution: column 0 is half background, half plane.
    line.shres = true;
    line.window_start_fine = 1;
    line.window_stop_fine = 0;
    u32 rgb[6]{};
    window_row(copper, line, window, rgb);
    CHECK_EQ(rgb[0], 0x7F007Fu);
    CHECK_EQ(rgb[1], R);
    CHECK_EQ(rgb[3], R);
    CHECK_EQ(rgb[4], B);
}

// The fine bits come with the window as the fetch starts, under AGA alone.
void begin_line_takes_the_fine_window_edges() {
    for (const Chipset chipset : {Chipset::Ecs, Chipset::Aga}) {
        const bool aga = chipset == Chipset::Aga;
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::DMACON,
                         CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
        chips.write_word(CustomChips::DIWSTRT, 0x2C81);
        chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
        chips.write_word(CustomChips::DIWHIGH, 0x3918);
        chips.write_word(CustomChips::DDFSTRT, 0x0038);
        chips.write_word(CustomChips::DDFSTOP, 0x00D0);
        chips.write_word(CustomChips::BPLCON0, 0x1200);
        BitplaneLine line{};
        begin_line(chips, plane_fetch(chips), line);
        CHECK_EQ(u32{line.window_start}, 0x81u);
        CHECK_EQ(u32{line.window_stop}, 0x1C1u);
        CHECK_EQ(u32{line.window_start_fine}, aga ? 3u : 0u);
        CHECK_EQ(u32{line.window_stop_fine}, aga ? 3u : 0u);
    }
}

}

// The fetch slots a line takes: with 64-bit low resolution fetches the first
// eight colour clocks of each 32-clock unit hold all eight planes; with four
// planes of 16 bits only the odd slots of each block do.
void fetch_slots_follow_the_fetch_width_and_planes() {
    PlaneFetch eight{};
    eight.planes = 8;
    eight.factor = 2;
    eight.clocks = 0x68;
    for (u32 hpos = 0xC8; hpos < 0xD0; ++hpos) {
        CHECK(fetch_takes_slot(eight, 0x68, hpos));
    }
    CHECK(!fetch_takes_slot(eight, 0x68, 0xD0));
    CHECK(!fetch_takes_slot(eight, 0x68, 0x70));
    CHECK(!fetch_takes_slot(eight, 0x68, 0x67));

    PlaneFetch four{};
    four.planes = 4;
    four.factor = 0;
    four.clocks = 0x20;
    for (u32 offset = 0; offset < 0x20; ++offset) {
        CHECK_EQ(fetch_takes_slot(four, 0x38, 0x38 + offset), (offset & 1) != 0);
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
    aga_scroll_counts_from_the_fetch_blocks();
    begin_line_takes_pf2of();
    lisa_halves_each_eight_bit_level();
    bplam_bit_5_swaps_the_halves();
    bplam_starts_at_the_first_fetched_pixel();
    line_equality_sees_bplam();
    extra_half_bright_halves_colours();
    eight_planes_pick_256_colours();
    sprites_show_over_eight_planes();
    ham6_holds_and_modifies();
    ham8_keeps_the_low_two_bits();
    ham_holds_from_the_first_pixel_of_the_window();
    dual_playfields_of_four_planes();
    super_high_resolution_blends_two_pixels();
    super_high_resolution_delay_counts_its_pixels();
    killehb_and_ehb_by_chip_set();
    line_equality_sees_the_new_fields();
    random_lines_give_the_same_rows();
    the_window_edges_fall_between_pixels();
    begin_line_takes_the_fine_window_edges();
    fetch_slots_follow_the_fetch_width_and_planes();
    return check::finish("test_bitplanes");
}
