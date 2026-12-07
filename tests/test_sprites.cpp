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
#include <utility>
#include <vector>

#include "hardware/copper.hpp"
#include "hardware/sprites.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

constexpr u32 kList = 0x1000;
constexpr u16 kBitplaneDma = 0x0100;  // DMACON BPLEN
constexpr u32 kPrefixBytes = 16;

struct Rig {
    std::vector<u8> memory;
    CustomChips chips{};
    std::unique_ptr<CopperFrame> frame = std::make_unique<CopperFrame>();

    explicit Rig(u32 bytes = 0x40000) : memory(bytes) {
        chips.reset();
        chips.write_word(CustomChips::DMACON, CustomChips::kSetClear | CustomChips::kDmaEnable |
                                                  CustomChips::kCopperDma);
        chips.write_word(CustomChips::COP1LCH, static_cast<u16>(kList >> 16));
        chips.write_word(CustomChips::COP1LCL, static_cast<u16>(kList));
    }

    void enable_sprite_dma() {
        chips.write_word(CustomChips::DMACON, CustomChips::kSetClear | CustomChips::kSpriteDma);
    }

    // Puts the words at at, big-endian.
    void put(u32 at, std::initializer_list<u16> words) {
        for (u16 word : words) {
            memory[at] = static_cast<u8>(word >> 8);
            memory[at + 1] = static_cast<u8>(word);
            at += 2;
        }
    }

    void run(const StandardTiming& timing = kPalTiming) {
        run_copper_frame(CopperMemory{memory.data(), static_cast<u32>(memory.size())}, chips,
                         timing, *frame);
    }
};

void put_prefix(Rig& r, u16 diwstrt = 0x2C81) {
    r.put(kList, {0x0100, 0x0200, 0x008E, diwstrt, 0x0090, 0x2CC1, 0x0180, 0x0000});
}

void put_moves(Rig& r, std::initializer_list<u16> moves) {
    r.put(kList + kPrefixBytes, moves);
}

// The colours of the low resolution pixels of a line of the normal window:
// the first of each pixel's two columns.
std::vector<u32> row_of(const Rig& r, u32 line) {
    const DisplayWindow window = display_window(VideoStandard::Pal);
    std::vector<u32> columns(window.columns());
    window_row(r.frame->line[line], r.frame->bitplanes[line], window, columns.data(),
               r.frame->sprites[line]);
    std::vector<u32> row(window.width);
    for (u32 x = 0; x < window.width; ++x) {
        CHECK_EQ(columns[2 * x], columns[2 * x + 1]);
        row[x] = columns[2 * x];
    }
    return row;
}

void sprite_positions_decode() {
    CHECK_EQ(sprite_hstart(0x2C40, 0x3007), 0x81u);
    CHECK_EQ(sprite_vstart(0x2C40, 0x3007), 0x12Cu);
    CHECK_EQ(sprite_vstop(0x3007), 0x130u);
    CHECK_EQ(sprite_hstart(0x2C40, 0x3000), 0x80u);
    CHECK_EQ(sprite_vstart(0x2C40, 0), 0x2Cu);
    CHECK_EQ(sprite_vstop(0x3000), 0x30u);
}

void dma_shows_a_sprite_from_its_start_to_its_stop() {
    Rig r;
    r.enable_sprite_dma();
    r.put(0x2000, {0x2C40, 0x2E00, 0x8000, 0x0000, 0x0000, 0x8001, 0x0000, 0x0000});
    put_prefix(r);
    put_moves(r, {0x0120, 0x0000, 0x0122, 0x2000, 0x01A2, 0x0F00, 0x01A4, 0x00F0,
                  0x01A6, 0x000F, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.frame->sprites[0x2B].count, 0u);
    CHECK_EQ(r.frame->sprites[0x2C].count, 1u);
    CHECK((r.frame->sprites[0x2C].starts[0] == SpriteStart{0x80, 0x8000, 0x0000, 0, 0}));
    CHECK_EQ(r.frame->sprites[0x2D].count, 1u);
    CHECK_EQ(r.frame->sprites[0x2D].starts[0].data_a, 0u);
    CHECK_EQ(r.frame->sprites[0x2D].starts[0].data_b, 0x8001u);
    CHECK_EQ(r.frame->sprites[0x2E].count, 0u);
    CHECK_EQ(r.chips.sprpt(0), 0x2010u);
    const std::vector<u32> start = row_of(r, 0x2C);
    CHECK_EQ(start[0], 0xFF0000u);
    CHECK_EQ(start[1], 0u);
    const std::vector<u32> next = row_of(r, 0x2D);
    CHECK_EQ(next[0], 0x00FF00u);
    CHECK_EQ(next[15], 0x00FF00u);
    CHECK_EQ(next[14], 0u);
    CHECK_EQ(next[16], 0u);
}

void no_sprite_dma_without_spren() {
    Rig r;
    r.put(0x2000, {0x2C40, 0x2E00, 0x8000, 0x0000, 0x0000, 0x8001, 0x0000, 0x0000});
    put_prefix(r);
    put_moves(r, {0x0120, 0x0000, 0x0122, 0x2000, 0x01A2, 0x0F00, 0x01A4, 0x00F0,
                  0x01A6, 0x000F, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.frame->sprites[0x2C].count, 0u);
    CHECK_EQ(r.chips.sprpt(0), 0x2000u);
}

void the_control_words_come_on_line_25_in_pal_and_20_in_ntsc() {
    {
        Rig r;
        r.enable_sprite_dma();
        r.put(0x2000, {0x1A40, 0x1C00, 0xFFFF, 0x0000, 0xFFFF, 0x0000, 0x0000, 0x0000});
        put_prefix(r, 0x1981);
        put_moves(r, {0x0120, 0x0000, 0x0122, 0x2000, 0xFFFF, 0xFFFE});
        r.run();
        CHECK_EQ(r.frame->sprites[0x1A].count, 1u);
    }
    {
        Rig r;
        r.enable_sprite_dma();
        r.put(0x2000, {0x1540, 0x1700, 0xFFFF, 0x0000, 0xFFFF, 0x0000, 0x0000, 0x0000});
        put_prefix(r, 0x1481);
        put_moves(r, {0x0120, 0x0000, 0x0122, 0x2000, 0xFFFF, 0xFFFE});
        r.run(kNtscTiming);
        CHECK_EQ(r.frame->sprites[0x15].count, 1u);
    }
    {
        Rig r;
        r.enable_sprite_dma();
        r.put(0x2000, {0x1440, 0x1600, 0xFFFF, 0x0000, 0xFFFF, 0x0000, 0x0000, 0x0000});
        put_prefix(r, 0x1481);
        put_moves(r, {0x0120, 0x0000, 0x0122, 0x2000, 0xFFFF, 0xFFFE});
        r.run(kNtscTiming);
        CHECK_EQ(r.frame->sprites[0x14].count, 0u);
        CHECK_EQ(r.frame->sprites[0x15].count, 0u);
    }
}

void a_reused_channel_shows_its_second_sprite() {
    Rig r;
    r.enable_sprite_dma();
    r.put(0x2000, {0x3040, 0x3100, 0xFFFF, 0x0000, 0x3250, 0x3300, 0x0F0F, 0x0000,
                   0x0000, 0x0000});
    put_prefix(r);
    put_moves(r, {0x0120, 0x0000, 0x0122, 0x2000, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.frame->sprites[0x30].count, 1u);
    CHECK_EQ(r.frame->sprites[0x30].starts[0].hstart, 0x80u);
    CHECK_EQ(r.frame->sprites[0x31].count, 0u);
    CHECK_EQ(r.frame->sprites[0x32].count, 1u);
    CHECK_EQ(r.frame->sprites[0x32].starts[0].hstart, 0xA0u);
    CHECK_EQ(r.frame->sprites[0x33].count, 0u);
}

void manual_sprites_repeat_until_disarmed() {
    Rig r;
    put_prefix(r);
    put_moves(r, {0x01AA, 0x00F0, 0x4007, 0xFFFE, 0x0158, 0x4050, 0x015A, 0x0000,
                  0x015E, 0x0000, 0x015C, 0xFFFF, 0x5007, 0xFFFE, 0x015A, 0x0000,
                  0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.frame->sprites[0x3F].count, 0u);
    CHECK_EQ(r.frame->sprites[0x40].count, 1u);
    CHECK_EQ(r.frame->sprites[0x40].starts[0].sprite, 3u);
    CHECK_EQ(r.frame->sprites[0x40].starts[0].hstart, 0xA0u);
    CHECK_EQ(r.frame->sprites[0x4F].count, 1u);
    CHECK_EQ(r.frame->sprites[0x4F].starts[0].hstart, 0xA0u);
    CHECK_EQ(r.frame->sprites[0x50].count, 0u);
    const std::vector<u32> row = row_of(r, 0x40);
    CHECK_EQ(row[31], 0u);
    CHECK_EQ(row[32], 0x00FF00u);
    CHECK_EQ(row[47], 0x00FF00u);
    CHECK_EQ(row[48], 0u);
}

void a_position_rewritten_in_the_line_shows_the_sprite_twice() {
    Rig r;
    put_prefix(r);
    put_moves(r, {0x01A2, 0x0F00, 0x6007, 0xFFFE, 0x0140, 0x6040, 0x0142, 0x0000,
                  0x0146, 0x0000, 0x0144, 0xFFFF, 0x6051, 0xFFFE, 0x0140, 0x6070,
                  0x6207, 0xFFFE, 0x0142, 0x0000, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.frame->sprites[0x60].count, 2u);
    CHECK_EQ(r.frame->sprites[0x60].starts[0].hstart, 0x80u);
    CHECK_EQ(r.frame->sprites[0x60].starts[1].hstart, 0xE0u);
    CHECK_EQ(r.frame->sprites[0x61].count, 1u);
    CHECK_EQ(r.frame->sprites[0x61].starts[0].hstart, 0xE0u);
    CHECK_EQ(r.frame->sprites[0x62].count, 0u);
    const std::vector<u32> row = row_of(r, 0x60);
    CHECK_EQ(row[0], 0xFF0000u);
    CHECK_EQ(row[15], 0xFF0000u);
    CHECK_EQ(row[16], 0u);
    CHECK_EQ(row[95], 0u);
    CHECK_EQ(row[96], 0xFF0000u);
    CHECK_EQ(row[111], 0xFF0000u);
    CHECK_EQ(row[112], 0u);
}

void sprites_show_only_inside_the_window() {
    Rig r;
    r.enable_sprite_dma();
    r.put(0x2000, {0x2840, 0x3000, 0xFFFF, 0x0000, 0xFFFF, 0x0000, 0xFFFF, 0x0000,
                   0xFFFF, 0x0000, 0xFFFF, 0x0000, 0xFFFF, 0x0000, 0xFFFF, 0x0000,
                   0xFFFF, 0x0000});
    put_prefix(r);
    put_moves(r, {0x0120, 0x0000, 0x0122, 0x2000, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.frame->sprites[0x2B].count, 0u);
    CHECK_EQ(r.frame->sprites[0x2C].count, 1u);
}

std::unique_ptr<CopperFrame> early_fetch_frame(u16 ddfstrt) {
    Rig r;
    r.chips.write_word(CustomChips::DMACON,
                       CustomChips::kSetClear | CustomChips::kDmaEnable |
                           CustomChips::kCopperDma | kBitplaneDma | CustomChips::kSpriteDma);
    r.put(kList, {0x0100, 0x1200, 0x008E, 0x2C81, 0x0090, 0x2CC1, 0x0180, 0x0000,
                  0x0092, ddfstrt, 0x0094, 0x00D0, 0x0108, 0x0000, 0x00E0, 0x0000,
                  0x00E2, 0x4000, 0x0138, 0x0000, 0x013A, 0x2100, 0x013C, 0x0000,
                  0x013E, 0x2200, 0xFFFF, 0xFFFE});
    r.put(0x2100, {0x4060, 0x4100, 0xFFFF, 0x0000, 0x0000, 0x0000});
    r.put(0x2200, {0x4070, 0x4100, 0xFFFF, 0x0000, 0x0000, 0x0000});
    r.run();
    return std::move(r.frame);
}

void an_early_fetch_takes_the_last_sprites() {
    const std::unique_ptr<CopperFrame> both = early_fetch_frame(0x0038);
    CHECK_EQ(both->sprites[0x40].count, 2u);

    const std::unique_ptr<CopperFrame> one = early_fetch_frame(0x0030);
    CHECK_EQ(one->sprites[0x40].count, 1u);
    CHECK_EQ(one->sprites[0x40].starts[0].sprite, 6u);
}

void a_static_frame_shows_a_manual_sprite() {
    Rig r;
    r.chips.write_word(CustomChips::DIWSTRT, 0x2C81);
    r.chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
    r.chips.write_word(CustomChips::SPR0POS, 0x2C40);
    r.chips.write_word(CustomChips::SPR0CTL, 0x0000);
    r.chips.write_word(CustomChips::SPR0DATB, 0x0000);
    r.chips.write_word(CustomChips::SPR0DATA, 0x8000);
    static_copper_frame(CopperMemory{r.memory.data(), static_cast<u32>(r.memory.size())},
                        r.chips, kPalTiming, *r.frame);
    CHECK_EQ(r.frame->sprites[0x2C].count, 1u);
    CHECK_EQ(r.frame->sprites[0x100].count, 1u);
    CHECK_EQ(r.frame->sprites[0x20].count, 0u);
}

}  // namespace

int main() {
    sprite_positions_decode();
    dma_shows_a_sprite_from_its_start_to_its_stop();
    no_sprite_dma_without_spren();
    the_control_words_come_on_line_25_in_pal_and_20_in_ntsc();
    a_reused_channel_shows_its_second_sprite();
    manual_sprites_repeat_until_disarmed();
    a_position_rewritten_in_the_line_shows_the_sprite_twice();
    sprites_show_only_inside_the_window();
    an_early_fetch_takes_the_last_sprites();
    a_static_frame_shows_a_manual_sprite();
    return check::finish("test_sprites");
}
