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

#include "hardware/blit_shadow.hpp"
#include "hardware/copper.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

constexpr u32 kList = 0x1000;
constexpr u32 kPlanes = 0x4000;
constexpr u32 kSource = 0x20000;
// A playfield of five planes of 15 words a line, one after the other, from
// line 0x3C to 0xEB: 176 lines.
constexpr u32 kWords = 15;
constexpr u32 kRows = 176;
constexpr u32 kPlaneBytes = kWords * 2 * kRows;
constexpr u32 kFirstLine = 0x3C;
constexpr u16 kOld = 0x1111;
constexpr u16 kNew = 0x2222;

struct Rig {
    std::vector<u8> memory = std::vector<u8>(0x40000);
    CustomChips chips{};
    std::unique_ptr<CopperFrame> frame = std::make_unique<CopperFrame>();
    std::vector<u16> words = std::vector<u16>(0x10000);
    std::vector<BlitShadow::Blit> blits = std::vector<BlitShadow::Blit>(16);
    BlitShadow shadow{};
    CopperBeam beam{};

    Rig() {
        chips.reset();
        chips.set_chip_memory(memory.data(), static_cast<u32>(memory.size()));
        chips.write_word(CustomChips::DMACON, CustomChips::kSetClear | CustomChips::kDmaEnable |
                                                  CustomChips::kCopperDma | 0x0100 | 0x0040);
        chips.write_word(CustomChips::COP1LCH, 0);
        chips.write_word(CustomChips::COP1LCL, kList);
        std::vector<u16> list{0x0108, 0x0000, 0x010A, 0x0000, 0x0100, 0x5200,
                              0x0092, 0x0050, 0x0094, 0x00C0, 0x008E, 0x3C91, 0x0090, 0xECC1};
        for (u32 plane = 0; plane < 5; ++plane) {
            const u32 at = kPlanes + plane * kPlaneBytes;
            const u16 reg = static_cast<u16>(CustomChips::BPL1PTH + plane * 4);
            list.insert(list.end(), {reg, static_cast<u16>(at >> 16), static_cast<u16>(reg + 2),
                                     static_cast<u16>(at)});
        }
        list.insert(list.end(), {0xFFFF, 0xFFFE});
        put_words(kList, list);
        fill(kPlanes, 5 * kPlaneBytes / 2, kOld);
        fill(kSource, kPlaneBytes / 2, kNew);
        shadow.set_buffer(words.data(), static_cast<u32>(words.size()), blits.data(),
                          static_cast<u32>(blits.size()));
        beam.see_blits(&shadow);
        beam.start(CopperMemory{memory.data(), static_cast<u32>(memory.size())}, chips,
                   kPalTiming, *frame, 0);
    }

    void put_words(u32 at, const std::vector<u16>& list) {
        for (u16 word : list) {
            memory[at] = static_cast<u8>(word >> 8);
            memory[at + 1] = static_cast<u8>(word);
            at += 2;
        }
    }

    void fill(u32 at, u32 count, u16 value) {
        put_words(at, std::vector<u16>(count, value));
    }

    // The processor copies the source over plane, A to D, at colour clock
    // hpos of line: the shadow takes the blit, then the blit is done whole.
    void blit_plane(u32 plane, u32 line, u32 hpos, bool big = false) {
        beam.run_to_line(line);
        const u32 target = kPlanes + plane * kPlaneBytes;
        chips.write_word(CustomChips::BLTCON0, 0x09F0);
        chips.write_word(CustomChips::BLTCON1, 0);
        chips.write_word(CustomChips::BLTAFWM, 0xFFFF);
        chips.write_word(CustomChips::BLTALWM, 0xFFFF);
        chips.write_word(CustomChips::BLTAPTH, static_cast<u16>(kSource >> 16));
        chips.write_word(CustomChips::BLTAPTL, static_cast<u16>(kSource));
        chips.write_word(CustomChips::BLTDPTH, static_cast<u16>(target >> 16));
        chips.write_word(CustomChips::BLTDPTL, static_cast<u16>(target));
        chips.write_word(CustomChips::BLTAMOD, 0);
        chips.write_word(CustomChips::BLTDMOD, 0);
        const u16 size = static_cast<u16>(kRows << 6 | kWords);
        if (big) {
            chips.write_word(CustomChips::BLTSIZV, static_cast<u16>(kRows));
            shadow.record(memory.data(), static_cast<u32>(memory.size()),
                          chips.blit_writes(chips.blit_size_of(CustomChips::BLTSIZH, kWords)),
                          beam_clock(kPalTiming, 0, line, hpos));
            chips.write_word(CustomChips::BLTSIZH, static_cast<u16>(kWords), VideoNow{});
            return;
        }
        shadow.record(memory.data(), static_cast<u32>(memory.size()),
                      chips.blit_writes(bltsize_of(size)), beam_clock(kPalTiming, 0, line, hpos));
        chips.write_word(CustomChips::BLTSIZE, size, VideoNow{});
    }

    // The first word plane shows on a line of the playfield.
    u16 shown(u32 line, u32 plane) const { return frame->bitplanes[line].data[plane][0]; }
};

// The blit is done in memory at once, yet the lines the beam shows below
// it while it runs show the plane as it was: on the bus cycles a 5 plane
// display leaves it, the blitter stays behind the beam to the end of the
// playfield. So a game that copies a plane of the buffer on show from line
// 200 on shows no part of the copy in that frame.
void a_blit_behind_the_beam_does_not_show() {
    Rig r;
    r.blit_plane(4, 200, 10);
    CHECK_EQ(r.memory[kPlanes + 4 * kPlaneBytes], 0x22u);
    r.beam.finish();
    for (u32 line = kFirstLine; line < kFirstLine + kRows; ++line) {
        CHECK_EQ(r.shown(line, 4), kOld);
        CHECK_EQ(r.shown(line, 0), kOld);
    }
    CHECK(!r.shadow.running());
}

// A blit that starts well above the beam's row catches the beam up: the
// lines the beam shows before it does show the plane as it was, those
// after the copy.
void the_blitter_overtakes_the_beam() {
    Rig r;
    r.blit_plane(4, 100, 0);
    r.beam.finish();
    // 15 words of 2 cycles a row on the 148 colour clocks a line leaves it:
    // about 4.9 rows a line, from row 0 at line 100, where the beam shows row
    // 40. The beam's row is overtaken near line 110.
    CHECK_EQ(r.shown(100, 4), kOld);
    CHECK_EQ(r.shown(105, 4), kOld);
    CHECK_EQ(r.shown(115, 4), kNew);
    CHECK_EQ(r.shown(kFirstLine + kRows - 1, 4), kNew);
}

// A big blit shows from the beam as a BLTSIZE one of its size does: the
// shadow takes BLTSIZV's height.
void a_big_blit_shows_from_the_beam_alike() {
    Rig r;
    r.blit_plane(4, 100, 0, true);
    r.beam.finish();
    CHECK_EQ(r.shown(100, 4), kOld);
    CHECK_EQ(r.shown(105, 4), kOld);
    CHECK_EQ(r.shown(115, 4), kNew);
    CHECK_EQ(r.shown(kFirstLine + kRows - 1, 4), kNew);
}

// Blits run one after the other: the second starts when the first ends,
// even when the processor started it sooner, and until it has written a
// word the word shows as the first one left it.
void blits_run_in_turn() {
    std::vector<u8> memory(0x1000);
    std::vector<u16> words(64);
    std::vector<BlitShadow::Blit> blits(2);
    BlitShadow shadow;
    shadow.set_buffer(words.data(), static_cast<u32>(words.size()), blits.data(),
                      static_cast<u32>(blits.size()));
    memory[0x100] = 0x11;
    // Two blits of 4 words, 2 cycles each, over the same words: the first
    // from clock 1000, the second recorded at 1002.
    const BlitWrites writes{0x100, 4, 1, 8, false, 2};
    shadow.record(memory.data(), static_cast<u32>(memory.size()), writes, 1000);
    memory[0x100] = 0x22;
    shadow.record(memory.data(), static_cast<u32>(memory.size()), writes, 1002);
    memory[0x100] = 0x33;
    u16 out = 0;
    CHECK(shadow.unwritten(0x100, out));
    CHECK_EQ(out, 0x1100u);
    // A line without a fetch leaves the blitter 223 of its 227 clocks: by
    // 1003 the first blit has written its first word.
    shadow.run_to(1003, 0);
    CHECK(shadow.unwritten(0x100, out));
    CHECK_EQ(out, 0x2200u);
    // The first ends at 1010, and the second has written one word by 1014.
    shadow.run_to(1014, 0);
    CHECK(shadow.running());
    CHECK(!shadow.unwritten(0x100, out));
    CHECK(shadow.unwritten(0x106, out));
    shadow.run_to(1100, 0);
    CHECK(!shadow.running());
    CHECK(!shadow.unwritten(0x106, out));
    // Words between the rows, past the modulo, are not the blit's.
    const BlitWrites gaps{0x200, 2, 3, 8, false, 2};
    shadow.record(memory.data(), static_cast<u32>(memory.size()), gaps, 2000);
    CHECK(shadow.unwritten(0x208, out));
    CHECK(!shadow.unwritten(0x204, out));
    // A blit whose rows overlap is not kept, and the one before runs on.
    shadow.record(memory.data(), static_cast<u32>(memory.size()), BlitWrites{0x300, 4, 2, 2, false, 2},
                  2001);
    CHECK(!shadow.unwritten(0x300, out));
    CHECK(shadow.unwritten(0x208, out));
    // With room for two blits, a third ends the first at once.
    shadow.record(memory.data(), static_cast<u32>(memory.size()), BlitWrites{0x400, 1, 1, 2, false, 2},
                  2002);
    shadow.record(memory.data(), static_cast<u32>(memory.size()), BlitWrites{0x500, 1, 1, 2, false, 2},
                  2003);
    CHECK(!shadow.unwritten(0x208, out));
    CHECK(shadow.unwritten(0x400, out));
    CHECK(shadow.unwritten(0x500, out));
    shadow.clear();
    CHECK(!shadow.running());
    CHECK(!shadow.unwritten(0x400, out));
}

// A descending blit writes from its last word down; it is kept the same.
void a_descending_blit_runs_from_the_end() {
    std::vector<u8> memory(0x1000);
    std::vector<u16> words(64);
    std::vector<BlitShadow::Blit> blits(2);
    BlitShadow shadow;
    shadow.set_buffer(words.data(), static_cast<u32>(words.size()), blits.data(),
                      static_cast<u32>(blits.size()));
    const BlitWrites writes{0x10E, 2, 2, 8, true, 2};
    shadow.record(memory.data(), static_cast<u32>(memory.size()), writes, 0);
    u16 out = 0;
    CHECK(shadow.unwritten(0x10E, out));
    CHECK(shadow.unwritten(0x10C, out));
    CHECK(shadow.unwritten(0x106, out));
    CHECK(shadow.unwritten(0x104, out));
    CHECK(!shadow.unwritten(0x10A, out));
    CHECK(!shadow.unwritten(0x102, out));
    shadow.run_to(3, 0);
    CHECK(!shadow.unwritten(0x10E, out));
    CHECK(shadow.unwritten(0x10C, out));
}

}  // namespace

int main() {
    a_blit_behind_the_beam_does_not_show();
    the_blitter_overtakes_the_beam();
    a_big_blit_shows_from_the_beam_alike();
    blits_run_in_turn();
    a_descending_blit_runs_from_the_end();
    return check::finish("test_blit_shadow");
}
