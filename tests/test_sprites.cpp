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
// Clear memory for the prefix's one plane, room for a few frames of it.
constexpr u32 kBlankPlane = 0x30000;

struct Rig {
    std::vector<u8> memory;
    CustomChips chips{};
    std::unique_ptr<CopperFrame> frame = std::make_unique<CopperFrame>();

    explicit Rig(u32 bytes = 0x40000) : memory(bytes) {
        chips.reset();
        chips.write_word(CustomChips::DMACON, CustomChips::kSetClear | CustomChips::kDmaEnable |
                                                  CustomChips::kCopperDma | kBitplaneDma);
        chips.write_word(CustomChips::COP1LCH, static_cast<u16>(kList >> 16));
        chips.write_word(CustomChips::COP1LCL, static_cast<u16>(kList));
        // The prefix's plane is fetched from memory left clear, so that its
        // lines open the window and show their sprites.
        chips.write_word(CustomChips::DDFSTRT, 0x0038);
        chips.write_word(CustomChips::DDFSTOP, 0x00D0);
        chips.set_bplpt(0, kBlankPlane);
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
    r.put(kList, {0x0100, 0x1200, 0x008E, diwstrt, 0x0090, 0x2CC1, 0x0180, 0x0000});
}

void put_moves(Rig& r, std::initializer_list<u16> moves) {
    r.put(kList + kPrefixBytes, moves);
}

// The colours of the low resolution pixels of a line of the normal window:
// the first of each pixel's two columns.
std::vector<u32> row_of(const CopperFrame& frame, u32 line) {
    const DisplayWindow window = display_window(VideoStandard::Pal);
    std::vector<u32> columns(window.columns());
    window_row(frame.line[line], frame.bitplanes[line], window, columns.data(),
               frame.sprites[line]);
    std::vector<u32> row(window.width);
    for (u32 x = 0; x < window.width; ++x) {
        CHECK_EQ(columns[2 * x], columns[2 * x + 1]);
        row[x] = columns[2 * x];
    }
    return row;
}

std::vector<u32> row_of(const Rig& r, u32 line) {
    return row_of(*r.frame, line);
}

std::vector<u32> columns_of(const Rig& r, u32 line) {
    const DisplayWindow window = display_window(VideoStandard::Pal);
    std::vector<u32> columns(window.columns());
    window_row(r.frame->line[line], r.frame->bitplanes[line], window, columns.data(),
               r.frame->sprites[line]);
    return columns;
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

void thirty_two_pixel_sprites_fetch_aligned_long_words() {
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        for (const u16 pointer : {u16{0x2000}, u16{0x2002}}) {
            Rig r;
            r.chips.set_chipset(chipset);
            r.enable_sprite_dma();
            r.chips.write_word(CustomChips::FMODE, 0x0004);
            r.put(0x2000, {0x2C40, 0x1111, 0x2D00, 0x2222, 0xFFFF, 0x0001, 0x0000, 0x8000});
            put_prefix(r);
            put_moves(r, {0x0120, 0x0000, 0x0122, pointer, 0x01A2, 0x0F00, 0x01A4, 0x00F0,
                          0x01A6, 0x000F, 0xFFFF, 0xFFFE});
            r.run();
            const SpriteLine& line = r.frame->sprites[0x2C];
            CHECK_EQ(line.count, 1u);
            CHECK_EQ(line.wide, 1u);
            CHECK_EQ(line.starts[0].hstart, 0x80u);
            CHECK_EQ(line.starts[0].data_a, 0xFFFFu);
            CHECK_EQ(line.starts[0].more_a[0], 0x0001u);
            CHECK_EQ(line.starts[0].more_a[1], 0u);
            CHECK_EQ(line.starts[0].more_a[2], 0u);
            CHECK_EQ(line.starts[0].data_b, 0u);
            CHECK_EQ(line.starts[0].more_b[0], 0x8000u);
            CHECK_EQ(r.frame->sprites[0x2D].count, 0u);
            CHECK_EQ(r.chips.sprpt(0), pointer == 0x2000 ? 0x2018u : 0x201Au);
            const std::vector<u32> row = row_of(r, 0x2C);
            CHECK_EQ(row[0], 0xFF0000u);
            CHECK_EQ(row[15], 0xFF0000u);
            CHECK_EQ(row[16], 0x00FF00u);
            CHECK_EQ(row[17], 0u);
            CHECK_EQ(row[30], 0u);
            CHECK_EQ(row[31], 0xFF0000u);
            CHECK_EQ(row[32], 0u);
        }
    }
}

void sixty_four_pixel_sprites_fetch_eight_bytes() {
    Rig r;
    r.chips.set_chipset(Chipset::Aga);
    r.enable_sprite_dma();
    r.chips.write_word(CustomChips::FMODE, 0x000C);
    r.put(0x2000, {0x2C40, 0x1111, 0x1111, 0x1111, 0x2D00, 0x2222, 0x2222, 0x2222,
                   0x8000, 0x4000, 0x2000, 0x0001, 0x0000, 0x0000, 0x0000, 0x0001});
    put_prefix(r);
    put_moves(r, {0x0120, 0x0000, 0x0122, 0x2000, 0x01A2, 0x0F00, 0x01A4, 0x00F0,
                  0x01A6, 0x000F, 0xFFFF, 0xFFFE});
    r.run();
    const SpriteLine& line = r.frame->sprites[0x2C];
    CHECK_EQ(line.count, 1u);
    CHECK_EQ(line.wide, 2u);
    const SpriteStart& start = line.starts[0];
    CHECK_EQ(start.data_a, 0x8000u);
    CHECK_EQ(start.more_a[0], 0x4000u);
    CHECK_EQ(start.more_a[1], 0x2000u);
    CHECK_EQ(start.more_a[2], 0x0001u);
    CHECK_EQ(start.data_b, 0u);
    CHECK_EQ(start.more_b[0], 0u);
    CHECK_EQ(start.more_b[1], 0u);
    CHECK_EQ(start.more_b[2], 0x0001u);
    CHECK_EQ(r.chips.sprpt(0), 0x2030u);
    const std::vector<u32> row = row_of(r, 0x2C);
    CHECK_EQ(row[0], 0xFF0000u);
    CHECK_EQ(row[1], 0u);
    CHECK_EQ(row[16], 0u);
    CHECK_EQ(row[17], 0xFF0000u);
    CHECK_EQ(row[34], 0xFF0000u);
    CHECK_EQ(row[63], 0x0000FFu);
    CHECK_EQ(row[64], 0u);
}

void scan_doubled_sprites_fetch_every_other_line() {
    {
        Rig r;
        r.chips.set_chipset(Chipset::Aga);
        r.enable_sprite_dma();
        r.chips.write_word(CustomChips::FMODE, 0x8000);
        r.put(0x2000, {0x2CC0, 0x3000, 0x8000, 0x0000, 0x0000, 0x8000});
        put_prefix(r);
        put_moves(r, {0x0120, 0x0000, 0x0122, 0x2000, 0x01A2, 0x0F00, 0x01A4, 0x00F0,
                      0x01A6, 0x000F, 0xFFFF, 0xFFFE});
        r.run();
        CHECK_EQ(r.chips.sprpt(0), 0x2010u);
        for (u32 line = 0x2C; line <= 0x2F; ++line) {
            const SpriteLine& shown = r.frame->sprites[line];
            CHECK_EQ(shown.count, 2u);
            CHECK_EQ(shown.starts[0].hstart, 0x80u);
            CHECK_EQ(shown.starts[1].hstart, 0x180u);
            if (line <= 0x2D) {
                CHECK_EQ(shown.starts[0].data_a, 0x8000u);
                CHECK_EQ(shown.starts[0].data_b, 0u);
            } else {
                CHECK_EQ(shown.starts[0].data_a, 0u);
                CHECK_EQ(shown.starts[0].data_b, 0x8000u);
            }
        }
        CHECK_EQ(r.frame->sprites[0x30].count, 0u);
        const std::vector<u32> first = row_of(r, 0x2C);
        CHECK_EQ(first[0], 0xFF0000u);
        CHECK_EQ(first[1], 0u);
        CHECK_EQ(first[256], 0xFF0000u);
        CHECK_EQ(first[257], 0u);
        const std::vector<u32> last = row_of(r, 0x2F);
        CHECK_EQ(last[0], 0x00FF00u);
        CHECK_EQ(last[256], 0x00FF00u);
    }
    const auto check_plain = [](Chipset chipset, u16 fmode) {
        Rig r;
        r.chips.set_chipset(chipset);
        r.enable_sprite_dma();
        r.chips.write_word(CustomChips::FMODE, fmode);
        r.put(0x2000, {0x2CC0, 0x3000, 0x8000, 0x0000, 0x0000, 0x8000});
        put_prefix(r);
        put_moves(r, {0x0120, 0x0000, 0x0122, 0x2000, 0x01A2, 0x0F00, 0x01A4, 0x00F0,
                      0x01A6, 0x000F, 0xFFFF, 0xFFFE});
        r.run();
        CHECK_EQ(r.chips.sprpt(0), 0x2018u);
        CHECK_EQ(r.frame->sprites[0x2C].count, 1u);
        CHECK_EQ(r.frame->sprites[0x2C].starts[0].hstart, 0x180u);
        CHECK_EQ(r.frame->sprites[0x2D].starts[0].data_b, 0x8000u);
    };
    check_plain(Chipset::Aga, 0);
    check_plain(Chipset::Ecs, 0x8000);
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

void a_later_start_cuts_the_one_before() {
    SpriteLine line{};
    line.count = 2;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.palette[1] = 0xFF0000;
    line.starts[0] = SpriteStart{0x80, 0xFFFF, 0x0000, 0, 0};
    line.starts[1] = SpriteStart{0x88, 0x0000, 0x0000, 0, 0};

    u8 pixels[640]{};
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    for (u32 x = 0; x < 8; ++x) {
        CHECK_EQ(u32{pixels[2 * x]}, kSpritePixelBase + 1);
        CHECK_EQ(u32{pixels[2 * x + 1]}, kSpritePixelBase + 1);
    }
    for (u32 x = 8; x < 24; ++x) {
        CHECK_EQ(u32{pixels[2 * x]}, 0u);
        CHECK_EQ(u32{pixels[2 * x + 1]}, 0u);
    }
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

    // Pixels 0x79 to 0x80 are left of the window.
    SpriteLine line{};
    line.count = 1;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.palette[1] = 0xFF0000;
    line.starts[0] = SpriteStart{0x78, 0xFFFF, 0x0000, 0, 0};
    u8 pixels[640]{};
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    for (u32 x = 0; x < 8; ++x) {
        CHECK_EQ(u32{pixels[2 * x]}, kSpritePixelBase + 1);
        CHECK_EQ(u32{pixels[2 * x + 1]}, kSpritePixelBase + 1);
    }
    CHECK_EQ(u32{pixels[16]}, 0u);
    CHECK_EQ(u32{pixels[17]}, 0u);

    // A blanked sprite takes no room.
    line.starts[0] = SpriteStart{0x90, 0x0000, 0x0000, 0, 0};
    const PlaneSpan span = sprite_span(line);
    CHECK_EQ(span.first, span.stop);
}

// The sprites show in the window DIWHIGH gives, as the planes do.
void sprites_follow_diwhigh() {
    for (const Chipset chipset : {Chipset::Ocs, Chipset::Ecs, Chipset::Aga}) {
        Rig r;
        r.chips.set_chipset(chipset);
        r.enable_sprite_dma();
        r.put(0x2000, {0x2840, 0x3000, 0xFFFF, 0x0000, 0xFFFF, 0x0000, 0xFFFF, 0x0000,
                       0xFFFF, 0x0000, 0xFFFF, 0x0000, 0xFFFF, 0x0000, 0xFFFF, 0x0000,
                       0xFFFF, 0x0000});
        put_prefix(r);
        // The start's H8 and the stop's, the stop's V8: from 0x181 to 0x1C1,
        // lines 0x2C to 0x12B.
        put_moves(r, {0x01E4, 0x2138, 0x0120, 0x0000, 0x0122, 0x2000, 0xFFFF, 0xFFFE});
        r.run();
        CHECK_EQ(r.frame->sprites[0x2C].count, 1u);
        CHECK_EQ(u32{r.frame->sprites[0x2C].window_start},
                 chipset == Chipset::Ocs ? 0x81u : 0x181u);
        CHECK_EQ(u32{r.frame->sprites[0x2C].window_stop}, 0x1C1u);
        CHECK_EQ(u32{r.frame->sprites[0x2C].window_start_fine},
                 chipset == Chipset::Aga ? 3u : 0u);
        CHECK_EQ(u32{r.frame->sprites[0x2C].window_stop_fine}, 0u);
    }
}

// A fine window edge cuts a sprite between two high resolution columns: a
// column shows a sprite pixel of either half that lies inside.
void sprites_stop_at_the_fine_window_edges() {
    SpriteLine line{};
    line.count = 1;
    line.window_start = 0x81;
    line.window_stop = 0x83;
    line.palette[1] = 0xFF0000;
    line.starts[0] = SpriteStart{0x80, 0xFFFF, 0x0000, 0, 0};
    const auto shown = [&line](u8 start_fine, u8 stop_fine) {
        line.window_start_fine = start_fine;
        line.window_stop_fine = stop_fine;
        u8 pixels[6]{};
        add_sprite_pixels(line, 0x81 * 2, 6, pixels);
        u32 columns = 0;
        for (u32 x = 0; x < 6; ++x) {
            if (u32{pixels[x]} == kSpritePixelBase + 1) {
                columns |= 1u << x;
            }
        }
        return columns;
    };
    CHECK_EQ(shown(0, 0), 0x0Fu);
    CHECK_EQ(shown(1, 0), 0x0Fu);
    CHECK_EQ(shown(2, 0), 0x0Eu);
    CHECK_EQ(shown(3, 0), 0x0Eu);
    CHECK_EQ(shown(0, 1), 0x1Fu);
    CHECK_EQ(shown(0, 3), 0x3Fu);
}

std::unique_ptr<CopperFrame> priority_frame(u16 bplcon2) {
    Rig r;
    r.chips.write_word(CustomChips::DMACON,
                       CustomChips::kSetClear | CustomChips::kDmaEnable |
                           CustomChips::kCopperDma | kBitplaneDma | CustomChips::kSpriteDma);
    r.put(kList, {0x0100, 0x1200, 0x008E, 0x2C81, 0x0090, 0x2CC1, 0x0180, 0x0000,
                  0x0092, 0x0038, 0x0094, 0x00D0, 0x0108, 0x0000, 0x00E0, 0x0000,
                  0x00E2, 0x4000, 0x0182, 0x0888, 0x01A2, 0x0F00, 0x01AA, 0x00F0,
                  0x0104, bplcon2, 0x0120, 0x0000, 0x0122, 0x2000, 0x0128, 0x0000,
                  0x012A, 0x2100, 0xFFFF, 0xFFFE});
    r.put(0x2000, {0x2C40, 0x2D00, 0xFFFF, 0x0000, 0x0000, 0x0000});
    r.put(0x2100, {0x2C48, 0x2D00, 0xFFFF, 0x0000, 0x0000, 0x0000});
    for (u32 i = 0; i < 40; ++i) {
        r.memory[0x4000 + i] = 0xFF;
    }
    r.run();
    return std::move(r.frame);
}

void priority_puts_pairs_in_front_of_or_behind_the_playfield() {
    const auto behind = priority_frame(0x0000);
    const std::vector<u32> behind_row = row_of(*behind, 0x2C);
    CHECK_EQ(behind_row[0], 0x888888u);
    CHECK_EQ(behind_row[16], 0x888888u);

    const auto one = priority_frame(0x0008);
    const std::vector<u32> one_row = row_of(*one, 0x2C);
    CHECK_EQ(one_row[0], 0xFF0000u);
    CHECK_EQ(one_row[16], 0x888888u);

    const auto two = priority_frame(0x0010);
    const std::vector<u32> two_row = row_of(*two, 0x2C);
    CHECK_EQ(two_row[0], 0xFF0000u);
    CHECK_EQ(two_row[16], 0x00FF00u);

    const auto seven = priority_frame(0x0038);
    const std::vector<u32> seven_row = row_of(*seven, 0x2C);
    CHECK_EQ(seven_row[0], 0xFF0000u);
    CHECK_EQ(seven_row[16], 0x00FF00u);

    // A playfield pixel of colour 0 is behind every sprite, whatever the code.
    SpriteLine line{};
    line.count = 1;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.palette[1] = 0xFF0000;
    line.starts[0] = SpriteStart{0x80, 0xFFFF, 0x0000, 0, 0};
    u8 pixels[640]{};
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    CHECK_EQ(u32{pixels[0]}, kSpritePixelBase + 1);
}

// Each playfield meets the sprite pairs by its own BPLCON2 code.
void dual_playfields_keep_their_own_sprite_priority() {
    SpriteLine line{};
    line.count = 1;
    line.dual = true;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.palette[1] = 0xFF0000;
    line.starts[0] = SpriteStart{0x80, 0xFFFF, 0x0000, 0, 0};

    u8 pixels[640];
    const auto draw = [&] {
        __builtin_memset(pixels, 0, sizeof pixels);
        pixels[0] = pixels[1] = 3;
        pixels[2] = pixels[3] = 17;
        add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    };
    line.front_pairs1 = 0;
    line.front_pairs2 = 0;
    draw();
    CHECK_EQ(u32{pixels[0]}, 3u);
    CHECK_EQ(u32{pixels[2]}, 17u);
    line.front_pairs1 = 1;
    draw();
    CHECK_EQ(u32{pixels[0]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{pixels[1]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{pixels[2]}, 17u);
    line.front_pairs1 = 0;
    line.front_pairs2 = 1;
    draw();
    CHECK_EQ(u32{pixels[0]}, 3u);
    CHECK_EQ(u32{pixels[2]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{pixels[3]}, kSpritePixelBase + 1);
}

std::unique_ptr<CopperFrame> dual_priority_frame(u16 bplcon2) {
    Rig r;
    r.chips.write_word(CustomChips::DMACON,
                       CustomChips::kSetClear | CustomChips::kDmaEnable |
                           CustomChips::kCopperDma | kBitplaneDma | CustomChips::kSpriteDma);
    r.put(kList, {0x0100, 0x2600, 0x008E, 0x2C81, 0x0090, 0x2CC1, 0x0180, 0x0000,
                  0x0092, 0x0038, 0x0094, 0x00D0, 0x0108, 0x0000, 0x010A, 0x0000,
                  0x00E0, 0x0000, 0x00E2, 0x4000, 0x00E4, 0x0000, 0x00E6, 0x4200,
                  0x0182, 0x0F00, 0x0192, 0x000F, 0x01A2, 0x00F0, 0x0104, bplcon2,
                  0x0120, 0x0000, 0x0122, 0x2000, 0xFFFF, 0xFFFE});
    r.put(0x2000, {0x2C40, 0x2D00, 0xFFFF, 0x0000, 0x0000, 0x0000});
    r.put(0x4000, {0x8000});
    r.put(0x4200, {0x4000});
    r.run();
    return std::move(r.frame);
}

void a_sprite_meets_each_dual_playfield_apart() {
    const auto both_behind = dual_priority_frame(0x0000);
    CHECK_EQ(row_of(*both_behind, 0x2C)[0], 0xFF0000u);
    CHECK_EQ(row_of(*both_behind, 0x2C)[1], 0x0000FFu);
    const auto over_one = dual_priority_frame(0x0001);
    CHECK_EQ(row_of(*over_one, 0x2C)[0], 0x00FF00u);
    CHECK_EQ(row_of(*over_one, 0x2C)[1], 0x0000FFu);
    const auto over_two = dual_priority_frame(0x0008);
    CHECK_EQ(row_of(*over_two, 0x2C)[0], 0xFF0000u);
    CHECK_EQ(row_of(*over_two, 0x2C)[1], 0x00FF00u);
    const auto over_both = dual_priority_frame(0x0009);
    CHECK_EQ(row_of(*over_both, 0x2C)[0], 0x00FF00u);
    CHECK_EQ(row_of(*over_both, 0x2C)[1], 0x00FF00u);
}

void attached_pairs_take_fifteen_colours() {
    SpriteLine line{};
    line.count = 2;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.palette[3] = 0x0000FF;
    line.palette[4] = 0xFF0000;
    line.palette[7] = 0xAABBCC;
    line.starts[0] = SpriteStart{0x80, 0x8000, 0x8000, 0, 1};
    line.starts[1] = SpriteStart{0x80, 0xC000, 0x0000, 1, 1};

    u8 pixels[640]{};
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    CHECK_EQ(u32{pixels[0]}, kSpritePixelBase + 7);
    CHECK_EQ(u32{pixels[2]}, kSpritePixelBase + 4);

    line.starts[0].attached = 0;
    line.starts[1].attached = 0;
    __builtin_memset(pixels, 0, sizeof pixels);
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    CHECK_EQ(u32{pixels[0]}, kSpritePixelBase + 3);
    CHECK_EQ(u32{pixels[2]}, kSpritePixelBase + 1);

    line.starts[0].attached = 1;
    line.starts[1].attached = 1;
    CopperLine copper{};
    copper.count = 1;
    const BitplaneLine planes{};
    const DisplayWindow window = display_window(VideoStandard::Pal);
    std::vector<u32> row(window.columns());
    window_row(copper, planes, window, row.data(), line);
    CHECK_EQ(row[0], 0xAABBCCu);
    CHECK_EQ(row[1], 0xAABBCCu);
}

void a_lower_sprite_is_in_front() {
    SpriteLine line{};
    line.count = 2;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.starts[0] = SpriteStart{0x80, 0x8000, 0x0000, 0, 0};
    line.starts[1] = SpriteStart{0x80, 0x8000, 0x8000, 2, 0};

    u8 pixels[640]{};
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    CHECK_EQ(u32{pixels[0]}, kSpritePixelBase + 1);

    line.count = 1;
    line.starts[0] = SpriteStart{0x80, 0x8000, 0x8000, 2, 0};
    __builtin_memset(pixels, 0, sizeof pixels);
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    CHECK_EQ(u32{pixels[0]}, kSpritePixelBase + 7);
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
    r.chips.write_word(CustomChips::BPLCON0, 0x1200);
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

void the_tracker_sees_sprite_changes() {
    auto tracker = std::make_unique<WindowTracker>();
    CopperLine line{};
    line.count = 1;
    const BitplaneLine planes{};
    SpriteLine sprites{};
    sprites.count = 1;
    sprites.window_start = 0x81;
    sprites.window_stop = 0x1C1;
    sprites.palette[1] = 0xFF0000;
    sprites.starts[0] = SpriteStart{0x80, 0x8000, 0x0000, 0, 0};
    CHECK(tracker->changed(1, line, planes, sprites));
    CHECK(!tracker->changed(1, line, planes, sprites));
    sprites.starts[0].data_a = 0x0000;
    CHECK(tracker->changed(1, line, planes, sprites));

    // A line without sprites shows nothing of its palette.
    const SpriteLine first{};
    SpriteLine second{};
    second.palette[1] = 0xFFFFFF;
    CHECK(first == second);
}

void sprite_colours_follow_their_banks() {
    const auto shown = [](Chipset chipset, bool banked) {
        Rig r;
        r.chips.set_chipset(chipset);
        r.enable_sprite_dma();
        r.put(0x2000, {0x2C40, 0x2D00, 0x8000, 0, 0, 0});
        r.put(0x2100, {0x2C48, 0x2D00, 0x8000, 0, 0, 0});
        put_prefix(r);
        put_moves(r, {0x0106, 0x2C00, 0x01A2, 0x0F00, 0x0106, 0x4C00, 0x01A2, 0x00F0,
                      0x0106, 0x0C00, 0x01A2, 0x000F, 0x010C,
                      static_cast<u16>(banked ? 0x0035 : 0x0011), 0x0120, 0, 0x0122, 0x2000,
                      0x0124, 0, 0x0126, 0x2100, 0xFFFF, 0xFFFE});
        r.run();
        const std::vector<u32> row = row_of(r, 0x2C);
        return std::pair<u32, u32>{row[0], row[16]};
    };
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        const std::pair<u32, u32> banked = shown(chipset, true);
        CHECK_EQ(banked.first, 0xFF0000u);
        CHECK_EQ(banked.second, 0x00FF00u);
        const std::pair<u32, u32> same = shown(chipset, false);
        CHECK_EQ(same.first, 0x0000FFu);
        CHECK_EQ(same.second, 0x0000FFu);
    }
    const std::pair<u32, u32> ecs = shown(Chipset::Ecs, true);
    CHECK_EQ(ecs.first, 0x0000FFu);
    CHECK_EQ(ecs.second, 0x0000FFu);
}

void bank_colours_reach_wide_and_fine_sprites() {
    const auto set_up = [](Rig& r, u16 ctl0, u16 con4) {
        r.chips.set_chipset(Chipset::Aga);
        r.enable_sprite_dma();
        r.chips.write_word(CustomChips::FMODE, 0x0004);
        r.put(0x2000, {0x2C40, 0, ctl0, 0, 0x8000, 0, 0, 0});
        r.put(0x2100, {0x2C48, 0, 0x2D00, 0, 0x8000, 0, 0, 0});
        put_prefix(r);
        put_moves(r, {0x0106, 0x2C00, 0x01A2, 0x0F00, 0x0106, 0x4C00, 0x01A2, 0x00F0,
                      0x0106, 0x0C00, 0x01A2, 0x000F, 0x010C, con4, 0x0120, 0, 0x0122,
                      0x2000, 0x0124, 0, 0x0126, 0x2100, 0xFFFF, 0xFFFE});
        r.run();
    };
    {
        Rig r;
        set_up(r, 0x2D00, 0x0035);
        const std::vector<u32> row = row_of(r, 0x2C);
        CHECK_EQ(row[0], 0xFF0000u);
        CHECK_EQ(row[16], 0x00FF00u);
    }
    {
        Rig r;
        set_up(r, 0x2D00, 0x0011);
        const std::vector<u32> row = row_of(r, 0x2C);
        CHECK_EQ(row[0], 0x0000FFu);
        CHECK_EQ(row[16], 0x0000FFu);
    }
    {
        Rig r;
        set_up(r, 0x2D10, 0x0035);
        const std::vector<u32> columns = columns_of(r, 0x2C);
        CHECK_EQ(columns[0], 0u);
        CHECK_EQ(columns[1], 0xFF0000u);
        CHECK_EQ(columns[2], 0xFF0000u);
        CHECK_EQ(columns[3], 0u);
    }
}

void odd_and_attached_sprites_take_the_odd_bank() {
    SpriteLine line{};
    line.count = 2;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.odd_offset = 16;
    line.starts[0] = SpriteStart{0x80, 0x8000, 0x0000, 0, 0};
    line.starts[1] = SpriteStart{0x80, 0x4000, 0x0000, 1, 0};
    u8 pixels[640]{};
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    CHECK_EQ(u32{pixels[0]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{pixels[2]}, kSpritePixelBase + 17);

    line.starts[0].attached = 1;
    line.starts[1].attached = 1;
    line.starts[0].data_a = 0x8000;
    line.starts[1].data_a = 0x8000;
    __builtin_memset(pixels, 0, sizeof pixels);
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    CHECK_EQ(u32{pixels[0]}, kSpritePixelBase + 16 + 5);

    line.palette[16 + 5] = 0xFFFF00;
    CopperLine copper{};
    copper.count = 1;
    const BitplaneLine planes{};
    const DisplayWindow window = display_window(VideoStandard::Pal);
    std::vector<u32> row(window.columns());
    window_row(copper, planes, window, row.data(), line);
    CHECK_EQ(row[0], 0xFFFF00u);

    line.odd_offset = 0;
    line.starts[0].attached = 0;
    line.starts[1].attached = 0;
    line.starts[0].data_a = 0x8000;
    line.starts[1].data_a = 0x4000;
    __builtin_memset(pixels, 0, sizeof pixels);
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    CHECK_EQ(u32{pixels[0]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{pixels[2]}, kSpritePixelBase + 1);

    line.starts[0].attached = 1;
    line.starts[1].attached = 1;
    line.starts[0].data_a = 0x8000;
    line.starts[1].data_a = 0x8000;
    __builtin_memset(pixels, 0, sizeof pixels);
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    CHECK_EQ(u32{pixels[0]}, kSpritePixelBase + 5);
}

void sprite_equality_sees_the_odd_bank() {
    SpriteLine first{};
    first.count = 1;
    first.window_start = 0x81;
    first.window_stop = 0x1C1;
    first.starts[0] = SpriteStart{0x80, 0x8000, 0x0000, 0, 0};
    SpriteLine second = first;
    CHECK(first == second);
    second.odd_offset = 16;
    CHECK(!(first == second));
    first.odd_offset = 16;
    CHECK(first == second);
    second.palette[17] = 0xFF0000;
    CHECK(!(first == second));
    first.odd_offset = 0;
    second.odd_offset = 0;
    CHECK(first == second);
}

void wide_sprites_cut_and_ignore_words_past_their_width() {
    SpriteLine line{};
    line.count = 1;
    line.wide = 1;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.palette[1] = 0xFF0000;
    line.starts[0] = SpriteStart{0x80, 0xFFFF, 0x0000, 0, 0};
    line.starts[0].more_a[0] = 0xFFFF;
    u8 pixels[640]{};
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    CHECK_EQ(u32{pixels[62]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{pixels[63]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{pixels[64]}, 0u);

    line.count = 2;
    line.starts[1] = SpriteStart{0x90, 0x0000, 0x0000, 0, 0};
    __builtin_memset(pixels, 0, sizeof pixels);
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    CHECK_EQ(u32{pixels[30]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{pixels[32]}, 0u);
    CHECK_EQ(u32{pixels[62]}, 0u);

    line.count = 1;
    line.wide = 0;
    __builtin_memset(pixels, 0, sizeof pixels);
    add_sprite_pixels(line, 0x81 * 2, 640, pixels);
    CHECK_EQ(u32{pixels[32]}, 0u);
}

void fine_positions_and_resolutions_place_the_pixels() {
    SpriteLine line{};
    line.count = 1;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.palette[1] = 0xFF0000;
    line.starts[0] = SpriteStart{0x80, 0x8000, 0, 0, 0};
    u8 p[640]{};
    const auto draw = [&] {
        __builtin_memset(p, 0, sizeof p);
        add_sprite_pixels(line, 0x81 * 2, 640, p);
    };

    line.starts[0].fine = 2;
    draw();
    CHECK_EQ(u32{p[0]}, 0u);
    CHECK_EQ(u32{p[1]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{p[2]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{p[3]}, 0u);

    line.starts[0].fine = 1;
    draw();
    CHECK_EQ(u32{p[0]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{p[1]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{p[2]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{p[3]}, 0u);

    line.starts[0].fine = 0;
    line.res = 1;
    line.starts[0].data_a = 0xC000;
    draw();
    CHECK_EQ(u32{p[0]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{p[1]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{p[2]}, 0u);
    line.starts[0].data_a = 0x8000;
    draw();
    CHECK_EQ(u32{p[0]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{p[1]}, 0u);

    line.res = 2;
    line.starts[0].data_a = 0xA000;
    draw();
    CHECK_EQ(u32{p[0]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{p[1]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{p[2]}, 0u);
    line.starts[0].data_a = 0x4000;
    draw();
    CHECK_EQ(u32{p[0]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{p[1]}, 0u);

    line.res = 0;
    line.starts[0].data_a = 0x8000;
    line.starts[0].fine = 2;
    line.window_start = 0x82;
    draw();
    CHECK_EQ(u32{p[1]}, 0u);
    CHECK_EQ(u32{p[2]}, kSpritePixelBase + 1);
    line.window_start = 0x81;
    line.starts[0].fine = 0;

    line.res = 1;
    line.count = 2;
    line.starts[0] = SpriteStart{0x80, 0xFFFF, 0, 0, 0};
    line.starts[1] = SpriteStart{0x84, 0, 0, 0, 0};
    draw();
    for (u32 x = 0; x < 8; ++x) {
        CHECK_EQ(u32{p[x]}, kSpritePixelBase + 1);
    }
    for (u32 x = 8; x < 16; ++x) {
        CHECK_EQ(u32{p[x]}, 0u);
    }
    line.count = 1;
    draw();
    for (u32 x = 0; x < 16; ++x) {
        CHECK_EQ(u32{p[x]}, kSpritePixelBase + 1);
    }
    CHECK_EQ(u32{p[16]}, 0u);

    line.odd_offset = 16;
    line.starts[0] = SpriteStart{0x80, 0x8000, 0, 0, 0};
    line.starts[1] = SpriteStart{0x80, 0x4000, 0, 1, 0};
    line.count = 2;
    draw();
    CHECK_EQ(u32{p[0]}, kSpritePixelBase + 1);
    CHECK_EQ(u32{p[1]}, kSpritePixelBase + 17);

    line = SpriteLine{};
    line.count = 1;
    line.res = 1;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.front_pairs2 = 0;
    line.starts[0] = SpriteStart{0x80, 0x8000, 0, 0, 0};
    u8 playfield[640];
    __builtin_memset(playfield, 1, sizeof playfield);
    u8 codes[640]{};
    add_sprite_codes(line, 0x81 * 2, 640, playfield, codes);
    CHECK_EQ(u32{codes[0]}, 0u);
    line.front_pairs2 = 1;
    __builtin_memset(codes, 0, sizeof codes);
    add_sprite_codes(line, 0x81 * 2, 640, playfield, codes);
    CHECK_EQ(u32{codes[0]}, kSpritePixelBase + 1);
}

void sprite_resolution_and_fine_position_follow_bplcon3_and_sprctl() {
    const auto shown = [](Chipset chipset, u16 con0, u16 con3, u16 ctl) {
        Rig r;
        r.chips.set_chipset(chipset);
        put_prefix(r);
        put_moves(r, {0x0100, con0, 0x0106, con3, 0xFFFF, 0xFFFE});
        r.chips.write_word(CustomChips::SPR0POS, 0x2C40);
        r.chips.write_word(CustomChips::SPR0CTL, ctl);
        r.chips.write_word(CustomChips::SPR0DATB, 0);
        r.chips.write_word(CustomChips::SPR0DATA, 0x8000);
        r.run();
        CHECK_EQ(r.frame->sprites[0x2C].count, 1u);
        return r.frame->sprites[0x2C];
    };

    SpriteLine line = shown(Chipset::Aga, 0x1200, 0x0C00, 0);
    CHECK_EQ(line.res, 0u);
    CHECK_EQ(line.starts[0].fine, 0u);
    CHECK_EQ(line.starts[0].hstart, 0x80u);

    line = shown(Chipset::Aga, 0x1240, 0x0C00, 0);
    CHECK_EQ(line.res, 1u);
    line = shown(Chipset::Aga, 0x1240, 0x0C40, 0);
    CHECK_EQ(line.res, 0u);
    line = shown(Chipset::Aga, 0x1200, 0x0C80, 0);
    CHECK_EQ(line.res, 1u);
    line = shown(Chipset::Aga, 0x1200, 0x0CC0, 0);
    CHECK_EQ(line.res, 2u);
    line = shown(Chipset::Hombre, 0x1200, 0x0CC0, 0);
    CHECK_EQ(line.res, 2u);

    line = shown(Chipset::Aga, 0x1200, 0x0C00, 0x0010);
    CHECK_EQ(line.starts[0].fine, 2u);
    line = shown(Chipset::Aga, 0x1200, 0x0C00, 0x0008);
    CHECK_EQ(line.starts[0].fine, 1u);
    line = shown(Chipset::Aga, 0x1200, 0x0C00, 0x0019);
    CHECK_EQ(line.starts[0].fine, 3u);
    CHECK_EQ(line.starts[0].hstart, 0x81u);

    line = shown(Chipset::Ecs, 0x1240, 0x0CC0, 0x0019);
    CHECK_EQ(line.res, 0u);
    CHECK_EQ(line.starts[0].fine, 0u);
    CHECK_EQ(line.starts[0].hstart, 0x81u);
}

void sprite_span_covers_wide_and_fine_sprites() {
    SpriteLine line{};
    line.count = 1;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.starts[0] = SpriteStart{0x80, 0x8000, 0x0000, 0, 0};
    PlaneSpan span = sprite_span(line);
    CHECK_EQ(span.first, 0x81u);
    CHECK_EQ(span.stop, 0x91u);

    line.wide = 2;
    span = sprite_span(line);
    CHECK_EQ(span.first, 0x81u);
    CHECK_EQ(span.stop, 0xC1u);
    line.wide = 0;

    line.res = 1;
    span = sprite_span(line);
    CHECK_EQ(span.first, 0x81u);
    CHECK_EQ(span.stop, 0x89u);

    line.res = 2;
    span = sprite_span(line);
    CHECK_EQ(span.first, 0x81u);
    CHECK_EQ(span.stop, 0x85u);

    line.starts[0].fine = 3;
    span = sprite_span(line);
    CHECK_EQ(span.first, 0x81u);
    CHECK_EQ(span.stop, 0x86u);
    line.starts[0].fine = 0;
    line.res = 0;

    line.wide = 2;
    line.starts[0].data_a = 0;
    line.starts[0].more_b[2] = 1;
    span = sprite_span(line);
    CHECK_EQ(span.first, 0x81u);
    CHECK_EQ(span.stop, 0xC1u);

    line.wide = 0;
    span = sprite_span(line);
    CHECK_EQ(span.first, span.stop);
}

void sprite_equality_sees_width_resolution_and_fine_bits() {
    SpriteLine first{};
    first.count = 1;
    first.window_start = 0x81;
    first.window_stop = 0x1C1;
    first.starts[0] = SpriteStart{0x80, 0x8000, 0x0000, 0, 0};
    SpriteLine second = first;
    CHECK(first == second);
    second.wide = 1;
    CHECK(!(first == second));
    first.wide = 1;
    CHECK(first == second);
    second.starts[0].more_a[0] = 1;
    CHECK(!(first == second));
    second.starts[0].more_a[0] = 0;
    CHECK(first == second);
    second.res = 2;
    CHECK(!(first == second));
    second.res = 0;
    CHECK(first == second);
    second.starts[0].fine = 1;
    CHECK(!(first == second));
}

void sprites_in_the_border_need_the_overscan_window() {
    Rig r;
    put_prefix(r, 0x2C58);
    put_moves(r, {0xFFFF, 0xFFFE});
    r.chips.write_word(CustomChips::SPR0POS, 0x2C30);
    r.chips.write_word(CustomChips::SPR0CTL, 0x0000);
    r.chips.write_word(CustomChips::SPR0DATB, 0x0000);
    r.chips.write_word(CustomChips::SPR0DATA, 0x8000);
    r.run();
    CHECK(needs_overscan(*r.frame, VideoStandard::Pal));

    // The normal window clips the sprite away.
    r.put(kList + 6, {0x2C81});
    r.run();
    CHECK(!needs_overscan(*r.frame, VideoStandard::Pal));
}

void border_sprites_need_ecsena_and_no_border_blank() {
    struct Shown {
        u32 count;
        bool overscan;
        u16 window_start;
        u16 window_stop;
    };
    const auto shown = [](Chipset chipset, u16 con0, u16 con3) {
        Rig r;
        r.chips.set_chipset(chipset);
        put_prefix(r);
        put_moves(r, {0x0100, con0, 0x0106, con3, 0xFFFF, 0xFFFE});
        r.chips.write_word(CustomChips::SPR0POS, 0x2C30);
        r.chips.write_word(CustomChips::SPR0CTL, 0);
        r.chips.write_word(CustomChips::SPR0DATB, 0);
        r.chips.write_word(CustomChips::SPR0DATA, 0x8000);
        r.run();
        return Shown{r.frame->sprites[0x20].count,
                     needs_overscan(*r.frame, VideoStandard::Pal),
                     r.frame->sprites[0x2C].window_start,
                     r.frame->sprites[0x2C].window_stop};
    };

    Shown line = shown(Chipset::Aga, 0x0201, 0x0C02);
    CHECK_EQ(line.count, 1u);
    CHECK(line.overscan);
    CHECK_EQ(line.window_start, 0u);
    CHECK_EQ(line.window_stop, 0x200u);

    line = shown(Chipset::Hombre, 0x0201, 0x0C02);
    CHECK_EQ(line.count, 1u);
    CHECK(line.overscan);

    line = shown(Chipset::Aga, 0x0201, 0x0C22);
    CHECK_EQ(line.count, 0u);
    CHECK(!line.overscan);

    line = shown(Chipset::Aga, 0x0200, 0x0C02);
    CHECK_EQ(line.count, 0u);
    CHECK(!line.overscan);

    line = shown(Chipset::Ecs, 0x0201, 0x0C02);
    CHECK_EQ(line.count, 0u);
    CHECK(!line.overscan);
}

// Denise shows a sprite inside the window only once the line's bitplane
// DMA has written BPL1DAT: on a line that fetches no planes, for want of
// planes in BPLCON0 or of BPLEN, the sprite DMA goes on but nothing shows.
// Border sprites show on such lines too. A program that blanks its picture
// between scenes by writing BPLCON0 without planes into its list hides its
// sprites with it.
void sprites_show_only_on_lines_that_fetch_planes() {
    const auto starts = [](Chipset chipset, u16 dma_clear, u16 con3,
                           std::initializer_list<u16> moves) {
        Rig r;
        r.chips.set_chipset(chipset);
        r.enable_sprite_dma();
        if (dma_clear != 0) {
            r.chips.write_word(CustomChips::DMACON, dma_clear);
        }
        // From line 0x30 to 0x50.
        std::vector<u16> sprite{0x3040, 0x5000};
        for (u32 i = 0; i < 0x20; ++i) {
            sprite.push_back(0x8000);
            sprite.push_back(0x0000);
        }
        sprite.push_back(0);
        sprite.push_back(0);
        for (u32 i = 0; i < sprite.size(); ++i) {
            r.put(0x2000 + 2 * i, {sprite[i]});
        }
        put_prefix(r);
        std::vector<u16> list{0x0120, 0x0000, 0x0122, 0x2000, 0x0106, con3};
        list.insert(list.end(), moves);
        list.push_back(0xFFFF);
        list.push_back(0xFFFE);
        for (u32 i = 0; i < list.size(); ++i) {
            r.put(kList + kPrefixBytes + 2 * i, {list[i]});
        }
        r.run();
        std::vector<u32> lines;
        for (u32 line = 0x30; line < 0x50; ++line) {
            lines.push_back(r.frame->sprites[line].count);
        }
        return lines;
    };
    const auto all = [](const std::vector<u32>& lines, u32 count) {
        for (const u32 n : lines) {
            CHECK_EQ(n, count);
        }
    };

    // The prefix's one plane.
    all(starts(Chipset::Aga, 0, 0x0C00, {}), 1);
    // No planes, as from line 0x40 on.
    all(starts(Chipset::Aga, 0, 0x0C00, {0x0100, 0x0201}), 0);
    all(starts(Chipset::Ecs, 0, 0x0C00, {0x0100, 0x0200}), 0);
    const std::vector<u32> split = starts(Chipset::Aga, 0, 0x0C00, {0x4007, 0xFFFE, 0x0100, 0x0201});
    CHECK_EQ(split[0x0F], 1u);
    CHECK_EQ(split[0x11], 0u);
    // Planes without BPLEN.
    all(starts(Chipset::Aga, kBitplaneDma, 0x0C00, {}), 0);
    // Border sprites show without planes.
    all(starts(Chipset::Aga, 0, 0x0C02, {0x0100, 0x0201}), 1);
    // BRDRBLNK takes border sprites away.
    all(starts(Chipset::Aga, 0, 0x0C22, {0x0100, 0x0201}), 0);
}

}  // namespace

int main() {
    sprite_positions_decode();
    dma_shows_a_sprite_from_its_start_to_its_stop();
    thirty_two_pixel_sprites_fetch_aligned_long_words();
    sixty_four_pixel_sprites_fetch_eight_bytes();
    scan_doubled_sprites_fetch_every_other_line();
    no_sprite_dma_without_spren();
    the_control_words_come_on_line_25_in_pal_and_20_in_ntsc();
    a_reused_channel_shows_its_second_sprite();
    manual_sprites_repeat_until_disarmed();
    a_position_rewritten_in_the_line_shows_the_sprite_twice();
    a_later_start_cuts_the_one_before();
    sprites_show_only_inside_the_window();
    sprites_follow_diwhigh();
    sprites_stop_at_the_fine_window_edges();
    priority_puts_pairs_in_front_of_or_behind_the_playfield();
    dual_playfields_keep_their_own_sprite_priority();
    a_sprite_meets_each_dual_playfield_apart();
    attached_pairs_take_fifteen_colours();
    a_lower_sprite_is_in_front();
    an_early_fetch_takes_the_last_sprites();
    a_static_frame_shows_a_manual_sprite();
    the_tracker_sees_sprite_changes();
    sprite_colours_follow_their_banks();
    bank_colours_reach_wide_and_fine_sprites();
    odd_and_attached_sprites_take_the_odd_bank();
    sprite_equality_sees_the_odd_bank();
    wide_sprites_cut_and_ignore_words_past_their_width();
    fine_positions_and_resolutions_place_the_pixels();
    sprite_resolution_and_fine_position_follow_bplcon3_and_sprctl();
    sprite_span_covers_wide_and_fine_sprites();
    sprite_equality_sees_width_resolution_and_fine_bits();
    sprites_in_the_border_need_the_overscan_window();
    border_sprites_need_ecsena_and_no_border_blank();
    sprites_show_only_on_lines_that_fetch_planes();
    return check::finish("test_sprites");
}
