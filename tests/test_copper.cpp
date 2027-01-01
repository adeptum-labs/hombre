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

#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "address_map.hpp"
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

    void run_with_marks(bool on, const StandardTiming& timing = kNtscTiming) {
        CopperBeam beam;
        beam.honour_field_marks(on);
        beam.start(CopperMemory{memory.data(), static_cast<u32>(memory.size())}, chips, timing,
                   *frame, 0);
        beam.finish();
    }

    u16 at(u32 line, u32 hpos) const { return rgb12_of(frame->line[line].colour_at(hpos)); }
    u32 rgb_at(u32 line, u32 hpos) const { return frame->line[line].colour_at(hpos); }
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
    CHECK_EQ(rgb12_of(r.frame->line[101].segments[0].rgb), last);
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
    for (u32 plane = 0; plane < CustomChips::kOcsBitplanes; ++plane) {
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

// An OCS copper never writes below the blitter's registers, danger bit or
// not; an ECS one may with the bit set.
void the_ocs_copper_keeps_out_of_the_lowest_registers() {
    Rig r;
    r.chips.set_chipset(Chipset::Ocs);
    r.chips.write_word(CustomChips::COPCON, CustomChips::kCopperDanger);
    r.put(kList, {0x0020, 0x0000, 0x0180, kRed, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.at(0, kVisible), 0u);
    r.put(kList, {0x0040, 0x09F0, 0x0180, kRed, 0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.at(0, kVisible), kRed);

    Rig ecs;
    ecs.chips.write_word(CustomChips::COPCON, CustomChips::kCopperDanger);
    ecs.put(kList, {0x0020, 0x0000, 0x0180, kRed, 0xFFFF, 0xFFFE});
    ecs.run();
    CHECK_EQ(ecs.at(0, kVisible), kRed);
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

// The window of a standard and the colours of a row of its pixels, two
// columns to a low resolution pixel.
void a_window_row_shows_the_line_colours() {
    const DisplayWindow ntsc = display_window(VideoStandard::Ntsc);
    CHECK_EQ(ntsc.first_line, 0x2Cu);
    CHECK_EQ(ntsc.height, 200u);
    CHECK_EQ(ntsc.left, 0x81u);
    CHECK_EQ(ntsc.columns(), 640u);
    CHECK_EQ(display_window(VideoStandard::Pal).height, 256u);
    const DisplayWindow over = display_window(VideoStandard::Pal, true);
    CHECK_EQ(over.first_line, 0x1Au);
    CHECK_EQ(over.first_line + over.height, 0x138u);
    CHECK_EQ(over.left, 0x58u);
    CHECK_EQ(over.columns(), 768u);
    CHECK_EQ(display_window(VideoStandard::Ntsc, true).first_line, 0x15u);
    CopperLine line{};
    line.count = 2;
    line.segments[0] = CopperSegment{0, rgb12(0x0F00)};
    line.segments[1] = CopperSegment{0x90, rgb12(0x00F8)};
    const BitplaneLine none{};
    u32 row[kMaxWindowColumns]{};
    window_row(line, none, ntsc, row);
    CHECK_EQ(row[0], 0xFF0000u);
    // Pixel x shows colour clock (0x81 + x) / 2: 0x90 is pixel 0x9F, which
    // starts at column 0x13E.
    CHECK_EQ(row[0x13D], 0xFF0000u);
    CHECK_EQ(row[0x13E], 0x00FF88u);
    CHECK_EQ(row[639], 0x00FF88u);
    window_row(line, none, over, row);
    CHECK_EQ(row[0], 0xFF0000u);
    CHECK_EQ(row[2 * (0x120 - 0x58) - 1], 0xFF0000u);
    CHECK_EQ(row[2 * (0x120 - 0x58)], 0x00FF88u);
}

// Only the lines that differ from those drawn before count as changed.
void the_tracker_reports_changed_lines() {
    auto tracker = std::make_unique<WindowTracker>();
    CopperLine black{};
    black.count = 1;
    CopperLine red = black;
    red.segments[0].rgb = rgb12(kRed);
    const BitplaneLine none{};
    CHECK(tracker->changed(0, black, none));
    CHECK(!tracker->changed(0, black, none));
    CHECK(tracker->changed(0, red, none));
    CHECK(!tracker->changed(0, red, none));
    CHECK(tracker->changed(5, red, none));
    tracker->invalidate();
    CHECK(tracker->changed(0, red, none));
    CHECK_EQ(WindowTracker::kMaxRows, 2u * kCopperMaxLines);
    CHECK(tracker->changed(kCopperMaxLines, red, none));
    CHECK(!tracker->changed(kCopperMaxLines, red, none));
    CHECK(tracker->changed(WindowTracker::kMaxRows, red, none));
    CHECK(tracker->changed(WindowTracker::kMaxRows, red, none));

    // A line of planes changes with a word of its data or a colour it
    // uses, not with one it does not use.
    BitplaneLine planes{};
    planes.planes = 1;
    planes.words = 2;
    planes.window_start = 0x81;
    planes.window_stop = 0x1C1;
    planes.palette[1] = rgb12(kBlue);
    CHECK(tracker->changed(1, red, planes));
    CHECK(!tracker->changed(1, red, planes));
    planes.data[0][1] = 0x8000;
    CHECK(tracker->changed(1, red, planes));
    planes.palette[2] = rgb12(kGreen);
    planes.data[0][2] = 0x1234;
    planes.data[1][0] = 0x1234;
    CHECK(!tracker->changed(1, red, planes));
    planes.palette[1] = rgb12(kGreen);
    CHECK(tracker->changed(1, red, planes));
}

constexpr u32 kPlanes = 0x4000;
constexpr u32 kPlaneBytes = 40 * 256;

// A list of the usual kind: a 320 by 256 window of planes planes, one after
// the other at kPlanes, and colours.
void put_planes_list(Rig& r, u32 planes, std::initializer_list<u16> colours) {
    std::vector<u16> list{0x0108, 0x0000, 0x010A, 0x0000,
                          0x0100, static_cast<u16>(planes << 12 | 0x0200),
                          0x0092, 0x0038, 0x0094, 0x00D0, 0x008E, 0x2C81, 0x0090, 0x2CC1};
    for (u32 plane = 0; plane < planes; ++plane) {
        const u32 at = kPlanes + plane * kPlaneBytes;
        const u16 reg = static_cast<u16>(CustomChips::BPL1PTH + plane * 4);
        list.insert(list.end(), {reg, static_cast<u16>(at >> 16), static_cast<u16>(reg + 2),
                                 static_cast<u16>(at)});
    }
    u16 reg = CustomChips::COLOR00;
    for (u16 colour : colours) {
        list.insert(list.end(), {reg, colour});
        reg += 2;
    }
    list.insert(list.end(), {0xFFFF, 0xFFFE});
    u32 at = kList;
    for (u16 word : list) {
        r.put(at, {word});
        at += 2;
    }
}

void enable_bitplanes(Rig& r) {
    r.chips.write_word(CustomChips::DMACON, CustomChips::kSetClear | 0x0100);
}

// A list of one low resolution plane at kPlanes, the window from DIWSTRT
// 0x2C81 to DIWSTOP 0x30C1, then DIWHIGH high when it is not 0.
void put_high_window_list(Rig& r, u16 high) {
    std::vector<u16> list{0x0100, 0x1200, 0x0092, 0x0038, 0x0094, 0x00D0,
                          0x008E, 0x2C81, 0x0090, 0x30C1, 0x0108, 0x0000,
                          0x00E0, static_cast<u16>(kPlanes >> 16), 0x00E2,
                          static_cast<u16>(kPlanes)};
    if (high != 0) {
        list.insert(list.end(), {0x01E4, high});
    }
    list.insert(list.end(), {0xFFFF, 0xFFFE});
    u32 at = kList;
    for (u16 word : list) {
        r.put(at, {word});
        at += 2;
    }
}

// DIWHIGH gives the window's edges their high bits: V10 to V8 of its first
// and stop lines and H8 of its left and right edges, on an ECS Agnus and
// Denise or later; an original pair ignores it.
void diwhigh_moves_the_window_past_the_old_range() {
    for (const Chipset chipset : {Chipset::Ocs, Chipset::Ecs, Chipset::Aga}) {
        const bool ecs = chipset != Chipset::Ocs;
        const bool aga = chipset == Chipset::Aga;
        Rig r;
        r.chips.set_chipset(chipset);
        enable_bitplanes(r);
        // Both V8s set and the stop's H8: lines 0x12C to 0x12F.
        put_high_window_list(r, 0x2101);
        r.run(kPalTiming);
        CHECK_EQ(r.frame->bitplanes[0x2C].planes != 0, !ecs);
        CHECK(r.frame->bitplanes[0x12C].planes != 0);
        CHECK(r.frame->bitplanes[0x12F].planes != 0);
        CHECK(r.frame->bitplanes[0x130].planes == 0);
        // Both H8s set, the V8s clear: lines 0x2C to 0x2F, from position 0x181.
        put_high_window_list(r, 0x2020);
        r.run(kPalTiming);
        CHECK(r.frame->bitplanes[0x2C].planes != 0);
        CHECK_EQ(r.frame->bitplanes[0x30].planes != 0, !ecs);
        CHECK_EQ(u32{r.frame->bitplanes[0x2C].window_start}, ecs ? 0x181u : 0x81u);
        CHECK_EQ(u32{r.frame->bitplanes[0x2C].window_stop}, 0x1C1u);
        // AGA's H1 and H0 of both edges; the stop's V8 and H8 kept.
        put_high_window_list(r, 0x3918);
        r.run(kPalTiming);
        CHECK_EQ(u32{r.frame->bitplanes[0x2C].window_start_fine}, aga ? 3u : 0u);
        CHECK_EQ(u32{r.frame->bitplanes[0x2C].window_stop_fine}, aga ? 3u : 0u);
    }
}

// Sets pixel x of line y (from the window's top) to colour in the planes at
// kPlanes.
void set_pixel(Rig& r, u32 planes, u32 x, u32 y, u32 colour) {
    for (u32 plane = 0; plane < planes; ++plane) {
        const u32 at = kPlanes + plane * kPlaneBytes + y * 40 + x / 8;
        const u8 bit = static_cast<u8>(0x80 >> (x % 8));
        if ((colour >> plane & 1) != 0) {
            r.memory[at] |= bit;
        } else {
            r.memory[at] &= static_cast<u8>(~bit);
        }
    }
}

// The list of the modulo tests: four low resolution planes fetched from
// DDFSTRT 0x30 to DDFSTOP 0xD0, their pointers set at the start of line, and
// both modulos moved at colour clock hpos of that line.
void put_modulo_list(Rig& r, u32 line, u16 mod1, u16 mod2, u32 hpos, u16 new1, u16 new2,
                     bool one_wait = false) {
    enable_bitplanes(r);
    std::vector<u16> list{0x0100, 0x4200, 0x0092, 0x0030, 0x0094, 0x00D0,
                          0x008E, 0x2C81, 0x0090, 0x2CC1, 0x0108, mod1,
                          0x010A, mod2, static_cast<u16>((line << 8) | 1), 0xFFFE};
    for (u32 plane = 0; plane < 4; ++plane) {
        const u32 at = kPlanes + plane * kPlaneBytes;
        const u16 reg = static_cast<u16>(CustomChips::BPL1PTH + plane * 4);
        list.insert(list.end(), {reg, static_cast<u16>(at >> 16), static_cast<u16>(reg + 2),
                                 static_cast<u16>(at)});
    }
    // The pointer writes leave the beam at colour clock 0x22.
    // One WAIT reaches hpos with nothing between; MOVEs step to it.
    if (one_wait) {
        list.insert(list.end(), {static_cast<u16>((line << 8) | hpos | 1), 0xFFFE});
    }
    for (u32 at = 0x22; !one_wait && at < hpos; at += 4) {
        list.insert(list.end(), {0x0180, 0x0000});
    }
    list.insert(list.end(), {0x0108, new1, 0x010A, new2, 0xFFFF, 0xFFFE});
    u32 at = kList;
    for (u16 word : list) {
        r.put(at, {word});
        at += 2;
    }
}

// The colours of the low resolution pixels of a line of the normal window:
// the first of each pixel's two columns.
std::vector<u32> row_of(const Rig& r, u32 line) {
    const DisplayWindow window = display_window(VideoStandard::Pal);
    std::vector<u32> columns(window.columns());
    window_row(r.frame->line[line], r.frame->bitplanes[line], window, columns.data());
    std::vector<u32> row(window.width);
    for (u32 x = 0; x < window.width; ++x) {
        CHECK_EQ(columns[2 * x], columns[2 * x + 1]);
        row[x] = columns[2 * x];
    }
    return row;
}

// Five planes give each pixel its colour register; the first window line
// is 0x2C, the first pixel the first bit fetched.
void five_planes_show_their_colours() {
    Rig r(0x40000);
    enable_bitplanes(r);
    put_planes_list(r, 5, {0x0000, 0x0F00, 0x00F0, 0x000F, 0x0FFF});
    r.chips.write_word(CustomChips::COLOR00 + 31 * 2, 0x0888);
    set_pixel(r, 5, 0, 0, 1);
    set_pixel(r, 5, 1, 0, 2);
    set_pixel(r, 5, 319, 0, 31);
    set_pixel(r, 5, 160, 255, 4);
    set_pixel(r, 5, 7, 100, 3);
    r.run(kPalTiming);
    const std::vector<u32> top = row_of(r, 0x2C);
    CHECK_EQ(top[0], 0xFF0000u);
    CHECK_EQ(top[1], 0x00FF00u);
    CHECK_EQ(top[2], 0u);
    CHECK_EQ(top[319], 0x888888u);
    CHECK_EQ(row_of(r, 0x2C + 100)[7], 0x0000FFu);
    CHECK_EQ(row_of(r, 0x2C + 255)[160], 0xFFFFFFu);
    // Above and below the window the planes are not fetched.
    CHECK_EQ(r.frame->bitplanes[0x2B].planes, 0u);
    CHECK_EQ(r.frame->bitplanes[0x2C + 256].planes, 0u);
    CHECK_EQ(r.frame->bitplanes[0x2C].planes, 5u);
    CHECK_EQ(r.frame->bitplanes[0x2C].words, 20u);
    // The DMA has moved each pointer on by the 256 lines it fetched.
    for (u32 plane = 0; plane < 5; ++plane) {
        CHECK_EQ(r.chips.bplpt(plane), kPlanes + plane * kPlaneBytes + kPlaneBytes);
    }
}

// Without bitplane DMA, or with no planes, the line is all background.
void no_dma_no_planes() {
    Rig r(0x40000);
    put_planes_list(r, 2, {0x0123, 0x0F00});
    set_pixel(r, 2, 0, 0, 1);
    r.run(kPalTiming);
    CHECK_EQ(row_of(r, 0x2C)[0], 0x112233u);
    CHECK_EQ(r.chips.bplpt(0), kPlanes);

    Rig none(0x40000);
    enable_bitplanes(none);
    put_planes_list(none, 0, {0x0123, 0x0F00});
    none.run(kPalTiming);
    CHECK_EQ(none.frame->bitplanes[0x2C].planes, 0u);
}

// The modulos step over the rest of a wider memory row: BPL1MOD for plane 1,
// BPL2MOD for plane 2. A negative modulo repeats a line.
void modulos_step_odd_and_even_planes() {
    Rig r(0x40000);
    enable_bitplanes(r);
    put_planes_list(r, 2, {0x0000, 0x0F00, 0x00F0, 0x000F});
    r.put(kList, {0x0108, 40, 0x010A, static_cast<u16>(-40)});
    r.memory[kPlanes] = 0x80;
    r.memory[kPlanes + 80] = 0x40;
    r.memory[kPlanes + kPlaneBytes] = 0x20;
    r.run(kPalTiming);
    CHECK_EQ(row_of(r, 0x2C)[0], 0xFF0000u);
    CHECK_EQ(row_of(r, 0x2C)[2], 0x00FF00u);
    CHECK_EQ(row_of(r, 0x2D)[1], 0xFF0000u);
    CHECK_EQ(row_of(r, 0x2D)[2], 0x00FF00u);
    CHECK_EQ(row_of(r, 0x2D)[0], 0u);
    CHECK_EQ(r.chips.bplpt(0), kPlanes + 256 * 80);
    CHECK_EQ(r.chips.bplpt(1), kPlanes + kPlaneBytes);
}

// A line's modulos are added when its fetch ends: a BPLxMOD the copper moves
// during the fetch applies to that line, one it moves after the end to the
// next line's, and both written in the frame's last line still apply.
void the_modulo_applies_when_the_fetch_ends() {
    constexpr u32 kLine = 0x50;
    constexpr u16 kMod1 = 0x0040;
    constexpr u16 kMod2 = 0x0020;

    Rig during(0x40000);
    for (u32 plane = 0; plane < 4; ++plane) {
        const u32 at = kPlanes + plane * kPlaneBytes;
        during.put(at, {static_cast<u16>(0x1100 + plane)});
        during.put(at + 42, {static_cast<u16>(0x2200 + plane)});
    }
    // Both modulos move at colour clock 0x32, past the fetch start and before
    // its end at 0xD8: line 0x51 starts a plain fetch of 21 words on.
    put_modulo_list(during, kLine, kMod1, kMod2, 0x32, 0x0000, 0x0000);
    during.run(kNtscTiming);
    for (u32 plane = 0; plane < 4; ++plane) {
        CHECK_EQ(during.frame->bitplanes[kLine].data[plane][0], 0x1100u + plane);
        CHECK_EQ(during.frame->bitplanes[kLine + 1].data[plane][0], 0x2200u + plane);
    }

    // Moved at colour clock 0xDA, past the fetch end: line 0x51 keeps its old
    // modulo, and the new one comes in at the end of line 0x51.
    constexpr u16 kNew1 = 0x0010;
    constexpr u16 kNew2 = 0x0008;
    Rig after(0x40000);
    for (u32 plane = 0; plane < 4; ++plane) {
        const u32 at = kPlanes + plane * kPlaneBytes;
        const u32 old = plane % 2 == 0 ? kMod1 : kMod2;
        const u32 next = plane % 2 == 0 ? kNew1 : kNew2;
        after.put(at + 42 + old, {static_cast<u16>(0x2200 + plane)});
        after.put(at + 84 + old + next, {static_cast<u16>(0x3300 + plane)});
    }
    put_modulo_list(after, kLine, kMod1, kMod2, 0xDA, kNew1, kNew2);
    after.run(kNtscTiming);
    for (u32 plane = 0; plane < 4; ++plane) {
        CHECK_EQ(after.frame->bitplanes[kLine + 1].data[plane][0], 0x2200u + plane);
        CHECK_EQ(after.frame->bitplanes[kLine + 2].data[plane][0], 0x3300u + plane);
    }

    // A 256 line frame's last line is line 0xFF; both modulos moved during
    // its fetch still end the frame's pointers.
    constexpr StandardTiming kShortTiming{3546895, 0x100, 228, 455, 0x30, 60, 60};
    Rig last(0x40000);
    put_modulo_list(last, 0xFF, kMod1, kMod2, 0x32, 0x0020, 0x0010);
    last.run(kShortTiming);
    for (u32 plane = 0; plane < 4; ++plane) {
        const u32 at = kPlanes + plane * kPlaneBytes;
        const u32 modulo = plane % 2 == 0 ? 0x0020u : 0x0010u;
        CHECK_EQ(last.chips.bplpt(plane), at + 42 + modulo);
    }
}

// Pointers the copper moves at the end of a line, while the line's last words
// are still to be fetched: that fetch and the modulo move the written pointer
// on, and one written after its plane's last slot stays as it is.
void pointers_moved_before_the_last_fetch_move_on_with_it() {
    constexpr u32 kLine = 0x50;
    constexpr u32 kRow = 0x800;
    Rig r(0x40000);
    r.chips.set_chipset(Chipset::Aga);
    enable_bitplanes(r);
    // Eight high resolution planes in 64-bit words: eleven fetches a line,
    // the last at colour clocks 0xD8 to 0xDF with plane 1 at its end, and
    // modulos that take back the word fetched past the 80 bytes shown.
    std::vector<u16> list{0x01FC, 3, 0x0100, 0x8210, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                          0x0092, 0x0038, 0x0094, 0x00D0, 0x0108, 0xFFF8, 0x010A, 0xFFF8,
                          (kLine << 8) | 0xC9, 0xFFFE};
    for (u32 plane = 0; plane < CustomChips::kBitplanes; ++plane) {
        const u32 at = kPlanes + plane * kPlaneBytes + kRow;
        const u16 reg = static_cast<u16>(CustomChips::BPL1PTH + plane * 4);
        list.insert(list.end(), {reg, static_cast<u16>(at >> 16), static_cast<u16>(reg + 2),
                                 static_cast<u16>(at)});
        r.put(at, {static_cast<u16>(0x1100 + plane)});
        r.put(at + 80, {static_cast<u16>(0x2200 + plane)});
    }
    list.insert(list.end(), {0xFFFF, 0xFFFE});
    u32 at = kList;
    for (u16 word : list) {
        r.put(at, {word});
        at += 2;
    }
    r.run(kPalTiming);
    for (u32 plane = 0; plane < CustomChips::kBitplanes; ++plane) {
        CHECK_EQ(r.frame->bitplanes[kLine + 1].data[plane][0], 0x1100u + plane);
        CHECK_EQ(r.frame->bitplanes[kLine + 2].data[plane][0], 0x2200u + plane);
    }
}

// A WAIT past the fetch end, with no instruction after the fetch start before
// it, leaves the line its old modulos.
void a_modulo_moved_after_a_wait_past_the_fetch_waits_a_line() {
    constexpr u32 kLine = 0x50;
    constexpr u16 kMod1 = 0x0040;
    constexpr u16 kMod2 = 0x0020;
    Rig r(0x40000);
    for (u32 plane = 0; plane < 4; ++plane) {
        const u32 old = plane % 2 == 0 ? kMod1 : kMod2;
        r.put(kPlanes + plane * kPlaneBytes + 42 + old, {static_cast<u16>(0x2200 + plane)});
    }
    put_modulo_list(r, kLine, kMod1, kMod2, 0xDC, 0x0000, 0x0000, true);
    r.run(kNtscTiming);
    for (u32 plane = 0; plane < 4; ++plane) {
        CHECK_EQ(r.frame->bitplanes[kLine + 1].data[plane][0], 0x2200u + plane);
    }
}

// The window clips the fetched pixels; DDFSTRT places the first one.
void the_window_and_the_fetch_place_the_pixels() {
    Rig r(0x40000);
    enable_bitplanes(r);
    put_planes_list(r, 1, {0x0000, 0x0FFF});
    for (u32 i = 0; i < kPlaneBytes; ++i) {
        r.memory[kPlanes + i] = 0xFF;
    }
    // A window from 0x91 to 0x1B1 and from line 0x30 to 0xC0.
    r.put(kList + 22, {0x3091, 0x0090, 0xC0B1});
    r.run(kPalTiming);
    CHECK_EQ(r.frame->bitplanes[0x2F].planes, 0u);
    CHECK_EQ(r.frame->bitplanes[0xBF].planes, 1u);
    CHECK_EQ(r.frame->bitplanes[0xC0].planes, 0u);
    const std::vector<u32> row = row_of(r, 0x30);
    CHECK_EQ(row[0x0F], 0u);
    CHECK_EQ(row[0x10], 0xFFFFFFu);
    CHECK_EQ(row[0x12F], 0xFFFFFFu);
    CHECK_EQ(row[0x130], 0u);
    CHECK_EQ(r.chips.bplpt(0), kPlanes + 0x90 * 40);

    // DDFSTRT 0x48 fetches two words less, from pixel 32 of the window.
    Rig late(0x40000);
    enable_bitplanes(late);
    put_planes_list(late, 1, {0x0000, 0x0FFF});
    late.put(kList + 14, {0x0048});
    late.memory[kPlanes] = 0x80;
    late.run(kPalTiming);
    CHECK_EQ(late.frame->bitplanes[0x2C].words, 18u);
    CHECK_EQ(row_of(late, 0x2C)[31], 0u);
    CHECK_EQ(row_of(late, 0x2C)[32], 0xFFFFFFu);
}

// The copper changing the colours and pointers down the frame: each line
// shows the colours set before its fetch, and COLOR00 changes within a
// line still show around the planes.
void copper_changes_colours_down_the_frame() {
    Rig r(0x40000);
    enable_bitplanes(r);
    put_planes_list(r, 1, {0x0000, 0x0F00});
    for (u32 i = 0; i < kPlaneBytes; ++i) {
        r.memory[kPlanes + i] = 0xF0;
    }
    const u32 end = kList + 14 * 2 + 4 * 2 + 2 * 4;
    r.put(end, {0x4001, 0xFFFE, 0x0182, 0x00F0, 0x0180, 0x000F, 0x5051, 0xFFFE, 0x0180, 0x0F0F,
                0xFFFF, 0xFFFE});
    r.run(kPalTiming);
    CHECK_EQ(row_of(r, 0x3F)[0], 0xFF0000u);
    CHECK_EQ(row_of(r, 0x3F)[4], 0u);
    CHECK_EQ(row_of(r, 0x40)[0], 0x00FF00u);
    CHECK_EQ(row_of(r, 0x40)[4], 0x0000FFu);
    // COLOR00 turns magenta at colour clock 0x53 or so of line 0x50.
    const std::vector<u32> bar = row_of(r, 0x50);
    CHECK_EQ(bar[0], 0x00FF00u);
    CHECK_EQ(bar[4], 0x0000FFu);
    CHECK_EQ(bar[0x24], 0xFF00FFu);
    CHECK_EQ(bar[0x20], 0x00FF00u);
}

// Plane data outside chip memory reads as 0; the pointer moves on anyway.
void plane_fetches_outside_chip_memory_read_zero() {
    Rig r(0x40000);
    enable_bitplanes(r);
    put_planes_list(r, 1, {0x0000, 0x0FFF});
    r.put(kList + 28, {0x00E0, 0x0003, 0x00E2, 0xFFF0});
    r.run(kPalTiming);
    CHECK_EQ(r.frame->bitplanes[0x2C].planes, 1u);
    CHECK_EQ(row_of(r, 0x2C)[0], 0u);
    CHECK_EQ(r.chips.bplpt(0), 0x3FFF0u + kPlaneBytes);
    // A pointer that runs past the end of the memory.
    r.put(kList + 28, {0x00E0, 0x0003, 0x00E2, 0xFFFC});
    r.memory[0x3FFFC] = 0xFF;
    r.run(kPalTiming);
    CHECK_EQ(row_of(r, 0x2C)[0], 0xFFFFFFu);
    CHECK_EQ(row_of(r, 0x2C)[32], 0u);
}

// The plain fetch arithmetic: low and high resolution, the limits of
// DDFSTRT and DDFSTOP, and the vertical window's bit 8.
void the_fetch_follows_the_registers() {
    CustomChips chips{};
    chips.reset();
    chips.write_word(CustomChips::DMACON,
                     CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
    chips.write_word(CustomChips::BPLCON0, 0x4200);
    chips.write_word(CustomChips::DDFSTRT, 0x0038);
    chips.write_word(CustomChips::DDFSTOP, 0x00D0);
    PlaneFetch fetch = plane_fetch(chips);
    CHECK_EQ(fetch.planes, 4u);
    CHECK_EQ(fetch.words, 20u);
    CHECK(fetch.shown);
    CHECK_EQ(fetch.first, 0x81u);
    chips.write_word(CustomChips::BPLCON0, 0xA200);
    chips.write_word(CustomChips::DDFSTRT, 0x003C);
    chips.write_word(CustomChips::DDFSTOP, 0x00D4);
    fetch = plane_fetch(chips);
    CHECK_EQ(fetch.planes, 2u);
    CHECK_EQ(fetch.words, 40u);
    CHECK(fetch.shown);
    CHECK(fetch.hires);
    CHECK_EQ(fetch.first, 0x81u);
    // Five planes are more than a high resolution line fetches.
    chips.write_word(CustomChips::BPLCON0, 0xD200);
    CHECK(!plane_fetch(chips).shown);
    chips.write_word(CustomChips::BPLCON0, 0x1200);
    chips.write_word(CustomChips::DDFSTRT, 0x0000);
    chips.write_word(CustomChips::DDFSTOP, 0x00FC);
    fetch = plane_fetch(chips);
    CHECK_EQ(fetch.words, 25u);
    CHECK_EQ(fetch_start(chips), 0x18u);
    chips.write_word(CustomChips::DDFSTRT, 0x00D0);
    chips.write_word(CustomChips::DDFSTOP, 0x0038);
    CHECK_EQ(plane_fetch(chips).planes, 0u);
    chips.write_word(CustomChips::DDFSTOP, 0x00D0);
    chips.write_word(CustomChips::BPLCON0, 0x7200);
    CHECK_EQ(plane_fetch(chips).planes, 0u);
    chips.write_word(CustomChips::BPLCON0, 0x1200);
    chips.write_word(CustomChips::DMACON, 0x0100);
    CHECK_EQ(plane_fetch(chips).planes, 0u);

    CHECK(in_vertical_window(window_edges_of(0x2C81, 0x2CC1, 0, false), 0x2C));
    CHECK(in_vertical_window(window_edges_of(0x2C81, 0x2CC1, 0, false), 0x12B));
    CHECK(!in_vertical_window(window_edges_of(0x2C81, 0x2CC1, 0, false), 0x12C));
    CHECK(!in_vertical_window(window_edges_of(0x2C81, 0x2CC1, 0, false), 0x2B));
    CHECK(in_vertical_window(window_edges_of(0x2C81, 0xF4C1, 0, false), 0xF3));
    CHECK(!in_vertical_window(window_edges_of(0x2C81, 0xF4C1, 0, false), 0xF4));
}

// A low resolution fetch counts the block its stop falls in.
void a_low_resolution_fetch_counts_a_partial_block() {
    CustomChips chips{};
    chips.reset();
    chips.write_word(CustomChips::DMACON,
                     CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
    chips.write_word(CustomChips::BPLCON0, 0x4200);
    chips.write_word(CustomChips::DDFSTRT, 0x0050);
    chips.write_word(CustomChips::DDFSTOP, 0x00B7);
    CHECK_EQ(plane_fetch(chips).words, 14u);
}

// A high resolution fetch does too, two words a block: DDFSTOP 0xD0 from
// 0x3C fetches the 40 words 0xD4 does, and 0xC8 the 38 of 0xCC.
void a_high_resolution_fetch_counts_a_partial_block() {
    CustomChips chips{};
    chips.reset();
    chips.write_word(CustomChips::DMACON,
                     CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
    chips.write_word(CustomChips::BPLCON0, 0xA200);
    chips.write_word(CustomChips::DDFSTRT, 0x003C);
    chips.write_word(CustomChips::DDFSTOP, 0x00D0);
    CHECK_EQ(plane_fetch(chips).words, 40u);
    chips.write_word(CustomChips::DDFSTOP, 0x00D4);
    CHECK_EQ(plane_fetch(chips).words, 40u);
    chips.write_word(CustomChips::DDFSTOP, 0x00C8);
    CHECK_EQ(plane_fetch(chips).words, 38u);
    chips.write_word(CustomChips::DDFSTOP, 0x00CC);
    CHECK_EQ(plane_fetch(chips).words, 38u);
}

// Under AGA the planes, fetch width and fetch end follow BPLCON0's BPU3,
// FMODE and the resolution; OCS and ECS fetch 16 bits and stop at six planes.
void the_aga_fetch_follows_fmode() {
    const auto set_up = [](CustomChips& chips, Chipset chipset) {
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::DMACON,
                         CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
    };
    const auto query = [](CustomChips& chips, u16 con0, u16 start, u16 stop, u16 fmode) {
        chips.write_word(CustomChips::BPLCON0, con0);
        chips.write_word(CustomChips::DDFSTRT, start);
        chips.write_word(CustomChips::DDFSTOP, stop);
        chips.write_word(CustomChips::FMODE, fmode);
        return plane_fetch(chips);
    };
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        set_up(chips, chipset);
        PlaneFetch fetch = query(chips, 0x0210, 0x38, 0xD0, 0);
        CHECK_EQ(fetch.planes, 8u);
        CHECK_EQ(fetch.words, 20u);
        CHECK_EQ(fetch.first, 0x81u);
        CHECK_EQ(fetch.factor, 0u);
        CHECK_EQ(fetch.clocks, 160u);
        fetch = query(chips, 0x0210, 0x38, 0xB8, 3);
        CHECK_EQ(fetch.planes, 8u);
        CHECK_EQ(fetch.words, 20u);
        CHECK_EQ(fetch.first, 0x81u);
        CHECK_EQ(fetch.factor, 2u);
        CHECK_EQ(fetch.clocks, 136u);
        fetch = query(chips, 0x0210, 0x38, 0xD0, 3);
        CHECK_EQ(fetch.words, 24u);
        CHECK_EQ(fetch.clocks, 168u);
        CHECK_EQ(query(chips, 0x0210, 0x38, 0xA0, 3).words, 20u);
        CHECK_EQ(query(chips, 0x0210, 0x38, 0x98, 3).words, 16u);
        fetch = query(chips, 0x0210, 0x38, 0xC8, 1);
        CHECK_EQ(fetch.words, 20u);
        CHECK_EQ(fetch.clocks, 152u);
        CHECK_EQ(query(chips, 0x0210, 0x38, 0xD0, 1).words, 22u);
        CHECK_EQ(query(chips, 0x8210, 0x38, 0xD0, 0).planes, 0u);
        fetch = query(chips, 0x8210, 0x3C, 0xCC, 3);
        CHECK_EQ(fetch.planes, 8u);
        CHECK_EQ(fetch.words, 40u);
        CHECK_EQ(fetch.first, 0x89u);
        CHECK_EQ(fetch.factor, 2u);
        CHECK_EQ(fetch.clocks, 152u);
        CHECK_EQ(query(chips, 0x8210, 0x3C, 0xD4, 3).words, 44u);
        CHECK_EQ(query(chips, 0x8210, 0x3C, 0xD4, 1).words, 40u);
        CHECK_EQ(query(chips, 0x8210, 0x3C, 0xD4, 1).first, 0x89u);
        fetch = query(chips, 0x0250, 0x3C, 0xD4, 3);
        CHECK_EQ(fetch.planes, 8u);
        CHECK_EQ(fetch.words, 80u);
        CHECK_EQ(fetch.first, 0x89u);
        CHECK_EQ(fetch.factor, 2u);
        CHECK_EQ(fetch.clocks, 160u);
        CHECK(fetch.shres);
        CHECK(!fetch.hires);
        fetch = query(chips, 0x2240, 0x3C, 0xD4, 0);
        CHECK_EQ(fetch.planes, 2u);
        CHECK_EQ(fetch.words, 80u);
        CHECK_EQ(fetch.first, 0x7Du);
        CHECK_EQ(query(chips, 0x3240, 0x3C, 0xD4, 0).planes, 0u);
        CHECK_EQ(query(chips, 0x4240, 0x3C, 0xD4, 1).words, 80u);
        CHECK_EQ(query(chips, 0x4240, 0x3C, 0xD4, 1).first, 0x81u);
        CHECK_EQ(query(chips, 0x5240, 0x3C, 0xD4, 1).planes, 0u);
        // 48 words of 16 hires pixels end at 0x61 + 384 = 0x1E1, the
        // DIWSTOP such a program sets.
        fetch = query(chips, 0xE200, 0x28, 0xD0, 3);
        CHECK_EQ(fetch.planes, 6u);
        CHECK_EQ(fetch.words, 48u);
        CHECK_EQ(fetch.first, 0x61u);
        CHECK_EQ(query(chips, 0x2240, 0x18, 0xD8, 0).words, 100u);
        CHECK_EQ(query(chips, 0x0210, 0x18, 0xD8, 3).words, 28u);
        CHECK_EQ(query(chips, 0x8210, 0x18, 0xD8, 3).words, 52u);
        CHECK_EQ(query(chips, 0x1210, 0x18, 0xD8, 0).planes, 0u);
    }
    CustomChips ecs{};
    set_up(ecs, Chipset::Ecs);
    PlaneFetch fetch = query(ecs, 0x2240, 0x3C, 0xD4, 3);
    CHECK_EQ(fetch.planes, 2u);
    CHECK_EQ(fetch.words, 20u);
    CHECK(!fetch.shown);
    fetch = query(ecs, 0x1200, 0x38, 0xD0, 3);
    CHECK_EQ(fetch.words, 20u);
    CHECK_EQ(fetch.factor, 0u);
    CHECK_EQ(query(ecs, 0x0210, 0x38, 0xD0, 3).planes, 0u);
}

// A high resolution line puts a bit of each word in a column of its own,
// from 2 * DDFSTRT + 9; BPLCON1 delays the odd planes by bits 3 to 0 and the
// even ones by bits 7 to 4, in low resolution pixels, and in high
// resolution by bits 2 to 0 and 6 to 4 only.
void high_resolution_and_the_scroll_delay() {
    BitplaneLine line{};
    line.planes = 2;
    line.words = 4;
    line.first = 0x81;
    line.window_start = 0x81;
    line.window_stop = 0x1C1;
    line.hires = true;
    line.data[0][0] = 0x8001;
    line.data[1][0] = 0x4000;
    u8 pixels[40]{};
    plane_pixels(line, 0x81 * 2, 40, pixels);
    CHECK_EQ(pixels[0], 1u);
    CHECK_EQ(pixels[1], 2u);
    CHECK_EQ(pixels[2], 0u);
    CHECK_EQ(pixels[15], 1u);
    line.delay[0] = 6;
    plane_pixels(line, 0x81 * 2, 40, pixels);
    CHECK_EQ(pixels[0], 0u);
    CHECK_EQ(pixels[1], 2u);
    CHECK_EQ(pixels[6], 1u);
    CHECK_EQ(pixels[21], 1u);

    // The same in low resolution: two columns a bit.
    line.hires = false;
    line.delay[0] = 0;
    line.delay[1] = 2;
    plane_pixels(line, 0x81 * 2, 40, pixels);
    CHECK_EQ(pixels[0], 1u);
    CHECK_EQ(pixels[1], 1u);
    CHECK_EQ(pixels[2], 0u);
    CHECK_EQ(pixels[3], 0u);
    CHECK_EQ(pixels[4], 2u);
    CHECK_EQ(pixels[5], 2u);
    CHECK_EQ(pixels[30], 1u);

    CustomChips chips{};
    chips.reset();
    chips.write_word(CustomChips::DMACON,
                     CustomChips::kSetClear | CustomChips::kDmaEnable | 0x0100);
    chips.write_word(CustomChips::DIWSTRT, 0x2C81);
    chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
    chips.write_word(CustomChips::DDFSTRT, 0x0038);
    chips.write_word(CustomChips::DDFSTOP, 0x00D0);
    chips.write_word(CustomChips::BPLCON1, 0x00FF);
    chips.write_word(CustomChips::BPLCON0, 0x2200);
    BitplaneLine lores{};
    begin_line(chips, plane_fetch(chips), lores);
    CHECK_EQ(lores.delay[0], 30u);
    CHECK_EQ(lores.delay[1], 30u);
    chips.write_word(CustomChips::BPLCON0, 0xA200);
    chips.write_word(CustomChips::BPLCON1, 0x00C3);
    BitplaneLine hires{};
    begin_line(chips, plane_fetch(chips), hires);
    CHECK(hires.hires);
    CHECK_EQ(hires.delay[0], 6u);
    CHECK_EQ(hires.delay[1], 8u);
}

// A high resolution fetch from DDFSTRT 0x18 to 0xD8 takes 50 words a plane,
// which a line keeps and shows.
void a_wide_high_resolution_fetch_keeps_fifty_words() {
    Rig r(0x40000);
    enable_bitplanes(r);
    put_planes_list(r, 1, {0x0000, 0x0FFF});
    r.put(kList + 8, {0x0100, 0x9200, 0x0092, 0x0018, 0x0094, 0x00D8, 0x008E, 0x2C58,
                      0x0090, 0x2CD8});
    r.memory[kPlanes + 98] = 0x00;
    r.memory[kPlanes + 99] = 0x01;
    r.run(kPalTiming);
    const BitplaneLine& line = r.frame->bitplanes[0x2C];
    CHECK_EQ(line.planes, 1u);
    CHECK_EQ(line.words, 50u);
    CHECK_EQ(line.data[0][49], 0x0001u);
    CHECK_EQ(r.chips.bplpt(0), kPlanes + 256u * 100);
    // The last pixel lies past the normal window: only overscan shows it.
    CHECK(needs_overscan(*r.frame, VideoStandard::Pal));
    const DisplayWindow over = display_window(VideoStandard::Pal, true);
    std::vector<u32> row(over.columns());
    window_row(r.frame->line[0x2C], line, over, row.data());
    // 2 * 0x18 + 9 = 0x39, and 800 columns on: column 2 * (0x39 - 0x58) + 799.
    const u32 last = 2 * 0x39 + 799 - 2 * 0x58;
    CHECK_EQ(row[last], 0xFFFFFFu);
    CHECK_EQ(row[last - 1], 0u);
}

// A wide fetch reads from the pointer rounded down to its width; the
// pointer itself moves on from the value written.
void wide_fetches_read_aligned_words() {
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        Rig r(0x10000);
        r.chips.set_chipset(chipset);
        enable_bitplanes(r);
        r.put(kList, {0x01FC, 3, 0x0100, 0x1200, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                      0x0092, 0x0038, 0x0094, 0x00B8, 0x0108, 0, 0x010A, 0,
                      0x00E0, 0, 0x00E2, 0x4004, 0x0182, 0x0F00, 0xFFFF, 0xFFFE});
        r.memory[0x4000] = 0x80;
        r.memory[0x4005] = 0x01;
        r.run(kPalTiming);
        const std::vector<u32> row = row_of(r, 0x2C);
        CHECK_EQ(row[0], 0xFF0000u);
        CHECK_EQ(row[15], 0u);
        CHECK_EQ(row[47], 0xFF0000u);
        CHECK_EQ(r.chips.bplpt(0), 0x4004u + 256u * 40u);
        r.put(kList, {0x01FC, 0});
        r.run(kPalTiming);
        const std::vector<u32> aligned = row_of(r, 0x2C);
        CHECK_EQ(aligned[0], 0u);
        CHECK_EQ(aligned[15], 0xFF0000u);
    }
}

// With BSCAN2 under AGA the modulos alternate by line parity: the line
// matching DIWSTRT's line parity takes BPL1MOD, the other BPL2MOD.
void bscan2_takes_one_modulo_a_line() {
    const auto run = [](Chipset chipset, u16 fmode, u16 mod1) {
        Rig r;
        r.chips.set_chipset(chipset);
        enable_bitplanes(r);
        r.put(kList, {0x01FC, fmode, 0x0100, 0x1200, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                      0x0092, 0x0038, 0x0094, 0x00D0, 0x0108, mod1, 0x010A, 0,
                      0x00E0, 0, 0x00E2, 0x4000, 0xFFFF, 0xFFFE});
        r.memory[0x4000] = 0x12;
        r.memory[0x4001] = 0x34;
        r.memory[0x4028] = 0x56;
        r.memory[0x4029] = 0x78;
        r.run(kPalTiming);
        std::vector<u16> firsts;
        for (u32 line = 0x2C; line <= 0x2F; ++line) {
            firsts.push_back(r.frame->bitplanes[line].data[0][0]);
        }
        return firsts;
    };
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        const std::vector<u16> bscan2 = run(chipset, 0x4000, 0xFFD8);
        CHECK_EQ(bscan2[0], 0x1234u);
        CHECK_EQ(bscan2[1], 0x1234u);
        CHECK_EQ(bscan2[2], 0x5678u);
        CHECK_EQ(bscan2[3], 0x5678u);
        const std::vector<u16> plain = run(chipset, 0, 0xFFD8);
        for (u16 value : plain) {
            CHECK_EQ(value, 0x1234u);
        }
    }
    const std::vector<u16> ecs = run(Chipset::Ecs, 0x4000, 0xFFD8);
    for (u16 value : ecs) {
        CHECK_EQ(value, 0x1234u);
    }
}

// Eight planes show colours from all 256 entries under AGA; OCS and ECS
// fetch none of them.
void eight_planes_show_their_colours() {
    const auto put_list = [](Rig& r) {
        std::vector<u16> list{0x01FC, 3, 0x0100, 0x0210, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                              0x0092, 0x0038, 0x0094, 0x00B8, 0x0108, 0, 0x010A, 0};
        for (u32 plane = 0; plane < CustomChips::kBitplanes; ++plane) {
            const u32 at = kPlanes + plane * kPlaneBytes;
            const u16 reg = static_cast<u16>(CustomChips::BPL1PTH + plane * 4);
            list.insert(list.end(), {reg, static_cast<u16>(at >> 16),
                                     static_cast<u16>(reg + 2), static_cast<u16>(at)});
        }
        list.insert(list.end(), {0x0106, 0xEC00, 0x01BE, 0x0F80, 0x0106, 0x8C00,
                                 0x018A, 0x00F0, 0x0106, 0x0C00, 0xFFFF, 0xFFFE});
        u32 at = kList;
        for (u16 word : list) {
            r.put(at, {word});
            at += 2;
        }
    };
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        Rig r(0x40000);
        r.chips.set_chipset(chipset);
        enable_bitplanes(r);
        put_list(r);
        set_pixel(r, 8, 0, 0, 255);
        set_pixel(r, 8, 1, 0, 133);
        r.run(kPalTiming);
        const std::vector<u32> row = row_of(r, 0x2C);
        CHECK_EQ(row[0], 0xFF8800u);
        CHECK_EQ(row[1], 0x00FF00u);
        CHECK_EQ(row[2], 0u);
        CHECK_EQ(r.chips.bplpt(0), kPlanes + 256u * 40u);
        CHECK_EQ(r.chips.bplpt(7), kPlanes + 7u * kPlaneBytes + 256u * 40u);
    }
    Rig r(0x40000);
    r.chips.set_chipset(Chipset::Ecs);
    enable_bitplanes(r);
    put_list(r);
    r.run(kPalTiming);
    CHECK_EQ(r.frame->bitplanes[0x2C].planes, 0u);
    CHECK_EQ(row_of(r, 0x2C)[0], 0u);
    CHECK_EQ(r.chips.bplpt(0), kPlanes);
    CHECK_EQ(r.chips.bplpt(6), 0u);
}

// HAM6 shows the same on every chip set.
void ham6_shows_alike_on_every_chip_set() {
    const u32 expected[7] = {0x112233, 0x1122AA, 0x5522AA, 0x55CCAA,
                             0x445566, 0x445577, 0x445566};
    for (const Chipset chipset : {Chipset::Ocs, Chipset::Ecs, Chipset::Aga, Chipset::Hombre}) {
        Rig r(0x20000);
        r.chips.set_chipset(chipset);
        enable_bitplanes(r);
        std::vector<u16> list{0x0100, 0x6A00, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                              0x0092, 0x0038, 0x0094, 0x00D0, 0x0108, 0, 0x010A, 0};
        for (u32 plane = 0; plane < 6; ++plane) {
            const u32 at = kPlanes + plane * kPlaneBytes;
            const u16 reg = static_cast<u16>(CustomChips::BPL1PTH + plane * 4);
            list.insert(list.end(), {reg, static_cast<u16>(at >> 16),
                                     static_cast<u16>(reg + 2), static_cast<u16>(at)});
        }
        list.insert(list.end(), {0x0180, 0x0456, 0x0186, 0x0123, 0xFFFF, 0xFFFE});
        u32 at = kList;
        for (u16 word : list) {
            r.put(at, {word});
            at += 2;
        }
        const u32 pixels[5][2] = {{0, 0x03}, {1, 0x1A}, {2, 0x25}, {3, 0x3C}, {5, 0x17}};
        for (const auto& pixel : pixels) {
            set_pixel(r, 6, pixel[0], 0, pixel[1]);
        }
        r.run(kPalTiming);
        const std::vector<u32> row = row_of(r, 0x2C);
        for (u32 i = 0; i < 7; ++i) {
            CHECK_EQ(row[i], expected[i]);
        }
    }
}

// HAM8 shows its base colours under AGA and nowhere else.
void ham8_shows_under_aga() {
    const auto put_list = [](Rig& r) {
        std::vector<u16> list{0x01FC, 0, 0x0100, 0x0A10, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                              0x0092, 0x0038, 0x0094, 0x00D0, 0x0108, 0, 0x010A, 0};
        for (u32 plane = 0; plane < CustomChips::kBitplanes; ++plane) {
            const u32 at = kPlanes + plane * kPlaneBytes;
            const u16 reg = static_cast<u16>(CustomChips::BPL1PTH + plane * 4);
            list.insert(list.end(), {reg, static_cast<u16>(at >> 16),
                                     static_cast<u16>(reg + 2), static_cast<u16>(at)});
        }
        list.insert(list.end(), {0x018A, 0x0321, 0xFFFF, 0xFFFE});
        u32 at = kList;
        for (u16 word : list) {
            r.put(at, {word});
            at += 2;
        }
    };
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        Rig r(0x40000);
        r.chips.set_chipset(chipset);
        enable_bitplanes(r);
        put_list(r);
        const u32 pixels[4][2] = {{0, 0x14}, {1, 0xFD}, {2, 0x82}, {3, 0x43}};
        for (const auto& pixel : pixels) {
            set_pixel(r, 8, pixel[0], 0, pixel[1]);
        }
        r.run(kPalTiming);
        const std::vector<u32> row = row_of(r, 0x2C);
        CHECK_EQ(row[0], 0x332211u);
        CHECK_EQ(row[1], 0x3322FDu);
        CHECK_EQ(row[2], 0x8322FDu);
        CHECK_EQ(row[3], 0x8342FDu);
    }
    Rig r(0x40000);
    r.chips.set_chipset(Chipset::Ecs);
    enable_bitplanes(r);
    put_list(r);
    r.run(kPalTiming);
    CHECK_EQ(row_of(r, 0x2C)[0], 0u);
}

// Super high resolution lines show under AGA with each window column the
// mean of its two pixels; on OCS and ECS they fetch and show nothing.
void super_high_resolution_lines_show_under_aga() {
    const auto put_list = [](Rig& r) {
        r.put(kList, {0x0100, 0x2240, 0x008E, 0x2C81, 0x0090, 0x2CC1, 0x0092, 0x003C,
                      0x0094, 0x00D4, 0x0108, 0, 0x010A, 0, 0x00E0, 0, 0x00E2, 0x4000,
                      0x00E4, 0x0001, 0x00E6, 0, 0x0182, 0x0F00, 0x0184, 0x000F,
                      0xFFFF, 0xFFFE});
        // The first SHRES pixel lands at 0x7D, 4 lores pixels left of the
        // 0x81 window, so the test pixels sit 16 SHRES pixels in.
        r.memory[0x4002] = 0x80;
        r.memory[0x10002] = 0x40;
    };
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        Rig r(0x40000);
        r.chips.set_chipset(chipset);
        enable_bitplanes(r);
        put_list(r);
        r.run(kPalTiming);
        const DisplayWindow window = display_window(VideoStandard::Pal);
        std::vector<u32> row(window.columns());
        window_row(r.frame->line[0x2C], r.frame->bitplanes[0x2C], window, row.data());
        CHECK_EQ(row[0], 0x7F007Fu);
        CHECK_EQ(row[1], 0u);
        CHECK_EQ(r.chips.bplpt(0), 0x4000u + 256u * 160u);
    }
    Rig r(0x40000);
    r.chips.set_chipset(Chipset::Ecs);
    enable_bitplanes(r);
    put_list(r);
    r.run(kPalTiming);
    CHECK_EQ(r.frame->bitplanes[0x2C].planes, 0u);
    CHECK_EQ(r.chips.bplpt(0), 0x4000u + 256u * 40u);
}

// The usual window needs no overscan; planes on a line above it do.
void overscan_follows_the_lines_with_planes() {
    Rig r(0x40000);
    enable_bitplanes(r);
    put_planes_list(r, 1, {0x0000, 0x0FFF});
    r.run(kPalTiming);
    CHECK(!needs_overscan(*r.frame, VideoStandard::Pal));
    r.put(kList + 22, {0x1C81});
    r.run(kPalTiming);
    CHECK(needs_overscan(*r.frame, VideoStandard::Pal));
}

// Run a line at a time, the copper reads its list as the beam reaches each
// instruction: a change to the list made before the beam gets there shows
// in the frame, one made after shows only in the next.
void the_beam_reads_the_list_as_it_gets_there() {
    Rig r;
    r.put(kList, {0x0180, kRed, 0x5001, 0xFFFE, 0x0180, kBlue, 0xFFFF, 0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    CopperBeam beam;
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    beam.run_to_line(20);
    CHECK_EQ(r.chips.colour(0), kRed);
    r.put(kList + 2, {kGreen});
    r.put(kList + 10, {kGreen});
    beam.run_to_line(100);
    CHECK_EQ(r.chips.colour(0), kGreen);
    beam.finish();
    CHECK(!beam.started());
    CHECK_EQ(r.at(10, 0), kRed);
    CHECK_EQ(r.at(0x60, 0), kGreen);
    CHECK_EQ(r.at(300, 0), kGreen);
    CHECK_EQ(r.frame->lines, 313u);
}

// A list that loads COP1LC with its own start at the end of the frame, as
// one that calls a part of itself through COP2LC does: the processor's
// COP1LC is lost to it, unless a strobe of COPJMP1 takes the copper out of
// the list at once, as on the chips. The list left runs no further, and the
// next frame starts at the processor's.
void a_strobe_leaves_a_list_that_loads_cop1lc_itself() {
    constexpr u32 kNew = 0x2000;
    Rig r;
    r.put(kList, {0x0180, kRed, 0x8001, 0xFFFE, 0x0082, static_cast<u16>(kList), 0x0080,
                  static_cast<u16>(kList >> 16), 0x0180, kBlue, 0xFFFF, 0xFFFE});
    r.put(kNew, {0x0180, kGreen, 0xFFFF, 0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    CopperBeam beam;

    // Without a strobe the list takes COP1LC back.
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    beam.run_to_line(0x20);
    r.point_cop1lc(kNew);
    beam.finish();
    CHECK_EQ(r.chips.cop1lc(), kList);
    CHECK_EQ(r.chips.colour(0), kBlue);

    // With one at line 0x20 the rest of the list never runs.
    beam.start(memory, r.chips, kPalTiming, *r.frame, 2);
    beam.run_to_line(0x20);
    CHECK_EQ(r.chips.colour(0), kRed);
    r.point_cop1lc(kNew);
    beam.jump(r.chips.cop1lc(), 0x20);
    beam.finish();
    CHECK_EQ(r.chips.cop1lc(), kNew);
    CHECK_EQ(r.chips.colour(0), kGreen);
    CHECK_EQ(r.at(0x10, kVisible), kRed);
    CHECK_EQ(r.at(0x21, 0), kGreen);
    CHECK_EQ(r.at(0x90, kVisible), kGreen);

    beam.start(memory, r.chips, kPalTiming, *r.frame, 3);
    beam.run_to_line(0x90);
    CHECK_EQ(r.chips.colour(0), kGreen);
    beam.finish();
    CHECK_EQ(r.chips.cop1lc(), kNew);
}

// A strobe takes the copper out of a WAIT where the beam is, and out of the
// end of its list; COPJMP2 goes on from COP2LC.
void a_strobe_ends_a_wait_and_the_list_end() {
    constexpr u32 kSecond = 0x2000;
    Rig r;
    r.put(kList, {0x0180, kRed, 0x8001, 0xFFFE, 0x0180, kBlue, 0xFFFF, 0xFFFE});
    r.put(kSecond, {0x0180, kGreen, 0xFFFF, 0xFFFE});
    r.chips.write_word(CustomChips::COP2LCH, static_cast<u16>(kSecond >> 16));
    r.chips.write_word(CustomChips::COP2LCL, static_cast<u16>(kSecond));
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    CopperBeam beam;
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    beam.run_to_line(0x40);
    beam.jump(r.chips.cop2lc(), 0x40);
    beam.run_to_line(0x41);
    CHECK_EQ(r.chips.colour(0), kGreen);
    // Out of the end of the second list at line 0xA0, back to the first:
    // its WAIT for line 0x80 has passed by then.
    beam.run_to_line(0xA0);
    beam.jump(r.chips.cop1lc(), 0xA0);
    beam.run_to_line(0xA1);
    CHECK_EQ(r.chips.colour(0), kBlue);
    beam.finish();
    CHECK_EQ(r.at(0x3F, kVisible), kRed);
    CHECK_EQ(r.at(0x41, kVisible), kGreen);
    CHECK_EQ(r.at(0x81, kVisible), kGreen);
    CHECK_EQ(r.at(0x9F, kVisible), kGreen);
    CHECK_EQ(r.at(0xA1, kVisible), kBlue);
}

// A program turns copper DMA off, loads COP1LC, strobes COPJMP1 and turns
// DMA on again: the copper goes on from the new list, even one that had
// ended its old one.
void a_strobe_with_copper_dma_off_takes_hold_when_it_is_on() {
    constexpr u32 kNew = 0x2000;
    constexpr u16 kCopperOff = CustomChips::kCopperDma;
    Rig r;
    r.put(kList, {0x0180, kRed, 0xFFFF, 0xFFFE});
    r.put(kNew, {0x0180, kGreen, 0xFFFF, 0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    CopperBeam beam;
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    beam.run_to_line(0x30);
    CHECK_EQ(r.chips.colour(0), kRed);
    r.chips.write_word(CustomChips::DMACON, kCopperOff);
    r.point_cop1lc(kNew);
    beam.jump(r.chips.cop1lc(), 0x30);
    r.chips.write_word(CustomChips::DMACON, CustomChips::kSetClear | kCopperOff);
    beam.run_to_line(0x31);
    CHECK_EQ(r.chips.colour(0), kGreen);
    beam.finish();
    CHECK_EQ(r.at(0x2F, kVisible), kRed);
    CHECK_EQ(r.at(0x31, kVisible), kGreen);
}

static_assert(CustomChips::sets_master_enable(CustomChips::INTENA, 2, 0xC020));
static_assert(CustomChips::sets_master_enable(CustomChips::INTENA, 4, 0xC0200000));
static_assert(CustomChips::sets_master_enable(CustomChips::INTENA, 1, 0xC0));
static_assert(!CustomChips::sets_master_enable(CustomChips::INTENA, 2, 0x8020));
static_assert(!CustomChips::sets_master_enable(CustomChips::INTENA, 2, 0x4000));
static_assert(!CustomChips::sets_master_enable(CustomChips::INTENA, 4, 0x4000C000));
static_assert(!CustomChips::sets_master_enable(CustomChips::INTREQ, 2, 0xC020));
static_assert(CustomChips::stops_the_copper(CustomChips::DMACON, 2, 0x0080));
static_assert(CustomChips::stops_the_copper(CustomChips::DMACON, 2, 0x0200));
static_assert(!CustomChips::stops_the_copper(CustomChips::DMACON, 2, 0x8080));
static_assert(!CustomChips::stops_the_copper(CustomChips::DMACON, 2, 0x0100));
static_assert(CustomChips::stops_the_copper(CustomChips::DMACON - 2, 4, 0x00000080));
static_assert(CustomChips::stops_the_copper(CustomChips::DMACON, 4, 0x00800000));
static_assert(!CustomChips::stops_the_copper(CustomChips::DMACON + 2, 2, 0x0080));
static_assert(CustomChips::copper_strobe(CustomChips::COPJMP1, 2) == CustomChips::COPJMP1);
static_assert(CustomChips::copper_strobe(CustomChips::COPJMP1, 4) == CustomChips::COPJMP2);
static_assert(CustomChips::copper_strobe(CustomChips::COP2LCL, 4) == CustomChips::COPJMP1);
static_assert(CustomChips::copper_strobe(CustomChips::COPJMP2 + 1, 1) == CustomChips::COPJMP2);
static_assert(CustomChips::copper_strobe(CustomChips::COP1LCH, 4) == 0);
static_assert(CustomChips::copper_strobe(CustomChips::COPJMP2 + 2, 2) == 0);
static_assert(CustomChips::steers_the_copper(CustomChips::COP1LCL, 2));
static_assert(!CustomChips::steers_the_copper(CustomChips::COPJMP2 + 2, 2));

// A request the copper raises reaches the processor about when the beam
// passes the MOVE that raises it. A frame run on only once the beam is more
// than half a frame past such a MOVE, as when the processor that runs the
// copper was held up, drops the request: taken now, it would come right
// before the next frame's, whose handler would find the last one's still
// at work. A request less late, and a MOVE that clears, still count.
void a_request_the_beam_left_long_ago_is_dropped() {
    constexpr u32 kCopper = 0x0010;
    Rig r;
    r.put(kList, {0x8001, 0xFFFE, 0x009C, 0x8010, 0xFFFF, 0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    CopperBeam beam;

    // On time.
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    beam.beam_at(1, 0x40);
    beam.run_to_line(0x40);
    CHECK_EQ(r.chips.intreq() & kCopper, 0u);
    beam.beam_at(1, 0x90);
    beam.run_to_line(0x90);
    CHECK_EQ(r.chips.intreq() & kCopper, kCopper);
    beam.finish();
    r.chips.write_word(CustomChips::INTREQ, kCopper);

    // Held up from line 0x40 until the next frame's line 0x80.
    beam.start(memory, r.chips, kPalTiming, *r.frame, 2);
    beam.beam_at(2, 0x40);
    beam.run_to_line(0x40);
    beam.beam_at(3, 0x80);
    beam.finish();
    CHECK_EQ(r.chips.intreq() & kCopper, 0u);

    // Held up until line 0xE4 of the same frame: 100 lines late.
    beam.start(memory, r.chips, kPalTiming, *r.frame, 4);
    beam.beam_at(4, 0x40);
    beam.run_to_line(0x40);
    beam.beam_at(4, 0xE4);
    beam.run_to_line(0xE4);
    CHECK_EQ(r.chips.intreq() & kCopper, kCopper);
    beam.finish();

    // Two frames late, even at the top of a frame.
    r.chips.write_word(CustomChips::INTREQ, kCopper);
    beam.start(memory, r.chips, kPalTiming, *r.frame, 5);
    beam.beam_at(7, 0);
    beam.finish();
    CHECK_EQ(r.chips.intreq() & kCopper, 0u);

    // A late MOVE that clears the request still clears it.
    r.put(kList, {0x8001, 0xFFFE, 0x009C, 0x0010, 0xFFFF, 0xFFFE});
    r.chips.write_word(CustomChips::INTREQ, CustomChips::kSetClear | kCopper);
    beam.start(memory, r.chips, kPalTiming, *r.frame, 8);
    beam.beam_at(9, 0x80);
    beam.finish();
    CHECK_EQ(r.chips.intreq() & kCopper, 0u);
}

// A MOVE to BLTSIZE starts a blit that runs within the blitter's words of
// each call; the copper waits for it before a MOVE to a blitter register
// and at a WAIT with BFD clear, and goes on once a later call ends it.
void copper_blits_run_within_the_words_allowed() {
    Rig r;
    constexpr u32 kSource = 0x4000;
    constexpr u32 kTarget = 0x6000;
    for (u32 i = 0; i < 64; ++i) {
        r.put(kSource + i * 2, {static_cast<u16>(0x2000 + i)});
    }
    r.chips.set_chip_memory(r.memory.data(), static_cast<u32>(r.memory.size()));
    r.chips.write_word(CustomChips::COPCON, CustomChips::kCopperDanger);
    // Copy 64 words as 4 by 16, then write BLTCON1, set the colour red, wait
    // for the blitter and the beam at line 0x40, and set it green.
    r.put(kList, {0x0040, 0x09F0, 0x0042, 0x0000, 0x0044, 0xFFFF, 0x0046, 0xFFFF,
                  0x0050, 0x0000, 0x0052, static_cast<u16>(kSource), 0x0054, 0x0000,
                  0x0056, static_cast<u16>(kTarget), 0x0064, 0x0000, 0x0066, 0x0000,
                  0x0058, static_cast<u16>((16 << 6) | 4), 0x0042, 0x0000,
                  0x0180, kRed, 0x4001, 0x7FFE, 0x0180, kGreen, 0xFFFF, 0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    CopperBeam beam;
    beam.allow_blit_words(16);
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    beam.run_to_line(10);
    CHECK(r.chips.blitter_busy());
    CHECK((r.chips.read_word(CustomChips::DMACONR, VideoNow{}) & CustomChips::kBlitterBusy) != 0);
    CHECK_EQ(r.memory[kTarget + 31], 0x0Fu);
    CHECK_EQ(r.memory[kTarget + 33], 0u);
    // The copper waits before BLTCON1, so red is not set yet.
    CHECK_EQ(r.chips.colour(0), 0u);
    CHECK_EQ(r.chips.intreq() & CustomChips::kBlitterInterrupt, 0);

    beam.allow_blit_words(32);
    beam.run_to_line(20);
    CHECK(r.chips.blitter_busy());
    CHECK_EQ(r.chips.colour(0), 0u);

    beam.allow_blit_words(32);
    beam.run_to_line(30);
    CHECK(!r.chips.blitter_busy());
    CHECK((r.chips.intreq() & CustomChips::kBlitterInterrupt) != 0);
    CHECK_EQ(r.chips.colour(0), kRed);
    for (u32 i = 0; i < 64; ++i) {
        CHECK_EQ(r.memory[kTarget + i * 2 + 1], static_cast<u8>(i));
    }
    beam.finish();
    CHECK_EQ(r.chips.colour(0), kGreen);
    CHECK_EQ(r.at(0x41, kVisible), kGreen);

    // A blit still running at a WAIT with BFD clear holds the copper there,
    // past the line it waits for, until the blit ends.
    constexpr u32 kSecond = kList + 0x100;
    r.chips.write_word(CustomChips::COLOR00, 0);
    r.put(kSecond, {0x0052, static_cast<u16>(kSource), 0x0056, static_cast<u16>(kTarget),
                    0x0058, static_cast<u16>((16 << 6) | 4), 0x0180, kRed, 0x4001, 0x7FFE,
                    0x0180, kGreen, 0xFFFF, 0xFFFE});
    r.point_cop1lc(kSecond);
    beam.allow_blit_words(8);
    beam.start(memory, r.chips, kPalTiming, *r.frame, 2);
    beam.run_to_line(0x50);
    CHECK(r.chips.blitter_busy());
    CHECK_EQ(r.chips.colour(0), kRed);
    beam.allow_blit_words(64);
    beam.run_to_line(0x60);
    CHECK(!r.chips.blitter_busy());
    CHECK_EQ(r.chips.colour(0), kGreen);
    beam.finish();
    CHECK_EQ(r.at(0x4F, kVisible), kRed);
    CHECK_EQ(r.at(0x60, kVisible), kGreen);
}

// What a write's hook has the copper do while the write runs its blit, as
// a copper on the same processor does when a tick lands in the write.
struct CopperInWrite {
    CopperBeam* beam;
    CustomChips* chips;
    u32 calls = 0;
    u32 line = 5;
    bool busy_in_hook = false;
};

void copper_runs_in_the_write(void* ctx, u32, u32) {
    auto& in_write = *static_cast<CopperInWrite*>(ctx);
    if (++in_write.calls == 1) {
        in_write.beam->run_to_line(in_write.line);
        in_write.busy_in_hook = in_write.chips->blitter_busy();
    }
}

// A copper that reaches its MOVE to BLTSIZE while a write holds the blitter
// waits without spinning and without losing the MOVE: it runs on the next
// call, once, and the write's blit is not run twice.
void a_copper_blit_waits_while_a_write_holds_the_blitter() {
    Rig r;
    constexpr u32 kTarget = 0x4000;
    for (u32 i = 0; i < 4; ++i) {
        r.put(kTarget + i * 2, {0xFFFF});
    }
    r.chips.set_chip_memory(r.memory.data(), static_cast<u32>(r.memory.size()));
    r.chips.write_word(CustomChips::COPCON, CustomChips::kCopperDanger);
    r.chips.write_word(CustomChips::BLTCON0, 0x0100);
    r.chips.write_word(CustomChips::BLTCON1, 0);
    r.chips.write_word(CustomChips::BLTAFWM, 0xFFFF);
    r.chips.write_word(CustomChips::BLTALWM, 0xFFFF);
    r.chips.write_word(CustomChips::BLTDMOD, 0);
    r.chips.write_word(CustomChips::BLTDPTH, 0);
    r.chips.write_word(CustomChips::BLTDPTL, static_cast<u16>(kTarget));
    // One MOVE to BLTSIZE for a one-word clear, then red.
    r.put(kList, {0x0058, static_cast<u16>((1 << 6) | 1), 0x0180, kRed, 0xFFFF, 0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    CopperBeam beam;
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    CopperInWrite in_write{&beam, &r.chips};
    r.chips.set_written_hook(copper_runs_in_the_write, &in_write);
    r.chips.write_word(CustomChips::BLTSIZE, static_cast<u16>((1 << 6) | 1), 0);
    CHECK(in_write.calls >= 1);
    // The write's word is cleared; the copper's MOVE has not run in it.
    CHECK_EQ(r.memory[kTarget], 0u);
    CHECK_EQ(r.memory[kTarget + 2], 0xFFu);
    CHECK_EQ(r.chips.colour(0), 0u);
    r.chips.set_written_hook(nullptr, nullptr);
    beam.run_to_line(10);
    // The MOVE ran once: the next word is cleared and the one after it is not.
    CHECK_EQ(r.memory[kTarget + 2], 0u);
    CHECK_EQ(r.memory[kTarget + 4], 0xFFu);
    CHECK_EQ(r.chips.colour(0), kRed);
    beam.finish();
    CHECK_EQ(r.memory[kTarget + 4], 0xFFu);
}

// The fetch starts where the beam meets DDFSTRT. A list that moves DDFSTRT
// back to a place the beam has passed on its line, with the planes about
// to start, leaves that line without a fetch and its modulo: the planes
// start on the next line at the pointers the list wrote.
void a_fetch_start_the_beam_has_passed_waits_a_line() {
    Rig r(0x40000);
    enable_bitplanes(r);
    for (u32 row = 0; row < 4; ++row) {
        r.put(kPlanes + row * 40, {static_cast<u16>(0x1000 + row)});
    }
    std::vector<u16> list{0x0092, 0x005F, 0x0094, 0x00A7, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                          0x0108, 0x0028, 0x0100, 0x0200, 0x500F, 0xFFFE, 0x0100, 0x1200,
                          0x00E0, 0x0000, 0x00E2, static_cast<u16>(kPlanes)};
    for (u32 i = 0; i < 9; ++i) {
        list.insert(list.end(), {0x0182, kRed});
    }
    // The 12th MOVE after the WAIT runs at colour clock 0x3C, past 0x38.
    list.insert(list.end(), {0x0092, 0x0038, 0x0094, 0x00D0, 0x0108, 0x0000, 0xFFFF, 0xFFFE});
    u32 at = kList;
    for (u16 word : list) {
        r.put(at, {word});
        at += 2;
    }
    r.run(kPalTiming);
    CHECK_EQ(r.frame->bitplanes[0x50].planes, 0u);
    CHECK_EQ(r.frame->bitplanes[0x51].planes, 1u);
    CHECK_EQ(r.frame->bitplanes[0x51].words, 20u);
    CHECK_EQ(r.frame->bitplanes[0x51].data[0][0], 0x1000u);
    CHECK_EQ(r.frame->bitplanes[0x52].data[0][0], 0x1001u);
    CHECK_EQ(r.frame->bitplanes[0x53].data[0][0], 0x1002u);
}

// The plane fetch slots hold the copper off the bus until the fetch's last
// slot is past, so the pointers the list writes then stand for the next
// line rather than taking the fetch's modulo.
void eight_aga_planes_keep_the_copper_off_their_slots() {
    constexpr u32 kNew6 = 0x10000;
    constexpr u32 kNew7 = 0x11000;
    constexpr u32 kNew8 = 0x12000;
    Rig r(0x40000);
    r.chips.set_chipset(Chipset::Aga);
    enable_bitplanes(r);
    std::vector<u16> list{0x01FC, 0x0003, 0x0100, 0x0210, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                          0x0092, 0x0068, 0x0094, 0x00B0, 0x0108, 0x0100, 0x010A, 0x0100};
    for (u32 plane = 0; plane < CustomChips::kBitplanes; ++plane) {
        const u32 at = 0x4000 + plane * 0x200;
        const u16 reg = static_cast<u16>(CustomChips::BPL1PTH + plane * 4);
        list.insert(list.end(), {reg, static_cast<u16>(at >> 16), static_cast<u16>(reg + 2),
                                 static_cast<u16>(at)});
    }
    list.insert(list.end(), {0x50C9, 0xFFFE,
                             0x00F4, static_cast<u16>(kNew6 >> 16),
                             0x00F6, static_cast<u16>(kNew6),
                             0x00F8, static_cast<u16>(kNew7 >> 16),
                             0x00FA, static_cast<u16>(kNew7),
                             0x00FC, static_cast<u16>(kNew8 >> 16),
                             0x00FE, static_cast<u16>(kNew8),
                             0xFFFF, 0xFFFE});
    u32 at = kList;
    for (u16 word : list) {
        r.put(at, {word});
        at += 2;
    }
    r.put(kNew6, {0x1111});
    r.put(kNew6 + 0x100, {0x2222});
    r.put(kNew7, {0x3333});
    r.put(kNew7 + 0x100, {0x4444});
    r.put(kNew8, {0x5555});
    r.put(kNew8 + 0x100, {0x6666});
    r.run(kPalTiming);
    CHECK_EQ(r.frame->bitplanes[0x51].data[5][0], 0x1111u);
    CHECK_EQ(r.frame->bitplanes[0x51].data[6][0], 0x3333u);
    CHECK_EQ(r.frame->bitplanes[0x51].data[7][0], 0x5555u);
}

// High resolution planes take a slot on every even colour clock of their
// fetch, holding the copper off the bus; low resolution ones take only the
// slots of the planes they fetch.
void high_resolution_planes_hold_the_copper_off_the_bus() {
    const auto split = [](u16 con0, u16 start, u16 stop) {
        Rig r;
        enable_bitplanes(r);
        std::vector<u16> list{0x0100, con0, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                              0x0092, start, 0x0094, stop};
        const u32 planes = (con0 >> 12) & 7;
        for (u32 plane = 0; plane < planes; ++plane) {
            const u32 at = 0x4000 + plane * 0x200;
            const u16 reg = static_cast<u16>(CustomChips::BPL1PTH + plane * 4);
            list.insert(list.end(), {reg, static_cast<u16>(at >> 16),
                                     static_cast<u16>(reg + 2), static_cast<u16>(at)});
        }
        list.insert(list.end(), {0x5041, 0xFFFE, 0x0180, kRed, 0xFFFF, 0xFFFE});
        u32 at = kList;
        for (u16 word : list) {
            r.put(at, {word});
            at += 2;
        }
        r.run(kPalTiming);
        CHECK_EQ(r.frame->line[0x50].count, 2u);
        return u32{r.frame->line[0x50].segments[1].hpos};
    };
    CHECK_EQ(split(0xC200, 0x003C, 0x00D4), 0xDCu);
    CHECK_EQ(split(0x4200, 0x0038, 0x00D0), 0x42u);
    CHECK_EQ(split(0x6200, 0x0038, 0x00D0), 0x44u);
}

// BPLCON0 and FMODE of a display mode tests/fixtures/fetch_slots.txt names:
// "none" for no planes, else lores, hires or shres, the planes, and -2x or
// -4x for a wide fetch.
struct SlotMode {
    u16 con0;
    u16 fmode;
};

SlotMode slot_mode(const std::string& name) {
    if (name.starts_with("none")) {
        return {0x0200, 0};
    }
    u16 con0 = 0x0200;
    if (name.starts_with("hires")) {
        con0 |= 0x8000;
    } else if (name.starts_with("shres")) {
        con0 |= 0x0040;
    }
    const u32 planes = static_cast<u32>(name.at(5) - '0');
    con0 |= static_cast<u16>(((planes & 7) << 12) | ((planes & 8) != 0 ? 0x0010 : 0));
    const u16 fmode = name.ends_with("-2x") ? 1 : name.ends_with("-4x") ? 3 : 0;
    return {con0, fmode};
}

// The colour clocks of the colour changes of a line that waits for colour
// clock hpos and then makes 12 MOVEs to COLOR00, red and blue in turn, under
// mode, its planes fetched from DDFSTRT 0x60 to DDFSTOP 0x80, as
// tools/m68k/fetchslots.s has them.
std::vector<u32> slot_edges(SlotMode mode, u16 hpos) {
    constexpr u32 kZeros = 0x8000;
    constexpr u16 kLine = 0x50;
    Rig r(0x20000);
    r.chips.set_chipset(Chipset::Aga);
    enable_bitplanes(r);
    std::vector<u16> list{0x01FC, mode.fmode, 0x0100, mode.con0, 0x008E, 0x2C81,
                          0x0090, 0x2CC1, 0x0092, 0x0060, 0x0094, 0x0080};
    for (u32 plane = 0; plane < CustomChips::kBitplanes; ++plane) {
        const u16 reg = static_cast<u16>(CustomChips::BPL1PTH + plane * 4);
        list.insert(list.end(), {reg, static_cast<u16>(kZeros >> 16), static_cast<u16>(reg + 2),
                                 static_cast<u16>(kZeros)});
    }
    list.insert(list.end(), {static_cast<u16>((kLine << 8) | hpos | 1), 0xFFFE});
    for (u32 move = 0; move < 12; ++move) {
        list.insert(list.end(), {0x0180, move % 2 == 0 ? kRed : kBlue});
    }
    list.insert(list.end(), {0xFFFF, 0xFFFE});
    u32 at = kList;
    for (u16 word : list) {
        r.put(at, {word});
        at += 2;
    }
    r.run(kPalTiming);
    const CopperLine& line = r.frame->line[kLine];
    std::vector<u32> edges;
    for (u32 i = 1; i < line.count; ++i) {
        edges.push_back(line.segments[i].hpos);
    }
    return edges;
}

// The copper's MOVEs land beside the plane fetch where an A1200 in FS-UAE
// shows them, for every mode and WAIT colour clock of
// tests/fixtures/fetch_slots.txt (tools/fetch_slots.py): the fixture gives
// each change in colour clocks from the first change of the line without
// planes that waits for the same colour clock.
void copper_moves_beside_the_fetch_land_as_on_an_a1200() {
    std::ifstream file("tests/fixtures/fetch_slots.txt");
    CHECK(file.good());
    u32 groups = 0;
    std::string text;
    while (std::getline(file, text)) {
        if (text.empty() || text.front() == '#') {
            continue;
        }
        std::istringstream in(text);
        std::string name;
        std::string phase;
        in >> name >> phase;
        const u16 hpos = static_cast<u16>(std::stoul(phase, nullptr, 16));
        std::vector<u32> wanted;
        for (u32 value = 0; in >> value;) {
            wanted.push_back(value);
        }
        const u32 first = slot_edges(slot_mode("none"), hpos).at(0);
        std::vector<u32> got = slot_edges(slot_mode(name), hpos);
        for (u32& edge : got) {
            edge -= first;
        }
        if (got != wanted) {
            std::fprintf(stderr, "%s at 0x%02X:", name.c_str(), hpos);
            for (u32 edge : got) {
                std::fprintf(stderr, " %u", edge);
            }
            std::fprintf(stderr, ", not as in the fixture\n");
        }
        CHECK(got == wanted);
        ++groups;
    }
    CHECK_EQ(groups, 96u);
}

// Four planes at kPlanes and up in zeroed chip memory, BPLCON0 con0, fetch
// start and stop, and the PAL window from 0x2C81 to 0x2CC1.
void set_four_plane_display(Rig& r, u16 con0, u16 start, u16 stop) {
    r.chips.write_word(CustomChips::BPLCON0, con0);
    r.chips.write_word(CustomChips::DDFSTRT, start);
    r.chips.write_word(CustomChips::DDFSTOP, stop);
    r.chips.write_word(CustomChips::DIWSTRT, 0x2C81);
    r.chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
    for (u32 plane = 0; plane < 4; ++plane) {
        const u32 at = kPlanes + plane * kPlaneBytes;
        const u32 reg = CustomChips::BPL1PTH + plane * 4;
        r.chips.write_word(reg, static_cast<u16>(at >> 16));
        r.chips.write_word(reg + 2, static_cast<u16>(at));
    }
}

// A high resolution four-plane fetch takes every even colour clock it spans,
// 80 a line, on the 256 lines of the PAL window.
void a_static_hires_frame_counts_its_even_slots() {
    Rig r(0x40000);
    enable_bitplanes(r);
    set_four_plane_display(r, 0xC200, 0x003C, 0x00D4);
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    static_copper_frame(memory, r.chips, kPalTiming, *r.frame);
    CHECK_EQ(r.frame->taken_even, 256u * 80u);
}

// A low resolution four-plane fetch has its planes in the odd colour clocks
// of each eight-clock fetch and takes none of the even slots.
void a_static_lores_frame_takes_no_even_slots() {
    Rig r(0x40000);
    enable_bitplanes(r);
    set_four_plane_display(r, 0x4200, 0x0038, 0x00D0);
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    static_copper_frame(memory, r.chips, kPalTiming, *r.frame);
    CHECK_EQ(r.frame->taken_even, 0u);
}

// A list that changes BPLCON0 from four high resolution planes to four low
// resolution ones on line 0x90, 100 lines after the window starts at 0x2C,
// takes their even slots on those 100 lines only.
void a_beam_list_turns_hires_planes_lores_on_line_0x90() {
    Rig r(0x40000);
    enable_bitplanes(r);
    set_four_plane_display(r, 0xC200, 0x003C, 0x00D4);
    r.put(kList, {0x9007, 0xFFFE, 0x0100, 0x4200, 0xFFFF, 0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    CopperBeam beam;
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    beam.finish();
    CHECK_EQ(r.frame->taken_even, 100u * 80u);
}

constexpr u16 kColor07 = static_cast<u16>(CustomChips::COLOR00 + 7 * 2);
constexpr u32 kColourPlanes = 0x8000;
constexpr u32 kColourPlaneStride = 0x1000;

// Three high resolution planes, their pointers at kColourPlanes and up,
// COLOR07 red, and a list writing it blue on line 0x40 after a WAIT at
// colour clock hpos.
void put_colour_write_list(Rig& r, u16 hpos) {
    enable_bitplanes(r);
    r.chips.write_word(CustomChips::BPLCON0, 0xB200);
    r.chips.write_word(CustomChips::DDFSTRT, 0x0030);
    r.chips.write_word(CustomChips::DDFSTOP, 0x00D8);
    r.chips.write_word(CustomChips::DIWSTRT, 0x2C81);
    r.chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
    r.chips.write_word(kColor07, kRed);
    for (u32 plane = 0; plane < 3; ++plane) {
        const u32 at = kColourPlanes + plane * kColourPlaneStride;
        const u32 reg = CustomChips::BPL1PTH + plane * 4;
        r.chips.write_word(reg, static_cast<u16>(at >> 16));
        r.chips.write_word(reg + 2, static_cast<u16>(at));
    }
    r.put(kList, {static_cast<u16>(0x4000 | hpos | 1), 0xFFFE, kColor07, kBlue, 0xFFFF,
                  0xFFFE});
}

// The address of word of line 0x40 in plane, fetched from its base in the
// colour tests' memory.
u32 colour_line_word(Rig& r, u32 plane, u32 word) {
    const u32 words = plane_fetch(r.chips).words;
    return kColourPlanes + plane * kColourPlaneStride + (0x40 - 0x2C) * words * 2 + word * 2;
}

// A colour written on a line after its fetch starts and before it shows a
// plane pixel counts for the whole line.
void a_colour_written_before_the_first_plane_pixel_takes_the_line() {
    Rig r;
    put_colour_write_list(r, 0x40);
    // The first set bit is in plane 1's word 6, past the MOVE.
    r.put(colour_line_word(r, 0, 6), {0x8000});
    r.run(kPalTiming);
    CHECK_EQ(r.frame->bitplanes[0x40].palette[7], rgb12(kBlue));
    CHECK_EQ(r.frame->bitplanes[0x41].palette[7], rgb12(kBlue));
    CHECK_EQ(r.frame->bitplanes[0x3F].palette[7], rgb12(kRed));
}

// A plane pixel already output keeps the line's colours: a colour written
// after it does not retake the palette.
void a_colour_written_after_a_plane_pixel_keeps_the_line_palette() {
    Rig r;
    put_colour_write_list(r, 0x50);
    // Words 0 to 2 lie left of the window at 0x81; word 3 is the first
    // shown, so a plane pixel is output before the MOVE.
    r.put(colour_line_word(r, 0, 3), {0xFFFF});
    r.run(kPalTiming);
    CHECK_EQ(r.frame->bitplanes[0x40].palette[7], rgb12(kRed));
    CHECK_EQ(r.frame->bitplanes[0x41].palette[7], rgb12(kBlue));
    CHECK_EQ(r.frame->bitplanes[0x3F].palette[7], rgb12(kRed));
}

// Colours written again and again along a line: the last one before the first
// plane pixel is the line's, and the next line starts over.
void colours_written_along_a_line_count_up_to_its_first_plane_pixel() {
    Rig r;
    put_colour_write_list(r, 0x40);
    r.put(kList, {0x4041, 0xFFFE, kColor07, kBlue, kColor07, kGreen, 0x4081, 0xFFFE, kColor07,
                  kRed, kColor07, kBlue, 0x4141, 0xFFFE, kColor07, kGreen, kColor07, kRed, 0xFFFF,
                  0xFFFE});
    // Line 0x40's first set bit lies between its two groups of MOVEs, line
    // 0x41 has none.
    r.put(colour_line_word(r, 0, 6), {0x8000});
    r.run(kPalTiming);
    CHECK_EQ(r.frame->bitplanes[0x40].palette[7], rgb12(kGreen));
    CHECK_EQ(r.frame->bitplanes[0x41].palette[7], rgb12(kRed));
}

// Each frame looks at every row once, from where the frame before stopped.
void the_row_sweep_goes_on_where_it_stopped() {
    RowSweep sweep;
    sweep.restart(4);
    CHECK(!sweep.done());
    CHECK_EQ(sweep.next(), 0u);
    CHECK_EQ(sweep.next(), 1u);
    // The next frame comes before the last two rows were looked at: it
    // starts with them.
    sweep.restart(4);
    CHECK_EQ(sweep.next(), 2u);
    CHECK_EQ(sweep.next(), 3u);
    CHECK_EQ(sweep.next(), 0u);
    CHECK_EQ(sweep.next(), 1u);
    CHECK(sweep.done());
    // A smaller window starts from its top when the place is past it.
    sweep.restart(4);
    CHECK_EQ(sweep.next(), 2u);
    CHECK_EQ(sweep.next(), 3u);
    sweep.restart(3);
    CHECK_EQ(sweep.next(), 0u);
    CHECK_EQ(sweep.next(), 1u);
    CHECK_EQ(sweep.next(), 2u);
    CHECK(sweep.done());
    sweep.restart(0);
    CHECK(sweep.done());
}

// The sweep counts the rows looked at since the frame came.
void the_row_sweep_counts_the_rows_looked_at() {
    RowSweep sweep;
    sweep.restart(4);
    CHECK_EQ(sweep.looked(), 0u);
    (void)sweep.next();
    (void)sweep.next();
    CHECK_EQ(sweep.looked(), 2u);
    sweep.restart(4);
    CHECK_EQ(sweep.looked(), 0u);
}

// What the beam has left is final: later steps of the frame change neither
// the colours nor the planes of those lines, and the count never goes back.
void the_lines_the_beam_left_are_final() {
    Rig r;
    r.put(kList, {0x0180, kRed, 0x5001, 0xFFFE, 0x0180, kBlue, 0xFFFF, 0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    CopperBeam beam;
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    CHECK_EQ(beam.lines_done(), 0u);
    beam.run_to_line(0x50);
    CHECK_EQ(beam.lines_done(), 0x50u);
    const CopperLine left = r.frame->line[0x4F];
    beam.run_to_line(0x60);
    CHECK_EQ(beam.lines_done(), 0x60u);
    CHECK(r.frame->line[0x4F] == left);
    CHECK_EQ(r.at(0x51, 0), kBlue);
    CHECK_EQ(r.at(0x4F, kVisible), kRed);
    beam.run_to_line(0x20);
    CHECK_EQ(beam.lines_done(), 0x60u);
    beam.finish();
    CHECK_EQ(beam.lines_done(), 313u);
}

// A request a handler serves holds the copper and the fetches right after
// the MOVE that raised it: a handler that runs late still changes the
// lines after the request, as the chips' processor, which takes it at
// once, does. Released, the copper runs on, and a frame's end runs it to
// the end whatever it waits at. A request INTENA does not enable, or one
// no handler serves, holds nothing; hold holds the copper where it is.
void a_served_request_holds_the_copper_until_released() {
    constexpr u16 kCopper = CustomChips::kCopperInterrupt;
    Rig r(0x40000);
    enable_bitplanes(r);
    r.chips.write_word(CustomChips::BPLCON0, 0x2200);
    r.chips.write_word(CustomChips::DDFSTRT, 0x0038);
    r.chips.write_word(CustomChips::DDFSTRT + 2, 0x00D0);
    r.chips.write_word(CustomChips::DIWSTRT, 0x2C81);
    r.chips.write_word(CustomChips::DIWSTRT + 2, 0x2CC1);
    r.chips.write_word(CustomChips::COLOR00 + 2, kRed);
    r.chips.write_word(CustomChips::COLOR00 + 4, kRed);
    r.chips.write_word(CustomChips::INTENA,
                       CustomChips::kSetClear | CustomChips::kMasterEnable | kCopper);
    // At line 0x80 the copper raises the request and sets colour 2 blue.
    r.put(kList, {0x8001, 0xFFFE, 0x009C, 0x8010, 0x0184, kBlue, 0xFFFF, 0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    const auto point_planes = [&r] {
        r.chips.write_word(CustomChips::BPL1PTH, static_cast<u16>(kPlanes >> 16));
        r.chips.write_word(CustomChips::BPL1PTH + 2, static_cast<u16>(kPlanes));
    };
    CopperBeam beam;
    beam.hold_at_requests(kCopper);

    point_planes();
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    beam.run_to_line(0xA0);
    CHECK_EQ(beam.held(), kCopper);
    CHECK_EQ(r.chips.intreq() & kCopper, kCopper);
    // The WAIT wakes 2 colour clocks into the line, the MOVE takes 4.
    CHECK_EQ(beam.held_clock(), beam_clock(kPalTiming, 1, 0x80, 6));
    CHECK_EQ(beam.lines_done(), 0x80u);
    CHECK_EQ(r.chips.colour(2), kRed);
    // The handler, run while the beam is well past, sets colour 1 green.
    r.chips.write_word(CustomChips::COLOR00 + 2, kGreen);
    beam.run_to_line(0xA0);
    CHECK_EQ(beam.lines_done(), 0x80u);
    beam.release();
    beam.run_to_line(0xA0);
    CHECK_EQ(beam.held(), 0);
    CHECK_EQ(beam.lines_done(), 0xA0u);
    CHECK_EQ(r.frame->bitplanes[0x7F].palette[1], rgb12(kRed));
    CHECK_EQ(r.frame->bitplanes[0x7F].palette[2], rgb12(kRed));
    CHECK_EQ(r.frame->bitplanes[0x80].palette[1], rgb12(kGreen));
    CHECK_EQ(r.frame->bitplanes[0x80].palette[2], rgb12(kBlue));

    // Held again, the frame's end runs the copper to the end.
    r.chips.write_word(CustomChips::COLOR00 + 4, kRed);
    r.chips.write_word(CustomChips::INTREQ, kCopper);
    point_planes();
    beam.start(memory, r.chips, kPalTiming, *r.frame, 2);
    beam.run_to_line(0xA0);
    CHECK_EQ(beam.held(), kCopper);
    beam.finish();
    CHECK_EQ(beam.lines_done(), 313u);
    CHECK_EQ(r.frame->bitplanes[0x80].palette[2], rgb12(kBlue));

    // With INTENA's bit off, or none to hold at, the copper runs on.
    for (const u16 intena : {kCopper, CustomChips::kMasterEnable}) {
        r.chips.write_word(CustomChips::INTENA, intena);
        r.chips.write_word(CustomChips::INTREQ, kCopper);
        point_planes();
        beam.start(memory, r.chips, kPalTiming, *r.frame, 3);
        beam.run_to_line(0xA0);
        CHECK_EQ(beam.held(), 0);
        CHECK_EQ(r.chips.intreq() & kCopper, kCopper);
        CHECK_EQ(beam.lines_done(), 0xA0u);
        r.chips.write_word(CustomChips::INTENA,
                           CustomChips::kSetClear | CustomChips::kMasterEnable | kCopper);
    }
    r.chips.write_word(CustomChips::INTREQ, kCopper);
    beam.hold_at_requests(0);
    point_planes();
    beam.start(memory, r.chips, kPalTiming, *r.frame, 4);
    beam.run_to_line(0xA0);
    CHECK_EQ(beam.held(), 0);
    CHECK_EQ(beam.lines_done(), 0xA0u);

    // Held at the frame's start, as for the vertical blank.
    point_planes();
    beam.start(memory, r.chips, kPalTiming, *r.frame, 5);
    beam.hold(CustomChips::kVerticalBlank);
    CHECK_EQ(beam.held_clock(), beam_clock(kPalTiming, 5, 0, 0));
    beam.run_to_line(0x40);
    CHECK_EQ(beam.lines_done(), 0u);
    CHECK_EQ(r.chips.bplpt(0), kPlanes);
    beam.release();
    beam.run_to_line(0x40);
    CHECK_EQ(beam.lines_done(), 0x40u);
    CHECK_EQ(r.chips.bplpt(0), kPlanes + 40 * (0x40 - 0x2C));
    beam.finish();
}

// A copper held at the top of its frame for a program's own vertical blank
// handler runs nothing past line 0 until the handler is served: a move
// after a WAIT loads what the handler wrote meanwhile, as it does on the
// chips, where the handler comes within a few lines of the frame's start.
void a_copper_held_for_a_handler_loads_what_it_wrote() {
    constexpr u16 kVertb = CustomChips::kVerticalBlank;
    Rig r(0x40000);
    enable_bitplanes(r);
    r.chips.write_word(CustomChips::BPLCON0, 0x2200);
    r.chips.write_word(CustomChips::DDFSTRT, 0x0038);
    r.chips.write_word(CustomChips::DDFSTRT + 2, 0x00D0);
    r.chips.write_word(CustomChips::DIWSTRT, 0x2C81);
    r.chips.write_word(CustomChips::DIWSTRT + 2, 0x2CC1);
    r.chips.write_word(CustomChips::BPL1PTH, static_cast<u16>(kPlanes >> 16));
    r.chips.write_word(CustomChips::BPL1PTH + 2, static_cast<u16>(kPlanes));
    // At line 0x2E the copper loads colour 2 from the list.
    r.put(kList, {0x2E0F, 0xFFFE, 0x0184, kRed, 0xFFFF, 0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    CopperBeam beam;
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    beam.hold(kVertb);
    beam.run_to_line(0x40);
    CHECK_EQ(beam.lines_done(), 0u);
    // The handler rewrites the list while the copper waits.
    r.put(kList + 6, {kBlue});
    CHECK_EQ(beam.serve(kVertb, 1), beam_clock(kPalTiming, 1, 0, 0));
    beam.run_to_line(0x40);
    CHECK_EQ(beam.lines_done(), 0x40u);
    CHECK_EQ(r.frame->bitplanes[0x30].palette[2], rgb12(kBlue));
    beam.finish();
}

// Only a program that owns INTENA, with VERTB on, a handler of its own and
// no Disable, has the copper wait for its vertical blank.
void a_program_that_takes_the_vertical_blank_holds_the_copper() {
    constexpr u16 kOn = CustomChips::kMasterEnable | CustomChips::kVerticalBlank;
    CHECK(program_serves_vertical_blank(true, kOn, true, false));
    CHECK(!program_serves_vertical_blank(false, kOn, true, false));
    CHECK(!program_serves_vertical_blank(true, kOn, false, false));
    CHECK(!program_serves_vertical_blank(true, kOn, true, true));
    CHECK(!program_serves_vertical_blank(true, CustomChips::kVerticalBlank, true, false));
    CHECK(!program_serves_vertical_blank(true, CustomChips::kMasterEnable, true, false));
}

// The end of a frame, and the rest of one the beam has left, wait at no
// request. A request a wait held back is never late. Exec's call of
// handlers releases the wait for theirs, or for the vertical blank's in a
// frame the copper has yet to start, and no other.
void a_hold_stays_with_its_frame_and_its_handlers() {
    constexpr u16 kCopper = CustomChips::kCopperInterrupt;
    constexpr u16 kVertb = CustomChips::kVerticalBlank;
    constexpr u16 kBlit = CustomChips::kBlitterInterrupt;
    Rig r(0x40000);
    enable_bitplanes(r);
    r.chips.write_word(CustomChips::BPLCON0, 0x1200);
    r.chips.write_word(CustomChips::DDFSTRT, 0x0038);
    r.chips.write_word(CustomChips::DDFSTRT + 2, 0x00D0);
    r.chips.write_word(CustomChips::DIWSTRT, 0x2C81);
    r.chips.write_word(CustomChips::DIWSTRT + 2, 0x2CC1);
    r.chips.write_word(CustomChips::INTENA,
                       CustomChips::kSetClear | CustomChips::kMasterEnable | kCopper);
    // Requests at lines 0x80 and 0x90, and the blitter's at line 0x90.
    r.put(kList, {0x8001, 0xFFFE, 0x009C, 0x8010, 0x9001, 0xFFFE, 0x009C, 0x8010,
                  0x009C, 0x8040, 0xFFFF, 0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    const auto point_planes = [&r] {
        r.chips.write_word(CustomChips::BPL1PTH, static_cast<u16>(kPlanes >> 16));
        r.chips.write_word(CustomChips::BPL1PTH + 2, static_cast<u16>(kPlanes));
    };
    const auto clear = [&r] { r.chips.write_word(CustomChips::INTREQ, 0x7FFF); };
    CopperBeam beam;
    beam.hold_at_requests(kCopper);

    // The frame's end runs past both requests.
    clear();
    point_planes();
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    beam.run_to_line(0x85);
    CHECK_EQ(beam.held(), kCopper);
    clear();
    beam.finish();
    CHECK_EQ(beam.held(), 0);
    CHECK_EQ(beam.lines_done(), 313u);
    CHECK_EQ(r.chips.intreq() & (kCopper | kBlit), kCopper | kBlit);

    // The beam just into the next frame: the rest of this one, with a
    // request at line 0xD3 that is not late yet, waits for nothing.
    r.put(kList + 24, {0xD301, 0xFFFE, 0x009C, 0x8010, 0xFFFF, 0xFFFE});
    r.point_cop1lc(kList + 24);
    clear();
    point_planes();
    beam.start(memory, r.chips, kPalTiming, *r.frame, 2);
    beam.beam_at(3, 0x01);
    beam.run_to_line(kCopperMaxLines);
    CHECK_EQ(beam.held(), 0);
    CHECK_EQ(r.chips.intreq() & kCopper, kCopper);
    CHECK_EQ(beam.lines_done(), 313u);
    beam.finish();
    r.point_cop1lc(kList);

    // Released from line 0x80 with the beam far on, the request at 0x90
    // still comes.
    clear();
    point_planes();
    beam.start(memory, r.chips, kPalTiming, *r.frame, 4);
    beam.run_to_line(0x85);
    CHECK_EQ(beam.held(), kCopper);
    clear();
    beam.release();
    beam.beam_at(4, 0x130);
    beam.hold_at_requests(0);
    beam.run_to_line(0x130);
    CHECK_EQ(r.chips.intreq() & (kCopper | kBlit), kCopper | kBlit);
    beam.finish();
    beam.hold_at_requests(kCopper);

    // The vertical blank's servers leave a wait for the copper's request
    // in the copper's frame alone; its handler releases it.
    clear();
    point_planes();
    beam.start(memory, r.chips, kPalTiming, *r.frame, 5);
    beam.run_to_line(0x85);
    CHECK_EQ(beam.held(), kCopper);
    CHECK_EQ(beam.serve(kVertb, 5), ~0ull);
    CHECK_EQ(beam.held(), kCopper);
    CHECK_EQ(beam.serve(kBlit, 6), ~0ull);
    CHECK_EQ(beam.held(), kCopper);
    CHECK_EQ(beam.serve(kCopper, 5), beam_clock(kPalTiming, 5, 0x80, 6));
    CHECK_EQ(beam.held(), 0);
    // In a frame the copper has yet to start they release it, from that
    // frame's start.
    beam.run_to_line(0x95);
    CHECK_EQ(beam.held(), kCopper);
    CHECK_EQ(beam.serve(kVertb, 6), beam_clock(kPalTiming, 6, 0, 0));
    CHECK_EQ(beam.held(), 0);
    beam.finish();
    // And their own wait, at the frame's start.
    point_planes();
    beam.start(memory, r.chips, kPalTiming, *r.frame, 7);
    beam.hold(kVertb);
    CHECK_EQ(beam.serve(kVertb, 7), beam_clock(kPalTiming, 7, 0, 0));
    CHECK_EQ(beam.held(), 0);
    beam.finish();
}

// A DDFSTRT past the end of the line puts a line's fetch into the next one:
// the line is not final until the fetch has had its say.
void a_line_whose_fetch_is_yet_to_start_is_not_final() {
    Rig r;
    r.chips.write_word(CustomChips::DDFSTRT, 0x00FC);
    r.put(kList, {0xFFFF, 0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    CopperBeam beam;
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    beam.run_to_line(10);
    CHECK_EQ(beam.lines_done(), 9u);
    beam.finish();
    CHECK_EQ(beam.lines_done(), 313u);
}

// A frame drawn as the beam passes starts from its top, wherever the sweep
// had come to.
void the_row_sweep_restarts_at_the_top() {
    RowSweep sweep;
    sweep.restart(4);
    CHECK_EQ(sweep.next(), 0u);
    CHECK_EQ(sweep.next(), 1u);
    sweep.restart_at_top(4);
    CHECK_EQ(sweep.looked(), 0u);
    CHECK_EQ(sweep.peek(), 0u);
    CHECK_EQ(sweep.next(), 0u);
    CHECK_EQ(sweep.next(), 1u);
    CHECK_EQ(sweep.peek(), 2u);
    CHECK_EQ(sweep.next(), 2u);
    CHECK_EQ(sweep.next(), 3u);
    CHECK(sweep.done());
    sweep.restart_at_top(0);
    CHECK(sweep.done());
}

void windows_compare_equal() {
    CHECK(display_window(VideoStandard::Pal) == display_window(VideoStandard::Pal));
    CHECK(display_window(VideoStandard::Pal) != display_window(VideoStandard::Pal, true));
}

// A frame drawn to its last row lets the next be followed as the beam
// leaves its rows; one followed to the end stays drawn.
void a_drawn_frame_lets_the_next_be_followed() {
    FrameDraw draw;
    u32 row = 0;
    CHECK(draw.source() == FrameDraw::Source::None);
    CHECK(draw.drawn());
    FrameDraw::Change change = draw.finished(4, true);
    CHECK(change.ready);
    CHECK(!change.undrawn);
    CHECK(draw.source() == FrameDraw::Source::Whole);
    CHECK(!draw.drawn());
    for (u32 want = 0; want < 4; ++want) {
        CHECK(draw.next(4, row));
        CHECK_EQ(row, want);
    }
    CHECK(draw.drawn());

    change = draw.follow(4);
    CHECK(change.ready);
    CHECK(!change.undrawn);
    CHECK(draw.source() == FrameDraw::Source::Running);
    CHECK(!draw.next(0, row));
    CHECK(draw.next(2, row));
    CHECK_EQ(row, 0u);
    CHECK(draw.next(2, row));
    CHECK_EQ(row, 1u);
    CHECK(!draw.next(2, row));
    CHECK_EQ(draw.looked(), 2u);
    CHECK(draw.next(4, row));
    CHECK_EQ(row, 2u);
    CHECK(draw.next(4, row));
    CHECK_EQ(row, 3u);
    CHECK(draw.drawn());
    CHECK(!draw.next(4, row));

    change = draw.finished(4, true);
    CHECK(!change.ready);
    CHECK(draw.drawn());
    CHECK(draw.source() == FrameDraw::Source::Whole);
}

// Follows a frame of 4 rows and looks at the first two of them.
void follow_two_rows(FrameDraw& draw) {
    u32 row = 0;
    (void)draw.finished(4, true);
    while (draw.next(4, row)) {
    }
    (void)draw.follow(4);
    CHECK(draw.next(2, row));
    CHECK(draw.next(2, row));
}

// The beam overtakes the drawing: the same frame goes on, now whole, from
// the row the drawing stopped at.
void a_followed_frame_left_unfinished_goes_on_whole() {
    FrameDraw draw;
    u32 row = 0;
    follow_two_rows(draw);
    const FrameDraw::Change change = draw.finished(4, true);
    CHECK(!change.ready);
    CHECK(draw.source() == FrameDraw::Source::Whole);
    CHECK(!draw.drawn());
    CHECK(draw.next(0, row));
    CHECK_EQ(row, 2u);
    CHECK(draw.next(0, row));
    CHECK_EQ(row, 3u);
    CHECK(draw.drawn());
}

// A frame that is not drawn to its end is not followed.
void following_waits_for_a_drawn_frame() {
    FrameDraw draw;
    (void)draw.finished(4, true);
    CHECK(!draw.follow(4).ready);
    CHECK(draw.source() == FrameDraw::Source::Whole);

    FrameDraw fresh;
    CHECK(!fresh.follow(4).ready);
    CHECK(fresh.source() == FrameDraw::Source::None);
}

// A whole frame replaced before its last row counts as undrawn, and the
// sweep goes on where it stopped.
void a_whole_frame_replaced_unfinished_counts_as_undrawn() {
    FrameDraw draw;
    u32 row = 0;
    (void)draw.finished(4, true);
    CHECK(draw.next(0, row));
    CHECK(draw.next(0, row));
    const FrameDraw::Change change = draw.finished(4, true);
    CHECK(change.ready);
    CHECK(change.undrawn);
    for (u32 want : {2u, 3u, 0u, 1u}) {
        CHECK(draw.next(0, row));
        CHECK_EQ(row, want);
    }
    CHECK(draw.drawn());
}

// A followed frame whose window turns out another is drawn again.
void a_followed_frame_of_another_window_is_drawn_again() {
    FrameDraw draw;
    u32 row = 0;
    follow_two_rows(draw);
    const FrameDraw::Change change = draw.finished(6, false);
    CHECK(!change.ready);
    CHECK(draw.source() == FrameDraw::Source::Whole);
    CHECK_EQ(draw.looked(), 0u);
    for (u32 i = 0; i < 6; ++i) {
        CHECK(draw.next(0, row));
    }
    CHECK(draw.drawn());
}

// A redraw while following starts from the top again, and a reset forgets
// the frame.
void a_frame_can_be_redrawn_and_forgotten() {
    FrameDraw draw;
    u32 row = 0;
    follow_two_rows(draw);
    draw.redraw(4);
    CHECK(draw.source() == FrameDraw::Source::Running);
    CHECK(draw.next(4, row));
    CHECK_EQ(row, 0u);
    draw.reset();
    CHECK(draw.source() == FrameDraw::Source::None);
    CHECK(draw.drawn());
    const FrameDraw::Change change = draw.finished(4, true);
    CHECK(change.ready);
    CHECK(!change.undrawn);
}

// A followed frame the beam leaves with rows left rushes them out, and is
// complete once they have all been looked at.
void a_followed_frame_left_unfinished_rushes_its_rest_out() {
    FrameDraw draw;
    u32 row = 0;
    follow_two_rows(draw);
    CHECK(!draw.rushing());
    CHECK(!draw.take_complete());
    const FrameDraw::Change change = draw.finished(4, true);
    CHECK(!change.ready);
    CHECK(draw.source() == FrameDraw::Source::Whole);
    CHECK(draw.rushing());
    CHECK(!draw.take_complete());
    CHECK(!draw.take_complete());
    CHECK(draw.next(0, row));
    CHECK_EQ(row, 2u);
    CHECK(draw.rushing());
    CHECK(!draw.take_complete());
    CHECK(draw.next(0, row));
    CHECK_EQ(row, 3u);
    CHECK(!draw.rushing());
    CHECK(draw.drawn());
    CHECK(draw.take_complete());
    CHECK(!draw.take_complete());
}

// A whole frame is complete once its sweep has looked at every row, and is
// taken once for presenting; the next frame is complete in turn once its
// sweep ends.
void a_whole_frame_is_complete_once_its_sweep_is_done() {
    FrameDraw draw;
    u32 row = 0;
    CHECK(!draw.take_complete());
    const FrameDraw::Change first = draw.finished(4, true);
    CHECK(first.ready);
    CHECK(!first.undrawn);
    CHECK(!draw.take_complete());
    for (u32 want = 0; want < 4; ++want) {
        CHECK(!draw.take_complete());
        CHECK(draw.next(0, row));
        CHECK_EQ(row, want);
    }
    CHECK(draw.take_complete());
    CHECK(!draw.take_complete());
    const FrameDraw::Change second = draw.finished(4, true);
    CHECK(second.ready);
    CHECK(!second.undrawn);
    CHECK(!draw.take_complete());
    for (u32 i = 0; i < 4; ++i) {
        CHECK(draw.next(0, row));
    }
    CHECK(draw.drawn());
    CHECK(draw.take_complete());
    CHECK(!draw.take_complete());
}

// A whole frame replaced before its last row is never complete; only the
// frame that replaces it is, once its sweep ends.
void a_frame_replaced_before_its_sweep_ends_is_never_complete() {
    FrameDraw draw;
    u32 row = 0;
    (void)draw.finished(4, true);
    CHECK(draw.next(0, row));
    CHECK(draw.next(0, row));
    CHECK(!draw.take_complete());
    const FrameDraw::Change change = draw.finished(4, true);
    CHECK(change.ready);
    CHECK(change.undrawn);
    CHECK(!draw.take_complete());
    for (u32 want : {2u, 3u, 0u, 1u}) {
        CHECK(!draw.take_complete());
        CHECK(draw.next(0, row));
        CHECK_EQ(row, want);
    }
    CHECK(draw.take_complete());
    CHECK(!draw.take_complete());
}

// A frame followed as the beam passes is never complete, even when all its
// rows have been looked at; redrawing a complete frame makes it complete
// again once its sweep ends.
void a_running_frame_is_never_complete_and_a_redraw_is_taken_again() {
    FrameDraw draw;
    u32 row = 0;
    (void)draw.finished(4, true);
    while (draw.next(0, row)) {
    }
    CHECK(draw.take_complete());
    CHECK(!draw.take_complete());
    draw.redraw(4);
    CHECK(!draw.take_complete());
    for (u32 i = 0; i < 4; ++i) {
        CHECK(!draw.take_complete());
        CHECK(draw.next(0, row));
    }
    CHECK(draw.take_complete());
    CHECK(!draw.take_complete());

    FrameDraw running;
    (void)running.finished(4, true);
    while (running.next(0, row)) {
    }
    (void)running.follow(4);
    CHECK(running.source() == FrameDraw::Source::Running);
    for (u32 i = 0; i < 4; ++i) {
        CHECK(running.next(4, row));
    }
    CHECK(running.drawn());
    CHECK(!running.take_complete());
}

// The rows due grow evenly through the frame, and are all of them by the
// tick that ends with it, or later.
void rows_come_due_through_the_frame() {
    CHECK_EQ(rows_due(256, 0, 1000, 20000), 12u);
    CHECK_EQ(rows_due(256, 9000, 1000, 20000), 128u);
    CHECK_EQ(rows_due(256, 18999, 1000, 20000), 255u);
    CHECK_EQ(rows_due(256, 19000, 1000, 20000), 256u);
    CHECK_EQ(rows_due(256, 50000, 1000, 20000), 256u);
    CHECK_EQ(rows_due(256, 0, 1000, 0), 256u);
}

// A tick draws to its floor, and on to its ceiling only while behind.
void a_tick_draws_to_its_floor_and_catches_up_to_its_ceiling() {
    constexpr DrawPace pace{300, 750};
    CHECK(keeps_drawing(0, 0, 0, pace));
    CHECK(keeps_drawing(299, 40, 12, pace));
    CHECK(!keeps_drawing(300, 40, 12, pace));
    CHECK(keeps_drawing(300, 11, 12, pace));
    CHECK(keeps_drawing(749, 11, 12, pace));
    CHECK(!keeps_drawing(750, 11, 12, pace));
    CHECK(!keeps_drawing(400, 12, 12, pace));
}

// A blanked line is black outside the columns of its window, on the plain
// path and on the wide one alike, and all black when nothing is inside.
void a_blanked_line_is_black_outside_its_window() {
    const DisplayWindow over = display_window(VideoStandard::Pal, true);
    CopperLine line{};
    line.count = 1;
    line.segments[0] = CopperSegment{0, 0xFF0000};
    line.blank = true;
    line.shown_from = 0x102;
    line.shown_to = 0x382;
    const auto check_row = [&](const BitplaneLine& planes) {
        u32 row[kMaxWindowColumns]{};
        window_row(line, planes, over, row);
        CHECK_EQ(row[0], 0u);
        CHECK_EQ(row[0x51], 0u);
        CHECK_EQ(row[0x52], 0xFF0000u);
        CHECK_EQ(row[0x2D1], 0xFF0000u);
        CHECK_EQ(row[0x2D2], 0u);
        CHECK_EQ(row[over.columns() - 1], 0u);
    };
    const BitplaneLine none{};
    check_row(none);
    BitplaneLine wide{};
    wide.planes = 1;
    wide.shres = true;
    wide.first = 0x81;
    wide.window_start = 0x81;
    wide.window_stop = 0x1C1;
    check_row(wide);
    line.shown_to = line.shown_from;
    u32 row[kMaxWindowColumns]{};
    window_row(line, none, over, row);
    for (u32 x = 0; x < over.columns(); ++x) {
        CHECK_EQ(row[x], 0u);
    }
}

// BPLCON3's BRDRBLNK, with BPLCON0's ECSENA, shows the border black: the
// lines above and below the display window and the columns either side of
// it. Inside, COLOR00 shows on a line whose planes are fetched; a line that
// fetches none never opens the window and is border all through. An
// original Denise has neither bit.
void brdrblnk_shows_the_border_black() {
    const DisplayWindow window = display_window(VideoStandard::Pal, true);
    const u32 from = 2 * 0x81 - 2 * window.left;
    const u32 to = 2 * 0x1C1 - 2 * window.left;
    const auto row = [&window](Chipset chipset, u16 con0, u32 line) {
        Rig r;
        r.chips.set_chipset(chipset);
        enable_bitplanes(r);
        r.put(kList, {0x0180, kRed, 0x008E, 0x2C81, 0x0090, 0x2CC1, 0x0100, con0,
                      0x0106, 0x0020, 0x0092, 0x0038, 0x0094, 0x00D0, 0x00E0,
                      static_cast<u16>(kPlanes >> 16), 0x00E2, static_cast<u16>(kPlanes),
                      0xFFFF, 0xFFFE});
        r.run(kPalTiming);
        std::vector<u32> columns(window.columns());
        window_row(r.frame->line[line], r.frame->bitplanes[line], window, columns.data());
        return columns;
    };
    for (const Chipset chipset : {Chipset::Ecs, Chipset::Aga, Chipset::Hombre}) {
        for (const u32 line : {0x2Bu, 0x12Cu}) {
            for (const u32 colour : row(chipset, 0x1201, line)) {
                CHECK_EQ(colour, 0u);
            }
        }
        for (const u32 line : {0x2Cu, 0x12Bu}) {
            const std::vector<u32> shown = row(chipset, 0x1201, line);
            CHECK_EQ(shown[0], 0u);
            CHECK_EQ(shown[from - 1], 0u);
            CHECK_EQ(shown[from], 0xFF0000u);
            CHECK_EQ(shown[to - 1], 0xFF0000u);
            CHECK_EQ(shown[to], 0u);
            // No planes, no window.
            for (const u32 colour : row(chipset, 0x0201, line)) {
                CHECK_EQ(colour, 0u);
            }
        }
        // Without ECSENA the border shows COLOR00.
        CHECK_EQ(row(chipset, 0x1200, 0x2B)[0], 0xFF0000u);
        CHECK_EQ(row(chipset, 0x0200, 0x2C)[0], 0xFF0000u);
    }
    CHECK_EQ(row(Chipset::Ocs, 0x1201, 0x2B)[0], 0xFF0000u);
    CHECK_EQ(row(Chipset::Ocs, 0x1201, 0x2C)[0], 0xFF0000u);
}

}  // namespace

// Without a copper list the frame is the registers themselves: each line
// starts in COLOR00, and a later write to it is seen by the next frame.
void a_static_frame_shows_the_registers() {
    Rig r;
    r.chips.write_word(CustomChips::COLOR00, kGreen);
    static_copper_frame(CopperMemory{r.memory.data(), static_cast<u32>(r.memory.size())}, r.chips,
                        kNtscTiming, *r.frame);
    CHECK_EQ(r.frame->lines, 263u);
    CHECK_EQ(r.at(0, 0), kGreen);
    CHECK_EQ(r.at(262, 0xE2), kGreen);

    r.chips.write_word(CustomChips::COLOR00, kBlue);
    static_copper_frame(CopperMemory{r.memory.data(), static_cast<u32>(r.memory.size())}, r.chips,
                        kNtscTiming, *r.frame);
    CHECK_EQ(r.at(100, 0x60), kBlue);
}

// A frame without a list takes the border from the registers too, and a
// line without planes is border all through.
void a_static_frame_blanks_the_border() {
    Rig r;
    enable_bitplanes(r);
    r.chips.write_word(CustomChips::COLOR00, kRed);
    r.chips.write_word(CustomChips::DIWSTRT, 0x2C81);
    r.chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
    r.chips.write_word(CustomChips::DDFSTRT, 0x0038);
    r.chips.write_word(CustomChips::DDFSTOP, 0x00D0);
    r.chips.write_word(CustomChips::BPLCON0, 0x1201);
    r.chips.write_word(CustomChips::BPLCON3, 0x0020);
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    static_copper_frame(memory, r.chips, kPalTiming, *r.frame);
    CHECK(r.frame->line[0x2B].blank);
    CHECK_EQ(u32{r.frame->line[0x2B].shown_from}, u32{r.frame->line[0x2B].shown_to});
    CHECK(r.frame->line[0x2C].blank);
    CHECK_EQ(u32{r.frame->line[0x2C].shown_from}, 0x102u);
    CHECK_EQ(u32{r.frame->line[0x2C].shown_to}, 0x382u);
    r.chips.write_word(CustomChips::BPLCON0, 0x0201);
    static_copper_frame(memory, r.chips, kPalTiming, *r.frame);
    CHECK(r.frame->line[0x2C].blank);
    CHECK_EQ(u32{r.frame->line[0x2C].shown_from}, u32{r.frame->line[0x2C].shown_to});
    r.chips.write_word(CustomChips::BPLCON3, 0);
    static_copper_frame(memory, r.chips, kPalTiming, *r.frame);
    CHECK(!r.frame->line[0x2C].blank);
    CHECK_EQ(u32{r.frame->line[0x2C].shown_to}, 0u);
}

// A handler that polls the beam for the line after its request, to split
// the display there, and loses its processor for some lines while it
// polls, still splits it there: its next read sees the start of that line,
// and the copper waits for it there, whatever runs the copper meanwhile. A
// request a cap held back is never late; a cap behind the copper or
// outside its frame stops nothing, and the frame's end runs through one.
void a_poll_that_loses_its_processor_still_splits_at_its_line() {
    constexpr u16 kCopper = CustomChips::kCopperInterrupt;
    Rig r(0x40000);
    enable_bitplanes(r);
    r.chips.write_word(CustomChips::BPLCON0, 0x1200);
    r.chips.write_word(CustomChips::DDFSTRT, 0x0038);
    r.chips.write_word(CustomChips::DDFSTRT + 2, 0x00D0);
    r.chips.write_word(CustomChips::DIWSTRT, 0x2C81);
    r.chips.write_word(CustomChips::DIWSTRT + 2, 0x2CC1);
    r.chips.write_word(CustomChips::INTENA,
                       CustomChips::kSetClear | CustomChips::kMasterEnable | kCopper);
    // Requests at lines 0x80 and 0xA0.
    r.put(kList, {0x8001, 0xFFFE, 0x009C, 0x8010, 0xA001, 0xFFFE, 0x009C, 0x8010, 0xFFFF,
                  0xFFFE});
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    const auto point_planes = [&r] {
        r.chips.write_word(CustomChips::BPL1PTH, static_cast<u16>(kPlanes >> 16));
        r.chips.write_word(CustomChips::BPL1PTH + 2, static_cast<u16>(kPlanes));
    };
    const auto clear = [&r] { r.chips.write_word(CustomChips::INTREQ, 0x7FFF); };
    const auto at = [](u64 frame, u32 line, u32 hpos) {
        return beam_clock(kPalTiming, frame, line, hpos);
    };
    CopperBeam beam;
    BeamPoll poll;
    // The blocks the handler's processor has entered: one for each read.
    u64 blocks = 0;

    // The handler of the request at line 0x80 polls every microsecond, a
    // few clocks at a time, until its processor goes for 800 microseconds.
    r.chips.write_word(CustomChips::COLOR00 + 2, kRed);
    point_planes();
    beam.hold_at_requests(kCopper);
    beam.start(memory, r.chips, kPalTiming, *r.frame, 1);
    beam.run_to_line(0x90);
    CHECK_EQ(beam.held(), kCopper);
    CHECK_EQ(beam.serve(kCopper, 1), at(1, 0x80, 6));
    poll.begin(~0ull);
    u64 us = 1000;
    for (u32 hpos = 0xD0; hpos < 0xE0; hpos += 4, ++us) {
        CHECK_EQ(poll.read(us, at(1, 0x80, hpos), ++blocks, beam.capped(), ~0ull, 0),
                 at(1, 0x80, hpos));
        if (poll.polls()) {
            beam.cap_at(at(1, 0x80, hpos));
        }
        beam.run_to_line(0x80);
    }
    CHECK(poll.polls());
    CHECK(beam.capped());
    // The tick runs the copper on with the beam meanwhile.
    beam.run_to_line(0x8C);
    CHECK_EQ(beam.lines_done(), 0x80u);
    // The read after sees line 0x81 begin, and the handler splits there.
    const u64 seen = poll.read(us + 800, at(1, 0x8C, 0x28), ++blocks, beam.capped(), ~0ull, 0);
    CHECK_EQ(seen, at(1, 0x81, 0));
    beam.cap_at(seen);
    beam.run_to_line(0x81);
    r.chips.write_word(CustomChips::COLOR00 + 2, kGreen);
    beam.uncap();
    CHECK(!beam.capped());
    beam.run_to_line(0x90);
    CHECK_EQ(r.frame->bitplanes[0x80].palette[1], rgb12(kRed));
    CHECK_EQ(r.frame->bitplanes[0x81].palette[1], rgb12(kGreen));
    CHECK_EQ(r.frame->bitplanes[0x8C].palette[1], rgb12(kGreen));
    beam.finish();

    // Reads far apart are no poll; a read the copper does not wait for, or
    // one the beam is too far on for, sees the beam as it is.
    poll.begin(~0ull);
    for (u32 n = 0; n < 8; ++n) {
        CHECK_EQ(poll.read(2000 + n * 100, at(2, 0x40 + n * 2, 0), ++blocks, false, ~0ull, 0),
                 at(2, 0x40 + n * 2, 0));
    }
    CHECK(!poll.polls());
    poll.begin(~0ull);
    for (u32 n = 0; n < 4; ++n) {
        (void)poll.read(3000 + n, at(2, 0x60, n * 4), ++blocks, false, ~0ull, 0);
    }
    CHECK(poll.polls());
    CHECK_EQ(poll.read(3500, at(2, 0x68, 0), ++blocks, false, ~0ull, 0), at(2, 0x68, 0));
    CHECK_EQ(poll.read(3501, at(2, 0x68, 4), ++blocks, true, ~0ull, 0), at(2, 0x68, 4));
    CHECK_EQ(poll.read(4000, at(2, 0x70, 0), ++blocks, true, kBeamLineClocks, 0), at(2, 0x70, 0));
    CHECK_EQ(poll.read(4500, at(2, 0x70, 0x40), ++blocks, true, 0x40, 0), at(2, 0x70, 0x40));
    CHECK_EQ(poll.read(5000, at(2, 0x78, 0), ++blocks, true, 8 * kBeamLineClocks, 0),
             at(2, 0x71, 0));

    // Capped at line 0x50 while the beam goes past the middle of the
    // frame: both requests after the cap still come.
    clear();
    point_planes();
    beam.hold_at_requests(0);
    beam.start(memory, r.chips, kPalTiming, *r.frame, 2);
    beam.run_to_line(0x40);
    beam.cap_at(beam_clock(kPalTiming, 2, 0x50, 0));
    beam.beam_at(2, 0x150);
    beam.run_to_line(0x150);
    CHECK_EQ(beam.lines_done(), 0x50u);
    CHECK_EQ(r.chips.intreq() & kCopper, 0);
    beam.uncap();
    beam.beam_at(2, 0x150);
    beam.run_to_line(0x150);
    CHECK_EQ(r.chips.intreq() & kCopper, kCopper);
    // Behind the copper, or in another frame, a cap stops nothing.
    beam.cap_at(beam_clock(kPalTiming, 2, 0x10, 0));
    CHECK(!beam.capped());
    beam.cap_at(beam_clock(kPalTiming, 3, 0x10, 0));
    CHECK(!beam.capped());
    beam.finish();

    // The frame's end runs through a cap.
    point_planes();
    beam.start(memory, r.chips, kPalTiming, *r.frame, 3);
    beam.cap_at(beam_clock(kPalTiming, 3, 0x50, 0));
    beam.finish();
    CHECK_EQ(beam.lines_done(), 313u);
}

// A handler that polls the beam and then works between two reads, to start
// a blit and wait for it, say, took that time itself: the read after the
// work sees the beam as it is, and the handler polls again only once it
// reads in quick succession again. After a pause in which at most a few
// blocks of its code ran, the read still sees the line after the last.
void a_handler_that_works_between_its_reads_sees_the_beam_as_it_is() {
    const auto at = [](u32 line, u32 hpos) { return beam_clock(kPalTiming, 1, line, hpos); };
    BeamPoll poll;
    poll.begin(~0ull);
    u64 blocks = 0;
    u64 us = 1000;
    const auto poll_at = [&](u32 line, u32 from) {
        for (u32 n = 0; n < BeamPoll::kPollReads; ++n, ++us) {
            CHECK_EQ(poll.read(us, at(line, from + n * 4), ++blocks, poll.polls(), ~0ull, 0),
                     at(line, from + n * 4));
        }
        CHECK(poll.polls());
    };
    poll_at(0x80, 0x10);
    // 300 microseconds of work, some five lines.
    us += 300;
    blocks += 2000;
    CHECK_EQ(poll.read(us, at(0x85, 0x20), blocks, true, ~0ull, 0), at(0x85, 0x20));
    CHECK(!poll.polls());
    // A wait of 40 lines with as much work between the reads takes them.
    for (u32 line = 0x8A; line <= 0xAD; line += 5) {
        us += 300;
        blocks += 2000;
        CHECK_EQ(poll.read(us, at(line, 0x20), blocks, poll.polls(), ~0ull, 0), at(line, 0x20));
    }
    // Just past the most blocks a lost processor runs counts as work too.
    poll_at(0xB0, 0x10);
    us += 500;
    blocks += BeamPoll::kLostBlocks + 1;
    CHECK_EQ(poll.read(us, at(0xB8, 0x30), blocks, true, ~0ull, 0), at(0xB8, 0x30));
    poll_at(0xC0, 0x10);
    us += 500;
    blocks += BeamPoll::kLostBlocks;
    CHECK_EQ(poll.read(us, at(0xC8, 0x30), blocks, true, ~0ull, 0), at(0xC1, 0));
    CHECK(poll.polls());
}

// A pause in which the handler's processor halted to keep to its clock is not
// time taken from the handler: the read after sees the beam as it is. A pause
// as long with no pace halt in it is a lost processor still.
void a_pace_halt_between_beam_reads_is_not_lost() {
    const auto at = [](u32 line, u32 hpos) { return beam_clock(kPalTiming, 1, line, hpos); };
    BeamPoll poll;
    poll.begin(~0ull);
    u64 blocks = 0;
    u64 paced = 0;
    u64 us = 1000;
    const auto poll_at = [&](u32 line) {
        for (u32 n = 0; n < BeamPoll::kPollReads; ++n, ++us) {
            CHECK_EQ(poll.read(us, at(line, 0x10 + n * 4), ++blocks, poll.polls(), ~0ull, paced),
                     at(line, 0x10 + n * 4));
        }
        CHECK(poll.polls());
    };
    poll_at(0x80);
    us += 500;
    paced += 1;
    CHECK_EQ(poll.read(us, at(0x88, 0x30), blocks, true, ~0ull, paced), at(0x88, 0x30));
    CHECK(!poll.polls());
    poll_at(0x90);
    us += 500;
    blocks += BeamPoll::kLostBlocks;
    CHECK_EQ(poll.read(us, at(0x98, 0x30), blocks, true, ~0ull, paced), at(0x91, 0));
    CHECK(poll.polls());
}

// The short pauses of one handler lag the beam by what begin gave at most,
// all told: once the pauses its processor lost and the waits on the way to
// its reads used that up, a read after a pause sees the beam as it is. A
// longer pause, of the processor taken away whole, still lags it in full.
void a_handler_lags_the_beam_by_a_little_at_most() {
    const auto at = [](u32 line, u32 hpos) { return beam_clock(kPalTiming, 1, line, hpos); };
    BeamPoll poll;
    poll.begin(10 * kBeamLineClocks);
    u64 blocks = 0;
    u64 us = 1000;
    const auto poll_at = [&](u32 line) {
        for (u32 n = 0; n < BeamPoll::kPollReads; ++n, ++us) {
            (void)poll.read(us, at(line, 0x10 + n * 4), ++blocks, poll.polls(), ~0ull, 0);
        }
        CHECK(poll.polls());
    };
    // A pause of four lines leaves seven lines to lag by and a few clocks.
    poll_at(0x80);
    us += 250;
    CHECK_EQ(poll.read(us, at(0x84, 0x10), ++blocks, true, ~0ull, 0), at(0x81, 0));
    CHECK_EQ(poll.hold(500), 500u);
    // Five lines more are more than are left.
    poll_at(0x81);
    us += 330;
    CHECK_EQ(poll.read(us, at(0x87, 0x10), ++blocks, true, ~0ull, 0), at(0x87, 0x10));
    // A wait on the way takes what is left, and then nothing.
    const u64 left = 10 * kBeamLineClocks - (3 * kBeamLineClocks + 0x10) - 500;
    CHECK_EQ(poll.hold(5 * kBeamLineClocks), left);
    CHECK_EQ(poll.hold(5), 0u);
    poll_at(0x87);
    us += 70;
    CHECK_EQ(poll.read(us, at(0x88, 0x10), ++blocks, true, ~0ull, 0), at(0x88, 0x10));
    // A pause of more than all the short ones may add, and as long a wait
    // on the way, lag it in full all the same.
    poll_at(0x88);
    us += 800;
    CHECK_EQ(poll.read(us, at(0x95, 0x10), ++blocks, true, ~0ull, 0), at(0x89, 0));
    CHECK_EQ(poll.hold(11 * kBeamLineClocks), 11 * kBeamLineClocks);
    CHECK_EQ(poll.hold(5), 0u);
    // The next handler lags anew.
    poll.begin(10 * kBeamLineClocks);
    poll_at(0x90);
    us += 250;
    CHECK_EQ(poll.read(us, at(0x94, 0x10), ++blocks, true, ~0ull, 0), at(0x91, 0));
}

// A processor's write to a register the DMA moves on brings the beam up to
// now first; the others need not.
void the_dma_pointers_and_modulos_move_with_the_beam() {
    CHECK(CustomChips::moves_with_the_beam(CustomChips::BPL1PTH, 4));
    CHECK(CustomChips::moves_with_the_beam(CustomChips::BPL6PTL, 2));
    CHECK(CustomChips::moves_with_the_beam(CustomChips::BPL1MOD, 2));
    CHECK(CustomChips::moves_with_the_beam(CustomChips::BPL2MOD, 2));
    CHECK(CustomChips::moves_with_the_beam(CustomChips::SPR0PTH, 4));
    CHECK(CustomChips::moves_with_the_beam(CustomChips::SPR7PTL, 2));
    // A long write that ends in one.
    CHECK(CustomChips::moves_with_the_beam(CustomChips::BPLCON2 + 2, 4));
    CHECK(!CustomChips::moves_with_the_beam(CustomChips::BPLCON0, 4));
    CHECK(!CustomChips::moves_with_the_beam(CustomChips::BPLCON2, 2));
    CHECK(!CustomChips::moves_with_the_beam(CustomChips::BPL8PTL + 2, 2));
    CHECK(!CustomChips::moves_with_the_beam(CustomChips::SPR0POS, 4));
    CHECK(!CustomChips::moves_with_the_beam(CustomChips::COLOR00, 2));
    CHECK(!CustomChips::moves_with_the_beam(CustomChips::ADKCON, 2));
}

// A processor's write to a register a line takes as the beam comes to it
// brings the beam up to now first, so that the lines it has passed keep
// what they showed; the others need not.
void the_colours_and_the_display_show_from_the_beam() {
    CHECK(CustomChips::shows_from_the_beam(CustomChips::COLOR00, 2));
    CHECK(CustomChips::shows_from_the_beam(CustomChips::COLOR00 + 62, 2));
    CHECK(CustomChips::shows_from_the_beam(CustomChips::COLOR00, 4));
    CHECK(CustomChips::shows_from_the_beam(CustomChips::BPLCON0, 2));
    CHECK(CustomChips::shows_from_the_beam(CustomChips::BPLCON2, 2));
    CHECK(CustomChips::shows_from_the_beam(CustomChips::BPLCON3, 2));
    CHECK(CustomChips::shows_from_the_beam(CustomChips::BPLCON4, 2));
    CHECK(CustomChips::shows_from_the_beam(CustomChips::FMODE, 2));
    CHECK(CustomChips::shows_from_the_beam(CustomChips::DIWSTRT, 4));
    CHECK(CustomChips::shows_from_the_beam(CustomChips::DIWHIGH, 2));
    CHECK(!CustomChips::shows_from_the_beam(CustomChips::DIWHIGH + 2, 2));
    CHECK(!CustomChips::shows_from_the_beam(CustomChips::DIWHIGH - 2, 2));
    CHECK(CustomChips::shows_from_the_beam(CustomChips::DDFSTOP, 2));
    // A long write that ends in one.
    CHECK(CustomChips::shows_from_the_beam(CustomChips::COLOR00 - 2, 4));
    CHECK(!CustomChips::shows_from_the_beam(CustomChips::COLOR00 + 64, 2));
    CHECK(!CustomChips::shows_from_the_beam(CustomChips::BPLCON2 + 4, 2));
    CHECK(!CustomChips::shows_from_the_beam(CustomChips::BPLCON4 + 2, 2));
    CHECK(!CustomChips::shows_from_the_beam(CustomChips::FMODE + 2, 2));
    CHECK(!CustomChips::shows_from_the_beam(CustomChips::DIWSTRT - 2, 2));
    CHECK(!CustomChips::shows_from_the_beam(CustomChips::DDFSTOP + 2, 2));
    CHECK(!CustomChips::shows_from_the_beam(CustomChips::INTREQ, 2));
    CHECK(!CustomChips::shows_from_the_beam(CustomChips::BPL1PTH, 4));
}

// A list that writes colours through BPLCON3's bank and LOCT reaches entries
// past the first 32.
void a_banked_list_loads_the_palette() {
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        Rig r;
        r.chips.set_chipset(chipset);
        r.put(kList, {0x0106, 0x6C00, 0x0180, 0x0F00, 0x0106, 0x6E00, 0x0180, 0x0012,
                      0x0106, 0x0C00, 0xFFFF, 0xFFFE});
        r.run();
        CHECK_EQ(r.chips.colour_rgb(96), 0xF00102u);
        CHECK_EQ(r.chips.colour_rgb(0), 0u);
        CHECK_EQ(r.frame->line[100].count, 1u);
        CHECK_EQ(r.rgb_at(100, kVisible), 0u);
    }
}

// A COLOR00 MOVE makes a segment only from entry 0, the bank 0 colour.
void colour00_moves_make_segments_only_in_bank_0() {
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        Rig r;
        r.chips.set_chipset(chipset);
        r.put(kList, {0x2C07, 0xFFFE, 0x0180, 0x0F00, 0x0106, 0x0E00, 0x0180, 0x0080,
                      0x0106, 0x0C00, 0x0106, 0x2C00, 0x0180, 0x000F, 0x0106, 0x0C00,
                      0xFFFF, 0xFFFE});
        r.run();
        CHECK_EQ(r.frame->line[0x2C].count, 3u);
        CHECK_EQ(r.frame->line[0x2C].segments[0].rgb, 0u);
        CHECK_EQ(r.frame->line[0x2C].segments[1].rgb, 0xFF0000u);
        CHECK_EQ(r.frame->line[0x2C].segments[2].rgb, 0xF00800u);
        CHECK_EQ(r.rgb_at(0x2C, 0xE2), 0xF00800u);
        CHECK_EQ(r.chips.colour_rgb(32), 0x0000FFu);
    }
    Rig r;
    r.chips.set_chipset(Chipset::Ecs);
    r.put(kList, {0x2C07, 0xFFFE, 0x0180, 0x0F00, 0x0106, 0x0E00, 0x0180, 0x0080,
                  0x0106, 0x0C00, 0x0106, 0x2C00, 0x0180, 0x000F, 0x0106, 0x0C00,
                  0xFFFF, 0xFFFE});
    r.run();
    CHECK_EQ(r.rgb_at(0x2C, 0xE2), 0x0000FFu);
}

// A list of the OCS years shows the same on every chip set.
void an_old_list_shows_alike_on_every_chip_set() {
    const DisplayWindow window = display_window(VideoStandard::Pal, true);
    std::vector<u32> first;
    for (const Chipset chipset : {Chipset::Ocs, Chipset::Ecs, Chipset::Aga, Chipset::Hombre}) {
        Rig r;
        r.chips.set_chipset(chipset);
        r.chips.write_word(CustomChips::DMACON, CustomChips::kSetClear | CustomChips::kDmaEnable |
                                                     CustomChips::kCopperDma | 0x0100);
        r.put(0x4000, {0xF0F0, 0xFF00});
        r.put(0x4100, {0xCCCC, 0x0FF0});
        r.put(kList, {0x0100, 0x2200, 0x008E, 0x2C81, 0x0090, 0x2CC1, 0x0092, 0x0038,
                      0x0094, 0x00D0, 0x0108, 0, 0x010A, 0, 0x00E0, 0, 0x00E2, 0x4000,
                      0x00E4, 0, 0x00E6, 0x4100, 0x0180, 0x0123, 0x0182, 0x0F93,
                      0x0184, 0x00F8, 0x0186, 0x0ABC, 0x2C07, 0xFFFE, 0x0180, 0x0F00,
                      0x2E07, 0xFFFE, 0x0180, 0, 0xFFFF, 0xFFFE});
        r.run(kPalTiming);
        std::vector<u32> shown;
        for (u32 line = 0x2B; line <= 0x2F; ++line) {
            std::vector<u32> row(window.columns());
            window_row(r.frame->line[line], r.frame->bitplanes[line], window, row.data(),
                       r.frame->sprites[line]);
            if (line == 0x2C) {
                CHECK_EQ(row[2 * (0x81 - 0x58)], 0xAABBCCu);
            }
            shown.insert(shown.end(), row.begin(), row.end());
        }
        if (first.empty()) {
            first = shown;
        } else {
            CHECK(shown == first);
        }
    }
}

// BPLAM XORs the playfield's colour index with BPLCON4's high byte.
void bplam_moves_the_playfield_colours() {
    const DisplayWindow window = display_window(VideoStandard::Pal, true);
    const auto show = [](Chipset chipset, u16 con4) {
        Rig r;
        r.chips.set_chipset(chipset);
        r.chips.write_word(CustomChips::DMACON, CustomChips::kSetClear | CustomChips::kDmaEnable |
                                                     CustomChips::kCopperDma | 0x0100);
        r.put(0x4000, {0xFF00});
        r.put(kList, {0x0106, 0x2C00, 0x0180, 0x000F, 0x0182, 0x00F0, 0x0106, 0x0C00,
                      0x0180, 0, 0x0182, 0x0F00, 0x010C, con4, 0x0100, 0x1200, 0x008E,
                      0x2C81, 0x0090, 0x2CC1, 0x0092, 0x0038, 0x0094, 0x00D0, 0x0108, 0,
                      0x00E0, 0, 0x00E2, 0x4000, 0xFFFF, 0xFFFE});
        r.run(kPalTiming);
        const DisplayWindow over = display_window(VideoStandard::Pal, true);
        std::vector<u32> rows(2 * over.columns());
        window_row(r.frame->line[0x2B], r.frame->bitplanes[0x2B], over, rows.data());
        window_row(r.frame->line[0x2C], r.frame->bitplanes[0x2C], over,
                   rows.data() + over.columns());
        return rows;
    };
    const auto c = [](u32 p) { return 2 * (p - 0x58); };
    const u32 second = window.columns();
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        const std::vector<u32> rows = show(chipset, 0x2011);
        for (u32 x = 0; x < window.columns(); ++x) {
            CHECK_EQ(rows[x], 0u);
        }
        CHECK_EQ(rows[second + c(0x80)], 0u);
        CHECK_EQ(rows[second + c(0x81)], 0x00FF00u);
        CHECK_EQ(rows[second + c(0x89)], 0x0000FFu);
        CHECK_EQ(rows[second + c(0x1C0)], 0x0000FFu);
        CHECK_EQ(rows[second + c(0x1C1)], 0u);

        const std::vector<u32> same = show(chipset, 0x0011);
        CHECK_EQ(same[second + c(0x81)], 0xFF0000u);
        CHECK_EQ(same[second + c(0x89)], 0u);
    }
    const std::vector<u32> ecs = show(Chipset::Ecs, 0x2011);
    CHECK_EQ(ecs[second + c(0x81)], 0xFF0000u);
    CHECK_EQ(ecs[second + c(0x89)], 0u);
}

// On an ECS Agnus a MOVE to BLTSIZH starts a blit of BLTSIZV's height, as
// a MOVE to BLTSIZE does; an original Agnus ignores both.
void copper_bltsizh_starts_a_big_blit() {
    constexpr u32 kTarget = 0x6000;
    for (const Chipset chipset : {Chipset::Ocs, Chipset::Ecs, Chipset::Aga}) {
        const bool ecs = chipset != Chipset::Ocs;
        Rig r;
        r.chips.set_chipset(chipset);
        for (u32 i = 0; i < 0x900; ++i) {
            r.put(kTarget + i * 2, {0xFFFF});
        }
        r.chips.set_chip_memory(r.memory.data(), static_cast<u32>(r.memory.size()));
        r.chips.write_word(CustomChips::COPCON, CustomChips::kCopperDanger);
        // Clear 1100 rows of one word, D only.
        r.put(kList, {0x0040, 0x0100, 0x0042, 0x0000, 0x0054, 0x0000,
                      0x0056, static_cast<u16>(kTarget), 0x0066, 0x0000,
                      0x005C, 1100, 0x005E, 0x0001, 0xFFFF, 0xFFFE});
        r.run(kPalTiming);
        CHECK_EQ(u32{r.memory[kTarget]}, ecs ? 0u : 0xFFu);
        CHECK_EQ(u32{r.memory[kTarget + 1099 * 2 + 1]}, ecs ? 0u : 0xFFu);
        CHECK_EQ(u32{r.memory[kTarget + 1100 * 2]}, 0xFFu);
        CHECK_EQ((r.chips.intreq() & CustomChips::kBlitterInterrupt) != 0, ecs);
    }
}

void put_words(Rig& r, u32 at, const std::vector<u16>& words) {
    for (u16 word : words) {
        r.put(at, {word});
        at += 2;
    }
}

// A one-plane list at kPlanes with a mark of mark before its pointer and the
// mark cleared again after it.
void put_marked_plane_list(Rig& r, u16 mark) {
    enable_bitplanes(r);
    r.put(kList, {0x0100, 0x1200, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                  0x0092, 0x0038, 0x0094, 0x00D0, 0x0108, 0, 0x010A, 0,
                  0x01FE, mark, 0x00E0, 0, 0x00E2, 0x4000,
                  0x01FE, 0, 0x0180, 0, 0x0182, kRed, 0xFFFF, 0xFFFE});
}

// A mark of 40 before a plane pointer gives a line two rows 40 bytes apart.
void marks_give_a_line_two_rows() {
    Rig r;
    put_marked_plane_list(r, 0x0028);
    r.put(0x4000, {0x8000});
    r.put(0x4028, {0x4000});
    r.run_with_marks(true, kPalTiming);
    CHECK(r.frame->laced);
    CHECK(r.frame->paired[0x2C]);
    const BitplaneLine& even = r.frame->field_planes(0x2C, 0);
    const BitplaneLine& field1 = r.frame->field_planes(0x2C, 1);
    CHECK(&even == &r.frame->bitplanes[0x2C]);
    CHECK(&field1 == &r.frame->odd[0x2C]);
    CHECK_EQ(even.data[0][0], 0x8000u);
    CHECK_EQ(field1.data[0][0], 0x4000u);
    CHECK_EQ(field1.first, even.first);
    CHECK_EQ(field1.window_start, even.window_start);
    CHECK_EQ(field1.window_stop, even.window_stop);
    CHECK_EQ(field1.words, even.words);
    CHECK_EQ(field1.planes, even.planes);
    CHECK_EQ(field1.palette[1], even.palette[1]);
    const DisplayWindow window = display_window(VideoStandard::Pal);
    std::vector<u32> top(window.columns());
    std::vector<u32> odd(window.columns());
    window_row(r.frame->line[0x2C], even, window, top.data());
    window_row(r.frame->line[0x2C], field1, window, odd.data());
    CHECK_EQ(top[0], 0xFF0000u);
    CHECK_EQ(top[2], 0u);
    CHECK_EQ(odd[0], 0u);
    CHECK_EQ(odd[2], 0xFF0000u);
}

// A pointer written after the mark was set back to 0 uses the even row for
// both fields.
void a_pointer_written_after_a_zero_mark_shows_the_same_row_twice() {
    Rig r;
    enable_bitplanes(r);
    r.put(kList, {0x0100, 0x1200, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                  0x0092, 0x0038, 0x0094, 0x00D0, 0x0108, 0, 0x010A, 0,
                  0x01FE, 0x0028, 0x00E0, 0, 0x00E2, 0x4000,
                  0x01FE, 0, 0x00E0, 0, 0x00E2, 0x4040,
                  0x0180, 0, 0x0182, kRed, 0xFFFF, 0xFFFE});
    r.put(0x4000, {0x8000});
    r.put(0x4040, {0x4000});
    r.put(0x4068, {0x1000});
    r.run_with_marks(true, kPalTiming);
    CHECK(!r.frame->laced);
    CHECK(!r.frame->paired[0x2C]);
    CHECK_EQ(r.frame->bitplanes[0x2C].data[0][0], 0x4000u);
    const BitplaneLine& field1 = r.frame->field_planes(0x2C, 1);
    CHECK(&field1 == &r.frame->bitplanes[0x2C]);
    CHECK_EQ(field1.data[0][0], 0x4000u);
}

// Each plane's words in the second row come from its own distance.
void marks_give_each_plane_its_own_distance() {
    Rig r;
    enable_bitplanes(r);
    r.put(kList, {0x0100, 0x2200, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                  0x0092, 0x0038, 0x0094, 0x00D0, 0x0108, 0, 0x010A, 0,
                  0x01FE, 0x0028, 0x00E0, 0, 0x00E2, 0x4000,
                  0x01FE, 0x0050, 0x00E4, 0, 0x00E6, 0x6800,
                  0x01FE, 0, 0x0180, 0, 0x0182, kRed, 0x0184, kGreen,
                  0x0186, kBlue, 0xFFFF, 0xFFFE});
    r.put(0x4000, {0x8000});
    r.put(0x4028, {0x4000});
    r.put(0x6800, {0x2000});
    r.put(0x6850, {0x1000});
    r.run_with_marks(true, kPalTiming);
    CHECK(r.frame->paired[0x2C]);
    CHECK_EQ(r.frame->bitplanes[0x2C].data[0][0], 0x8000u);
    CHECK_EQ(r.frame->bitplanes[0x2C].data[1][0], 0x2000u);
    CHECK_EQ(r.frame->odd[0x2C].data[0][0], 0x4000u);
    CHECK_EQ(r.frame->odd[0x2C].data[1][0], 0x1000u);
}

// A 64-bit fetch masks the pointer before adding the mark, so a row length
// that is not a multiple of eight keeps its own address.
void a_wide_fetch_adds_the_mark_after_masking_the_pointer() {
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        Rig r;
        r.chips.set_chipset(chipset);
        enable_bitplanes(r);
        r.put(kList, {0x01FC, 3, 0x0100, 0x1200, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                      0x0092, 0x0038, 0x0094, 0x00B8, 0x0108, 0, 0x010A, 0,
                      0x01FE, 42, 0x00E0, 0, 0x00E2, 0x4004,
                      0x0180, 0, 0x0182, kRed, 0xFFFF, 0xFFFE});
        r.put(0x4000, {0x1111});
        r.put(0x4028, {0x3333});
        r.put(0x402A, {0x2222});
        r.run_with_marks(true, kPalTiming);
        CHECK(r.frame->paired[0x2C]);
        CHECK_EQ(r.frame->bitplanes[0x2C].data[0][0], 0x1111u);
        CHECK_EQ(r.frame->odd[0x2C].data[0][0], 0x2222u);
        CHECK_EQ(r.chips.bplpt(0), 0x4004u + 256u * 40u);
    }
}

// With marks not honoured, a list with the mark register never pairs lines.
void without_honoured_marks_no_line_pairs() {
    Rig r;
    put_marked_plane_list(r, 0x0028);
    r.put(0x4000, {0x8000});
    r.put(0x4028, {0x4000});
    r.run_with_marks(false, kPalTiming);
    CHECK(!r.frame->laced);
    for (u32 line = 0; line < r.frame->lines; ++line) {
        CHECK(!r.frame->paired[line]);
    }
    CHECK_EQ(r.frame->bitplanes[0x2C].data[0][0], 0x8000u);
    const BitplaneLine& field1 = r.frame->field_planes(0x2C, 1);
    CHECK(&field1 == &r.frame->bitplanes[0x2C]);
}

// A static frame never pairs the lines a beam frame paired before.
void a_static_frame_never_pairs_lines() {
    Rig r;
    put_marked_plane_list(r, 0x0028);
    r.put(0x4000, {0x8000});
    r.put(0x4028, {0x4000});
    r.run_with_marks(true, kPalTiming);
    CHECK(r.frame->laced);
    CHECK(r.frame->paired[0x2C]);
    const CopperMemory memory{r.memory.data(), static_cast<u32>(r.memory.size())};
    static_copper_frame(memory, r.chips, kPalTiming, *r.frame);
    CHECK(!r.frame->laced);
    for (u32 line = 0; line < r.frame->lines; ++line) {
        CHECK(!r.frame->paired[line]);
    }
    CHECK(&r.frame->field_planes(0x2C, 1) == &r.frame->bitplanes[0x2C]);
}

// Four high resolution planes and a mark before their pointers, with colour
// changes among the marks on line 0x40.
void put_marked_hires_list(Rig& r) {
    enable_bitplanes(r);
    std::vector<u16> list{0x0100, 0xC200, 0x008E, 0x2C81, 0x0090, 0x2CC1,
                          0x0092, 0x003C, 0x0094, 0x00D4, 0x0108, 0, 0x010A, 0,
                          0x01FE, 0x0028};
    for (u32 plane = 0; plane < 4; ++plane) {
        const u32 at = kPlanes + plane * kPlaneBytes;
        const u16 reg = static_cast<u16>(CustomChips::BPL1PTH + plane * 4);
        list.insert(list.end(), {reg, static_cast<u16>(at >> 16), static_cast<u16>(reg + 2),
                                 static_cast<u16>(at)});
    }
    list.insert(list.end(), {0x01FE, 0, 0x4041, 0xFFFE, 0x0180, kRed, 0x01FE, 0x0014,
                             0x0180, kBlue, 0x01FE, 0, 0x0180, kGreen, 0xFFFF, 0xFFFE});
    put_words(r, kList, list);
}

// Honouring marks changes no cycle count, fetch slot, pointer or collision.
void marks_leave_timing_slots_pointers_and_collisions_unchanged() {
    Rig on;
    Rig off;
    put_marked_hires_list(on);
    put_marked_hires_list(off);
    on.chips.want_collisions();
    off.chips.want_collisions();
    const CopperMemory onMemory{on.memory.data(), static_cast<u32>(on.memory.size())};
    const CopperMemory offMemory{off.memory.data(), static_cast<u32>(off.memory.size())};
    CopperBeam onBeam;
    CopperBeam offBeam;
    onBeam.honour_field_marks(true);
    offBeam.honour_field_marks(false);
    onBeam.start(onMemory, on.chips, kPalTiming, *on.frame, 1);
    offBeam.start(offMemory, off.chips, kPalTiming, *off.frame, 1);
    onBeam.run_to_line(0x30);
    offBeam.run_to_line(0x30);
    for (u32 plane = 0; plane < 4; ++plane) {
        CHECK_EQ(on.chips.bplpt(plane), off.chips.bplpt(plane));
    }
    onBeam.finish();
    offBeam.finish();
    CHECK(on.frame->laced);
    CHECK(!off.frame->laced);
    CHECK_EQ(on.frame->instructions, off.frame->instructions);
    CHECK_EQ(on.frame->taken_even, off.frame->taken_even);
    CHECK(on.frame->taken_even != 0);
    for (u32 line = 0; line < on.frame->lines; ++line) {
        CHECK(on.frame->line[line] == off.frame->line[line]);
    }
    for (u32 plane = 0; plane < 4; ++plane) {
        CHECK_EQ(on.chips.bplpt(plane), off.chips.bplpt(plane));
    }
    const u16 onDat = on.chips.read_word(CustomChips::CLXDAT, VideoNow{});
    const u16 offDat = off.chips.read_word(CustomChips::CLXDAT, VideoNow{});
    CHECK_EQ(onDat, offDat);
    CHECK((onDat & 0x01FFu) != 0);
}

// Three high resolution planes at kColourPlanes, COLOR07 red, and a list
// marking distance 40 before setting their pointers and writing COLOR07 blue
// on line 0x40 after a WAIT at hpos.
void put_colour_mark_list(Rig& r, u16 hpos) {
    enable_bitplanes(r);
    r.chips.write_word(CustomChips::BPLCON0, 0xB200);
    r.chips.write_word(CustomChips::DDFSTRT, 0x0030);
    r.chips.write_word(CustomChips::DDFSTOP, 0x00D8);
    r.chips.write_word(CustomChips::DIWSTRT, 0x2C81);
    r.chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
    r.chips.write_word(kColor07, kRed);
    std::vector<u16> list{0x01FE, 0x0028};
    for (u32 plane = 0; plane < 3; ++plane) {
        const u32 at = kColourPlanes + plane * kColourPlaneStride;
        const u16 reg = static_cast<u16>(CustomChips::BPL1PTH + plane * 4);
        list.insert(list.end(), {reg, static_cast<u16>(at >> 16), static_cast<u16>(reg + 2),
                                 static_cast<u16>(at)});
    }
    list.insert(list.end(), {0x01FE, 0, static_cast<u16>(0x4000 | hpos | 1), 0xFFFE,
                             kColor07, kBlue, 0xFFFF, 0xFFFE});
    put_words(r, kList, list);
}

// A colour written before the line shows a plane pixel changes both rows'
// palettes.
void a_colour_change_before_the_first_plane_pixel_reaches_both_rows() {
    Rig r;
    put_colour_mark_list(r, 0x40);
    const u32 word6 = colour_line_word(r, 0, 6);
    r.put(word6, {0x8000});
    r.put(word6 + 40, {0x8000});
    r.run_with_marks(true, kPalTiming);
    CHECK(r.frame->paired[0x40]);
    CHECK_EQ(r.frame->bitplanes[0x40].palette[7], rgb12(kBlue));
    CHECK_EQ(r.frame->odd[0x40].palette[7], rgb12(kBlue));
    CHECK_EQ(r.frame->bitplanes[0x3F].palette[7], rgb12(kRed));
    CHECK_EQ(r.frame->odd[0x3F].palette[7], rgb12(kRed));
}

// A pixel already shown on the odd row does not keep a colour written before
// the even row shows one from changing both rows' palettes.
void a_pixel_shown_on_the_odd_row_does_not_keep_the_palette() {
    Rig r;
    put_colour_mark_list(r, 0x40);
    r.put(colour_line_word(r, 0, 3) + 40, {0xFFFF});
    r.run_with_marks(true, kPalTiming);
    CHECK(r.frame->paired[0x40]);
    CHECK_EQ(r.frame->bitplanes[0x40].palette[7], rgb12(kBlue));
    CHECK_EQ(r.frame->odd[0x40].palette[7], rgb12(kBlue));
}

int main() {
    the_dma_pointers_and_modulos_move_with_the_beam();
    the_colours_and_the_display_show_from_the_beam();
    diwhigh_moves_the_window_past_the_old_range();
    a_blanked_line_is_black_outside_its_window();
    brdrblnk_shows_the_border_black();
    a_banked_list_loads_the_palette();
    colour00_moves_make_segments_only_in_bank_0();
    an_old_list_shows_alike_on_every_chip_set();
    bplam_moves_the_playfield_colours();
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
    the_ocs_copper_keeps_out_of_the_lowest_registers();
    turning_copper_dma_off_stops_it();
    fetches_outside_chip_memory_stop_the_copper();
    a_window_row_shows_the_line_colours();
    the_tracker_reports_changed_lines();
    five_planes_show_their_colours();
    no_dma_no_planes();
    modulos_step_odd_and_even_planes();
    the_modulo_applies_when_the_fetch_ends();
    a_modulo_moved_after_a_wait_past_the_fetch_waits_a_line();
    pointers_moved_before_the_last_fetch_move_on_with_it();
    the_window_and_the_fetch_place_the_pixels();
    copper_changes_colours_down_the_frame();
    plane_fetches_outside_chip_memory_read_zero();
    high_resolution_and_the_scroll_delay();
    a_wide_high_resolution_fetch_keeps_fifty_words();
    overscan_follows_the_lines_with_planes();
    the_beam_reads_the_list_as_it_gets_there();
    a_strobe_leaves_a_list_that_loads_cop1lc_itself();
    a_strobe_ends_a_wait_and_the_list_end();
    a_strobe_with_copper_dma_off_takes_hold_when_it_is_on();
    the_fetch_follows_the_registers();
    a_low_resolution_fetch_counts_a_partial_block();
    a_high_resolution_fetch_counts_a_partial_block();
    the_aga_fetch_follows_fmode();
    wide_fetches_read_aligned_words();
    bscan2_takes_one_modulo_a_line();
    eight_planes_show_their_colours();
    ham6_shows_alike_on_every_chip_set();
    ham8_shows_under_aga();
    super_high_resolution_lines_show_under_aga();
    a_request_the_beam_left_long_ago_is_dropped();
    a_served_request_holds_the_copper_until_released();
    a_copper_held_for_a_handler_loads_what_it_wrote();
    a_program_that_takes_the_vertical_blank_holds_the_copper();
    a_hold_stays_with_its_frame_and_its_handlers();
    a_poll_that_loses_its_processor_still_splits_at_its_line();
    a_handler_that_works_between_its_reads_sees_the_beam_as_it_is();
    a_pace_halt_between_beam_reads_is_not_lost();
    a_handler_lags_the_beam_by_a_little_at_most();
    copper_blits_run_within_the_words_allowed();
    copper_bltsizh_starts_a_big_blit();
    marks_give_a_line_two_rows();
    a_pointer_written_after_a_zero_mark_shows_the_same_row_twice();
    marks_give_each_plane_its_own_distance();
    a_wide_fetch_adds_the_mark_after_masking_the_pointer();
    without_honoured_marks_no_line_pairs();
    marks_leave_timing_slots_pointers_and_collisions_unchanged();
    a_static_frame_never_pairs_lines();
    a_colour_change_before_the_first_plane_pixel_reaches_both_rows();
    a_pixel_shown_on_the_odd_row_does_not_keep_the_palette();
    a_copper_blit_waits_while_a_write_holds_the_blitter();
    a_fetch_start_the_beam_has_passed_waits_a_line();
    eight_aga_planes_keep_the_copper_off_their_slots();
    high_resolution_planes_hold_the_copper_off_the_bus();
    copper_moves_beside_the_fetch_land_as_on_an_a1200();
    a_static_hires_frame_counts_its_even_slots();
    a_static_lores_frame_takes_no_even_slots();
    a_beam_list_turns_hires_planes_lores_on_line_0x90();
    a_colour_written_before_the_first_plane_pixel_takes_the_line();
    a_colour_written_after_a_plane_pixel_keeps_the_line_palette();
    colours_written_along_a_line_count_up_to_its_first_plane_pixel();
    the_row_sweep_goes_on_where_it_stopped();
    the_row_sweep_counts_the_rows_looked_at();
    rows_come_due_through_the_frame();
    a_tick_draws_to_its_floor_and_catches_up_to_its_ceiling();
    a_static_frame_shows_the_registers();
    a_static_frame_blanks_the_border();
    the_lines_the_beam_left_are_final();
    a_line_whose_fetch_is_yet_to_start_is_not_final();
    the_row_sweep_restarts_at_the_top();
    windows_compare_equal();
    a_drawn_frame_lets_the_next_be_followed();
    a_followed_frame_left_unfinished_goes_on_whole();
    following_waits_for_a_drawn_frame();
    a_whole_frame_replaced_unfinished_counts_as_undrawn();
    a_followed_frame_of_another_window_is_drawn_again();
    a_frame_can_be_redrawn_and_forgotten();
    a_followed_frame_left_unfinished_rushes_its_rest_out();
    a_whole_frame_is_complete_once_its_sweep_is_done();
    a_frame_replaced_before_its_sweep_ends_is_never_complete();
    a_running_frame_is_never_complete_and_a_redraw_is_taken_again();
    return check::finish("test_copper");
}
