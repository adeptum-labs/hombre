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

#include "hardware/address_map.hpp"
#include "hardware/copper.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

constexpr u32 kList = 0x1000;
constexpr u16 kRed = 0x0F00;
constexpr u16 kBlue = 0x000F;
constexpr u16 kGreen = 0x00F0;

struct Rig {
    std::vector<u8> memory;
    CustomChips chips{};
    std::unique_ptr<CopperFrame> frame = std::make_unique<CopperFrame>();

    explicit Rig(u32 bytes = 0x10000) : memory(bytes) {
        chips.reset();
        chips.write_word(CustomChips::DMACON, CustomChips::kSetClear | CustomChips::kDmaEnable |
                                                  CustomChips::kCopperDma);
        point_cop1lc(kList);
    }

    void point_cop1lc(u32 at) {
        chips.write_word(CustomChips::COP1LCH, static_cast<u16>(at >> 16));
        chips.write_word(CustomChips::COP1LCL, static_cast<u16>(at));
    }

    // Puts the words at at, big-endian.
    void put(u32 at, std::initializer_list<u16> words) {
        for (u16 word : words) {
            memory[at] = static_cast<u8>(word >> 8);
            memory[at + 1] = static_cast<u8>(word);
            at += 2;
        }
    }

    void run(const StandardTiming& timing = kNtscTiming) {
        run_copper_frame(CopperMemory{memory.data(), static_cast<u32>(memory.size())}, chips,
                         timing, *frame);
    }

    u16 at(u32 line, u32 hpos) const { return frame->line[line].colour_at(hpos); }
};

// The visible part of a line, from colour clock 0x40 on.
constexpr u32 kVisible = 0x60;

void an_empty_list_keeps_the_colour_the_register_holds() {
    Rig r;
    r.chips.write_word(CustomChips::COLOR00, 0x0123);
    r.put(kList, {0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.frame->lines, 263u);
    CHECK_EQ(r.at(0, 0), 0x0123u);
    CHECK_EQ(r.at(262, 0xE2), 0x0123u);
    CHECK_EQ(r.frame->line[100].count, 1u);
}

// A bar: black down to line 0x2C, red to line 0x30, then black. The
// registers keep the last colour written, which the next frame starts with.
void wait_and_move_make_a_bar() {
    Rig r;
    r.put(kList, {0x0100, 0x0200, 0x0180, 0x0000, 0x2C07, 0xFFFE, 0x0180, kRed, 0x3007, 0xFFFE,
                  0x0180, kGreen, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.chips.bplcon0(), 0x0200u);
    CHECK_EQ(r.at(0x2B, kVisible), 0u);
    CHECK_EQ(r.at(0x2C, 0x04), 0u);
    CHECK_EQ(r.at(0x2C, kVisible), kRed);
    CHECK_EQ(r.at(0x2F, 0), kRed);
    CHECK_EQ(r.at(0x2F, 0xE2), kRed);
    CHECK_EQ(r.at(0x30, kVisible), kGreen);
    CHECK_EQ(r.at(0x100, kVisible), kGreen);
    CHECK_EQ(r.chips.colour(0), kGreen);
    // The change on line 0x2C comes just after the wait's position.
    const CopperLine& line = r.frame->line[0x2C];
    CHECK_EQ(line.count, 2u);
    CHECK(line.segments[1].hpos >= 0x06 && line.segments[1].hpos < 0x10);
}

// After a wait for the end of line 255 the copper compares the low eight
// bits of the line: a wait for 0x10 then means line 0x110.
void lines_past_255_need_a_wait_for_line_255() {
    Rig r;
    r.put(kList, {0xFFDF, 0xFFFE, 0x1007, 0xFFFE, 0x0180, kBlue, 0xFFFF, 0xFFFE});
    r.run(kPalTiming);
    CHECK_EQ(r.frame->lines, 313u);
    CHECK_EQ(r.at(0x10F, kVisible), 0u);
    CHECK_EQ(r.at(0x110, kVisible), kBlue);
    CHECK_EQ(r.at(0x10, kVisible), 0u);
}

// A wait for a place already passed ends at once.
void a_wait_already_passed_ends_at_once() {
    Rig r;
    r.put(kList, {0x4007, 0xFFFE, 0x2007, 0xFFFE, 0x0180, kRed, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.at(0x3F, kVisible), 0u);
    CHECK_EQ(r.at(0x40, kVisible), kRed);
}

// The loop of the Hardware Reference Manual's kind: with the vertical bits
// masked, each pass waits for places on the line it is on, and SKIP ends the
// loop from line 0xC0 on.
void a_masked_loop_repeats_on_every_line() {
    Rig r;
    const u32 loop = kList + 12;
    r.put(kList, {0x0084, 0x0000, 0x0086, static_cast<u16>(loop), 0x8007, 0xFFFE});
    r.put(loop, {0x8051, 0x80FE, 0x0180, kRed, 0x8071, 0x80FE, 0x0180, kBlue, 0x80D1, 0x80FE,
                 0x0180, 0x0000, 0x80DF, 0x80FE, 0xC001, 0xFF01, 0x008A, 0x0000, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.at(0x90, 0x60), kRed);
    CHECK_EQ(r.at(0x90, 0x80), kBlue);
    CHECK_EQ(r.at(0x90, 0xD8), 0u);
    CHECK_EQ(r.at(0xB0, 0x60), kRed);
    CHECK_EQ(r.at(0xC5, 0x60), 0u);
    CHECK_EQ(r.at(0x7F, 0x60), 0u);
}

// SKIP drops the next MOVE when the beam has passed its place, and only then.
void skip_drops_the_next_move_once_passed() {
    Rig r;
    r.put(kList, {0x2007, 0xFFFE, 0x1001, 0xFFFF, 0x0180, kRed, 0x6001, 0xFFFF, 0x0180, kBlue,
                  0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.at(0x20, kVisible), kBlue);
    CHECK_EQ(r.chips.colour(0), kBlue);
}

// COPJMP2 continues at COP2LC; COP2LC keeps its value for the next frame.
void copjmp2_jumps_to_cop2lc() {
    Rig r;
    const u32 other = 0x3000;
    r.put(kList, {0x0084, 0x0000, 0x0086, static_cast<u16>(other), 0x008A, 0x0000, 0x0180, kRed,
                  0xFFFF, 0xFFFE});
    r.put(other, {0x0180, kGreen, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.at(0, kVisible), kGreen);
    CHECK_EQ(r.chips.cop2lc(), other);
}

// A list that jumps to itself for ever ends with the frame, within the cap.
void an_endless_list_ends_with_the_frame() {
    Rig r;
    r.put(kList, {0x0180, kRed, 0x0180, kBlue, 0x0088, 0x0000});
    r.run();
    CHECK(r.frame->instructions <= kCopperMaxInstructions);
    CHECK(r.frame->instructions > 1000u);
    CHECK_EQ(r.frame->line[100].count, kCopperMaxSegments);
    // More changes than a line keeps: the last one still ends the line, and
    // the next line starts with it.
    const u16 last = r.at(100, 0xE2);
    CHECK(last == kRed || last == kBlue);
    CHECK_EQ(r.frame->line[101].segments[0].rgb, last);
}

// The copper writes the display registers as the processor does, with the
// masks of the chips.
void copper_writes_display_registers_with_their_masks() {
    Rig r;
    r.put(kList, {0x0092, 0xFFFF, 0x0094, 0x1234, 0x0102, 0xFFFF, 0x0104, 0xFFFF,
                  0x0108, 0xFFFF, 0x010A, 0x0005, 0x01DC, 0xFFFF,
                  0x00E0, 0x0001, 0x00E2, 0x2345, 0x00E4, 0x0002, 0x00E6, 0x2347,
                  0x00E8, 0x0003, 0x00EA, 0x2349, 0x00EC, 0x0004, 0x00EE, 0x234B,
                  0x00F0, 0x0005, 0x00F2, 0x234D, 0x00F4, 0x0006, 0x00F6, 0x234F,
                  0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.chips.ddfstrt(), 0x00FCu);
    CHECK_EQ(r.chips.ddfstop(), 0x0034u);
    CHECK_EQ(r.chips.bplcon1(), 0x00FFu);
    CHECK_EQ(r.chips.bplcon2(), 0x7CFFu);
    CHECK_EQ(r.chips.bpl1mod(), 0xFFFEu);
    CHECK_EQ(r.chips.bpl2mod(), 0x0004u);
    CHECK_EQ(r.chips.beamcon0(), 0x1FFFu);
    for (u32 plane = 0; plane < CustomChips::kBitplanes; ++plane) {
        const u32 low = (0x2345u + plane * 2) & CustomChips::kPointerMask;
        CHECK_EQ(r.chips.bplpt(plane), (plane + 1) << 16 | low);
    }
}

// Registers below 0x80 need the danger bit: without it the copper stops.
void protected_registers_stop_the_copper() {
    Rig r;
    r.put(kList, {0x0040, 0x09F0, 0x0180, kRed, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.at(0, kVisible), 0u);
    CHECK_EQ(r.chips.colour(0), 0u);

    r.chips.write_word(CustomChips::COPCON, CustomChips::kCopperDanger);
    r.run();
    CHECK_EQ(r.at(0, kVisible), kRed);
}

// A MOVE that turns copper DMA off ends the copper for the frame.
void turning_copper_dma_off_stops_it() {
    Rig r;
    r.put(kList, {0x0096, CustomChips::kCopperDma, 0x0180, kRed, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.chips.colour(0), 0u);
    CHECK(!r.chips.copper_dma_on());
}

// Fetches stay inside chip memory and out of the hardware's addresses.
void fetches_outside_chip_memory_stop_the_copper() {
    Rig r;
    r.put(r.memory.size() - 2, {0x0180});
    r.point_cop1lc(static_cast<u32>(r.memory.size() - 2));
    r.run();
    CHECK_EQ(r.chips.colour(0), 0u);
    r.point_cop1lc(0xFFFFFFF0u);
    r.run();
    CHECK_EQ(r.chips.colour(0), 0u);
    // An odd address is no instruction either.
    r.put(kList + 1, {0x0180, kRed});
    r.point_cop1lc(kList + 1);
    r.run();
    CHECK_EQ(r.chips.colour(0), 0u);

    Rig big(kHardwareStart + 0x100);
    big.put(kHardwareStart, {0x0180, kRed, 0xFFFF, 0xFFFE});
    big.point_cop1lc(kHardwareStart);
    big.run();
    CHECK_EQ(big.chips.colour(0), 0u);
    // A list running into the hardware's addresses stops there.
    big.put(kHardwareStart - 4, {0x0180, kBlue});
    big.point_cop1lc(kHardwareStart - 4);
    big.run();
    CHECK_EQ(big.chips.colour(0), kBlue);
}

// The window of a standard and the colours of a row of its pixels.
void a_window_row_shows_the_line_colours() {
    CHECK_EQ(display_window(VideoStandard::Ntsc).first_line, 0x2Cu);
    CHECK_EQ(display_window(VideoStandard::Ntsc).height, 200u);
    CHECK_EQ(display_window(VideoStandard::Pal).height, 256u);
    CopperLine line{};
    line.count = 2;
    line.segments[0] = CopperSegment{0, 0x0F00};
    line.segments[1] = CopperSegment{0x90, 0x00F8};
    u32 row[kWindowWidth]{};
    window_row(line, row);
    CHECK_EQ(row[0], 0xFF0000u);
    // Pixel x shows colour clock (0x81 + x) / 2: 0x90 is pixel 0x9F.
    CHECK_EQ(row[0x9E], 0xFF0000u);
    CHECK_EQ(row[0x9F], 0x00FF88u);
    CHECK_EQ(row[kWindowWidth - 1], 0x00FF88u);
}

// Only the lines that differ from those drawn before count as changed.
void the_tracker_reports_changed_lines() {
    WindowTracker tracker;
    CopperLine black{};
    black.count = 1;
    CopperLine red = black;
    red.segments[0].rgb = kRed;
    CHECK(tracker.changed(0, black));
    CHECK(!tracker.changed(0, black));
    CHECK(tracker.changed(0, red));
    CHECK(!tracker.changed(0, red));
    CHECK(tracker.changed(5, red));
    tracker.invalidate();
    CHECK(tracker.changed(0, red));
}

}  // namespace

int main() {
    an_empty_list_keeps_the_colour_the_register_holds();
    wait_and_move_make_a_bar();
    lines_past_255_need_a_wait_for_line_255();
    a_wait_already_passed_ends_at_once();
    a_masked_loop_repeats_on_every_line();
    skip_drops_the_next_move_once_passed();
    copjmp2_jumps_to_cop2lc();
    an_endless_list_ends_with_the_frame();
    copper_writes_display_registers_with_their_masks();
    protected_registers_stop_the_copper();
    turning_copper_dma_off_stops_it();
    fetches_outside_chip_memory_stop_the_copper();
    a_window_row_shows_the_line_colours();
    the_tracker_reports_changed_lines();
    return check::finish("test_copper");
}
